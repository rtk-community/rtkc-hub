//! Portail RINEX du back-office (comme SpiderWeb de Leica) : l'exploitant, ou le propriétaire pour
//! ses bases, télécharge les observations et la navigation d'une base sur une période de 24 h au
//! plus, décimées au pas voulu et réduites aux systèmes choisis, depuis l'archive RTCM du hub.
//!
//!   GET /api/v1/bases/{mp}/rinex?from_utc=&to_utc=&interval_s=&systems=GPS,GAL&kind=receipt
//!       reçu (couverture, trous, coordonnée diffusée, empreintes) et conformité au format
//!       (`gnss_engine::rinexqc`), noms des fichiers ;
//!   … &kind=obs | &kind=nav : le fichier, en gzip, au nom long IGS ; `&format=crx` : observations
//!   en Hatanaka (`…_MO.crx.gz`, format de diffusion de l'IGS, 2 à 3 fois plus petit).
//!
//! Le produit d'une demande est gardé 10 min en mémoire : le reçu puis les deux fichiers ne
//! décodent l'archive qu'une fois.

use crate::sync::Recover;
use std::sync::{Arc, LazyLock, Mutex};
use std::time::{Duration, Instant};

use axum::extract::{Path, Query, State};
use axum::http::header;
use axum::response::{IntoResponse, Response};
use axum::Json;
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};

use super::bases::check_owner;
use super::rover_rinex::{produce, sys_of};
use crate::archive;
use crate::auth::AuthUser;
use crate::error::{ApiError, ApiResult};
use crate::state::AppState;

const MAX_SPAN_H: i64 = 24;
const CACHE_TTL: Duration = Duration::from_secs(600);
const CACHE_LEN: usize = 3;

#[derive(Deserialize)]
pub struct PortalQuery {
    from_utc: String,
    to_utc: String,
    #[serde(default)]
    interval_s: Option<f64>,
    #[serde(default)]
    systems: Option<String>,
    #[serde(default)]
    kind: Option<String>,
    /// `rnx` (défaut) ou `crx` (Hatanaka) pour les observations.
    #[serde(default)]
    format: Option<String>,
}

struct Built {
    key: String,
    at: Instant,
    obs_gz: Vec<u8>,
    nav_gz: Vec<u8>,
    receipt: Value,
}

static CACHE: LazyLock<Mutex<Vec<Arc<Built>>>> = LazyLock::new(Default::default);

fn gz(text: &str) -> Vec<u8> {
    use std::io::Write;
    let mut e = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::default());
    let _ = e.write_all(text.as_bytes());
    e.finish().unwrap_or_default()
}

/// Marqueur IGS à 9 caractères tiré du point de montage (`MABA00FRA` → tel quel).
fn marker9(mp: &str) -> String {
    let up: String = mp
        .chars()
        .filter(|c| c.is_ascii_alphanumeric())
        .map(|c| c.to_ascii_uppercase())
        .collect();
    if up.len() >= 9 {
        return up[..9].to_string();
    }
    let mut m: String = up.chars().take(4).collect();
    while m.len() < 4 {
        m.push('X');
    }
    format!("{m}00XXX")
}

/// Noms longs IGS des fichiers d'observations et de navigation de la période.
pub fn file_names(mp: &str, from: Horodate, to: Horodate, interval_s: f64) -> (String, String) {
    let span_min = ((to - from).whole_seconds().max(60) + 59) / 60;
    let period = if span_min % 1440 == 0 {
        format!("{:02}D", span_min / 1440)
    } else if span_min % 60 == 0 {
        format!("{:02}H", span_min / 60)
    } else {
        format!("{:02}M", span_min.min(99))
    };
    let freq = if interval_s >= 60.0 {
        format!("{:02}M", (interval_s / 60.0).round() as i64)
    } else {
        format!("{:02}S", interval_s.round() as i64)
    };
    let stem = format!(
        "{}_R_{:04}{:03}{:02}{:02}_{period}",
        marker9(mp),
        from.year(),
        from.ordinal(),
        from.hour(),
        from.minute()
    );
    (
        format!("{stem}_{freq}_MO.rnx.gz"),
        format!("{stem}_MN.rnx.gz"),
    )
}

fn parse_utc(s: &str) -> ApiResult<Horodate> {
    Horodate::parse_from_rfc3339(s).map_err(|_| {
        ApiError::BadRequest(format!(
            "date « {s} » : RFC 3339 attendu (2026-11-06T10:00:00Z)"
        ))
    })
}

