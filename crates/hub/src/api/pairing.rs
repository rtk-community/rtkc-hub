//! Appairage d'une Station avec le hub (contrat 20) : demande de la Station, code comparé par un
//! humain, acceptation par un opérateur, remise du bloc `[hub]` signée par la clé éphémère de la
//! demande. Aucun jeton n'est émis sans acceptation.

use crate::alerts::{self, Level};
use crate::auth::{random_token, AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::{ConnectInfo, Path, State};
use axum::http::{HeaderMap, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::Json;
use base64::Engine;
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use std::net::SocketAddr;

const B64: base64::engine::GeneralPurpose = base64::engine::general_purpose::STANDARD;
/// Validité d'une demande, et délai pour révéler l'aléa.
const TTL_MIN: i64 = 10;
const REVEAL_MIN: i64 = 2;
const MAX_PENDING: i64 = 10;
const MAX_PER_IP: i64 = 3;
/// Portées données par défaut (jamais `receiver:update`, contrat 18).
pub const DEFAULT_SCOPES: [&str; 5] = [
    "status:read",
    "telemetry:write",
    "reference:declare",
    "metadata:write",
    "operations:read",
];

/// Erreur rendue à la Station : `{"error": code, "message": …}`.
fn err(status: StatusCode, code: &str, msg: &str) -> Response {
    (status, Json(json!({ "error": code, "message": msg }))).into_response()
}

use crate::pairing_proof::{code, parse_pub, verify_request};
fn sha256(b: &[u8]) -> Vec<u8> {
    ring::digest::digest(&ring::digest::SHA256, b)
        .as_ref()
        .to_vec()
}
fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

#[derive(sqlx::FromRow)]
struct Row {
    state: String,
    station_pub: String,
    commitment: String,
    hub_nonce: String,
    ca_fp: String,
    code: Option<String>,
    expires_at: Horodate,
    reveal_before: Horodate,
    mountpoint: Option<String>,
    token: Option<String>,
    scopes: Option<Vec<String>>,
    name: String,
}

const COLS: &str =
    "id, state, station_pub, commitment, station_nonce, hub_nonce, ca_fp, code, expires_at,
    reveal_before, mountpoint, token, scopes, name";

/// Demandes échues : closes, jeton en clair effacé, alerte levée.
pub async fn expire(pool: &sqlx::PgPool) -> sqlx::Result<()> {
    super::invitations::expire(pool).await?;
    let ids: Vec<String> = sqlx::query_scalar(
        "UPDATE pairing_requests SET state = 'expired', token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), updated_at = now()
          WHERE state IN ('opened', 'pending', 'accepted') AND expires_at <= now() RETURNING id",
    )
    .fetch_all(pool)
    .await?;
    for id in ids {
        alerts::resolve(pool, &format!("pairing:{id}")).await;
    }
    Ok(())
}

async fn load(st: &AppState, id: &str) -> Result<Row, Box<Response>> {
    expire(&st.pool).await.map_err(|_| {
        boxed_err(
            StatusCode::INTERNAL_SERVER_ERROR,
            "internal",
            "erreur interne",
        )
    })?;
    sqlx::query_as::<_, Row>(sqlx::AssertSqlSafe(format!(
        "SELECT {COLS} FROM pairing_requests WHERE id = $1"
    )))
    .bind(id)
    .fetch_optional(&st.pool)
    .await
    .map_err(|_| {
        boxed_err(
            StatusCode::INTERNAL_SERVER_ERROR,
            "internal",
            "erreur interne",
        )
    })?
    .ok_or_else(|| boxed_err(StatusCode::NOT_FOUND, "not_found", "demande inconnue"))
}

fn authed(
    r: &Row,
    method: &str,
    path: &str,
    body: &[u8],
    h: &HeaderMap,
) -> Result<(), Box<Response>> {
    let pk = parse_pub(&r.station_pub).ok_or_else(|| {
        boxed_err(
            StatusCode::BAD_REQUEST,
            "invalid_key",
            "clé de la demande illisible",
        )
    })?;
    verify_request(&pk, method, path, body, h, Horodate::now().timestamp())
        .map_err(|m| boxed_err(StatusCode::UNAUTHORIZED, "bad_signature", m))
}

#[derive(Deserialize)]
pub struct NewRequest {
    station_pub: String,
    commit: String,
    name: Option<String>,
    edition: Option<String>,
    version: Option<String>,
    mountpoints: Option<Vec<String>>,
    /// Position approchée de la Station (degrés WGS84), arrondie ici au centième (≈ 1 km) :
    /// montrée à l'administrateur, et zone autorisée de la validation automatique.
    lat: Option<f64>,
    lon: Option<f64>,
    /// Modèles des récepteurs branchés (4 au plus) : textes ; les Stations du 11/11 envoyaient
    /// des objets `{id, model}`, admis aussi (modèle, sinon identifiant).
    receivers: Option<Vec<Value>>,
    /// Récepteurs à relier en une seule démarche (11/11, 4 au plus) : `pipelines[i]` sous le nom
    /// de base `mountpoints[i]`. Absent : un seul récepteur, nommé `mountpoints[0]`.
    pipelines: Option<Vec<String>>,
}

/// Position approchée : dans les bornes, arrondie au centième de degré ; sinon rien.
fn approx(lat: Option<f64>, lon: Option<f64>) -> (Option<f64>, Option<f64>) {
    match (lat, lon) {
        (Some(a), Some(o))
            if a.is_finite()
                && o.is_finite()
                && (-90.0..=90.0).contains(&a)
                && (-180.0..=180.0).contains(&o) =>
        {
            (
                Some((a * 100.0).round() / 100.0),
                Some((o * 100.0).round() / 100.0),
            )
        }
        _ => (None, None),
    }
}

fn clean(s: Option<&str>, max: usize) -> String {
    s.unwrap_or_default()
        .chars()
        .filter(|c| !c.is_control())
        .take(max)
        .collect::<String>()
        .trim()
        .to_string()
}

/// `POST /pairing` (public) : ouvre une demande ; rien n'est montré aux administrateurs avant la
/// révélation de l'aléa.
pub async fn open(
    State(st): State<AppState>,
    ConnectInfo(peer): ConnectInfo<SocketAddr>,
    Json(b): Json<NewRequest>,
) -> Response {
    let Some((ca_pem, ca_fp, _)) = crate::tls::public_info(&st.cfg.tls_dir) else {
        return err(
            StatusCode::SERVICE_UNAVAILABLE,
            "tls_disabled",
            "HTTPS des stations non activé sur ce hub",
        );
    };
    if parse_pub(&b.station_pub).is_none() {
        return err(
            StatusCode::BAD_REQUEST,
            "invalid_key",
            "station_pub : ed25519:<base64 de 32 octets>",
        );
    }
    let commit = b.commit.trim().to_ascii_lowercase();
    if commit.len() != 64 || !commit.chars().all(|c| c.is_ascii_hexdigit()) {
        return err(
            StatusCode::BAD_REQUEST,
            "invalid_commit",
            "commit : SHA-256 hexadécimal",
        );
    }
    if expire(&st.pool).await.is_err() {
        return err(
            StatusCode::INTERNAL_SERVER_ERROR,
            "internal",
            "erreur interne",
        );
    }
    let mut tx = match st.pool.begin().await {
        Ok(tx) => tx,
        Err(_) => {
            return err(
                StatusCode::INTERNAL_SERVER_ERROR,
                "internal",
                "erreur interne",
            )
        }
    };
    // Serialize admission across all Hub processes, not just within this process.
    if sqlx::query("SELECT pg_advisory_xact_lock(2047110820)")
        .execute(&mut *tx)
        .await
        .is_err()
    {
        return err(
            StatusCode::INTERNAL_SERVER_ERROR,
            "internal",
            "erreur interne",
        );
    }
    let ip = peer.ip().to_string();
    let (all, mine): (i64, i64) = match sqlx::query_as(
        "SELECT count(*), count(*) FILTER (WHERE peer_ip = $1)
           FROM pairing_requests WHERE state IN ('opened', 'pending', 'accepted') AND expires_at > clock_timestamp()",
    )
    .bind(&ip)
    .fetch_one(&mut *tx)
    .await
    {
        Ok(v) => v,
        Err(_) => return err(StatusCode::INTERNAL_SERVER_ERROR, "internal", "erreur interne"),
    };
    if all >= MAX_PENDING || mine >= MAX_PER_IP {
        return err(
            StatusCode::TOO_MANY_REQUESTS,
            "too_many_requests",
            "trop de demandes d'appairage en attente : réessayer dans quelques minutes",
        );
    }
    let id = format!("pr1.{}", random_token(12));
    let hub_nonce = B64.encode(rand::random::<[u8; 16]>());
    let mps: Vec<String> = b
        .mountpoints
        .unwrap_or_default()
        .iter()
        .map(|m| clean(Some(m), 100))
        .filter(|m| crate::castercfg::valid_mountpoint(m))
        .take(16)
        .collect();
    // Récepteurs de la Station alignés sur les noms proposés (identifiants courts, 4 au plus).
    let pipes: Vec<String> = b
        .pipelines
        .unwrap_or_default()
        .iter()
        .map(|p| clean(Some(p), 64))
        .take(16)
        .collect();
    if pipes.len() > mps.len()
        || pipes.iter().any(|p| {
            p.is_empty()
                || !p
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"_-.".contains(&c))
        })
    {
        return err(
            StatusCode::BAD_REQUEST,
            "invalid_pipelines",
            "pipelines : un identifiant de récepteur par nom de base proposé",
        );
    }
    let (lat, lon) = approx(b.lat, b.lon);
    let receivers: Vec<String> = b
        .receivers
        .unwrap_or_default()
        .iter()
        .map(|r| {
            let t = r
                .as_str()
                .or_else(|| r["model"].as_str())
                .or_else(|| r["id"].as_str());
            clean(t, 64)
        })
        .filter(|r| !r.is_empty())
        .take(16)
        .collect();
    let res: sqlx::Result<(Horodate, Horodate)> = sqlx::query_as(
        "INSERT INTO pairing_requests (id, state, station_pub, commitment, hub_nonce, ca_fp, name, edition,
                                       version, proposed, peer_ip, expires_at, reveal_before, lat, lon, receivers, pipelines)
         VALUES ($1, 'opened', $2, $3, $4, $5, $6, $7, $8, $9, $10,
                 now() + make_interval(mins => $11), now() + make_interval(mins => $12), $13, $14, $15, $16)
         RETURNING expires_at, reveal_before",
    )
    .bind(&id)
    .bind(b.station_pub.trim())
    .bind(&commit)
    .bind(&hub_nonce)
    .bind(&ca_fp)
    .bind(clean(b.name.as_deref(), 64))
    .bind(clean(b.edition.as_deref(), 16))
    .bind(clean(b.version.as_deref(), 32))
    .bind(&mps)
    .bind(&ip)
    .bind(TTL_MIN as i32)
    .bind(REVEAL_MIN as i32)
    .bind(lat)
    .bind(lon)
    .bind(&receivers)
    .bind(&pipes)
    .fetch_one(&mut *tx)
    .await;
    if res.is_ok() && tx.commit().await.is_err() {
        return err(
            StatusCode::INTERNAL_SERVER_ERROR,
            "internal",
            "erreur interne",
        );
    }
    match res {
        Ok((exp, rev)) => (
            StatusCode::CREATED,
            Json(json!({
                "id": id, "hub_nonce": hub_nonce, "ca_pem": ca_pem, "ca_fingerprint_sha256": ca_fp,
                "expires_at": super::station::utc(exp), "reveal_before": super::station::utc(rev),
                "poll_s": 3,
            })),
        )
            .into_response(),
        Err(_) => err(
            StatusCode::INTERNAL_SERVER_ERROR,
            "internal",
            "erreur interne",
        ),
    }
}

