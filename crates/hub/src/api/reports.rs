//! Rapports d'erreur (document 15) : réception depuis les stations, les rovers et les applications,
//! consultation et export pour correction par l'équipe.
//!
//!   POST  /api/v1/reports                      un rapport (jeton de station, d'appareil, ou anonyme)
//!   GET   /api/v1/reports                      groupes de rapports (opérateur)
//!   PATCH /api/v1/reports/{fingerprint}        suivi : acknowledged, fixed, ignored, open (opérateur)
//!   GET   /api/v1/reports/export               lot JSON expurgé à transmettre pour correction (opérateur)

use super::rover_devices::device_from_parts;
use super::station::{request_id, utc, Station, StationError, API_VERSION};
use crate::auth::{AuthUser, Role};
use crate::reports::{record, scrub, scrub_context, Report, MAX_CONTEXT_BYTES, MAX_MESSAGE};
use crate::state::AppState;
use axum::extract::{FromRequestParts, Path, Request, State};
use axum::http::{HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::time::Instant;

type RResult = Result<Response, StationError>;

/// Rapports anonymes : 10 par heure et par adresse.
pub const ANON_PER_HOUR: f64 = 10.0;
/// Rapports authentifiés (station ou appareil) : 120 par heure et par émetteur.
pub const AUTH_PER_HOUR: f64 = 120.0;

fn reply(status: StatusCode, v: Value) -> Response {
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

fn bad(code: &'static str, msg: impl Into<String>) -> StationError {
    StationError::new(StatusCode::UNPROCESSABLE_ENTITY, code, msg)
}

fn limiter() -> &'static super::rover_devices::Limiter {
    static L: std::sync::OnceLock<super::rover_devices::Limiter> = std::sync::OnceLock::new();
    L.get_or_init(super::rover_devices::Limiter::new)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ReportBody {
    #[serde(default)]
    report_id: Option<uuid::Uuid>,
    software: String,
    #[serde(default)]
    version: String,
    #[serde(default)]
    platform: String,
    level: String,
    #[serde(default)]
    code: String,
    message: String,
    #[serde(default)]
    context: Option<Value>,
    #[serde(default)]
    occurred_at_utc: Option<String>,
    /// `app` pour une application qui n'est ni une station ni un rover (anonyme seulement).
    #[serde(default)]
    origin: Option<String>,
}

fn short(s: &str, n: usize) -> String {
    scrub(&s.chars().take(n).collect::<String>())
}

fn ip_tag(parts: &axum::http::request::Parts) -> String {
    let ip = crate::clientip::client_ip(&parts.extensions, &parts.headers)
        .map(|ip| ip.to_string())
        .unwrap_or_else(|| "inconnue".into());
    // Jamais l'adresse elle-même : une empreinte courte, assez pour regrouper.
    let d = ring::digest::digest(&ring::digest::SHA256, ip.as_bytes());
    format!(
        "anon:{}",
        d.as_ref()[..6]
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect::<String>()
    )
}

pub async fn post(State(st): State<AppState>, req: Request) -> RResult {
    let (mut parts, body) = req.into_parts();
    let auth = parts
        .headers
        .get(axum::http::header::AUTHORIZATION)
        .and_then(|v| v.to_str().ok())
        .unwrap_or("")
        .to_string();
    let tok = auth
        .strip_prefix("Bearer ")
        .unwrap_or("")
        .trim()
        .to_string();
    let (origin, reporter, per_hour): (&'static str, String, f64) = if tok.starts_with("st1.") {
        let s = Station::from_request_parts(&mut parts, &st).await?;
        ("station", s.mountpoint, AUTH_PER_HOUR)
    } else if tok.starts_with("rv1.") {
        let d = device_from_parts(&parts, &st).await?.ok_or_else(|| {
            StationError::new(StatusCode::UNAUTHORIZED, "token_missing", "jeton absent")
        })?;
        ("rover", format!("device:{}", d.id), AUTH_PER_HOUR)
    } else if !auth.is_empty() {
        return Err(StationError::new(
            StatusCode::UNAUTHORIZED,
            "token_format",
            "jeton de station (st1) ou d'appareil (rv1) attendu, ou aucun en-tête",
        ));
    } else {
        ("anonymous", ip_tag(&parts), ANON_PER_HOUR)
    };
    let ok = limiter().check_per_hour(&format!("rep:{reporter}"), per_hour, Instant::now());
    if let Err(wait) = ok {
        return Err(StationError::new(
            StatusCode::TOO_MANY_REQUESTS,
            "quota_exceeded",
            format!("{per_hour} rapports par heure au plus"),
        )
        .retry(wait));
    }
    let bytes = axum::body::to_bytes(body, 32 * 1024).await.map_err(|_| {
        StationError::new(
            StatusCode::PAYLOAD_TOO_LARGE,
            "too_large",
            "rapport de 32 Kio au plus",
        )
    })?;
    let b: ReportBody = serde_json::from_slice(&bytes).map_err(|e| {
        StationError::new(
            StatusCode::BAD_REQUEST,
            "invalid_body",
            format!("rapport invalide : {e}"),
        )
    })?;
    let level: &'static str = match b.level.as_str() {
        "error" => "error",
        "warning" => "warning",
        _ => return Err(bad("invalid_level", "level : error ou warning")),
    };
    if b.software.trim().is_empty() || b.message.trim().is_empty() {
        return Err(bad("invalid_body", "software et message obligatoires"));
    }
    let origin: &'static str = match (origin, b.origin.as_deref()) {
        ("anonymous", Some("rover")) => "rover",
        ("anonymous", _) => "app",
        (o, _) => o,
    };
    let ctx = b.context.unwrap_or(Value::Object(Default::default()));
    if ctx.to_string().len() > MAX_CONTEXT_BYTES {
        return Err(bad(
            "context_too_large",
            format!("contexte de {MAX_CONTEXT_BYTES} octets au plus"),
        ));
    }
    let mut context = scrub_context(&ctx, 0);
    if let (Some(t), Value::Object(o)) = (b.occurred_at_utc.as_deref(), &mut context) {
        if Horodate::parse_from_rfc3339(t).is_ok() {
            o.insert("occurred_at_utc".into(), json!(t));
        }
    }
    let r = Report {
        origin,
        reporter,
        software: short(&b.software, 64),
        version: short(&b.version, 64),
        platform: short(&b.platform, 64),
        level,
        code: short(&b.code, 128),
        message: short(&b.message, MAX_MESSAGE),
        context,
        report_id: b.report_id,
    };
    let fp = record(&st.pool, &r).await?;
    Ok(reply(
        StatusCode::ACCEPTED,
        json!({ "accepted": true, "fingerprint": fp }),
    ))
}

