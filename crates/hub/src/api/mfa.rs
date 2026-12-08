//! Double authentification des comptes (jalon 9) — voir `crate::mfa`.
//!
//!   GET  /api/v1/auth/totp            état pour le compte connecté (activée, codes de secours restants, règle)
//!   POST /api/v1/auth/totp/setup      {password} → secret, adresse otpauth, QR code (activation en attente)
//!   POST /api/v1/auth/totp/enable     {code} → activée ; rend les codes de secours (une seule fois)
//!   POST /api/v1/auth/totp/disable    {password, code}
//!   POST /api/v1/auth/totp/recovery   {password, code} → nouveaux codes de secours
//!   POST /api/v1/users/{id}/totp/reset (admin, confirmation) retire la double authentification d'un compte
//!
//! Connexion : `{"username", "password", "totp"}` ; sans `totp` pour un compte qui l'a activée,
//! `401 totp_required`. Décision du propriétaire (11/11/2026, choix A) : plus aucun code demandé
//! geste par geste ; la connexion (mot de passe, et code à la connexion pour un compte qui l'a
//! activée) suffit jusqu'à la déconnexion. Avec `HUB_MFA=required`, un compte sans double
//! authentification reçoit encore `403 mfa_enrolment_required` sur les actions sensibles.

use crate::auth::{self, AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::mfa;
use crate::state::AppState;
use axum::extract::{Path, State};
use axum::http::HeaderMap;
use axum::Json;
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;

const ISSUER: &str = "Hub de RTK Community";

fn now_s() -> i64 {
    Horodate::now().timestamp()
}

/// Essais de code par minute et par compte (rafale comprise).
pub const CODE_TRIES_PER_MIN: f64 = 10.0;

/// Frein aux essais de code d'un compte : sans lui, six chiffres se devinent en quelques minutes
/// (trois codes valables sur un million, autant d'essais par seconde qu'on veut) pour qui tient
/// déjà le mot de passe ou un jeton de session volé. Rend le délai d'attente si refusé.
fn code_try_allowed(
    l: &super::rover_devices::Limiter,
    id: i64,
    now: std::time::Instant,
) -> Result<(), u64> {
    l.check(&format!("totp:{id}"), CODE_TRIES_PER_MIN, now)
}

fn code_limiter() -> &'static super::rover_devices::Limiter {
    static L: std::sync::OnceLock<super::rover_devices::Limiter> = std::sync::OnceLock::new();
    L.get_or_init(super::rover_devices::Limiter::new)
}

/// Vérifie un code (TOTP, ou code de secours) pour le compte `id` ; met à jour le dernier pas et
/// la confirmation récente. `Ok(false)` : code faux. Au-delà de [`CODE_TRIES_PER_MIN`] essais par
/// minute pour un même compte : `429`.
pub async fn check_code(st: &AppState, id: i64, code: &str) -> ApiResult<bool> {
    code_try_allowed(code_limiter(), id, std::time::Instant::now()).map_err(ApiError::TooMany)?;
    let r = sqlx::query("SELECT totp_secret, totp_last_step FROM users WHERE id = $1")
        .bind(id)
        .fetch_one(&st.pool)
        .await?;
    let Some(sealed) = r.get::<Option<String>, _>("totp_secret") else {
        return Ok(false);
    };
    let secret = mfa::open(&st.cfg.jwt_secret, &sealed)?;
    let last: i64 = r.get("totp_last_step");
    if let Some(step) = mfa::verify(&secret, code, now_s(), last) {
        // Mise à jour conditionnelle : deux requêtes simultanées avec le même code, une seule passe.
        let done = sqlx::query(
            "UPDATE users SET totp_last_step = $2, mfa_until = now() + make_interval(secs => $3)
              WHERE id = $1 AND totp_last_step < $2",
        )
        .bind(id)
        .bind(step)
        .bind(mfa::STEP_UP_S as f64)
        .execute(&st.pool)
        .await?
        .rows_affected();
        return Ok(done == 1);
    }
    // Code de secours (forme ABCDE-FGHJK).
    let norm = mfa::normalize_recovery(code);
    if norm.len() == 10 {
        let rows = sqlx::query(
            "SELECT id, code_hash FROM user_recovery_codes WHERE user_id = $1 AND used_at IS NULL",
        )
        .bind(id)
        .fetch_all(&st.pool)
        .await?;
        for row in rows {
            let h: String = row.get("code_hash");
            let n2 = norm.clone();
            let ok = tokio::task::spawn_blocking(move || auth::verify_password(&n2, &h))
                .await
                .unwrap_or(false);
            if ok {
                let done = sqlx::query(
                    "UPDATE user_recovery_codes SET used_at = now() WHERE id = $1 AND used_at IS NULL",
                )
                .bind(row.get::<i64, _>("id"))
                .execute(&st.pool)
                .await?
                .rows_affected();
                if done == 1 {
                    sqlx::query("UPDATE users SET mfa_until = now() + make_interval(secs => $2) WHERE id = $1")
                        .bind(id)
                        .bind(mfa::STEP_UP_S as f64)
                        .execute(&st.pool)
                        .await?;
                    let _ = sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, 'totp_recovery_used', $2, '{}'::jsonb)")
                        .bind(id)
                        .bind(id.to_string())
                        .execute(&st.pool)
                        .await;
                    return Ok(true);
                }
            }
        }
    }
    Ok(false)
}

