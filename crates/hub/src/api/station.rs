//! API des stations v1 (`docs/contrat-api/`) : ce qu'une station (RTKBase) lit sur sa propre
//! source avec un jeton `st1.<token_id>.<secret>`. Lecture seule : aucune route ici n'agit sur la
//! base, le caster ou la station. Aucune coordonnée dans les réponses, seulement des écarts.
//!
//! Enveloppe commune : `Content-Type: application/json`, `Api-Version: 1.0`,
//! `Cache-Control: no-store`, `X-Request-Id` ; toute erreur au format du document 5 ; temps UTC à
//! la milliseconde avec `Z`.

use crate::auth::{hash_password, random_token, verify_password, AuthUser, Role};
use crate::state::AppState;
use axum::extract::{FromRequestParts, Path, Query, State};
use axum::http::request::Parts;
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::time::Duration;

pub const API_VERSION: &str = "1.0";
pub const SCOPES: [&str; 6] = [
    "status:read",
    "telemetry:write",
    "reference:declare",
    "metadata:write",
    "operations:read",
    "receiver:update",
];

/// Temps UTC « 2026-11-01T15:00:00.000Z ».
pub fn utc(t: Horodate) -> String {
    t.format("%Y-%m-%dT%H:%M:%S%.3fZ")
}

pub(crate) fn request_id() -> String {
    random_token(26)
}

fn headers(rid: &str) -> HeaderMap {
    let mut h = HeaderMap::new();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    h.insert("api-version", HeaderValue::from_static(API_VERSION));
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    if let Ok(v) = HeaderValue::from_str(rid) {
        h.insert("x-request-id", v);
    }
    h
}

fn reply(v: Value) -> Response {
    let rid = request_id();
    (StatusCode::OK, headers(&rid), v.to_string()).into_response()
}

/// Erreur au format du document 5.
#[derive(Debug)]
pub struct StationError {
    status: StatusCode,
    code: &'static str,
    message: String,
    retryable: bool,
    retry_after_s: Option<u64>,
    /// Champs propres au code d'erreur, ajoutés au corps (p. ex. curseurs du document 11).
    details: Option<serde_json::Map<String, Value>>,
}

impl StationError {
    pub(crate) fn new(status: StatusCode, code: &'static str, message: impl Into<String>) -> Self {
        StationError {
            status,
            code,
            message: message.into(),
            retryable: false,
            retry_after_s: None,
            details: None,
        }
    }
    /// Champs supplémentaires lisibles par un programme (jamais un secret ni une coordonnée).
    pub(crate) fn details(mut self, v: Value) -> Self {
        if let Value::Object(m) = v {
            self.details = Some(m);
        }
        self
    }
    pub(crate) fn retry(mut self, s: u64) -> Self {
        self.retryable = true;
        self.retry_after_s = Some(s);
        self
    }
    fn unauthorized(code: &'static str) -> Self {
        Self::new(StatusCode::UNAUTHORIZED, code, "jeton de station refusé")
    }
}

impl From<sqlx::Error> for StationError {
    fn from(e: sqlx::Error) -> Self {
        tracing::error!("API station : {e}");
        Self::new(
            StatusCode::SERVICE_UNAVAILABLE,
            "unavailable",
            "service momentanément indisponible",
        )
        .retry(30)
    }
}

impl IntoResponse for StationError {
    fn into_response(self) -> Response {
        let rid = request_id();
        let mut h = headers(&rid);
        if let Some(s) = self.retry_after_s {
            if let Ok(v) = HeaderValue::from_str(&s.to_string()) {
                h.insert("retry-after", v);
            }
        }
        let mut body = json!({
            "error": self.message, "code": self.code, "retryable": self.retryable,
            "retry_after_s": self.retry_after_s, "request_id": rid,
        });
        if let (Some(d), Value::Object(b)) = (self.details, &mut body) {
            for (k, v) in d {
                b.entry(k).or_insert(v);
            }
        }
        (self.status, h, body.to_string()).into_response()
    }
}

type SResult = Result<Response, StationError>;

/// Transport par lequel la requête est arrivée (posé par le serveur HTTP ou HTTPS du back-office).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Transport {
    Plain,
    Tls,
}

/// Paramètres de requête d'une route de station : un paramètre mal formé rend une erreur JSON du
/// document 5 (`400 invalid_query`), jamais le texte brut de l'extracteur d'axum.
pub struct SQuery<T>(pub T);

impl<T: serde::de::DeserializeOwned + Send> FromRequestParts<AppState> for SQuery<T> {
    type Rejection = StationError;

    async fn from_request_parts(parts: &mut Parts, st: &AppState) -> Result<Self, Self::Rejection> {
        Query::<T>::from_request_parts(parts, st)
            .await
            .map(|Query(v)| SQuery(v))
            .map_err(|e| {
                StationError::new(
                    StatusCode::BAD_REQUEST,
                    "invalid_query",
                    format!("paramètres invalides : {}", e.body_text()),
                )
            })
    }
}

/// Station authentifiée par son jeton.
pub struct Station {
    pub token_id: String,
    pub mountpoint: String,
    pub scopes: Vec<String>,
    /// Adresse de la connexion (pas d'en-tête de mandataire : une garde de sécurité se fonde sur
    /// l'adresse réellement connectée).
    pub peer: Option<std::net::IpAddr>,
}

impl Station {
    /// Garde des routes sensibles (mises à jour, contrat 17) : la connexion doit venir du tunnel
    /// WireGuard du hub (`WG_SUBNET`) ou de la boucle locale, sauf `HUB_UPDATES_VPN=off`.
    pub(crate) fn require_vpn(&self, st: &AppState) -> Result<(), StationError> {
        if vpn_allowed(self.peer, &st.vpn, &st.cfg.updates_vpn) {
            Ok(())
        } else {
            Err(StationError::new(
                StatusCode::FORBIDDEN,
                "vpn_required",
                "mises à jour servies par le tunnel WireGuard du hub seulement",
            ))
        }
    }

    pub(crate) fn require(&self, scope: &str) -> Result<(), StationError> {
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

/// Découpe `st1.<token_id 12>.<secret 32>` (caractères `[A-Za-z0-9_-]`).
pub fn parse_token(t: &str) -> Option<(&str, &str)> {
    let rest = t.strip_prefix("st1.")?;
    let (id, secret) = rest.split_once('.')?;
    let ok = |s: &str, n: usize| {
        s.len() == n
            && s.bytes()
                .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
    };
    (ok(id, 12) && ok(secret, 32)).then_some((id, secret))
}

/// Noms des antennes récepteur de l'ANTEX (`HUB_ANTEX`, sinon `PPP_ANTEX`), lus une fois ;
/// `None` sans fichier (la vérification du type est alors sautée).
fn antex_names() -> Option<&'static Vec<String>> {
    static N: std::sync::OnceLock<Option<Vec<String>>> = std::sync::OnceLock::new();
    N.get_or_init(|| {
        let path = std::env::var("HUB_ANTEX")
            .or_else(|_| std::env::var("PPP_ANTEX"))
            .ok()?;
        let text = crate::textfile::read_lossy(&path).ok()?;
        let atx = gnss_engine::products::parse_antex(&text).ok()?;
        let mut v: Vec<String> = atx
            .receivers
            .keys()
            .map(|(n, _)| n.trim_end().to_string())
            .collect();
        v.sort();
        v.dedup();
        tracing::info!("ANTEX : {} types d'antennes récepteur ({path})", v.len());
        Some(v)
    })
    .as_ref()
}

fn station_limiter() -> &'static super::rover_devices::Limiter {
    static L: std::sync::OnceLock<super::rover_devices::Limiter> = std::sync::OnceLock::new();
    L.get_or_init(super::rover_devices::Limiter::new)
}

/// Décision de la garde VPN : `mode` = `off` (tout passe) ou `required` ; sinon l'adresse
/// connectée doit être la boucle locale ou une adresse du tunnel (IPv4, ou IPv6 encapsulant une
/// IPv4 du tunnel) ; pair inconnu : refus.
pub(crate) fn vpn_allowed(
    peer: Option<std::net::IpAddr>,
    vpn: &crate::vpn::VpnConfig,
    mode: &str,
) -> bool {
    if mode == "off" {
        return true;
    }
    peer.is_some_and(|ip| {
        ip.is_loopback()
            || match ip {
                std::net::IpAddr::V4(v4) => vpn.contains(&v4.to_string()),
                std::net::IpAddr::V6(v6) => v6
                    .to_ipv4_mapped()
                    .is_some_and(|v4| vpn.contains(&v4.to_string())),
            }
    })
}

impl FromRequestParts<AppState> for Station {
    type Rejection = StationError;

    async fn from_request_parts(parts: &mut Parts, st: &AppState) -> Result<Self, Self::Rejection> {
        // HTTPS obligatoire (document 13), sauf depuis la boucle locale (essais) ou si l'opérateur
        // l'a explicitement permis (`HUB_STATION_HTTP=any`).
        let transport = parts
            .extensions
            .get::<Transport>()
            .copied()
            .unwrap_or(Transport::Plain);
        if transport == Transport::Plain && st.cfg.station_plain_http != "any" {
            let peer = parts
                .extensions
                .get::<axum::extract::ConnectInfo<std::net::SocketAddr>>()
                .map(|c| c.0.ip());
            if !peer.is_some_and(|ip| ip.is_loopback()) {
                return Err(StationError::new(
                    StatusCode::FORBIDDEN,
                    "https_required",
                    "HTTPS obligatoire pour l'API des stations",
                ));
            }
        }
        // Jamais de jeton dans l'URL.
        if parts
            .uri
            .query()
            .is_some_and(|q| q.contains("token=") || q.contains("st1."))
        {
            return Err(StationError::unauthorized("token_in_url"));
        }
        let header = parts
            .headers
            .get(axum::http::header::AUTHORIZATION)
            .and_then(|v| v.to_str().ok())
            .and_then(|h| h.strip_prefix("Bearer "))
            .ok_or_else(|| StationError::unauthorized("token_missing"))?;
        let (id, secret) =
            parse_token(header.trim()).ok_or_else(|| StationError::unauthorized("token_format"))?;
        let row = sqlx::query(
            "SELECT mountpoint, secret_hash, scopes, revoked_at IS NOT NULL AS revoked,
                    (expires_at IS NOT NULL AND expires_at < now()) AS expired,
                    (last_used_at IS NULL OR last_used_at < now() - interval '60 seconds') AS touch
               FROM station_tokens WHERE token_id = $1",
        )
        .bind(id)
        .fetch_optional(&st.pool)
        .await?
        .ok_or_else(|| StationError::unauthorized("token_unknown"))?;
        if row.get::<bool, _>("revoked") {
            return Err(StationError::unauthorized("token_revoked"));
        }
        if row.get::<bool, _>("expired") {
            return Err(StationError::unauthorized("token_expired"));
        }
        let hash: String = row.get("secret_hash");
        let secret = secret.to_string();
        let ok = tokio::task::spawn_blocking(move || verify_password(&secret, &hash))
            .await
            .unwrap_or(false);
        if !ok {
            return Err(StationError::unauthorized("token_unknown"));
        }
        // Quota du document 7 : 30 requêtes par minute et par jeton (vérifié), 429 + Retry-After.
        if let Err(wait) = station_limiter().check(
            &format!("st:{id}"),
            st.cfg.station_quota_per_min,
            std::time::Instant::now(),
        ) {
            return Err(StationError::new(
                StatusCode::TOO_MANY_REQUESTS,
                "quota_exceeded",
                format!(
                    "quota de {} requêtes par minute atteint pour ce jeton",
                    st.cfg.station_quota_per_min
                ),
            )
            .retry(wait));
        }
        if row.get::<bool, _>("touch") {
            // Validation sans attendre le disque (`synchronous_commit` coupé pour cet ordre
            // seul) : une date de dernier usage perdue lors d'une panne est sans conséquence,
            // alors qu'une requête de Station qui attend le disque pendant la sauvegarde
            // dépasse son délai (docs/exploitation/coupure-nuit-0230.md).
            let _ = sqlx::query(
                "WITH sans_attente AS MATERIALIZED (SELECT set_config('synchronous_commit', 'off', true))
                 UPDATE station_tokens SET last_used_at = now() FROM sans_attente WHERE token_id = $1",
            )
            .bind(id)
            .execute(&st.pool)
            .await;
        }
        Ok(Station {
            token_id: id.to_string(),
            mountpoint: row.get("mountpoint"),
            scopes: row.get("scopes"),
            peer: parts
                .extensions
                .get::<axum::extract::ConnectInfo<std::net::SocketAddr>>()
                .map(|c| c.0.ip()),
        })
    }
}

pub(crate) async fn instance_id(st: &AppState) -> Result<String, StationError> {
    let id: String = sqlx::query_scalar("SELECT instance_id::text FROM hub_instance")
        .fetch_one(&st.pool)
        .await?;
    Ok(id)
}

struct Counters {
    source_generation: i64,
    reference_generation: i64,
    event_seq: i64,
}

