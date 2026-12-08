//! Applications de flotte (contrat des rovers, R2 et R11).
//!
//! Un opérateur émet pour un développeur un jeton d'application `ra1.<id12>.<secret32>`, rendu une
//! seule fois (empreinte argon2 gardée). Ce jeton ne sert qu'à créer, lister et révoquer **les
//! appareils de l'application** sur `/api/v1/rover/devices` ; il ne lit aucune session. Chaque
//! engin de la flotte a son propre appareil (`rv1`) : la perte d'un engin n'expose pas les autres.
//! Quota propre à l'application, compté après vérification du jeton, en plus du quota par adresse.

use super::rover_devices::{limiter, reply};
use super::station::{utc, StationError};
use crate::auth::{hash_password, random_token, verify_password, AuthUser, Role};
use crate::state::AppState;
use axum::extract::{FromRequestParts, Path, Query, State};
use axum::http::request::Parts;
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::time::Instant;

type RResult = Result<Response, StationError>;

pub fn parse_app_token(t: &str) -> Option<(&str, &str)> {
    let rest = t.strip_prefix("ra1.")?;
    let (id, secret) = rest.split_once('.')?;
    let ok = |s: &str, n: usize| s.len() == n && s.bytes().all(|b| b.is_ascii_alphanumeric());
    (ok(id, 12) && ok(secret, 32)).then_some((id, secret))
}

fn unauthorized(code: &'static str) -> StationError {
    StationError::new(StatusCode::UNAUTHORIZED, code, "jeton d'application refusé")
}

/// Qui gère des appareils : un compte du hub, ou une application (`ra1`).
pub enum Manager {
    User(AuthUser),
    App { id: String, max_devices: i64 },
}

impl FromRequestParts<AppState> for Manager {
    type Rejection = Response;

    async fn from_request_parts(parts: &mut Parts, st: &AppState) -> Result<Self, Self::Rejection> {
        if parts
            .uri
            .query()
            .is_some_and(|q| q.contains("token=") || q.contains("ra1.") || q.contains("rv1."))
        {
            return Err(unauthorized("token_in_url").into_response());
        }
        let bearer = parts
            .headers
            .get(axum::http::header::AUTHORIZATION)
            .and_then(|v| v.to_str().ok())
            .and_then(|h| h.strip_prefix("Bearer "))
            .map(str::trim);
        match bearer {
            Some(t) if t.starts_with("ra1.") => app_from_token(t, st)
                .await
                .map_err(IntoResponse::into_response),
            Some(t) if t.starts_with("rv1.") || t.starts_with("st1.") => Err(StationError::new(
                StatusCode::FORBIDDEN,
                "wrong_audience",
                "un jeton d'appareil ou de station ne gère pas d'appareils",
            )
            .into_response()),
            _ => AuthUser::from_request_parts(parts, st)
                .await
                .map(Manager::User)
                .map_err(IntoResponse::into_response),
        }
    }
}

