//! Comptes IA (agents comme un agent) : missions d'analyse sur les bases, les rovers, le caster, les
//! flux RTCM et le moteur, **en lecture**, avec des **propositions** qu'un opérateur valide.
//!
//! - Jeton `ai1.<id12>.<secret32>` créé par un administrateur (rendu une fois, empreinte argon2,
//!   échéance 1 à 365 jours), seulement dans `Authorization: Bearer`, jamais dans l'URL.
//! - L'agent lit ce qu'un compte lecteur lit (méthodes `GET`), sauf les traces GNSS d'un rover et la
//!   modération (adresses) ; il n'écrit que ses propositions (`POST /api/v1/agent/proposals`).
//! - Propositions d'une liste fermée : note d'analyse, état d'une base, message à une station,
//!   PPP ou RTK d'une base, acquittement d'une alerte. Un opérateur les approuve ou les refuse ;
//!   l'action approuvée est faite au nom de l'opérateur, le numéro de proposition en motif.
//! - Quota : 120 requêtes par minute et par agent.

use super::rover_devices::limiter;
use crate::auth::{hash_password, random_token, verify_password, AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use crate::sync::Recover;
use axum::extract::{Path, Query, State};
use axum::http::Method;
use axum::Json;
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;
use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};

const AGENT_PER_MIN: f64 = 120.0;
const MAX_PENDING: i64 = 50;
const KINDS: &[&str] = &[
    "note",
    "set_state",
    "station_message",
    "engine_toggle",
    "ack_alert",
];

fn parse_token(t: &str) -> Option<(&str, &str)> {
    let rest = t.strip_prefix("ai1.")?;
    let (id, secret) = rest.split_once('.')?;
    let ok = |s: &str, n: usize| s.len() == n && s.bytes().all(|b| b.is_ascii_alphanumeric());
    (ok(id, 12) && ok(secret, 32)).then_some((id, secret))
}

/// Ce qu'un jeton d'agent peut demander : lecture (`GET`, `HEAD`), sauf traces GNSS d'un rover
/// et modération ; écriture seulement de ses propositions.
pub fn check_scope(method: &Method, path: &str) -> Result<(), ApiError> {
    let p = path.trim_end_matches('/');
    if p == "/api/v1/agent/proposals" && method == Method::POST {
        return Ok(());
    }
    if method != Method::GET && method != Method::HEAD {
        return Err(ApiError::Forbidden);
    }
    // Les statistiques agrégées (outil `rovers_stats` du serveur MCP, « sans trace individuelle »)
    // ne sont pas le détail d'un rover : elles étaient refusées avec lui (403 à chaque appel).
    let rover_detail = p
        .strip_prefix("/api/v1/rovers/")
        .is_some_and(|rest| !rest.is_empty() && rest != "stats");
    if rover_detail || p.starts_with("/api/v1/moderation") || p == "/api/v1/ws" {
        return Err(ApiError::Forbidden);
    }
    Ok(())
}

/// Jetons vérifiés récemment (empreinte SHA-256 du jeton → compte, vérifié à) : évite un argon2
/// par requête.
type TokenCache = Mutex<HashMap<String, (AuthUser, String, Instant)>>;

fn cache() -> &'static TokenCache {
    static C: OnceLock<TokenCache> = OnceLock::new();
    C.get_or_init(|| Mutex::new(HashMap::new()))
}

fn sha(t: &str) -> String {
    let d = ring::digest::digest(&ring::digest::SHA256, t.as_bytes());
    d.as_ref().iter().map(|b| format!("{b:02x}")).collect()
}

/// Authentifie un jeton `ai1` ; compte lecteur marqué `agent`.
pub async fn authenticate(st: &AppState, token: &str) -> Result<AuthUser, ApiError> {
    let (id, secret) = parse_token(token).ok_or(ApiError::Unauthorized)?;
    let key = sha(token);
    let cached = {
        let mut c = cache().recover();
        c.retain(|_, (_, _, t)| t.elapsed() < Duration::from_secs(60));
        c.get(&key).map(|(u, a, _)| (u.clone(), a.clone()))
    };
    let (user, agent_id) = match cached {
        Some(v) => v,
        None => {
            let r = sqlx::query(
                "SELECT a.token_hash, a.user_id, a.name, u.disabled,
                        a.revoked_at IS NOT NULL AS revoked, a.expires_at < now() AS expired
                   FROM ai_agents a JOIN users u ON u.id = a.user_id WHERE a.id = $1",
            )
            .bind(id)
            .fetch_optional(&st.pool)
            .await?
            .ok_or(ApiError::Unauthorized)?;
            let hash: String = r.get("token_hash");
            let s = secret.to_string();
            let ok = tokio::task::spawn_blocking(move || verify_password(&s, &hash))
                .await
                .unwrap_or(false);
            if !ok
                || r.get::<bool, _>("revoked")
                || r.get::<bool, _>("expired")
                || r.get::<bool, _>("disabled")
            {
                return Err(ApiError::Unauthorized);
            }
            let u = AuthUser {
                id: r.get("user_id"),
                name: format!("ia:{}", r.get::<String, _>("name")),
                role: Role::Viewer,
                agent: true,
            };
            cache()
                .recover()
                .insert(key, (u.clone(), id.to_string(), Instant::now()));
            let _ = sqlx::query("UPDATE ai_agents SET last_used_at = now() WHERE id = $1")
                .bind(id)
                .execute(&st.pool)
                .await;
            (u, id.to_string())
        }
    };
    if let Err(wait) = limiter().check(&format!("agent:{agent_id}"), AGENT_PER_MIN, Instant::now())
    {
        return Err(ApiError::TooMany(wait));
    }
    Ok(user)
}

