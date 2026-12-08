//! Mises à jour des stations (contrat 17) : versions publiées, plans par lot et par heure, ce que
//! lit la station et ce qu'elle rapporte.
//!
//!   POST /api/v1/updates/releases            (admin) publier : en-têtes X-Version, X-Edition, X-Arch,
//!                                            X-Notes (facultatif) ; corps = le binaire
//!   GET  /api/v1/updates/releases            (opérateur) ; DELETE …/releases/{id} (admin)
//!   POST /api/v1/updates/rollouts            (opérateur) plan ; GET, GET /{id}, POST /{id}/cancel, /{id}/resume
//!   GET  /api/v1/updates/fleet               effectif par édition, architecture et version
//!   GET  /api/v1/station/update              (jeton de station) 204 ou l'entrée planifiée
//!   GET  /api/v1/station/update/{id}/binary  (jeton de station) le binaire, Range accepté
//!   POST /api/v1/station/update/{id}/report  (jeton de station) état rapporté

use super::station::{instance_id, request_id, Station, StationError};
use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use crate::updates::{self, Plan};
use axum::extract::{FromRequest, Path, State};
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::Json;
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::path::PathBuf;

/// Taille maximale d'un binaire publié.
pub const MAX_RELEASE_BYTES: usize = 256 * 1024 * 1024;

fn sha256_hex(b: &[u8]) -> String {
    ring::digest::digest(&ring::digest::SHA256, b)
        .as_ref()
        .iter()
        .map(|x| format!("{x:02x}"))
        .collect()
}

fn release_path(dir: &std::path::Path, edition: &str, version: &str, arch: &str) -> PathBuf {
    dir.join(edition)
        .join(version)
        .join(arch)
        .join("rtkc-station")
}

fn header<'a>(h: &'a HeaderMap, name: &str) -> Option<&'a str> {
    h.get(name).and_then(|v| v.to_str().ok()).map(str::trim)
}

/// `POST /api/v1/updates/releases` : publication d'une version (binaire en corps).
pub async fn release_create(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    req: axum::extract::Request,
) -> Response {
    // Rôle vérifié avant de lire le corps (audit P-10 du hub C) : un compte sans le rôle
    // reçoit 403 sans que le dépôt (jusqu'à 256 Mio) soit lu ni gardé.
    if let Err(e) = u.require(Role::Admin) {
        return e.into_response();
    }
    let body = match bytes::Bytes::from_request(req, &st).await {
        Ok(b) => b,
        Err(r) => return r.into_response(),
    };
    let r: ApiResult<Json<Value>> = async {
        super::mfa::step_up(&st, &u, &h).await?;
        let version = header(&h, "x-version").unwrap_or("").to_string();
        let edition = header(&h, "x-edition").unwrap_or("station").to_string();
        let arch = header(&h, "x-arch").unwrap_or("").to_string();
        let notes = header(&h, "x-notes")
            .unwrap_or("")
            .chars()
            .take(8192)
            .collect::<String>();
        if !updates::version_ok(&version) {
            return Err(ApiError::BadRequest("X-Version : X.Y.Z[-suffixe]".into()));
        }
        if !updates::EDITIONS.contains(&edition.as_str()) {
            return Err(ApiError::BadRequest("X-Edition : station ou master".into()));
        }
        if !updates::ARCHS.contains(&arch.as_str()) {
            return Err(ApiError::BadRequest(format!(
                "X-Arch : {}",
                updates::ARCHS.join(", ")
            )));
        }
        if body.is_empty() || body.len() > MAX_RELEASE_BYTES {
            return Err(ApiError::BadRequest(format!(
                "binaire vide ou de plus de {MAX_RELEASE_BYTES} octets"
            )));
        }
        if !body.starts_with(b"\x7fELF") {
            return Err(ApiError::BadRequest(
                "le corps n'est pas un exécutable ELF".into(),
            ));
        }
        // Jamais pendant un changement de clé (la version serait signée par l'ancienne), et un seul
        // envoi de la même version à la fois : le contrôle d'existence est sous le verrou (audit du
        // 8/11 : le second envoi écrasait le binaire du premier avant d'échouer à l'enregistrement).
        let _rotation = ROTATION.lock().await;
        let exists = sqlx::query_scalar::<_, bool>(
            "SELECT EXISTS (SELECT 1 FROM update_releases WHERE version = $1 AND edition = $2 AND arch = $3)",
        )
        .bind(&version)
        .bind(&edition)
        .bind(&arch)
        .fetch_one(&st.pool)
        .await?;
        if exists {
            return Err(ApiError::Conflict(
                "cette version est déjà publiée pour cette édition et cette architecture".into(),
            ));
        }
        let sha = sha256_hex(&body);
        let dir = st.cfg.updates_dir.clone();
        let p = release_path(&dir, &edition, &version, &arch);
        let bytes = body.clone();
        let instance = instance_id(&st).await.map_err(|_| ApiError::NotFound)?;
        let published_at = Horodate::now();
        let manifest = updates::manifest(
            &edition,
            &arch,
            &version,
            bytes.len() as u64,
            &sha,
            published_at,
            &instance,
        );
        let m2 = manifest.clone();
        let (signature, public) =
            tokio::task::spawn_blocking(move || -> anyhow::Result<(String, String)> {
                let k = updates::signing_key(&dir)?;
                if let Some(parent) = p.parent() {
                    std::fs::create_dir_all(parent)?;
                }
                let tmp = p.with_extension("part");
                std::fs::write(&tmp, &bytes)?;
                std::fs::rename(&tmp, &p)?;
                Ok((updates::sign(&k, &m2), updates::public_key_string(&k)))
            })
            .await
            .map_err(|e| ApiError::BadRequest(format!("publication : {e}")))?
            .map_err(|e| ApiError::BadRequest(format!("publication : {e}")))?;
        let id: i64 = sqlx::query_scalar(
            "INSERT INTO update_releases (version, edition, arch, size, sha256, notes, manifest, signature, published_at, published_by)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10) RETURNING id",
        )
        .bind(&version)
        .bind(&edition)
        .bind(&arch)
        .bind(body.len() as i64)
        .bind(&sha)
        .bind(&notes)
        .bind(&manifest)
        .bind(&signature)
        .bind(published_at)
        .bind(u.id)
        .fetch_one(&st.pool)
        .await?;
        sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'update_release_published', $2, $3)")
            .bind(u.id)
            .bind(format!("{edition}/{version}/{arch}"))
            .bind(json!({ "release_id": id, "size": body.len(), "sha256": sha }))
            .execute(&st.pool)
            .await?;
        crate::securite::evenement(
            &st,
            "version-station",
            &format!(
                "Version de Station publiée : {edition} {version} ({arch}), par « {} ». Elle peut être déployée sur les stations.",
                u.name
            ),
        )
        .await;
        Ok(Json(json!({
            "id": id, "version": version, "edition": edition, "arch": arch, "size": body.len(),
            "sha256": sha, "manifest": manifest, "signature": signature, "signing_key": public,
        })))
    }
    .await;
    r.into_response()
}

