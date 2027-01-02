//! Authentification, comptes, vue d'ensemble, état du caster, WebSocket, sonde et métriques.

use crate::auth::{self, AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::ws::{Message, WebSocket, WebSocketUpgrade};
use axum::extract::{Path, State};
use axum::http::header;
use axum::response::{Html, IntoResponse, Response};
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

#[derive(Deserialize)]
pub struct Login {
    username: String,
    password: String,
    /// Code de double authentification (ou code de secours), si le compte l'a activée.
    #[serde(default)]
    totp: Option<String>,
}

pub async fn login(
    State(st): State<AppState>,
    ext: axum::http::Extensions,
    headers: axum::http::HeaderMap,
    Body(b): Body<Login>,
) -> ApiResult<Response> {
    use crate::securite::{self, logins};
    let ip = crate::clientip::client_ip(&ext, &headers)
        .map(|ip| ip.to_string())
        .unwrap_or_else(|| "inconnue".into());
    let (kip, kuser) = (
        format!("ip:{ip}"),
        format!("compte:{}", b.username.trim().to_lowercase()),
    );
    // Quota et verrouillage progressif (F-05), comptés avant la base et avant argon2.
    let now = std::time::Instant::now();
    if let Some(wait) = logins().locked(&kip, now).or(logins().locked(&kuser, now)) {
        return Err(ApiError::TooMany(wait));
    }
    crate::api::rover_devices::limiter()
        .check(&format!("login:{ip}"), LOGIN_PER_MIN, now)
        .map_err(ApiError::TooMany)?;
    let failed = |st: AppState, ip: String, user: String| async move {
        let now = std::time::Instant::now();
        let a = logins().fail(&format!("ip:{ip}"), now);
        let c = logins().fail(&format!("compte:{}", user.trim().to_lowercase()), now);
        if let Some(secs) = a {
            securite::alerte(
                &st.pool,
                &st.cfg,
                &format!("connexion:ip:{ip}"),
                crate::alerts::Level::Warning,
                &securite::message_rafale(&format!("adresse {ip}"), secs),
            )
            .await;
        }
        if let Some(secs) = c {
            securite::alerte(
                &st.pool,
                &st.cfg,
                &format!("connexion:compte:{user}"),
                crate::alerts::Level::Warning,
                &securite::message_rafale(
                    &format!("compte « {user} », dernière adresse {ip}"),
                    secs,
                ),
            )
            .await;
        }
        ApiError::Unauthorized
    };
    let row: Option<(i64, String, String, bool, i64)> =
        sqlx::query_as("SELECT id, password_hash, role, disabled, session_gen FROM users WHERE username = $1 AND kind = 'human'")
            .bind(&b.username)
            .fetch_optional(&st.pool)
            .await?;
    let Some((id, hash, role, disabled, gen)) = row else {
        // Même coût que pour un compte existant : pas d'énumération par le temps de réponse.
        let pw = b.password.clone();
        let _ = tokio::task::spawn_blocking(move || {
            auth::verify_password(
                &pw,
                "$argon2id$v=19$m=19456,t=2,p=1$c2FsdHNhbHQ$ZmFrZWhhc2hmYWtlaGFzaA",
            )
        })
        .await;
        let user = b.username.trim().to_lowercase();
        if securite::DECOY_USERNAMES.contains(&user.as_str()) {
            securite::alerte(
                &st.pool,
                &st.cfg,
                &format!("leurre:{ip}"),
                crate::alerts::Level::Critical,
                &securite::message_leurre(&user, &ip),
            )
            .await;
        }
        return Err(failed(st, ip, b.username).await);
    };
    // argon2 hors des fils du serveur : un essai ne bloque pas les autres requêtes.
    let (pw, h) = (b.password.clone(), hash.clone());
    let good = tokio::task::spawn_blocking(move || auth::verify_password(&pw, &h))
        .await
        .unwrap_or(false);
    if disabled || !good {
        return Err(failed(st, ip, b.username).await);
    }
    // Double authentification (jalon 9) : le mot de passe seul ne suffit plus.
    if super::mfa::enabled(&st, id).await? {
        match b.totp.as_deref().map(str::trim).filter(|c| !c.is_empty()) {
            None => {
                return Err(ApiError::Mfa(
                    "totp_required",
                    "code de double authentification requis".into(),
                ))
            }
            Some(c) => {
                if !super::mfa::check_code(&st, id, c).await? {
                    failed(st.clone(), ip.clone(), b.username.clone()).await;
                    return Err(ApiError::Mfa(
                        "totp_required",
                        "code de double authentification incorrect ou déjà utilisé".into(),
                    ));
                }
            }
        }
    }
    logins().success(&kip);
    logins().success(&kuser);
    let role = Role::parse(&role).ok_or(ApiError::Unauthorized)?;
    if role == Role::Admin {
        new_admin_address(&st, id, &b.username, &ip).await;
    }
    // Jeton JWT de 12 h pour les scripts (en-tête Authorization), et session du navigateur par
    // cookie, valable jusqu'à « Se déconnecter ».
    let token = auth::issue_session_token(&st.cfg.jwt_secret, id, &b.username, role, 12, gen)?;
    let agent = headers
        .get(header::USER_AGENT)
        .and_then(|v| v.to_str().ok())
        .unwrap_or("");
    let (_, session) = crate::sessions::create(&st.pool, id, &ip, agent).await?;
    Ok(with_cookie(
        Json(json!({ "token": token, "user": { "id": id, "username": b.username, "role": role.as_str() } }))
            .into_response(),
        &crate::sessions::set_cookie(&session, https(&ext, &headers)),
    ))
}

/// La requête est-elle arrivée en HTTPS (écouteur des stations, ou relais qui l'annonce) ?
fn https(ext: &axum::http::Extensions, h: &axum::http::HeaderMap) -> bool {
    ext.get::<super::station::Transport>() == Some(&super::station::Transport::Tls)
        || h.get("x-forwarded-proto")
            .and_then(|v| v.to_str().ok())
            .is_some_and(|v| v.trim().eq_ignore_ascii_case("https"))
}

fn with_cookie(mut r: Response, cookie: &str) -> Response {
    if let Ok(v) = axum::http::HeaderValue::from_str(cookie) {
        r.headers_mut().append(header::SET_COOKIE, v);
    }
    r.headers_mut().insert(
        header::CACHE_CONTROL,
        axum::http::HeaderValue::from_static("no-store"),
    );
    r
}

/// `POST /api/v1/auth/logout` : « Se déconnecter » ; la session de ce navigateur est révoquée
/// et son cookie effacé.
pub async fn logout(
    State(st): State<AppState>,
    ext: axum::http::Extensions,
    headers: axum::http::HeaderMap,
) -> ApiResult<Response> {
    let mut n = 0;
    if let Some(t) = crate::sessions::cookie_token(&headers) {
        n = crate::sessions::revoke_token(&st.pool, &t).await?;
    }
    Ok(with_cookie(
        Json(json!({ "ok": true, "revoked": n })).into_response(),
        &crate::sessions::clear_cookie(https(&ext, &headers)),
    ))
}

/// `GET /api/v1/me/sessions` : appareils connectés au compte (appareil, adresse, activité).
pub async fn my_sessions(
    State(st): State<AppState>,
    u: AuthUser,
    headers: axum::http::HeaderMap,
) -> ApiResult<Json<Value>> {
    let current = crate::sessions::cookie_token(&headers);
    Ok(Json(json!({
        "sessions": crate::sessions::list(&st.pool, u.id, current.as_deref()).await?,
    })))
}

/// `DELETE /api/v1/me/sessions/{id}` : ferme une session du compte.
pub async fn close_session(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
) -> ApiResult<Json<Value>> {
    let n = crate::sessions::revoke_id(&st.pool, u.id, &id).await?;
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    tracing::info!("compte {} : session {id} fermée", u.name);
    Ok(Json(json!({ "ok": true })))
}

/// `POST /api/v1/me/sessions/revoke-all` : « Déconnecter tous les appareils » (ce navigateur
/// compris) ; les jetons JWT des scripts du compte tombent aussi.
pub async fn close_all_sessions(
    State(st): State<AppState>,
    u: AuthUser,
    ext: axum::http::Extensions,
    headers: axum::http::HeaderMap,
) -> ApiResult<Response> {
    if u.id == 0 {
        return Err(ApiError::BadRequest(
            "mode sans connexion (HUB_AUTH=off) : pas de session".into(),
        ));
    }
    let n = crate::sessions::revoke_all(&st.pool, u.id).await?;
    sqlx::query("UPDATE users SET session_gen = session_gen + 1 WHERE id = $1")
        .bind(u.id)
        .execute(&st.pool)
        .await?;
    tracing::warn!("compte {} : tous les appareils déconnectés ({n})", u.name);
    Ok(with_cookie(
        Json(json!({ "ok": true, "revoked": n })).into_response(),
        &crate::sessions::clear_cookie(https(&ext, &headers)),
    ))
}

/// Essais de connexion par minute et par adresse (en plus du verrouillage progressif).
const LOGIN_PER_MIN: f64 = 10.0;

/// Connexion d'un administrateur depuis une adresse jamais vue pour ce compte : alerte (sauf la
/// toute première connexion du compte).
async fn new_admin_address(st: &AppState, id: i64, user: &str, ip: &str) {
    let known: i64 = sqlx::query_scalar("SELECT count(*) FROM login_seen WHERE user_id = $1")
        .bind(id)
        .fetch_one(&st.pool)
        .await
        .unwrap_or(0);
    let inserted: bool = sqlx::query_scalar(
        "INSERT INTO login_seen (user_id, ip) VALUES ($1, $2)
         ON CONFLICT (user_id, ip) DO UPDATE SET last_seen = now()
         RETURNING (xmax = 0)",
    )
    .bind(id)
    .bind(ip)
    .fetch_one(&st.pool)
    .await
    .unwrap_or(false);
    if inserted && known > 0 {
        crate::securite::alerte(
            &st.pool,
            &st.cfg,
            &format!("admin-nouvelle-adresse:{id}:{ip}"),
            crate::alerts::Level::Warning,
            &format!(
                "Connexion de l'administrateur « {user} » depuis une adresse jamais vue : {ip}. \
Cause probable : un nouvel appareil ou un nouveau réseau à vous ; sinon, le mot de passe est connu de quelqu'un d'autre. \
Que faire : si ce n'est pas vous, changez le mot de passe (toutes les sessions sont alors déconnectées) et activez la double authentification."
            ),
        )
        .await;
    }
}

pub async fn me(State(st): State<AppState>, u: AuthUser) -> Json<Value> {
    Json(
        json!({ "id": u.id, "username": u.name, "role": u.role.as_str(), "auth": if st.cfg.auth_off { "off" } else { "on" } }),
    )
}

#[derive(Deserialize)]
pub struct ChangePassword {
    current: String,
    new: String,
}

pub async fn change_password(
    State(st): State<AppState>,
    u: AuthUser,
    ext: axum::http::Extensions,
    headers: axum::http::HeaderMap,
    Body(b): Body<ChangePassword>,
) -> ApiResult<Response> {
    if st.cfg.auth_off {
        return Err(ApiError::BadRequest(
            "mode sans connexion (HUB_AUTH=off) : pas de mot de passe".into(),
        ));
    }
    if b.new.len() < 10 {
        return Err(ApiError::BadRequest("10 caractères minimum".into()));
    }
    let hash: String = sqlx::query_scalar("SELECT password_hash FROM users WHERE id = $1")
        .bind(u.id)
        .fetch_one(&st.pool)
        .await?;
    let current = b.current.clone();
    if !tokio::task::spawn_blocking(move || auth::verify_password(&current, &hash))
        .await
        .unwrap_or(false)
    {
        return Err(ApiError::BadRequest("mot de passe actuel incorrect".into()));
    }
    // Nouvelle génération de sessions : les autres appareils sont déconnectés ; celui-ci reçoit
    // un nouveau jeton.
    let gen = set_password(&st, u.id, &b.new).await?;
    tracing::warn!(
        "compte {} : mot de passe changé, autres sessions déconnectées",
        u.name
    );
    let token = auth::issue_session_token(&st.cfg.jwt_secret, u.id, &u.name, u.role, 12, gen)?;
    let body =
        Json(json!({ "ok": true, "token": token, "sessions_revoked": true })).into_response();
    // Ce navigateur reste connecté : nouvelle session (toutes les autres sont révoquées).
    if crate::sessions::cookie_token(&headers).is_some() {
        let ip = crate::clientip::client_ip(&ext, &headers)
            .map(|ip| ip.to_string())
            .unwrap_or_default();
        let agent = headers
            .get(header::USER_AGENT)
            .and_then(|v| v.to_str().ok())
            .unwrap_or("");
        let (_, session) = crate::sessions::create(&st.pool, u.id, &ip, agent).await?;
        return Ok(with_cookie(
            body,
            &crate::sessions::set_cookie(&session, https(&ext, &headers)),
        ));
    }
    Ok(body)
}

/// Remplace le mot de passe d'un compte et déconnecte toutes ses sessions ; rend la nouvelle
/// génération de sessions.
pub async fn set_password(st: &AppState, id: i64, new: &str) -> ApiResult<i64> {
    let pw = new.to_string();
    let hash = tokio::task::spawn_blocking(move || auth::hash_password(&pw))
        .await
        .map_err(|e| ApiError::Internal(anyhow::anyhow!("argon2 : {e}")))??;
    let gen: i64 = sqlx::query_scalar(
        "UPDATE users SET password_hash = $2, session_gen = session_gen + 1 WHERE id = $1 RETURNING session_gen",
    )
    .bind(id)
    .bind(hash)
    .fetch_one(&st.pool)
    .await?;
    crate::sessions::revoke_all(&st.pool, id).await?;
    Ok(gen)
}

pub async fn list_users(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.id), '[]'::json) FROM (SELECT id, username, role, email, disabled, created_at, telegram_chat_id, webhook_url, totp_secret IS NOT NULL AS totp,
            (SELECT count(*) FROM bases b WHERE b.owner_id = users.id AND b.state <> 'archived') AS bases FROM users
          WHERE kind = 'human') t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct NewUser {
    username: String,
    password: Option<String>,
    role: String,
    email: Option<String>,
}