fn forget_cached(user_id: i64) {
    cache().recover().retain(|_, (u, _, _)| u.id != user_id);
}

// ---------------------------------------------------------------------------------------------
// Gestion des agents (administrateur)

#[derive(Deserialize)]
pub struct NewAgent {
    name: String,
    #[serde(default)]
    missions: String,
    expires_days: Option<i64>,
}

fn clean(s: &str, n: usize) -> String {
    s.chars()
        .filter(|c| !c.is_control() || *c == '\n')
        .take(n)
        .collect::<String>()
        .trim()
        .to_string()
}

/// `POST /api/v1/agents` : nouveau compte IA ; le jeton n'est rendu qu'ici.
pub async fn create(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NewAgent>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let name = clean(&b.name, 64);
    if name.is_empty() {
        return Err(ApiError::BadRequest("nom de l'agent requis".into()));
    }
    let days = b.expires_days.unwrap_or(90);
    if !(1..=365).contains(&days) {
        return Err(ApiError::BadRequest("échéance de 1 à 365 jours".into()));
    }
    let id = random_token(12);
    let secret = random_token(32);
    let s2 = secret.clone();
    let hash = tokio::task::spawn_blocking(move || hash_password(&s2))
        .await
        .map_err(|e| ApiError::Internal(e.into()))??;
    let mut tx = st.pool.begin().await?;
    let user_id: i64 = sqlx::query_scalar(
        "INSERT INTO users (username, password_hash, role, kind) VALUES ($1, '!', 'viewer', 'agent') RETURNING id",
    )
    .bind(format!("ia-{}", id.to_lowercase()))
    .fetch_one(&mut *tx)
    .await?;
    let expires: Horodate = sqlx::query_scalar(
        "INSERT INTO ai_agents (id, user_id, name, missions, token_hash, created_by, expires_at)
         VALUES ($1, $2, $3, $4, $5, NULLIF($6, 0), now() + make_interval(days => $7)) RETURNING expires_at",
    )
    .bind(&id)
    .bind(user_id)
    .bind(&name)
    .bind(clean(&b.missions, 2000))
    .bind(&hash)
    .bind(u.id)
    .bind(days as i32)
    .fetch_one(&mut *tx)
    .await?;
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'agent_created', $2, $3)")
        .bind(u.id)
        .bind(&id)
        .bind(json!({ "name": name, "expires_days": days }))
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    tracing::info!(user = %u.name, agent = %id, "compte IA créé");
    Ok(Json(json!({
        "id": id, "name": name, "token": format!("ai1.{id}.{secret}"),
        "expires_at_utc": super::station::utc(expires),
        "note": "jeton rendu une seule fois : à déposer dans la configuration de l'agent, jamais dans une conversation, une URL ou un dépôt",
    })))
}

/// `GET /api/v1/agents` (administrateur).
pub async fn list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let rows = sqlx::query(
        "SELECT a.id, a.name, a.missions, a.created_at, a.expires_at, a.last_used_at, a.revoked_at,
                (SELECT count(*) FROM agent_proposals p WHERE p.agent_id = a.id AND p.status = 'pending') AS pending,
                (SELECT count(*) FROM agent_proposals p WHERE p.agent_id = a.id) AS total
           FROM ai_agents a ORDER BY a.created_at DESC",
    )
    .fetch_all(&st.pool)
    .await?;
    let t = |r: &sqlx::postgres::PgRow, c: &str| {
        r.get::<Option<Horodate>, _>(c).map(super::station::utc)
    };
    let items: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({ "id": r.get::<String, _>("id"), "name": r.get::<String, _>("name"),
                    "missions": r.get::<String, _>("missions"),
                    "created_at_utc": t(r, "created_at"), "expires_at_utc": t(r, "expires_at"),
                    "last_used_at_utc": t(r, "last_used_at"), "revoked_at_utc": t(r, "revoked_at"),
                    "pending": r.get::<i64, _>("pending"), "proposals": r.get::<i64, _>("total") })
        })
        .collect();
    Ok(Json(json!({ "agents": items })))
}