fn release_json(r: &sqlx::postgres::PgRow) -> Value {
    json!({
        "id": r.get::<i64, _>("id"),
        "version": r.get::<String, _>("version"),
        "edition": r.get::<String, _>("edition"),
        "arch": r.get::<String, _>("arch"),
        "size": r.get::<i64, _>("size"),
        "sha256": r.get::<String, _>("sha256"),
        "notes": r.get::<String, _>("notes"),
        "published_at": r.get::<Horodate, _>("published_at"),
        "rollouts": r.try_get::<i64, _>("rollouts").unwrap_or(0),
    })
}

/// `GET /api/v1/updates/releases`.
pub async fn release_list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let rows = sqlx::query(
        "SELECT r.*, (SELECT count(*) FROM update_rollouts o WHERE o.release_id = r.id) AS rollouts
           FROM update_releases r ORDER BY published_at DESC LIMIT 200",
    )
    .fetch_all(&st.pool)
    .await?;
    let key = {
        let dir = st.cfg.updates_dir.clone();
        tokio::task::spawn_blocking(move || {
            updates::signing_key(&dir)
                .map(|k| updates::public_key_string(&k))
                .ok()
        })
        .await
        .ok()
        .flatten()
    };
    let chain = key_rotations(&st).await;
    let changed_at = chain
        .last()
        .map(|r| r["statement"]["rotated_at_utc"].clone());
    Ok(Json(json!({
        "signing_key": key, "key_changes": chain.len(), "key_changed_at": changed_at,
        "releases": rows.iter().map(release_json).collect::<Vec<_>>(),
    })))
}