#[derive(Deserialize)]
struct Reveal {
    station_nonce: String,
}

/// `POST /pairing/{id}/reveal` (signée) : vérifie l'engagement, calcule le code, prévient les
/// administrateurs.
pub async fn reveal(
    State(st): State<AppState>,
    Path(id): Path<String>,
    h: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let r = match load(&st, &id).await {
        Ok(r) => r,
        Err(e) => return *e,
    };
    if let Err(e) = authed(
        &r,
        "POST",
        &format!("/api/v1/pairing/{id}/reveal"),
        &body,
        &h,
    ) {
        return *e;
    }
    if r.state != "opened" {
        return err(
            StatusCode::CONFLICT,
            "bad_state",
            "demande déjà révélée, close ou expirée",
        );
    }
    if r.reveal_before <= Horodate::now() {
        return err(
            StatusCode::CONFLICT,
            "too_late",
            "révélation trop tardive : relancer la demande",
        );
    }
    let Ok(rv) = serde_json::from_slice::<Reveal>(&body) else {
        return err(
            StatusCode::BAD_REQUEST,
            "invalid_body",
            "station_nonce attendu",
        );
    };
    let Ok(nonce) = B64.decode(rv.station_nonce.trim()) else {
        return err(
            StatusCode::BAD_REQUEST,
            "invalid_nonce",
            "station_nonce : base64",
        );
    };
    if nonce.len() != 16 || hex(&sha256(&nonce)) != r.commitment {
        return err(
            StatusCode::BAD_REQUEST,
            "commit_mismatch",
            "aléa différent de l'engagement",
        );
    }
    let c = match code(
        &r.ca_fp,
        &r.station_pub,
        rv.station_nonce.trim(),
        &r.hub_nonce,
    ) {
        Ok(c) => c,
        Err(_) => return err(StatusCode::BAD_REQUEST, "invalid_proof", "preuve invalide"),
    };
    let ok = sqlx::query(
        "UPDATE pairing_requests SET state = 'pending', station_nonce = $2, code = $3, updated_at = now()
          WHERE id = $1 AND state = 'opened' AND reveal_before > clock_timestamp() AND expires_at > clock_timestamp()",
    )
    .bind(&id)
    .bind(rv.station_nonce.trim())
    .bind(&c)
    .execute(&st.pool)
    .await
    .map(|x| x.rows_affected() == 1)
    .unwrap_or(false);
    if !ok {
        return err(StatusCode::CONFLICT, "bad_state", "demande déjà révélée");
    }
    if super::pairing_auto::try_accept(&st, &id).await {
        return Json(
            json!({ "code": c, "state": "accepted", "decided_by": "auto",
            "message": super::pairing_auto::station_message("accepted", Some("auto"), None) }),
        )
        .into_response();
    }
    let ip: Option<String> =
        sqlx::query_scalar("SELECT peer_ip FROM pairing_requests WHERE id = $1")
            .bind(&id)
            .fetch_one(&st.pool)
            .await
            .ok();
    // Avertissement (pas « info ») : poussé à l'administrateur par ses canaux (courriel, Telegram).
    alerts::raise(
        &st.pool,
        &format!("pairing:{id}"),
        Level::Warning,
        "pairing",
        None,
        // Le code n'est ni montré ni envoyé côté hub : l'administrateur tape celui qu'il lit sur
        // la Station, c'est ce qui prouve qu'il parle à la bonne Station.
        &format!(
            "demande d'appairage : Station « {} » ({}) : à accepter ou refuser dans Bases › Appairages, avec le code affiché sur la Station",
            if r.name.is_empty() { "sans nom" } else { &r.name },
            ip.unwrap_or_default()
        ),
        Some(json!({ "id": id })),
    )
    .await;
    Json(json!({ "code": c, "state": "pending",
        "message": super::pairing_auto::station_message("pending", None, None) }))
    .into_response()
}

