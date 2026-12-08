//! RINEX de la base pour le post-traitement (contrat des rovers, R9).
//!
//!   POST /api/v1/rover/rinex                     travail (Idempotency-Key UUID, portée files:request)
//!   GET  /api/v1/rover/rinex/{job}               état
//!   GET  /api/v1/rover/rinex/{job}/files         fichiers produits et reçu
//!   GET  /api/v1/rover/rinex/{job}/files/{name}  téléchargement (jeton de l'appareil)
//!
//! Les fichiers d'un travail sont gardés 24 h. La coordonnée de référence de la base est donnée
//! dans le reçu (indispensable au calcul) : c'est celle que la base diffuse déjà en 1005/1006
//! (ARP), avec sa génération ; aucune position de rover n'est demandée ni gardée.

use super::rover_devices::Device;
use super::station::{request_id, utc, StationError, API_VERSION};
use crate::archive;
use crate::state::AppState;
use axum::extract::{Path, State};
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::path::PathBuf;

type RResult = Result<Response, StationError>;

pub const MAX_SPAN_H: i64 = 24;
pub const PER_DAY: i64 = 20;
const FILES_TTL_H: i64 = 24;

fn reply(status: StatusCode, v: Value, replayed: bool) -> Response {
    let mut r = (status, v.to_string()).into_response();
    let h = r.headers_mut();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    h.insert("api-version", HeaderValue::from_static(API_VERSION));
    if replayed {
        h.insert("idempotent-replayed", HeaderValue::from_static("true"));
    }
    if let Ok(v) = HeaderValue::from_str(&request_id()) {
        h.insert("x-request-id", v);
    }
    r
}

fn err(status: StatusCode, code: &'static str, msg: impl Into<String>) -> StationError {
    StationError::new(status, code, msg)
}

pub(crate) fn jobs_dir(st: &AppState) -> PathBuf {
    st.cfg.archive_dir.join("_jobs")
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct RinexBody {
    mountpoint: String,
    from_utc: String,
    to_utc: String,
    #[serde(default = "one")]
    interval_s: f64,
    #[serde(default = "all_systems")]
    systems: Vec<String>,
    #[serde(default = "rinex3")]
    format: String,
}

fn one() -> f64 {
    1.0
}
fn all_systems() -> Vec<String> {
    ["GPS", "GAL", "GLO", "BDS"].map(String::from).to_vec()
}
fn rinex3() -> String {
    "rinex3".into()
}

pub(crate) fn sys_of(name: &str) -> Option<gnss_engine::sat::Sys> {
    use gnss_engine::sat::sys_from_letter;
    let c = match name {
        "GPS" => 'G',
        "GLO" => 'R',
        "GAL" => 'E',
        "BDS" => 'C',
        "QZS" => 'J',
        _ => return None,
    };
    sys_from_letter(c)
}

fn parse_utc(s: &str, what: &str) -> Result<Horodate, StationError> {
    Horodate::parse_from_rfc3339(s).map_err(|_| {
        err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_time",
            format!("{what} : date UTC RFC 3339 attendue"),
        )
    })
}

fn job_json(r: &sqlx::postgres::PgRow) -> Value {
    json!({
        "job_id": r.get::<String, _>("id"), "state": r.get::<String, _>("state"),
        "mountpoint": r.get::<String, _>("mountpoint"),
        "from_utc": utc(r.get("from_utc")), "to_utc": utc(r.get("to_utc")),
        "interval_s": r.get::<f64, _>("interval_s"), "systems": r.get::<Vec<String>, _>("systems"),
        "error": r.get::<Option<String>, _>("error"),
        "created_at_utc": utc(r.get("created_at")),
        "finished_at_utc": r.get::<Option<Horodate>, _>("finished_at").map(utc),
        "poll_after_s": 10,
    })
}

