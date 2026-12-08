//! Appareils de rover (contrat R2), « ma session vue du hub » (R6) et quotas de l'API des rovers
//! (R11).
//!
//! Un appareil est enregistré par un compte du hub ; il reçoit une seule fois un jeton d'API
//! `rv1.<id12>.<secret32>` (empreinte argon2 gardée) et des identifiants NTRIP propres (nom
//! d'utilisateur aléatoire, dont le hub ne garde que l'empreinte SHA-256). Une session NTRIP est à
//! l'appareil si le nom annoncé au caster (patch 0005) a la même empreinte, ou si elle passe par la
//! passerelle WebSocket avec un ticket de cet appareil. Le caster ne vérifie pas encore les rovers :
//! le nom NTRIP, aléatoire et jamais publié, tient lieu de secret de rattachement.

use super::rover::{public_bases, PublicBase};
use super::rover_apps::Manager;
use super::station::{instance_id, request_id, utc, StationError, API_VERSION};
use crate::auth::{hash_password, random_token, verify_password, Role};
use crate::state::AppState;
use crate::sync::Recover;
use axum::extract::{FromRequestParts, Path, Request, State};
use axum::http::request::Parts;
use axum::http::{HeaderValue, StatusCode};
use axum::middleware::Next;
use axum::response::{IntoResponse, Response};
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};

type RResult = Result<Response, StationError>;

pub const DEVICE_SCOPES: [&str; 3] = ["session:read", "files:request", "privacy:erase"];
const MAX_DEVICES_PER_OWNER: i64 = 50;

/// Nom NTRIP émis par le hub (`rv-…` pour un appareil, `ws-…` pour la passerelle). Seuls ces noms
/// sont gardés (par leur empreinte) : le nom choisi par un utilisateur d'un autre logiciel ne l'est
/// jamais, son empreinte serait réversible par dictionnaire.
pub fn is_hub_user(u: &str) -> bool {
    (u.starts_with("rv-") || u.starts_with("ws-"))
        && u.len() >= 23
        && u[3..].bytes().all(|b| b.is_ascii_alphanumeric())
}

/// Empreinte SHA-256 (hexadécimal) d'un nom d'utilisateur NTRIP.
pub fn user_hash(user: &str) -> String {
    let d = ring::digest::digest(&ring::digest::SHA256, user.as_bytes());
    d.as_ref().iter().map(|b| format!("{b:02x}")).collect()
}

fn unauthorized(code: &'static str) -> StationError {
    StationError::new(StatusCode::UNAUTHORIZED, code, "jeton d'appareil refusé")
}

pub(crate) fn reply(status: StatusCode, v: Value) -> Response {
    let mut r = (status, v.to_string()).into_response();
    let h = r.headers_mut();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    h.insert("api-version", HeaderValue::from_static(API_VERSION));
    if let Ok(v) = HeaderValue::from_str(&request_id()) {
        h.insert("x-request-id", v);
    }
    r
}

pub fn parse_device_token(t: &str) -> Option<(&str, &str)> {
    let rest = t.strip_prefix("rv1.")?;
    let (id, secret) = rest.split_once('.')?;
    let ok = |s: &str, n: usize| s.len() == n && s.bytes().all(|b| b.is_ascii_alphanumeric());
    (ok(id, 12) && ok(secret, 32)).then_some((id, secret))
}

/// Appareil authentifié par son jeton `rv1`.
pub struct Device {
    pub id: String,
    pub ntrip_user_hash: String,
    pub scopes: Vec<String>,
}

impl Device {
    pub fn require_scope(&self, scope: &str) -> Result<(), StationError> {
        self.require(scope)
    }

    fn require(&self, scope: &str) -> Result<(), StationError> {
        if self.scopes.iter().any(|s| s == scope) {
            Ok(())
        } else {
            Err(StationError::new(
                StatusCode::FORBIDDEN,
                "scope_missing",
                format!("portée {scope} absente du jeton"),
            ))
        }
    }
}

