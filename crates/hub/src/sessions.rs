//! Sessions du navigateur sur le hub (décision du propriétaire, 12/11/2026 : « la même chose pour
//! le hub en local, trop de sécurité tue tout ») : une session dure **jusqu'à « Se
//! déconnecter »**, comme sur la Station (choix A du 11/11).
//!
//! - Cookie `rtkc_hub_session` : `HttpOnly`, `SameSite=Strict`, `Secure` en HTTPS, `Path=/`,
//!   `Max-Age` d'un an, renouvelé à l'usage (glissant). Une session sans activité depuis un an
//!   n'est plus acceptée.
//! - En base (`user_sessions`) : empreinte SHA-256 du jeton seulement, appareil, adresse, dernière
//!   activité. Révoquée à « Se déconnecter », au changement ou à la réinitialisation du mot de
//!   passe, par « Déconnecter tous les appareils », ou une par une depuis « Mon compte ».
//! - Le jeton JWT rendu par `/auth/login` (12 h, en-tête `Authorization`) reste pour les scripts.
//!
//! Les écritures restent protégées contre les pages étrangères par `SameSite=Strict` et le contrôle
//! d'`Origin` de `api::garde_navigateur`.

use crate::auth::{AuthUser, Role};
use crate::error::ApiError;
use axum::http::HeaderMap;
use sqlx::PgPool;

pub const COOKIE: &str = "rtkc_hub_session";
/// Durée technique maximale sans activité (et `Max-Age` du cookie).
pub const MAX_IDLE_DAYS: i64 = 365;
/// La dernière activité n'est réécrite qu'au-delà de ce délai (moins d'écritures en base).
const TOUCH_AFTER_S: i64 = 300;