/// `GET /pairing/{id}` (signée) : état ; le bloc `[hub]` en `accepted`.
pub async fn poll(State(st): State<AppState>, Path(id): Path<String>, h: HeaderMap) -> Response {
    let r = match load(&st, &id).await {
        Ok(r) => r,
        Err(e) => return *e,
    };
    if let Err(e) = authed(&r, "GET", &format!("/api/v1/pairing/{id}"), b"", &h) {
        return *e;
    }
    let (how, reason, at): (Option<String>, Option<String>, Option<Horodate>) = sqlx::query_as(
        "SELECT decided_how, reason, decided_at FROM pairing_requests WHERE id = $1",
    )
    .bind(&id)
    .fetch_one(&st.pool)
    .await
    .unwrap_or_default();
    let mut v = json!({ "state": r.state, "code": r.code, "expires_at": super::station::utc(r.expires_at),
        "decided_by": how, "reason": reason, "decided_at": at.map(super::station::utc),
        "message": super::pairing_auto::station_message(&r.state, how.as_deref(), reason.as_deref()) });
    if r.state == "accepted" {
        if let (Some(mp), Some(tk)) = (&r.mountpoint, &r.token) {
            let Some((ca, fp, _)) = crate::tls::public_info(&st.cfg.tls_dir) else {
                return err(StatusCode::CONFLICT, "ca_changed", "AC indisponible");
            };
            if fp != r.ca_fp {
                return err(
                    StatusCode::CONFLICT,
                    "ca_changed",
                    "AC modifiée : recommencer",
                );
            }
            let Some(key) = super::updates::public_key(&st).await else {
                return err(
                    StatusCode::SERVICE_UNAVAILABLE,
                    "key_unavailable",
                    "clé indisponible",
                );
            };
            let bases = match station_bases(&st, &id, mp, tk).await {
                Ok(b) => b,
                Err(_) => {
                    return err(
                        StatusCode::INTERNAL_SERVER_ERROR,
                        "internal",
                        "erreur interne",
                    )
                }
            };
            v["hub"] = json!({
                "mountpoint": mp, "token": tk, "scopes": r.scopes,
                "ca_pem": ca,
                "update_signing_key": key,
                "caster_port": st.cfg.public_caster_port.unwrap_or(2101),
                "bases": bases,
            });
        }
    }
    Json(v).into_response()
}