/// Connexion : le compte a-t-il activé la double authentification ?
pub async fn enabled(st: &AppState, id: i64) -> ApiResult<bool> {
    Ok(
        sqlx::query_scalar::<_, bool>("SELECT totp_secret IS NOT NULL FROM users WHERE id = $1")
            .bind(id)
            .fetch_one(&st.pool)
            .await?,
    )
}

/// Garde des actions très sensibles. Plus de code redemandé à chaque geste (décision du
/// propriétaire, 11/11/2026) : la session ouverte à la connexion suffit. Reste la règle du hub
/// `HUB_MFA=required` : un compte sans double authentification ne fait pas ces actions. Mode
/// développement (`HUB_AUTH=off`) : sans objet.
pub async fn step_up(st: &AppState, u: &AuthUser, _h: &HeaderMap) -> ApiResult<()> {
    if st.cfg.auth_off || u.id == 0 || st.cfg.mfa_policy != "required" {
        return Ok(());
    }
    if !enabled(st, u.id).await? {
        return Err(ApiError::Mfa(
            "mfa_enrolment_required",
            "action sensible : activer d'abord la double authentification (Compte)".into(),
        ));
    }
    Ok(())
}

/// `GET /api/v1/auth/totp`.
pub async fn status(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    if u.id == 0 {
        return Ok(Json(
            json!({ "enabled": false, "policy": st.cfg.mfa_policy, "available": false }),
        ));
    }
    let r = sqlx::query(
        "SELECT totp_enabled_at, totp_secret IS NOT NULL AS on, mfa_until,
                (SELECT count(*) FROM user_recovery_codes c WHERE c.user_id = users.id AND c.used_at IS NULL) AS left
           FROM users WHERE id = $1",
    )
    .bind(u.id)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({
        "enabled": r.get::<bool, _>("on"),
        "enabled_at": r.get::<Option<horodate::Horodate>, _>("totp_enabled_at"),
        "recovery_left": r.get::<i64, _>("left"),
        "confirmed_until": r.get::<Option<horodate::Horodate>, _>("mfa_until"),
        "policy": st.cfg.mfa_policy, "available": true,
    })))
}

#[derive(Deserialize)]
pub struct Password {
    password: String,
}

async fn check_password(st: &AppState, id: i64, pw: &str) -> ApiResult<()> {
    let hash: String = sqlx::query_scalar("SELECT password_hash FROM users WHERE id = $1")
        .bind(id)
        .fetch_one(&st.pool)
        .await?;
    let pw = pw.to_string();
    let ok = tokio::task::spawn_blocking(move || auth::verify_password(&pw, &hash))
        .await
        .unwrap_or(false);
    if ok {
        Ok(())
    } else {
        Err(ApiError::BadRequest("mot de passe incorrect".into()))
    }
}