pub async fn create(
    State(st): State<AppState>,
    d: Device,
    h: HeaderMap,
    body: axum::body::Bytes,
) -> RResult {
    d.require_scope("files:request")?;
    if st.cfg.archive_days <= 0 {
        return Err(err(
            StatusCode::SERVICE_UNAVAILABLE,
            "rinex_unavailable",
            "archive des bases désactivée sur ce hub (HUB_ARCHIVE_DAYS)",
        ));
    }
    let key = h
        .get("idempotency-key")
        .and_then(|v| v.to_str().ok())
        .and_then(|v| uuid::Uuid::parse_str(v.trim()).ok())
        .ok_or_else(|| {
            err(
                StatusCode::BAD_REQUEST,
                "idempotency_key_required",
                "en-tête Idempotency-Key (UUID) obligatoire",
            )
        })?;
    let body_sha: String = ring::digest::digest(&ring::digest::SHA256, &body)
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect();
    // Clé connue : même corps = même travail ; corps différent = conflit.
    if let Some(r) = sqlx::query("SELECT * FROM rinex_jobs WHERE device_id = $1 AND idem_key = $2")
        .bind(&d.id)
        .bind(key)
        .fetch_optional(&st.pool)
        .await?
    {
        if r.get::<String, _>("body_sha256") != body_sha {
            return Err(err(
                StatusCode::UNPROCESSABLE_ENTITY,
                "idempotency_conflict",
                "clé déjà utilisée pour une autre demande",
            ));
        }
        return Ok(reply(StatusCode::ACCEPTED, job_json(&r), true));
    }
    let b: RinexBody = serde_json::from_slice(&body).map_err(|e| {
        err(
            StatusCode::BAD_REQUEST,
            "invalid_body",
            format!("corps invalide : {e}"),
        )
    })?;
    if b.format != "rinex3" {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_format",
            "format « rinex3 » seulement",
        ));
    }
    let from = parse_utc(&b.from_utc, "from_utc")?;
    let to = parse_utc(&b.to_utc, "to_utc")?;
    let now = Horodate::now();
    if to <= from || to - from > horodate::Duration::hours(MAX_SPAN_H) {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_period",
            format!("période de 1 s à {MAX_SPAN_H} h, from_utc avant to_utc"),
        ));
    }
    if to > now + horodate::Duration::seconds(5) {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_period",
            "période dans le futur",
        ));
    }
    if from < now - horodate::Duration::days(st.cfg.archive_days) {
        return Err(err(
            StatusCode::GONE,
            "rinex_out_of_retention",
            format!("archive gardée {} jours", st.cfg.archive_days),
        ));
    }
    if !(1.0..=60.0).contains(&b.interval_s) {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_interval",
            "interval_s de 1 à 60",
        ));
    }
    let mut systems: Vec<String> = Vec::new();
    for s in &b.systems {
        if sys_of(s).is_none() {
            return Err(err(
                StatusCode::UNPROCESSABLE_ENTITY,
                "invalid_systems",
                format!("système inconnu : {s} (GPS, GLO, GAL, BDS, QZS)"),
            ));
        }
        if !systems.contains(s) {
            systems.push(s.clone());
        }
    }
    if systems.is_empty() || !archive::safe_mount(&b.mountpoint) {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_body",
            "mountpoint et systems requis",
        ));
    }
    let base = sqlx::query("SELECT origin, state, rinex_allowed FROM bases WHERE mountpoint = $1")
        .bind(&b.mountpoint)
        .fetch_optional(&st.pool)
        .await?
        .ok_or_else(|| err(StatusCode::NOT_FOUND, "mountpoint_unknown", "base inconnue"))?;
    if base.get::<String, _>("origin") != "local" || base.get::<String, _>("state") == "archived" {
        return Err(err(
            StatusCode::NOT_FOUND,
            "mountpoint_unknown",
            "RINEX servi pour les bases réelles de ce caster seulement",
        ));
    }
    if !base.get::<bool, _>("rinex_allowed") {
        return Err(err(
            StatusCode::FORBIDDEN,
            "rinex_not_allowed",
            "le propriétaire de la base ne sert pas ses données en RINEX",
        ));
    }
    let today: i64 = sqlx::query_scalar(
        "SELECT count(*) FROM rinex_jobs WHERE device_id = $1 AND created_at > now() - interval '24 hours'",
    )
    .bind(&d.id)
    .fetch_one(&st.pool)
    .await?;
    if today >= PER_DAY {
        return Err(err(
            StatusCode::TOO_MANY_REQUESTS,
            "quota_exceeded",
            format!("{PER_DAY} demandes de RINEX par jour et par appareil"),
        )
        .retry(3600));
    }
    let id = crate::auth::random_token(16);
    let r = sqlx::query(
        "INSERT INTO rinex_jobs (id, device_id, idem_key, body_sha256, mountpoint, from_utc, to_utc, interval_s, systems)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9)
         ON CONFLICT (device_id, idem_key) DO NOTHING RETURNING *",
    )
    .bind(&id)
    .bind(&d.id)
    .bind(key)
    .bind(&body_sha)
    .bind(&b.mountpoint)
    .bind(from)
    .bind(to)
    .bind(b.interval_s)
    .bind(&systems)
    .fetch_optional(&st.pool)
    .await?;
    let Some(r) = r else {
        // Course entre deux envois de la même clé : on rend le travail de l'autre.
        let r = sqlx::query("SELECT * FROM rinex_jobs WHERE device_id = $1 AND idem_key = $2")
            .bind(&d.id)
            .bind(key)
            .fetch_one(&st.pool)
            .await?;
        return Ok(reply(StatusCode::ACCEPTED, job_json(&r), true));
    };
    tokio::spawn(run_job(st.clone(), id));
    Ok(reply(StatusCode::ACCEPTED, job_json(&r), false))
}