/// Bases remises à la Station (11/11) : pour chaque récepteur relié, sa base, son jeton et les
/// identifiants de source générés par le hub pour publier sur son caster (jamais saisis ni
/// affichés). Demande d'avant (sans `links`) : la seule base, sans récepteur nommé.
async fn station_bases(st: &AppState, id: &str, mp: &str, tk: &str) -> sqlx::Result<Vec<Value>> {
    let links: Option<Value> =
        sqlx::query_scalar("SELECT links FROM pairing_requests WHERE id = $1")
            .bind(id)
            .fetch_one(&st.pool)
            .await?;
    let links: Vec<Value> = match links {
        Some(Value::Array(a)) if !a.is_empty() => a,
        _ => vec![json!({ "pipeline": null, "mountpoint": mp, "token": tk })],
    };
    let mut out = Vec::new();
    for l in links {
        let m = l["mountpoint"].as_str().unwrap_or_default().to_string();
        let src: Option<(Option<String>, Option<String>)> = sqlx::query_as(
            "SELECT source_user, source_password FROM bases WHERE mountpoint = $1 AND origin = 'local'",
        )
        .bind(&m)
        .fetch_optional(&st.pool)
        .await?;
        let (user, password) = src.unwrap_or_default();
        out.push(
            json!({ "pipeline": l["pipeline"], "mountpoint": m, "token": l["token"],
            "source_user": user, "source_password": password }),
        );
    }
    Ok(out)
}