/// `DELETE /api/v1/agents/{id}` (administrateur) : révocation immédiate, propositions en attente expirées.
pub async fn revoke(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let user_id: Option<i64> = sqlx::query_scalar(
        "UPDATE ai_agents SET revoked_at = now() WHERE id = $1 AND revoked_at IS NULL RETURNING user_id",
    )
    .bind(&id)
    .fetch_optional(&st.pool)
    .await?;
    let user_id = user_id.ok_or(ApiError::NotFound)?;
    forget_cached(user_id);
    sqlx::query("UPDATE users SET disabled = true WHERE id = $1")
        .bind(user_id)
        .execute(&st.pool)
        .await?;
    sqlx::query("UPDATE agent_proposals SET status = 'expired', decided_at = now(), decision_note = 'agent révoqué' WHERE agent_id = $1 AND status = 'pending'")
        .bind(&id)
        .execute(&st.pool)
        .await?;
    sqlx::query("INSERT INTO moderation_log (actor, action, target) VALUES (NULLIF($1, 0), 'agent_revoked', $2)")
        .bind(u.id)
        .bind(&id)
        .execute(&st.pool)
        .await?;
    Ok(Json(json!({ "id": id, "revoked": true })))
}

// ---------------------------------------------------------------------------------------------
// Propositions

#[derive(Deserialize)]
pub struct NewProposal {
    kind: String,
    #[serde(default)]
    mountpoint: Option<String>,
    #[serde(default)]
    params: Value,
    title: String,
    rationale: String,
    #[serde(default)]
    evidence: Option<Value>,
}

/// Contrôle d'une proposition : genre connu, cible existante, paramètres valides.
async fn validate(st: &AppState, p: &NewProposal) -> ApiResult<Value> {
    if !KINDS.contains(&p.kind.as_str()) {
        return Err(ApiError::BadRequest(format!(
            "genre inconnu ; possibles : {}",
            KINDS.join(", ")
        )));
    }
    let needs_mp = matches!(
        p.kind.as_str(),
        "set_state" | "station_message" | "engine_toggle"
    );
    if needs_mp {
        let mp = p.mountpoint.as_deref().unwrap_or("");
        let exists: Option<String> =
            sqlx::query_scalar("SELECT mountpoint FROM bases WHERE mountpoint = $1")
                .bind(mp)
                .fetch_optional(&st.pool)
                .await?;
        if exists.is_none() {
            return Err(ApiError::BadRequest(
                "base inconnue (champ mountpoint)".into(),
            ));
        }
    }
    let params = match p.kind.as_str() {
        "set_state" => {
            let s = p.params["state"].as_str().unwrap_or("");
            if !["active", "degraded", "quarantine"].contains(&s) {
                return Err(ApiError::BadRequest(
                    "params.state : active, degraded ou quarantine".into(),
                ));
            }
            json!({ "state": s })
        }
        "station_message" => {
            let m = clean(p.params["message"].as_str().unwrap_or(""), 500);
            if m.is_empty() {
                return Err(ApiError::BadRequest(
                    "params.message : 1 à 500 caractères".into(),
                ));
            }
            let sev = p.params["severity"].as_str().unwrap_or("info");
            if !["info", "warning", "critical"].contains(&sev) {
                return Err(ApiError::BadRequest(
                    "params.severity : info, warning ou critical".into(),
                ));
            }
            json!({ "message": m, "severity": sev })
        }
        "engine_toggle" => {
            let ppp = p.params["ppp_enabled"].as_bool();
            let rtk = p.params["rtk_enabled"].as_bool();
            if ppp.is_none() && rtk.is_none() {
                return Err(ApiError::BadRequest(
                    "params : ppp_enabled et/ou rtk_enabled (booléens)".into(),
                ));
            }
            json!({ "ppp_enabled": ppp, "rtk_enabled": rtk })
        }
        "ack_alert" => {
            let id = p.params["alert_id"].as_i64().unwrap_or(0);
            let open: Option<i64> =
                sqlx::query_scalar("SELECT id FROM alerts WHERE id = $1 AND acked_at IS NULL")
                    .bind(id)
                    .fetch_optional(&st.pool)
                    .await?;
            if open.is_none() {
                return Err(ApiError::BadRequest(
                    "params.alert_id : alerte inconnue ou déjà acquittée".into(),
                ));
            }
            json!({ "alert_id": id })
        }
        _ => json!({}),
    };
    Ok(params)
}