/// Lit et vérifie un jeton d'appareil ; `None` si aucun en-tête `Authorization` n'est présent.
pub async fn device_from_parts(
    parts: &Parts,
    st: &AppState,
) -> Result<Option<Device>, StationError> {
    if parts.uri.query().is_some_and(|q| {
        q.contains("token=") || q.contains("rv1.") || q.contains("st1.") || q.contains("ra1.")
    }) {
        return Err(unauthorized("token_in_url"));
    }
    let Some(header) = parts
        .headers
        .get(axum::http::header::AUTHORIZATION)
        .and_then(|v| v.to_str().ok())
    else {
        return Ok(None);
    };
    let tok = header
        .strip_prefix("Bearer ")
        .ok_or_else(|| unauthorized("token_format"))?
        .trim();
    if tok.starts_with("st1.") || tok.starts_with("ra1.") {
        return Err(StationError::new(
            StatusCode::FORBIDDEN,
            "wrong_audience",
            "jeton d'une autre famille (station ou application) : refusé sur les routes de rover",
        ));
    }
    let (id, secret) = parse_device_token(tok).ok_or_else(|| unauthorized("token_format"))?;
    let row = sqlx::query(
        "SELECT token_hash, ntrip_user_hash, scopes, revoked_at IS NOT NULL AS revoked,
                (last_used_at IS NULL OR last_used_at < now() - interval '60 seconds') AS touch
           FROM rover_devices WHERE id = $1",
    )
    .bind(id)
    .fetch_optional(&st.pool)
    .await?
    .ok_or_else(|| unauthorized("token_unknown"))?;
    // Secret vérifié d'abord : sans lui, on ne dit pas si l'identifiant existe ou est révoqué.
    let hash: String = row.get("token_hash");
    let secret = secret.to_string();
    let ok = tokio::task::spawn_blocking(move || verify_password(&secret, &hash))
        .await
        .unwrap_or(false);
    if !ok {
        return Err(unauthorized("token_unknown"));
    }
    if row.get::<bool, _>("revoked") {
        return Err(unauthorized("token_revoked"));
    }
    // Quota de l'appareil, compté seulement pour un jeton vérifié (un jeton forgé ne peut ni
    // ouvrir de nouveaux quotas, ni épuiser celui d'un appareil dont il ne connaît pas le secret).
    if let Err(wait) = limiter().check(&format!("dev:{id}"), DEVICE_PER_MIN, Instant::now()) {
        return Err(StationError::new(
            StatusCode::TOO_MANY_REQUESTS,
            "quota_exceeded",
            format!("quota de {DEVICE_PER_MIN} requêtes par minute atteint pour cet appareil"),
        )
        .retry(wait));
    }
    if row.get::<bool, _>("touch") {
        let _ = sqlx::query("UPDATE rover_devices SET last_used_at = now() WHERE id = $1")
            .bind(id)
            .execute(&st.pool)
            .await;
    }
    Ok(Some(Device {
        id: id.to_string(),
        ntrip_user_hash: row.get("ntrip_user_hash"),
        scopes: row.get("scopes"),
    }))
}

impl FromRequestParts<AppState> for Device {
    type Rejection = StationError;

    async fn from_request_parts(parts: &mut Parts, st: &AppState) -> Result<Self, Self::Rejection> {
        device_from_parts(parts, st)
            .await?
            .ok_or_else(|| unauthorized("token_missing"))
    }
}

/// Appareil facultatif (routes publiques qui acceptent aussi un jeton d'appareil).
pub struct MaybeDevice(pub Option<Device>);

impl FromRequestParts<AppState> for MaybeDevice {
    type Rejection = StationError;

    async fn from_request_parts(parts: &mut Parts, st: &AppState) -> Result<Self, Self::Rejection> {
        Ok(MaybeDevice(device_from_parts(parts, st).await?))
    }
}

// ---------------------------------------------------------------------------------------------
// R2 : enregistrement, liste, révocation (compte du hub)

#[derive(Deserialize)]
pub struct NewDevice {
    #[serde(default)]
    name: String,
}

fn clean_name(s: &str) -> String {
    s.chars()
        .filter(|c| !c.is_control())
        .take(64)
        .collect::<String>()
        .trim()
        .to_string()
}

