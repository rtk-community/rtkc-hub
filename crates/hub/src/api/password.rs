//! Mot de passe oublié (demande du propriétaire, 12/11/2026). Un mot de passe est gardé en
//! empreinte argon2 : on ne le retrouve pas, on le **remplace**. Deux voies :
//!
//! 1. **Sur la machine** (preuve qu'on la possède) : `docker compose exec backoffice hubctl
//!    reset-password <compte>` (voir `bin/hubctl.rs`), toujours possible ;
//! 2. **Par courriel**, seulement si le SMTP est réglé : lien à usage unique, valable 30 min,
//!    envoyé à l'adresse déjà enregistrée sur le compte ; réponse identique que le compte existe
//!    ou non ; demandes limitées par adresse et par compte ; seule l'empreinte SHA-256 du jeton
//!    est gardée. Le nouveau mot de passe déconnecte toutes les sessions du compte.

use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::State;
use axum::http::HeaderMap;
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

/// Durée de validité d'un lien.
pub const RESET_TTL_MIN: i64 = 30;

/// Réponse unique de la demande (compte connu ou non, adresse connue ou non).
pub const FORGOT_MESSAGE: &str = "Si ce compte existe et a une adresse de courriel, un lien valable 30 minutes vient d'y être envoyé.";

/// Empreinte gardée en base d'un jeton de réinitialisation.
pub fn token_hash(token: &str) -> String {
    ring::digest::digest(&ring::digest::SHA256, token.trim().as_bytes())
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

fn smtp(st: &AppState) -> bool {
    st.cfg.smtp_url.is_some() && st.cfg.smtp_from.is_some()
}

/// `GET /api/v1/auth/forgot` : voies offertes (la page de connexion explique la voie locale,
/// et le courriel seulement s'il est réglé).
pub async fn options(State(st): State<AppState>) -> Json<Value> {
    Json(json!({
        "email": smtp(&st) && !st.cfg.auth_off,
        "local": "docker compose exec backoffice hubctl reset-password <compte>",
    }))
}

#[derive(Deserialize)]
pub struct Forgot {
    /// Identifiant ou adresse de courriel du compte.
    login: String,
}

/// Adresse du hub pour le lien : `HUB_PUBLIC_URL`, sinon l'en-tête `Host` s'il est un nom
/// déclaré, un nom local ou une adresse privée (jamais une adresse publique choisie par celui
/// qui fait la demande).
fn link_base(st: &AppState, ext: &axum::http::Extensions, headers: &HeaderMap) -> Option<String> {
    if let Some(u) = st.cfg.public_url.as_deref() {
        return Some(u.trim_end_matches('/').to_string());
    }
    let host = headers.get("host").and_then(|v| v.to_str().ok())?;
    let name = crate::garde::host_name(host);
    let ok = match name.parse::<std::net::IpAddr>() {
        Ok(ip) => crate::auth::is_private_ip(ip),
        Err(_) => crate::garde::host_allowed(host, &st.cfg.allowed_hosts),
    };
    if !ok {
        return None;
    }
    let tls = ext.get::<super::station::Transport>() == Some(&super::station::Transport::Tls);
    Some(format!("{}://{host}", if tls { "https" } else { "http" }))
}

/// `POST /api/v1/auth/forgot` `{login}` : envoie un lien si le compte existe, a une adresse et
/// que le SMTP est réglé. Toujours la même réponse.
pub async fn forgot(
    State(st): State<AppState>,
    ext: axum::http::Extensions,
    headers: HeaderMap,
    Body(b): Body<Forgot>,
) -> ApiResult<Json<Value>> {
    let ip = crate::clientip::client_ip(&ext, &headers)
        .map(|ip| ip.to_string())
        .unwrap_or_else(|| "inconnue".into());
    let now = std::time::Instant::now();
    let r = crate::securite::resets();
    let kip = format!("forgot-ip:{ip}");
    if let Some(wait) = r.locked(&kip, now) {
        return Err(ApiError::TooMany(wait));
    }
    r.fail(&kip, now);
    let reply = Json(json!({ "ok": true, "message": FORGOT_MESSAGE }));
    if !smtp(&st) || st.cfg.auth_off {
        return Ok(reply);
    }
    let login = b.login.trim().to_lowercase();
    if login.is_empty() || login.len() > 254 {
        return Ok(reply);
    }
    // Par compte : silencieux (une réponse différente dirait que le compte existe).
    let kacc = format!("forgot-compte:{login}");
    if r.locked(&kacc, now).is_some() || r.fail(&kacc, now).is_some() {
        return Ok(reply);
    }
    let row: Option<(i64, String, Option<String>)> = sqlx::query_as(
        "SELECT id, username, email FROM users
          WHERE kind = 'human' AND NOT disabled AND (lower(username) = $1 OR lower(email) = $1)
          ORDER BY id LIMIT 1",
    )
    .bind(&login)
    .fetch_optional(&st.pool)
    .await?;
    let Some((id, username, Some(email))) =
        row.filter(|r| r.2.as_deref().is_some_and(|e| e.contains('@')))
    else {
        return Ok(reply);
    };
    let Some(base) = link_base(&st, &ext, &headers) else {
        tracing::warn!(
            "mot de passe oublié : adresse du hub inconnue (HUB_PUBLIC_URL), lien non envoyé"
        );
        return Ok(reply);
    };
    let token = crate::auth::random_token(40);
    sqlx::query(
        "INSERT INTO password_resets (user_id, token_hash, expires_at)
         VALUES ($1, $2, now() + make_interval(mins => $3))",
    )
    .bind(id)
    .bind(token_hash(&token))
    .bind(RESET_TTL_MIN as i32)
    .execute(&st.pool)
    .await?;
    let body = format!(
        "Bonjour,\n\nUne réinitialisation du mot de passe du compte « {username} » du Hub de RTK Community a été demandée depuis l'adresse {ip}.\n\n\
Pour choisir un nouveau mot de passe, ouvrez ce lien dans les {RESET_TTL_MIN} minutes (il ne sert qu'une fois) :\n{base}/#reinitialiser={token}\n\n\
Toutes les sessions ouvertes du compte seront alors déconnectées.\n\n\
Si vous n'avez rien demandé, ignorez ce message : votre mot de passe actuel reste valable. Plusieurs messages non demandés : quelqu'un essaie peut-être d'entrer, prévenez l'administrateur.\n"
    );
    match crate::alerts::send_mail(
        &st.cfg,
        &email,
        "Hub de RTK Community : mot de passe oublié",
        &body,
    )
    .await
    {
        Ok(_) => tracing::info!("mot de passe oublié : lien envoyé pour le compte {username}"),
        Err(e) => tracing::warn!("mot de passe oublié : courriel non envoyé ({e:#})"),
    }
    Ok(reply)
}

#[derive(Deserialize)]
pub struct Reset {
    token: String,
    password: String,
}

/// `POST /api/v1/auth/reset` `{token, password}` : lien valable, non utilisé, non expiré →
/// nouveau mot de passe, toutes les sessions du compte déconnectées, lien consommé.
pub async fn reset(
    State(st): State<AppState>,
    ext: axum::http::Extensions,
    headers: HeaderMap,
    Body(b): Body<Reset>,
) -> ApiResult<Json<Value>> {
    let ip = crate::clientip::client_ip(&ext, &headers)
        .map(|ip| ip.to_string())
        .unwrap_or_else(|| "inconnue".into());
    let now = std::time::Instant::now();
    let kip = format!("reset-ip:{ip}");
    let r = crate::securite::resets();
    if let Some(wait) = r.locked(&kip, now) {
        return Err(ApiError::TooMany(wait));
    }
    if b.password.len() < 10 {
        return Err(ApiError::BadRequest("10 caractères minimum".into()));
    }
    let invalid = || ApiError::BadRequest("lien invalide, expiré ou déjà utilisé".into());
    let used: Option<(i64, String)> = sqlx::query_as(
        "UPDATE password_resets p SET used_at = now() FROM users u
          WHERE p.token_hash = $1 AND p.used_at IS NULL AND p.expires_at > now()
            AND u.id = p.user_id AND NOT u.disabled
         RETURNING p.user_id, u.username",
    )
    .bind(token_hash(&b.token))
    .fetch_optional(&st.pool)
    .await?;
    let Some((id, username)) = used else {
        r.fail(&kip, now);
        return Err(invalid());
    };
    // Les autres liens encore ouverts du compte ne servent plus.
    sqlx::query(
        "UPDATE password_resets SET used_at = now() WHERE user_id = $1 AND used_at IS NULL",
    )
    .bind(id)
    .execute(&st.pool)
    .await?;
    super::core::set_password(&st, id, &b.password).await?;
    crate::securite::logins().success(&format!("compte:{}", username.to_lowercase()));
    tracing::warn!("compte {username} : mot de passe réinitialisé par courriel depuis {ip}, sessions déconnectées");
    crate::securite::alerte(
        &st.pool,
        &st.cfg,
        &format!("reinitialisation:{id}:{}", horodate::Horodate::now().timestamp()),
        crate::alerts::Level::Warning,
        &format!(
            "Mot de passe du compte « {username} » réinitialisé par le lien envoyé par courriel, depuis {ip} ; toutes ses sessions sont déconnectées. \
Cause probable : mot de passe oublié. Que faire : si personne ne l'a demandé, la boîte aux lettres du compte est peut-être compromise ; réinitialisez sur la machine (hubctl reset-password) et changez le mot de passe du courriel."
        ),
    )
    .await;
    Ok(Json(json!({ "ok": true, "username": username })))
}

#[cfg(test)]
mod tests {
    #[test]
    fn empreinte_du_jeton() {
        let h = super::token_hash("abc");
        assert_eq!(h.len(), 64);
        assert_eq!(h, super::token_hash(" abc "));
        assert_ne!(h, super::token_hash("abd"));
    }
}