/// `GET /api/v1/updates/releases/{id}/signed.json` (opérateur) : `{manifest, signature}` tel que
/// l'attend la mise à jour manuelle de la Station (champ « manifeste signé », en-tête
/// `x-update-manifest`). Ne contient ni jeton ni clé privée.
pub async fn release_signed(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Response> {
    u.require(Role::Operator)?;
    let r = sqlx::query(
        "SELECT version, edition, arch, manifest, signature FROM update_releases WHERE id = $1",
    )
    .bind(id)
    .fetch_optional(&st.pool)
    .await?
    .ok_or(ApiError::NotFound)?;
    let body = json!({
        "manifest": r.get::<Value, _>("manifest"),
        "signature": r.get::<String, _>("signature"),
    });
    let name = format!(
        "{}.signed.json",
        release_file_name(
            &r.get::<String, _>("edition"),
            &r.get::<String, _>("version"),
            &r.get::<String, _>("arch")
        )
    );
    Ok(attachment(
        serde_json::to_vec_pretty(&body).unwrap_or_default(),
        "application/json",
        &name,
    ))
}

/// `GET /api/v1/updates/releases/{id}/binary` (opérateur) : le binaire publié, pour une station
/// mise à jour à la main (hors tunnel, ou sans plan), avec son manifeste signé ci-dessus.
pub async fn release_binary(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Response> {
    u.require(Role::Operator)?;
    let r = sqlx::query("SELECT version, edition, arch FROM update_releases WHERE id = $1")
        .bind(id)
        .fetch_optional(&st.pool)
        .await?
        .ok_or(ApiError::NotFound)?;
    let (ed, ver, arch) = (
        r.get::<String, _>("edition"),
        r.get::<String, _>("version"),
        r.get::<String, _>("arch"),
    );
    let bytes = tokio::fs::read(release_path(&st.cfg.updates_dir, &ed, &ver, &arch))
        .await
        .map_err(|_| ApiError::NotFound)?;
    Ok(attachment(
        bytes,
        "application/octet-stream",
        &release_file_name(&ed, &ver, &arch),
    ))
}

fn release_file_name(edition: &str, version: &str, arch: &str) -> String {
    let clean = |s: &str| -> String {
        s.chars()
            .map(|c| {
                if c.is_ascii_alphanumeric() || matches!(c, '.' | '_' | '-') {
                    c
                } else {
                    '_'
                }
            })
            .collect()
    };
    format!(
        "rtkc-station-{}-{}-{}",
        clean(edition),
        clean(version),
        clean(arch)
    )
}

fn attachment(body: Vec<u8>, ctype: &'static str, name: &str) -> Response {
    let mut r = (StatusCode::OK, body).into_response();
    let h = r.headers_mut();
    h.insert("content-type", HeaderValue::from_static(ctype));
    if let Ok(v) = HeaderValue::from_str(&format!("attachment; filename=\"{name}\"")) {
        h.insert("content-disposition", v);
    }
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    r
}

/// `DELETE /api/v1/updates/releases/{id}` : refusé si un plan non terminé la vise.
pub async fn release_delete(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let active = sqlx::query_scalar::<_, bool>(
        "SELECT EXISTS (SELECT 1 FROM update_rollouts WHERE release_id = $1 AND state IN ('planned', 'running', 'paused'))",
    )
    .bind(id)
    .fetch_one(&st.pool)
    .await?;
    if active {
        return Err(ApiError::Conflict(
            "un plan en cours vise cette version".into(),
        ));
    }
    let r =
        sqlx::query("DELETE FROM update_releases WHERE id = $1 RETURNING version, edition, arch")
            .bind(id)
            .fetch_optional(&st.pool)
            .await?
            .ok_or(ApiError::NotFound)?;
    let p = release_path(
        &st.cfg.updates_dir,
        &r.get::<String, _>("edition"),
        &r.get::<String, _>("version"),
        &r.get::<String, _>("arch"),
    );
    let _ = tokio::fs::remove_file(&p).await;
    Ok(Json(json!({ "deleted": id })))
}

#[derive(Deserialize)]
pub struct Select {
    #[serde(default)]
    mountpoints: Vec<String>,
    #[serde(default)]
    network: Option<String>,
    #[serde(default)]
    all: bool,
}

#[derive(Deserialize)]
pub struct NewRollout {
    release_id: i64,
    #[serde(default)]
    name: Option<String>,
    select: Select,
    #[serde(flatten)]
    plan: Plan,
    #[serde(default)]
    max_failures: Option<i32>,
}

/// Stations visées : actives ou dégradées, du bon réseau ou de la liste, dont la version
/// déclarée (métadonnées ou confirmation) a la même édition et la même architecture, ou n'est
/// pas connue (la station tranchera par ses préconditions).
async fn candidates(
    st: &AppState,
    s: &Select,
    edition: &str,
    arch: &str,
) -> Result<Vec<String>, sqlx::Error> {
    let rows = sqlx::query(
        "SELECT b.mountpoint, v.edition, v.arch FROM bases b
           LEFT JOIN station_versions v ON v.mountpoint = b.mountpoint
          WHERE b.origin = 'local' AND b.state IN ('active', 'degraded')
            AND ($1 OR b.mountpoint = ANY($2) OR ($3::text IS NOT NULL AND b.network = $3))
          ORDER BY b.mountpoint",
    )
    .bind(s.all)
    .bind(&s.mountpoints)
    .bind(&s.network)
    .fetch_all(&st.pool)
    .await?;
    Ok(rows
        .iter()
        .filter(|r| {
            let e: Option<String> = r.get("edition");
            let a: Option<String> = r.get("arch");
            e.as_deref().is_none_or(|x| x == edition) && a.as_deref().is_none_or(|x| x == arch)
        })
        .map(|r| r.get::<String, _>("mountpoint"))
        .collect())
}

/// `POST /api/v1/updates/rollouts` : nouveau plan ; les entrées par station sont créées tout de suite.
pub async fn rollout_create(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Body(b): Body<NewRollout>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let rel = sqlx::query("SELECT version, edition, arch FROM update_releases WHERE id = $1")
        .bind(b.release_id)
        .fetch_optional(&st.pool)
        .await?
        .ok_or_else(|| ApiError::BadRequest("version publiée inconnue".into()))?;
    let (version, edition, arch): (String, String, String) =
        (rel.get("version"), rel.get("edition"), rel.get("arch"));
    let mps = candidates(&st, &b.select, &edition, &arch).await?;
    if mps.is_empty() {
        return Err(ApiError::BadRequest(
            "aucune station visée (actives ou dégradées, locales, même édition et architecture)"
                .into(),
        ));
    }
    let max_failures = b.max_failures.unwrap_or(2).clamp(0, 1000);
    let name = b
        .name
        .clone()
        .filter(|n| !n.trim().is_empty())
        .unwrap_or_else(|| format!("{version} ({edition}, {arch})"))
        .chars()
        .take(120)
        .collect::<String>();
    let plan_json = serde_json::to_value(&b.plan).unwrap_or(Value::Null);
    let mut tx = st.pool.begin().await?;
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO update_rollouts (release_id, name, plan, max_failures, created_by) VALUES ($1, $2, $3, $4, $5) RETURNING id",
    )
    .bind(b.release_id)
    .bind(&name)
    .bind(&plan_json)
    .bind(max_failures)
    .bind(u.id)
    .fetch_one(&mut *tx)
    .await?;
    let slots = updates::assign(&b.plan, &mps, id as u64).map_err(ApiError::BadRequest)?;
    for s in &slots {
        sqlx::query(
            "INSERT INTO station_updates (rollout_id, release_id, mountpoint, batch, not_before, not_after) VALUES ($1, $2, $3, $4, $5, $6)",
        )
        .bind(id)
        .bind(b.release_id)
        .bind(&s.mountpoint)
        .bind(s.batch as i32)
        .bind(s.not_before)
        .bind(s.not_after)
        .execute(&mut *tx)
        .await?;
        sqlx::query("SELECT station_event($1, 'update_planned', 'info', $2, $3)")
            .bind(&s.mountpoint)
            .bind(format!("mise à jour planifiée : {version} entre {} et {}", s.not_before.format("%d/%m %H:%M"), s.not_after.format("%H:%M")))
            .bind(json!({ "version": version, "not_before_utc": s.not_before, "not_after_utc": s.not_after, "rollout_id": id }))
            .execute(&mut *tx)
            .await?;
    }
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'update_rollout_created', $2, $3)")
        .bind(u.id)
        .bind(&name)
        .bind(json!({ "rollout_id": id, "release_id": b.release_id, "stations": slots.len(), "batches": b.plan.batches.len() }))
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    rollout_get(State(st), u, Path(id)).await
}