pub async fn create(State(st): State<AppState>, m: Manager, body: axum::body::Bytes) -> RResult {
    if let Manager::User(u) = &m {
        if u.role == Role::Viewer {
            return Err(StationError::new(
                StatusCode::FORBIDDEN,
                "forbidden",
                "un compte en lecture seule ne peut pas enregistrer d'appareil",
            ));
        }
    }
    let b: NewDevice = if body.is_empty() {
        NewDevice {
            name: String::new(),
        }
    } else {
        serde_json::from_slice(&body).map_err(|_| {
            StationError::new(
                StatusCode::BAD_REQUEST,
                "invalid_body",
                "JSON attendu : {\"name\": \"…\"}",
            )
        })?
    };
    // Plafond d'appareils actifs : par compte, ou celui de l'application.
    let (owner_id, app_id, max, n): (Option<i64>, Option<String>, i64, i64) = match &m {
        Manager::User(u) => {
            let n: i64 = sqlx::query_scalar(
                "SELECT count(*) FROM rover_devices WHERE owner_id = $1 AND revoked_at IS NULL",
            )
            .bind(u.id)
            .fetch_one(&st.pool)
            .await?;
            (Some(u.id), None, MAX_DEVICES_PER_OWNER, n)
        }
        Manager::App { id, max_devices } => {
            let n: i64 = sqlx::query_scalar(
                "SELECT count(*) FROM rover_devices WHERE app_id = $1 AND revoked_at IS NULL",
            )
            .bind(id)
            .fetch_one(&st.pool)
            .await?;
            (None, Some(id.clone()), *max_devices, n)
        }
    };
    if n >= max {
        return Err(StationError::new(
            StatusCode::UNPROCESSABLE_ENTITY,
            "too_many_devices",
            format!("{max} appareils actifs au plus"),
        ));
    }
    let id = random_token(12);
    let secret = random_token(32);
    let ntrip_user = format!("rv-{}", random_token(20));
    let ntrip_password = random_token(16);
    let s2 = secret.clone();
    let hash = tokio::task::spawn_blocking(move || hash_password(&s2))
        .await
        .map_err(|_| {
            StationError::new(StatusCode::SERVICE_UNAVAILABLE, "unavailable", "réessayer")
        })?
        .map_err(|_| {
            StationError::new(StatusCode::SERVICE_UNAVAILABLE, "unavailable", "réessayer")
        })?;
    let scopes: Vec<String> = DEVICE_SCOPES.iter().map(|s| s.to_string()).collect();
    sqlx::query(
        "INSERT INTO rover_devices (id, owner_id, app_id, name, token_hash, ntrip_user_hash, scopes)
         VALUES ($1, $2, $3, $4, $5, $6, $7)",
    )
    .bind(&id)
    .bind(owner_id)
    .bind(&app_id)
    .bind(clean_name(&b.name))
    .bind(&hash)
    .bind(user_hash(&ntrip_user))
    .bind(&scopes)
    .execute(&st.pool)
    .await?;
    Ok(reply(
        StatusCode::CREATED,
        json!({
            "id": id, "name": clean_name(&b.name), "scopes": scopes,
            "token": format!("rv1.{id}.{secret}"),
            "ntrip": {
                "user": ntrip_user, "password": ntrip_password,
                "note": "le caster ne vérifie pas encore les rovers : le nom d'utilisateur rattache la session à l'appareil ; le mot de passe n'est pas conservé par le hub"
            },
            "note": "jeton et identifiants affichés une seule fois"
        }),
    ))
}

pub async fn list(State(st): State<AppState>, m: Manager) -> RResult {
    let (all, owner, app) = scope_of(&m);
    let rows = sqlx::query(
        "SELECT d.id, d.name, d.scopes, d.app_id, d.created_at, d.last_used_at, d.revoked_at,
                (SELECT count(*) FROM sessions s WHERE s.ended_at IS NULL AND s.user_hash = d.ntrip_user_hash) AS open_sessions
           FROM rover_devices d
          WHERE ($1 OR d.owner_id = $2 OR d.app_id = $3) ORDER BY d.created_at DESC LIMIT 500",
    )
    .bind(all)
    .bind(owner)
    .bind(app)
    .fetch_all(&st.pool)
    .await?;
    let items: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({
                "id": r.get::<String, _>("id"), "name": r.get::<String, _>("name"),
                "scopes": r.get::<Vec<String>, _>("scopes"),
                "app_id": r.get::<Option<String>, _>("app_id"),
                "created_at_utc": utc(r.get("created_at")),
                "last_used_at_utc": r.get::<Option<Horodate>, _>("last_used_at").map(utc),
                "revoked_at_utc": r.get::<Option<Horodate>, _>("revoked_at").map(utc),
                "open_sessions": r.get::<i64, _>("open_sessions"),
            })
        })
        .collect();
    Ok(reply(StatusCode::OK, json!({ "devices": items })))
}