pub async fn create_user(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Body(b): Body<NewUser>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let role = Role::parse(&b.role).ok_or_else(|| ApiError::BadRequest("rôle inconnu".into()))?;
    if b.username.trim().is_empty() || b.username.len() > 64 {
        return Err(ApiError::BadRequest("identifiant invalide".into()));
    }
    let pw = b.password.unwrap_or_else(|| auth::random_token(16));
    if pw.len() < 10 {
        return Err(ApiError::BadRequest("10 caractères minimum".into()));
    }
    let id: i64 = sqlx::query_scalar("INSERT INTO users (username, password_hash, role, email) VALUES ($1, $2, $3, $4) RETURNING id")
        .bind(b.username.trim())
        .bind(auth::hash_password(&pw)?)
        .bind(role.as_str())
        .bind(b.email)
        .fetch_one(&st.pool)
        .await?;
    if role == Role::Admin {
        crate::securite::evenement(
            &st,
            "admin",
            &format!(
                "Nouveau compte administrateur « {} », créé par « {} ».",
                b.username.trim(),
                u.name
            ),
        )
        .await;
    }
    Ok(Json(
        json!({ "id": id, "username": b.username, "role": role.as_str(), "password": pw }),
    ))
}

#[derive(Deserialize)]
pub struct UpdateUser {
    role: Option<String>,
    disabled: Option<bool>,
    password: Option<String>,
    email: Option<String>,
    /// Canaux de notification du propriétaire (chaîne vide : retiré).
    telegram_chat_id: Option<String>,
    webhook_url: Option<String>,
}

