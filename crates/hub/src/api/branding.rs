//! Sous-titre affiché à côté de « Hub de RTK Community » (en-tête et page de connexion).
//!
//! Réglé par l'administrateur dans Système ; lu sans connexion, puisque la page de connexion
//! l'affiche. Gardé dans `settings` sous la clé `hub:tagline`.

use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult};
use crate::state::AppState;
use axum::extract::State;
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

/// Sous-titre par défaut.
pub const DEFAULT_TAGLINE: &str = "le serveur Ntrip de Centipède RTK";
const KEY: &str = "hub:tagline";
const MAX_CHARS: usize = 80;

pub(crate) async fn tagline(st: &AppState) -> ApiResult<String> {
    let v: Option<Value> = sqlx::query_scalar("SELECT value FROM settings WHERE key = $1")
        .bind(KEY)
        .fetch_optional(&st.pool)
        .await?;
    Ok(v.as_ref()
        .and_then(Value::as_str)
        .map(str::trim)
        .filter(|t| !t.is_empty())
        .unwrap_or(DEFAULT_TAGLINE)
        .to_string())
}

/// `GET /api/branding` (public).
pub async fn get(State(st): State<AppState>) -> ApiResult<Json<Value>> {
    Ok(Json(
        json!({ "tagline": tagline(&st).await?, "default": DEFAULT_TAGLINE }),
    ))
}

#[derive(Deserialize)]
pub struct Put {
    tagline: String,
}

/// `PUT /api/branding` (administrateur). Vide : retour au sous-titre par défaut.
pub async fn put(
    State(st): State<AppState>,
    u: AuthUser,
    Json(b): Json<Put>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let t: String = b
        .tagline
        .chars()
        .filter(|c| !c.is_control())
        .collect::<String>()
        .trim()
        .to_string();
    if t.chars().count() > MAX_CHARS {
        return Err(ApiError::BadRequest(format!(
            "sous-titre trop long ({MAX_CHARS} caractères au plus)"
        )));
    }
    if t.is_empty() {
        sqlx::query("DELETE FROM settings WHERE key = $1")
            .bind(KEY)
            .execute(&st.pool)
            .await?;
    } else {
        sqlx::query(
            "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())
             ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
        )
        .bind(KEY)
        .bind(json!(t))
        .execute(&st.pool)
        .await?;
    }
    get(State(st)).await
}