async fn own_job(
    st: &AppState,
    d: &Device,
    id: &str,
) -> Result<sqlx::postgres::PgRow, StationError> {
    sqlx::query("SELECT * FROM rinex_jobs WHERE id = $1 AND device_id = $2")
        .bind(id)
        .bind(&d.id)
        .fetch_optional(&st.pool)
        .await?
        .ok_or_else(|| err(StatusCode::NOT_FOUND, "job_unknown", "travail inconnu"))
}

pub async fn status(State(st): State<AppState>, d: Device, Path(id): Path<String>) -> RResult {
    d.require_scope("files:request")?;
    let r = own_job(&st, &d, &id).await?;
    Ok(reply(StatusCode::OK, job_json(&r), false))
}

pub async fn files(State(st): State<AppState>, d: Device, Path(id): Path<String>) -> RResult {
    d.require_scope("files:request")?;
    let r = own_job(&st, &d, &id).await?;
    let state: String = r.get("state");
    if !matches!(state.as_str(), "done" | "partial") {
        return Err(err(
            StatusCode::CONFLICT,
            "job_not_ready",
            format!("travail {state}"),
        )
        .retry(10));
    }
    let base = format!("/api/v1/rover/rinex/{id}/files");
    Ok(reply(
        StatusCode::OK,
        json!({
            "job_id": id, "state": state,
            "files": [
                { "name": "obs.rnx", "url": format!("{base}/obs.rnx") },
                { "name": "nav.rnx", "url": format!("{base}/nav.rnx") },
            ],
            "receipt": r.get::<Option<Value>, _>("receipt"),
            "expires_at_utc": r.get::<Option<Horodate>, _>("finished_at")
                .map(|t| utc(t + horodate::Duration::hours(FILES_TTL_H))),
        }),
        false,
    ))
}

pub async fn download(
    State(st): State<AppState>,
    d: Device,
    Path((id, name)): Path<(String, String)>,
) -> RResult {
    d.require_scope("files:request")?;
    let _ = own_job(&st, &d, &id).await?;
    if !matches!(name.as_str(), "obs.rnx" | "nav.rnx")
        || !id.bytes().all(|b| b.is_ascii_alphanumeric())
    {
        return Err(err(
            StatusCode::NOT_FOUND,
            "file_unknown",
            "fichier inconnu",
        ));
    }
    let p = jobs_dir(&st).join(&id).join(&name);
    let data = tokio::fs::read(&p)
        .await
        .map_err(|_| err(StatusCode::GONE, "file_expired", "fichier expiré ou absent"))?;
    let mut r = (StatusCode::OK, data).into_response();
    let h = r.headers_mut();
    h.insert(
        "content-type",
        HeaderValue::from_static("text/plain; charset=us-ascii"),
    );
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    if let Ok(v) = HeaderValue::from_str(&format!("attachment; filename=\"{id}-{name}\"")) {
        h.insert("content-disposition", v);
    }
    Ok(r)
}

