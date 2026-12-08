//! Firmwares des récepteurs (contrat 18) : dépôt sur le hub, ordres de mise à jour par base, ce que
//! lit et rapporte la Station. Jamais automatique : un administrateur dépose le fichier et passe
//! l'ordre ; la Station ne l'exécute que si son propriétaire l'a permis (`receiver_updates = true`)
//! et que son jeton porte la portée `receiver:update` ; les routes de station passent par le
//! tunnel WireGuard (même garde que le contrat 17).
//!
//!   POST   /api/v1/receivers/firmwares/upload   (admin) en-têtes X-Brand, X-Product, X-Version,
//!                                               X-File-Name, X-Notes ; corps = le fichier
//!   GET    /api/v1/receivers/firmwares          (opérateur)
//!   DELETE /api/v1/receivers/firmwares/{id}     (admin) refusé si un ordre en cours le vise
//!   POST   /api/v1/receivers/updates            (admin) {firmware_id, mountpoints, not_before_utc?, window_min?}
//!   GET    /api/v1/receivers/updates            (opérateur) ?mountpoint=…&limit=…
//!   POST   /api/v1/receivers/updates/{id}/cancel (admin)
//!   GET    /api/v1/station/receiver-update      (station, receiver:update) 204 ou l'ordre en cours
//!   GET    /api/v1/station/receiver-update/{id}/file   (station) le fichier
//!   POST   /api/v1/station/receiver-update/{id}/report (station) état rapporté

use super::station::{Station, StationError};
use crate::alerts::{self, Level};
use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use crate::updates;
use axum::extract::{FromRequest, Path, Query, State};
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::Json;
use horodate::{Duration, Horodate};
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::path::PathBuf;

/// Taille maximale d'un fichier de firmware déposé.
pub const MAX_FIRMWARE_BYTES: usize = 128 * 1024 * 1024;
pub const BRANDS: [&str; 2] = ["septentrio", "unicore"];
/// États qu'une Station peut rapporter.
const REPORTED: [&str; 5] = ["downloading", "running", "installed", "failed", "refused"];

fn sha256_hex(b: &[u8]) -> String {
    ring::digest::digest(&ring::digest::SHA256, b)
        .as_ref()
        .iter()
        .map(|x| format!("{x:02x}"))
        .collect()
}

fn header<'a>(h: &'a HeaderMap, name: &str) -> Option<&'a str> {
    h.get(name).and_then(|v| v.to_str().ok()).map(str::trim)
}

/// Nom court sûr : lettres, chiffres, « . », « _ », « - » (1 à 64).
fn token_ok(s: &str, max: usize) -> bool {
    !s.is_empty()
        && s.len() <= max
        && s.chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | '_' | '-'))
}

/// Produit inscrit dans l'en-tête d'un paquet Unicore (`A5 A4 A3 A2`, nom à 0x9C).
pub fn unicore_product(b: &[u8]) -> Option<String> {
    if b.len() < 0xC0 || b[..4] != [0xA5, 0xA4, 0xA3, 0xA2] {
        return None;
    }
    let name = &b[0x9C..0xC0];
    let end = name.iter().position(|&x| x == 0)?;
    let s = std::str::from_utf8(&name[..end]).ok()?;
    (!s.is_empty() && s.chars().all(|c| c.is_ascii_alphanumeric())).then(|| s.to_string())
}

/// Vérifie un dépôt ; rend le produit retenu.
pub fn check_upload(
    brand: &str,
    product: Option<&str>,
    version: &str,
    file_name: &str,
    body: &[u8],
) -> Result<String, String> {
    if !BRANDS.contains(&brand) {
        return Err(
            "X-Brand : septentrio ou unicore (u-blox : firmware fermé, voir le contrat 18)".into(),
        );
    }
    if !token_ok(version, 40) {
        return Err(
            "X-Version : version attendue après installation (lettres, chiffres, . _ -)".into(),
        );
    }
    if !token_ok(file_name, 120) {
        return Err("X-File-Name : nom du fichier (lettres, chiffres, . _ -)".into());
    }
    if body.is_empty() || body.len() > MAX_FIRMWARE_BYTES {
        return Err(format!(
            "fichier vide ou de plus de {} Mio",
            MAX_FIRMWARE_BYTES >> 20
        ));
    }
    let lower = file_name.to_ascii_lowercase();
    match brand {
        "septentrio" => {
            if !lower.ends_with(".suf") {
                return Err("Septentrio : fichier .suf attendu".into());
            }
            let p = product.ok_or("X-Product : modèle du récepteur Septentrio (ex. mosaic-X5)")?;
            if !token_ok(p, 40) {
                return Err("X-Product : lettres, chiffres, . _ -".into());
            }
            Ok(p.to_string())
        }
        _ => {
            if !lower.ends_with(".pkg") {
                return Err("Unicore : fichier .pkg attendu".into());
            }
            let p = unicore_product(body)
                .ok_or("Unicore : en-tête de paquet absent (nombre magique, nom du produit)")?;
            if let Some(given) = product {
                if !given.eq_ignore_ascii_case(&p) {
                    return Err(format!("X-Product {given} : le paquet est fait pour {p}"));
                }
            }
            let build = version
                .find("Build")
                .map(|i| &version[i + 5..])
                .unwrap_or(version);
            if build.is_empty() || !build.chars().all(|c| c.is_ascii_digit()) {
                return Err("Unicore : X-Version « R4.10Build20739 » ou numéro de build".into());
            }
            Ok(p)
        }
    }
}