/// Compteurs d'une base. Simple lecture : la ligne existe dès la création de la base
/// (déclencheur `station_base_insert`). Avant, chaque lecture d'une Station réécrivait cette
/// ligne et attendait donc le disque et le verrou de la ligne : pendant la sauvegarde, toutes les
/// lectures des Stations dépassaient leur délai (docs/exploitation/coupure-nuit-0230.md).
/// L'écriture ne reste que pour une ligne absente (base d'avant la migration 0016).
async fn counters(st: &AppState, mp: &str) -> Result<Counters, StationError> {
    let lu = sqlx::query(
        "SELECT source_generation, reference_generation, event_seq FROM station_state WHERE mountpoint = $1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?;
    let r = match lu {
        Some(r) => r,
        None => sqlx::query(
            "INSERT INTO station_state (mountpoint) VALUES ($1) ON CONFLICT (mountpoint) DO UPDATE
                   SET mountpoint = EXCLUDED.mountpoint
                 RETURNING source_generation, reference_generation, event_seq",
        )
        .bind(mp)
        .fetch_one(&st.pool)
        .await?,
    };
    Ok(Counters {
        source_generation: r.get("source_generation"),
        reference_generation: r.get("reference_generation"),
        event_seq: r.get("event_seq"),
    })
}

/// Champs communs : identité, instance, échelle de temps.
fn envelope(mp: &str, instance: &str) -> serde_json::Map<String, Value> {
    let mut m = serde_json::Map::new();
    m.insert("api_version".into(), json!(API_VERSION));
    m.insert("mountpoint".into(), json!(mp));
    m.insert("hub_instance_id".into(), json!(instance));
    m.insert("time_scale".into(), json!("UTC"));
    m
}

fn round(v: Option<f64>, digits: i32) -> Value {
    match v {
        Some(x) if x.is_finite() => {
            let f = 10f64.powi(digits);
            json!((x * f).round() / f)
        }
        _ => Value::Null,
    }
}

fn enu(de: Option<f64>, dn: Option<f64>, du: Option<f64>) -> Value {
    match (de, dn, du) {
        (Some(_), Some(_), Some(_)) => json!([round(de, 4), round(dn, 4), round(du, 4)]),
        _ => Value::Null,
    }
}

// ---------------------------------------------------------------------------------------------
// Document 1 : découverte

pub async fn meta(State(st): State<AppState>) -> SResult {
    let instance = instance_id(&st).await?;
    Ok(reply(json!({
        "api_version": API_VERSION, "server": concat!("rtkc-hub ", env!("CARGO_PKG_VERSION")),
        "hub_instance_id": instance, "time_scale": "UTC", "supported": ["v1"], "deprecated": [],
        "station_scopes": SCOPES,
        "station_routes": ["status", "generations", "position-check", "position-check/history",
                           "stream-advice", "events", "metadata", "telemetry", "reference-change", "update",
                           "receiver-update"],
        "idempotency_retention_s": 86400,
        "station_quota_per_min": st.cfg.station_quota_per_min,
        "rover": super::rover::meta_entry(&st),
        "update_signing_key": super::updates::public_key(&st).await,
        "update_key_rotations": super::updates::key_rotations(&st).await,
        // Champs que ce hub accepte en plus du document 12 (une Station ne les envoie qu'annoncés).
        "station_features": ["ssr_mode"],
    })))
}

// ---------------------------------------------------------------------------------------------
// Document 3 : santé et fraîcheur

pub async fn status(State(st): State<AppState>, s: Station) -> SResult {
    s.require("status:read")?;
    Ok(reply(status_body(&st, &s.mountpoint).await?))
}

/// `GET /api/v1/streams/{mp}/health` (document 3) : même contenu que `status`, pour les comptes
/// humains (lecteur et plus ; un propriétaire ne voit que ses bases).
pub async fn stream_health(
    State(st): State<AppState>,
    u: crate::auth::AuthUser,
    axum::extract::Path(mp): axum::extract::Path<String>,
) -> SResult {
    if u.role == crate::auth::Role::Owner {
        let owner: Option<Option<i64>> =
            sqlx::query_scalar("SELECT owner_id FROM bases WHERE mountpoint = $1")
                .bind(&mp)
                .fetch_optional(&st.pool)
                .await?;
        if owner.flatten() != Some(u.id) {
            return Err(StationError::new(
                StatusCode::FORBIDDEN,
                "forbidden",
                "base d'un autre propriétaire",
            ));
        }
    }
    let exists: Option<String> =
        sqlx::query_scalar("SELECT mountpoint FROM bases WHERE mountpoint = $1")
            .bind(&mp)
            .fetch_optional(&st.pool)
            .await?;
    if exists.is_none() {
        return Err(StationError::new(
            StatusCode::NOT_FOUND,
            "not_found",
            "base inconnue",
        ));
    }
    Ok(reply(status_body(&st, &mp).await?))
}

/// Dernière réception par type (ms Unix) → dates UTC à la milliseconde.
fn last_received(v: Option<Value>) -> Value {
    let Some(Value::Object(m)) = v else {
        return Value::Null;
    };
    Value::Object(
        m.into_iter()
            .filter_map(|(k, v)| {
                let ms = v.as_i64()?;
                let t = Horodate::from_timestamp_millis(ms)?;
                Some((k, json!(utc(t))))
            })
            .collect(),
    )
}

async fn status_body(st: &AppState, mp: &str) -> Result<Value, StationError> {
    let instance = instance_id(st).await?;
    // Tout est lu dans la fenêtre QC (contenu figé par fenêtre : même `seq` ⇒ réponse identique).
    let qc = sqlx::query(
        "SELECT at, seq, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max,
                msg_counts, sats, bands, has_1005, has_1033, pos_dev_m, score, health_detail, station_snapshot,
                last_by_type
           FROM stream_qc WHERE mountpoint = $1 AND seq IS NOT NULL AND station_snapshot IS NOT NULL
          ORDER BY at DESC LIMIT 1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?
    .ok_or_else(|| {
        StationError::new(
            StatusCode::CONFLICT,
            "no_observation",
            "aucune fenêtre d'analyse pour cette source (QC inactif ou flux absent)",
        )
        .retry(30)
    })?;
    let snap: Value = qc.get("station_snapshot");
    let ts = |k: &str| -> Option<Horodate> {
        snap[k]
            .as_str()
            .and_then(|v| Horodate::parse_from_rfc3339(v).ok())
    };
    let observed: Horodate = qc.get("at");
    let last_frame = ts("last_frame_at");
    let age_s = last_frame.map(|l| ((observed - l).whole_milliseconds() as f64 / 1000.0).max(0.0));
    let connected = age_s.is_some_and(|a| a < 30.0);
    let source_generation = snap["source_generation"].as_i64().unwrap_or(0);
    let reference_generation = snap["reference_generation"].as_i64().unwrap_or(0);
    let mut m = envelope(mp, &instance);
    m.insert("observed_at_utc".into(), json!(utc(observed)));
    m.insert("seq".into(), json!(qc.get::<Option<i64>, _>("seq")));
    m.insert("stale_after_s".into(), json!(30));
    m.insert("state".into(), snap["state"].clone());
    m.insert(
        "source".into(),
        json!({
            "connected": connected, "generation": source_generation,
            "source_generation": source_generation,
            "connected_since_utc": ts("source_since").map(utc),
        }),
    );
    m.insert(
        "stream".into(),
        json!({
            "window_s": qc.get::<i32, _>("window_s"),
            "last_frame_at_utc": last_frame.map(utc), "age_s": round(age_s, 3),
            "bytes": qc.get::<i64, _>("bytes"), "frames": qc.get::<i32, _>("frames"),
            "crc_errors": qc.get::<i32, _>("crc_errors"), "epochs": qc.get::<i32, _>("epochs"),
            "latency_ms": { "avg": round(qc.get("latency_ms_avg"), 1), "max": round(qc.get("latency_ms_max"), 1),
                            "gps_utc_offset_s": gnss_codec::time::current_gps_utc_leap_s() },
            "types": qc.get::<Value, _>("msg_counts"),
            "last_received_utc": last_received(qc.get::<Option<Value>, _>("last_by_type")),
            "satellites": qc.get::<Value, _>("sats"), "bands": qc.get::<Value, _>("bands"),
        }),
    );
    m.insert(
        "position".into(),
        json!({
            "has_1005": qc.get::<bool, _>("has_1005"), "has_1033": qc.get::<bool, _>("has_1033"),
            "reference": { "source": snap["ref_source"].clone(),
                           "present": snap["has_ref"].as_bool().unwrap_or(false),
                           "reference_generation": reference_generation },
            "delta_1005_vs_reference_m": round(qc.get("pos_dev_m"), 4),
        }),
    );
    m.insert(
        "health".into(),
        json!({ "score": qc.get::<i32, _>("score"), "detail": qc.get::<Option<Value>, _>("health_detail") }),
    );
    // Fonctions annoncées aux stations (6/11) : une station n'envoie un champ de télémétrie ou ne
    // lit une ressource nouvelle que si le hub l'annonce ici.
    m.insert("features".into(), json!(FEATURES));
    Ok(Value::Object(m))
}

/// Fonctions du hub annoncées dans `status.features`.
pub const FEATURES: &[&str] = &["agents", "fleet_context"];

/// Champ `agents` de la télémétrie : résumé des agents de la station (classes, familles,
/// niveaux, confiance), 20 diagnostics au plus, chaînes courtes ; rien d'autre.
fn check_agents(v: &Value) -> Result<(), StationError> {
    let bad = |m: &str| {
        Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "agents_shape",
            format!("agents : {m}"),
        ))
    };
    let Some(o) = v.as_object() else {
        return bad("objet attendu");
    };
    if let Some(k) = o
        .keys()
        .find(|k| !matches!(k.as_str(), "v" | "steps" | "diagnoses" | "learning_ratio"))
    {
        return bad(&format!("champ inconnu {k}"));
    }
    let Some(d) = o.get("diagnoses").and_then(Value::as_array) else {
        return bad("diagnoses (liste) attendu");
    };
    if d.len() > 20 {
        return bad("20 diagnostics au plus");
    }
    for x in d {
        let Some(x) = x.as_object() else {
            return bad("diagnostic : objet attendu");
        };
        for (k, val) in x {
            let ok = match k.as_str() {
                "class" | "family" => val.as_str().is_some_and(|s| !s.is_empty() && s.len() <= 64),
                "level" => matches!(val.as_str(), Some("info" | "warning" | "critical")),
                "confidence" => val.as_f64().is_some_and(|c| (0.0..=1.0).contains(&c)),
                "agents" => val.as_array().is_some_and(|a| {
                    a.len() <= 8 && a.iter().all(|s| s.as_str().is_some_and(|s| s.len() <= 16))
                }),
                "since_utc" => val.is_null() || val.as_str().is_some_and(|s| s.len() <= 32),
                _ => false,
            };
            if !ok {
                return bad(&format!("diagnostic : champ {k} invalide"));
            }
        }
    }
    Ok(())
}

/// `GET /station/fleet-context` : modes communs du réseau vus par l'agent réseau, pour les agents
/// de la station ; jamais le nom des autres bases.
pub async fn fleet_context(State(st): State<AppState>, s: Station) -> SResult {
    s.require("status:read")?;
    let instance = instance_id(&st).await?;
    let f = crate::fleet::compute(&st.pool).await.map_err(|e| {
        tracing::warn!("contexte du réseau : {e:#}");
        write_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "fleet_unavailable",
            "contexte du réseau indisponible",
        )
    })?;
    let mut m = envelope(&s.mountpoint, &instance);
    m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
    m.insert("stale_after_s".into(), json!(300));
    if let Value::Object(c) = crate::fleet::station_context(&f, &s.mountpoint) {
        m.extend(c);
    }
    Ok(reply(Value::Object(m)))
}

// ---------------------------------------------------------------------------------------------
// Document 4 : générations

#[derive(Deserialize)]
pub struct LimitQuery {
    limit: Option<i64>,
}

pub async fn generations(
    State(st): State<AppState>,
    s: Station,
    SQuery(q): SQuery<LimitQuery>,
) -> SResult {
    s.require("status:read")?;
    let instance = instance_id(&st).await?;
    let c = counters(&st, &s.mountpoint).await?;
    let limit = q.limit.unwrap_or(20).clamp(1, 100);
    let rows = sqlx::query(
        // `bytes` : tenu à jour à chaque fenêtre QC (migration 0069). Avant, il était recompté ici
        // sur toutes les fenêtres de la génération (jusqu'à 30 jours : 260 000 lignes par base),
        // à chaque lecture de chaque Station.
        "SELECT g.kind, g.generation, g.started_at, g.ended_at, g.reason, g.caster_session_id,
                CASE WHEN g.kind = 'source' THEN g.bytes END AS bytes
           FROM station_generations g
          WHERE g.mountpoint = $1 ORDER BY g.started_at DESC, g.generation DESC LIMIT $2",
    )
    .bind(&s.mountpoint)
    .bind(limit)
    .fetch_all(&st.pool)
    .await?;
    let list: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({
                "kind": r.get::<String, _>("kind"), "generation": r.get::<i64, _>("generation"),
                "started_at_utc": utc(r.get("started_at")),
                "ended_at_utc": r.get::<Option<Horodate>, _>("ended_at").map(utc),
                "reason": r.get::<String, _>("reason"),
                "caster_session_id": r.get::<Option<i64>, _>("caster_session_id"),
                "bytes": r.get::<Option<i64>, _>("bytes"),
            })
        })
        .collect();
    let mut m = envelope(&s.mountpoint, &instance);
    m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
    m.insert("stale_after_s".into(), json!(300));
    m.insert("source_generation".into(), json!(c.source_generation));
    m.insert("reference_generation".into(), json!(c.reference_generation));
    m.insert("generations".into(), json!(list));
    // État de la base sur le hub (en validation, active…) : la Station l'affiche tel quel, sans
    // dire « diffusée » tant que le hub ne l'a pas validée (11/11).
    let base_state: Option<String> =
        sqlx::query_scalar("SELECT state FROM bases WHERE mountpoint = $1")
            .bind(&s.mountpoint)
            .fetch_optional(&st.pool)
            .await?;
    m.insert("base_state".into(), json!(base_state));
    m.insert("ginan".into(), ginan_view(&st, &s.mountpoint).await?);
    Ok(reply(Value::Object(m)))
}

/// Ce que le calcul SSR régional (Ginan) fait de cette base : donnée ou non, calcul en marche sur
/// le hub, raison si la base est écartée (`ginan_state.skipped`). La Station l'affiche en orange
/// avec la raison.
async fn ginan_view(st: &AppState, mp: &str) -> Result<Value, StationError> {
    let base: Option<bool> =
        sqlx::query_scalar("SELECT ginan_enabled FROM bases WHERE mountpoint = $1")
            .bind(mp)
            .fetch_optional(&st.pool)
            .await?;
    let running: bool = sqlx::query_scalar(
        "SELECT COALESCE((SELECT ginan_enabled FROM ssr_config WHERE id = 1), false)",
    )
    .fetch_one(&st.pool)
    .await?;
    let skipped: Option<Value> = sqlx::query_scalar("SELECT skipped FROM ginan_state WHERE id = 1")
        .fetch_optional(&st.pool)
        .await?;
    let reason = skipped
        .as_ref()
        .and_then(Value::as_array)
        .and_then(|a| a.iter().find(|k| k["mountpoint"] == mp))
        .and_then(|k| k["reason"].as_str().map(str::to_owned));
    Ok(
        json!({ "base_enabled": base.unwrap_or(false), "running": running, "skipped_reason": reason }),
    )
}

// ---------------------------------------------------------------------------------------------
// Document 9 : contrôle de position