fn sha256_hex(s: &str) -> String {
    ring::digest::digest(&ring::digest::SHA256, s.as_bytes())
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

/// Exécute un travail : lecture de l'archive, conversion, reçu.
pub async fn run_job(st: AppState, id: String) {
    let res = run_job_inner(&st, &id).await;
    if let Err(e) = res {
        tracing::warn!("RINEX {id} : {e:#}");
        let _ = sqlx::query(
            "UPDATE rinex_jobs SET state = 'failed', error = $2, finished_at = now() WHERE id = $1",
        )
        .bind(&id)
        .bind(format!("{e}"))
        .execute(&st.pool)
        .await;
    }
}

async fn run_job_inner(st: &AppState, id: &str) -> anyhow::Result<()> {
    sqlx::query("UPDATE rinex_jobs SET state = 'running' WHERE id = $1")
        .bind(id)
        .execute(&st.pool)
        .await?;
    let j = sqlx::query("SELECT * FROM rinex_jobs WHERE id = $1")
        .bind(id)
        .fetch_one(&st.pool)
        .await?;
    let mp: String = j.get("mountpoint");
    let from: Horodate = j.get("from_utc");
    let to: Horodate = j.get("to_utc");
    let interval: f64 = j.get("interval_s");
    let systems: Vec<String> = j.get("systems");
    let (product, receipt) = produce(st, &mp, from, to, interval, &systems).await?;
    let out_dir = jobs_dir(st).join(id);
    let p = product;
    tokio::task::spawn_blocking(move || -> anyhow::Result<()> {
        std::fs::create_dir_all(&out_dir)?;
        std::fs::write(out_dir.join("obs.rnx"), &p.obs)?;
        std::fs::write(out_dir.join("nav.rnx"), &p.nav)?;
        Ok(())
    })
    .await??;
    let coverage = receipt["coverage_pct"].as_f64().unwrap_or(0.0);
    let state = if coverage >= 99.0 { "done" } else { "partial" };
    sqlx::query(
        "UPDATE rinex_jobs SET state = $2, receipt = $3, finished_at = now() WHERE id = $1",
    )
    .bind(id)
    .bind(state)
    .bind(&receipt)
    .execute(&st.pool)
    .await?;
    Ok(())
}

/// RINEX d'une base sur une période depuis l'archive (décodage, décimation, systèmes) et reçu :
/// couverture, trous, éphémérides, coordonnée de référence diffusée, empreintes. Partagé par les
/// travaux des rovers et par le portail RINEX du back-office.
pub(crate) async fn produce(
    st: &AppState,
    mp: &str,
    from: Horodate,
    to: Horodate,
    interval: f64,
    systems: &[String],
) -> anyhow::Result<(archive::Product, Value)> {
    let b = sqlx::query(
        "SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, COALESCE(s.reference_generation, 0) AS gen,
                m.doc AS meta, base_antenna(b.mountpoint, b.receiver) AS antenna
           FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint
           LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint
          WHERE b.mountpoint = $1",
    )
    .bind(mp)
    .fetch_one(&st.pool)
    .await?;
    let xyz = match (
        b.get::<Option<f64>, _>("ref_x"),
        b.get::<Option<f64>, _>("ref_y"),
        b.get::<Option<f64>, _>("ref_z"),
    ) {
        (Some(x), Some(y), Some(z)) => Some([x, y, z]),
        _ => None,
    };
    let meta: Option<Value> = b.get("meta");
    // Antenne retenue par le hub (document 12) : 1033 réelle, sinon type déclaré.
    let antenna_type: String = b.get::<Option<String>, _>("antenna").unwrap_or_default();
    let receiver_type = meta
        .as_ref()
        .and_then(|m| m["receiver"]["model"].as_str().map(str::to_string))
        .unwrap_or_else(|| "RTCM".into());
    let req = archive::Request {
        mountpoint: mp.to_string(),
        from,
        to,
        interval_s: interval,
        systems: systems.iter().filter_map(|s| sys_of(s)).collect(),
        approx_xyz: xyz,
        antenna_type: antenna_type.trim_end().to_string(),
        antenna_height_m: 0.0,
        receiver_type,
    };
    let dir = st.cfg.archive_dir.clone();
    let product = tokio::task::spawn_blocking(move || {
        let files = archive::hours(&dir, &req.mountpoint, req.from, req.to);
        anyhow::ensure!(
            !files.is_empty(),
            "aucune donnée archivée pour cette période"
        );
        archive::build(&files, &req)
    })
    .await??;
    anyhow::ensure!(
        product.epochs > 0,
        "aucune époque d'observation dans la période"
    );
    let coverage = 100.0 * product.epochs as f64 / product.expected.max(1) as f64;
    let receipt = json!({
        "mountpoint": mp, "from_utc": utc(from), "to_utc": utc(to), "interval_s": interval,
        "systems": systems, "epochs": product.epochs, "expected_epochs": product.expected,
        "coverage_pct": (coverage * 10.0).round() / 10.0,
        "gaps": product.gaps.iter().map(|(a, b)| json!({"from_utc": utc(*a), "to_utc": utc(*b)})).collect::<Vec<_>>(),
        "ephemerides": product.ephemerides,
        "reference": {
            "point": "ARP", "x_m": xyz.map(|v| v[0]), "y_m": xyz.map(|v| v[1]), "z_m": xyz.map(|v| v[2]),
            "source": b.get::<Option<String>, _>("ref_source"), "generation": b.get::<i64, _>("gen"),
            "frame": Value::Null,
            "note": "coordonnée diffusée par la base (1005/1006) ; repère et époque non qualifiés par le hub",
        },
        "antenna_type": if antenna_type.trim().is_empty() { Value::Null } else { json!(antenna_type.trim_end()) },
        "sha256": { "obs": sha256_hex(&product.obs), "nav": sha256_hex(&product.nav) },
        "generator": concat!("rtkc-hub ", env!("CARGO_PKG_VERSION")),
    });
    Ok((product, receipt))
}

/// Purge des fichiers de travaux au-delà de 24 h (appelée par la surveillance des rovers).
pub async fn purge_jobs(st: &AppState) {
    let old: Vec<String> = sqlx::query_scalar(
        "SELECT id FROM rinex_jobs WHERE finished_at < now() - make_interval(hours => $1)",
    )
    .bind(FILES_TTL_H as i32)
    .fetch_all(&st.pool)
    .await
    .unwrap_or_default();
    for id in old {
        if id.bytes().all(|b| b.is_ascii_alphanumeric()) {
            let _ = tokio::fs::remove_dir_all(jobs_dir(st).join(&id)).await;
        }
    }
}
