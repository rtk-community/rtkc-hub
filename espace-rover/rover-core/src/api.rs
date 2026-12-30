//! API locale du rover (`docs/api-developpeurs/PLAN.md`, « API locale du rover ») :
//!
//! - `GET /api/v1/position` : solution, état des corrections, `stale_after_s` ;
//! - `GET /api/v1/status` : liaison, corrections, sorties NMEA ;
//! - `GET /api/v1/stream` : WebSocket, un message JSON (même corps que `/position`) à chaque
//!   position, et au moins toutes les 2 s.
//!
//! Mêmes conventions que le hub : erreurs `{error, code, retryable, retry_after_s, request_id}`,
//! en-têtes `x-request-id`, `api-version`, `cache-control: no-store`.
//!
//! Une position de rover est une donnée personnelle : l'API écoute sur `127.0.0.1` par défaut, et
//! refuse les requêtes dont l'en-tête `Host` est un nom autre que `localhost` (rebond DNS) ou dont
//! l'`Origin` est un site tiers (une page web ouverte dans le navigateur ne lit pas la position).

use std::net::IpAddr;
use std::sync::Arc;
use std::time::Duration;

use axum::extract::ws::{Message, WebSocket, WebSocketUpgrade};
use axum::extract::{Request, State};
use axum::http::{header, HeaderMap, HeaderValue, StatusCode};
use axum::middleware::{self, Next};
use axum::response::{IntoResponse, Response};
use axum::routing::get;
use axum::Router;
use serde_json::{json, Value};

use crate::state::Shared;

pub const API_VERSION: &str = "1";
const WS_HEARTBEAT: Duration = Duration::from_secs(2);
const WS_SEND_TIMEOUT: Duration = Duration::from_secs(5);

#[derive(Clone)]
struct App {
    shared: Arc<Shared>,
    allowed_origins: Arc<Vec<String>>,
}

pub fn router(shared: Arc<Shared>, allowed_origins: Vec<String>) -> Router {
    let app = App {
        shared,
        allowed_origins: Arc::new(allowed_origins),
    };
    Router::new()
        .route("/api/v1/position", get(position))
        .route("/api/v1/status", get(status))
        .route("/api/v1/stream", get(stream))
        .fallback(not_found)
        .method_not_allowed_fallback(method_not_allowed)
        .layer(middleware::from_fn_with_state(app.clone(), guard))
        .with_state(app)
}

fn request_id() -> String {
    use rand::distr::Alphanumeric;
    use rand::RngExt;
    rand::rng()
        .sample_iter(&Alphanumeric)
        .take(26)
        .map(char::from)
        .collect()
}

fn headers(rid: &str) -> HeaderMap {
    let mut h = HeaderMap::new();
    h.insert(
        header::CONTENT_TYPE,
        HeaderValue::from_static("application/json"),
    );
    h.insert("api-version", HeaderValue::from_static(API_VERSION));
    h.insert(header::CACHE_CONTROL, HeaderValue::from_static("no-store"));
    if let Ok(v) = HeaderValue::from_str(rid) {
        h.insert("x-request-id", v);
    }
    h
}

fn reply(v: Value) -> Response {
    let rid = request_id();
    (StatusCode::OK, headers(&rid), v.to_string()).into_response()
}

/// Erreur au format du hub.
#[derive(Debug)]
pub struct ApiError {
    status: StatusCode,
    code: &'static str,
    message: String,
    retry_after_s: Option<u64>,
}

impl ApiError {
    pub fn new(status: StatusCode, code: &'static str, message: impl Into<String>) -> Self {
        Self {
            status,
            code,
            message: message.into(),
            retry_after_s: None,
        }
    }

    pub fn retry(mut self, s: u64) -> Self {
        self.retry_after_s = Some(s);
        self
    }
}

impl IntoResponse for ApiError {
    fn into_response(self) -> Response {
        let rid = request_id();
        let mut h = headers(&rid);
        if let Some(s) = self.retry_after_s {
            if let Ok(v) = HeaderValue::from_str(&s.to_string()) {
                h.insert(header::RETRY_AFTER, v);
            }
        }
        let body = json!({
            "error": self.message, "code": self.code,
            "retryable": self.retry_after_s.is_some(),
            "retry_after_s": self.retry_after_s, "request_id": rid,
        });
        (self.status, h, body.to_string()).into_response()
    }
}

async fn position(State(a): State<App>) -> Response {
    if !a.shared.has_position() {
        return ApiError::new(
            StatusCode::SERVICE_UNAVAILABLE,
            "no_position",
            "aucune position reçue du récepteur pour le moment",
        )
        .retry(1)
        .into_response();
    }
    reply(a.shared.position())
}

async fn status(State(a): State<App>) -> Response {
    reply(a.shared.status())
}

async fn stream(State(a): State<App>, ws: WebSocketUpgrade) -> Response {
    ws.on_upgrade(move |socket| push(socket, a.shared))
}