fn require_human(st: &AppState, u: &AuthUser) -> ApiResult<()> {
    if st.cfg.auth_off || u.id == 0 {
        return Err(ApiError::BadRequest(
            "mode développement (HUB_AUTH=off) : pas de double authentification".into(),
        ));
    }
    if u.agent {
        return Err(ApiError::Forbidden);
    }
    Ok(())
}

/// `POST /api/v1/auth/totp/setup` : nouveau secret en attente (l'actuel reste valable jusqu'à
/// l'activation du nouveau).
pub async fn setup(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<Password>,
) -> ApiResult<Json<Value>> {
    require_human(&st, &u)?;
    check_password(&st, u.id, &b.password).await?;
    let secret = mfa::new_secret()?;
    sqlx::query("UPDATE users SET totp_pending = $2 WHERE id = $1")
        .bind(u.id)
        .bind(mfa::seal(&st.cfg.jwt_secret, &secret)?)
        .execute(&st.pool)
        .await?;
    let host = st
        .cfg
        .public_url
        .as_deref()
        .map(|u| u.split("://").last().unwrap_or(u))
        .and_then(|u| u.split(['/', ':']).next())
        .filter(|h| !h.is_empty())
        .unwrap_or("hub")
        .to_string();
    let account = format!("{}@{host}", u.name);
    let uri = mfa::otpauth_uri(ISSUER, &account, &secret);
    Ok(Json(json!({
        "secret": mfa::base32(&secret), "otpauth_uri": uri, "qr_svg": mfa::qr_svg(&uri)?,
        "digits": mfa::DIGITS, "period_s": mfa::STEP_S,
    })))
}

#[derive(Deserialize)]
pub struct Code {
    code: String,
}

/// `POST /api/v1/auth/totp/enable` : le premier code de l'application confirme le secret.
pub async fn enable(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<Code>,
) -> ApiResult<Json<Value>> {
    require_human(&st, &u)?;
    let pending: Option<String> =
        sqlx::query_scalar("SELECT totp_pending FROM users WHERE id = $1")
            .bind(u.id)
            .fetch_one(&st.pool)
            .await?;
    let Some(pending) = pending else {
        return Err(ApiError::BadRequest(
            "aucune activation en cours : recommencer".into(),
        ));
    };
    let secret = mfa::open(&st.cfg.jwt_secret, &pending)?;
    let Some(step) = mfa::verify(&secret, &b.code, now_s(), 0) else {
        return Err(ApiError::BadRequest(
            "code incorrect : vérifier l'heure du téléphone et recommencer".into(),
        ));
    };
    let codes = mfa::recovery_codes();
    let mut hashes = Vec::new();
    for c in &codes {
        let n = mfa::normalize_recovery(c);
        hashes.push(
            tokio::task::spawn_blocking(move || auth::hash_password(&n))
                .await
                .map_err(|e| ApiError::Internal(e.into()))??,
        );
    }
    let mut tx = st.pool.begin().await?;
    sqlx::query(
        "UPDATE users SET totp_secret = totp_pending, totp_pending = NULL, totp_enabled_at = now(),
                totp_last_step = $2, mfa_until = now() + make_interval(secs => $3) WHERE id = $1",
    )
    .bind(u.id)
    .bind(step)
    .bind(mfa::STEP_UP_S as f64)
    .execute(&mut *tx)
    .await?;
    sqlx::query("DELETE FROM user_recovery_codes WHERE user_id = $1")
        .bind(u.id)
        .execute(&mut *tx)
        .await?;
    for h in hashes {
        sqlx::query("INSERT INTO user_recovery_codes (user_id, code_hash) VALUES ($1, $2)")
            .bind(u.id)
            .bind(h)
            .execute(&mut *tx)
            .await?;
    }
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, 'totp_enabled', $2, '{}'::jsonb)")
        .bind(u.id)
        .bind(u.id.to_string())
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    Ok(Json(json!({ "enabled": true, "recovery_codes": codes })))
}

#[derive(Deserialize)]
pub struct PasswordCode {
    password: String,
    code: String,
}

