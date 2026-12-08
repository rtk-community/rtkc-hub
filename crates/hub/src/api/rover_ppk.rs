//! Service PPK (contrat des rovers, R9 bis) : l'application dépose le journal brut de son rover
//! (RTCM 3 : MSM et éphémérides, tel que le récepteur l'a produit) ; le hub l'apparie aux
//! observations archivées de la base choisie et rend, époque par époque, la position du rover par
//! ligne de base (`crate::ppk`, ambiguïtés fixées), en CSV, avec un bilan.
//!
//!   POST /api/v1/rover/ppk?mountpoint=XXXX[&q=…]   corps : le journal (≤ 32 Mio), Idempotency-Key
//!   GET  /api/v1/rover/ppk/{job}                   état et bilan
//!   GET  /api/v1/rover/ppk/{job}/positions.csv     positions (jeton de l'appareil)
//!
//! Mêmes règles que le RINEX (R9) : bases réelles de ce caster dont le propriétaire sert ses
//! données, archive activée, 20 demandes par jour et par appareil, fichiers gardés 24 h. Le
//! journal du rover contient sa trajectoire : il n'est lu que pour ce calcul, gardé 24 h avec
//! les fichiers du travail, et jamais en base de données.

use super::rover_devices::Device;
use super::rover_rinex::{jobs_dir, PER_DAY};
use super::station::{request_id, utc, StationError, API_VERSION};
use crate::archive;
use crate::state::AppState;
use axum::extract::{Path, Query, State};
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;

type RResult = Result<Response, StationError>;

/// Taille maximale du journal du rover (octets) : ≈ 3 h de MSM7 à 1 Hz.
pub const MAX_ROVER_BYTES: usize = 32 * 1024 * 1024;
const FILES_TTL_H: i64 = 24;
/// Durée maximale du journal.
const MAX_SPAN_H: f64 = 6.0;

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

#[derive(Deserialize)]
pub struct PpkQuery {
    mountpoint: String,
    /// Densité de bruit de la marche aléatoire de position (m²/s) ; 0 : rover immobile.
    q: Option<f64>,
}

fn job_json(r: &sqlx::postgres::PgRow) -> Value {
    json!({
        "job_id": r.get::<String, _>("id"), "state": r.get::<String, _>("state"),
        "mountpoint": r.get::<String, _>("mountpoint"),
        "rover_bytes": r.get::<i64, _>("rover_bytes"), "q": r.get::<f64, _>("q"),
        "from_utc": r.get::<Option<Horodate>, _>("from_utc").map(utc),
        "to_utc": r.get::<Option<Horodate>, _>("to_utc").map(utc),
        "error": r.get::<Option<String>, _>("error"),
        "summary": r.get::<Option<Value>, _>("summary"),
        "created_at_utc": utc(r.get("created_at")),
        "finished_at_utc": r.get::<Option<Horodate>, _>("finished_at").map(utc),
        "expires_at_utc": r.get::<Option<Horodate>, _>("finished_at")
            .map(|t| utc(t + horodate::Duration::hours(FILES_TTL_H))),
        "positions_url": format!("/api/v1/rover/ppk/{}/positions.csv", r.get::<String, _>("id")),
        "poll_after_s": 10,
    })
}