/// `POST /api/v1/agent/proposals` (jeton d'agent).
pub async fn propose(
    State(st): State<AppState>,
    u: AuthUser,
    Body(p): Body<NewProposal>,
) -> ApiResult<Json<Value>> {
    if !u.agent {
        return Err(ApiError::Forbidden);
    }
    let agent: (String, String) =
        sqlx::query_as("SELECT id, name FROM ai_agents WHERE user_id = $1")
            .bind(u.id)
            .fetch_one(&st.pool)
            .await?;
    let title = clean(&p.title, 200);
    let rationale = clean(&p.rationale, 4000);
    if title.is_empty() || rationale.is_empty() {
        return Err(ApiError::BadRequest("title et rationale requis".into()));
    }
    if p.evidence
        .as_ref()
        .is_some_and(|e| e.to_string().len() > 16 * 1024)
    {
        return Err(ApiError::BadRequest("evidence : 16 Kio au plus".into()));
    }
    let pending: i64 = sqlx::query_scalar(
        "SELECT count(*) FROM agent_proposals WHERE agent_id = $1 AND status = 'pending'",
    )
    .bind(&agent.0)
    .fetch_one(&st.pool)
    .await?;
    if pending >= MAX_PENDING {
        return Err(ApiError::Conflict(format!(
            "{MAX_PENDING} propositions en attente au plus"
        )));
    }
    let params = validate(&st, &p).await?;
    let mp = p.mountpoint.clone().filter(|m| !m.is_empty());
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO agent_proposals (agent_id, kind, mountpoint, params, title, rationale, evidence)
         VALUES ($1, $2, $3, $4, $5, $6, $7) RETURNING id",
    )
    .bind(&agent.0)
    .bind(&p.kind)
    .bind(&mp)
    .bind(&params)
    .bind(&title)
    .bind(&rationale)
    .bind(&p.evidence)
    .fetch_one(&st.pool)
    .await?;
    crate::alerts::raise(
        &st.pool,
        &format!("agent:proposal:{id}"),
        crate::alerts::Level::Info,
        "ia",
        mp.as_deref(),
        &format!("proposition de l'agent {} : {title}", agent.1),
        Some(json!({ "proposal": id, "kind": p.kind })),
    )
    .await;
    Ok(Json(json!({ "id": id, "status": "pending" })))
}

#[derive(Deserialize)]
pub struct ListQuery {
    status: Option<String>,
    limit: Option<i64>,
}

/// `GET /api/v1/agent/proposals` : l'équipe voit tout ; un agent, les siennes.
pub async fn proposals(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<ListQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    // Propositions restées sans réponse 7 jours : expirées.
    sqlx::query("UPDATE agent_proposals SET status = 'expired', decided_at = now() WHERE status = 'pending' AND created_at < now() - interval '7 days'")
        .execute(&st.pool)
        .await?;
    let own: Option<i64> = u.agent.then_some(u.id);
    let rows = sqlx::query(
        "SELECT p.*, a.name AS agent_name, d.username AS decided_by_name FROM agent_proposals p
           JOIN ai_agents a ON a.id = p.agent_id LEFT JOIN users d ON d.id = p.decided_by
          WHERE ($1::text IS NULL OR p.status = $1) AND ($2::bigint IS NULL OR a.user_id = $2)
          ORDER BY p.status = 'pending' DESC, p.created_at DESC LIMIT $3",
    )
    .bind(q.status.as_deref().filter(|s| !s.is_empty()))
    .bind(own)
    .bind(q.limit.unwrap_or(100).clamp(1, 500))
    .fetch_all(&st.pool)
    .await?;
    let t = |r: &sqlx::postgres::PgRow, c: &str| {
        r.get::<Option<Horodate>, _>(c).map(super::station::utc)
    };
    let items: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({ "id": r.get::<i64, _>("id"), "agent_id": r.get::<String, _>("agent_id"),
                    "agent": r.get::<String, _>("agent_name"), "kind": r.get::<String, _>("kind"),
                    "mountpoint": r.get::<Option<String>, _>("mountpoint"),
                    "params": r.get::<Value, _>("params"), "title": r.get::<String, _>("title"),
                    "rationale": r.get::<String, _>("rationale"),
                    "evidence": r.get::<Option<Value>, _>("evidence"),
                    "status": r.get::<String, _>("status"), "created_at_utc": t(r, "created_at"),
                    "decided_at_utc": t(r, "decided_at"),
                    "decided_by": r.get::<Option<String>, _>("decided_by_name"),
                    "decision_note": r.get::<Option<String>, _>("decision_note"),
                    "result": r.get::<Option<Value>, _>("result") })
        })
        .collect();
    let pending = items.iter().filter(|i| i["status"] == "pending").count();
    Ok(Json(json!({ "pending": pending, "proposals": items })))
}

#[derive(Deserialize, Default)]
pub struct Decision {
    #[serde(default)]
    note: Option<String>,
}