async fn rollout_json(st: &AppState, id: i64) -> ApiResult<Value> {
    let r = sqlx::query(
        "SELECT o.*, r.version, r.edition, r.arch FROM update_rollouts o JOIN update_releases r ON r.id = o.release_id WHERE o.id = $1",
    )
    .bind(id)
    .fetch_optional(&st.pool)
    .await?
    .ok_or(ApiError::NotFound)?;
    let rows = sqlx::query(
        "SELECT id, mountpoint, batch, not_before, not_after, state, reason, served_at, reported_at, duration_s, stream_gap_s
           FROM station_updates WHERE rollout_id = $1 ORDER BY batch, mountpoint",
    )
    .bind(id)
    .fetch_all(&st.pool)
    .await?;
    let stations: Vec<Value> = rows
        .iter()
        .map(|x| {
            json!({
                "id": x.get::<i64, _>("id"), "mountpoint": x.get::<String, _>("mountpoint"),
                "batch": x.get::<i32, _>("batch"), "not_before_utc": x.get::<Horodate, _>("not_before"),
                "not_after_utc": x.get::<Horodate, _>("not_after"), "state": x.get::<String, _>("state"),
                "reason": x.get::<Option<String>, _>("reason"), "served_at": x.get::<Option<Horodate>, _>("served_at"),
                "reported_at": x.get::<Option<Horodate>, _>("reported_at"),
                "duration_s": x.get::<Option<f64>, _>("duration_s"), "stream_gap_s": x.get::<Option<f64>, _>("stream_gap_s"),
            })
        })
        .collect();
    let mut counts = serde_json::Map::new();
    for s in &stations {
        let k = s["state"].as_str().unwrap_or("").to_string();
        let n = counts.get(&k).and_then(Value::as_i64).unwrap_or(0) + 1;
        counts.insert(k, json!(n));
    }
    Ok(json!({
        "id": id, "name": r.get::<String, _>("name"), "state": r.get::<String, _>("state"),
        "release": { "id": r.get::<i64, _>("release_id"), "version": r.get::<String, _>("version"),
                     "edition": r.get::<String, _>("edition"), "arch": r.get::<String, _>("arch") },
        "plan": r.get::<Value, _>("plan"), "max_failures": r.get::<i32, _>("max_failures"),
        "failures": r.get::<i32, _>("failures"), "created_at": r.get::<Horodate, _>("created_at"),
        "counts": counts, "stations": stations,
    }))
}

/// `GET /api/v1/updates/rollouts/{id}`.
pub async fn rollout_get(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    Ok(Json(rollout_json(&st, id).await?))
}

/// `GET /api/v1/updates/rollouts`.
pub async fn rollout_list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let rows = sqlx::query(
        "SELECT o.id, o.name, o.state, o.failures, o.max_failures, o.created_at, r.version, r.edition, r.arch,
                (SELECT count(*) FROM station_updates s WHERE s.rollout_id = o.id) AS n,
                (SELECT count(*) FROM station_updates s WHERE s.rollout_id = o.id AND s.state = 'confirmed') AS confirmed
           FROM update_rollouts o JOIN update_releases r ON r.id = o.release_id ORDER BY o.created_at DESC LIMIT 100",
    )
    .fetch_all(&st.pool)
    .await?;
    Ok(Json(json!(rows
        .iter()
        .map(|r| json!({
            "id": r.get::<i64, _>("id"), "name": r.get::<String, _>("name"), "state": r.get::<String, _>("state"),
            "version": r.get::<String, _>("version"), "edition": r.get::<String, _>("edition"), "arch": r.get::<String, _>("arch"),
            "failures": r.get::<i32, _>("failures"), "max_failures": r.get::<i32, _>("max_failures"),
            "stations": r.get::<i64, _>("n"), "confirmed": r.get::<i64, _>("confirmed"),
            "created_at": r.get::<Horodate, _>("created_at"),
        }))
        .collect::<Vec<_>>())))
}

async fn set_rollout_state(
    st: &AppState,
    u: &AuthUser,
    id: i64,
    to: &str,
    from: &[&str],
) -> ApiResult<Json<Value>> {
    let n = sqlx::query("UPDATE update_rollouts SET state = $2, updated_at = now() WHERE id = $1 AND state = ANY($3)")
        .bind(id)
        .bind(to)
        .bind(from)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::Conflict(
            "plan introuvable ou dans un état qui ne le permet pas".into(),
        ));
    }
    if to == "cancelled" {
        sqlx::query("UPDATE station_updates SET state = 'cancelled', updated_at = now() WHERE rollout_id = $1 AND state IN ('planned', 'served', 'skipped')")
            .bind(id)
            .execute(&st.pool)
            .await?;
    }
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), $2, $3, '{}'::jsonb)")
        .bind(u.id)
        .bind(format!("update_rollout_{to}"))
        .bind(id.to_string())
        .execute(&st.pool)
        .await?;
    Ok(Json(rollout_json(st, id).await?))
}

/// `POST /api/v1/updates/rollouts/{id}/cancel`.
pub async fn rollout_cancel(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    set_rollout_state(&st, &u, id, "cancelled", &["planned", "running", "paused"]).await
}