pub async fn revoke(State(st): State<AppState>, m: Manager, Path(id): Path<String>) -> RResult {
    let (all, owner, app) = scope_of(&m);
    let n = sqlx::query(
        "UPDATE rover_devices SET revoked_at = now()
          WHERE id = $1 AND revoked_at IS NULL AND ($2 OR owner_id = $3 OR app_id = $4)",
    )
    .bind(&id)
    .bind(all)
    .bind(owner)
    .bind(app)
    .execute(&st.pool)
    .await?
    .rows_affected();
    if n > 0 {
        forget_device(&id);
    }
    if n == 0 {
        return Err(StationError::new(
            StatusCode::NOT_FOUND,
            "device_unknown",
            "appareil inconnu, déjà révoqué ou d'un autre compte",
        ));
    }
    Ok(reply(StatusCode::OK, json!({ "id": id, "revoked": true })))
}

/// Qui demande un effacement (R10) : l'appareil lui-même (portée `privacy:erase`), ou qui le gère.
pub enum Eraser {
    Device(Device),
    Manager(Manager),
}

impl FromRequestParts<AppState> for Eraser {
    type Rejection = Response;

    async fn from_request_parts(parts: &mut Parts, st: &AppState) -> Result<Self, Self::Rejection> {
        let is_device = parts
            .headers
            .get(axum::http::header::AUTHORIZATION)
            .and_then(|v| v.to_str().ok())
            .is_some_and(|h| h.trim_start_matches("Bearer ").trim().starts_with("rv1."));
        if is_device {
            Device::from_request_parts(parts, st)
                .await
                .map(Eraser::Device)
                .map_err(IntoResponse::into_response)
        } else {
            Manager::from_request_parts(parts, st)
                .await
                .map(Eraser::Manager)
        }
    }
}

/// `POST /api/v1/rover/devices/{id}/erase` (R10) : efface l'appareil, ses sessions (terminées :
/// supprimées ; en cours : coupées et détachées), ses traces GGA, ses événements et ses fichiers
/// RINEX. Idempotent par identifiant : une nouvelle demande rend la même réponse.
pub async fn erase(State(st): State<AppState>, who: Eraser, Path(id): Path<String>) -> RResult {
    let forbidden = || {
        StationError::new(
            StatusCode::NOT_FOUND,
            "device_unknown",
            "appareil inconnu ou d'un autre compte",
        )
    };
    let allowed = |owner: Option<i64>, app: Option<&str>| -> Result<(), StationError> {
        match &who {
            Eraser::Device(d) => {
                d.require("privacy:erase")?;
                if d.id == id {
                    Ok(())
                } else {
                    Err(StationError::new(
                        StatusCode::FORBIDDEN,
                        "forbidden",
                        "un appareil ne peut effacer que lui-même",
                    ))
                }
            }
            Eraser::Manager(m) => {
                let (all, o, a) = scope_of(m);
                if all || (o.is_some() && o == owner) || (a.is_some() && a.as_deref() == app) {
                    Ok(())
                } else {
                    Err(forbidden())
                }
            }
        }
    };
    let done = |at: Horodate| {
        reply(
            StatusCode::ACCEPTED,
            json!({ "id": id, "erased": true, "erased_at_utc": utc(at) }),
        )
    };
    // Déjà effacé : même réponse (idempotence), pour qui gérait l'appareil.
    if let Some(r) =
        sqlx::query("SELECT owner_id, app_id, erased_at FROM rover_erasures WHERE device_id = $1")
            .bind(&id)
            .fetch_optional(&st.pool)
            .await?
    {
        allowed(
            r.get("owner_id"),
            r.get::<Option<String>, _>("app_id").as_deref(),
        )?;
        return Ok(done(r.get("erased_at")));
    }
    let d =
        sqlx::query("SELECT owner_id, app_id, ntrip_user_hash FROM rover_devices WHERE id = $1")
            .bind(&id)
            .fetch_optional(&st.pool)
            .await?
            .ok_or_else(forbidden)?;
    let owner: Option<i64> = d.get("owner_id");
    let app: Option<String> = d.get("app_id");
    allowed(owner, app.as_deref())?;
    // Nom NTRIP de l'appareil et noms à usage unique de ses sessions par la passerelle.
    let mut hashes: Vec<String> = vec![d.get("ntrip_user_hash")];
    hashes.extend(gateway_hashes(&id));
    let jobs: Vec<String> = sqlx::query_scalar(
        "SELECT id FROM rinex_jobs WHERE device_id = $1
         UNION ALL SELECT id FROM ppk_jobs WHERE device_id = $1",
    )
    .bind(&id)
    .fetch_all(&st.pool)
    .await?;
    let mut tx = st.pool.begin().await?;
    let open: Vec<i64> = sqlx::query_scalar(
        "SELECT caster_id FROM sessions WHERE user_hash = ANY($1) AND ended_at IS NULL",
    )
    .bind(&hashes)
    .fetch_all(&mut *tx)
    .await?;
    sqlx::query(
        "DELETE FROM gga_points WHERE session_id IN (SELECT id FROM sessions WHERE user_hash = ANY($1))",
    )
    .bind(&hashes)
    .execute(&mut *tx)
    .await?;
    sqlx::query("DELETE FROM sessions WHERE user_hash = ANY($1) AND ended_at IS NOT NULL")
        .bind(&hashes)
        .execute(&mut *tx)
        .await?;
    // Sessions en cours : détachées de l'appareil et ramenées à 0,1°, puis coupées.
    sqlx::query(
        "UPDATE sessions SET user_hash = NULL,
                lat = round(lat::numeric, 1)::float8, lon = round(lon::numeric, 1)::float8
          WHERE user_hash = ANY($1)",
    )
    .bind(&hashes)
    .execute(&mut *tx)
    .await?;
    sqlx::query("DELETE FROM rover_devices WHERE id = $1")
        .bind(&id)
        .execute(&mut *tx)
        .await?;
    let at: Horodate = sqlx::query_scalar(
        "INSERT INTO rover_erasures (device_id, owner_id, app_id) VALUES ($1, $2, $3) RETURNING erased_at",
    )
    .bind(&id)
    .bind(owner)
    .bind(&app)
    .fetch_one(&mut *tx)
    .await?;
    tx.commit().await?;
    forget_device(&id);
    for c in open {
        let _ = st.mapi.drop_session(c).await;
    }
    let dir = super::rover_rinex::jobs_dir(&st);
    for j in jobs
        .iter()
        .filter(|j| j.bytes().all(|b| b.is_ascii_alphanumeric()))
    {
        let _ = tokio::fs::remove_dir_all(dir.join(j)).await;
    }
    tracing::info!(device = %id, "appareil de rover effacé (R10)");
    Ok(done(at))
}

