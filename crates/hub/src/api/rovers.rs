//! Rovers : sessions en cours évaluées d'après leur GGA, détail d'une session, statistiques ;
//! modération : signalements, coupures, blocages d'adresses, journal.
//!
//! Vie privée : les positions sont arrondies (≈ 100 m dans les listes, ≈ 10 m dans le détail d'une
//! session, réservé à l'équipe) ; la carte de densité ne montre que les mailles de 0,1° vues par au
//! moins trois sessions. Un propriétaire de base ne voit que les statistiques agrégées de ses bases.

use crate::auth::{AuthUser, Role};
use crate::castercfg::{normalize_prefix, prefix_contains};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::{Path, Query, State};
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

async fn log_action(
    st: &AppState,
    u: &AuthUser,
    action: &str,
    target: &str,
    reason: Option<&str>,
    details: Value,
) -> ApiResult<()> {
    sqlx::query("INSERT INTO moderation_log (actor, action, target, reason, details) VALUES ($1, $2, $3, $4, $5)")
        .bind(u.id)
        .bind(action)
        .bind(target)
        .bind(reason)
        .bind(details)
        .execute(&st.pool)
        .await?;
    Ok(())
}

const FIX_PCT: &str = "CASE WHEN (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s) > 0
    THEN round((100 * r.time_fix_s / (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s))::numeric, 1) END";

/// Rovers connectés, avec leur évaluation et leurs signalements ouverts.
pub async fn list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let q = format!(
        "SELECT COALESCE(json_agg(t ORDER BY t.started_at DESC), '[]'::json) FROM (
           SELECT s.id AS session_id, s.caster_id, s.mountpoint AS requested,
                  COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, s.ip, s.user_agent, s.started_at,
                  extract(epoch FROM now() - s.started_at)::bigint AS duration_s, s.sent_bytes,
                  round(s.distance_km::numeric, 1) AS distance_km,
                  round(s.lat::numeric, 3) AS lat, round(s.lon::numeric, 3) AS lon,
                  r.class, round(r.class_confidence::numeric, 2) AS confidence, r.dominant_class, r.software,
                  r.last_quality AS quality, r.last_nsats AS nsats, r.last_hdop AS hdop, r.last_diff_age AS diff_age,
                  round(r.speed_ms::numeric, 2) AS speed_ms, r.ttff_s, r.gga_count, r.gga_bad_count, r.fix_losses,
                  {FIX_PCT} AS fix_pct,
                  (SELECT COALESCE(json_agg(json_build_object('id', f.id, 'code', f.code, 'level', f.level, 'message', f.message)
                                            ORDER BY f.opened_at), '[]'::json)
                     FROM rover_flags f WHERE f.closed_at IS NULL
                      AND (f.session_id = s.id OR (f.session_id IS NULL AND f.ip = s.ip))) AS flags
             FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id
            WHERE s.ended_at IS NULL AND s.kind = 'client') t"
    );
    let v: Value = sqlx::query_scalar(sqlx::AssertSqlSafe(q))
        .fetch_one(&st.pool)
        .await?;
    Ok(Json(v))
}

/// Une session : résumé, trace des dernières 24 h (≈ 10 m), signalements.
pub async fn get_one(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let q = format!(
        "SELECT json_build_object(
           'session', (SELECT row_to_json(x) FROM (
               SELECT s.id AS session_id, s.caster_id, s.kind, s.mountpoint AS requested,
                      COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, s.ip, s.user_agent,
                      s.started_at, s.ended_at, extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at)::bigint AS duration_s,
                      s.sent_bytes, round(s.distance_km::numeric, 1) AS distance_km, {FIX_PCT} AS fix_pct,
                      r.class, round(r.class_confidence::numeric, 2) AS confidence, r.dominant_class, r.software, r.last_quality AS quality, r.last_nsats AS nsats,
                      r.last_hdop AS hdop, r.last_diff_age AS diff_age, r.last_alt AS alt, r.speed_ms, r.gga_count, r.gga_bad_count,
                      r.first_gga_at, r.first_fix_at, r.ttff_s, r.time_fix_s, r.time_float_s, r.time_dgnss_s, r.time_single_s,
                      r.fix_losses, round(r.travelled_m::numeric) AS travelled_m, r.max_speed_ms, r.alt_min, r.alt_max,
                      r.distance_max_km, r.jumps, r.class_seconds
                 FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id WHERE s.id = $1) x),
           'track', COALESCE((SELECT json_agg(json_build_object('at', at, 'lat', round(lat::numeric, 4), 'lon', round(lon::numeric, 4),
                                   'alt', round(alt::numeric, 1), 'quality', quality, 'nsats', nsats, 'speed_ms', round(speed_ms::numeric, 2),
                                   'mountpoint', mountpoint) ORDER BY at)
                                FROM gga_points WHERE session_id = $1 AND at > now() - interval '24 hours'), '[]'::json),
           'flags', COALESCE((SELECT json_agg(f ORDER BY f.opened_at DESC) FROM (
               SELECT id, code, level, message, details, opened_at, last_seen_at, closed_at, acked_at,
                      (SELECT username FROM users WHERE id = acked_by) AS acked_by
                 FROM rover_flags WHERE session_id = $1) f), '[]'::json))"
    );
    let v: Value = sqlx::query_scalar(sqlx::AssertSqlSafe(q))
        .bind(id)
        .fetch_one(&st.pool)
        .await?;
    if v["session"].is_null() {
        return Err(ApiError::NotFound);
    }
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct StatsQuery {
    days: Option<i64>,
    mountpoint: Option<String>,
}