/// Exécute une proposition approuvée, au nom de l'opérateur.
async fn execute(
    st: &AppState,
    u: &AuthUser,
    id: i64,
    kind: &str,
    mp: Option<&str>,
    params: &Value,
) -> ApiResult<Value> {
    let reason = format!("agent:{id}");
    Ok(match kind {
        "note" => json!({ "noted": true }),
        "set_state" => {
            let s = params["state"].as_str().unwrap_or("");
            let _ = super::bases::set_state_inner(st, mp.unwrap_or(""), s, &reason).await?;
            json!({ "state": s })
        }
        "station_message" => {
            let seq: i64 =
                sqlx::query_scalar("SELECT station_event($1, 'operator_message', $2, $3, $4)")
                    .bind(mp.unwrap_or(""))
                    .bind(params["severity"].as_str().unwrap_or("info"))
                    .bind(params["message"].as_str().unwrap_or(""))
                    .bind(json!({ "proposal": id }))
                    .fetch_one(&st.pool)
                    .await?;
            json!({ "event_seq": seq })
        }
        "engine_toggle" => {
            if let Some(v) = params["ppp_enabled"].as_bool() {
                sqlx::query(
                    "UPDATE bases SET ppp_enabled = $2, updated_at = now() WHERE mountpoint = $1",
                )
                .bind(mp.unwrap_or(""))
                .bind(v)
                .execute(&st.pool)
                .await?;
            }
            if let Some(v) = params["rtk_enabled"].as_bool() {
                sqlx::query(
                    "UPDATE bases SET rtk_enabled = $2, updated_at = now() WHERE mountpoint = $1",
                )
                .bind(mp.unwrap_or(""))
                .bind(v)
                .execute(&st.pool)
                .await?;
            }
            params.clone()
        }
        "ack_alert" => {
            let n = sqlx::query("UPDATE alerts SET acked_at = now(), acked_by = $2 WHERE id = $1 AND acked_at IS NULL")
                .bind(params["alert_id"].as_i64().unwrap_or(0))
                .bind(&u.name)
                .execute(&st.pool)
                .await?
                .rows_affected();
            json!({ "acked": n == 1 })
        }
        _ => return Err(ApiError::BadRequest("genre inconnu".into())),
    })
}

async fn decide(
    st: AppState,
    u: AuthUser,
    id: i64,
    approve: bool,
    note: Option<String>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if u.agent {
        return Err(ApiError::Forbidden);
    }
    let r = sqlx::query("SELECT kind, mountpoint, params FROM agent_proposals WHERE id = $1 AND status = 'pending' FOR UPDATE SKIP LOCKED")
        .bind(id)
        .fetch_optional(&st.pool)
        .await?
        .ok_or_else(|| ApiError::Conflict("proposition inconnue ou déjà traitée".into()))?;
    let kind: String = r.get("kind");
    let mp: Option<String> = r.get("mountpoint");
    let params: Value = r.get("params");
    let note = note.map(|n| clean(&n, 500)).filter(|n| !n.is_empty());
    let (status, result) = if !approve {
        ("rejected", None)
    } else {
        match execute(&st, &u, id, &kind, mp.as_deref(), &params).await {
            Ok(v) => (if kind == "note" { "noted" } else { "approved" }, Some(v)),
            Err(e) => ("failed", Some(json!({ "error": e.to_string() }))),
        }
    };
    let n = sqlx::query(
        "UPDATE agent_proposals SET status = $2, decided_by = NULLIF($3, 0), decided_at = now(), decision_note = $4, result = $5
          WHERE id = $1 AND status = 'pending'",
    )
    .bind(id)
    .bind(status)
    .bind(u.id)
    .bind(&note)
    .bind(&result)
    .execute(&st.pool)
    .await?
    .rows_affected();
    if n == 0 {
        return Err(ApiError::Conflict("proposition déjà traitée".into()));
    }
    crate::alerts::resolve(&st.pool, &format!("agent:proposal:{id}")).await;
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), $2, $3, $4)")
        .bind(u.id)
        .bind(format!("agent_proposal_{status}"))
        .bind(id.to_string())
        .bind(json!({ "kind": kind, "mountpoint": mp, "result": result }))
        .execute(&st.pool)
        .await?;
    tracing::info!(user = %u.name, proposal = id, status, "proposition d'agent traitée");
    Ok(Json(
        json!({ "id": id, "status": status, "result": result }),
    ))
}

/// `POST /api/v1/agent/proposals/{id}/approve` (opérateur).
pub async fn approve(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    b: Option<Json<Decision>>,
) -> ApiResult<Json<Value>> {
    decide(st, u, id, true, b.and_then(|Json(d)| d.note)).await
}

/// `POST /api/v1/agent/proposals/{id}/reject` (opérateur).
pub async fn reject(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    b: Option<Json<Decision>>,
) -> ApiResult<Json<Value>> {
    decide(st, u, id, false, b.and_then(|Json(d)| d.note)).await
}

// ---------------------------------------------------------------------------------------------
// Vue d'ensemble pour une mission

/// `GET /api/v1/agent/brief` (équipe et agents) : l'état du réseau en une lecture — bases (état,
/// santé, fraîcheur, PPP, RTK, verdict réseau, constats du flux), alertes ouvertes, caster
/// (sessions), SSR, rapports d'erreur ouverts. Aucune position, aucune adresse.
pub async fn brief(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    Ok(Json(brief_value(&st).await?))
}