async fn app_from_token(tok: &str, st: &AppState) -> Result<Manager, StationError> {
    let (id, secret) = parse_app_token(tok).ok_or_else(|| unauthorized("token_format"))?;
    let row = sqlx::query(
        "SELECT token_hash, quota_per_min, max_devices, revoked_at IS NOT NULL AS revoked,
                (last_used_at IS NULL OR last_used_at < now() - interval '60 seconds') AS touch
           FROM rover_apps WHERE id = $1",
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
    let quota = row.get::<i32, _>("quota_per_min") as f64;
    if let Err(wait) = limiter().check(&format!("app:{id}"), quota, Instant::now()) {
        return Err(StationError::new(
            StatusCode::TOO_MANY_REQUESTS,
            "quota_exceeded",
            format!("quota de {quota} requêtes par minute atteint pour cette application"),
        )
        .retry(wait));
    }
    if row.get::<bool, _>("touch") {
        let _ = sqlx::query("UPDATE rover_apps SET last_used_at = now() WHERE id = $1")
            .bind(id)
            .execute(&st.pool)
            .await;
    }
    Ok(Manager::App {
        id: id.to_string(),
        max_devices: row.get::<i32, _>("max_devices") as i64,
    })
}

// ---------------------------------------------------------------------------------------------
// Gestion des applications (opérateur, back-office)

#[derive(Deserialize)]
pub struct NewApp {
    name: String,
    quota_per_min: Option<i32>,
    max_devices: Option<i32>,
}

fn operator(u: &AuthUser) -> Result<(), StationError> {
    if matches!(u.role, Role::Operator | Role::Admin) {
        Ok(())
    } else {
        Err(StationError::new(
            StatusCode::FORBIDDEN,
            "forbidden",
            "réservé aux opérateurs",
        ))
    }
}

fn bad(msg: &str) -> StationError {
    StationError::new(StatusCode::BAD_REQUEST, "invalid_body", msg.to_string())
}

/// `POST /api/v1/rover-apps` : nouvelle application ; le jeton n'est rendu qu'ici.
pub async fn create(State(st): State<AppState>, u: AuthUser, body: axum::body::Bytes) -> RResult {
    operator(&u)?;
    let b: NewApp = serde_json::from_slice(&body).map_err(|_| {
        bad("JSON attendu : {\"name\": \"…\", \"quota_per_min\": 60, \"max_devices\": 500}")
    })?;
    let name: String = b
        .name
        .chars()
        .filter(|c| !c.is_control())
        .take(64)
        .collect::<String>()
        .trim()
        .to_string();
    if name.is_empty() {
        return Err(bad("nom de l'application requis (64 caractères au plus)"));
    }
    let quota = b.quota_per_min.unwrap_or(60);
    let max = b.max_devices.unwrap_or(500);
    if !(1..=600).contains(&quota) || !(1..=10_000).contains(&max) {
        return Err(bad("quota_per_min de 1 à 600, max_devices de 1 à 10 000"));
    }
    let id = random_token(12);
    let secret = random_token(32);
    let s2 = secret.clone();
    let hash = tokio::task::spawn_blocking(move || hash_password(&s2))
        .await
        .ok()
        .and_then(|r| r.ok())
        .ok_or_else(|| {
            StationError::new(StatusCode::SERVICE_UNAVAILABLE, "unavailable", "réessayer")
        })?;
    sqlx::query(
        "INSERT INTO rover_apps (id, name, created_by, token_hash, quota_per_min, max_devices)
         VALUES ($1, $2, $3, $4, $5, $6)",
    )
    .bind(&id)
    .bind(&name)
    .bind(u.id)
    .bind(&hash)
    .bind(quota)
    .bind(max)
    .execute(&st.pool)
    .await?;
    tracing::info!(user = %u.name, app = %id, "application de flotte créée");
    Ok(reply(
        StatusCode::CREATED,
        json!({ "id": id, "name": name, "token": format!("ra1.{id}.{secret}"),
                "quota_per_min": quota, "max_devices": max,
                "note": "jeton rendu une seule fois ; il ne sert qu'à gérer les appareils de l'application" }),
    ))
}

/// `GET /api/v1/rover-apps` : applications, sans secret.
pub async fn list(State(st): State<AppState>, u: AuthUser) -> RResult {
    operator(&u)?;
    let rows = sqlx::query(
        "SELECT a.id, a.name, a.quota_per_min, a.max_devices, a.created_at, a.last_used_at, a.revoked_at,
                (SELECT count(*) FROM rover_devices d WHERE d.app_id = a.id AND d.revoked_at IS NULL) AS devices
           FROM rover_apps a ORDER BY a.created_at DESC LIMIT 500",
    )
    .fetch_all(&st.pool)
    .await?;
    let items: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({
                "id": r.get::<String, _>("id"), "name": r.get::<String, _>("name"),
                "quota_per_min": r.get::<i32, _>("quota_per_min"),
                "max_devices": r.get::<i32, _>("max_devices"),
                "active_devices": r.get::<i64, _>("devices"),
                "created_at_utc": utc(r.get("created_at")),
                "last_used_at_utc": r.get::<Option<Horodate>, _>("last_used_at").map(utc),
                "revoked_at_utc": r.get::<Option<Horodate>, _>("revoked_at").map(utc),
            })
        })
        .collect();
    Ok(reply(StatusCode::OK, json!({ "apps": items })))
}

#[derive(Deserialize)]
pub struct RevokeQuery {
    #[serde(default)]
    with_devices: bool,
}

/// `DELETE /api/v1/rover-apps/{id}[?with_devices=true]` : révoque l'application, et ses appareils
/// si demandé (jeton d'application perdu ou compromis).
pub async fn revoke(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
    Query(q): Query<RevokeQuery>,
) -> RResult {
    operator(&u)?;
    let n = sqlx::query(
        "UPDATE rover_apps SET revoked_at = now() WHERE id = $1 AND revoked_at IS NULL",
    )
    .bind(&id)
    .execute(&st.pool)
    .await?
    .rows_affected();
    if n == 0 {
        return Err(StationError::new(
            StatusCode::NOT_FOUND,
            "app_unknown",
            "application inconnue ou déjà révoquée",
        ));
    }
    let mut devices = 0usize;
    if q.with_devices {
        let ids: Vec<String> = sqlx::query_scalar(
            "UPDATE rover_devices SET revoked_at = now() WHERE app_id = $1 AND revoked_at IS NULL RETURNING id",
        )
        .bind(&id)
        .fetch_all(&st.pool)
        .await?;
        for d in &ids {
            super::rover_devices::forget_device(d);
        }
        devices = ids.len();
    }
    tracing::info!(user = %u.name, app = %id, devices, "application de flotte révoquée");
    Ok(reply(
        StatusCode::OK,
        json!({ "id": id, "revoked": true, "devices_revoked": devices }),
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn format_du_jeton_d_application() {
        let ok = format!("ra1.{}.{}", "a".repeat(12), "B9".repeat(16));
        assert!(parse_app_token(&ok).is_some());
        assert!(parse_app_token(&ok.replace("ra1.", "rv1.")).is_none());
        assert!(parse_app_token("ra1.court.secret").is_none());
        assert!(parse_app_token(&format!("ra1.{}.{}", "a".repeat(12), "-".repeat(32))).is_none());
    }
}