/// Statistiques des rovers sur une période, pour le réseau ou une base.
pub async fn stats(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<StatsQuery>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        let Some(mp) = &q.mountpoint else {
            return Err(ApiError::BadRequest(
                "un propriétaire doit préciser l'une de ses bases (mountpoint)".into(),
            ));
        };
        let owner: Option<Option<i64>> =
            sqlx::query_scalar("SELECT owner_id FROM bases WHERE mountpoint = $1")
                .bind(mp)
                .fetch_optional(&st.pool)
                .await?;
        if owner.flatten() != Some(u.id) {
            return Err(ApiError::Forbidden);
        }
    }
    let days = q.days.unwrap_or(7).clamp(1, 365);
    let v: Value = sqlx::query_scalar(
        "WITH rs AS (
           SELECT s.id, s.ip, s.started_at, COALESCE(s.ended_at, now()) AS ended,
                  COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, s.distance_km,
                  extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at) AS dur_s,
                  r.dominant_class, r.software, r.ttff_s, r.time_fix_s, r.time_float_s, r.time_dgnss_s, r.time_single_s,
                  r.fix_losses, r.distance_max_km, r.gga_count
             FROM sessions s JOIN rover_sessions r ON r.session_id = s.id
            WHERE s.kind = 'client' AND s.started_at > now() - make_interval(days => $1)
              AND ($2::text IS NULL OR s.mountpoint = $2 OR s.virtual_mountpoint = $2))
         SELECT json_build_object(
           'days', $1, 'mountpoint', $2::text,
           'sessions', (SELECT count(*) FROM rs),
           'distinct_ips', (SELECT count(DISTINCT ip) FROM rs),
           'hours', (SELECT round((COALESCE(sum(dur_s), 0) / 3600)::numeric, 1) FROM rs),
           'fix_pct', (SELECT round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) FROM rs),
           'ttff_median_s', (SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) FROM rs WHERE ttff_s IS NOT NULL),
           'quality_hours', (SELECT json_build_object('fix', round((sum(time_fix_s) / 3600)::numeric, 2), 'float', round((sum(time_float_s) / 3600)::numeric, 2),
                                                     'dgnss', round((sum(time_dgnss_s) / 3600)::numeric, 2), 'single', round((sum(time_single_s) / 3600)::numeric, 2)) FROM rs),
           'by_class', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) FROM (
               SELECT dominant_class AS class, count(*) AS sessions, round((sum(dur_s) / 3600)::numeric, 1) AS hours FROM rs GROUP BY 1) c), '[]'::json),
           'by_software', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) FROM (
               SELECT COALESCE(software, 'inconnu') AS software, count(*) AS sessions FROM rs GROUP BY 1 ORDER BY 2 DESC LIMIT 15) c), '[]'::json),
           'by_base', COALESCE((SELECT json_agg(b ORDER BY b.sessions DESC) FROM (
               SELECT served AS mountpoint, count(*) AS sessions, round((sum(dur_s) / 3600)::numeric, 1) AS hours,
                      round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) AS fix_pct,
                      round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) AS ttff_median_s,
                      round(percentile_cont(0.5) WITHIN GROUP (ORDER BY distance_km)::numeric, 1) AS distance_median_km,
                      sum(fix_losses) AS fix_losses
                 FROM rs WHERE served IS NOT NULL GROUP BY served ORDER BY count(*) DESC LIMIT 50) b), '[]'::json),
           'distance_histogram', COALESCE((SELECT json_agg(h ORDER BY h.lo) FROM (
               SELECT CASE WHEN distance_km < 5 THEN 0 WHEN distance_km < 10 THEN 5 WHEN distance_km < 20 THEN 10
                           WHEN distance_km < 35 THEN 20 WHEN distance_km < 50 THEN 35 ELSE 50 END AS lo, count(*) AS sessions
                 FROM rs WHERE distance_km IS NOT NULL GROUP BY 1) h), '[]'::json),
           'by_hour_utc', COALESCE((SELECT json_agg(h ORDER BY h.hour) FROM (
               SELECT extract(hour FROM started_at AT TIME ZONE 'UTC')::int AS hour, count(*) AS sessions FROM rs GROUP BY 1) h), '[]'::json),
           'heatmap', COALESCE((SELECT json_agg(c) FROM (
               SELECT round(g.lat::numeric, 1) AS lat, round(g.lon::numeric, 1) AS lon, count(DISTINCT g.session_id) AS sessions
                 FROM gga_points g WHERE g.session_id IN (SELECT id FROM rs) GROUP BY 1, 2
               HAVING count(DISTINCT g.session_id) >= 3) c), '[]'::json),
           'flags', COALESCE((SELECT json_agg(f ORDER BY f.n DESC) FROM (
               SELECT code, count(*) AS n FROM rover_flags
                WHERE opened_at > now() - make_interval(days => $1)
                  AND (session_id IN (SELECT id FROM rs) OR ($2::text IS NULL AND session_id IS NULL))
                GROUP BY code) f), '[]'::json))",
    )
    .bind(days as i32)
    .bind(&q.mountpoint)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