/// `GET /api/v1/fleet/agents` (équipe) : agent réseau — modes communs (avec les bases touchées)
/// et diagnostics rendus par les agents de chaque station.
pub async fn fleet_agents(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let f = crate::fleet::compute(&st.pool).await?;
    Ok(Json(json!({
        "at_utc": f.at_utc, "watched": f.watched, "reporting": f.reporting,
        "common_ratio": crate::fleet::COMMON_RATIO,
        "events": f.events, "stations": f.stations, "external_ai": false,
    })))
}

/// Le résumé de situation, aussi envoyé à un agent par « Demander à l’assistant IA ».
pub async fn brief_value(st: &AppState) -> Result<Value, ApiError> {
    let bases = sqlx::query(
        "SELECT b.mountpoint, b.state, b.origin, b.health_score,
                extract(epoch FROM now() - b.last_seen_at)::float8 AS age_s, b.ref_source,
                b.ppp_enabled, b.rtk_enabled, p.status AS ppp, r.status AS rtk, n.verdict AS network,
                a.codes AS advice
           FROM bases b
           LEFT JOIN base_ppp_state p USING (mountpoint) LEFT JOIN base_rtk_state r USING (mountpoint)
           LEFT JOIN base_network n USING (mountpoint) LEFT JOIN station_advice_state a USING (mountpoint)
          WHERE b.state <> 'archived' ORDER BY b.mountpoint",
    )
    .fetch_all(&st.pool)
    .await?;
    let bases: Vec<Value> = bases
        .iter()
        .map(|r| {
            json!({ "mountpoint": r.get::<String, _>("mountpoint"), "state": r.get::<String, _>("state"),
                    "origin": r.get::<String, _>("origin"), "health_score": r.get::<Option<i32>, _>("health_score"),
                    "last_seen_age_s": r.get::<Option<f64>, _>("age_s").map(|v| v.round()),
                    "reference": r.get::<Option<String>, _>("ref_source"),
                    "ppp": if r.get::<bool, _>("ppp_enabled") { json!(r.get::<Option<String>, _>("ppp")) } else { json!("off") },
                    "rtk": if r.get::<bool, _>("rtk_enabled") { json!(r.get::<Option<String>, _>("rtk")) } else { json!("off") },
                    "network_verdict": r.get::<Option<String>, _>("network"),
                    "advice": r.get::<Option<Value>, _>("advice") })
        })
        .collect();
    let alerts: Vec<Value> = sqlx::query(
        "SELECT id, key, level, source, mountpoint, message, opened_at, acked_at IS NOT NULL AS acked
           FROM alerts WHERE resolved_at IS NULL ORDER BY opened_at DESC LIMIT 200",
    )
    .fetch_all(&st.pool)
    .await?
    .iter()
    .map(|r| {
        json!({ "id": r.get::<i64, _>("id"), "key": r.get::<String, _>("key"), "level": r.get::<String, _>("level"),
                "source": r.get::<String, _>("source"), "mountpoint": r.get::<Option<String>, _>("mountpoint"),
                "message": r.get::<String, _>("message"),
                "opened_at_utc": super::station::utc(r.get("opened_at")), "acked": r.get::<bool, _>("acked") })
    })
    .collect();
    let sessions: Value = sqlx::query_scalar(
        "SELECT json_build_object('sources', count(*) FILTER (WHERE kind = 'source'),
                                  'clients', count(*) FILTER (WHERE kind = 'client'))
           FROM sessions WHERE ended_at IS NULL",
    )
    .fetch_one(&st.pool)
    .await?;
    let ssr: Option<Value> = sqlx::query_scalar(
        "SELECT json_build_object('status', status, 'detail', detail, 'n_sats', n_sats,
                                  'n_providers', n_providers, 'spread_orbit_m', spread_orbit_m)
           FROM ssr_state WHERE id = 1",
    )
    .fetch_optional(&st.pool)
    .await?;
    let reports: Vec<Value> = sqlx::query(
        "SELECT origin, software, code, message, sum(count)::bigint AS n FROM error_reports
          WHERE last_at > now() - interval '24 hours'
            AND fingerprint NOT IN (SELECT fingerprint FROM error_report_status WHERE status IN ('fixed', 'ignored'))
          GROUP BY 1, 2, 3, 4 ORDER BY 5 DESC LIMIT 20",
    )
    .fetch_all(&st.pool)
    .await
    .unwrap_or_default()
    .iter()
    .map(|r| {
        json!({ "origin": r.get::<String, _>("origin"), "software": r.get::<String, _>("software"),
                "code": r.get::<String, _>("code"), "message": r.get::<String, _>("message"),
                "count_24h": r.get::<i64, _>("n") })
    })
    .collect();
    // Agent réseau et agents des stations (internes, sans IA externe) : ce qu'ils concluent déjà.
    let fleet = crate::fleet::compute(&st.pool)
        .await
        .map(|f| json!({"events": f.events, "stations": f.stations, "reporting": f.reporting}))
        .unwrap_or(Value::Null);
    Ok(json!({
        "generated_at_utc": super::station::utc(Horodate::now()),
        "bases": bases, "alerts_open": alerts, "caster_sessions": sessions, "ssr": ssr,
        "error_reports_24h": reports,
        "internal_agents": fleet,
        "proposal_kinds": KINDS,
    }))
}