/// Relie chaque nom de base à un jeton, dans la transaction de l'acceptation : base créée au
/// besoin (`create`), identifiants de source générés si la base n'en a pas. Rend `links`.
pub(super) async fn link_bases(
    tx: &mut sqlx::Transaction<'_, sqlx::Postgres>,
    pairs: &[(Option<String>, String)],
    create: bool,
    lat: Option<f64>,
    lon: Option<f64>,
    scopes: &[String],
    actor: i64,
) -> ApiResult<Vec<Value>> {
    let mut seen = std::collections::HashSet::new();
    let mut links = Vec::new();
    for (pipeline, mp) in pairs {
        if !seen.insert(mp.clone()) {
            return Err(ApiError::BadRequest(format!(
                "le nom « {mp} » est donné deux fois : un nom de base par récepteur"
            )));
        }
        let exists: bool =
            sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)")
                .bind(mp)
                .fetch_one(&mut **tx)
                .await?;
        let created = !exists && create;
        if created {
            if super::pairing_auto::hub_stream_named(tx, mp).await? {
                return Err(ApiError::Conflict(format!("le nom « {mp} » est déjà pris")));
            }
            super::pairing_auto::create_base_tx(tx, mp, lat, lon).await?;
        } else if !exists {
            return Err(ApiError::NotFound);
        }
        sqlx::query(
            "UPDATE bases SET source_user = COALESCE(NULLIF(source_user, ''), mountpoint),
                    source_password = COALESCE(NULLIF(source_password, ''), $2), updated_at = now()
              WHERE mountpoint = $1 AND origin = 'local'",
        )
        .bind(mp)
        .bind(random_token(16))
        .execute(&mut **tx)
        .await?;
        let (token, token_id) =
            super::station::mint_token_tx(tx, mp, scopes, Some(365), actor).await?;
        links.push(
            json!({ "pipeline": pipeline, "mountpoint": mp, "token": token,
            "token_id": token_id, "created": created }),
        );
    }
    Ok(links)
}