fn hash(token: &str) -> String {
    ring::digest::digest(&ring::digest::SHA256, token.as_bytes())
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

/// Jeton du cookie de session, s'il y en a un.
pub fn cookie_token(h: &HeaderMap) -> Option<String> {
    h.get_all(axum::http::header::COOKIE)
        .iter()
        .filter_map(|v| v.to_str().ok())
        .flat_map(|v| v.split(';'))
        .filter_map(|kv| kv.trim().split_once('='))
        .find(|(k, _)| *k == COOKIE)
        .map(|(_, v)| v.trim().to_string())
        .filter(|v| !v.is_empty() && v.len() <= 128)
}

/// En-tête `Set-Cookie` d'une session (un an, glissant).
pub fn set_cookie(token: &str, https: bool) -> String {
    format!(
        "{COOKIE}={token}; Path=/; Max-Age={}; HttpOnly; SameSite=Strict{}",
        MAX_IDLE_DAYS * 86_400,
        if https { "; Secure" } else { "" }
    )
}

/// En-tête `Set-Cookie` qui efface la session du navigateur.
pub fn clear_cookie(https: bool) -> String {
    format!(
        "{COOKIE}=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict{}",
        if https { "; Secure" } else { "" }
    )
}

/// Ouvre une session ; rend (identifiant, jeton).
pub async fn create(
    pool: &PgPool,
    user_id: i64,
    ip: &str,
    agent: &str,
) -> Result<(String, String), ApiError> {
    let id = crate::auth::random_token(16);
    let token = crate::auth::random_token(48);
    let agent: String = agent
        .chars()
        .filter(|c| !c.is_control())
        .take(200)
        .collect();
    sqlx::query(
        "INSERT INTO user_sessions (id, user_id, token_hash, ip, user_agent) VALUES ($1, $2, $3, $4, $5)",
    )
    .bind(&id)
    .bind(user_id)
    .bind(hash(&token))
    .bind(ip)
    .bind(agent)
    .execute(pool)
    .await?;
    Ok((id, token))
}

/// Utilisateur d'une session encore valable (compte actif, non révoquée, activité depuis moins
/// d'un an) ; la dernière activité est renouvelée. Rend aussi l'identifiant de la session.
pub async fn lookup(pool: &PgPool, token: &str) -> Result<(AuthUser, String), ApiError> {
    let row: Option<(String, i64, String, String, bool)> = sqlx::query_as(
        "SELECT s.id, u.id, u.username, u.role,
                s.last_seen < now() - make_interval(secs => $2) AS stale
           FROM user_sessions s JOIN users u ON u.id = s.user_id
          WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND NOT u.disabled
            AND u.kind = 'human' AND s.last_seen > now() - make_interval(days => $3)",
    )
    .bind(hash(token))
    .bind(TOUCH_AFTER_S as f64)
    .bind(MAX_IDLE_DAYS as i32)
    .fetch_optional(pool)
    .await
    .map_err(|_| ApiError::Unauthorized)?;
    let (sid, uid, name, role, stale) = row.ok_or(ApiError::Unauthorized)?;
    if stale {
        let _ = sqlx::query("UPDATE user_sessions SET last_seen = now() WHERE id = $1")
            .bind(&sid)
            .execute(pool)
            .await;
    }
    Ok((
        AuthUser {
            id: uid,
            name,
            role: Role::parse(&role).ok_or(ApiError::Unauthorized)?,
            agent: false,
        },
        sid,
    ))
}

/// Révoque une session par son jeton (« Se déconnecter »).
pub async fn revoke_token(pool: &PgPool, token: &str) -> Result<u64, ApiError> {
    Ok(sqlx::query(
        "UPDATE user_sessions SET revoked_at = now() WHERE token_hash = $1 AND revoked_at IS NULL",
    )
    .bind(hash(token))
    .execute(pool)
    .await?
    .rows_affected())
}

/// Révoque une session d'un compte par son identifiant (« Mon compte »).
pub async fn revoke_id(pool: &PgPool, user_id: i64, id: &str) -> Result<u64, ApiError> {
    Ok(sqlx::query(
        "UPDATE user_sessions SET revoked_at = now() WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL",
    )
    .bind(id)
    .bind(user_id)
    .execute(pool)
    .await?
    .rows_affected())
}

/// Révoque toutes les sessions d'un compte (mot de passe changé ou réinitialisé, « Déconnecter
/// tous les appareils »).
pub async fn revoke_all(pool: &PgPool, user_id: i64) -> Result<u64, sqlx::Error> {
    Ok(sqlx::query(
        "UPDATE user_sessions SET revoked_at = now() WHERE user_id = $1 AND revoked_at IS NULL",
    )
    .bind(user_id)
    .execute(pool)
    .await?
    .rows_affected())
}

/// Ligne d'une session ouverte : identifiant, empreinte, adresse, appareil, création, activité.
type Ligne = (
    String,
    String,
    String,
    String,
    horodate::Horodate,
    horodate::Horodate,
);

/// Sessions ouvertes d'un compte (appareil, adresse, dernière activité), la plus récente d'abord ;
/// `current_token` : jeton du cookie de ce navigateur (marqué « current »).
pub async fn list(
    pool: &PgPool,
    user_id: i64,
    current_token: Option<&str>,
) -> Result<serde_json::Value, ApiError> {
    let current = current_token.map(hash);
    let rows: Vec<Ligne> =
        sqlx::query_as(
            "SELECT id, token_hash, ip, user_agent, created_at, last_seen FROM user_sessions
              WHERE user_id = $1 AND revoked_at IS NULL AND last_seen > now() - make_interval(days => $2)
              ORDER BY last_seen DESC LIMIT 100",
        )
        .bind(user_id)
        .bind(MAX_IDLE_DAYS as i32)
        .fetch_all(pool)
        .await?;
    Ok(serde_json::Value::Array(
        rows.into_iter()
            .map(|(id, h, ip, agent, created, seen)| {
                serde_json::json!({
                    "id": id, "ip": ip, "user_agent": agent,
                    "created_at": created.to_rfc3339(), "last_seen": seen.to_rfc3339(),
                    "current": current.as_deref() == Some(h.as_str()),
                })
            })
            .collect(),
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cookie_de_session() {
        let c = set_cookie("abc", false);
        assert!(c.contains("HttpOnly") && c.contains("SameSite=Strict") && !c.contains("Secure"));
        assert!(c.contains(&format!("Max-Age={}", 365 * 86_400)));
        assert!(set_cookie("abc", true).ends_with("; Secure"));
        assert!(clear_cookie(false).contains("Max-Age=0"));
        let mut h = HeaderMap::new();
        h.insert(
            axum::http::header::COOKIE,
            "theme=dark; rtkc_session=station; rtkc_hub_session=jeton123"
                .parse()
                .unwrap(),
        );
        assert_eq!(cookie_token(&h).as_deref(), Some("jeton123"));
        assert_eq!(cookie_token(&HeaderMap::new()), None);
    }
}