pub async fn update_user(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Path(id): Path<i64>,
    Body(b): Body<UpdateUser>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    if let Some(r) = &b.role {
        let r = Role::parse(r).ok_or_else(|| ApiError::BadRequest("rôle inconnu".into()))?;
        if id == u.id && r != Role::Admin {
            return Err(ApiError::BadRequest(
                "impossible de retirer son propre rôle admin".into(),
            ));
        }
        sqlx::query("UPDATE users SET role = $2 WHERE id = $1")
            .bind(id)
            .bind(r.as_str())
            .execute(&st.pool)
            .await?;
        if r == Role::Admin {
            crate::securite::evenement(
                &st,
                "admin",
                &format!(
                    "Le compte n° {id} reçoit le rôle administrateur, par « {} ».",
                    u.name
                ),
            )
            .await;
        }
    }
    if let Some(d) = b.disabled {
        if id == u.id && d {
            return Err(ApiError::BadRequest(
                "impossible de se désactiver soi-même".into(),
            ));
        }
        sqlx::query("UPDATE users SET disabled = $2 WHERE id = $1")
            .bind(id)
            .bind(d)
            .execute(&st.pool)
            .await?;
    }
    if let Some(p) = &b.password {
        if p.len() < 10 {
            return Err(ApiError::BadRequest("10 caractères minimum".into()));
        }
        // Mot de passe remplacé par un administrateur : les sessions du compte tombent.
        set_password(&st, id, p).await?;
    }
    if let Some(e) = &b.email {
        sqlx::query("UPDATE users SET email = $2 WHERE id = $1")
            .bind(id)
            .bind(e)
            .execute(&st.pool)
            .await?;
    }
    set_channels(&st, id, b.telegram_chat_id, b.webhook_url).await?;
    Ok(Json(json!({ "ok": true })))
}