pub async fn get(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<PortalQuery>,
) -> ApiResult<Response> {
    check_owner(&st, &u, &mp).await?;
    if !archive::safe_mount(&mp) {
        return Err(ApiError::NotFound);
    }
    let from = parse_utc(&q.from_utc)?;
    let to = parse_utc(&q.to_utc)?;
    if to <= from
        || (to - from).whole_hours() > MAX_SPAN_H
        || (to - from).whole_seconds() > MAX_SPAN_H * 3600
    {
        return Err(ApiError::BadRequest(format!(
            "période de 1 s à {MAX_SPAN_H} h attendue"
        )));
    }
    let interval = q.interval_s.unwrap_or(30.0);
    if !(1.0..=3600.0).contains(&interval) {
        return Err(ApiError::BadRequest("pas de 1 à 3600 s".into()));
    }
    let mut systems: Vec<String> = Vec::new();
    for s in q.systems.as_deref().unwrap_or("GPS,GAL,GLO,BDS").split(',') {
        let s = s.trim().to_ascii_uppercase();
        if s.is_empty() {
            continue;
        }
        if sys_of(&s).is_none() {
            return Err(ApiError::BadRequest(format!(
                "système inconnu : {s} (GPS, GLO, GAL, BDS, QZS)"
            )));
        }
        if !systems.contains(&s) {
            systems.push(s);
        }
    }
    if systems.is_empty() {
        return Err(ApiError::BadRequest("au moins un système".into()));
    }
    let hatanaka = match q.format.as_deref().unwrap_or("rnx") {
        "rnx" => false,
        "crx" => true,
        f => {
            return Err(ApiError::BadRequest(format!(
                "format « {f} » : rnx ou crx (Hatanaka)"
            )))
        }
    };
    let key = format!(
        "{mp}|{}|{}|{interval}|{}|{hatanaka}",
        from.timestamp(),
        to.timestamp(),
        systems.join(",")
    );
    let cached = {
        let mut c = CACHE.recover();
        c.retain(|b| b.at.elapsed() < CACHE_TTL);
        c.iter().find(|b| b.key == key).cloned()
    };
    let built = match cached {
        Some(b) => b,
        None => {
            let (product, mut receipt) = produce(&st, &mp, from, to, interval, &systems)
                .await
                .map_err(|e| ApiError::BadRequest(format!("{e:#}")))?;
            let (mut obs_name, nav_name) = file_names(&mp, from, to, interval);
            if hatanaka {
                obs_name = obs_name.replace("_MO.rnx.gz", "_MO.crx.gz");
            }
            let (obs_gz, nav_gz, qc) = tokio::task::spawn_blocking(move || {
                let qc = gnss_engine::rinexqc::check_obs(&product.obs);
                let obs = if hatanaka {
                    let date = Horodate::now().format("%d-%b-%y %H:%M");
                    let prog = concat!("rtkc-hub ", env!("CARGO_PKG_VERSION"));
                    gnss_engine::crinex::compress(&product.obs, prog, &date)?
                } else {
                    product.obs
                };
                Ok::<_, gnss_engine::crinex::CrxError>((gz(&obs), gz(&product.nav), qc))
            })
            .await
            .map_err(|e| ApiError::Internal(e.into()))?
            .map_err(|e| ApiError::Internal(e.into()))?;
            receipt["files"] = json!({
                "obs": { "name": obs_name, "bytes_gz": obs_gz.len() },
                "nav": { "name": nav_name, "bytes_gz": nav_gz.len() },
            });
            receipt["conformity"] = json!({
                "version": qc.version, "conform": qc.conform, "errors": qc.errors,
                "warnings": qc.warnings, "findings": qc.findings.iter().take(10).collect::<Vec<_>>(),
                "sats": qc.sats.len(), "slips": qc.sats.iter().map(|s| s.slips).sum::<usize>(),
            });
            let b = Arc::new(Built {
                key,
                at: Instant::now(),
                obs_gz,
                nav_gz,
                receipt,
            });
            let mut c = CACHE.recover();
            c.push(b.clone());
            while c.len() > CACHE_LEN {
                c.remove(0);
            }
            b
        }
    };
    let file = |bytes: &Vec<u8>, name: &str| {
        (
            [
                (header::CONTENT_TYPE, "application/gzip".to_string()),
                (
                    header::CONTENT_DISPOSITION,
                    format!("attachment; filename=\"{name}\""),
                ),
                (header::CACHE_CONTROL, "no-store".to_string()),
            ],
            bytes.clone(),
        )
            .into_response()
    };
    Ok(match q.kind.as_deref().unwrap_or("receipt") {
        "obs" => file(
            &built.obs_gz,
            built.receipt["files"]["obs"]["name"]
                .as_str()
                .unwrap_or("obs.rnx.gz"),
        ),
        "nav" => file(
            &built.nav_gz,
            built.receipt["files"]["nav"]["name"]
                .as_str()
                .unwrap_or("nav.rnx.gz"),
        ),
        "receipt" => Json(built.receipt.clone()).into_response(),
        k => {
            return Err(ApiError::BadRequest(format!(
                "kind « {k} » : receipt, obs ou nav"
            )))
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn noms_longs_igs() {
        let from = Horodate::from_ymd_hms(2026, 11, 6, 10, 0, 0).unwrap();
        let (o, n) = file_names("MABA00FRA", from, from + horodate::Duration::hours(1), 30.0);
        assert_eq!(o, "MABA00FRA_R_20263101000_01H_30S_MO.rnx.gz");
        assert_eq!(n, "MABA00FRA_R_20263101000_01H_MN.rnx.gz");
        let (o, _) = file_names("ct01", from, from + horodate::Duration::hours(24), 1.0);
        assert_eq!(o, "CT0100XXX_R_20263101000_01D_01S_MO.rnx.gz");
    }
}