pub async fn create(
    State(st): State<AppState>,
    d: Device,
    Query(q): Query<PpkQuery>,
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
    if body.len() > MAX_ROVER_BYTES {
        return Err(err(
            StatusCode::PAYLOAD_TOO_LARGE,
            "log_too_large",
            format!("journal de {} Mio au plus", MAX_ROVER_BYTES / 1024 / 1024),
        ));
    }
    if body.len() < 64 {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_body",
            "journal RTCM 3 du rover attendu dans le corps",
        ));
    }
    let body_sha: String = ring::digest::digest(&ring::digest::SHA256, &body)
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect();
    if let Some(r) = sqlx::query("SELECT * FROM ppk_jobs WHERE device_id = $1 AND idem_key = $2")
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
    let qv = q.q.unwrap_or(crate::ppk::DEFAULT_Q);
    if !(0.0..=100_000.0).contains(&qv) {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_q",
            "q de 0 (immobile) à 100000 m²/s",
        ));
    }
    if !archive::safe_mount(&q.mountpoint) {
        return Err(err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "invalid_body",
            "mountpoint requis",
        ));
    }
    let base = sqlx::query("SELECT origin, state, rinex_allowed FROM bases WHERE mountpoint = $1")
        .bind(&q.mountpoint)
        .fetch_optional(&st.pool)
        .await?
        .ok_or_else(|| err(StatusCode::NOT_FOUND, "mountpoint_unknown", "base inconnue"))?;
    if base.get::<String, _>("origin") != "local" || base.get::<String, _>("state") == "archived" {
        return Err(err(
            StatusCode::NOT_FOUND,
            "mountpoint_unknown",
            "PPK servi avec les bases réelles de ce caster seulement",
        ));
    }
    if !base.get::<bool, _>("rinex_allowed") {
        return Err(err(
            StatusCode::FORBIDDEN,
            "rinex_not_allowed",
            "le propriétaire de la base ne sert pas ses données de post-traitement",
        ));
    }
    let today: i64 = sqlx::query_scalar(
        "SELECT count(*) FROM ppk_jobs WHERE device_id = $1 AND created_at > now() - interval '24 hours'",
    )
    .bind(&d.id)
    .fetch_one(&st.pool)
    .await?;
    if today >= PER_DAY {
        return Err(err(
            StatusCode::TOO_MANY_REQUESTS,
            "quota_exceeded",
            format!("{PER_DAY} calculs PPK par jour et par appareil"),
        )
        .retry(3600));
    }
    let id = crate::auth::random_token(16);
    let dir = jobs_dir(&st).join(&id);
    tokio::fs::create_dir_all(&dir)
        .await
        .map_err(|e| err(StatusCode::INTERNAL_SERVER_ERROR, "io", e.to_string()))?;
    tokio::fs::write(dir.join("rover.rtcm3"), &body)
        .await
        .map_err(|e| err(StatusCode::INTERNAL_SERVER_ERROR, "io", e.to_string()))?;
    let r = sqlx::query(
        "INSERT INTO ppk_jobs (id, device_id, idem_key, body_sha256, mountpoint, rover_bytes, q)
         VALUES ($1, $2, $3, $4, $5, $6, $7)
         ON CONFLICT (device_id, idem_key) DO NOTHING RETURNING *",
    )
    .bind(&id)
    .bind(&d.id)
    .bind(key)
    .bind(&body_sha)
    .bind(&q.mountpoint)
    .bind(body.len() as i64)
    .bind(qv)
    .fetch_optional(&st.pool)
    .await?;
    let Some(r) = r else {
        let _ = tokio::fs::remove_dir_all(&dir).await;
        let r = sqlx::query("SELECT * FROM ppk_jobs WHERE device_id = $1 AND idem_key = $2")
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
    sqlx::query("SELECT * FROM ppk_jobs WHERE id = $1 AND device_id = $2")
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

pub async fn positions(State(st): State<AppState>, d: Device, Path(id): Path<String>) -> RResult {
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
    if !id.bytes().all(|b| b.is_ascii_alphanumeric()) {
        return Err(err(StatusCode::NOT_FOUND, "job_unknown", "travail inconnu"));
    }
    let p = jobs_dir(&st).join(&id).join("positions.csv");
    let data = tokio::fs::read(&p)
        .await
        .map_err(|_| err(StatusCode::GONE, "file_expired", "fichier expiré ou absent"))?;
    let mut resp = (StatusCode::OK, data).into_response();
    let h = resp.headers_mut();
    h.insert(
        "content-type",
        HeaderValue::from_static("text/csv; charset=us-ascii"),
    );
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    if let Ok(v) = HeaderValue::from_str(&format!("attachment; filename=\"{id}-positions.csv\"")) {
        h.insert("content-disposition", v);
    }
    Ok(resp)
}

pub async fn run_job(st: AppState, id: String) {
    if let Err(e) = run_job_inner(&st, &id).await {
        tracing::warn!("PPK {id} : {e:#}");
        let _ = sqlx::query(
            "UPDATE ppk_jobs SET state = 'failed', error = $2, finished_at = now() WHERE id = $1",
        )
        .bind(&id)
        .bind(format!("{e}"))
        .execute(&st.pool)
        .await;
    }
}

async fn run_job_inner(st: &AppState, id: &str) -> anyhow::Result<()> {
    sqlx::query("UPDATE ppk_jobs SET state = 'running' WHERE id = $1")
        .bind(id)
        .execute(&st.pool)
        .await?;
    let j = sqlx::query("SELECT * FROM ppk_jobs WHERE id = $1")
        .bind(id)
        .fetch_one(&st.pool)
        .await?;
    let mp: String = j.get("mountpoint");
    let qv: f64 = j.get("q");
    let b = sqlx::query(
        "SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.receiver,
                COALESCE(s.reference_generation, 0) AS gen, base_antenna(b.mountpoint, b.receiver) AS antenna
           FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint
          WHERE b.mountpoint = $1",
    )
    .bind(&mp)
    .fetch_one(&st.pool)
    .await?;
    let base_pos = match (
        b.get::<Option<f64>, _>("ref_x"),
        b.get::<Option<f64>, _>("ref_y"),
        b.get::<Option<f64>, _>("ref_z"),
    ) {
        (Some(x), Some(y), Some(z)) => [x, y, z],
        _ => anyhow::bail!("la base n'a pas de coordonnée de référence"),
    };
    let receiver: Option<Value> = b.get("receiver");
    let base_receiver = receiver
        .as_ref()
        .and_then(|r| r["receiver"].as_str().map(str::to_string))
        .unwrap_or_default();
    let dir = jobs_dir(st).join(id);
    let archive_dir = st.cfg.archive_dir.clone();
    let mp2 = mp.clone();
    // Un seul calcul à la fois (audit F-06) : les autres attendent leur tour.
    let _permit = compute_slot().acquire().await?;
    let deadline = std::time::Instant::now()
        + std::time::Duration::from_secs(crate::ppk::bornes::MAX_COMPUTE_S);
    let res = tokio::task::spawn_blocking(
        move || -> anyhow::Result<(crate::ppk::Summary, Horodate, Horodate)> {
            let rover_bytes = std::fs::read(dir.join("rover.rtcm3"))?;
            let now_s = Horodate::now().timestamp() as f64;
            // Bornes vérifiées pendant le décodage, pas après (cadence, époques, durée).
            let rover = crate::ppk::decode_bounded(&rover_bytes, Some(now_s))
                .map_err(|e| anyhow::anyhow!(e))?;
            let (Some(e0), Some(e1)) = (rover.epochs.first(), rover.epochs.last()) else {
                anyhow::bail!("aucune époque d'observation (MSM) dans le journal du rover");
            };
            let (first, last) = (e0.t.to_unix_utc(), e1.t.to_unix_utc());
            anyhow::ensure!(
                last - first <= MAX_SPAN_H * 3600.0,
                "journal de plus de {MAX_SPAN_H} h"
            );
            let date = |s: f64| {
                Horodate::from_timestamp(s as i64, 0)
                    .ok_or_else(|| anyhow::anyhow!("date du journal du rover hors plage"))
            };
            let (from, to) = (date((first - 1.0).floor())?, date((last + 1.0).ceil())?);
            let files = archive::hours(&archive_dir, &mp2, from, to);
            anyhow::ensure!(
                !files.is_empty(),
                "aucune donnée archivée de la base pour la période du journal"
            );
            let mut base_bytes = Vec::new();
            for (p, _) in &files {
                base_bytes.extend_from_slice(&archive::read_hour(p)?);
            }
            let base = crate::ppk::decode(&base_bytes, Some(first));
            anyhow::ensure!(
                !base.epochs.is_empty(),
                "aucune époque d'observation de la base dans la période"
            );
            let mut nav = base.nav;
            nav.merge(&rover.nav);
            let opts = crate::ppk::Options {
                q: qv,
                avoid_gps_l2w_base: gnss_engine::baseline::l2w_unreliable(&base_receiver),
                deadline: Some(deadline),
                ..Default::default()
            };
            let r = crate::ppk::run(&base.epochs, &rover.epochs, &nav, base_pos, &opts);
            std::fs::write(dir.join("positions.csv"), crate::ppk::csv(&r.epochs))?;
            Ok((r.summary, from, to))
        },
    )
    .await??;
    let (summary, from, to) = res;
    anyhow::ensure!(
        summary.solved > 0,
        "aucune époque résolue : {}",
        summary.last_error.clone().unwrap_or_default()
    );
    let state = if summary.paired as f64 >= 0.9 * summary.rover_epochs as f64 {
        "done"
    } else {
        "partial"
    };
    let mut sv = serde_json::to_value(&summary)?;
    sv["reference"] = json!({
        "point": "ARP", "x_m": base_pos[0], "y_m": base_pos[1], "z_m": base_pos[2],
        "source": b.get::<Option<String>, _>("ref_source"), "generation": b.get::<i64, _>("gen"),
        "frame": b.get::<Option<String>, _>("ref_frame"),
        "note": "positions du rover dans le repère de la coordonnée de référence de la base",
    });
    sv["generator"] = json!(concat!("rtkc-hub ", env!("CARGO_PKG_VERSION")));
    sqlx::query(
        "UPDATE ppk_jobs SET state = $2, summary = $3, from_utc = $4, to_utc = $5, finished_at = now() WHERE id = $1",
    )
    .bind(id)
    .bind(state)
    .bind(&sv)
    .bind(from)
    .bind(to)
    .execute(&st.pool)
    .await?;
    Ok(())
}

/// Place unique de calcul PPK dans le back-office.
fn compute_slot() -> &'static tokio::sync::Semaphore {
    static S: std::sync::OnceLock<tokio::sync::Semaphore> = std::sync::OnceLock::new();
    S.get_or_init(|| tokio::sync::Semaphore::new(1))
}

/// Purge des fichiers de travaux au-delà de 24 h (appelée avec celle du RINEX).
pub async fn purge_jobs(st: &AppState) {
    let old: Vec<String> = sqlx::query_scalar(
        "SELECT id FROM ppk_jobs WHERE finished_at < now() - make_interval(hours => $1)",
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