async fn set_channels(
    st: &AppState,
    id: i64,
    telegram: Option<String>,
    webhook: Option<String>,
) -> ApiResult<()> {
    if let Some(t) = telegram {
        sqlx::query("UPDATE users SET telegram_chat_id = NULLIF($2, '') WHERE id = $1")
            .bind(id)
            .bind(t.trim())
            .execute(&st.pool)
            .await?;
    }
    if let Some(w) = webhook {
        let w = w.trim();
        if !w.is_empty() && !w.starts_with("https://") && !w.starts_with("http://") {
            return Err(ApiError::BadRequest(
                "webhook : URL http(s) attendue".into(),
            ));
        }
        sqlx::query("UPDATE users SET webhook_url = NULLIF($2, '') WHERE id = $1")
            .bind(id)
            .bind(w)
            .execute(&st.pool)
            .await?;
    }
    Ok(())
}

#[derive(Deserialize)]
pub struct MyChannels {
    telegram_chat_id: Option<String>,
    webhook_url: Option<String>,
    email: Option<String>,
}

/// Canaux de notification de l'utilisateur connecté (propriétaire : alertes de ses bases).
pub async fn my_channels(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    let r: Option<(Option<String>, Option<String>, Option<String>)> =
        sqlx::query_as("SELECT email, telegram_chat_id, webhook_url FROM users WHERE id = $1")
            .bind(u.id)
            .fetch_optional(&st.pool)
            .await?;
    let (email, tg, wh) = r.unwrap_or_default();
    Ok(Json(
        json!({ "email": email, "telegram_chat_id": tg, "webhook_url": wh,
        "telegram_available": st.cfg.telegram_token.is_some(),
        "email_available": st.cfg.smtp_url.is_some() && st.cfg.smtp_from.is_some() }),
    ))
}

pub async fn set_my_channels(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<MyChannels>,
) -> ApiResult<Json<Value>> {
    if u.id == 0 {
        return Err(ApiError::BadRequest(
            "mode développement : pas de compte".into(),
        ));
    }
    if let Some(e) = b.email {
        let e = e.trim();
        if !e.is_empty() && !e.contains('@') {
            return Err(ApiError::BadRequest("adresse de courriel invalide".into()));
        }
        sqlx::query("UPDATE users SET email = NULLIF($2, '') WHERE id = $1")
            .bind(u.id)
            .bind(e)
            .execute(&st.pool)
            .await?;
    }
    set_channels(&st, u.id, b.telegram_chat_id, b.webhook_url).await?;
    my_channels(State(st), u).await
}