/// `POST /pairing/{id}/confirm` (signée) : configuration écrite ; jeton en clair effacé.
pub async fn confirm(
    State(st): State<AppState>,
    Path(id): Path<String>,
    h: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let r = match load(&st, &id).await {
        Ok(r) => r,
        Err(e) => return *e,
    };
    if let Err(e) = authed(
        &r,
        "POST",
        &format!("/api/v1/pairing/{id}/confirm"),
        &body,
        &h,
    ) {
        return *e;
    }
    if r.state == "done" {
        return Json(json!({ "state": "done" })).into_response();
    }
    if r.state != "accepted" {
        return err(StatusCode::CONFLICT, "bad_state", "demande non acceptée");
    }
    let updated = sqlx::query(
        "UPDATE pairing_requests SET state = 'done', token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), updated_at = now()
         WHERE id = $1 AND state = 'accepted' AND expires_at > clock_timestamp()",
    )
    .bind(&id)
    .execute(&st.pool)
    .await;
    match updated {
        Ok(v) if v.rows_affected() == 1 => {}
        Ok(_) => {
            return err(
                StatusCode::CONFLICT,
                "bad_state",
                "demande close ou expirée",
            )
        }
        Err(_) => {
            return err(
                StatusCode::INTERNAL_SERVER_ERROR,
                "internal",
                "erreur interne",
            )
        }
    }
    Json(json!({ "state": "done" })).into_response()
}

/// `POST /pairing/{id}/cancel` (signée) : la Station renonce à sa demande (« Annuler /
/// recommencer »). Une demande ouverte ou en attente est close (`cancelled`), aucun jeton n'est
/// émis, l'alerte est levée et la place est rendue tout de suite dans les bornes. Une demande
/// déjà close (refusée, expirée, annulée) reste telle quelle, sans erreur. Une demande acceptée
/// ou confirmée est refusée : la liaison a peut-être déjà été remise.
pub async fn cancel(
    State(st): State<AppState>,
    Path(id): Path<String>,
    h: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let r = match load(&st, &id).await {
        Ok(r) => r,
        Err(e) => return *e,
    };
    if let Err(e) = authed(
        &r,
        "POST",
        &format!("/api/v1/pairing/{id}/withdraw"),
        &body,
        &h,
    ) {
        return *e;
    }
    let closed = sqlx::query_scalar::<_, String>(
        "UPDATE pairing_requests SET state = 'cancelled', decided_by = 'station', token = NULL,
                updated_at = now()
          WHERE id = $1 AND state IN ('opened', 'pending') RETURNING state",
    )
    .bind(&id)
    .fetch_optional(&st.pool)
    .await;
    match closed {
        Ok(Some(_)) => {
            alerts::resolve(&st.pool, &format!("pairing:{id}")).await;
            return Json(json!({ "state": "cancelled" })).into_response();
        }
        Ok(None) => {}
        Err(_) => {
            return err(
                StatusCode::INTERNAL_SERVER_ERROR,
                "internal",
                "erreur interne",
            )
        }
    }
    // Rien n'a changé : l'état a pu bouger entre la lecture et l'écriture (acceptation
    // concurrente), on le relit.
    let state: Option<String> =
        match sqlx::query_scalar("SELECT state FROM pairing_requests WHERE id = $1")
            .bind(&id)
            .fetch_optional(&st.pool)
            .await
        {
            Ok(s) => s,
            Err(_) => {
                return err(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    "internal",
                    "erreur interne",
                )
            }
        };
    match state.as_deref() {
        Some(s @ ("refused" | "expired" | "cancelled")) => {
            Json(json!({ "state": s })).into_response()
        }
        Some("accepted" | "done") => err(
            StatusCode::CONFLICT,
            "already_accepted",
            "demande déjà acceptée : la liaison a peut-être été remise, ne pas annuler",
        ),
        _ => err(StatusCode::CONFLICT, "bad_state", "état inattendu"),
    }
}

/// `GET /pairing` (opérateur) : demandes en attente et récentes.
pub async fn list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    expire(&st.pool).await?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(json_build_object('id', id, 'state', state, 'name', name,
                 'edition', edition, 'version', version, 'peer_ip', peer_ip,
                 'proposed', proposed, 'mountpoint', mountpoint, 'created_at', created_at,
                 'expires_at', expires_at, 'decided_by', decided_by, 'decided_how', decided_how,
                 'decided_at', decided_at, 'reason', reason, 'lat', lat, 'lon', lon, 'receivers', receivers,
                 'created_base', created_base, 'auto_checks', auto_checks, 'pipelines', pipelines,
                 'existing_base', (SELECT state FROM bases b WHERE b.mountpoint = proposed[1])) ORDER BY created_at DESC), '[]'::json)
           FROM pairing_requests
          WHERE state = 'pending' OR (state <> 'opened' AND updated_at > now() - interval '1 day')",
    )
    .fetch_one(&st.pool)
    .await?;
    let auto = super::pairing_auto::policy(&st.pool).await.enabled;
    Ok(Json(
        json!({ "requests": v, "default_scopes": DEFAULT_SCOPES, "auto_enabled": auto }),
    ))
}