pub async fn position_check(State(st): State<AppState>, s: Station) -> SResult {
    s.require("status:read")?;
    let instance = instance_id(&st).await?;
    let c = counters(&st, &s.mountpoint).await?;
    let mp = &s.mountpoint;
    let ref_source: Option<String> =
        sqlx::query_scalar("SELECT ref_source FROM bases WHERE mountpoint = $1")
            .bind(mp)
            .fetch_one(&st.pool)
            .await?;
    let net = sqlx::query(
        "SELECT updated_at, verdict, de, dn, du, prior_weight, n_links, component_size, identifiable,
                updated_at > now() - interval '10 minutes' AS fresh
           FROM base_network WHERE mountpoint = $1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?;
    let links = sqlx::query(
        "SELECT reference, baseline_km, status, updated_at, de, dn, du, sigma_u, n_epochs, n_fixed, detail
           FROM base_rtk_links WHERE mountpoint = $1 ORDER BY is_primary DESC, baseline_km NULLS LAST",
    )
    .bind(mp)
    .fetch_all(&st.pool)
    .await?;
    let ppp = sqlx::query(
        "SELECT status, updated_at, de, dn, du, sigma_u FROM base_ppp_state WHERE mountpoint = $1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?;
    let drift = sqlx::query(
        "SELECT (regr_slope(de, extract(epoch FROM at)::float8) * 86400000)::float8 AS e,
                (regr_slope(dn, extract(epoch FROM at)::float8) * 86400000)::float8 AS n,
                (regr_slope(du, extract(epoch FROM at)::float8) * 86400000)::float8 AS u,
                (extract(epoch FROM max(at) - min(at)) / 3600)::float8 AS span_h, count(*) AS k
           FROM base_network_history WHERE mountpoint = $1 AND at > now() - interval '168 hours'",
    )
    .bind(mp)
    .fetch_one(&st.pool)
    .await?;
    let mut observed: Vec<Horodate> = Vec::new();
    let mut verdict = "unknown".to_string();
    let network = net.as_ref().map(|r| {
        observed.push(r.get("updated_at"));
        let v: String = r.get("verdict");
        let identifiable: bool = r.get("identifiable");
        if r.get::<bool, _>("fresh") {
            verdict = if identifiable { v.clone() } else { "ambiguous".into() };
        }
        json!({
            "verdict": if identifiable { v } else { "ambiguous".to_string() },
            "identifiable": identifiable,
            "stations_linked": r.get::<i32, _>("component_size"), "links": r.get::<i32, _>("n_links"),
            "offset_enu_m": enu(r.get("de"), r.get("dn"), r.get("du")),
            "final_weight": round(r.get("prior_weight"), 3),
            "observed_at_utc": utc(r.get("updated_at")),
        })
    });
    let rtk: Vec<Value> = links
        .iter()
        .map(|r| {
            observed.push(r.get("updated_at"));
            let n_ep: i64 = r.get("n_epochs");
            let n_fx: i64 = r.get("n_fixed");
            let detail: Option<String> = r.get("detail");
            let signals = detail
                .as_deref()
                .and_then(|d| d.strip_prefix("signaux communs : "))
                .map(str::to_string);
            json!({
                "reference": r.get::<String, _>("reference"), "baseline_km": round(r.get("baseline_km"), 2),
                "status": r.get::<String, _>("status"),
                "fixed_ratio": if n_ep > 0 { round(Some(n_fx as f64 / n_ep as f64), 3) } else { Value::Null },
                "offset_enu_m": enu(r.get("de"), r.get("dn"), r.get("du")),
                "sigma_u_m": round(r.get("sigma_u"), 4), "common_signals": signals,
                "observed_at_utc": utc(r.get("updated_at")),
            })
        })
        .collect();
    let ppp_v = ppp.as_ref().map(|r| {
        observed.push(r.get("updated_at"));
        json!({
            "status": r.get::<String, _>("status"),
            "offset_enu_m": enu(r.get("de"), r.get("dn"), r.get("du")),
            "sigma_u_m": round(r.get("sigma_u"), 4),
            "observed_at_utc": utc(r.get("updated_at")),
        })
    });
    let k: i64 = drift.get("k");
    let span: Option<f64> = drift.get::<Option<f64>, _>("span_h");
    let drift_v = if k >= 6 && span.unwrap_or(0.0) > 6.0 {
        json!({ "e": round(drift.get("e"), 2), "n": round(drift.get("n"), 2), "u": round(drift.get("u"), 2),
                "over_hours": round(span, 1) })
    } else {
        Value::Null
    };
    // Écart suggéré, toujours à ajouter à la coordonnée que la station déclare (sa 1005) : le
    // déplacement estimé par le réseau se rapporte à la référence retenue par le hub ; si celle-ci
    // n'est plus la 1005 (adoption PPP, correction réseau, saisie de l'opérateur), l'écart entre
    // cette référence et la 1005 s'y ajoute. Sans lui, le propriétaire ne verrait plus rien à
    // corriger une fois le hub passé sur une autre référence, et sa 1005 resterait fausse pour
    // les rovers servis directement par le caster.
    let network_delta = match &net {
        Some(r) if verdict == "moved" && r.get::<bool, _>("identifiable") => {
            match (r.get("de"), r.get("dn"), r.get("du")) {
                (Some(e), Some(n), Some(u)) => Some([e, n, u]),
                _ => None,
            }
        }
        _ => None,
    };
    let ref_delta = reference_vs_declared(&st, mp).await?;
    let (suggested, basis) = suggested_delta(network_delta, ref_delta);
    let obs = observed.into_iter().max().unwrap_or_else(Horodate::now);
    let mut m = envelope(mp, &instance);
    m.insert("observed_at_utc".into(), json!(utc(obs)));
    m.insert("stale_after_s".into(), json!(600));
    m.insert(
        "reference".into(),
        json!({ "source": ref_source, "generation": c.reference_generation,
                "reference_generation": c.reference_generation, "source_generation": c.source_generation }),
    );
    m.insert("verdict".into(), json!(verdict));
    m.insert(
        "methods".into(),
        json!({ "network": network, "rtk_links": rtk, "ppp": ppp_v }),
    );
    m.insert("drift_mm_per_day".into(), drift_v);
    m.insert("suggested_delta_enu_m".into(), suggested);
    m.insert("suggested_delta_basis".into(), basis);
    m.insert("accuracy_qualified".into(), json!(false));
    m.insert(
        "frame".into(),
        json!({ "offsets_relative_to": "reference retenue par le hub (1005 de la station sauf adoption)",
                "axes": "est, nord, haut locaux à la station (m)" }),
    );
    Ok(reply(Value::Object(m)))
}

/// Écart (est, nord, haut, m) de la référence retenue par le hub par rapport à la dernière 1005
/// de la station ; `None` si la 1005 est la référence, ou si l'une des deux manque.
async fn reference_vs_declared(st: &AppState, mp: &str) -> Result<Option<[f64; 3]>, StationError> {
    let r: Option<(f64, f64, f64, Option<String>)> = sqlx::query_as(
        "SELECT ref_x, ref_y, ref_z, ref_source FROM bases WHERE mountpoint = $1 AND ref_x IS NOT NULL",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?;
    let Some((rx, ry, rz, src)) = r else {
        return Ok(None);
    };
    if src.as_deref() == Some("rtcm1005") {
        return Ok(None);
    }
    let d: Option<(f64, f64, f64)> = sqlx::query_as(
        "SELECT x, y, z FROM base_positions WHERE mountpoint = $1 AND source = 'rtcm1005' ORDER BY at DESC LIMIT 1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?;
    let Some((x, y, z)) = d else {
        return Ok(None);
    };
    use gnss_codec::geo::{enu_delta, Ecef};
    let (e, n, u) = enu_delta(
        Ecef { x, y, z },
        Ecef {
            x: rx,
            y: ry,
            z: rz,
        },
    );
    Ok(Some([e, n, u]))
}

/// Combine le déplacement estimé par le réseau et l'écart référence − 1005 : écart à ajouter à la
/// coordonnée déclarée, et sa provenance (`network`, `hub_reference`, `network+hub_reference`).
/// Rien n'est suggéré sous 1 cm quand seul l'écart de référence joue (bruit d'adoption).
fn suggested_delta(network: Option<[f64; 3]>, reference: Option<[f64; 3]>) -> (Value, Value) {
    let reference = reference.filter(|r| r.iter().map(|v| v * v).sum::<f64>().sqrt() >= 0.01);
    let total = match (network, reference) {
        (None, None) => return (Value::Null, Value::Null),
        (Some(n), None) => n,
        (None, Some(r)) => r,
        (Some(n), Some(r)) => [n[0] + r[0], n[1] + r[1], n[2] + r[2]],
    };
    let basis = match (network, reference) {
        (Some(_), Some(_)) => "network+hub_reference",
        (Some(_), None) => "network",
        _ => "hub_reference",
    };
    (
        enu(Some(total[0]), Some(total[1]), Some(total[2])),
        json!(basis),
    )
}

#[derive(Deserialize)]
pub struct HoursQuery {
    hours: Option<f64>,
}

pub async fn position_history(
    State(st): State<AppState>,
    s: Station,
    SQuery(q): SQuery<HoursQuery>,
) -> SResult {
    s.require("status:read")?;
    let instance = instance_id(&st).await?;
    let c = counters(&st, &s.mountpoint).await?;
    let hours = q.hours.unwrap_or(168.0).clamp(1.0, 744.0);
    // Agrégat horaire : au plus 744 points.
    let rows = sqlx::query(
        "SELECT date_trunc('hour', at) AS h, avg(de) AS de, avg(dn) AS dn, avg(du) AS du,
                (array_agg(verdict ORDER BY at DESC))[1] AS verdict, count(*) AS k
           FROM base_network_history WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)
          GROUP BY 1 ORDER BY 1",
    )
    .bind(&s.mountpoint)
    .bind(hours * 3600.0)
    .fetch_all(&st.pool)
    .await?;
    let points: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({ "at_utc": utc(r.get("h")), "offset_enu_m": enu(r.get("de"), r.get("dn"), r.get("du")),
                    "verdict": r.get::<String, _>("verdict"), "samples": r.get::<i64, _>("k") })
        })
        .collect();
    let mut m = envelope(&s.mountpoint, &instance);
    m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
    m.insert("stale_after_s".into(), json!(1800));
    m.insert("reference_generation".into(), json!(c.reference_generation));
    m.insert("hours".into(), json!(hours));
    m.insert("bucket_s".into(), json!(3600));
    m.insert("points".into(), json!(points));
    Ok(reply(Value::Object(m)))
}

// ---------------------------------------------------------------------------------------------
// Document 10 : constats sur le flux

pub async fn stream_advice(State(st): State<AppState>, s: Station) -> SResult {
    s.require("status:read")?;
    let instance = instance_id(&st).await?;
    let mp = &s.mountpoint;
    let (receiver, declared): (Option<Value>, Option<Value>) = sqlx::query_as(
        "SELECT b.receiver, m.doc FROM bases b
           LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint WHERE b.mountpoint = $1",
    )
    .bind(mp)
    .fetch_one(&st.pool)
    .await?;
    let sky = sqlx::query(
        "SELECT at, sats, suite FROM stream_sky WHERE mountpoint = $1 ORDER BY at DESC LIMIT 1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?
    .ok_or_else(|| {
        StationError::new(
            StatusCode::CONFLICT,
            "no_observation",
            "pas encore d'analyse du flux (module ciel et signaux)",
        )
        .retry(120)
    })?;
    let observed: Horodate = sky.get("at");
    let suite: Value = sky.get("suite");
    let sats: Value = sky.get("sats");
    // Signaux des autres bases (dernière analyse de l'heure) pour `signal_variants`.
    let others_rows: Vec<Value> = sqlx::query_scalar(
        "SELECT DISTINCT ON (mountpoint) suite FROM stream_sky
          WHERE mountpoint <> $1 AND at > now() - interval '1 hour'
          ORDER BY mountpoint, at DESC",
    )
    .bind(mp)
    .fetch_all(&st.pool)
    .await?;
    let others: Vec<&Value> = others_rows.iter().collect();
    let mut findings =
        advice_findings(receiver.as_ref(), declared.as_ref(), &suite, &sats, &others);
    let telemetry: Option<Value> = sqlx::query_scalar(
        "SELECT data FROM telemetry WHERE mountpoint = $1 AND at > now() - interval '1 hour'
          ORDER BY at DESC LIMIT 1",
    )
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?;
    findings.extend(telemetry_findings(telemetry.as_ref()));
    let mut m = envelope(mp, &instance);
    m.insert("observed_at_utc".into(), json!(utc(observed)));
    m.insert("stale_after_s".into(), json!(1200));
    m.insert("window_s".into(), json!(60));
    m.insert("findings".into(), json!(findings));
    m.insert("informative_only".into(), json!(true));
    Ok(reply(Value::Object(m)))
}

/// Constats du document 10 à partir de la 1033 et de la suite des messages (module ciel).
pub fn advice_findings(
    receiver: Option<&Value>,
    declared: Option<&Value>,
    suite: &Value,
    sats: &Value,
    others: &[&Value],
) -> Vec<Value> {
    let mut out = Vec::new();
    let types: Vec<u16> = suite["types"]
        .as_object()
        .map(|m| m.keys().filter_map(|k| k.parse().ok()).collect())
        .unwrap_or_default();
    let has = |t: u16| types.contains(&t);
    let antenna = receiver
        .and_then(|r| r["antenna"].as_str())
        .map(str::trim)
        .unwrap_or("");
    if !has(1033) && antenna.is_empty() {
        out.push(json!({ "code": "antenna_generic", "severity": "info",
            "evidence": { "rtcm_1033": "absente" },
            "effect": "calibration d'antenne non établie : centres de phase non corrigés par le hub",
            "rtkbase_action": "facultatif : déclarer le type IGS de l'antenne et son radôme, repris dans la 1033" }));
    } else if antenna.is_empty()
        || antenna.eq_ignore_ascii_case("ADVNULLANTENNA")
        || antenna.eq_ignore_ascii_case("NONE")
    {
        out.push(json!({ "code": "antenna_generic", "severity": "info",
            "evidence": { "rtcm_1033_antenna": if antenna.is_empty() { "vide" } else { antenna } },
            "effect": "calibration d'antenne non établie : centres de phase non corrigés par le hub",
            "rtkbase_action": "facultatif : déclarer le type IGS de l'antenne et son radôme, repris dans la 1033" }));
    }
    // 1033 réelle différente des métadonnées déclarées (document 12).
    if let Some(d) = declared.map(|d| &d["antenna"]) {
        let dt = d["igs_type"]
            .as_str()
            .unwrap_or("")
            .trim()
            .to_ascii_uppercase();
        let dr = d["radome"]
            .as_str()
            .unwrap_or("")
            .trim()
            .to_ascii_uppercase();
        let dr = if dr.is_empty() {
            "NONE".to_string()
        } else {
            dr
        };
        let words: Vec<String> = antenna
            .split_whitespace()
            .map(str::to_ascii_uppercase)
            .collect();
        let generic = words.is_empty() || matches!(words[0].as_str(), "ADVNULLANTENNA" | "NONE");
        if !dt.is_empty() && !generic {
            let rt = words[0].clone();
            let rr = if words.len() > 1 {
                words[words.len() - 1].clone()
            } else {
                "NONE".into()
            };
            if rt != dt || rr != dr {
                out.push(json!({ "code": "antenna_mismatch", "severity": "warning",
                    "evidence": { "rtcm_1033_antenna": antenna, "declared": format!("{dt} {dr}") },
                    "effect": "le hub retient la 1033 ; si elle est fausse, centres de phase mal corrigés",
                    "rtkbase_action": "corriger la 1033 ou les métadonnées déclarées pour qu'elles concordent" }));
            }
        }
    }
    if !has(1005) && !has(1006) {
        out.push(
            json!({ "code": "reference_msg_missing", "severity": "warning",
            "evidence": { "missing": [1005, 1006] },
            "effect": "position de la station inconnue des rovers et du hub",
            "rtkbase_action": "rétablir 1005 ou 1006 (toutes les 10 s)" }),
        );
    }
    // Deux identifiants de station MSM dans le même flux : deux récepteurs (ou une base et un
    // relais) mêlés ; le moteur garde leurs époques séparées, mais un rover reçoit un mélange.
    if let Some(ids) = suite["station_ids"].as_array().filter(|a| a.len() >= 2) {
        out.push(json!({ "code": "station_ids_mixed", "severity": "warning",
            "evidence": { "station_ids": ids },
            "effect": "observations de plusieurs stations dans le même point de montage : un rover RTK reçoit un mélange incohérent ; le hub n'analyse que le premier identifiant vu",
            "rtkbase_action": "une seule source par point de montage, ou le même identifiant de station (1005/MSM) si c'est voulu (complément de constellations)" }));
    }
    let msm = types.iter().any(|t| (1071..=1137).contains(t));
    let legacy: Vec<u16> = [1001u16, 1002, 1003, 1004, 1009, 1010, 1011, 1012]
        .into_iter()
        .filter(|t| has(*t))
        .collect();
    if !legacy.is_empty() && msm {
        // Réglage proposé à Station de RTK Community (appliqué seulement après clic du propriétaire) :
        // retirer ces types de la sortie qui alimente ce point de montage.
        out.push(json!({ "code": "legacy_obs_duplicate", "severity": "info",
            "evidence": { "types": legacy },
            "effect": "observations émises deux fois (ancien format et MSM)",
            "rtkbase_action": "aucune obligation : utile seulement si d'anciens rovers en dépendent",
            "station_patch": { "op": "drop_types", "types": legacy } }));
    } else if !legacy.is_empty() {
        out.push(json!({ "code": "legacy_obs_only", "severity": "warning",
            "evidence": { "types": legacy },
            "effect": "le contrôle RTK et le PPP du hub lisent les MSM seulement",
            "rtkbase_action": "émettre des MSM4 ou MSM7" }));
    }
    // Éphémérides attendues pour les constellations observées.
    let seen: std::collections::BTreeSet<String> = sats
        .as_array()
        .map(|a| {
            a.iter()
                .filter_map(|s| {
                    s["sat"]
                        .as_str()
                        .and_then(|x| x.get(..1))
                        .map(str::to_string)
                })
                .collect()
        })
        .unwrap_or_default();
    for (sys, eph, name) in [
        ("G", &[1019u16][..], "1019"),
        ("R", &[1020][..], "1020"),
        ("E", &[1045, 1046][..], "1045/1046"),
        ("C", &[1042][..], "1042"),
    ] {
        if seen.contains(sys) && !eph.iter().any(|t| has(*t)) {
            out.push(json!({ "code": "ephemeris_missing", "severity": "info",
                "evidence": { "constellation": sys, "missing": name },
                "effect": "éphémérides prises sur d'autres flux par le hub ; rovers isolés privés de cette constellation",
                "rtkbase_action": format!("ajouter {name}") }));
        }
    }
    // Biais code-phase GLONASS : observations GLONASS (MSM1 à MSM7, 1081–1087, ou anciennes
    // 1009–1012) sans 1230 dans la minute (les récepteurs qui l'émettent le font toutes les 1 à
    // 30 s). Réglage proposé à Station de RTK Community : `glonass_biases = "aligned"`, valable seulement
    // si le récepteur aligne ses observations — d'où le clic du propriétaire, jamais automatique.
    if seen.contains("R") && !has(1230) && (1081..=1087).chain(1009..=1012).any(has) {
        out.push(json!({ "code": "glonass_bias_missing", "severity": "info",
            "evidence": { "rtcm_1230": "absente", "window_s": 60 },
            "effect": "RTK GLONASS moins fiable pour les rovers d'une autre marque que la base (biais code-phase inconnus)",
            "rtkbase_action": "activer la 1230 dans le récepteur ; avec Station de RTK Community et un récepteur qui aligne ses observations, « glonass_biases = \"aligned\" »",
            "station_patch": { "op": "glonass_biases", "value": "aligned" } }));
    }
    if let Some(j) = suite["jitter_s"].as_f64() {
        if j > 0.2 {
            out.push(json!({ "code": "rate_irregular", "severity": "info",
                "evidence": { "jitter_s": (j * 1000.0).round() / 1000.0, "cadence_s": suite["cadence_s"] },
                "effect": "cadence irrégulière des salves de messages",
                "rtkbase_action": "vérifier la charge de l'hôte et le débit série" }));
        }
    }
    // Datation des époques : informatif jusqu'à 20 ms, avertissement au-delà.
    if let (Some(off), Some(grid)) = (
        suite["epoch_off_grid_s"].as_f64(),
        suite["epoch_grid_s"].as_f64(),
    ) {
        if off.abs() > 0.0005 {
            let warn = off.abs() > EPOCH_TOLERANCE_S;
            out.push(json!({ "code": "epoch_off_grid",
                "severity": if warn { "warning" } else { "info" },
                "evidence": { "fraction_s": suite["epoch_fraction_s"], "offset_s": off,
                              "grid_s": grid, "tolerated_s": EPOCH_TOLERANCE_S },
                "effect": if warn {
                    "époques non appariables avec celles des voisines : contrôle RTK et réseau dégradés"
                } else {
                    "aucun : époques appariées à la grille la plus proche par le hub"
                },
                "rtkbase_action": if warn {
                    Value::from("régler la datation du récepteur sur la seconde ronde")
                } else {
                    Value::Null
                } }));
        }
    }
    // Demi-cycles non résolus : au-delà de 5 % des phases (avec au moins 100 phases).
    let phases = suite["phases"].as_u64().unwrap_or(0);
    let half = suite["half_cycles"].as_u64().unwrap_or(0);
    if phases >= 100 && half as f64 > HALF_CYCLE_SHARE * phases as f64 {
        let share = (half as f64 / phases as f64 * 1000.0).round() / 1000.0;
        out.push(json!({ "code": "half_cycle_frequent", "severity": "info",
            "evidence": { "share": share, "phases": phases, "half_cycles": half },
            "effect": "ambiguïtés plus lentes à fixer pour les rovers et le contrôle RTK",
            "rtkbase_action": "vérifier le micrologiciel du récepteur ou le niveau MSM (MSM7 conseillé)" }));
    }
    if let Some(v) = signal_variants(suite, others) {
        out.push(v);
    }
    out.extend(sigqc_findings(&suite["sigqc"]));
    out
}

/// Bascules fréquentes entre récepteurs d'une même chaîne au-delà de ce nombre par heure.
const SWITCHES_PER_HOUR_MAX: u64 = 3;

/// Constats tirés de la dernière télémétrie de la station (document 8) : bascules fréquentes
/// entre récepteurs, constats du contrôle croisé d'un groupe d'antenne remontés par la station.
pub fn telemetry_findings(telemetry: Option<&Value>) -> Vec<Value> {
    let mut out = Vec::new();
    let Some(r) = telemetry.map(|t| &t["receiver"]) else {
        return out;
    };
    let last_hour = r["switches_last_hour"].as_u64().unwrap_or(0);
    if last_hour > SWITCHES_PER_HOUR_MAX {
        out.push(json!({ "code": "switches_frequent", "severity": "warning",
            "evidence": { "switches_last_hour": last_hour, "switches": r["switches"],
                          "inputs": r["inputs"], "max_per_hour": SWITCHES_PER_HOUR_MAX },
            "effect": "chaque bascule change de récepteur en cours de session : ambiguïtés réinitialisées chez les rovers",
            "rtkbase_action": "vérifier le récepteur principal (câble, alimentation, port série ou liaison TCP) plutôt que de laisser le secours prendre le relais" }));
    }
    // État matériel publié par le récepteur (Septentrio ReceiverStatus, u-blox MON-RF).
    let h = &r["health"];
    let ant = h["antenna"].as_str().unwrap_or("");
    if ant == "short"
        || ant == "open"
        || (ant == "no_current" && h["antenna_seen_ok"].as_bool() == Some(true))
    {
        out.push(json!({ "code": "receiver_antenna_fault", "severity": "warning",
            "evidence": { "antenna": ant },
            "effect": "le récepteur voit l'antenne en défaut : signaux perdus ou dégradés, base inutilisable pour les rovers",
            "rtkbase_action": "vérifier le câble d'antenne (écrasé, coupé, connecteur humide), le séparateur et l'antenne" }));
    }
    if let Some(t) = h["temperature_c"].as_f64().filter(|t| *t >= 75.0) {
        out.push(
            json!({ "code": "receiver_hot", "severity": if t >= 85.0 { "warning" } else { "info" },
            "evidence": { "temperature_c": t },
            "effect": "au-delà de 85 °C le récepteur sort de sa plage de fonctionnement",
            "rtkbase_action": "ombrer ou aérer le boîtier du récepteur" }),
        );
    }
    if h["cpu_overload"].as_bool() == Some(true) {
        out.push(json!({ "code": "receiver_cpu_overload", "severity": "info",
            "evidence": { "cpu_load_pct": h["cpu_load_pct"] },
            "effect": "processeur du récepteur surchargé : époques perdues possibles",
            "rtkbase_action": "alléger la sortie du récepteur (messages, cadence, signaux inutiles)" }));
    }
    if let Some(cc) = r["crosscheck"].as_array() {
        for f in cc.iter().filter(|f| f["level"].as_str() == Some("warn")) {
            let kind = f["kind"].as_str().unwrap_or("crosscheck");
            out.push(json!({ "code": format!("crosscheck_{kind}"), "severity": "info",
                "evidence": { "message": f["message"] },
                "effect": "les récepteurs d'un même groupe d'antenne ne voient pas la même chose : l'un d'eux est à vérifier",
                "rtkbase_action": "comparer les réglages des récepteurs du groupe (bandes, masque, constellations) ; vérifier le répartiteur d'antenne" }));
        }
    }
    out
}

/// Qualité par signal (seuils IGS, `gnss_engine::sigqc`) : multitrajet, sauts de cycle,
/// complétude. Constats pour la station à partir de la dernière fenêtre d'une minute du hub ;
/// chaque constat dit quoi vérifier sur place.
fn sigqc_findings(q: &Value) -> Vec<Value> {
    use gnss_engine::sigqc::{COMPLETENESS_MIN, MP_MAX_M, SLIPS_PER_1000_MAX};
    let mut out = Vec::new();
    if q["epochs"].as_u64().unwrap_or(0) < 20 {
        return out;
    }
    let high: serde_json::Map<String, Value> = q["mp_rms_m"]
        .as_object()
        .map(|m| {
            m.iter()
                .filter(|(_, v)| v.as_f64().is_some_and(|v| v > MP_MAX_M))
                .map(|(k, v)| (k.clone(), v.clone()))
                .collect()
        })
        .unwrap_or_default();
    if !high.is_empty() {
        let worst = high.values().filter_map(Value::as_f64).fold(0.0, f64::max);
        out.push(json!({ "code": "multipath_high",
            "severity": if worst > 2.0 * MP_MAX_M { "warning" } else { "info" },
            "evidence": { "mp_rms_m": high, "igs_max_m": MP_MAX_M },
            "effect": "pseudodistances bruitées : fixations plus lentes pour les rovers, positions code dégradées",
            "rtkbase_action": "vérifier l'environnement de l'antenne (réflecteurs, murs, toit métallique), sa hauteur et son plan de masse ; masque d'élévation 5 à 10°" }));
    }
    let phases = q["phases"].as_u64().unwrap_or(0);
    if let Some(slips) = q["slips_per_1000"].as_f64() {
        if phases >= 1000 && slips > SLIPS_PER_1000_MAX {
            out.push(json!({ "code": "cycle_slips_frequent",
                "severity": if slips > 5.0 * SLIPS_PER_1000_MAX { "warning" } else { "info" },
                "evidence": { "slips_per_1000": slips, "slips": q["slips"], "phases": phases,
                              "igs_max": SLIPS_PER_1000_MAX },
                "effect": "ambiguïtés réinitialisées : fixations interrompues chez les rovers et dans le contrôle RTK",
                "rtkbase_action": "vérifier le câble et les connecteurs d'antenne, l'alimentation, les interférences proches (émetteurs, LTE), le dégagement du ciel" }));
        }
    }
    if let Some(c) = q["completeness"].as_f64() {
        if q["expected"].as_u64().unwrap_or(0) >= 100 && c < COMPLETENESS_MIN {
            out.push(json!({ "code": "completeness_low", "severity": "info",
                "evidence": { "completeness": c, "observed": q["observed"], "expected": q["expected"],
                              "igs_min": COMPLETENESS_MIN },
                "effect": "observations manquantes au-dessus de 10° : moins de satellites utiles pour les rovers",
                "rtkbase_action": "vérifier le masque d'élévation et le suivi de toutes les bandes dans le récepteur, puis le dégagement du ciel" }));
        }
    }
    out
}

/// Document 11 : `advice_changed` quand un constat du document 10 apparaît, disparaît ou change de
/// gravité. Une base sans analyse du flux dans l'heure garde ses constats connus (rien n'est émis).
pub async fn advice_watch(st: &AppState) -> anyhow::Result<()> {
    let rows = sqlx::query(
        "SELECT DISTINCT ON (s.mountpoint) s.mountpoint, s.sats, s.suite, b.receiver, a.codes,
                m.doc AS declared, t.data AS telemetry
           FROM stream_sky s JOIN bases b USING (mountpoint)
           LEFT JOIN station_advice_state a USING (mountpoint)
           LEFT JOIN station_metadata m USING (mountpoint)
           LEFT JOIN LATERAL (
                SELECT data FROM telemetry
                 WHERE mountpoint = s.mountpoint AND at > now() - interval '1 hour'
                 ORDER BY at DESC LIMIT 1) t ON true
          WHERE s.at > now() - interval '1 hour'
          ORDER BY s.mountpoint, s.at DESC",
    )
    .fetch_all(&st.pool)
    .await?;
    let suites: Vec<(String, Value)> = rows
        .iter()
        .map(|r| (r.get("mountpoint"), r.get("suite")))
        .collect();
    // Flux sans observations (corrections SSR, éphémérides seules) : pas de constat de station.
    let has_obs = |suite: &Value| {
        suite["types"].as_object().is_some_and(|m| {
            m.keys()
                .filter_map(|k| k.parse::<u16>().ok())
                .any(|t| (1001..=1012).contains(&t) || (1071..=1137).contains(&t))
        })
    };
    for r in &rows {
        let mp: String = r.get("mountpoint");
        if !has_obs(&r.get::<Value, _>("suite")) {
            continue;
        }
        let others: Vec<&Value> = suites
            .iter()
            .filter(|(m, v)| *m != mp && has_obs(v))
            .map(|(_, v)| v)
            .collect();
        let receiver: Option<Value> = r.get("receiver");
        let declared: Option<Value> = r.get("declared");
        let mut findings = advice_findings(
            receiver.as_ref(),
            declared.as_ref(),
            &r.get::<Value, _>("suite"),
            &r.get::<Value, _>("sats"),
            &others,
        );
        let telemetry: Option<Value> = r.get("telemetry");
        findings.extend(telemetry_findings(telemetry.as_ref()));
        let now = advice_codes(&findings);
        let before: Option<Value> = r.get("codes");
        let before: std::collections::BTreeMap<String, String> = before
            .and_then(|v| serde_json::from_value(v).ok())
            .unwrap_or_default();
        if before == now {
            continue;
        }
        let mut tx = st.pool.begin().await?;
        for (code, sev) in &now {
            if before.get(code) != Some(sev) {
                sqlx::query("SELECT station_event($1, 'advice_changed', $2, $3, $4)")
                    .bind(&mp)
                    .bind(if sev == "warning" { "warning" } else { "info" })
                    .bind(format!("constat du flux : {code} ({sev})"))
                    .bind(json!({ "code": code, "present": true, "severity": sev }))
                    .execute(&mut *tx)
                    .await?;
            }
        }
        for code in before.keys().filter(|c| !now.contains_key(*c)) {
            sqlx::query("SELECT station_event($1, 'advice_changed', 'info', $2, $3)")
                .bind(&mp)
                .bind(format!("constat du flux levé : {code}"))
                .bind(json!({ "code": code, "present": false }))
                .execute(&mut *tx)
                .await?;
        }
        sqlx::query(
            "INSERT INTO station_advice_state (mountpoint, codes) VALUES ($1, $2)
             ON CONFLICT (mountpoint) DO UPDATE SET codes = EXCLUDED.codes, at = now()",
        )
        .bind(&mp)
        .bind(json!(now))
        .execute(&mut *tx)
        .await?;
        tx.commit().await?;
    }
    Ok(())
}

/// Code → gravité la plus forte (un code peut revenir, p. ex. une constellation par constat).
fn advice_codes(findings: &[Value]) -> std::collections::BTreeMap<String, String> {
    let mut m = std::collections::BTreeMap::new();
    for f in findings {
        let (Some(code), Some(sev)) = (f["code"].as_str(), f["severity"].as_str()) else {
            continue;
        };
        let e = m.entry(code.to_string()).or_insert_with(|| sev.to_string());
        if sev == "warning" {
            *e = sev.to_string();
        }
    }
    m
}

/// Écart toléré entre une époque et la grille avant avertissement (document 10).
const EPOCH_TOLERANCE_S: f64 = 0.02;
/// Part des phases en demi-cycle au-delà de laquelle le constat est rendu.
const HALF_CYCLE_SHARE: f64 = 0.05;

/// Variantes de signal différentes de la majorité des autres bases, par système et bande
/// (« G2X » face à « G2L »). Au moins deux autres bases doivent observer la bande.
fn signal_variants(suite: &Value, others: &[&Value]) -> Option<Value> {
    use std::collections::{BTreeMap, BTreeSet};
    let codes = |v: &Value| -> BTreeSet<String> {
        v["signals"]
            .as_array()
            .map(|a| {
                a.iter()
                    .filter_map(|s| s.as_str())
                    .filter(|s| s.len() == 3)
                    .map(str::to_string)
                    .collect()
            })
            .unwrap_or_default()
    };
    let mine = codes(suite);
    if mine.is_empty() {
        return None;
    }
    // (système+bande) → attribut → nombre de bases.
    let mut votes: BTreeMap<String, BTreeMap<char, usize>> = BTreeMap::new();
    for o in others {
        for c in codes(o) {
            let attr = c.chars().nth(2).unwrap_or(' ');
            *votes
                .entry(c[..2].to_string())
                .or_default()
                .entry(attr)
                .or_default() += 1;
        }
    }
    let mut differ = Vec::new();
    let mut paired = Vec::new();
    for c in &mine {
        let key = &c[..2];
        let attr = c.chars().nth(2).unwrap_or(' ');
        let Some(v) = votes.get(key) else { continue };
        // Une autre base au moins doit partager cet attribut pour qu'il ne soit pas « différent ».
        if v.contains_key(&attr)
            || mine
                .iter()
                .any(|m| m[..2] == *key && v.contains_key(&m.chars().nth(2).unwrap_or(' ')))
        {
            continue;
        }
        let (best, n) = v.iter().max_by_key(|(_, n)| **n).map(|(a, n)| (*a, *n))?;
        if n >= 2 {
            differ.push(c.clone());
            paired.push(format!("{c}/{best}"));
        }
    }
    if differ.is_empty() {
        return None;
    }
    Some(json!({ "code": "signal_variants", "severity": "info",
        "evidence": { "signals": differ.join(" "), "paired_as": paired.join(" "),
                      "other_bases": others.len() },
        "effect": "aucun : variantes appariées avec celles des voisines (hypothèse de traitement, pas une équivalence physique)",
        "rtkbase_action": null }))
}

// ---------------------------------------------------------------------------------------------
// Document 11 : événements

#[derive(Deserialize)]
pub struct EventsQuery {
    after: Option<i64>,
    wait_s: Option<u64>,
}

pub async fn events(
    State(st): State<AppState>,
    s: Station,
    SQuery(q): SQuery<EventsQuery>,
) -> SResult {
    s.require("status:read")?;
    let instance = instance_id(&st).await?;
    let after = q.after.unwrap_or(0).max(0);
    let wait = q.wait_s.unwrap_or(30).min(60);
    let mp = s.mountpoint.clone();
    let deadline = tokio::time::Instant::now() + Duration::from_secs(wait);
    loop {
        let c = counters(&st, &mp).await?;
        let min_seq: Option<i64> =
            sqlx::query_scalar("SELECT min(seq) FROM station_events WHERE mountpoint = $1")
                .bind(&mp)
                .fetch_one(&st.pool)
                .await?;
        let oldest = min_seq.unwrap_or(c.event_seq + 1);
        if after > c.event_seq {
            return Err(StationError::new(
                StatusCode::CONFLICT,
                "cursor_ahead",
                format!(
                    "curseur au-delà du dernier événement ({}) : autre instance du hub ou base de données restaurée",
                    c.event_seq
                ),
            )
            .details(json!({ "oldest_available_seq": oldest, "last_seq": c.event_seq,
                             "hub_instance_id": instance })));
        }
        if after + 1 < oldest {
            return Err(StationError::new(
                StatusCode::GONE,
                "events_expired",
                format!(
                    "événements antérieurs à {oldest} purgés (plus ancien disponible : {oldest}) : resynchronisation nécessaire"
                ),
            )
            .details(json!({ "oldest_available_seq": oldest, "last_seq": c.event_seq,
                             "hub_instance_id": instance })));
        }
        if c.event_seq > after || tokio::time::Instant::now() >= deadline {
            let rows = sqlx::query(
                "SELECT seq, at, type, severity, message, data FROM station_events
                  WHERE mountpoint = $1 AND seq > $2 ORDER BY seq LIMIT 256",
            )
            .bind(&mp)
            .bind(after)
            .fetch_all(&st.pool)
            .await?;
            let mut next = after;
            let list: Vec<Value> = rows
                .iter()
                .map(|r| {
                    next = r.get("seq");
                    json!({ "seq": r.get::<i64, _>("seq"), "at_utc": utc(r.get("at")),
                            "type": r.get::<String, _>("type"), "severity": r.get::<String, _>("severity"),
                            "message": r.get::<String, _>("message"), "data": r.get::<Value, _>("data") })
                })
                .collect();
            let mut m = envelope(&mp, &instance);
            m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
            m.insert("stale_after_s".into(), json!(120));
            m.insert("oldest_available_seq".into(), json!(oldest));
            m.insert("last_seq".into(), json!(c.event_seq));
            m.insert("retention_days".into(), json!(30));
            m.insert("events".into(), json!(list));
            m.insert("next_after".into(), json!(next));
            return Ok(reply(Value::Object(m)));
        }
        tokio::time::sleep(Duration::from_secs(1)).await;
    }
}

// ---------------------------------------------------------------------------------------------
// Document 12 : métadonnées

pub async fn metadata(State(st): State<AppState>, s: Station) -> SResult {
    s.require("status:read")?;
    let instance = instance_id(&st).await?;
    let c = counters(&st, &s.mountpoint).await?;
    let receiver: Option<Value> =
        sqlx::query_scalar("SELECT receiver FROM bases WHERE mountpoint = $1")
            .bind(&s.mountpoint)
            .fetch_one(&st.pool)
            .await?;
    let declared =
        sqlx::query("SELECT doc, revision, updated_at FROM station_metadata WHERE mountpoint = $1")
            .bind(&s.mountpoint)
            .fetch_optional(&st.pool)
            .await?;
    let pick = |k: &str| {
        receiver
            .as_ref()
            .and_then(|r| r.get(k))
            .cloned()
            .unwrap_or(Value::Null)
    };
    let mut m = envelope(&s.mountpoint, &instance);
    m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
    m.insert("stale_after_s".into(), json!(1200));
    m.insert("generation".into(), json!(c.source_generation));
    m.insert(
        "declared".into(),
        match &declared {
            Some(r) => {
                json!({ "doc": r.get::<Value, _>("doc"), "revision": r.get::<i64, _>("revision"),
                               "updated_at_utc": utc(r.get("updated_at")) })
            }
            None => Value::Null,
        },
    );
    m.insert(
        "from_rtcm_1033".into(),
        json!({ "antenna": pick("antenna"), "antenna_serial": pick("antenna_serial"),
                "antenna_setup_id": pick("setup_id"), "receiver": pick("receiver"),
                "firmware": pick("firmware"), "receiver_serial": pick("receiver_serial") }),
    );
    Ok(reply(Value::Object(m)))
}

// ---------------------------------------------------------------------------------------------
// Écritures (documents 6, 8, 9, 12) : facultatives, désactivées par défaut côté station.
// Déduplication durable : (station, Idempotency-Key) → type, empreinte du corps, réponse ; la clé et
// l'effet sont enregistrés dans la même transaction.

const MAX_WRITE_BODY: usize = 16 * 1024;
const PRIVATE_KEYS: [&str; 13] = [
    "x",
    "y",
    "z",
    "lat",
    "lon",
    "latitude",
    "longitude",
    "ip_public_seen",
    "password",
    "secret",
    "token",
    "authorization",
    "coordinates",
];

fn write_err(status: StatusCode, code: &'static str, msg: impl Into<String>) -> StationError {
    StationError::new(status, code, msg)
}

/// Clé d'idempotence (UUID) et génération de source attendue (`If-Match: "<n>"`).
fn write_headers(h: &HeaderMap) -> Result<(uuid::Uuid, i64), StationError> {
    let key = h
        .get("idempotency-key")
        .and_then(|v| v.to_str().ok())
        .and_then(|v| uuid::Uuid::parse_str(v.trim()).ok())
        .ok_or_else(|| {
            write_err(
                StatusCode::BAD_REQUEST,
                "idempotency_key_invalid",
                "en-tête Idempotency-Key (UUID) obligatoire",
            )
        })?;
    let gen = h
        .get("if-match")
        .and_then(|v| v.to_str().ok())
        .map(|v| {
            v.trim()
                .trim_start_matches("W/")
                .trim_matches('"')
                .to_string()
        })
        .and_then(|v| v.parse::<i64>().ok())
        .ok_or_else(|| {
            write_err(
                StatusCode::PRECONDITION_REQUIRED,
                "if_match_required",
                "en-tête If-Match avec la génération de source obligatoire",
            )
        })?;
    Ok((key, gen))
}

fn refuse_private(v: &Value, path: &str) -> Result<(), StationError> {
    match v {
        Value::Object(m) => {
            for (k, c) in m {
                let kl = k.to_ascii_lowercase();
                if PRIVATE_KEYS.contains(&kl.as_str())
                    || kl.contains("password")
                    || kl.contains("secret")
                {
                    return Err(write_err(
                        StatusCode::UNPROCESSABLE_ENTITY,
                        "private_field_refused",
                        format!("champ refusé : {path}.{k} (aucune coordonnée, adresse ni secret)"),
                    ));
                }
                refuse_private(c, &format!("{path}.{k}"))?;
            }
            Ok(())
        }
        Value::Array(a) => a.iter().try_for_each(|c| refuse_private(c, path)),
        _ => Ok(()),
    }
}

fn parse_utc(v: &Value, what: &str) -> Result<Horodate, StationError> {
    let s = v.as_str().unwrap_or("");
    let ok = s.len() == 24 && s.ends_with('Z') && s.as_bytes().get(19) == Some(&b'.');
    let t = Horodate::parse_from_rfc3339(s)
        .ok()
        .filter(|_| ok)
        .ok_or_else(|| {
            write_err(
                StatusCode::UNPROCESSABLE_ENTITY,
                "invalid_utc",
                format!("{what} : UTC à la milliseconde attendu (AAAA-MM-JJTHH:MM:SS.mmmZ)"),
            )
        })?;
    Ok(t)
}

fn reply_status(status: StatusCode, v: &Value, replayed: bool) -> Response {
    let rid = request_id();
    let mut h = headers(&rid);
    if replayed {
        h.insert("idempotent-replayed", HeaderValue::from_static("true"));
    }
    (status, h, v.to_string()).into_response()
}

/// Exécute une écriture une seule fois par (station, clé) : rejoue la réponse enregistrée si la
/// même clé revient avec le même corps ; 422 si la clé revient avec un autre corps ou type.
/// Préconditions d'une écriture nouvelle, vérifiées dans la transaction de l'effet, sous verrou de
/// la ligne de compteurs de la station (une génération ne peut pas changer entre le contrôle et
/// l'effet).
struct Pre {
    source_generation: i64,
    reference_generation: Option<i64>,
}

#[derive(Clone, Copy)]
struct Gens {
    source_generation: i64,
    reference_generation: i64,
}

async fn idempotent<F>(
    st: &AppState,
    s: &Station,
    kind: &'static str,
    key: uuid::Uuid,
    body: &[u8],
    pre: Pre,
    effect: F,
) -> SResult
where
    F: for<'t> FnOnce(
        &'t mut sqlx::Transaction<'static, sqlx::Postgres>,
        Gens,
    ) -> std::pin::Pin<
        Box<
            dyn std::future::Future<Output = Result<(StatusCode, Value), StationError>> + Send + 't,
        >,
    >,
{
    let mut tx = st.pool.begin().await?;
    if kind == "telemetry" {
        // Télémétrie : validée sans attendre le disque. Un échantillon perdu lors d'une panne
        // est sans conséquence (le suivant part une minute après), alors qu'attendre le disque
        // pendant la sauvegarde fait dépasser son délai à la Station. Les déclarations
        // (référence, métadonnées) gardent la validation complète.
        sqlx::query("SELECT set_config('synchronous_commit', 'off', true)")
            .execute(&mut *tx)
            .await?;
    }
    let hash: String = sqlx::query_scalar("SELECT encode(sha256($1::bytea), 'hex')")
        .bind(body)
        .fetch_one(&mut *tx)
        .await?;
    let mine = sqlx::query(
        "INSERT INTO station_idempotency (mountpoint, idem_key, kind, body_sha256)
         VALUES ($1, $2, $3, $4) ON CONFLICT DO NOTHING",
    )
    .bind(&s.mountpoint)
    .bind(key)
    .bind(kind)
    .bind(&hash)
    .execute(&mut *tx)
    .await?
    .rows_affected()
        == 1;
    if !mine {
        // Déjà vue (transaction concurrente terminée, ou tentative précédente).
        let r = sqlx::query(
            "SELECT kind, body_sha256, http_status, response FROM station_idempotency
              WHERE mountpoint = $1 AND idem_key = $2",
        )
        .bind(&s.mountpoint)
        .bind(key)
        .fetch_one(&mut *tx)
        .await?;
        tx.rollback().await.ok();
        if r.get::<String, _>("kind") != kind || r.get::<String, _>("body_sha256") != hash {
            return Err(write_err(
                StatusCode::UNPROCESSABLE_ENTITY,
                "idempotency_key_reused",
                "clé déjà utilisée pour une autre écriture",
            ));
        }
        let status = r
            .get::<Option<i32>, _>("http_status")
            .and_then(|c| StatusCode::from_u16(c as u16).ok())
            .unwrap_or(StatusCode::ACCEPTED);
        let resp: Value = r.get::<Option<Value>, _>("response").unwrap_or(Value::Null);
        return Ok(reply_status(status, &resp, true));
    }
    // Clé nouvelle : préconditions sous verrou (sérialise les écritures d'une même station).
    sqlx::query("INSERT INTO station_state (mountpoint) VALUES ($1) ON CONFLICT DO NOTHING")
        .bind(&s.mountpoint)
        .execute(&mut *tx)
        .await?;
    let row = sqlx::query(
        "SELECT source_generation, reference_generation FROM station_state WHERE mountpoint = $1 FOR UPDATE",
    )
    .bind(&s.mountpoint)
    .fetch_one(&mut *tx)
    .await?;
    let gens = Gens {
        source_generation: row.get("source_generation"),
        reference_generation: row.get("reference_generation"),
    };
    if gens.source_generation != pre.source_generation {
        tx.rollback().await.ok();
        return Err(write_err(
            StatusCode::PRECONDITION_FAILED,
            "generation_mismatch",
            format!(
                "génération de source courante : {} (If-Match : {})",
                gens.source_generation, pre.source_generation
            ),
        ));
    }
    if let Some(r) = pre.reference_generation {
        if r != gens.reference_generation {
            tx.rollback().await.ok();
            return Err(write_err(
                StatusCode::PRECONDITION_FAILED,
                "reference_generation_mismatch",
                format!(
                    "génération de référence courante : {}",
                    gens.reference_generation
                ),
            ));
        }
    }
    let (status, resp) = match effect(&mut tx, gens).await {
        Ok(v) => v,
        Err(e) => {
            // Refus : rien n'est enregistré, la clé reste libre.
            tx.rollback().await.ok();
            return Err(e);
        }
    };
    sqlx::query(
        "UPDATE station_idempotency SET http_status = $3, response = $4, source_generation = $5,
                reference_generation = $6 WHERE mountpoint = $1 AND idem_key = $2",
    )
    .bind(&s.mountpoint)
    .bind(key)
    .bind(status.as_u16() as i32)
    .bind(&resp)
    .bind(gens.source_generation)
    .bind(gens.reference_generation)
    .execute(&mut *tx)
    .await?;
    fault_point("before_commit").await;
    tx.commit().await?;
    fault_point("after_commit").await;
    Ok(reply_status(status, &resp, false))
}

/// Point d'arrêt injectable pour la qualification des reprises après crash
/// (`scripts/station-crash-qualif.sh`) : avec `HUB_STATION_FAULT=<étape>`, l'écriture attend 60 s à
/// cette étape, le temps d'un `kill -9`. Sans cette variable (production), sans effet.
async fn fault_point(stage: &str) {
    if std::env::var("HUB_STATION_FAULT").is_ok_and(|v| v == stage) {
        tracing::warn!("HUB_STATION_FAULT : arrêt simulé à l'étape {stage}");
        tokio::time::sleep(Duration::from_secs(60)).await;
    }
}

/// Corps JSON d'une écriture : taille bornée, objet, champs autorisés, identité, pas de champ privé.
fn write_body(
    s: &Station,
    body: &[u8],
    allowed: &[&str],
) -> Result<serde_json::Map<String, Value>, StationError> {
    if body.len() > MAX_WRITE_BODY {
        return Err(write_err(
            StatusCode::PAYLOAD_TOO_LARGE,
            "payload_too_large",
            "corps de 16 Kio au plus",
        ));
    }
    let v: Value = serde_json::from_slice(body).map_err(|_| {
        write_err(
            StatusCode::BAD_REQUEST,
            "invalid_json",
            "corps JSON invalide",
        )
    })?;
    let Value::Object(m) = v else {
        return Err(write_err(
            StatusCode::BAD_REQUEST,
            "invalid_json",
            "objet JSON attendu",
        ));
    };
    if let Some(k) = m.keys().find(|k| !allowed.contains(&k.as_str())) {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "payload_fields",
            format!("champ inconnu : {k}"),
        ));
    }
    if m.get("mountpoint").and_then(Value::as_str) != Some(s.mountpoint.as_str()) {
        return Err(write_err(
            StatusCode::FORBIDDEN,
            "payload_identity",
            "le point de montage du corps n'est pas celui du jeton",
        ));
    }
    refuse_private(&Value::Object(m.clone()), "$")?;
    Ok(m)
}