pub async fn delete_user(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    if id == u.id {
        return Err(ApiError::BadRequest(
            "impossible de se supprimer soi-même".into(),
        ));
    }
    let n = sqlx::query("DELETE FROM users WHERE id = $1")
        .bind(id)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    Ok(Json(json!({ "ok": true })))
}

pub async fn overview(State(st): State<AppState>, _u: AuthUser) -> ApiResult<Json<Value>> {
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object(
            'bases', (SELECT json_object_agg(origin, n) FROM (SELECT origin, count(*) n FROM bases WHERE state <> 'archived' GROUP BY origin) a),
            'bases_by_state', (SELECT json_object_agg(state, n) FROM (SELECT state, count(*) n FROM bases GROUP BY state) s),
            'qc_monitored', (SELECT count(*) FROM bases WHERE (qc_enabled OR origin = 'local') AND state NOT IN ('archived', 'quarantine')),
            'qc_score_avg', (SELECT round(avg(health_score)) FROM bases WHERE (qc_enabled OR origin = 'local') AND last_qc_at > now() - interval '5 minutes'),
            'sessions_open', (SELECT json_object_agg(kind, n) FROM (SELECT kind, count(*) n FROM sessions WHERE ended_at IS NULL GROUP BY kind) k),
            'alerts_open', (SELECT json_object_agg(level, n) FROM (SELECT level, count(*) n FROM alerts WHERE resolved_at IS NULL GROUP BY level) l),
            'traffic_24h', (SELECT json_build_object('rx_bytes', COALESCE(sum(rx_bytes), 0), 'tx_bytes', COALESCE(sum(tx_bytes), 0))
                              FROM traffic WHERE minute > now() - interval '24 hours'),
            'transforms', (SELECT count(*) FROM transform_rules WHERE enabled)
         )",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn caster_status(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let mem = st
        .mapi
        .raw("mem")
        .await
        .ok()
        .and_then(|t| serde_json::from_str::<Value>(&t).ok());
    let nodes = st
        .mapi
        .raw("nodes")
        .await
        .ok()
        .and_then(|t| serde_json::from_str::<Value>(&t).ok());
    let livesources = st
        .mapi
        .raw("livesources")
        .await
        .ok()
        .and_then(|t| serde_json::from_str::<Value>(&t).ok());
    let metrics = st.mapi.raw("metrics").await.ok();
    let up = mem.is_some();
    Ok(Json(
        json!({ "up": up, "mem": mem, "nodes": nodes, "livesources": livesources, "metrics": metrics }),
    ))
}

pub async fn caster_reload(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let regenerated = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    if !regenerated {
        st.mapi
            .reload()
            .await
            .map_err(|e| ApiError::Caster(e.to_string()))?;
    }
    Ok(Json(json!({ "ok": true, "regenerated": regenerated })))
}

pub async fn ws(
    State(st): State<AppState>,
    u: AuthUser,
    upgrade: WebSocketUpgrade,
) -> ApiResult<Response> {
    // Un propriétaire ne reçoit que ce qui concerne ses bases (liste lue à l'ouverture), comme sur
    // les routes REST ; l'équipe reçoit tout.
    let owned = if u.role == Role::Owner {
        let v: Vec<String> = sqlx::query_scalar("SELECT mountpoint FROM bases WHERE owner_id = $1")
            .bind(u.id)
            .fetch_all(&st.pool)
            .await?;
        Some(v.into_iter().collect::<std::collections::HashSet<String>>())
    } else {
        None
    };
    let rx = st.events.subscribe();
    Ok(upgrade.on_upgrade(move |socket| ws_loop(socket, rx, owned)))
}

/// L'événement temps réel `text` peut-il partir vers ce compte ? `owned` : bases d'un propriétaire
/// (`None` pour l'équipe, qui voit tout). Un propriétaire recevait tous les événements du réseau :
/// alertes des bases des autres, et signalements de rovers avec leur adresse IP, que les routes
/// REST lui refusent (`require_staff`).
fn event_visible(text: &str, owned: Option<&std::collections::HashSet<String>>) -> bool {
    let Some(owned) = owned else {
        return true;
    };
    let Ok(ev) = serde_json::from_str::<Value>(text) else {
        return false;
    };
    match ev["type"].as_str() {
        // État global sans donnée d'un tiers.
        Some("live") | Some("vbs_coverage") => true,
        // Rovers (adresse IP, session) : jamais, même sur l'une de ses bases.
        Some("rover_flag") => false,
        // Le reste (alertes, QC, PPP…) : seulement pour ses bases.
        _ => ev["mountpoint"].as_str().is_some_and(|m| owned.contains(m)),
    }
}