fn firmware_path(dir: &std::path::Path, sha: &str) -> PathBuf {
    dir.join("receivers").join(sha)
}

/// Manifeste signé d'un firmware de récepteur.
#[allow(clippy::too_many_arguments)]
pub fn manifest(
    brand: &str,
    product: &str,
    version: &str,
    file_name: &str,
    size: u64,
    sha256: &str,
    at: Horodate,
    instance: &str,
) -> Value {
    json!({
        "kind": "receiver_firmware", "brand": brand, "product": product, "version": version,
        "file_name": file_name, "size": size, "sha256": sha256,
        "published_at_utc": at.to_rfc3339_secs(),
        "hub_instance_id": instance,
    })
}

const DISABLED: &str =
    "firmware des récepteurs à distance fermé sur ce hub (HUB_RECEIVER_FIRMWARE=on pour l'ouvrir)";

/// Dépôt et ordres refusés tant que l'opérateur n'a pas ouvert la fonction.
fn require_enabled(st: &AppState) -> ApiResult<()> {
    if st.cfg.receiver_firmware {
        Ok(())
    } else {
        Err(ApiError::Disabled(DISABLED.into()))
    }
}

/// `POST /api/v1/receivers/firmwares/upload`.
pub async fn firmware_upload(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    req: axum::extract::Request,
) -> Response {
    // Rôle vérifié avant de lire le corps (audit P-10 du hub C) : un compte sans le rôle
    // reçoit 403 sans que le dépôt (jusqu'à 128 Mio) soit lu ni gardé.
    if let Err(e) = u.require(Role::Admin).and_then(|()| require_enabled(&st)) {
        return e.into_response();
    }
    let body = match bytes::Bytes::from_request(req, &st).await {
        Ok(b) => b,
        Err(r) => return r.into_response(),
    };
    let r: ApiResult<Json<Value>> = async {
        super::mfa::step_up(&st, &u, &h).await?;
        let brand = header(&h, "x-brand").unwrap_or("").to_ascii_lowercase();
        let version = header(&h, "x-version").unwrap_or("").to_string();
        let file_name = header(&h, "x-file-name").unwrap_or("").to_string();
        let notes: String = header(&h, "x-notes")
            .unwrap_or("")
            .chars()
            .take(8192)
            .collect();
        let product = check_upload(
            &brand,
            header(&h, "x-product").filter(|p| !p.is_empty()),
            &version,
            &file_name,
            &body,
        )
        .map_err(ApiError::BadRequest)?;
        let exists = sqlx::query_scalar::<_, bool>(
            "SELECT EXISTS (SELECT 1 FROM receiver_firmwares WHERE brand = $1 AND product = $2 AND version = $3)",
        )
        .bind(&brand)
        .bind(&product)
        .bind(&version)
        .fetch_one(&st.pool)
        .await?;
        if exists {
            return Err(ApiError::Conflict(
                "ce firmware est déjà déposé pour ce produit".into(),
            ));
        }
        let sha = sha256_hex(&body);
        let instance = super::station::instance_id(&st)
            .await
            .map_err(|_| ApiError::NotFound)?;
        let at = Horodate::now();
        let m = manifest(
            &brand,
            &product,
            &version,
            &file_name,
            body.len() as u64,
            &sha,
            at,
            &instance,
        );
        // Jamais pendant un changement de clé : le firmware serait signé par l'ancienne.
        let _rotation = super::updates::ROTATION.lock().await;
        let dir = st.cfg.updates_dir.clone();
        let p = firmware_path(&dir, &sha);
        let bytes = body.clone();
        let m2 = m.clone();
        let signature = tokio::task::spawn_blocking(move || -> anyhow::Result<String> {
            let k = updates::signing_key(&dir)?;
            if let Some(parent) = p.parent() {
                std::fs::create_dir_all(parent)?;
            }
            let tmp = p.with_extension("part");
            std::fs::write(&tmp, &bytes)?;
            std::fs::rename(&tmp, &p)?;
            Ok(updates::sign(&k, &m2))
        })
        .await
        .map_err(|e| ApiError::BadRequest(format!("dépôt : {e}")))?
        .map_err(|e| ApiError::BadRequest(format!("dépôt : {e}")))?;
        let id: i64 = sqlx::query_scalar(
            "INSERT INTO receiver_firmwares (brand, product, version, file_name, size, sha256, notes, manifest, signature, uploaded_at, uploaded_by)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11) RETURNING id",
        )
        .bind(&brand)
        .bind(&product)
        .bind(&version)
        .bind(&file_name)
        .bind(body.len() as i64)
        .bind(&sha)
        .bind(&notes)
        .bind(&m)
        .bind(&signature)
        .bind(at)
        .bind(u.id)
        .fetch_one(&st.pool)
        .await?;
        sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_firmware_uploaded', $2, $3)")
            .bind(u.id)
            .bind(format!("{brand}/{product}/{version}"))
            .bind(json!({ "firmware_id": id, "size": body.len(), "sha256": sha }))
            .execute(&st.pool)
            .await?;
        Ok(Json(json!({
            "id": id, "brand": brand, "product": product, "version": version, "file_name": file_name,
            "size": body.len(), "sha256": sha, "manifest": m, "signature": signature,
        })))
    }
    .await;
    r.into_response()
}