// ---------------------------------------------------------------------------------------------
// Modération

#[derive(Deserialize)]
pub struct FlagsQuery {
    open: Option<bool>,
    limit: Option<i64>,
}

pub async fn flags(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<FlagsQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.opened_at DESC), '[]'::json) FROM (
           SELECT f.id, f.session_id, f.ip, f.code, f.level, f.message, f.details, f.opened_at, f.last_seen_at, f.closed_at,
                  f.acked_at, (SELECT username FROM users WHERE id = f.acked_by) AS acked_by,
                  s.caster_id, s.user_agent, COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, (s.ended_at IS NULL) AS live,
                  r.software, r.dominant_class
             FROM rover_flags f LEFT JOIN sessions s ON s.id = f.session_id LEFT JOIN rover_sessions r ON r.session_id = f.session_id
            WHERE ($1::bool IS NULL OR (f.closed_at IS NULL) = $1)
            ORDER BY f.opened_at DESC LIMIT $2) t",
    )
    .bind(q.open)
    .bind(q.limit.unwrap_or(200).clamp(1, 2000))
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

/// Compte des signalements ouverts (tuile de la vue Rovers).
pub async fn flags_summary(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object('open', count(*), 'warnings', count(*) FILTER (WHERE level = 'warning'),
                'warnings_unacked', count(*) FILTER (WHERE level = 'warning' AND acked_at IS NULL),
                'infos', count(*) FILTER (WHERE level = 'info'))
           FROM rover_flags WHERE closed_at IS NULL",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn ack_flag(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let code: Option<String> = sqlx::query_scalar(
        "UPDATE rover_flags SET acked_by = $2, acked_at = now() WHERE id = $1 RETURNING code",
    )
    .bind(id)
    .bind(u.id)
    .fetch_optional(&st.pool)
    .await?;
    let Some(code) = code else {
        return Err(ApiError::NotFound);
    };
    log_action(
        &st,
        &u,
        "acquitter",
        &format!("signalement {id}"),
        None,
        json!({"code": code}),
    )
    .await?;
    Ok(Json(json!({"id": id, "acked": true})))
}

#[derive(Deserialize)]
pub struct Reason {
    reason: Option<String>,
}

/// Coupe une session client encore ouverte (identifiant de session du hub).
pub async fn drop_rover(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    Body(b): Body<Reason>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let row: Option<(i64, Option<String>, Option<String>)> = sqlx::query_as(
        "SELECT caster_id, ip, user_agent FROM sessions WHERE id = $1 AND ended_at IS NULL AND kind = 'client'",
    )
    .bind(id)
    .fetch_optional(&st.pool)
    .await?;
    let Some((caster_id, ip, ua)) = row else {
        return Err(ApiError::NotFound);
    };
    let r = st
        .mapi
        .drop_session(caster_id)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    log_action(
        &st,
        &u,
        "couper",
        &format!("session {id}"),
        b.reason.as_deref(),
        json!({"caster_id": caster_id, "ip": ip, "user_agent": ua}),
    )
    .await?;
    Ok(Json(json!({"session_id": id, "result": r})))
}

pub async fn list_blocks(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.created_at DESC), '[]'::json) FROM (
           SELECT b.id, b.prefix, b.quota, b.reason, b.created_at, b.expires_at, b.lifted_at,
                  (SELECT username FROM users WHERE id = b.created_by) AS created_by,
                  (b.lifted_at IS NULL AND (b.expires_at IS NULL OR b.expires_at > now())) AS active
             FROM ip_blocks b WHERE b.lifted_at IS NULL OR b.lifted_at > now() - interval '30 days'
            ORDER BY b.created_at DESC LIMIT 500) t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct NewBlock {
    prefix: String,
    /// 0 = bloqué (par défaut), n = au plus n connexions simultanées.
    quota: Option<i32>,
    reason: String,
    /// Durée ; sans durée, le blocage reste jusqu'à sa levée.
    hours: Option<i64>,
    /// Couper aussi les sessions client en cours depuis ce préfixe (vrai par défaut si bloqué).
    drop_sessions: Option<bool>,
}