#[derive(Deserialize)]
pub struct OperationQuery {
    kind: Option<String>,
    body_sha256: Option<String>,
    /// Identifiant de consultation choisi par la station, rendu tel quel (journal de la station).
    lookup_id: Option<String>,
    /// Génération de source de l'intention d'origine : vérifiée si présente.
    source_generation: Option<i64>,
    /// Instance du hub connue de la station : vérifiée si présente (autre instance → 409).
    hub_instance_id: Option<String>,
}

/// Consultation sans effet d'une écriture déjà enregistrée (complément du 1/11) : lecture
/// seule, limitée à la station du jeton, sans aucune précondition de génération. Avec `kind` et
/// `body_sha256` (SHA-256 hexadécimal du corps exact envoyé), l'opération doit leur correspondre
/// (409 `operation_mismatch` sinon). Inconnue (jamais reçue, refusée, ou purgée après la
/// rétention) : 404 `operation_unknown` — le résultat reste alors **incertain** pour la station.
pub async fn operation(
    State(st): State<AppState>,
    s: Station,
    Path(key): Path<String>,
    SQuery(q): SQuery<OperationQuery>,
) -> SResult {
    s.require("operations:read")?;
    if let Some(l) = &q.lookup_id {
        if l.is_empty()
            || l.len() > 64
            || !l
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
        {
            return Err(write_err(
                StatusCode::BAD_REQUEST,
                "lookup_id_invalid",
                "lookup_id : 1 à 64 caractères [A-Za-z0-9_-]",
            ));
        }
    }
    let instance = instance_id(&st).await?;
    let key = uuid::Uuid::parse_str(key.trim()).map_err(|_| {
        write_err(
            StatusCode::BAD_REQUEST,
            "idempotency_key_invalid",
            "clé d'opération : UUID attendu",
        )
    })?;
    // Transaction en lecture seule : PostgreSQL refuserait toute écriture (vérifiable).
    let mut tx = st.pool.begin().await?;
    sqlx::query("SET TRANSACTION READ ONLY")
        .execute(&mut *tx)
        .await?;
    let r = sqlx::query(
        "SELECT kind, body_sha256, http_status, response, created_at, source_generation, reference_generation
           FROM station_idempotency WHERE mountpoint = $1 AND idem_key = $2 AND response IS NOT NULL",
    )
    .bind(&s.mountpoint)
    .bind(key)
    .fetch_optional(&mut *tx)
    .await?;
    let Some(r) = r else {
        return Err(write_err(
            StatusCode::NOT_FOUND,
            "operation_unknown",
            "opération inconnue de cette instance (jamais reçue, refusée ou purgée) : résultat incertain",
        ));
    };
    let kind: String = r.get("kind");
    let hash: String = r.get("body_sha256");
    if q.hub_instance_id.as_deref().is_some_and(|i| i != instance) {
        return Err(write_err(
            StatusCode::CONFLICT,
            "instance_mismatch",
            "autre instance du hub (base restaurée ou réinstallée) : réconciliation explicite nécessaire",
        ));
    }
    let op_gen: Option<i64> = r.get("source_generation");
    if q.kind.as_deref().is_some_and(|k| k != kind)
        || q.body_sha256
            .as_deref()
            .is_some_and(|h| !h.eq_ignore_ascii_case(&hash))
        || q.source_generation.is_some_and(|g| Some(g) != op_gen)
    {
        return Err(write_err(
            StatusCode::CONFLICT,
            "operation_mismatch",
            "cette clé correspond à une autre opération (type ou corps différent)",
        ));
    }
    let mut m = envelope(&s.mountpoint, &instance);
    m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
    m.insert("stale_after_s".into(), json!(30));
    m.insert("lookup_id".into(), json!(q.lookup_id));
    m.insert("key".into(), json!(key.to_string()));
    m.insert("kind".into(), json!(kind));
    // Opération enregistrée avant la migration 0019 : génération inconnue, jamais présentée comme
    // un acquittement lié à une intention.
    m.insert(
        "state".into(),
        json!(if op_gen.is_some() {
            "committed"
        } else {
            "committed_unbound"
        }),
    );
    m.insert(
        "source_generation".into(),
        json!(r.get::<Option<i64>, _>("source_generation")),
    );
    m.insert(
        "reference_generation".into(),
        json!(r.get::<Option<i64>, _>("reference_generation")),
    );
    m.insert("body_sha256".into(), json!(hash));
    m.insert("committed_at_utc".into(), json!(utc(r.get("created_at"))));
    m.insert(
        "status_code".into(),
        json!(r.get::<Option<i32>, _>("http_status")),
    );
    m.insert("result".into(), r.get::<Value, _>("response"));
    m.insert("retention_min_s".into(), json!(86400));
    tx.commit().await?;
    Ok(reply(Value::Object(m)))
}