/// Portée d'un gestionnaire : (tout voir, compte propriétaire, application).
fn scope_of(m: &Manager) -> (bool, Option<i64>, Option<String>) {
    match m {
        Manager::User(u) => (
            matches!(u.role, Role::Operator | Role::Admin),
            Some(u.id),
            None,
        ),
        Manager::App { id, .. } => (false, None, Some(id.clone())),
    }
}

/// Appareil révoqué : sessions de la passerelle fermées à leur prochain contrôle (≤ 5 s), noms
/// oubliés. Une session NTRIP directe ne peut pas être coupée tant que le caster n'authentifie pas
/// les rovers ; elle n'est simplement plus rattachée à l'appareil pour l'API.
pub(crate) fn forget_device(id: &str) {
    revoked_devices().recover().insert(id.to_string());
    gateway_users().recover().retain(|_, (d, _)| d != id);
}

// ---------------------------------------------------------------------------------------------
// Passerelle WebSocket : sessions ouvertes avec un ticket d'appareil

fn revoked_devices() -> &'static Mutex<std::collections::HashSet<String>> {
    static R: OnceLock<Mutex<std::collections::HashSet<String>>> = OnceLock::new();
    R.get_or_init(|| Mutex::new(std::collections::HashSet::new()))
}

/// Vrai si l'appareil a été révoqué depuis le démarrage : ses sessions de passerelle se ferment.
pub fn device_revoked(device_id: &str) -> bool {
    revoked_devices().recover().contains(device_id)
}

fn gateway_users() -> &'static Mutex<HashMap<String, (String, Instant)>> {
    static G: OnceLock<Mutex<HashMap<String, (String, Instant)>>> = OnceLock::new();
    G.get_or_init(|| Mutex::new(HashMap::new()))
}