/// `GET /api/v1/receivers/firmwares`.
pub async fn firmware_list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let rows = sqlx::query(
        "SELECT f.*, (SELECT count(*) FROM receiver_updates r WHERE r.firmware_id = f.id) AS orders,
                (SELECT count(*) FROM receiver_updates r WHERE r.firmware_id = f.id AND r.state = 'installed') AS installed
           FROM receiver_firmwares f ORDER BY brand, product, uploaded_at DESC LIMIT 500",
    )
    .fetch_all(&st.pool)
    .await?;
    let list: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({
                "id": r.get::<i64, _>("id"), "brand": r.get::<String, _>("brand"),
                "product": r.get::<String, _>("product"), "version": r.get::<String, _>("version"),
                "file_name": r.get::<String, _>("file_name"), "size": r.get::<i64, _>("size"),
                "sha256": r.get::<String, _>("sha256"), "notes": r.get::<String, _>("notes"),
                "uploaded_at": r.get::<Horodate, _>("uploaded_at"),
                "orders": r.get::<i64, _>("orders"), "installed": r.get::<i64, _>("installed"),
            })
        })
        .collect();
    Ok(Json(
        json!({ "firmwares": list, "enabled": st.cfg.receiver_firmware }),
    ))
}

/// `DELETE /api/v1/receivers/firmwares/{id}`.
pub async fn firmware_delete(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let active: bool = sqlx::query_scalar(
        "SELECT EXISTS (SELECT 1 FROM receiver_updates WHERE firmware_id = $1 AND state IN ('planned', 'served', 'downloading', 'running'))",
    )
    .bind(id)
    .fetch_one(&st.pool)
    .await?;
    if active {
        return Err(ApiError::Conflict(
            "un ordre de mise à jour en cours vise ce firmware : l'annuler d'abord".into(),
        ));
    }
    let used: bool =
        sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM receiver_updates WHERE firmware_id = $1)")
            .bind(id)
            .fetch_one(&st.pool)
            .await?;
    let Some(sha) =
        sqlx::query_scalar::<_, String>("SELECT sha256 FROM receiver_firmwares WHERE id = $1")
            .bind(id)
            .fetch_optional(&st.pool)
            .await?
    else {
        return Err(ApiError::NotFound);
    };
    if used {
        // L'historique des ordres garde la référence : le fichier part, la fiche reste.
        sqlx::query("UPDATE receiver_firmwares SET notes = notes || ' [fichier retiré]' WHERE id = $1 AND notes NOT LIKE '%[fichier retiré]%'")
            .bind(id)
            .execute(&st.pool)
            .await?;
    } else {
        sqlx::query("DELETE FROM receiver_firmwares WHERE id = $1")
            .bind(id)
            .execute(&st.pool)
            .await?;
    }
    let still: bool =
        sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM receiver_firmwares WHERE sha256 = $1 AND notes NOT LIKE '%[fichier retiré]%')")
            .bind(&sha)
            .fetch_one(&st.pool)
            .await?;
    if !still {
        let _ = tokio::fs::remove_file(firmware_path(&st.cfg.updates_dir, &sha)).await;
    }
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_firmware_deleted', $2, $3)")
        .bind(u.id)
        .bind(id.to_string())
        .bind(json!({ "firmware_id": id, "kept_record": used }))
        .execute(&st.pool)
        .await?;
    Ok(Json(json!({ "deleted": true, "kept_record": used })))
}