/// Clé déjà enregistrée pour cette station : rejoue sa réponse **avant** toute précondition
/// (génération, référence, âge de l'échantillon). Un acquittement perdu reste rejouable même si la
/// génération a changé depuis ; ce n'est pas une nouvelle écriture. Corps ou type différent : 422.
async fn replay_known(
    st: &AppState,
    s: &Station,
    kind: &'static str,
    key: uuid::Uuid,
    body: &[u8],
) -> Result<Option<Response>, StationError> {
    let r = sqlx::query(
        "SELECT kind, body_sha256 = encode(sha256($3::bytea), 'hex') AS same, http_status, response
           FROM station_idempotency WHERE mountpoint = $1 AND idem_key = $2 AND response IS NOT NULL",
    )
    .bind(&s.mountpoint)
    .bind(key)
    .bind(body)
    .fetch_optional(&st.pool)
    .await?;
    let Some(r) = r else { return Ok(None) };
    if r.get::<String, _>("kind") != kind || !r.get::<bool, _>("same") {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "idempotency_key_reused",
            "clé déjà utilisée pour une autre écriture",
        ));
    }
    let status = r
        .get::<Option<i32>, _>("http_status")
        .and_then(|c| StatusCode::from_u16(c as u16).ok())
        .unwrap_or(StatusCode::ACCEPTED);
    Ok(Some(reply_status(
        status,
        &r.get::<Value, _>("response"),
        true,
    )))
}