pub async fn create_block(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NewBlock>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let prefix = normalize_prefix(&b.prefix).ok_or_else(|| {
        ApiError::BadRequest("préfixe IP invalide (ex. 192.0.2.7 ou 192.0.2.0/24)".into())
    })?;
    let len = prefix
        .split_once('/')
        .and_then(|(_, l)| l.parse::<u8>().ok());
    if let Some(l) = len {
        let min = if prefix.contains(':') { 32 } else { 16 };
        if l < min {
            return Err(ApiError::BadRequest(format!(
                "préfixe trop large : /{min} au plus large, pour ne pas couper une partie du réseau par erreur"
            )));
        }
    }
    if b.reason.trim().is_empty() {
        return Err(ApiError::BadRequest("motif requis".into()));
    }
    let quota = b.quota.unwrap_or(0);
    if quota < 0 {
        return Err(ApiError::BadRequest("quota négatif".into()));
    }
    // Ne jamais bloquer le hub lui-même (boucle locale, abonnements internes, tunnel).
    let mut protected: Vec<String> = vec!["127.0.0.1".into(), "::1".into()];
    protected.extend(
        sqlx::query_scalar::<_, String>(
            "SELECT DISTINCT ip FROM sessions WHERE kind = 'hub' AND ended_at IS NULL AND ip IS NOT NULL",
        )
        .fetch_all(&st.pool)
        .await?,
    );
    if st.vpn.enabled {
        protected.push(format!("{}.1", st.vpn.subnet));
    }
    if let Some(p) = protected.iter().find(|ip| prefix_contains(&prefix, ip)) {
        return Err(ApiError::BadRequest(format!(
            "ce préfixe contient {p}, utilisée par le hub lui-même"
        )));
    }
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO ip_blocks (prefix, quota, reason, created_by, expires_at)
         VALUES ($1, $2, $3, $4, CASE WHEN $5::bigint IS NULL THEN NULL ELSE now() + make_interval(hours => ($5::bigint)::int) END)
         RETURNING id",
    )
    .bind(&prefix)
    .bind(quota)
    .bind(b.reason.trim())
    .bind(u.id)
    .bind(b.hours.map(|h| h.clamp(1, 24 * 365)))
    .fetch_one(&st.pool)
    .await?;
    let reloaded = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;

    // Le rechargement ne ferme pas les connexions en cours : on coupe celles du préfixe.
    let mut dropped = Vec::new();
    if quota == 0 && b.drop_sessions.unwrap_or(true) {
        let open: Vec<(i64, i64, String)> = sqlx::query_as(
            "SELECT id, caster_id, ip FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND ip IS NOT NULL",
        )
        .fetch_all(&st.pool)
        .await?;
        for (sid, cid, ip) in open {
            if prefix_contains(&prefix, &ip) && st.mapi.drop_session(cid).await.is_ok() {
                dropped.push(sid);
            }
        }
    }
    log_action(
        &st,
        &u,
        if quota == 0 { "bloquer" } else { "limiter" },
        &prefix,
        Some(b.reason.trim()),
        json!({"block_id": id, "quota": quota, "hours": b.hours, "dropped_sessions": dropped}),
    )
    .await?;
    Ok(Json(
        json!({"id": id, "prefix": prefix, "quota": quota, "reloaded": reloaded, "dropped_sessions": dropped}),
    ))
}

pub async fn lift_block(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let prefix: Option<String> = sqlx::query_scalar(
        "UPDATE ip_blocks SET lifted_at = now(), lifted_by = $2 WHERE id = $1 AND lifted_at IS NULL RETURNING prefix",
    )
    .bind(id)
    .bind(u.id)
    .fetch_optional(&st.pool)
    .await?;
    let Some(prefix) = prefix else {
        return Err(ApiError::NotFound);
    };
    crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    log_action(&st, &u, "debloquer", &prefix, None, json!({"block_id": id})).await?;
    Ok(Json(json!({"id": id, "lifted": true})))
}

#[derive(Deserialize)]
pub struct LogQuery {
    limit: Option<i64>,
}

pub async fn journal(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<LogQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.at DESC), '[]'::json) FROM (
           SELECT l.id, l.at, (SELECT username FROM users WHERE id = l.actor) AS actor, l.action, l.target, l.reason, l.details
             FROM moderation_log l ORDER BY l.at DESC LIMIT $1) t",
    )
    .bind(q.limit.unwrap_or(200).clamp(1, 2000))
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}