/// `POST /api/v1/updates/rollouts/{id}/resume` : reprise après pause (compteur d'échecs remis à zéro).
pub async fn rollout_resume(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    sqlx::query("UPDATE update_rollouts SET failures = 0 WHERE id = $1 AND state = 'paused'")
        .bind(id)
        .execute(&st.pool)
        .await?;
    set_rollout_state(&st, &u, id, "running", &["paused"]).await
}

/// `GET /api/v1/updates/fleet` : effectif par édition, architecture et version.
pub async fn fleet(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let rows = sqlx::query(
        "SELECT COALESCE(edition, '?') AS edition, COALESCE(arch, '?') AS arch, COALESCE(version, '?') AS version,
                count(*) AS n, max(v.updated_at) AS updated_at
           FROM station_versions v JOIN bases b ON b.mountpoint = v.mountpoint AND b.state <> 'archived'
          GROUP BY 1, 2, 3 ORDER BY 1, 2, 3",
    )
    .fetch_all(&st.pool)
    .await?;
    Ok(Json(json!(rows
        .iter()
        .map(|r| json!({
            "edition": r.get::<String, _>("edition"), "arch": r.get::<String, _>("arch"),
            "version": r.get::<String, _>("version"), "stations": r.get::<i64, _>("n"),
            "updated_at": r.get::<Option<Horodate>, _>("updated_at"),
        }))
        .collect::<Vec<_>>())))
}

/// Clé publique de signature (`ed25519:<base64>`), lue une fois ; `None` si le dépôt est
/// inaccessible (le hub ne signe rien et les stations n'installent rien).
/// Clé publique en service, gardée en mémoire ; renouvelée par `rotate_key`.
static PUBLIC_KEY: std::sync::RwLock<Option<String>> = std::sync::RwLock::new(None);

pub async fn public_key(st: &AppState) -> Option<String> {
    if let Some(k) = PUBLIC_KEY.read().ok().and_then(|g| g.clone()) {
        return Some(k);
    }
    // Dernière clé déclarée : un changement enregistré mais pas mis en service (arrêt entre les
    // deux) est terminé au premier usage après le démarrage. Seulement si aucun changement ni
    // aucune publication n'est en cours (`try_lock` : jamais d'attente sur un verrou déjà tenu
    // par l'appelant).
    let declared: Option<String> =
        sqlx::query_scalar("SELECT new_key FROM update_key_rotations ORDER BY seq DESC LIMIT 1")
            .fetch_optional(&st.pool)
            .await
            .ok()
            .flatten();
    let guard = ROTATION.try_lock().ok();
    let recover = guard.is_some();
    let dir = st.cfg.updates_dir.clone();
    let k = tokio::task::spawn_blocking(move || {
        if recover {
            match updates::recover_rotation(&dir, declared.as_deref()) {
                Ok(true) => {
                    tracing::warn!("clé de publication déclarée mise en service au démarrage")
                }
                Ok(false) => {}
                Err(e) => tracing::warn!("mises à jour : reprise d'un changement de clé : {e:#}"),
            }
        }
        updates::signing_key(&dir)
            .map(|k| updates::public_key_string(&k))
            .map_err(|e| tracing::warn!("mises à jour : clé de signature : {e:#}"))
            .ok()
    })
    .await
    .ok()
    .flatten();
    drop(guard);
    if let (Some(v), Ok(mut g)) = (&k, PUBLIC_KEY.write()) {
        // Jamais par-dessus une clé posée entre-temps (audit du 8/11 : course avec rotate_key).
        if g.is_none() {
            *g = Some(v.clone());
        }
    }
    k
}

/// Déclarations de changement de clé, de la plus ancienne à la plus récente (`/meta`).
pub async fn key_rotations(st: &AppState) -> Vec<Value> {
    sqlx::query_scalar::<_, Value>(
        "SELECT json_build_object('statement', statement, 'signature_old', signature_old,
                'signature_new', signature_new)::jsonb FROM update_key_rotations ORDER BY seq",
    )
    .fetch_all(&st.pool)
    .await
    .unwrap_or_default()
}

/// Un seul changement de clé à la fois (et pas pendant une signature de ce module).
pub(crate) static ROTATION: tokio::sync::Mutex<()> = tokio::sync::Mutex::const_new(());

#[derive(Deserialize)]
pub struct RotateKey {
    #[serde(default)]
    reason: String,
    /// Confirmation explicite : la Station ne suit pas encore la chaîne des déclarations (contrat
    /// 17 § 17.7 bis à réaliser côté Station). Sans elle, chaque station dont la clé est épinglée
    /// refuse les ordres firmware et les mises à jour jusqu'à une correction à la main.
    #[serde(default)]
    force: bool,
}