#[derive(Deserialize)]
pub struct NewOrder {
    firmware_id: i64,
    mountpoints: Vec<String>,
    #[serde(default)]
    not_before_utc: Option<Horodate>,
    #[serde(default)]
    window_min: Option<i64>,
}

/// `POST /api/v1/receivers/updates` : un ordre par base visée.
pub async fn order_create(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Body(b): Body<NewOrder>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    require_enabled(&st)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let fw =
        sqlx::query("SELECT brand, product, version, notes FROM receiver_firmwares WHERE id = $1")
            .bind(b.firmware_id)
            .fetch_optional(&st.pool)
            .await?
            .ok_or_else(|| ApiError::BadRequest("firmware inconnu".into()))?;
    if fw.get::<String, _>("notes").contains("[fichier retiré]") {
        return Err(ApiError::BadRequest(
            "le fichier de ce firmware a été retiré".into(),
        ));
    }
    let mps: Vec<String> = {
        let mut v: Vec<String> = b
            .mountpoints
            .iter()
            .map(|m| m.trim().to_string())
            .filter(|m| !m.is_empty())
            .collect();
        v.sort();
        v.dedup();
        v
    };
    if mps.is_empty() || mps.len() > 50 {
        return Err(ApiError::BadRequest("1 à 50 bases".into()));
    }
    let window = b.window_min.unwrap_or(120).clamp(15, 7 * 24 * 60);
    let nb = b.not_before_utc.unwrap_or_else(Horodate::now);
    if nb < Horodate::now() - Duration::minutes(5) || nb > Horodate::now() + Duration::days(60) {
        return Err(ApiError::BadRequest(
            "not_before_utc : entre maintenant et dans 60 jours".into(),
        ));
    }
    let na = nb + Duration::minutes(window);
    let (brand, product, version): (String, String, String) =
        (fw.get("brand"), fw.get("product"), fw.get("version"));
    let mut tx = st.pool.begin().await?;
    let mut ids = Vec::new();
    for mp in &mps {
        let known: bool =
            sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)")
                .bind(mp)
                .fetch_one(&mut *tx)
                .await?;
        if !known {
            return Err(ApiError::BadRequest(format!("base inconnue : {mp}")));
        }
        let r = sqlx::query_scalar::<_, i64>(
            "INSERT INTO receiver_updates (firmware_id, mountpoint, not_before, not_after, created_by) VALUES ($1, $2, $3, $4, $5) RETURNING id",
        )
        .bind(b.firmware_id)
        .bind(mp)
        .bind(nb)
        .bind(na)
        .bind(u.id)
        .fetch_one(&mut *tx)
        .await;
        let id = match r {
            Ok(id) => id,
            Err(sqlx::Error::Database(e)) if e.is_unique_violation() => {
                return Err(ApiError::Conflict(format!(
                    "{mp} : un ordre de mise à jour du récepteur est déjà en cours"
                )))
            }
            Err(e) => return Err(e.into()),
        };
        sqlx::query("SELECT station_event($1, 'receiver_update_planned', 'info', $2, $3)")
            .bind(mp)
            .bind(format!(
                "mise à jour du récepteur planifiée : {product} {version} entre {} et {} (UTC)",
                nb.format("%d/%m %H:%M"),
                na.format("%d/%m %H:%M")
            ))
            .bind(json!({ "receiver_update_id": id, "brand": brand, "product": product, "version": version,
                          "not_before_utc": nb, "not_after_utc": na }))
            .execute(&mut *tx)
            .await?;
        ids.push(id);
    }
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_update_ordered', $2, $3)")
        .bind(u.id)
        .bind(format!("{brand}/{product}/{version}"))
        .bind(json!({ "firmware_id": b.firmware_id, "mountpoints": mps, "ids": ids,
                      "not_before_utc": nb, "not_after_utc": na }))
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    Ok(Json(
        json!({ "ids": ids, "not_before_utc": nb, "not_after_utc": na }),
    ))
}

fn order_json(r: &sqlx::postgres::PgRow) -> Value {
    let state: String = r.get("state");
    let na: Horodate = r.get("not_after");
    // Fenêtre passée sans réponse de la station : montré « expired » (rien n'est écrit).
    let served_at: Option<Horodate> = r.get("served_at");
    let shown = if matches!(state.as_str(), "planned" | "served") && na < Horodate::now() {
        "expired".to_string()
    } else {
        state
    };
    let stalled = order_stalled(
        &shown,
        served_at,
        r.get::<Horodate, _>("not_before"),
        Horodate::now(),
    );
    json!({
        "id": r.get::<i64, _>("id"), "mountpoint": r.get::<String, _>("mountpoint"),
        "firmware_id": r.get::<i64, _>("firmware_id"), "brand": r.get::<String, _>("brand"),
        "product": r.get::<String, _>("product"), "version": r.get::<String, _>("version"),
        "state": shown, "reason": r.get::<Option<String>, _>("reason"),
        "before_version": r.get::<Option<String>, _>("before_version"),
        "after_version": r.get::<Option<String>, _>("after_version"),
        "not_before": r.get::<Horodate, _>("not_before"), "not_after": na,
        "created_at": r.get::<Horodate, _>("created_at"),
        "served_at": served_at, "stalled": stalled,
        "reported_at": r.get::<Option<Horodate>, _>("reported_at"),
    })
}