async fn push(mut socket: WebSocket, shared: Arc<Shared>) {
    let mut rx = shared.epoch.subscribe();
    loop {
        let body = shared.position().to_string();
        match tokio::time::timeout(WS_SEND_TIMEOUT, socket.send(Message::Text(body.into()))).await {
            Ok(Ok(())) => {}
            _ => return,
        }
        let heartbeat = tokio::time::sleep(WS_HEARTBEAT);
        tokio::pin!(heartbeat);
        loop {
            tokio::select! {
                r = rx.changed() => {
                    if r.is_err() {
                        return;
                    }
                    break;
                }
                _ = &mut heartbeat => break,
                m = socket.recv() => match m {
                    None | Some(Err(_)) | Some(Ok(Message::Close(_))) => return,
                    Some(Ok(_)) => {}
                },
            }
        }
    }
}

async fn not_found() -> Response {
    ApiError::new(StatusCode::NOT_FOUND, "not_found", "route inconnue").into_response()
}

async fn method_not_allowed() -> Response {
    ApiError::new(
        StatusCode::METHOD_NOT_ALLOWED,
        "method_not_allowed",
        "méthode non prise en charge",
    )
    .into_response()
}

/// Hôte sans le port : `localhost`, `127.0.0.1`, `[::1]`…
fn hostname(hostport: &str) -> &str {
    if let Some(rest) = hostport.strip_prefix('[') {
        return rest.split(']').next().unwrap_or("");
    }
    if hostport.matches(':').count() > 1 {
        return hostport; // IPv6 nue
    }
    hostport.split(':').next().unwrap_or("")
}

fn is_ip(h: &str) -> bool {
    h.parse::<IpAddr>().is_ok()
}

fn is_loopback(h: &str) -> bool {
    h.eq_ignore_ascii_case("localhost") || h.parse::<IpAddr>().is_ok_and(|ip| ip.is_loopback())
}

/// `Host` admis : une adresse IP (l'API ouverte au réseau local s'appelle par son adresse) ou
/// `localhost`. Un nom de domaine est refusé : c'est la marque d'un rebond DNS.
pub fn host_allowed(host: &str) -> bool {
    let h = hostname(host);
    is_ip(h) || h.eq_ignore_ascii_case("localhost")
}

/// `Origin` admise : l'appareil lui-même, la même origine que la requête, ou une origine listée.
pub fn origin_allowed(origin: &str, host: Option<&str>, allowed: &[String]) -> bool {
    if allowed.iter().any(|a| a.eq_ignore_ascii_case(origin)) {
        return true;
    }
    let Some(hostport) = origin
        .strip_prefix("http://")
        .or_else(|| origin.strip_prefix("https://"))
    else {
        return false;
    };
    if host.is_some_and(|h| h.eq_ignore_ascii_case(hostport)) {
        return true;
    }
    is_loopback(hostname(hostport))
}

async fn guard(State(a): State<App>, req: Request, next: Next) -> Response {
    let host = req
        .headers()
        .get(header::HOST)
        .and_then(|v| v.to_str().ok())
        .map(str::to_string);
    if let Some(h) = &host {
        if !host_allowed(h) {
            return ApiError::new(
                StatusCode::FORBIDDEN,
                "forbidden_host",
                "en-tête Host refusé : appeler l'API par son adresse IP ou par localhost",
            )
            .into_response();
        }
    }
    if let Some(o) = req.headers().get(header::ORIGIN) {
        let ok = o
            .to_str()
            .is_ok_and(|o| origin_allowed(o, host.as_deref(), &a.allowed_origins));
        if !ok {
            return ApiError::new(
                StatusCode::FORBIDDEN,
                "forbidden_origin",
                "origine web non autorisée (api.allowed_origins)",
            )
            .into_response();
        }
    }
    next.run(req).await
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn format_de_l_identifiant_de_requete() {
        let id = request_id();
        assert_eq!(id.len(), 26);
        assert!(id.bytes().all(|b| b.is_ascii_alphanumeric()));
    }

    #[test]
    fn hotes_et_origines() {
        assert!(host_allowed("127.0.0.1:8090"));
        assert!(host_allowed("localhost:8090"));
        assert!(host_allowed("[::1]:8090"));
        assert!(host_allowed("10.0.0.5:8090"));
        assert!(!host_allowed("rebond.example:8090"));
        assert!(origin_allowed(
            "http://localhost:3000",
            Some("127.0.0.1:8090"),
            &[]
        ));
        assert!(origin_allowed(
            "http://10.0.0.5:8090",
            Some("10.0.0.5:8090"),
            &[]
        ));
        assert!(!origin_allowed(
            "https://site.example",
            Some("127.0.0.1:8090"),
            &[]
        ));
        assert!(!origin_allowed(
            "http://203.0.113.9",
            Some("127.0.0.1:8090"),
            &[]
        ));
        assert!(!origin_allowed("null", Some("127.0.0.1:8090"), &[]));
        assert!(origin_allowed(
            "https://hub.example",
            Some("127.0.0.1:8090"),
            &["https://hub.example".into()]
        ));
    }
}