/// Nom NTRIP à usage unique pour une session de passerelle d'un appareil ; rattaché en mémoire.
pub fn gateway_user_for(device_id: &str) -> String {
    let user = format!("ws-{}", random_token(24));
    let mut g = gateway_users().recover();
    let now = Instant::now();
    g.retain(|_, (_, t)| now.duration_since(*t) < Duration::from_secs(7 * 86400));
    g.insert(user_hash(&user), (device_id.to_string(), now));
    user
}

pub fn gateway_forget(user: &str) {
    gateway_users().recover().remove(&user_hash(user));
}

/// Appareil d'une session de passerelle, d'après l'empreinte de son nom NTRIP.
pub fn gateway_device_of(hash: &str) -> Option<String> {
    gateway_users().recover().get(hash).map(|(d, _)| d.clone())
}

fn gateway_hashes(device_id: &str) -> Vec<String> {
    gateway_users()
        .recover()
        .iter()
        .filter(|(_, (d, _))| d == device_id)
        .map(|(h, _)| h.clone())
        .collect()
}

// ---------------------------------------------------------------------------------------------
// R6 : ma session vue du hub

pub async fn session(State(st): State<AppState>, d: Device) -> RResult {
    d.require("session:read")?;
    let instance = instance_id(&st).await?;
    let mut hashes = gateway_hashes(&d.id);
    hashes.push(d.ntrip_user_hash.clone());
    let rows = sqlx::query(
        "SELECT s.id, s.started_at, s.mountpoint, s.virtual_mountpoint, s.distance_km, s.sent_bytes,
                s.user_agent, s.vbs_active,
                r.class, r.last_quality, r.gga_count, r.gga_bad_count, r.last_diff_age, r.fix_losses,
                COALESCE((SELECT array_agg(f.code ORDER BY f.code) FROM rover_flags f
                           WHERE f.session_id = s.id AND f.closed_at IS NULL), '{}') AS flags
           FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id
          WHERE s.ended_at IS NULL AND s.kind = 'client' AND s.user_hash = ANY($1)
          ORDER BY s.started_at DESC LIMIT 4",
    )
    .bind(&hashes)
    .fetch_all(&st.pool)
    .await?;
    let bases = if rows.is_empty() {
        Vec::new()
    } else {
        public_bases(&st).await?
    };
    let find = |mp: &str| -> Option<&PublicBase> { bases.iter().find(|b| b.mountpoint == mp) };
    // Latence des flux servis, mesurée par le hub (dernier QC de deux minutes) : le rover peut
    // situer un âge de corrections élevé (base et amont, ou transport caster → rover).
    let served_mps: Vec<String> = rows
        .iter()
        .filter_map(|r| {
            let vbs: bool = r.get("vbs_active");
            let requested: Option<String> = r.get("mountpoint");
            let virt: Option<String> = r.get("virtual_mountpoint");
            if vbs {
                requested
            } else {
                virt.or(requested)
            }
        })
        .collect();
    let latency: std::collections::HashMap<String, f64> = if served_mps.is_empty() {
        Default::default()
    } else {
        sqlx::query_as::<_, (String, Option<f64>)>(
            "SELECT DISTINCT ON (mountpoint) mountpoint, latency_ms_avg FROM stream_qc
              WHERE mountpoint = ANY($1) AND at > now() - interval '2 minutes'
              ORDER BY mountpoint, at DESC",
        )
        .bind(&served_mps)
        .fetch_all(&st.pool)
        .await?
        .into_iter()
        .filter_map(|(mp, l)| l.map(|l| (mp, l / 1000.0)))
        .collect()
    };
    let quality = |q: Option<i16>| match q {
        Some(0) => "none",
        Some(1) => "autonomous",
        Some(2) => "dgnss",
        Some(4) => "fixed",
        Some(5) => "float",
        Some(6) => "dead_reckoning",
        Some(_) => "other",
        None => "unknown",
    };
    let sessions: Vec<Value> = rows
        .iter()
        .map(|r| {
            let requested: Option<String> = r.get("mountpoint");
            let virt: Option<String> = r.get("virtual_mountpoint");
            let vbs: bool = r.get("vbs_active");
            let served = if vbs {
                requested.clone()
            } else {
                virt.clone().or(requested.clone())
            };
            let base = served.as_deref().and_then(find);
            let base_latency = served.as_deref().and_then(|m| latency.get(m)).copied();
            let age = r.get::<Option<f32>, _>("last_diff_age").map(f64::from);
            let ua: String = r.get::<Option<String>, _>("user_agent").unwrap_or_default();
            json!({
                "session_id": format!("s-{}", r.get::<i64, _>("id")),
                "since_utc": utc(r.get("started_at")),
                "transport": if ua.starts_with(super::rover_ws::AGENT) { "websocket" } else { "ntrip" },
                "requested_mountpoint": requested,
                "served_mountpoint": served,
                "served_kind": if vbs { "virtual" } else { base.map(|b| b.kind).unwrap_or("unknown") },
                "base": base.map(|b| json!({
                    "fresh": b.fresh(), "age_s": b.age_s.map(|a| (a * 10.0).round() / 10.0),
                    "state": b.state, "health": b.health, "reference_generation": b.reference_generation,
                    "position_verdict": b.position_verdict,
                })),
                "baseline_km": r.get::<Option<f64>, _>("distance_km").map(|d| (d * 10.0).round() / 10.0),
                "gga": {
                    "quality": quality(r.get("last_quality")),
                    "correction_age_s": r.get::<Option<f32>, _>("last_diff_age"),
                    "count": r.get::<Option<i64>, _>("gga_count"),
                    "rejected": r.get::<Option<i64>, _>("gga_bad_count"),
                    "fix_losses": r.get::<Option<i32>, _>("fix_losses"),
                },
                "corrections": correction_delay(age, base_latency),
                "bytes_served": r.get::<i64, _>("sent_bytes"),
                "class": r.get::<Option<String>, _>("class"),
                "flags": r.get::<Vec<String>, _>("flags"),
            })
        })
        .collect();
    let mut m = serde_json::Map::new();
    m.insert("api_version".into(), json!(API_VERSION));
    m.insert("hub_instance_id".into(), json!(instance));
    m.insert("time_scale".into(), json!("UTC"));
    m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
    m.insert("stale_after_s".into(), json!(20));
    m.insert("device_id".into(), json!(d.id));
    m.insert("sessions".into(), Value::Array(sessions));
    Ok(reply(StatusCode::OK, Value::Object(m)))
}