/// Lu par la station il y a plus de [`STALL_MIN`] minutes, dans sa fenêtre, sans suite : la
/// station le relit (600 s) mais ne commence pas. Cause la plus fréquente : clé de publication
/// du hub non épinglée dans sa configuration (`[hub] update_signing_key`), exigée depuis le 7/11.
const STALL_MIN: i64 = 30;

/// Le délai part de la lecture, ou de l'ouverture de la fenêtre si la station a lu l'ordre avant
/// (ordre planifié à l'avance : elle attend, ce n'est pas « sans suite »).
fn order_stalled(
    state: &str,
    served_at: Option<Horodate>,
    not_before: Horodate,
    now: Horodate,
) -> bool {
    state == "served"
        && served_at.is_some_and(|t| now - t.max(not_before) > Duration::minutes(STALL_MIN))
}

/// Alerte `receiver:update-stalled:<base>` (avertissement) pour chaque ordre « sans suite » ;
/// levée dès que l'ordre avance, expire ou est annulé. Appelée chaque minute par le poller.
pub async fn check_stalled(pool: &sqlx::PgPool) -> anyhow::Result<()> {
    let rows = sqlx::query(
        "SELECT r.id, r.mountpoint, f.product, f.version FROM receiver_updates r
           JOIN receiver_firmwares f ON f.id = r.firmware_id
          WHERE r.state = 'served' AND r.not_after > now()
            AND GREATEST(r.served_at, r.not_before) < now() - make_interval(mins => $1)",
    )
    .bind(STALL_MIN as i32)
    .fetch_all(pool)
    .await?;
    let mut stalled = std::collections::HashSet::new();
    for r in &rows {
        let mp: String = r.get("mountpoint");
        let id: i64 = r.get("id");
        alerts::raise(
            pool,
            &format!("receiver:update-stalled:{mp}"),
            Level::Warning,
            "récepteurs",
            Some(&mp),
            &format!(
                "ordre de mise à jour du récepteur {} {} lu par la station il y a plus de {STALL_MIN} min, sans suite : \
                 clé de publication du hub à épingler ([hub] update_signing_key de station.toml), récepteur absent ou station arrêtée",
                r.get::<String, _>("product"),
                r.get::<String, _>("version")
            ),
            Some(json!({ "receiver_update_id": id })),
        )
        .await;
        stalled.insert(mp);
    }
    let open: Vec<String> = sqlx::query_scalar(
        "SELECT key FROM alerts WHERE resolved_at IS NULL AND key LIKE 'receiver:update-stalled:%'",
    )
    .fetch_all(pool)
    .await?;
    for k in open {
        let mp = k.trim_start_matches("receiver:update-stalled:");
        if !stalled.contains(mp) {
            alerts::resolve(pool, &k).await;
        }
    }
    Ok(())
}

#[cfg(test)]
mod stall_tests {
    use super::*;

    #[test]
    fn ordre_lu_sans_suite() {
        let now = Horodate::now();
        let old = Some(now - Duration::minutes(STALL_MIN + 1));
        let fresh = Some(now - Duration::minutes(5));
        let opened = now - Duration::hours(2);
        assert!(order_stalled("served", old, opened, now));
        assert!(!order_stalled("served", fresh, opened, now));
        assert!(!order_stalled("served", None, opened, now));
        // Fenêtre passée ou station au travail : jamais « sans suite ».
        assert!(!order_stalled("expired", old, opened, now));
        assert!(!order_stalled("downloading", old, opened, now));
        // Lu hier pour une fenêtre qui s'ouvre dans une heure, puis ouverte depuis 5 min : la
        // station attend ou commence, pas « sans suite » (audit du 8/11).
        let yesterday = Some(now - Duration::hours(20));
        assert!(!order_stalled(
            "served",
            yesterday,
            now + Duration::hours(1),
            now
        ));
        assert!(!order_stalled(
            "served",
            yesterday,
            now - Duration::minutes(5),
            now
        ));
        assert!(order_stalled(
            "served",
            yesterday,
            now - Duration::minutes(STALL_MIN + 1),
            now
        ));
    }
}

#[derive(Deserialize)]
pub struct OrderQuery {
    mountpoint: Option<String>,
    limit: Option<i64>,
}