async fn ws_loop(
    mut socket: WebSocket,
    mut rx: tokio::sync::broadcast::Receiver<String>,
    owned: Option<std::collections::HashSet<String>>,
) {
    loop {
        tokio::select! {
            msg = rx.recv() => match msg {
                Ok(text) if !event_visible(&text, owned.as_ref()) => continue,
                Ok(text) => if socket.send(Message::Text(text.into())).await.is_err() { break },
                Err(tokio::sync::broadcast::error::RecvError::Lagged(_)) => continue,
                Err(_) => break,
            },
            incoming = socket.recv() => match incoming {
                Some(Ok(Message::Close(_))) | None | Some(Err(_)) => break,
                _ => {}
            }
        }
    }
}

/// `GET /.well-known/rtkc-hub` (public, HTTP et HTTPS) : ce qu'une Station du réseau local
/// a besoin pour se relier sans connaître le port : nom affiché et adresse HTTPS
/// d'appairage (port des stations). Rien de secret ; l'appairage vérifie ensuite le certificat et
/// le code comparé par un humain.
pub async fn well_known(State(st): State<AppState>) -> impl IntoResponse {
    let tagline = super::branding::tagline(&st)
        .await
        .unwrap_or_else(|_| super::branding::DEFAULT_TAGLINE.to_string());
    let tls = st.cfg.tls_bind.is_some();
    let port = st
        .cfg
        .tls_bind
        .as_deref()
        .and_then(|b| b.rsplit(':').next())
        .and_then(|p| p.parse::<u16>().ok());
    (
        [(axum::http::header::CACHE_CONTROL, "no-store")],
        Json(json!({
            "service": "rtkc-hub",
            "name": format!("Hub de RTK Community — {tagline}"),
            "version": env!("CARGO_PKG_VERSION"),
            "pairing_url": tls.then(|| super::decipede::public_url(&st)),
            "pairing_port": port,
        })),
    )
}

pub async fn health(State(st): State<AppState>) -> Json<Value> {
    let db = sqlx::query_scalar::<_, i32>("SELECT 1")
        .fetch_one(&st.pool)
        .await
        .is_ok();
    let caster = st.mapi.raw("mem").await.is_ok();
    Json(
        json!({ "status": if db { "ok" } else { "degraded" }, "db": db, "caster": caster, "version": env!("CARGO_PKG_VERSION"),
                "auth": if st.cfg.auth_off { "off" } else { "on" } }),
    )
}

/// Métriques Prometheus du hub (indépendantes de celles du caster).
pub async fn metrics(State(st): State<AppState>) -> ApiResult<Response> {
    let mut out = String::new();
    out.push_str("# TYPE rtkc_hub_up gauge\nrtkc_hub_up 1\n");
    let states: Vec<(String, String, i64)> =
        sqlx::query_as("SELECT origin, state, count(*) FROM bases GROUP BY origin, state")
            .fetch_all(&st.pool)
            .await?;
    out.push_str("# TYPE rtkc_hub_bases gauge\n");
    for (o, s, n) in states {
        out.push_str(&format!(
            "rtkc_hub_bases{{origin=\"{o}\",state=\"{s}\"}} {n}\n"
        ));
    }
    let sess: Vec<(String, i64)> =
        sqlx::query_as("SELECT kind, count(*) FROM sessions WHERE ended_at IS NULL GROUP BY kind")
            .fetch_all(&st.pool)
            .await?;
    out.push_str("# TYPE rtkc_hub_sessions gauge\n");
    for (k, n) in sess {
        out.push_str(&format!("rtkc_hub_sessions{{type=\"{k}\"}} {n}\n"));
    }
    let alerts: Vec<(String, i64)> = sqlx::query_as(
        "SELECT level, count(*) FROM alerts WHERE resolved_at IS NULL GROUP BY level",
    )
    .fetch_all(&st.pool)
    .await?;
    out.push_str("# TYPE rtkc_hub_alerts_open gauge\n");
    for (l, n) in alerts {
        out.push_str(&format!("rtkc_hub_alerts_open{{level=\"{l}\"}} {n}\n"));
    }
    let scores: Vec<(String, i32)> = sqlx::query_as(
        "SELECT mountpoint, health_score FROM bases WHERE (qc_enabled OR origin = 'local') AND health_score IS NOT NULL AND last_qc_at > now() - interval '5 minutes'",
    )
    .fetch_all(&st.pool)
    .await?;
    out.push_str("# TYPE rtkc_hub_base_health_score gauge\n");
    for (m, s) in scores {
        if crate::castercfg::valid_mountpoint(&m) {
            out.push_str(&format!(
                "rtkc_hub_base_health_score{{mountpoint=\"{m}\"}} {s}\n"
            ));
        }
    }
    // Rovers : classe d'usage et qualité de fix des sessions en cours, signalements ouverts.
    let rovers: Vec<(String, String, i64)> = sqlx::query_as(
        "SELECT COALESCE(r.class, 'inconnu'),
                CASE r.last_quality WHEN 4 THEN 'fixe' WHEN 5 THEN 'flottant' WHEN 2 THEN 'dgnss'
                                    WHEN 1 THEN 'autonome' ELSE 'sans_gga' END, count(*)
           FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id
          WHERE s.ended_at IS NULL AND s.kind = 'client' GROUP BY 1, 2",
    )
    .fetch_all(&st.pool)
    .await?;
    out.push_str("# TYPE rtkc_hub_rovers gauge\n");
    for (c, q, n) in rovers {
        out.push_str(&format!(
            "rtkc_hub_rovers{{class=\"{c}\",fix=\"{q}\"}} {n}\n"
        ));
    }
    let flags: Vec<(String, String, i64)> = sqlx::query_as(
        "SELECT code, level, count(*) FROM rover_flags WHERE closed_at IS NULL GROUP BY code, level",
    )
    .fetch_all(&st.pool)
    .await?;
    out.push_str("# TYPE rtkc_hub_rover_flags_open gauge\n");
    for (c, l, n) in flags {
        out.push_str(&format!(
            "rtkc_hub_rover_flags_open{{code=\"{c}\",level=\"{l}\"}} {n}\n"
        ));
    }
    // Rovers de contrôle : service rendu, vu du côté client.
    out.push_str(&crate::service_probe_api::metrics(&st.pool).await?);
    Ok(([(header::CONTENT_TYPE, "text/plain; version=0.0.4")], out).into_response())
}