// ---------------------------------------------------------------------------------------------
// « Demander à l’assistant IA » : escalade vers un modèle d’IA, dans un budget (module `ai`).

#[derive(Deserialize)]
pub struct AskBody {
    question: String,
    mountpoint: Option<String>,
}

/// `GET /api/v1/ai/budget` : budget du mois, dépense, modèle, clé configurée ou non.
pub async fn ai_budget(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let b = crate::ai::budget(&st.pool, &st.cfg)
        .await
        .map_err(ApiError::Internal)?;
    Ok(Json(serde_json::to_value(b).unwrap_or(Value::Null)))
}

#[derive(Deserialize)]
pub struct BudgetBody {
    monthly_eur: Option<f64>,
    per_request_max_eur: Option<f64>,
    model: Option<String>,
}

/// `PATCH /api/v1/ai/budget` (administrateur).
pub async fn ai_set_budget(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<BudgetBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    if let Some(v) = b.monthly_eur {
        sqlx::query("UPDATE ai_budget SET monthly_eur = $1, updated_at = now() WHERE id = 1")
            .bind(v.clamp(0.0, 10_000.0))
            .execute(&st.pool)
            .await?;
    }
    if let Some(v) = b.per_request_max_eur {
        sqlx::query(
            "UPDATE ai_budget SET per_request_max_eur = $1, updated_at = now() WHERE id = 1",
        )
        .bind(v.clamp(0.0, 100.0))
        .execute(&st.pool)
        .await?;
    }
    if let Some(m) = b.model {
        let m = m.trim();
        if m.is_empty()
            || m.len() > 60
            || !m
                .chars()
                .all(|c| c.is_ascii_alphanumeric() || matches!(c, '-' | '.' | '_'))
        {
            return Err(ApiError::BadRequest("modèle invalide".into()));
        }
        sqlx::query("UPDATE ai_budget SET model = $1, updated_at = now() WHERE id = 1")
            .bind(m)
            .execute(&st.pool)
            .await?;
    }
    ai_budget(State(st), u).await
}

/// `POST /api/v1/ai/ask` (opérateur) : pose une question à un agent avec le résumé de situation (et
/// la fiche de la base visée) ; la réponse est journalisée. Refusée hors budget.
pub async fn ai_ask(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<AskBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let question = clean(&b.question, 2000);
    if question.len() < 5 {
        return Err(ApiError::BadRequest("question trop courte".into()));
    }
    let mp = b
        .mountpoint
        .as_deref()
        .map(str::trim)
        .filter(|m| !m.is_empty())
        .map(|m| m.to_string());
    if let Some(m) = &mp {
        if !crate::castercfg::valid_mountpoint(m) {
            return Err(ApiError::BadRequest("mountpoint invalide".into()));
        }
    }
    // Contexte : le résumé des comptes IA (sans trace ni identifiant), plus la base visée.
    let mut ctx = brief_value(&st).await?;
    if let Some(m) = &mp {
        if let Ok(base) = super::bases::load(&st, m).await {
            ctx["base"] = base;
        }
        let sky: Option<Value> = sqlx::query_scalar(
            "SELECT suite FROM stream_sky WHERE mountpoint = $1 ORDER BY at DESC LIMIT 1",
        )
        .bind(m)
        .fetch_optional(&st.pool)
        .await?;
        if let Some(s) = sky {
            ctx["base_stream_suite"] = s;
        }
    }
    let context = crate::ai::truncate_context(
        &serde_json::to_string(&ctx).unwrap_or_default(),
        crate::ai::MAX_CONTEXT_CHARS,
    );
    let budget = crate::ai::budget(&st.pool, &st.cfg)
        .await
        .map_err(ApiError::Internal)?;
    let model = budget.budget.model.clone();
    let worst = match crate::ai::check_budget(&st.cfg, &budget, context.len() + question.len()) {
        Ok(w) => w,
        Err(e) => {
            sqlx::query(
                "INSERT INTO ai_requests (created_by, mountpoint, question, model, context_chars, status, error, finished_at)
                 VALUES ($1, $2, $3, $4, $5, 'refused', $6, now())",
            )
            .bind(u.id)
            .bind(&mp)
            .bind(&question)
            .bind(&model)
            .bind(context.len() as i32)
            .bind(&e)
            .execute(&st.pool)
            .await?;
            return Err(ApiError::Conflict(e));
        }
    };
    // Réservée au coût estimé le temps de l'appel (deux opérateurs ne dépassent pas le budget).
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO ai_requests (created_by, mountpoint, question, model, context_chars, status, cost_eur)
         VALUES ($1, $2, $3, $4, $5, 'pending', $6) RETURNING id",
    )
    .bind(u.id)
    .bind(&mp)
    .bind(&question)
    .bind(&model)
    .bind(context.len() as i32)
    .bind(worst)
    .fetch_one(&st.pool)
    .await?;
    match crate::ai::ask(&st.cfg, &model, &context, &question).await {
        Ok(a) => {
            let cost = crate::ai::cost_eur(&st.cfg, a.input_tokens, a.output_tokens);
            sqlx::query(
                "UPDATE ai_requests SET status = 'done', answer = $2, model = $3, input_tokens = $4,
                        output_tokens = $5, cost_eur = $6, finished_at = now() WHERE id = $1",
            )
            .bind(id)
            .bind(&a.text)
            .bind(&a.model)
            .bind(a.input_tokens as i32)
            .bind(a.output_tokens as i32)
            .bind(cost)
            .execute(&st.pool)
            .await?;
            Ok(Json(json!({
                "id": id, "status": "done", "answer": a.text, "model": a.model,
                "input_tokens": a.input_tokens, "output_tokens": a.output_tokens, "cost_eur": cost,
            })))
        }
        Err(e) => {
            let msg = e.to_string();
            sqlx::query(
                "UPDATE ai_requests SET status = 'failed', error = $2, cost_eur = NULL, finished_at = now() WHERE id = $1",
            )
            .bind(id)
            .bind(&msg)
            .execute(&st.pool)
            .await?;
            Err(ApiError::Internal(anyhow::anyhow!(
                "appel à un agent : {msg}"
            )))
        }
    }
}

