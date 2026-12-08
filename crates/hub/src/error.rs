//! Erreurs de l'API HTTP, converties en réponses JSON `{"error": "..."}`.

use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use axum::Json;

#[derive(Debug, thiserror::Error)]
pub enum ApiError {
    #[error("authentification requise")]
    Unauthorized,
    #[error("droits insuffisants")]
    Forbidden,
    #[error("introuvable")]
    NotFound,
    #[error("{0}")]
    BadRequest(String),
    #[error("{0}")]
    Conflict(String),
    #[error("caster injoignable : {0}")]
    Caster(String),
    #[error("quota de requêtes atteint : réessayer dans {0} s")]
    TooMany(u64),
    #[error("erreur interne")]
    Internal(#[from] anyhow::Error),
    /// Double authentification (jalon 9) : code stable (`totp_required`,
    /// `mfa_enrolment_required`) et message lisible.
    #[error("{1}")]
    Mfa(&'static str, String),
    /// Fonction fermée par la configuration du hub (p. ex. `HUB_RECEIVER_FIRMWARE=off`).
    #[error("{0}")]
    Disabled(String),
}

impl From<sqlx::Error> for ApiError {
    fn from(e: sqlx::Error) -> Self {
        match e {
            sqlx::Error::RowNotFound => ApiError::NotFound,
            sqlx::Error::Database(ref d) if d.code().as_deref() == Some("23505") => {
                ApiError::Conflict("existe déjà".into())
            }
            sqlx::Error::Database(ref d) if d.code().as_deref() == Some("23503") => {
                ApiError::BadRequest("référence inconnue (banc, base ou compte inexistant)".into())
            }
            other => ApiError::Internal(other.into()),
        }
    }
}

impl IntoResponse for ApiError {
    fn into_response(self) -> Response {
        let status = match &self {
            ApiError::Unauthorized => StatusCode::UNAUTHORIZED,
            ApiError::Forbidden => StatusCode::FORBIDDEN,
            ApiError::NotFound => StatusCode::NOT_FOUND,
            ApiError::BadRequest(_) => StatusCode::BAD_REQUEST,
            ApiError::Conflict(_) => StatusCode::CONFLICT,
            ApiError::Caster(_) => StatusCode::BAD_GATEWAY,
            ApiError::TooMany(_) => StatusCode::TOO_MANY_REQUESTS,
            ApiError::Internal(e) => {
                tracing::error!("erreur interne : {e:#}");
                StatusCode::INTERNAL_SERVER_ERROR
            }
            ApiError::Mfa(code, _) if *code == "totp_required" => StatusCode::UNAUTHORIZED,
            ApiError::Mfa(..) => StatusCode::FORBIDDEN,
            ApiError::Disabled(_) => StatusCode::FORBIDDEN,
        };
        // Format commun du document 5 : `error` (lisible, inchangé pour l'interface) et les
        // champs stables `code`, `retryable`, `retry_after_s`, `request_id`.
        let (code, retryable, retry) = match &self {
            ApiError::Unauthorized => ("unauthorized", false, None),
            ApiError::Forbidden => ("forbidden", false, None),
            ApiError::NotFound => ("not_found", false, None),
            ApiError::BadRequest(_) => ("bad_request", false, None),
            ApiError::Conflict(_) => ("conflict", false, None),
            ApiError::Caster(_) => ("caster_unavailable", true, Some(10)),
            ApiError::TooMany(s) => ("quota_exceeded", true, Some(*s as i64)),
            ApiError::Internal(_) => ("internal", true, Some(5)),
            ApiError::Mfa(code, _) => (*code, false, None),
            ApiError::Disabled(_) => ("feature_disabled", false, None),
        };
        let rid = crate::auth::random_token(26);
        let mut r = (
            status,
            Json(serde_json::json!({
                "error": self.to_string(), "code": code, "retryable": retryable,
                "retry_after_s": retry, "request_id": rid,
            })),
        )
            .into_response();
        let h = r.headers_mut();
        h.insert(
            "cache-control",
            axum::http::HeaderValue::from_static("no-store"),
        );
        if let Ok(v) = axum::http::HeaderValue::from_str(&rid) {
            h.insert("x-request-id", v);
        }
        if let Some(s) = retry {
            h.insert("retry-after", axum::http::HeaderValue::from(s as u64));
        }
        r
    }
}

pub type ApiResult<T> = Result<T, ApiError>;

/// Corps JSON dont les erreurs de lecture sont rendues en `{"error": "..."}` (400).
pub struct Body<T>(pub T);

impl<S, T> axum::extract::FromRequest<S> for Body<T>
where
    axum::Json<T>:
        axum::extract::FromRequest<S, Rejection = axum::extract::rejection::JsonRejection>,
    S: Send + Sync,
{
    type Rejection = ApiError;

    async fn from_request(req: axum::extract::Request, state: &S) -> Result<Self, Self::Rejection> {
        match axum::Json::<T>::from_request(req, state).await {
            Ok(axum::Json(v)) => Ok(Body(v)),
            Err(e) => Err(ApiError::BadRequest(format!(
                "corps de requête invalide : {}",
                e.body_text()
            ))),
        }
    }
}