/// `GET /api/v1/receivers/updates`.
pub async fn order_list(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<OrderQuery>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let rows = sqlx::query(
        "SELECT r.*, f.brand, f.product, f.version FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id
          WHERE ($1::text IS NULL OR r.mountpoint = $1) ORDER BY r.created_at DESC LIMIT $2",
    )
    .bind(q.mountpoint.as_deref())
    .bind(q.limit.unwrap_or(100).clamp(1, 500))
    .fetch_all(&st.pool)
    .await?;
    Ok(Json(
        json!({ "updates": rows.iter().map(order_json).collect::<Vec<_>>() }),
    ))
}

/// `POST /api/v1/receivers/updates/{id}/cancel` : seulement avant que la Station ne commence.
pub async fn order_cancel(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let r = sqlx::query(
        "UPDATE receiver_updates SET state = 'cancelled', reason = 'annulé par un administrateur', updated_at = now()
          WHERE id = $1 AND state IN ('planned', 'served') RETURNING mountpoint",
    )
    .bind(id)
    .fetch_optional(&st.pool)
    .await?;
    let Some(r) = r else {
        return Err(ApiError::Conflict(
            "ordre inconnu, terminé, ou déjà en cours d'exécution par la station".into(),
        ));
    };
    let mp: String = r.get("mountpoint");
    sqlx::query("SELECT station_event($1, 'receiver_update_planned', 'info', 'mise à jour du récepteur annulée', $2)")
        .bind(&mp)
        .bind(json!({ "receiver_update_id": id, "cancelled": true }))
        .execute(&st.pool)
        .await?;
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_update_cancelled', $2, $3)")
        .bind(u.id)
        .bind(&mp)
        .bind(json!({ "receiver_update_id": id }))
        .execute(&st.pool)
        .await?;
    Ok(Json(json!({ "cancelled": true })))
}

/// `GET /api/v1/bases/{mp}/receiver` (opérateur, ou propriétaire de la base) : ce que le hub sait
/// du récepteur — 1033 du flux, matériel déclaré par la Station (document 12), dernière
/// télémétrie, constats du flux (document 10), version de la Station, ordres de mise à jour.
pub async fn base_receiver(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    super::bases::check_owner(&st, &u, &mp).await?;
    let Some(b) = sqlx::query(
        "SELECT b.receiver, m.doc AS declared, m.revision, m.updated_at AS declared_at,
                a.codes AS advice, a.at AS advice_at, v.edition, v.arch, v.version AS station_version, v.source AS version_source,
                t.data AS telemetry, t.at AS telemetry_at
           FROM bases b
           LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint
           LEFT JOIN station_advice_state a ON a.mountpoint = b.mountpoint
           LEFT JOIN station_versions v ON v.mountpoint = b.mountpoint
           LEFT JOIN LATERAL (SELECT data, at FROM telemetry WHERE mountpoint = b.mountpoint
                               AND at > now() - interval '1 hour' ORDER BY at DESC LIMIT 1) t ON true
          WHERE b.mountpoint = $1",
    )
    .bind(&mp)
    .fetch_optional(&st.pool)
    .await?
    else {
        return Err(ApiError::NotFound);
    };
    let orders = sqlx::query(
        "SELECT r.*, f.brand, f.product, f.version FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id
          WHERE r.mountpoint = $1 ORDER BY r.created_at DESC LIMIT 20",
    )
    .bind(&mp)
    .fetch_all(&st.pool)
    .await?;
    let telemetry: Option<Value> = b.get("telemetry");
    Ok(Json(json!({
        "mountpoint": mp,
        "rtcm_1033": b.get::<Option<Value>, _>("receiver"),
        "declared": b.get::<Option<Value>, _>("declared"),
        "declared_revision": b.get::<Option<i64>, _>("revision"),
        "declared_at": b.get::<Option<Horodate>, _>("declared_at"),
        "telemetry_receiver": telemetry.as_ref().map(|t| t["receiver"].clone()),
        "telemetry_at": b.get::<Option<Horodate>, _>("telemetry_at"),
        "advice": b.get::<Option<Value>, _>("advice"),
        "advice_at": b.get::<Option<Horodate>, _>("advice_at"),
        "station": { "edition": b.get::<Option<String>, _>("edition"), "arch": b.get::<Option<String>, _>("arch"),
                     "version": b.get::<Option<String>, _>("station_version"),
                     "source": b.get::<Option<String>, _>("version_source") },
        "orders": orders.iter().map(order_json).collect::<Vec<_>>(),
    })))
}

fn sreply(status: StatusCode, v: Value) -> Response {
    let rid = super::station::request_id();
    let mut r = (status, v.to_string()).into_response();
    let h = r.headers_mut();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    if let Ok(x) = HeaderValue::from_str(&rid) {
        h.insert("x-request-id", x);
    }
    r
}