/// `POST /station/telemetry` (document 8).
pub async fn telemetry(
    State(st): State<AppState>,
    s: Station,
    h: HeaderMap,
    body: bytes::Bytes,
) -> SResult {
    s.require("telemetry:write")?;
    let (key, gen) = write_headers(&h)?;
    if let Some(r) = replay_known(&st, &s, "telemetry", key, &body).await? {
        return Ok(r);
    }
    let m = write_body(
        &s,
        &body,
        &[
            "api_version",
            "mountpoint",
            "sample_id",
            "observed_at_utc",
            "time_scale",
            "host",
            "network",
            "receiver",
            "services",
            "antenna",
            "agents",
        ],
    )?;
    if let Some(a) = m.get("agents") {
        check_agents(a)?;
    }
    if m.get("time_scale").and_then(Value::as_str) != Some("UTC") {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "time_scale",
            "time_scale « UTC » attendu",
        ));
    }
    if m.get("sample_id")
        .and_then(Value::as_str)
        .and_then(|v| uuid::Uuid::parse_str(v).ok())
        != Some(key)
    {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "sample_identity",
            "sample_id doit être l'UUID de l'en-tête Idempotency-Key",
        ));
    }
    let observed = parse_utc(
        m.get("observed_at_utc").unwrap_or(&Value::Null),
        "observed_at_utc",
    )?;
    let age = (Horodate::now() - observed).whole_milliseconds() as f64 / 1000.0;
    if !(-2.0..=3600.0).contains(&age) {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "telemetry_age",
            format!("échantillon daté de {age:.0} s (accepté de −2 s à 1 h)"),
        ));
    }
    let mp = s.mountpoint.clone();
    let doc = Value::Object(m);
    let pre = Pre {
        source_generation: gen,
        reference_generation: None,
    };
    idempotent(&st, &s, "telemetry", key, &body, pre, move |tx, _| {
        Box::pin(async move {
            sqlx::query("INSERT INTO telemetry (mountpoint, at, data) VALUES ($1, $2, $3)")
                .bind(&mp)
                .bind(observed)
                .bind(&doc)
                .execute(&mut **tx)
                .await?;
            Ok((
                StatusCode::ACCEPTED,
                json!({ "accepted": true, "kind": "telemetry", "mountpoint": mp, "sample_id": key.to_string(),
                        "next_after_s": 60, "time_scale": "UTC", "accepted_at_utc": utc(Horodate::now()) }),
            ))
        })
    })
    .await
}

/// `POST /station/reference-change` (document 9) : déclaration enregistrée, rien n'est appliqué.
pub async fn reference_change(
    State(st): State<AppState>,
    s: Station,
    h: HeaderMap,
    body: bytes::Bytes,
) -> SResult {
    s.require("reference:declare")?;
    let (key, gen) = write_headers(&h)?;
    if let Some(r) = replay_known(&st, &s, "reference_change", key, &body).await? {
        return Ok(r);
    }
    let m = write_body(
        &s,
        &body,
        &[
            "mountpoint",
            "effective_at_utc",
            "reason",
            "comment",
            "expected_reference_generation",
        ],
    )?;
    let effective = parse_utc(
        m.get("effective_at_utc").unwrap_or(&Value::Null),
        "effective_at_utc",
    )?;
    let reason = m.get("reason").and_then(Value::as_str).unwrap_or("");
    if ![
        "new_survey",
        "antenna_moved",
        "network_suggestion",
        "correction",
    ]
    .contains(&reason)
    {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "reference_reason",
            "reason : new_survey, antenna_moved, network_suggestion ou correction",
        ));
    }
    let comment = match m.get("comment") {
        None | Some(Value::Null) => None,
        Some(Value::String(c)) if c.chars().count() <= 512 => Some(c.clone()),
        _ => {
            return Err(write_err(
                StatusCode::UNPROCESSABLE_ENTITY,
                "reference_comment",
                "commentaire de 512 caractères au plus",
            ))
        }
    };
    let expected_ref = match m.get("expected_reference_generation") {
        None | Some(Value::Null) => None,
        Some(v) => Some(v.as_i64().ok_or_else(|| {
            write_err(
                StatusCode::UNPROCESSABLE_ENTITY,
                "reference_generation_format",
                "expected_reference_generation : entier attendu",
            )
        })?),
    };
    let mp = s.mountpoint.clone();
    let reason = reason.to_string();
    let pre = Pre {
        source_generation: gen,
        reference_generation: expected_ref,
    };
    idempotent(&st, &s, "reference_change", key, &body, pre, move |tx, c| {
        Box::pin(async move {
            let id: i64 = sqlx::query_scalar(
                "INSERT INTO station_reference_declarations
                   (mountpoint, effective_at, reason, comment, source_generation, reference_generation_at_declaration, idem_key)
                 VALUES ($1, $2, $3, $4, $5, $6, $7) RETURNING id",
            )
            .bind(&mp)
            .bind(effective)
            .bind(&reason)
            .bind(&comment)
            .bind(c.source_generation)
            .bind(c.reference_generation)
            .bind(key)
            .fetch_one(&mut **tx)
            .await?;
            sqlx::query("SELECT station_event($1, 'reference_change_declared', 'info', $2, $3)")
                .bind(&mp)
                .bind(format!("changement de référence déclaré par la station ({reason})"))
                .bind(json!({ "declaration_id": id, "reason": reason, "effective_at_utc": utc(effective) }))
                .execute(&mut **tx)
                .await?;
            Ok((
                StatusCode::ACCEPTED,
                json!({ "accepted": true, "kind": "reference_change", "mountpoint": mp, "declaration_id": id,
                        "reference_generation": c.reference_generation, "applied": false,
                        "note": "déclaration enregistrée ; la nouvelle coordonnée sera lue dans la prochaine 1005",
                        "time_scale": "UTC", "accepted_at_utc": utc(Horodate::now()) }),
            ))
        })
    })
    .await
}