/// `GET /api/v1/ai/requests` : journal des demandes (les 50 dernières).
pub async fn ai_requests(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let rows = sqlx::query(
        "SELECT r.id, r.created_at, u.username AS by, r.mountpoint, r.question, r.model, r.status,
                r.answer, r.error, r.input_tokens, r.output_tokens, r.cost_eur, r.context_chars
           FROM ai_requests r LEFT JOIN users u ON u.id = r.created_by
          ORDER BY r.id DESC LIMIT 50",
    )
    .fetch_all(&st.pool)
    .await?;
    let v: Vec<Value> = rows
        .iter()
        .map(|r| {
            json!({ "id": r.get::<i64, _>("id"), "created_at": r.get::<Horodate, _>("created_at"),
                    "by": r.get::<Option<String>, _>("by"), "mountpoint": r.get::<Option<String>, _>("mountpoint"),
                    "question": r.get::<String, _>("question"), "model": r.get::<String, _>("model"),
                    "status": r.get::<String, _>("status"), "answer": r.get::<Option<String>, _>("answer"),
                    "error": r.get::<Option<String>, _>("error"),
                    "input_tokens": r.get::<Option<i32>, _>("input_tokens"), "output_tokens": r.get::<Option<i32>, _>("output_tokens"),
                    "cost_eur": r.get::<Option<f64>, _>("cost_eur"), "context_chars": r.get::<i32, _>("context_chars") })
        })
        .collect();
    Ok(Json(json!({ "requests": v })))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn portee_d_un_agent() {
        assert!(check_scope(&Method::GET, "/api/v1/bases").is_ok());
        assert!(check_scope(&Method::GET, "/api/v1/agent/brief").is_ok());
        assert!(check_scope(&Method::POST, "/api/v1/agent/proposals").is_ok());
        assert!(check_scope(&Method::POST, "/api/v1/bases/STN/state").is_err());
        assert!(check_scope(&Method::POST, "/api/v1/agent/proposals/3/approve").is_err());
        assert!(check_scope(&Method::DELETE, "/api/v1/agents/x").is_err());
        assert!(check_scope(&Method::GET, "/api/v1/rovers").is_ok());
        assert!(check_scope(&Method::GET, "/api/v1/rovers/12").is_err());
        // Statistiques agrégées : permises ; carte et détail : jamais.
        assert!(check_scope(&Method::GET, "/api/v1/rovers/stats").is_ok());
        assert!(check_scope(&Method::GET, "/api/v1/rovers/stats/").is_ok());
        assert!(check_scope(&Method::GET, "/api/v1/rovers/map").is_err());
        assert!(check_scope(&Method::GET, "/api/v1/rovers/stats/12").is_err());
        assert!(check_scope(&Method::POST, "/api/v1/rovers/stats").is_err());
        assert!(check_scope(&Method::GET, "/api/v1/moderation/flags").is_err());
        assert!(parse_token(&format!("ai1.{}.{}", "a".repeat(12), "b".repeat(32))).is_some());
        assert!(parse_token("ai1.court.x").is_none());
    }
}