/// Âge des corrections vu par le rover (GGA) rapporté à la latence du flux mesurée par le hub :
/// `ok` (≤ 3 s), `base` (le retard vient de la base ou de son amont), `transport` (caster → rover,
/// ou le rover lui-même), `unknown`. Un constat, jamais un ordre.
pub fn correction_delay(age_s: Option<f64>, base_latency_s: Option<f64>) -> Value {
    const OK_S: f64 = 3.0;
    let verdict = match (age_s, base_latency_s) {
        (None, _) => "unknown",
        (Some(a), _) if a <= OK_S => "ok",
        (Some(a), Some(l)) if l >= a - 1.0 => "base",
        (Some(_), Some(_)) => "transport",
        (Some(_), None) => "unknown",
    };
    json!({
        "age_s": age_s,
        "base_latency_s": base_latency_s.map(|l| (l * 10.0).round() / 10.0),
        "verdict": verdict,
    })
}

// ---------------------------------------------------------------------------------------------
// R11 : quotas

/// Seau à jetons par clé (adresse ou appareil).
pub struct Limiter {
    buckets: Mutex<HashMap<String, (f64, Instant)>>,
}

impl Limiter {
    pub fn new() -> Self {
        Self {
            buckets: Mutex::new(HashMap::new()),
        }
    }

    /// `per_min` requêtes par minute, rafale jusqu'à `per_min`. Rend le délai d'attente si refusé.
    pub fn check(&self, key: &str, per_min: f64, now: Instant) -> Result<(), u64> {
        self.check_rate(key, per_min, per_min / 60.0, now)
    }

    /// `per_hour` par heure, rafale jusqu'à `per_hour`.
    pub fn check_per_hour(&self, key: &str, per_hour: f64, now: Instant) -> Result<(), u64> {
        self.check_rate(key, per_hour, per_hour / 3600.0, now)
    }

    fn check_rate(&self, key: &str, capacity: f64, rate: f64, now: Instant) -> Result<(), u64> {
        let per_min = capacity;
        let mut b = self.buckets.recover();
        if b.len() > 100_000 {
            b.retain(|_, (_, t)| now.duration_since(*t) < Duration::from_secs(7200));
        }
        let e = b.entry(key.to_string()).or_insert((per_min, now));
        let elapsed = now.duration_since(e.1).as_secs_f64();
        e.0 = (e.0 + elapsed * rate).min(per_min);
        e.1 = now;
        if e.0 >= 1.0 {
            e.0 -= 1.0;
            Ok(())
        } else {
            Err(((1.0 - e.0) / rate).ceil().max(1.0) as u64)
        }
    }
}