/// `POST /api/v1/updates/signing-key/rotate` (administrateur, double authentification) : nouvelle
/// clé de publication. Déclaration signée par l'ancienne et la nouvelle clé (publiée dans
/// `/meta`), versions et firmwares re-signés, événement `update_key_rotation` à chaque base.
pub async fn rotate_key(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: HeaderMap,
    crate::error::Body(b): crate::error::Body<RotateKey>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    if !b.force {
        return Err(ApiError::Conflict(
            "les stations ne suivent pas encore un changement de clé : chacune devra recevoir la nouvelle clé à la main ({\"force\": true} pour confirmer)".into(),
        ));
    }
    let reason: String = b.reason.trim().chars().take(300).collect();
    let _guard = ROTATION.lock().await;
    let instance = instance_id(&st).await.map_err(|_| ApiError::NotFound)?;
    let seq: i64 = sqlx::query_scalar("SELECT COALESCE(max(seq), 0) + 1 FROM update_key_rotations")
        .fetch_one(&st.pool)
        .await?;
    let releases: Vec<(i64, Value)> = sqlx::query_as("SELECT id, manifest FROM update_releases")
        .fetch_all(&st.pool)
        .await?;
    let firmwares: Vec<(i64, Value)> =
        sqlx::query_as("SELECT id, manifest FROM receiver_firmwares")
            .fetch_all(&st.pool)
            .await?;
    let dir = st.cfg.updates_dir.clone();
    let now = Horodate::now();
    let stamp = now.format("%Y%m%dT%H%M%SZ");
    // Clés et signatures hors de la boucle asynchrone. La nouvelle clé est seulement préparée :
    // elle n'entre en service qu'après l'enregistrement de la déclaration (sinon un arrêt entre
    // les deux laisserait une clé en service qu'aucune déclaration ne relie à l'ancienne).
    let stamp2 = stamp.clone();
    let (rotation, rel_sigs, fw_sigs, staged) =
        tokio::task::spawn_blocking(move || -> anyhow::Result<_> {
            let old = updates::signing_key(&dir)?;
            let pkcs8 = updates::generate_pkcs8()?;
            let new = ring::signature::Ed25519KeyPair::from_pkcs8(&pkcs8)
                .map_err(|_| anyhow::anyhow!("nouvelle clé illisible"))?;
            let rotation = updates::rotation_statement(&old, &new, &instance, seq, now);
            let rel: Vec<(i64, String)> = releases
                .iter()
                .map(|(id, m)| (*id, updates::sign(&new, m)))
                .collect();
            let fw: Vec<(i64, String)> = firmwares
                .iter()
                .map(|(id, m)| (*id, updates::sign(&new, m)))
                .collect();
            let staged = updates::stage_rotation(&dir, &pkcs8, &stamp2)?;
            Ok((rotation, rel, fw, staged))
        })
        .await
        .map_err(|e| anyhow::anyhow!("{e}"))??;
    let st2 = rotation["statement"].clone();
    let saved: Result<i64, sqlx::Error> = async {
        let mut tx = st.pool.begin().await?;
        sqlx::query(
            "INSERT INTO update_key_rotations (seq, old_key, new_key, statement, signature_old, signature_new, reason, rotated_by)
             VALUES ($1, $2, $3, $4, $5, $6, $7, NULLIF($8, 0))",
        )
        .bind(seq)
        .bind(st2["old_key"].as_str())
        .bind(st2["new_key"].as_str())
        .bind(&st2)
        .bind(rotation["signature_old"].as_str())
        .bind(rotation["signature_new"].as_str())
        .bind(&reason)
        .bind(u.id)
        .execute(&mut *tx)
        .await?;
        for (id, sig) in &rel_sigs {
            sqlx::query("UPDATE update_releases SET signature = $2 WHERE id = $1")
                .bind(id)
                .bind(sig)
                .execute(&mut *tx)
                .await?;
        }
        for (id, sig) in &fw_sigs {
            sqlx::query("UPDATE receiver_firmwares SET signature = $2 WHERE id = $1")
                .bind(id)
                .bind(sig)
                .execute(&mut *tx)
                .await?;
        }
        let n: i64 = sqlx::query_scalar(
            "SELECT count(station_event(mountpoint, 'update_key_rotation', 'warning', $1, $2))
               FROM bases WHERE state <> 'archived'",
        )
        .bind(format!(
            "clé de publication du hub changée ({}) : la station suit la déclaration signée par l'ancienne clé",
            if reason.is_empty() { "sans motif donné" } else { reason.as_str() }
        ))
        .bind(&rotation)
        .fetch_one(&mut *tx)
        .await?;
        sqlx::query(
            "INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'update_key_rotated', '*', $2)",
        )
        .bind(u.id)
        .bind(json!({ "seq": seq, "old_key": st2["old_key"], "new_key": st2["new_key"], "reason": reason }))
        .execute(&mut *tx)
        .await?;
        tx.commit().await?;
        Ok(n)
    }
    .await;
    let notified = match saved {
        Ok(n) => n,
        Err(e) => {
            // Rien d'enregistré : la clé préparée est retirée, l'ancienne n'a jamais quitté le service.
            let _ = tokio::fs::remove_file(&staged).await;
            tracing::error!("changement de clé non enregistré ({e}) ; ancienne clé gardée");
            return Err(e.into());
        }
    };
    let dir = st.cfg.updates_dir.clone();
    let committed =
        tokio::task::spawn_blocking(move || updates::commit_rotation(&dir, &staged, &stamp))
            .await
            .map_err(|e| anyhow::anyhow!("{e}"))?;
    if let Err(e) = committed {
        // Déclaration enregistrée, clé préparée gardée : le prochain démarrage la met en service.
        tracing::error!("changement de clé enregistré mais clé non mise en service ({e:#}) : redémarrer le back-office");
        return Err(anyhow::anyhow!(
            "clé enregistrée mais non mise en service : redémarrer le back-office"
        )
        .into());
    }
    if let Ok(mut g) = PUBLIC_KEY.write() {
        *g = st2["new_key"].as_str().map(str::to_string);
    }
    tracing::warn!(
        "clé de publication changée (déclaration n° {seq}) ; {notified} base(s) averties"
    );
    Ok(Json(json!({
        "seq": seq, "old_key": st2["old_key"], "new_key": st2["new_key"], "rotation": rotation,
        "releases_resigned": rel_sigs.len(), "firmwares_resigned": fw_sigs.len(), "bases_notified": notified,
    })))
}