#[derive(Deserialize)]
pub struct ListQuery {
    #[serde(default)]
    status: Option<String>,
    #[serde(default)]
    origin: Option<String>,
    #[serde(default = "default_since")]
    since_h: i64,
}

fn default_since() -> i64 {
    168
}

async fn groups(st: &AppState, q: &ListQuery, samples: i64) -> Result<Vec<Value>, StationError> {
    let rows = sqlx::query(
        "SELECT r.fingerprint, min(r.origin) AS origin, min(r.software) AS software, min(r.code) AS code,
                max(r.level) AS level, sum(r.count)::bigint AS total, count(DISTINCT r.reporter) AS reporters,
                min(r.first_at) AS first_at, max(r.last_at) AS last_at,
                array_agg(DISTINCT r.version) AS versions,
                COALESCE(s.status, 'open') AS status, COALESCE(s.note, '') AS note,
                (array_agg(r.message ORDER BY r.last_at DESC))[1] AS message,
                (array_agg(r.context ORDER BY r.last_at DESC))[1:$4] AS contexts,
                (array_agg(DISTINCT r.reporter))[1:20] AS reporter_list
           FROM error_reports r LEFT JOIN error_report_status s ON s.fingerprint = r.fingerprint
          WHERE r.last_at > now() - make_interval(hours => $1::int)
            AND ($2::text IS NULL OR r.origin = $2)
          GROUP BY r.fingerprint, s.status, s.note
         HAVING ($3::text IS NULL OR COALESCE(s.status, 'open') = $3)
          ORDER BY max(r.level) ASC, sum(r.count) DESC
          LIMIT 500",
    )
    .bind(q.since_h.clamp(1, 24 * 90) as i32)
    .bind(&q.origin)
    .bind(&q.status)
    .bind(samples as i32)
    .fetch_all(&st.pool)
    .await?;
    Ok(rows
        .iter()
        .map(|r| {
            json!({
                "fingerprint": r.get::<String, _>("fingerprint"),
                "origin": r.get::<String, _>("origin"), "software": r.get::<String, _>("software"),
                "code": r.get::<String, _>("code"), "level": r.get::<String, _>("level"),
                "count": r.get::<i64, _>("total"), "reporters": r.get::<i64, _>("reporters"),
                "reporter_list": r.get::<Vec<String>, _>("reporter_list"),
                "versions": r.get::<Vec<String>, _>("versions"),
                "first_at_utc": utc(r.get("first_at")), "last_at_utc": utc(r.get("last_at")),
                "status": r.get::<String, _>("status"), "note": r.get::<String, _>("note"),
                "message": r.get::<String, _>("message"),
                "contexts": r.get::<Option<Vec<Value>>, _>("contexts").unwrap_or_default(),
            })
        })
        .collect())
}