/// `GET /i18n/{langue}.json` : dictionnaire de l'interface (public : la page de connexion aussi).
/// `GET /charte.css` : charte commune avec la Station (une seule source : crates/charte).
pub async fn charte() -> axum::response::Response {
    (
        [
            (axum::http::header::CONTENT_TYPE, "text/css; charset=utf-8"),
            (axum::http::header::CACHE_CONTROL, "no-cache"),
        ],
        include_str!("../../../charte/charte.css"),
    )
        .into_response()
}

pub async fn i18n(Path(name): Path<String>) -> axum::response::Response {
    use axum::response::IntoResponse;
    let body = match name.as_str() {
        "en.json" => include_str!("../../../../c/rtkc-hub/static/i18n/en.json"),
        _ => return axum::http::StatusCode::NOT_FOUND.into_response(),
    };
    (
        [
            (
                axum::http::header::CONTENT_TYPE,
                "application/json; charset=utf-8",
            ),
            (axum::http::header::CACHE_CONTROL, "no-cache"),
        ],
        body,
    )
        .into_response()
}

/// Fichier statique de l'application web des rovers (jalon 4), revalidé à chaque chargement.
fn rover_static(body: &'static str, mime: &'static str) -> axum::response::Response {
    use axum::response::IntoResponse;
    (
        [
            (axum::http::header::CONTENT_TYPE, mime),
            (axum::http::header::CACHE_CONTROL, "no-cache"),
        ],
        body,
    )
        .into_response()
}

/// Application web des rovers : choix de la base, corrections par la passerelle WebSocket,
/// récepteur relié par USB, Bluetooth ou Bluetooth LE, relevé de points (jalon 4).
pub async fn rover_page() -> axum::response::Response {
    rover_static(
        include_str!("../../../../c/rtkc-hub/static/rover.html"),
        "text/html; charset=utf-8",
    )
}

pub async fn rover_app() -> axum::response::Response {
    rover_static(
        include_str!("../../../../c/rtkc-hub/static/rover-app.js"),
        "text/javascript; charset=utf-8",
    )
}

/// Liaisons avec le récepteur : WebUSB (pilotes série), Web Serial, Web Bluetooth.
pub async fn rover_links() -> axum::response::Response {
    rover_static(
        include_str!("../../../../c/rtkc-hub/static/rover-links.js"),
        "text/javascript; charset=utf-8",
    )
}

pub async fn rover_manifest() -> axum::response::Response {
    rover_static(
        include_str!("../../../../c/rtkc-hub/static/rover.webmanifest"),
        "application/manifest+json",
    )
}

pub async fn rover_icon() -> axum::response::Response {
    rover_static(
        include_str!("../../../../c/rtkc-hub/static/rover-icon.svg"),
        "image/svg+xml",
    )
}

pub async fn rover_sw() -> axum::response::Response {
    rover_static(
        include_str!("../../../../c/rtkc-hub/static/rover-sw.js"),
        "text/javascript; charset=utf-8",
    )
}