/// `GET /api/v1/station/receiver-update` : l'ordre en cours de cette base, dans sa fenêtre ou avant.
pub async fn station_order(
    State(st): State<AppState>,
    s: Station,
) -> Result<Response, StationError> {
    s.require("receiver:update")?;
    s.require_vpn(&st)?;
    // Fonction fermée : aucun ordre servi, même ouvert avant la fermeture (la station n'agit pas).
    if !st.cfg.receiver_firmware {
        return Ok(StatusCode::NO_CONTENT.into_response());
    }
    let Some(r) = sqlx::query(
        "SELECT r.id, r.state, r.not_before, r.not_after, f.brand, f.product, f.version, f.file_name, f.size,
                f.sha256, f.notes, f.manifest, f.signature
           FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id
          WHERE r.mountpoint = $1 AND r.state IN ('planned', 'served', 'downloading', 'running')
            AND r.not_after > now()
          ORDER BY r.not_before LIMIT 1",
    )
    .bind(&s.mountpoint)
    .fetch_optional(&st.pool)
    .await?
    else {
        return Ok(StatusCode::NO_CONTENT.into_response());
    };
    let id: i64 = r.get("id");
    if r.get::<String, _>("state") == "planned" {
        sqlx::query("UPDATE receiver_updates SET state = 'served', served_at = now(), updated_at = now() WHERE id = $1 AND state = 'planned'")
            .bind(id)
            .execute(&st.pool)
            .await?;
    }
    Ok(sreply(
        StatusCode::OK,
        json!({
            "receiver_update_id": id, "state": r.get::<String, _>("state"),
            "firmware": {
                "brand": r.get::<String, _>("brand"), "product": r.get::<String, _>("product"),
                "version": r.get::<String, _>("version"), "file_name": r.get::<String, _>("file_name"),
                "size": r.get::<i64, _>("size"), "sha256": r.get::<String, _>("sha256"),
                "notes": r.get::<String, _>("notes"),
                "url": format!("/api/v1/station/receiver-update/{id}/file"),
                "manifest": r.get::<Value, _>("manifest"), "signature": r.get::<String, _>("signature"),
            },
            "not_before_utc": r.get::<Horodate, _>("not_before"),
            "not_after_utc": r.get::<Horodate, _>("not_after"),
            "time_scale": "UTC",
        }),
    ))
}

/// `GET /api/v1/station/receiver-update/{id}/file`.
pub async fn station_file(
    State(st): State<AppState>,
    s: Station,
    Path(id): Path<i64>,
    h: HeaderMap,
) -> Result<Response, StationError> {
    s.require("receiver:update")?;
    s.require_vpn(&st)?;
    if !st.cfg.receiver_firmware {
        return Err(StationError::new(
            StatusCode::FORBIDDEN,
            "feature_disabled",
            DISABLED,
        ));
    }
    let Some(sha) = sqlx::query_scalar::<_, String>(
        "SELECT f.sha256 FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id
          WHERE r.id = $1 AND r.mountpoint = $2 AND r.state IN ('planned', 'served', 'downloading', 'running')",
    )
    .bind(id)
    .bind(&s.mountpoint)
    .fetch_optional(&st.pool)
    .await?
    else {
        return Err(StationError::new(
            StatusCode::NOT_FOUND,
            "not_found",
            "ordre inconnu ou terminé pour cette station",
        ));
    };
    let bytes = tokio::fs::read(firmware_path(&st.cfg.updates_dir, &sha))
        .await
        .map_err(|_| {
            StationError::new(
                StatusCode::NOT_FOUND,
                "file_missing",
                "fichier absent du dépôt du hub",
            )
        })?;
    let total = bytes.len();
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
    if let Some(s0) = start.filter(|s| *s > 0) {
        if let Ok(v) = HeaderValue::from_str(&format!("bytes {s0}-{}/{total}", total - 1)) {
            hd.insert("content-range", v);
        }
    }
    Ok(r)
}

#[derive(Deserialize)]
pub struct StationReport {
    state: String,
    #[serde(default)]
    reason: Option<String>,
    #[serde(default)]
    before_version: Option<String>,
    #[serde(default)]
    after_version: Option<String>,
}