impl Default for Limiter {
    fn default() -> Self {
        Self::new()
    }
}

pub(crate) fn limiter() -> &'static Limiter {
    static L: OnceLock<Limiter> = OnceLock::new();
    L.get_or_init(Limiter::new)
}

pub const PUBLIC_PER_MIN: f64 = 60.0;
pub const DEVICE_PER_MIN: f64 = 30.0;

/// Intercepteur des routes de rover : 60 requêtes par minute et par adresse, pour toutes les
/// requêtes, avec ou sans jeton (contrat R11). Le quota de 30 par minute d'un appareil s'y ajoute,
/// compté après vérification de son jeton (`device_from_parts`).
pub async fn rate_limit(req: Request, next: Next) -> Response {
    let ip = crate::clientip::client_ip(req.extensions(), req.headers())
        .map(|ip| ip.to_string())
        .unwrap_or_else(|| "inconnue".into());
    let per_min = PUBLIC_PER_MIN;
    match limiter().check(&format!("ip:{ip}"), per_min, Instant::now()) {
        Ok(()) => next.run(req).await,
        Err(wait) => StationError::new(
            StatusCode::TOO_MANY_REQUESTS,
            "quota_exceeded",
            format!("quota de {per_min} requêtes par minute atteint pour cette adresse"),
        )
        .retry(wait)
        .into_response(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ou_se_perd_le_retard_des_corrections() {
        assert_eq!(correction_delay(None, Some(0.5))["verdict"], "unknown");
        assert_eq!(correction_delay(Some(1.0), None)["verdict"], "ok");
        assert_eq!(correction_delay(Some(8.0), Some(7.5))["verdict"], "base");
        assert_eq!(
            correction_delay(Some(8.0), Some(0.4))["verdict"],
            "transport"
        );
        assert_eq!(correction_delay(Some(8.0), None)["verdict"], "unknown");
        assert_eq!(
            correction_delay(Some(8.0), Some(0.44))["base_latency_s"],
            0.4
        );
    }

    #[test]
    fn jetons_d_appareil() {
        let t = format!("rv1.{}.{}", "a".repeat(12), "b".repeat(32));
        assert!(parse_device_token(&t).is_some());
        assert!(parse_device_token("st1.aaaaaaaaaaaa.bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb").is_none());
        assert!(parse_device_token("rv1.court.bbbb").is_none());
    }

    #[test]
    fn empreinte_du_nom_ntrip() {
        let h = user_hash("rv-abc");
        assert_eq!(h.len(), 64);
        assert_eq!(h, user_hash("rv-abc"));
        assert_ne!(h, user_hash("rv-abd"));
        assert!(is_hub_user(&format!("rv-{}", "a".repeat(20))));
        assert!(is_hub_user(&format!("ws-{}", "B7".repeat(12))));
        assert!(
            !is_hub_user("jean.dupont")
                && !is_hub_user("rv-court")
                && !is_hub_user("rv-aaaaaaaaaaaaaaaaaaa.b")
        );
    }

    #[test]
    fn quota_par_cle() {
        let l = Limiter::new();
        let t0 = Instant::now();
        for _ in 0..30 {
            assert!(l.check("dev:x", 30.0, t0).is_ok());
        }
        let wait = l.check("dev:x", 30.0, t0).unwrap_err();
        assert!((1..=2).contains(&wait), "{wait}");
        // Une autre clé n'est pas touchée.
        assert!(l.check("dev:y", 30.0, t0).is_ok());
        // Deux secondes plus tard, un jeton est revenu (30/min = 1 toutes les 2 s).
        assert!(l.check("dev:x", 30.0, t0 + Duration::from_secs(2)).is_ok());
    }

    #[test]
    fn passerelle_rattachee_a_l_appareil() {
        let u = gateway_user_for("DEV123456789");
        assert!(gateway_hashes("DEV123456789").contains(&user_hash(&u)));
        gateway_forget(&u);
        assert!(!gateway_hashes("DEV123456789").contains(&user_hash(&u)));
    }
}