// ---------------------------------------------------------------------------------------------
// Côté station

fn sreply(status: StatusCode, v: Value) -> Response {
    let rid = request_id();
    let mut r = (status, v.to_string()).into_response();
    let h = r.headers_mut();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    if let Ok(x) = HeaderValue::from_str(&rid) {
        h.insert("x-request-id", x);
    }
    r
}

/// Entrée planifiée pour une station, servable maintenant : plan en cours (ou planifié, qu'elle
/// fait passer à `running`), entrée non terminée, dans sa fenêtre ou avant.
async fn current_entry(
    st: &AppState,
    mp: &str,
) -> Result<Option<sqlx::postgres::PgRow>, sqlx::Error> {
    sqlx::query(
        "SELECT s.id, s.rollout_id, s.release_id, s.not_before, s.not_after, s.state, o.state AS rollout_state,
                r.version, r.edition, r.arch, r.size, r.sha256, r.notes, r.manifest, r.signature
           FROM station_updates s
           JOIN update_rollouts o ON o.id = s.rollout_id
           JOIN update_releases r ON r.id = s.release_id
          WHERE s.mountpoint = $1 AND s.state IN ('planned', 'served', 'skipped', 'downloading')
            AND o.state IN ('planned', 'running') AND s.not_after > now()
          ORDER BY s.not_before LIMIT 1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await
}

/// `GET /api/v1/station/update` (document 17.4).
pub async fn station_update(
    State(st): State<AppState>,
    s: Station,
) -> Result<Response, StationError> {
    s.require("status:read")?;
    s.require_vpn(&st)?;
    let Some(e) = current_entry(&st, &s.mountpoint).await? else {
        return Ok(StatusCode::NO_CONTENT.into_response());
    };
    let id: i64 = e.get("id");
    let rollout_id: i64 = e.get("rollout_id");
    if e.get::<String, _>("state") == "planned" {
        sqlx::query("UPDATE station_updates SET state = 'served', served_at = now(), updated_at = now() WHERE id = $1 AND state = 'planned'")
            .bind(id)
            .execute(&st.pool)
            .await?;
    }
    sqlx::query("UPDATE update_rollouts SET state = 'running', updated_at = now() WHERE id = $1 AND state = 'planned'")
        .bind(rollout_id)
        .execute(&st.pool)
        .await?;
    Ok(sreply(
        StatusCode::OK,
        json!({
            "update_id": id, "rollout_id": rollout_id,
            "release": {
                "version": e.get::<String, _>("version"), "edition": e.get::<String, _>("edition"),
                "arch": e.get::<String, _>("arch"), "size": e.get::<i64, _>("size"),
                "sha256": e.get::<String, _>("sha256"), "notes": e.get::<String, _>("notes"),
                "url": format!("/api/v1/station/update/{id}/binary"),
                "manifest": e.get::<Value, _>("manifest"), "signature": e.get::<String, _>("signature"),
            },
            "not_before_utc": e.get::<Horodate, _>("not_before"),
            "not_after_utc": e.get::<Horodate, _>("not_after"),
            "confirm_within_s": updates::CONFIRM_WITHIN_S, "time_scale": "UTC",
        }),
    ))
}

/// `GET /api/v1/station/update/{id}/binary` : le binaire, à la station visée seulement.
pub async fn station_binary(
    State(st): State<AppState>,
    s: Station,
    Path(id): Path<i64>,
    h: HeaderMap,
) -> Result<Response, StationError> {
    s.require("status:read")?;
    s.require_vpn(&st)?;
    let Some(e) = sqlx::query(
        "SELECT r.version, r.edition, r.arch, r.size, r.sha256 FROM station_updates s JOIN update_releases r ON r.id = s.release_id
          WHERE s.id = $1 AND s.mountpoint = $2 AND s.state NOT IN ('cancelled')",
    )
    .bind(id)
    .bind(&s.mountpoint)
    .fetch_optional(&st.pool)
    .await?
    else {
        return Err(StationError::new(StatusCode::NOT_FOUND, "not_found", "mise à jour inconnue pour cette station"));
    };
    let p = release_path(
        &st.cfg.updates_dir,
        &e.get::<String, _>("edition"),
        &e.get::<String, _>("version"),
        &e.get::<String, _>("arch"),
    );
    let bytes = tokio::fs::read(&p).await.map_err(|_| {
        StationError::new(
            StatusCode::NOT_FOUND,
            "binary_missing",
            "binaire absent du dépôt du hub",
        )
    })?;
    sqlx::query("UPDATE station_updates SET state = 'downloading', updated_at = now() WHERE id = $1 AND state IN ('planned', 'served', 'skipped')")
        .bind(id)
        .execute(&st.pool)
        .await?;
    let etag = format!("\"{}\"", &e.get::<String, _>("sha256")[..24]);
    let total = bytes.len();
    // Reprise : `Range: bytes=start-` (une seule plage, du début demandé à la fin).
    let start = h
        .get("range")
        .and_then(|v| v.to_str().ok())
        .and_then(|v| v.strip_prefix("bytes="))
        .and_then(|v| v.split('-').next())
        .and_then(|v| v.parse::<usize>().ok())
        .filter(|s| *s < total);
    let (status, body) = match start {
        Some(s0) if s0 > 0 => (StatusCode::PARTIAL_CONTENT, bytes[s0..].to_vec()),
        _ => (StatusCode::OK, bytes),
    };
    let mut r = (status, body).into_response();
    let hd = r.headers_mut();
    hd.insert(
        "content-type",
        HeaderValue::from_static("application/octet-stream"),
    );
    hd.insert("accept-ranges", HeaderValue::from_static("bytes"));
    if let Ok(v) = HeaderValue::from_str(&etag) {
        hd.insert("etag", v);
    }
    if let Some(s0) = start.filter(|s| *s > 0) {
        if let Ok(v) = HeaderValue::from_str(&format!("bytes {s0}-{}/{total}", total - 1)) {
            hd.insert("content-range", v);
        }
    }
    Ok(r)
}

#[derive(Deserialize)]
pub struct Report {
    state: String,
    #[serde(default)]
    version: Option<String>,
    #[serde(default)]
    reason: Option<String>,
    #[serde(default)]
    duration_s: Option<f64>,
    #[serde(default)]
    stream_gap_s: Option<f64>,
}

/// `POST /api/v1/station/update/{id}/report` (document 17.6).
pub async fn station_report(
    State(st): State<AppState>,
    s: Station,
    Path(id): Path<i64>,
    Json(b): Json<Report>,
) -> Result<Response, StationError> {
    s.require("telemetry:write")?;
    s.require_vpn(&st)?;
    const STATES: [&str; 6] = [
        "downloading",
        "applied",
        "confirmed",
        "failed",
        "rolled_back",
        "skipped",
    ];
    if !STATES.contains(&b.state.as_str()) {
        return Err(StationError::new(
            StatusCode::UNPROCESSABLE_ENTITY,
            "state",
            "state : downloading, applied, confirmed, failed, rolled_back ou skipped",
        ));
    }
    let reason: Option<String> = b.reason.as_deref().map(|r| r.chars().take(500).collect());
    let Some(e) = sqlx::query(
        "SELECT s.rollout_id, s.release_id, s.state, s.served_at, r.version, r.edition, r.arch
           FROM station_updates s JOIN update_releases r ON r.id = s.release_id WHERE s.id = $1 AND s.mountpoint = $2",
    )
    .bind(id)
    .bind(&s.mountpoint)
    .fetch_optional(&st.pool)
    .await?
    else {
        return Err(StationError::new(StatusCode::NOT_FOUND, "not_found", "mise à jour inconnue pour cette station"));
    };
    let before: String = e.get("state");
    let terminal = matches!(
        before.as_str(),
        "confirmed" | "failed" | "rolled_back" | "cancelled"
    );
    let replayed = terminal && before == b.state;
    if terminal && !replayed {
        return Err(StationError::new(
            StatusCode::CONFLICT,
            "state_final",
            format!("mise à jour déjà {before}"),
        ));
    }
    let rollout_id: i64 = e.get("rollout_id");
    let mut tx = st.pool.begin().await?;
    if !replayed {
        sqlx::query(
            "UPDATE station_updates SET state = $2, reason = $3, reported_at = now(), duration_s = $4, stream_gap_s = $5, updated_at = now() WHERE id = $1",
        )
        .bind(id)
        .bind(&b.state)
        .bind(&reason)
        .bind(b.duration_s)
        .bind(b.stream_gap_s)
        .execute(&mut *tx)
        .await?;
        if b.state == "confirmed" {
            sqlx::query(
                "INSERT INTO station_versions (mountpoint, edition, arch, version, source, updated_at) VALUES ($1, $2, $3, $4, 'confirmed', now())
                 ON CONFLICT (mountpoint) DO UPDATE SET edition = EXCLUDED.edition, arch = EXCLUDED.arch, version = EXCLUDED.version, source = 'confirmed', updated_at = now()",
            )
            .bind(&s.mountpoint)
            .bind(e.get::<String, _>("edition"))
            .bind(e.get::<String, _>("arch"))
            .bind(b.version.clone().unwrap_or_else(|| e.get::<String, _>("version")))
            .execute(&mut *tx)
            .await?;
        }
        if updates::is_failure(&b.state) {
            let r = sqlx::query("UPDATE update_rollouts SET failures = failures + 1, updated_at = now() WHERE id = $1 RETURNING failures, max_failures, state")
                .bind(rollout_id)
                .fetch_one(&mut *tx)
                .await?;
            if r.get::<i32, _>("failures") > r.get::<i32, _>("max_failures")
                && r.get::<String, _>("state") == "running"
            {
                sqlx::query(
                    "UPDATE update_rollouts SET state = 'paused', updated_at = now() WHERE id = $1",
                )
                .bind(rollout_id)
                .execute(&mut *tx)
                .await?;
            }
        }
        // Plan terminé quand plus aucune entrée n'est en attente.
        sqlx::query(
            "UPDATE update_rollouts SET state = 'done', updated_at = now() WHERE id = $1 AND state = 'running'
               AND NOT EXISTS (SELECT 1 FROM station_updates WHERE rollout_id = $1 AND state IN ('planned', 'served', 'skipped', 'downloading', 'applied'))",
        )
        .bind(rollout_id)
        .execute(&mut *tx)
        .await?;
        let sev = if updates::is_failure(&b.state) {
            "warning"
        } else {
            "info"
        };
        sqlx::query("SELECT station_event($1, 'update_reported', $2, $3, $4)")
            .bind(&s.mountpoint)
            .bind(sev)
            .bind(format!("mise à jour {} : {}{}", e.get::<String, _>("version"), b.state, reason.as_deref().map(|r| format!(" ({r})")).unwrap_or_default()))
            .bind(json!({ "update_id": id, "state": b.state, "version": e.get::<String, _>("version"), "reason": reason }))
            .execute(&mut *tx)
            .await?;
    }
    tx.commit().await?;
    Ok(sreply(
        StatusCode::ACCEPTED,
        json!({ "accepted": true, "replayed": replayed, "state": b.state }),
    ))
}