/// `POST /api/v1/station/receiver-update/{id}/report`.
pub async fn station_report(
    State(st): State<AppState>,
    s: Station,
    Path(id): Path<i64>,
    Json(b): Json<StationReport>,
) -> Result<Response, StationError> {
    s.require("receiver:update")?;
    s.require_vpn(&st)?;
    if !REPORTED.contains(&b.state.as_str()) {
        return Err(StationError::new(
            StatusCode::UNPROCESSABLE_ENTITY,
            "state",
            "state : downloading, running, installed, failed ou refused",
        ));
    }
    let clip =
        |v: &Option<String>, n: usize| v.as_deref().map(|x| x.chars().take(n).collect::<String>());
    let reason = clip(&b.reason, 500);
    let before = clip(&b.before_version, 60);
    let after = clip(&b.after_version, 60);
    let Some(r) = sqlx::query(
        "SELECT r.state, f.product, f.version FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id
          WHERE r.id = $1 AND r.mountpoint = $2",
    )
    .bind(id)
    .bind(&s.mountpoint)
    .fetch_optional(&st.pool)
    .await?
    else {
        return Err(StationError::new(
            StatusCode::NOT_FOUND,
            "not_found",
            "ordre inconnu pour cette station",
        ));
    };
    let current: String = r.get("state");
    let terminal = matches!(
        current.as_str(),
        "installed" | "failed" | "refused" | "cancelled"
    );
    if terminal {
        if current == b.state {
            return Ok(sreply(
                StatusCode::OK,
                json!({ "state": current, "replayed": true }),
            ));
        }
        return Err(StationError::new(
            StatusCode::CONFLICT,
            "state_final",
            format!("ordre déjà {current}"),
        ));
    }
    sqlx::query(
        "UPDATE receiver_updates SET state = $2, reason = $3, before_version = COALESCE($4, before_version),
                after_version = COALESCE($5, after_version), reported_at = now(), updated_at = now() WHERE id = $1",
    )
    .bind(id)
    .bind(&b.state)
    .bind(&reason)
    .bind(&before)
    .bind(&after)
    .execute(&st.pool)
    .await?;
    let product: String = r.get("product");
    let version: String = r.get("version");
    let key = format!("receiver:update:{}", s.mountpoint);
    match b.state.as_str() {
        "installed" => {
            alerts::resolve(&st.pool, &key).await;
            let _ = sqlx::query(
                "SELECT station_event($1, 'receiver_update_reported', 'info', $2, $3)",
            )
            .bind(&s.mountpoint)
            .bind(format!(
                "récepteur mis à jour : {product} {}",
                after.as_deref().unwrap_or(&version)
            ))
            .bind(json!({ "receiver_update_id": id, "state": "installed", "after_version": after }))
            .execute(&st.pool)
            .await;
        }
        "failed" | "refused" => {
            alerts::raise(
                &st.pool,
                &key,
                Level::Warning,
                "récepteurs",
                Some(&s.mountpoint),
                &format!(
                    "mise à jour du récepteur {product} vers {version} : {} ({})",
                    if b.state == "failed" {
                        "échec"
                    } else {
                        "refusée par la station"
                    },
                    reason.as_deref().unwrap_or("sans détail")
                ),
                Some(json!({ "receiver_update_id": id, "state": b.state })),
            )
            .await;
        }
        _ => {}
    }
    Ok(sreply(StatusCode::OK, json!({ "state": b.state })))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pkg(product: &str) -> Vec<u8> {
        let mut v = vec![0u8; 0xC0];
        v[..4].copy_from_slice(&[0xA5, 0xA4, 0xA3, 0xA2]);
        v[0x9C..0x9C + product.len()].copy_from_slice(product.as_bytes());
        v.extend_from_slice(&[1, 2, 3]);
        v
    }

    #[test]
    fn verification_des_depots() {
        assert_eq!(
            check_upload(
                "septentrio",
                Some("mosaic-X5"),
                "4.15.0",
                "mosaic-x5-4.15.0.suf",
                b"x"
            )
            .unwrap(),
            "mosaic-X5"
        );
        assert!(check_upload("septentrio", None, "4.15.0", "a.suf", b"x").is_err());
        assert!(check_upload("septentrio", Some("mosaic-X5"), "4.15.0", "a.bin", b"x").is_err());
        assert!(check_upload("ublox", Some("F9P"), "1.32", "a.bin", b"x")
            .unwrap_err()
            .contains("fermé"));
        assert_eq!(
            check_upload(
                "unicore",
                None,
                "R4.10Build20739",
                "UM980.pkg",
                &pkg("UM980")
            )
            .unwrap(),
            "UM980"
        );
        assert!(check_upload(
            "unicore",
            Some("UM982"),
            "20739",
            "UM980.pkg",
            &pkg("UM980")
        )
        .is_err());
        assert!(check_upload("unicore", None, "R4.10", "UM980.pkg", &pkg("UM980")).is_err());
        assert!(check_upload("unicore", None, "20739", "UM980.pkg", b"pas un paquet").is_err());
        assert!(check_upload("septentrio", Some("mosaic X5"), "4.15.0", "a.suf", b"x").is_err());
        assert!(check_upload("septentrio", Some("m"), "4.15.0", "../a.suf", b"x").is_err());
    }
}