/// `POST /api/v1/auth/totp/disable`.
pub async fn disable(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<PasswordCode>,
) -> ApiResult<Json<Value>> {
    require_human(&st, &u)?;
    check_password(&st, u.id, &b.password).await?;
    if !check_code(&st, u.id, &b.code).await? {
        return Err(ApiError::BadRequest(
            "code incorrect ou déjà utilisé".into(),
        ));
    }
    clear(&st, u.id, u.id, "totp_disabled").await?;
    Ok(Json(json!({ "enabled": false })))
}

async fn clear(st: &AppState, id: i64, actor: i64, action: &str) -> ApiResult<()> {
    let mut tx = st.pool.begin().await?;
    sqlx::query(
        "UPDATE users SET totp_secret = NULL, totp_pending = NULL, totp_enabled_at = NULL, mfa_until = NULL WHERE id = $1",
    )
    .bind(id)
    .execute(&mut *tx)
    .await?;
    sqlx::query("DELETE FROM user_recovery_codes WHERE user_id = $1")
        .bind(id)
        .execute(&mut *tx)
        .await?;
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), $2, $3, '{}'::jsonb)")
        .bind(actor)
        .bind(action)
        .bind(id.to_string())
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    Ok(())
}

/// `POST /api/v1/auth/totp/recovery` : nouveaux codes de secours (les anciens ne valent plus).
pub async fn recovery(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<PasswordCode>,
) -> ApiResult<Json<Value>> {
    require_human(&st, &u)?;
    check_password(&st, u.id, &b.password).await?;
    if !enabled(&st, u.id).await? {
        return Err(ApiError::BadRequest(
            "double authentification non activée".into(),
        ));
    }
    if !check_code(&st, u.id, &b.code).await? {
        return Err(ApiError::BadRequest(
            "code incorrect ou déjà utilisé".into(),
        ));
    }
    let codes = mfa::recovery_codes();
    let mut tx = st.pool.begin().await?;
    sqlx::query("DELETE FROM user_recovery_codes WHERE user_id = $1")
        .bind(u.id)
        .execute(&mut *tx)
        .await?;
    for c in &codes {
        let n = mfa::normalize_recovery(c);
        let h = tokio::task::spawn_blocking(move || auth::hash_password(&n))
            .await
            .map_err(|e| ApiError::Internal(e.into()))??;
        sqlx::query("INSERT INTO user_recovery_codes (user_id, code_hash) VALUES ($1, $2)")
            .bind(u.id)
            .bind(h)
            .execute(&mut *tx)
            .await?;
    }
    tx.commit().await?;
    Ok(Json(json!({ "recovery_codes": codes })))
}

/// `POST /api/v1/users/{id}/totp/reset` : un administrateur retire la double authentification d'un
/// compte (téléphone et codes de secours perdus). Confirmation exigée de l'administrateur.
pub async fn admin_reset(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    step_up(&st, &u, &h).await?;
    let exists: bool =
        sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM users WHERE id = $1 AND kind = 'human')")
            .bind(id)
            .fetch_one(&st.pool)
            .await?;
    if !exists {
        return Err(ApiError::NotFound);
    }
    clear(&st, id, u.id, "totp_reset_by_admin").await?;
    Ok(Json(json!({ "enabled": false })))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{Duration, Instant};

    #[test]
    fn essais_de_code_freines_par_compte() {
        let l = crate::api::rover_devices::Limiter::new();
        let t0 = Instant::now();
        for _ in 0..CODE_TRIES_PER_MIN as usize {
            assert!(code_try_allowed(&l, 7, t0).is_ok());
        }
        // Onzième essai dans la minute : refusé, avec un délai d'attente.
        assert!(code_try_allowed(&l, 7, t0).is_err_and(|wait| wait >= 1));
        // Un autre compte n'est pas touché.
        assert!(code_try_allowed(&l, 8, t0).is_ok());
        // Le droit d'essayer revient avec le temps.
        assert!(code_try_allowed(&l, 7, t0 + Duration::from_secs(7)).is_ok());
    }
}