/// `PUT /station/metadata` (document 12).
pub async fn metadata_put(
    State(st): State<AppState>,
    s: Station,
    h: HeaderMap,
    body: bytes::Bytes,
) -> SResult {
    s.require("metadata:write")?;
    let (key, gen) = write_headers(&h)?;
    if let Some(r) = replay_known(&st, &s, "metadata", key, &body).await? {
        return Ok(r);
    }
    let m = write_body(
        &s,
        &body,
        &[
            "api_version",
            "mountpoint",
            "generation",
            "antenna",
            "receiver",
            "signals_declared",
            "time_scale",
            "ssr_mode",
        ],
    )?;
    if m.get("ssr_mode").is_some_and(|v| !v.is_boolean()) {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "ssr_mode",
            "ssr_mode : vrai ou faux",
        ));
    }
    let ssr_mode = m.get("ssr_mode").and_then(Value::as_bool) == Some(true);
    if m.get("generation").and_then(Value::as_i64) != Some(gen) {
        return Err(write_err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "metadata_generation",
            "generation du corps différente de If-Match",
        ));
    }
    if let Some(a) = m.get("antenna") {
        let t = a.get("igs_type").and_then(Value::as_str).unwrap_or("");
        let r = a.get("radome").and_then(Value::as_str).unwrap_or("NONE");
        if t.chars().count() > 20
            || r.chars().count() > 4
            || !t.chars().all(|c| c.is_ascii_graphic() || c == ' ')
        {
            return Err(write_err(
                StatusCode::UNPROCESSABLE_ENTITY,
                "antenna_format",
                "igs_type : 20 caractères ASCII au plus ; radome : 4 au plus",
            ));
        }
        // Type connu de l'ANTEX IGS (document 12), si le fichier est déposé (PPP_ANTEX).
        if !t.trim().is_empty() {
            if let Some(names) = antex_names() {
                let key = format!("{:<16}{:>4}", t.trim(), r.trim())
                    .trim_end()
                    .to_string();
                if !names.iter().any(|n| n == &key) {
                    let head: String = t.trim().chars().take(5).collect();
                    let near: Vec<&String> = names
                        .iter()
                        .filter(|n| !head.is_empty() && n.starts_with(&head))
                        .take(8)
                        .collect();
                    return Err(write_err(
                        StatusCode::UNPROCESSABLE_ENTITY,
                        "antenna_unknown",
                        format!(
                            "« {key} » absent de l'ANTEX IGS ; types proches : {}",
                            if near.is_empty() {
                                "aucun".to_string()
                            } else {
                                near.iter()
                                    .map(|s| s.as_str())
                                    .collect::<Vec<_>>()
                                    .join(", ")
                            }
                        ),
                    ));
                }
            }
        }
        if let Some(hgt) = a.get("arp_height_m") {
            if !hgt.is_null()
                && !hgt
                    .as_f64()
                    .is_some_and(|x| x.is_finite() && x.abs() < 100.0)
            {
                return Err(write_err(
                    StatusCode::UNPROCESSABLE_ENTITY,
                    "antenna_height",
                    "arp_height_m hors de ±100 m",
                ));
            }
        }
    }
    let mp = s.mountpoint.clone();
    let doc = Value::Object(m);
    let pre = Pre {
        source_generation: gen,
        reference_generation: None,
    };
    idempotent(&st, &s, "metadata", key, &body, pre, move |tx, _| {
        Box::pin(async move {
            let rev: i64 = sqlx::query_scalar(
                "INSERT INTO station_metadata (mountpoint, doc) VALUES ($1, $2)
                 ON CONFLICT (mountpoint) DO UPDATE SET doc = $2, revision = station_metadata.revision + 1, updated_at = now()
                 RETURNING revision",
            )
            .bind(&mp)
            .bind(&doc)
            .fetch_one(&mut **tx)
            .await?;
            sqlx::query("SELECT station_event($1, 'metadata_declared', 'info', $2, $3)")
                .bind(&mp)
                .bind(format!("métadonnées déclarées par la station (révision {rev})"))
                .bind(json!({ "revision": rev }))
                .execute(&mut **tx)
                .await?;
            // Mode base SSR activé par la Station appairée : la base est donnée à Ginan d'office
            // (comme le robot d'appairage), sans case à cocher pour l'administrateur ; journalisé.
            if ssr_mode {
                let n = sqlx::query(
                    "UPDATE bases SET ginan_enabled = true, updated_at = now()
                      WHERE mountpoint = $1 AND NOT ginan_enabled AND state <> 'archived'",
                )
                .bind(&mp)
                .execute(&mut **tx)
                .await?
                .rows_affected();
                if n == 1 {
                    sqlx::query("INSERT INTO moderation_log (action, target, details) VALUES ('ginan_auto_enabled', $1, $2)")
                        .bind(&mp)
                        .bind(json!({ "reason": "mode base SSR activé par la Station", "revision": rev }))
                        .execute(&mut **tx)
                        .await?;
                }
            }
            Ok((
                StatusCode::OK,
                json!({ "accepted": true, "kind": "metadata", "mountpoint": mp, "revision": rev, "generation": gen,
                        "time_scale": "UTC", "accepted_at_utc": utc(Horodate::now()) }),
            ))
        })
    })
    .await
}

// ---------------------------------------------------------------------------------------------
// Côté opérateur : émission et révocation des jetons, message aux stations.

/// Certificat de l'AC du hub (public) et son empreinte, pour le remettre aux stations par un canal
/// authentifié (l'interface du hub). La clé privée n'est jamais servie.
pub async fn station_ca(
    State(st): State<AppState>,
    u: AuthUser,
) -> crate::error::ApiResult<axum::Json<Value>> {
    u.require(Role::Operator)?;
    match crate::tls::public_info(&st.cfg.tls_dir) {
        Some((pem, fp, meta)) => Ok(axum::Json(json!({
            "enabled": st.cfg.tls_bind.is_some(), "listen": st.cfg.tls_bind,
            "ca_name": crate::tls::CA_NAME, "ca_pem": pem, "ca_fingerprint_sha256": fp,
            "server_sans": meta.as_ref().map(|m| m.sans.clone()),
            "server_not_after": meta.as_ref().and_then(|m| Horodate::from_timestamp(m.not_after, 0)).map(utc),
        }))),
        None => Ok(axum::Json(json!({ "enabled": false,
            "note": "HTTPS des stations non activé (HUB_TLS_BIND)" }))),
    }
}

#[derive(Deserialize)]
pub struct IssueToken {
    scopes: Option<Vec<String>>,
    expires_days: Option<i64>,
}

/// Issue token and audit inside the caller transaction; never commit here.
/// Émission et audit atomiques ; le demandeur valide la transaction.
pub(super) async fn mint_token_tx(
    tx: &mut sqlx::Transaction<'_, sqlx::Postgres>,
    mp: &str,
    scopes: &[String],
    expires_days: Option<i64>,
    actor: i64,
) -> crate::error::ApiResult<(String, String)> {
    if scopes.is_empty() || scopes.iter().any(|s| !SCOPES.contains(&s.as_str())) {
        return Err(crate::error::ApiError::BadRequest(format!(
            "portées possibles : {}",
            SCOPES.join(", ")
        )));
    }
    let exists: bool =
        sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)")
            .bind(mp)
            .fetch_one(&mut **tx)
            .await?;
    if !exists {
        return Err(crate::error::ApiError::NotFound);
    }
    let id = random_token(12);
    let secret = random_token(32);
    let hash = {
        let s = secret.clone();
        tokio::task::spawn_blocking(move || hash_password(&s))
            .await
            .map_err(|e| anyhow::anyhow!("{e}"))??
    };
    let days = expires_days.map(|d| d.clamp(1, 3650));
    sqlx::query(
        "INSERT INTO station_tokens (token_id, mountpoint, secret_hash, scopes, created_by, expires_at)
         VALUES ($1, $2, $3, $4, NULLIF($5, 0), CASE WHEN $6::int IS NULL THEN NULL ELSE now() + make_interval(days => $6::int) END)",
    )
    .bind(&id)
    .bind(mp)
    .bind(&hash)
    .bind(scopes)
    .bind(actor)
    .bind(days.map(|d| d as i32))
    .execute(&mut **tx)
    .await?;
    sqlx::query(
        "INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'station_token_issued', $2, $3)",
    )
    .bind(actor)
    .bind(mp)
    .bind(json!({ "token_id": id, "scopes": scopes }))
    .execute(&mut **tx)
    .await?;
    Ok((format!("st1.{id}.{secret}"), id))
}

pub async fn issue_token(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Path(mp): Path<String>,
    crate::error::Body(b): crate::error::Body<IssueToken>,
) -> crate::error::ApiResult<axum::Json<Value>> {
    u.require(Role::Operator)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let scopes = b.scopes.unwrap_or_else(|| vec!["status:read".into()]);
    let mut tx = st.pool.begin().await?;
    let (token, id) = mint_token_tx(&mut tx, &mp, &scopes, b.expires_days, u.id).await?;
    tx.commit().await?;
    let days = b.expires_days.map(|d| d.clamp(1, 3650));
    // Le secret n'est rendu qu'ici, une seule fois.
    Ok(axum::Json(json!({
        "token": token, "token_id": id, "mountpoint": mp, "scopes": scopes,
        "expires_in_days": days, "note": "secret affiché une seule fois ; seule son empreinte est conservée",
    })))
}

pub async fn list_tokens(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> crate::error::ApiResult<axum::Json<Value>> {
    u.require(Role::Operator)?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(json_build_object('token_id', token_id, 'scopes', scopes,
                 'created_at', created_at, 'expires_at', expires_at, 'revoked_at', revoked_at,
                 'last_used_at', last_used_at, 'rotated_to', rotated_to) ORDER BY created_at DESC), '[]'::json)
           FROM station_tokens WHERE mountpoint = $1",
    )
    .bind(&mp)
    .fetch_one(&st.pool)
    .await?;
    Ok(axum::Json(json!({ "mountpoint": mp, "tokens": v })))
}

/// Rotation d'un jeton (document 2) : un nouveau jeton, mêmes base et portées ; l'ancien reste
/// valable 24 h au plus puis expire. La station en est avertie (`token_rotation_due`).
pub async fn rotate_token(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Path(id): Path<String>,
) -> crate::error::ApiResult<axum::Json<Value>> {
    u.require(Role::Operator)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let mut tx = st.pool.begin().await?;
    let old = sqlx::query(
        "SELECT mountpoint, scopes, expires_at,
                (expires_at IS NULL OR expires_at > now()) AND revoked_at IS NULL AS alive,
                rotated_to
           FROM station_tokens WHERE token_id = $1 FOR UPDATE",
    )
    .bind(&id)
    .fetch_optional(&mut *tx)
    .await?
    .ok_or(crate::error::ApiError::NotFound)?;
    if !old.get::<bool, _>("alive") || old.get::<Option<String>, _>("rotated_to").is_some() {
        return Err(crate::error::ApiError::BadRequest(
            "jeton révoqué, expiré ou déjà remplacé".into(),
        ));
    }
    let mp: String = old.get("mountpoint");
    let scopes: Vec<String> = old.get("scopes");
    let old_exp: Option<Horodate> = old.get("expires_at");
    let new_id = random_token(12);
    let secret = random_token(32);
    let hash = {
        let s = secret.clone();
        tokio::task::spawn_blocking(move || hash_password(&s))
            .await
            .map_err(|e| anyhow::anyhow!("{e}"))??
    };
    // Le nouveau jeton garde la durée de l'ancien (à compter d'aujourd'hui), ou aucune échéance.
    let days: Option<i32> =
        old_exp.map(|e| ((e - Horodate::now()).whole_days().max(1) as i32).max(30));
    sqlx::query(
        "INSERT INTO station_tokens (token_id, mountpoint, secret_hash, scopes, created_by, expires_at)
         VALUES ($1, $2, $3, $4, NULLIF($5, 0), CASE WHEN $6::int IS NULL THEN NULL ELSE now() + make_interval(days => $6::int) END)",
    )
    .bind(&new_id)
    .bind(&mp)
    .bind(&hash)
    .bind(&scopes)
    .bind(u.id)
    .bind(days)
    .execute(&mut *tx)
    .await?;
    let deadline: Horodate = sqlx::query_scalar(
        "UPDATE station_tokens SET rotated_to = $2,
                expires_at = LEAST(COALESCE(expires_at, now() + interval '24 hours'), now() + interval '24 hours'),
                rotation_notified_at = now()
          WHERE token_id = $1 RETURNING expires_at",
    )
    .bind(&id)
    .bind(&new_id)
    .fetch_one(&mut *tx)
    .await?;
    sqlx::query("SELECT station_event($1, 'token_rotation_due', 'warning', $2, $3)")
        .bind(&mp)
        .bind(format!(
            "jeton {id} remplacé : il cesse de fonctionner le {} ; installer le nouveau jeton remis par l'opérateur",
            utc(deadline)
        ))
        .bind(json!({ "token_id": id, "replaced_by": new_id, "valid_until_utc": utc(deadline), "reason": "rotation" }))
        .execute(&mut *tx)
        .await?;
    sqlx::query(
        "INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'station_token_rotated', $2, $3)",
    )
    .bind(u.id)
    .bind(&mp)
    .bind(json!({ "old_token_id": id, "new_token_id": new_id }))
    .execute(&mut *tx)
    .await?;
    tx.commit().await?;
    Ok(axum::Json(json!({
        "token": format!("st1.{new_id}.{secret}"), "token_id": new_id, "mountpoint": mp, "scopes": scopes,
        "replaces": id, "old_valid_until_utc": utc(deadline),
        "note": "nouveau secret affiché une seule fois ; l'ancien jeton reste valable 24 h au plus",
    })))
}

/// Avis d'échéance (document 11) : un jeton qui expire dans moins de 7 jours, non remplacé,
/// donne une fois l'événement `token_rotation_due` à sa station.
pub async fn notify_expiring_tokens(st: &AppState) -> anyhow::Result<u64> {
    let rows = sqlx::query(
        "UPDATE station_tokens SET rotation_notified_at = now()
          WHERE revoked_at IS NULL AND rotated_to IS NULL AND rotation_notified_at IS NULL
            AND expires_at IS NOT NULL AND expires_at > now() AND expires_at < now() + interval '7 days'
          RETURNING token_id, mountpoint, expires_at",
    )
    .fetch_all(&st.pool)
    .await?;
    for r in &rows {
        let id: String = r.get("token_id");
        let exp: Horodate = r.get("expires_at");
        let _ = sqlx::query("SELECT station_event($1, 'token_rotation_due', 'warning', $2, $3)")
            .bind(r.get::<String, _>("mountpoint"))
            .bind(format!(
                "jeton {id} expire le {} : en demander un nouveau à l'opérateur",
                utc(exp)
            ))
            .bind(json!({ "token_id": id, "valid_until_utc": utc(exp), "reason": "expiry" }))
            .execute(&st.pool)
            .await;
    }
    Ok(rows.len() as u64)
}

pub async fn revoke_token(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: HeaderMap,
    Path(id): Path<String>,
) -> crate::error::ApiResult<axum::Json<Value>> {
    u.require(Role::Operator)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let mut tx = st.pool.begin().await?;
    let existing: Option<(String, Option<Horodate>)> = sqlx::query_as(
        "SELECT mountpoint, revoked_at FROM station_tokens WHERE token_id=$1 FOR UPDATE",
    )
    .bind(&id)
    .fetch_optional(&mut *tx)
    .await?;
    let (mp, revoked) = existing.ok_or(crate::error::ApiError::NotFound)?;
    if revoked.is_none() {
        sqlx::query("UPDATE station_tokens SET revoked_at=now() WHERE token_id=$1")
            .bind(&id)
            .execute(&mut *tx)
            .await?;
        sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1,0),'station_token_revoked',$2,$3)")
            .bind(u.id).bind(&mp).bind(json!({"token_id":id})).execute(&mut *tx).await?;
    }
    tx.commit().await?;
    Ok(axum::Json(json!({ "token_id": id, "revoked": true })))
}

#[derive(Deserialize)]
pub struct OperatorMessage {
    message: String,
    severity: Option<String>,
}