#[derive(Deserialize)]
pub struct Accept {
    /// Nom de la base (un seul récepteur, clients d'avant).
    #[serde(default)]
    mountpoint: Option<String>,
    /// Un nom de base par récepteur de la demande (11/11), dans l'ordre de `pipelines`.
    #[serde(default)]
    mountpoints: Option<Vec<String>>,
    scopes: Option<Vec<String>>,
    /// Code lu sur la page de la Station et saisi par l'opérateur. Facultatif (clients d'avant) ;
    /// fourni, il est vérifié ici et pas seulement dans le navigateur.
    code: Option<String>,
    /// Base absente : la créer (locale, « en validation », position approchée de la Station).
    /// Sans ce drapeau, une base inconnue reste une erreur 404 (faute de frappe).
    create: Option<bool>,
}

/// Code tel qu'un humain le recopie : casse, espaces et tiret ignorés, et les confusions prévues
/// par l'alphabet de Crockford (O pour 0, I ou L pour 1).
fn typed_code(code: &str) -> String {
    code.chars()
        .filter(|c| !c.is_whitespace() && *c != '-')
        .map(|c| match c.to_ascii_uppercase() {
            'O' => '0',
            'I' | 'L' => '1',
            c => c,
        })
        .collect()
}

/// `POST /pairing/{id}/accept` (opérateur) : émet le jeton pour la base choisie.
pub async fn accept(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: HeaderMap,
    Path(id): Path<String>,
    Body(b): Body<Accept>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    expire(&st.pool).await?;
    let mut tx = st.pool.begin().await?;
    let row: Option<(String, Horodate, Option<String>)> = sqlx::query_as(
        "SELECT state, expires_at, code FROM pairing_requests WHERE id=$1 FOR UPDATE",
    )
    .bind(&id)
    .fetch_optional(&mut *tx)
    .await?;
    let Some((state, expires, code)) = row else {
        return Err(ApiError::NotFound);
    };
    let (lat, lon): (Option<f64>, Option<f64>) =
        sqlx::query_as("SELECT lat, lon FROM pairing_requests WHERE id = $1")
            .bind(&id)
            .fetch_one(&mut *tx)
            .await?;
    if state != "pending" || expires <= Horodate::now() {
        return Err(ApiError::Conflict(
            "demande close, déjà acceptée ou expirée".into(),
        ));
    }
    // Le code lu sur la Station est exigé : le hub ne l'affiche plus, l'administrateur le tape.
    let Some(typed) = &b.code else {
        return Err(ApiError::BadRequest(
            "code attendu : celui affiché sur la page de la Station".into(),
        ));
    };
    {
        if code.as_deref().map(typed_code) != Some(typed_code(typed)) {
            return Err(ApiError::Conflict(
                "le code saisi n'est pas celui de cette demande : le relire sur la page de la Station"
                    .into(),
            ));
        }
    }
    let scopes = b
        .scopes
        .unwrap_or_else(|| DEFAULT_SCOPES.iter().map(|s| s.to_string()).collect());
    // Récepteurs de la demande et noms de base choisis (un par récepteur ; un seul nom : le
    // premier récepteur, comme avant le 11/11).
    let pipes: Vec<String> =
        sqlx::query_scalar("SELECT pipelines FROM pairing_requests WHERE id = $1")
            .bind(&id)
            .fetch_one(&mut *tx)
            .await?;
    let names: Vec<String> = match (&b.mountpoints, &b.mountpoint) {
        (Some(v), _) if !v.is_empty() => v.iter().map(|m| m.trim().to_string()).collect(),
        (_, Some(m)) => vec![m.trim().to_string()],
        _ => {
            return Err(ApiError::BadRequest(
                "mountpoint ou mountpoints : nom de la base attendu".into(),
            ))
        }
    };
    if names.len() > pipes.len().max(1) {
        return Err(ApiError::BadRequest(
            "plus de noms de base que de récepteurs dans la demande".into(),
        ));
    }
    let pairs: Vec<(Option<String>, String)> = names
        .iter()
        .enumerate()
        .map(|(i, m)| (pipes.get(i).cloned(), m.clone()))
        .collect();
    let links = link_bases(
        &mut tx,
        &pairs,
        b.create == Some(true),
        lat,
        lon,
        &scopes,
        u.id,
    )
    .await?;
    let created = links.iter().any(|l| l["created"] == true);
    let mp = names[0].clone();
    let token = links[0]["token"].as_str().unwrap_or_default().to_string();
    let token_id = links[0]["token_id"]
        .as_str()
        .unwrap_or_default()
        .to_string();
    let n = sqlx::query(
        "UPDATE pairing_requests SET state='accepted', mountpoint=$2, token=$3, token_id=$4,
          scopes=$5, decided_by=$6, decided_how='admin', decided_at=now(), created_base=$7, links=$8, updated_at=now()
         WHERE id=$1 AND state='pending' AND expires_at > clock_timestamp()",
    )
    .bind(&id)
    .bind(&mp)
    .bind(&token)
    .bind(&token_id)
    .bind(&scopes)
    .bind(&u.name)
    .bind(created)
    .bind(Value::Array(links.clone()))
    .execute(&mut *tx)
    .await?
    .rows_affected();
    if n != 1 {
        return Err(ApiError::Conflict("demande expirée".into()));
    }
    tx.commit().await?;
    if created {
        let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    }
    alerts::resolve(&st.pool, &format!("pairing:{id}")).await;
    let mountpoints: Vec<&str> = names.iter().map(String::as_str).collect();
    Ok(Json(
        json!({ "accepted": true, "mountpoint": mp, "mountpoints": mountpoints, "token_id": token_id, "created_base": created }),
    ))
}