pub async fn list(State(st): State<AppState>, u: AuthUser, SQ(q): SQ<ListQuery>) -> RResult {
    u.require(Role::Operator).map_err(|_| {
        StationError::new(StatusCode::FORBIDDEN, "forbidden", "réservé aux opérateurs")
    })?;
    let g = groups(&st, &q, 3).await?;
    Ok(reply(
        StatusCode::OK,
        json!({ "since_h": q.since_h, "groups": g }),
    ))
}

/// Lot à transmettre pour correction : groupes, échantillons expurgés, versions du hub.
pub async fn export(State(st): State<AppState>, u: AuthUser, SQ(q): SQ<ListQuery>) -> RResult {
    u.require(Role::Operator).map_err(|_| {
        StationError::new(StatusCode::FORBIDDEN, "forbidden", "réservé aux opérateurs")
    })?;
    let mut g = groups(&st, &q, 5).await?;
    // Les identifiants d'appareils ne sortent pas du hub : empreinte courte seulement.
    for x in g.iter_mut() {
        if let Some(Value::Array(l)) = x.get_mut("reporter_list") {
            for v in l.iter_mut() {
                if let Some(s) = v.as_str() {
                    if let Some(id) = s.strip_prefix("device:") {
                        let d = ring::digest::digest(&ring::digest::SHA256, id.as_bytes());
                        *v = json!(format!(
                            "device:{}",
                            d.as_ref()[..4]
                                .iter()
                                .map(|b| format!("{b:02x}"))
                                .collect::<String>()
                        ));
                    }
                }
            }
        }
    }
    let instance: Option<String> = sqlx::query_scalar("SELECT instance_id::text FROM hub_instance")
        .fetch_optional(&st.pool)
        .await?;
    Ok(reply(
        StatusCode::OK,
        json!({
            "kind": "rtkc-hub-error-reports", "format": 1,
            "generated_at_utc": utc(Horodate::now()), "hub_version": env!("CARGO_PKG_VERSION"),
            "hub_instance_id": instance, "since_h": q.since_h,
            "note": "textes expurgés (jetons, mots de passe, phrases NMEA, adresses publiques) ; aucun identifiant d'appareil en clair",
            "groups": g,
        }),
    ))
}

#[derive(Deserialize)]
pub struct StatusBody {
    status: String,
    #[serde(default)]
    note: String,
}

pub async fn set_status(
    State(st): State<AppState>,
    u: AuthUser,
    Path(fp): Path<String>,
    body: axum::body::Bytes,
) -> RResult {
    u.require(Role::Operator).map_err(|_| {
        StationError::new(StatusCode::FORBIDDEN, "forbidden", "réservé aux opérateurs")
    })?;
    let b: StatusBody = serde_json::from_slice(&body).map_err(|_| {
        StationError::new(
            StatusCode::BAD_REQUEST,
            "invalid_body",
            "{\"status\", \"note\"} attendus",
        )
    })?;
    if !matches!(
        b.status.as_str(),
        "open" | "acknowledged" | "fixed" | "ignored"
    ) {
        return Err(bad(
            "invalid_status",
            "open, acknowledged, fixed ou ignored",
        ));
    }
    let n = sqlx::query(
        "INSERT INTO error_report_status (fingerprint, status, note, updated_by)
         SELECT $1, $2, $3, $4 WHERE EXISTS (SELECT 1 FROM error_reports WHERE fingerprint = $1)
         ON CONFLICT (fingerprint) DO UPDATE SET status = EXCLUDED.status, note = EXCLUDED.note,
           updated_by = EXCLUDED.updated_by, updated_at = now()",
    )
    .bind(&fp)
    .bind(&b.status)
    .bind(scrub(&b.note.chars().take(500).collect::<String>()))
    .bind(u.id)
    .execute(&st.pool)
    .await?
    .rows_affected();
    if n == 0 {
        return Err(StationError::new(
            StatusCode::NOT_FOUND,
            "report_unknown",
            "empreinte inconnue",
        ));
    }
    Ok(reply(
        StatusCode::OK,
        json!({ "fingerprint": fp, "status": b.status }),
    ))
}

/// Paramètres de requête au format d'erreur du document 5.
pub struct SQ<T>(pub T);

impl<T: serde::de::DeserializeOwned + Send> FromRequestParts<AppState> for SQ<T> {
    type Rejection = StationError;

    async fn from_request_parts(
        parts: &mut axum::http::request::Parts,
        st: &AppState,
    ) -> Result<Self, Self::Rejection> {
        super::station::SQuery::<T>::from_request_parts(parts, st)
            .await
            .map(|super::station::SQuery(v)| SQ(v))
    }
}