/// Bibliothèque de carte Leaflet, embarquée dans le hub : la
/// page Carte ne télécharge plus rien sur un CDN. Fichiers de la version publiée, non modifiés
/// (`c/rtkc-hub/static/vendor/leaflet/`, licence BSD à deux clauses dans `LICENSE`). L'adresse porte
/// la version (`?v=`) : le navigateur peut les garder une semaine.
pub async fn vendor_leaflet(Path(name): Path<String>) -> axum::response::Response {
    use axum::response::IntoResponse;
    let (body, mime): (&'static [u8], &'static str) = match name.as_str() {
        "leaflet.js" => (
            include_bytes!("../../../../c/rtkc-hub/static/vendor/leaflet/leaflet.js"),
            "text/javascript; charset=utf-8",
        ),
        "leaflet.css" => (
            include_bytes!("../../../../c/rtkc-hub/static/vendor/leaflet/leaflet.css"),
            "text/css; charset=utf-8",
        ),
        "LICENSE" => (
            include_bytes!("../../../../c/rtkc-hub/static/vendor/leaflet/LICENSE"),
            "text/plain; charset=utf-8",
        ),
        "images/layers.png" => (
            include_bytes!("../../../../c/rtkc-hub/static/vendor/leaflet/images/layers.png"),
            "image/png",
        ),
        "images/layers-2x.png" => (
            include_bytes!("../../../../c/rtkc-hub/static/vendor/leaflet/images/layers-2x.png"),
            "image/png",
        ),
        "images/marker-icon.png" => (
            include_bytes!("../../../../c/rtkc-hub/static/vendor/leaflet/images/marker-icon.png"),
            "image/png",
        ),
        "images/marker-icon-2x.png" => (
            include_bytes!(
                "../../../../c/rtkc-hub/static/vendor/leaflet/images/marker-icon-2x.png"
            ),
            "image/png",
        ),
        "images/marker-shadow.png" => (
            include_bytes!("../../../../c/rtkc-hub/static/vendor/leaflet/images/marker-shadow.png"),
            "image/png",
        ),
        _ => return axum::http::StatusCode::NOT_FOUND.into_response(),
    };
    (
        [
            (axum::http::header::CONTENT_TYPE, mime),
            (axum::http::header::CACHE_CONTROL, "public, max-age=604800"),
        ],
        body,
    )
        .into_response()
}

/// Interface : jamais servie depuis le cache du navigateur sans revalidation (après une mise à jour,
/// l'ancienne page restait affichée).
pub async fn index() -> axum::response::Response {
    use axum::response::IntoResponse;
    (
        [(axum::http::header::CACHE_CONTROL, "no-cache")],
        Html(include_str!("../../../../c/rtkc-hub/static/index.html")),
    )
        .into_response()
}

#[cfg(test)]
mod tests {
    use super::event_visible;
    use serde_json::json;
    use std::collections::HashSet;

    #[test]
    fn evenements_temps_reel_d_un_proprietaire() {
        let owned: HashSet<String> = ["CT01".to_string()].into_iter().collect();
        let ev = |v: serde_json::Value| v.to_string();
        let alert =
            |mp: &str| ev(json!({"type": "alert", "key": "k", "mountpoint": mp, "message": "m"}));
        let flag = ev(
            json!({"type": "rover_flag", "ip": "203.0.113.7", "session_id": 4, "mountpoint": "CT01"}),
        );
        let live = ev(json!({"type": "live", "caster_up": true, "clients": 3}));
        // L'équipe voit tout.
        for t in [&alert("AUTRE"), &flag, &live, &"pas du json".to_string()] {
            assert!(event_visible(t, None));
        }
        // Un propriétaire : ses bases et l'état global, jamais les rovers ni les bases des autres.
        assert!(event_visible(&alert("CT01"), Some(&owned)));
        assert!(!event_visible(&alert("AUTRE"), Some(&owned)));
        assert!(!event_visible(&flag, Some(&owned)));
        assert!(event_visible(&live, Some(&owned)));
        assert!(event_visible(
            &ev(json!({"type": "qc", "mountpoint": "CT01", "score": 90})),
            Some(&owned)
        ));
        assert!(!event_visible(
            &ev(json!({"type": "qc", "mountpoint": "AUTRE"})),
            Some(&owned)
        ));
        // Résolution : accompagnée de sa base. Sans base nommée (sonde VBS) ou illisible : rien.
        let resolved =
            |mp: Option<&str>| ev(json!({"type": "alert_resolved", "key": "k", "mountpoint": mp}));
        assert!(event_visible(&resolved(Some("CT01")), Some(&owned)));
        assert!(!event_visible(&resolved(Some("AUTRE")), Some(&owned)));
        assert!(!event_visible(&resolved(None), Some(&owned)));
        assert!(!event_visible("pas du json", Some(&owned)));
    }
}

#[cfg(test)]
mod charte_tests {
    /// La charte commune reprend les jetons du hub à l'identique (le hub est la référence) : une
    /// couleur changée d'un côté seulement ferait deux produits différents.
    #[test]
    fn charte_reprend_les_jetons_du_hub() {
        let hub = include_str!("../../../../c/rtkc-hub/static/index.html");
        let charte = include_str!("../../../charte/charte.css");
        let start = hub.find(":root {\n  color-scheme: light;").unwrap();
        let end = hub
            .find(":root[data-theme=light] { color-scheme: light; }")
            .unwrap();
        assert!(
            charte.contains(&hub[start..end]),
            "jetons du hub absents de la charte"
        );
        assert!(hub.contains(r#"<link rel="stylesheet" href="/charte.css">"#));
        for mot in [
            "relie",
            "pret",
            "service",
            "interrompu",
            "prefers-reduced-motion",
        ] {
            assert!(charte.contains(mot), "{mot}");
        }
    }
}