/// `POST /pairing/{id}/refuse` (opérateur).
/// Corps facultatif : `{"reason": "…"}`, le motif que la Station affiche.
pub async fn refuse(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
    body: axum::body::Bytes,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let reason = if body.is_empty() {
        None
    } else {
        let v: Value = serde_json::from_slice(&body)
            .map_err(|_| ApiError::BadRequest("corps attendu : {\"reason\": \"…\"}".into()))?;
        super::pairing_auto::clean_reason(v["reason"].as_str())
    };
    let n = sqlx::query(
        "UPDATE pairing_requests SET state = 'refused', decided_by = $2, decided_how = 'admin', decided_at = now(),
                reason = $3, token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), updated_at = now()
          WHERE id = $1 AND state IN ('opened', 'pending')",
    )
    .bind(&id)
    .bind(&u.name)
    .bind(&reason)
    .execute(&st.pool)
    .await?
    .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    alerts::resolve(&st.pool, &format!("pairing:{id}")).await;
    Ok(Json(json!({ "refused": true, "reason": reason })))
}

/// Public enrollment is HTTPS-only even when certificate files exist on an HTTP listener.
pub async fn tls_only(req: axum::extract::Request, next: axum::middleware::Next) -> Response {
    if req.extensions().get::<super::station::Transport>() != Some(&super::station::Transport::Tls)
    {
        return err(
            StatusCode::FORBIDDEN,
            "tls_required",
            "HTTPS requis pour l'appairage",
        );
    }
    let mut response = next.run(req).await;
    response.headers_mut().insert(
        "cache-control",
        axum::http::HeaderValue::from_static("no-store"),
    );
    response
}

/// Periodic erasure: expired plaintext is never returned and is cleared without new requests.
pub fn spawn_expiry(pool: sqlx::PgPool) {
    tokio::spawn(async move {
        let mut timer = tokio::time::interval(std::time::Duration::from_secs(1));
        timer.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
        loop {
            timer.tick().await;
            if let Err(e) = expire(&pool).await {
                tracing::warn!("pairing expiry failed: {e}");
            }
        }
    });
}

fn boxed_err(status: StatusCode, code: &str, message: &str) -> Box<Response> {
    Box::new(err(status, code, message))
}

#[cfg(test)]
mod tests {
    use super::typed_code;

    #[test]
    fn code_saisi_par_un_humain() {
        // Casse, espaces, tiret et confusions de lecture (O/0, I ou L/1) : même code.
        for typed in [
            "K7Q0-91MP",
            " k7q0-91mp ",
            "K7Q091MP",
            "k7qo 9lmp",
            "K7QO-9IMP",
        ] {
            assert_eq!(typed_code(typed), "K7Q091MP", "{typed}");
        }
        // Un autre code reste un autre code.
        for other in ["K7Q0-91MQ", "K7Q0-91M", "", "0000-0000"] {
            assert_ne!(typed_code(other), "K7Q091MP", "{other}");
        }
    }
}