/// Message de l'opérateur à une base (`{mp}`) ou à toutes (`*`).
pub async fn operator_message(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    crate::error::Body(b): crate::error::Body<OperatorMessage>,
) -> crate::error::ApiResult<axum::Json<Value>> {
    u.require(Role::Operator)?;
    let msg = b.message.trim();
    if msg.is_empty() || msg.chars().count() > 500 {
        return Err(crate::error::ApiError::BadRequest(
            "message de 1 à 500 caractères".into(),
        ));
    }
    let sev = b.severity.unwrap_or_else(|| "info".into());
    if !["info", "warning", "critical"].contains(&sev.as_str()) {
        return Err(crate::error::ApiError::BadRequest(
            "gravité : info, warning ou critical".into(),
        ));
    }
    let n: i64 = sqlx::query_scalar(
        "SELECT count(station_event(mountpoint, 'operator_message', $2, $3, '{}'::jsonb))
           FROM bases WHERE ($1 = '*' AND state <> 'archived') OR mountpoint = $1",
    )
    .bind(&mp)
    .bind(&sev)
    .bind(msg)
    .fetch_one(&st.pool)
    .await?;
    Ok(axum::Json(json!({ "sent_to": n })))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn garde_vpn_des_mises_a_jour() {
        let vpn = crate::vpn::VpnConfig {
            enabled: true,
            dir: std::path::PathBuf::from("/nonexistent"),
            endpoint: None,
            subnet: "10.88.0".into(),
        };
        let ip = |s: &str| Some(s.parse::<std::net::IpAddr>().unwrap());
        assert!(vpn_allowed(ip("127.0.0.1"), &vpn, "required"));
        assert!(vpn_allowed(ip("::1"), &vpn, "required"));
        assert!(vpn_allowed(ip("10.88.0.17"), &vpn, "required"));
        assert!(vpn_allowed(ip("::ffff:10.88.0.17"), &vpn, "required"));
        assert!(!vpn_allowed(ip("10.88.1.17"), &vpn, "required"));
        assert!(!vpn_allowed(ip("192.168.1.64"), &vpn, "required"));
        assert!(!vpn_allowed(None, &vpn, "required"));
        assert!(vpn_allowed(ip("192.168.1.64"), &vpn, "off"));
        assert!(vpn_allowed(None, &vpn, "off"));
    }

    #[test]
    fn ecart_suggere_rapporte_a_la_1005() {
        // Réseau seul : le déplacement estimé.
        let (d, b) = suggested_delta(Some([-0.10, 0.05, -0.20]), None);
        assert_eq!(d, json!([-0.1, 0.05, -0.2]));
        assert_eq!(b, json!("network"));
        // Référence adoptée (PPP) à 12 cm de la 1005, réseau stable : l'écart de référence.
        let (d, b) = suggested_delta(None, Some([-0.10, 0.05, -0.02]));
        assert_eq!(d, json!([-0.1, 0.05, -0.02]));
        assert_eq!(b, json!("hub_reference"));
        // Les deux : somme.
        let (d, b) = suggested_delta(Some([0.01, 0.0, 0.0]), Some([-0.10, 0.05, -0.02]));
        assert_eq!(d, json!([-0.09, 0.05, -0.02]));
        assert_eq!(b, json!("network+hub_reference"));
        // Écart de référence sous 1 cm (bruit) et réseau stable : rien.
        let (d, b) = suggested_delta(None, Some([0.004, -0.003, 0.006]));
        assert!(d.is_null() && b.is_null());
    }

    #[test]
    fn format_du_jeton() {
        let ok = format!("st1.{}.{}", "a".repeat(12), "B-_9".repeat(8));
        assert!(parse_token(&ok).is_some());
        assert!(parse_token("st1.abc.def").is_none());
        assert!(parse_token(&format!("st2.{}.{}", "a".repeat(12), "b".repeat(32))).is_none());
        assert!(parse_token(&format!("st1.{}.{}", "a".repeat(12), "b".repeat(31) + "/")).is_none());
    }

    #[test]
    fn temps_a_la_milliseconde() {
        let t = Horodate::parse_from_rfc3339("2026-11-01T15:00:00.5+00:00").unwrap();
        assert_eq!(utc(t), "2026-11-01T15:00:00.500Z");
    }

    #[test]
    fn constats_du_banc() {
        // Suite des messages de STN4 le 1/11 (types seulement) et 1033 générique.
        let suite = json!({ "types": { "1004": {"n": 60}, "1005": {"n": 6}, "1012": {"n": 60}, "1019": {"n": 22},
            "1020": {"n": 38}, "1033": {"n": 6}, "1042": {"n": 22}, "1045": {"n": 43}, "1046": {"n": 43},
            "1077": {"n": 60}, "1087": {"n": 60}, "1097": {"n": 60}, "1127": {"n": 60}, "1137": {"n": 60} },
            "jitter_s": 0.05 });
        let sats = json!([{ "sat": "G01" }, { "sat": "R02" }, { "sat": "E03" }, { "sat": "C04" }]);
        let rcv = json!({ "antenna": "ADVNULLANTENNA" });
        let f = advice_findings(Some(&rcv), None, &suite, &sats, &[]);
        let codes: Vec<&str> = f.iter().filter_map(|x| x["code"].as_str()).collect();
        assert_eq!(
            codes,
            vec![
                "antenna_generic",
                "legacy_obs_duplicate",
                "glonass_bias_missing"
            ],
            "{f:?}"
        );
        // Réglages proposés à la station.
        assert_eq!(
            f[1]["station_patch"],
            json!({ "op": "drop_types", "types": [1004, 1012] })
        );
        assert_eq!(
            f[2]["station_patch"],
            json!({ "op": "glonass_biases", "value": "aligned" })
        );
        assert!(f[0].get("station_patch").is_none());
        // MSM4 GLONASS (1084) sans 1230 : constat aussi (seule la MSM7 était regardée).
        let msm4 = json!({ "types": { "1005": {"n": 6}, "1074": {"n": 60}, "1084": {"n": 60} } });
        let f4 = advice_findings(None, None, &msm4, &sats, &[]);
        assert!(
            f4.iter().any(|x| x["code"] == "glonass_bias_missing"),
            "{f4:?}"
        );
        // Deux identifiants de station dans la fenêtre : constat « sources mêlées ».
        let mut mixed = msm4.clone();
        mixed["station_ids"] = json!([7, 8]);
        let fm = advice_findings(None, None, &mixed, &sats, &[]);
        let m = fm
            .iter()
            .find(|x| x["code"] == "station_ids_mixed")
            .expect("constat");
        assert_eq!(
            (m["severity"].as_str(), &m["evidence"]["station_ids"]),
            (Some("warning"), &json!([7, 8]))
        );
        assert!(!f4.iter().any(|x| x["code"] == "station_ids_mixed"));
        // Avec la 1230 : plus de constat sur les biais GLONASS.
        let mut with = suite.clone();
        with["types"]["1230"] = json!({ "n": 6 });
        let f = advice_findings(Some(&rcv), None, &with, &sats, &[]);
        assert!(
            !f.iter().any(|x| x["code"] == "glonass_bias_missing"),
            "{f:?}"
        );
    }

    #[test]
    fn qualite_par_signal() {
        // Fenêtre trop courte : rien.
        assert!(sigqc_findings(&json!({ "epochs": 10, "mp_rms_m": { "G1": 0.9 } })).is_empty());
        // Multitrajet au-delà du double du seuil IGS : avertissement ; sauts et complétude sous les seuils.
        let q = json!({ "epochs": 60, "phases": 5000, "slips": 2, "slips_per_1000": 0.4,
            "observed": 1900, "expected": 1920, "completeness": 0.99,
            "mp_rms_m": { "G1": 0.7, "G2": 0.25, "E1": 0.35, "R1": null } });
        let f = sigqc_findings(&q);
        let codes: Vec<&str> = f.iter().filter_map(|x| x["code"].as_str()).collect();
        assert_eq!(codes, vec!["multipath_high"], "{f:?}");
        assert_eq!(f[0]["severity"], "warning");
        let bands: Vec<&String> = f[0]["evidence"]["mp_rms_m"]
            .as_object()
            .unwrap()
            .keys()
            .collect();
        assert_eq!(bands, vec!["E1", "G1"]);
        // Sauts fréquents et complétude faible, multitrajet correct.
        let q = json!({ "epochs": 60, "phases": 5000, "slips": 40, "slips_per_1000": 8.0,
            "observed": 1500, "expected": 1920, "completeness": 0.78,
            "mp_rms_m": { "G1": 0.2, "G2": 0.25 } });
        let f = sigqc_findings(&q);
        let codes: Vec<&str> = f.iter().filter_map(|x| x["code"].as_str()).collect();
        assert_eq!(
            codes,
            vec!["cycle_slips_frequent", "completeness_low"],
            "{f:?}"
        );
        assert_eq!(f[0]["severity"], "warning");
        // Dans la liste complète des constats, après les autres.
        let suite = json!({ "types": { "1077": {"n": 60}, "1033": {"n": 6} }, "sigqc": q });
        let rcv = json!({ "antenna": "TRM59800.00     NONE" });
        let all = advice_findings(Some(&rcv), None, &suite, &json!([]), &[]);
        let codes: Vec<&str> = all.iter().filter_map(|x| x["code"].as_str()).collect();
        assert!(
            codes.ends_with(&["cycle_slips_frequent", "completeness_low"]),
            "{codes:?}"
        );
    }

    #[test]
    fn telemetrie_bascules_et_controle_croise() {
        assert!(telemetry_findings(None).is_empty());
        let t = json!({ "receiver": { "health": { "antenna": "no_current", "antenna_seen_ok": false, "temperature_c": 41.0 } } });
        assert!(
            telemetry_findings(Some(&t)).is_empty(),
            "port sans courant continu, 41 °C"
        );
        let t = json!({ "receiver": { "health": { "antenna": "short", "temperature_c": 86.0, "cpu_overload": true, "cpu_load_pct": 99 } } });
        let f = telemetry_findings(Some(&t));
        let codes: Vec<_> = f.iter().map(|x| x["code"].as_str().unwrap()).collect();
        assert_eq!(
            codes,
            [
                "receiver_antenna_fault",
                "receiver_hot",
                "receiver_cpu_overload"
            ]
        );
        assert_eq!(f[1]["severity"], "warning");
        let t = json!({ "receiver": { "health": { "antenna": "no_current", "antenna_seen_ok": true } } });
        assert_eq!(
            telemetry_findings(Some(&t))[0]["code"],
            "receiver_antenna_fault"
        );
        let t = json!({ "receiver": { "switches": 2, "switches_last_hour": 2, "inputs": 2, "crosscheck": [] } });
        assert!(telemetry_findings(Some(&t)).is_empty());
        let t = json!({ "receiver": { "switches": 40, "switches_last_hour": 7, "inputs": 2,
            "crosscheck": [ { "kind": "weak_band", "level": "warn", "message": "E5 faible sur la chaîne b" },
                            { "kind": "same_receiver", "level": "info", "message": "…" } ] } });
        let f = telemetry_findings(Some(&t));
        let codes: Vec<&str> = f.iter().filter_map(|x| x["code"].as_str()).collect();
        assert_eq!(
            codes,
            vec!["switches_frequent", "crosscheck_weak_band"],
            "{f:?}"
        );
        assert_eq!(f[0]["severity"], "warning");
        assert_eq!(f[0]["evidence"]["switches_last_hour"], 7);
    }

    #[test]
    fn datation_demi_cycles_variantes() {
        let o = [
            json!({ "signals": ["G1C", "G2L", "E1C", "E5Q"] }),
            json!({ "signals": ["G1C", "G2L", "E1C", "E5Q"] }),
            json!({ "signals": ["G1C", "G2W", "E1C"] }),
        ];
        let others: Vec<&Value> = o.iter().collect();
        let suite = json!({ "types": { "1005": {"n": 6}, "1033": {"n": 1}, "1077": {"n": 60} },
            "epoch_grid_s": 1.0, "epoch_fraction_s": 0.1, "epoch_off_grid_s": 0.1,
            "phases": 1000, "half_cycles": 80,
            "signals": ["G1C", "G2X", "E1C", "E5Q"] });
        let rcv = json!({ "antenna": "TWIVC6050 NONE" });
        let f = advice_findings(Some(&rcv), None, &suite, &json!([]), &others);
        let by = |c: &str| f.iter().find(|x| x["code"] == c).cloned();
        let e = by("epoch_off_grid").expect("epoch_off_grid");
        assert_eq!(e["severity"], "warning");
        let codes = advice_codes(&f);
        assert_eq!(codes["epoch_off_grid"], "warning");
        assert_eq!(codes["signal_variants"], "info");
        assert_eq!(
            by("half_cycle_frequent").unwrap()["evidence"]["share"],
            0.08
        );
        let v = by("signal_variants").expect("signal_variants");
        assert_eq!(v["evidence"]["paired_as"], "G2X/L");
        // 1 ms d'écart : informatif ; demi-cycles rares et signaux de la majorité : rien.
        let suite = json!({ "types": { "1005": {"n": 6}, "1033": {"n": 1}, "1077": {"n": 60} },
            "epoch_grid_s": 1.0, "epoch_fraction_s": 0.999, "epoch_off_grid_s": -0.001,
            "phases": 1000, "half_cycles": 10, "signals": ["G1C", "G2L", "E1C"] });
        let f = advice_findings(Some(&rcv), None, &suite, &json!([]), &others);
        let codes: Vec<&str> = f.iter().filter_map(|x| x["code"].as_str()).collect();
        assert_eq!(codes, vec!["epoch_off_grid"], "{f:?}");
        assert_eq!(f[0]["severity"], "info");
    }

    #[test]
    fn antenne_declaree_differente() {
        let suite = json!({ "types": { "1005": {"n": 6}, "1033": {"n": 1}, "1077": {"n": 60} } });
        let decl = json!({ "antenna": { "igs_type": "TWIVC6050", "radome": "NONE" } });
        let codes = |rcv: Value| -> Vec<String> {
            advice_findings(Some(&rcv), Some(&decl), &suite, &json!([]), &[])
                .iter()
                .filter_map(|x| x["code"].as_str().map(String::from))
                .collect()
        };
        assert!(codes(json!({ "antenna": "TWIVC6050       NONE" })).is_empty());
        assert_eq!(
            codes(json!({ "antenna": "HXCCGX601A      HXCS" })),
            vec!["antenna_mismatch"]
        );
        // 1033 générique : pas de désaccord, le déclaré est retenu (constat antenna_generic).
        assert_eq!(
            codes(json!({ "antenna": "ADVNULLANTENNA" })),
            vec!["antenna_generic"]
        );
    }
}

#[cfg(test)]
mod token_transaction_tests {
    use super::*;

    #[tokio::test]
    #[ignore = "requires disposable PostgreSQL via PAIRING_TEST_DATABASE_URL"]
    async fn issuance_and_audit_rollback_together() {
        let url = std::env::var("PAIRING_TEST_DATABASE_URL").expect("isolated test DB required");
        let pool = sqlx::postgres::PgPoolOptions::new()
            .max_connections(1)
            .connect(&url)
            .await
            .unwrap();
        sqlx::raw_sql("CREATE TEMP TABLE bases(mountpoint text PRIMARY KEY); INSERT INTO bases VALUES ('LOCALTEST');
          CREATE TEMP TABLE station_tokens(token_id text PRIMARY KEY, mountpoint text, secret_hash text, scopes text[], created_by bigint, expires_at timestamptz);
          CREATE TEMP TABLE moderation_log(actor bigint, action text, target text, details jsonb CHECK (target <> 'LOCALTEST'));"
        ).execute(&pool).await.unwrap();
        let mut tx = pool.begin().await.unwrap();
        assert!(
            mint_token_tx(&mut tx, "LOCALTEST", &["status:read".into()], Some(1), 0)
                .await
                .is_err()
        );
        tx.rollback().await.unwrap();
        let count: i64 = sqlx::query_scalar("SELECT count(*) FROM station_tokens")
            .fetch_one(&pool)
            .await
            .unwrap();
        assert_eq!(count, 0, "audit failure must not leave an issued token");
        sqlx::query("ALTER TABLE moderation_log DROP CONSTRAINT moderation_log_target_check")
            .execute(&pool)
            .await
            .unwrap();
        let mut tx = pool.begin().await.unwrap();
        let (token, id) = mint_token_tx(&mut tx, "LOCALTEST", &["status:read".into()], Some(1), 0)
            .await
            .unwrap();
        tx.commit().await.unwrap();
        assert!(token.starts_with(&format!("st1.{id}.")));
        let counts: (i64, i64) = sqlx::query_as(
            "SELECT (SELECT count(*) FROM station_tokens), (SELECT count(*) FROM moderation_log)",
        )
        .fetch_one(&pool)
        .await
        .unwrap();
        assert_eq!(counts, (1, 1));
        let mut tx = pool.begin().await.unwrap();
        mint_token_tx(&mut tx, "LOCALTEST", &["status:read".into()], Some(1), 0)
            .await
            .unwrap();
        // Simulate later acceptance failure: discard the entire caller transaction.
        tx.rollback().await.unwrap();
        let count: i64 = sqlx::query_scalar("SELECT count(*) FROM station_tokens")
            .fetch_one(&pool)
            .await
            .unwrap();
        assert_eq!(count, 1);
        pool.close().await;
    }
}
