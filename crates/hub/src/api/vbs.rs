//! VBS : état, bases vues par vbsd, document de coordonnées, décision par position, couverture,
//! sondes, rovers servis. Le hub n'applique aucune règle de service : il montre ce que vbsd décide.

use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use crate::vbs;
use axum::extract::{Path, Query, State};
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

/// Vue d'ensemble : configuration, fichiers, bases, sessions, sondes, couverture.
pub async fn status(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let cfg = &st.cfg.vbs;
    let views = vbs::bases(&st.pool, &st.cfg).await?;
    let included = views.iter().filter(|v| v.included).count();
    let trusted = views.iter().filter(|v| v.included && v.trusted).count();
    let live = views.iter().filter(|v| v.included && v.live).count();
    let mut families = serde_json::Map::new();
    for v in views.iter().filter(|v| v.included && v.trusted) {
        let e = families.entry(v.family).or_insert(json!(0));
        *e = json!(e.as_i64().unwrap_or(0) + 1);
    }
    let files = {
        let dir = &cfg.config_dir;
        let meta = |p: std::path::PathBuf| async move {
            match tokio::fs::metadata(&p).await {
                Ok(m) => json!({"present": true, "bytes": m.len(),
                    "modified": m.modified().ok().map(|t| horodate::Horodate::from(t).to_rfc3339())}),
                Err(_) => json!({"present": false}),
            }
        };
        json!({
            "dir": dir.display().to_string(),
            "base_cache": meta(dir.join("base_cache.json")).await,
            "coordinates": meta(dir.join("coordinates.json")).await,
        })
    };
    let sessions: Value = sqlx::query_scalar(
        "SELECT json_build_object(
           'rovers_vbs', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND vbs_active),
           'rovers_on_mountpoint', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND mountpoint = $1),
           'vbsd_feeds', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'vbsd'),
           'vbsd_feed_mounts', (SELECT COALESCE(json_agg(DISTINCT mountpoint), '[]'::json) FROM sessions WHERE ended_at IS NULL AND kind = 'vbsd'),
           'upstreams', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'vbs_upstream'),
           'vbsd_seen', (SELECT max(last_seen_at) FROM sessions WHERE kind = 'vbsd'))",
    )
    .bind(&cfg.mountpoint)
    .fetch_one(&st.pool)
    .await?;
    let coverage: Value = sqlx::query_scalar(
        "SELECT json_build_object('tiles', count(*), 'served', count(*) FILTER (WHERE served),
                'computed_at', max(computed_at),
                'by_rule', (SELECT COALESCE(json_object_agg(rule, n), '{}'::json) FROM (SELECT rule, count(*) AS n FROM vbs_coverage GROUP BY rule) r))
           FROM vbs_coverage",
    )
    .fetch_one(&st.pool)
    .await?;
    let probes: Value = sqlx::query_scalar(
        "SELECT json_build_object('total', count(*), 'enabled', count(*) FILTER (WHERE enabled),
                'served', count(*) FILTER (WHERE enabled AND vbs_active), 'synthesised', count(*) FILTER (WHERE enabled AND served_kind = 'synthesised'))
           FROM vbs_probes",
    )
    .fetch_one(&st.pool)
    .await?;
    let decide_available = cfg.vbsd_bin.as_ref().is_some_and(|b| b.exists());
    Ok(Json(json!({
        "enabled": cfg.enabled,
        "mountpoint": cfg.mountpoint,
        "tiles": cfg.tiles,
        "frame": cfg.frame,
        "live_after_s": cfg.live_after_s,
        "decide_available": decide_available,
        "files": files,
        "bases": {"total": views.len(), "included": included, "trusted": trusted, "live": live, "families": families},
        "sessions": sessions,
        "coverage": coverage,
        "probes": probes,
    })))
}

pub async fn bases(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let views = vbs::bases(&st.pool, &st.cfg).await?;
    Ok(Json(
        serde_json::to_value(views).map_err(anyhow::Error::from)?,
    ))
}

#[derive(Deserialize)]
pub struct ImportQuery {
    name: Option<String>,
}

/// Import du document de coordonnées (format vbsd). Le corps est le document lui-même.
pub async fn import_coordinates(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<ImportQuery>,
    Body(doc): Body<Value>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let name = q.name.unwrap_or_else(|| {
        format!(
            "import {}",
            horodate::Horodate::now().format("%Y-%m-%d %H:%M")
        )
    });
    let (applied, unknown, refused) = vbs::import_coordinates(&st.pool, &doc, &name, Some(u.id))
        .await
        .map_err(|e| ApiError::BadRequest(e.to_string()))?;
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    st.vbs_refresh
        .store(true, std::sync::atomic::Ordering::Relaxed);
    sqlx::query("INSERT INTO moderation_log (actor, action, target, reason, details) VALUES ($1, 'coordonnees_vbs', $2, NULL, $3)")
        .bind(u.id)
        .bind(&name)
        .bind(json!({"applied": applied, "unknown": unknown.len(), "refused": refused.len()}))
        .execute(&st.pool)
        .await?;
    Ok(Json(json!({
        "document": name, "applied": applied,
        "unknown_mountpoints": unknown, "refused": refused,
    })))
}

pub async fn delete_coordinates(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let n = sqlx::query("DELETE FROM vbs_coordinates WHERE mountpoint = $1")
        .bind(&mp)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    Ok(Json(json!({"mountpoint": mp, "deleted": true})))
}

/// Liste des coordonnées importées : mountpoint, repère, qualité, document, date ; jamais les
/// valeurs (elles ne sortent du hub que vers vbsd).
pub async fn list_coordinates(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.mountpoint), '[]'::json) FROM (
           SELECT c.mountpoint, c.reference_frame, c.quality, c.document, c.imported_at,
                  (SELECT username FROM users WHERE id = c.imported_by) AS imported_by,
                  EXISTS (SELECT 1 FROM bases b WHERE b.mountpoint = c.mountpoint) AS known
             FROM vbs_coordinates c) t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn reload(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let changed = vbs::sync(&st.pool, &st.cfg)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    st.vbs_refresh
        .store(true, std::sync::atomic::Ordering::Relaxed);
    Ok(Json(json!({"regenerated": changed})))
}

#[derive(Deserialize)]
pub struct DecideQuery {
    lat: f64,
    lon: f64,
}

pub async fn decide(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<DecideQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    if !(-90.0..=90.0).contains(&q.lat) || !(-180.0..=180.0).contains(&q.lon) {
        return Err(ApiError::BadRequest("position invalide".into()));
    }
    let d = vbs::decide(&st.cfg, q.lat, q.lon)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    Ok(Json(serde_json::to_value(d).map_err(anyhow::Error::from)?))
}

pub async fn coverage(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object(
           'computed_at', (SELECT max(computed_at) FROM vbs_coverage),
           'tiles', COALESCE((SELECT json_agg(t) FROM (
               SELECT tile, clat, clon, h, staid, served, rule, reason, nearest_km, family, master, naux, longest_km, inside_hull
                 FROM vbs_coverage ORDER BY tile) t), '[]'::json))",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn coverage_refresh(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if !st.cfg.vbs.vbsd_bin.as_ref().is_some_and(|b| b.exists()) {
        return Err(ApiError::Caster(
            "vbsd n'est pas disponible dans ce conteneur : couverture impossible".into(),
        ));
    }
    st.vbs_refresh
        .store(true, std::sync::atomic::Ordering::Relaxed);
    Ok(Json(json!({"scheduled": true})))
}

pub async fn probes(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.name), '[]'::json) FROM (
           SELECT p.id, p.name, p.lat, p.lon, p.alt, p.enabled, p.vbs_active, p.served_kind, p.served_by, p.station_id,
                  CASE WHEN NOT p.enabled THEN 'disabled'
                       WHEN p.served_kind IN ('down', 'synthesised', 'refused') THEN p.served_kind
                       WHEN p.served_kind = 'passthrough' AND p.vbs_active THEN 'passthrough'
                       WHEN p.served_kind = 'passthrough' AND NOT p.vbs_active THEN 'nearest'
                       WHEN p.served_kind = 'passthrough' THEN 'base'
                       ELSE 'pending' END AS state,
                  round(p.pos_lat::numeric, 4) AS pos_lat, round(p.pos_lon::numeric, 4) AS pos_lon,
                  round(p.pos_dist_km::numeric, 2) AS pos_dist_km, p.score, p.last_qc_at, p.since, p.detail, p.created_at,
                  (SELECT round(avg(score)) FROM stream_qc q WHERE q.mountpoint = 'VBS:' || p.name AND q.at > now() - interval '1 hour') AS score_1h,
                  (SELECT c.tile FROM vbs_coverage c ORDER BY (c.clat - p.lat)^2 + ((c.clon - p.lon) * cos(radians(p.lat)))^2 LIMIT 1) AS tile
             FROM vbs_probes p) t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct NewProbe {
    name: String,
    lat: f64,
    lon: f64,
    alt: Option<f64>,
}

pub async fn create_probe(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NewProbe>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let name = b.name.trim();
    if name.is_empty()
        || name.len() > 40
        || !name
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-'))
    {
        return Err(ApiError::BadRequest(
            "nom : lettres, chiffres, « _ » et « - », 40 caractères au plus".into(),
        ));
    }
    if !(-90.0..=90.0).contains(&b.lat) || !(-180.0..=180.0).contains(&b.lon) {
        return Err(ApiError::BadRequest("position invalide".into()));
    }
    let n: i64 = sqlx::query_scalar("SELECT count(*) FROM vbs_probes WHERE enabled")
        .fetch_one(&st.pool)
        .await?;
    if n >= 8 {
        return Err(ApiError::BadRequest(
            "8 sondes actives au plus : chaque sonde occupe une tuile de vbsd en permanence".into(),
        ));
    }
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO vbs_probes (name, lat, lon, alt) VALUES ($1, $2, $3, $4) RETURNING id",
    )
    .bind(name)
    .bind(b.lat)
    .bind(b.lon)
    .bind(b.alt.unwrap_or(100.0))
    .fetch_one(&st.pool)
    .await
    .map_err(|e| match e {
        sqlx::Error::Database(d) if d.is_unique_violation() => {
            ApiError::Conflict("une sonde porte déjà ce nom".into())
        }
        e => ApiError::Internal(e.into()),
    })?;
    Ok(Json(json!({"id": id, "name": name})))
}

#[derive(Deserialize)]
pub struct ProbePatch {
    enabled: Option<bool>,
}

pub async fn update_probe(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    Body(b): Body<ProbePatch>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if let Some(e) = b.enabled {
        let n = sqlx::query("UPDATE vbs_probes SET enabled = $2, vbs_active = NULL, served_kind = NULL WHERE id = $1")
            .bind(id)
            .bind(e)
            .execute(&st.pool)
            .await?
            .rows_affected();
        if n == 0 {
            return Err(ApiError::NotFound);
        }
    }
    Ok(Json(json!({"id": id})))
}

pub async fn delete_probe(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let n = sqlx::query("DELETE FROM vbs_probes WHERE id = $1")
        .bind(id)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    Ok(Json(json!({"id": id, "deleted": true})))
}

/// Rovers en cours sur le mountpoint VBS : servis par vbsd, ou repliés sur la base la plus proche.
pub async fn rovers(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.started_at DESC), '[]'::json) FROM (
           SELECT s.id AS session_id, s.caster_id, s.vbs_active, s.virtual_mountpoint, s.ip, s.user_agent, s.started_at,
                  extract(epoch FROM now() - s.started_at)::bigint AS duration_s, round(s.lat::numeric, 3) AS lat,
                  round(s.lon::numeric, 3) AS lon, round(s.distance_km::numeric, 1) AS distance_km,
                  r.class, r.software, r.last_quality AS quality, r.last_nsats AS nsats, r.ttff_s, r.fix_losses, r.time_vbs_s,
                  CASE WHEN (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s) > 0
                       THEN round((100 * r.time_fix_s / (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s))::numeric, 1) END AS fix_pct
             FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id
            WHERE s.ended_at IS NULL AND s.kind = 'client' AND s.mountpoint = $1) t",
    )
    .bind(&st.cfg.vbs.mountpoint)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

/// Statistiques VBS sur une période : sessions servies, temps, qualité comparée au repli NEAR.
#[derive(Deserialize)]
pub struct StatsQuery {
    days: Option<i64>,
}

pub async fn stats(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<StatsQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let days = q.days.unwrap_or(7).clamp(1, 365);
    let v: Value = sqlx::query_scalar(
        "WITH rs AS (
           SELECT s.id, s.started_at, extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at) AS dur_s,
                  r.time_vbs_s, r.time_fix_s, r.time_float_s, r.time_dgnss_s, r.time_single_s, r.ttff_s, r.fix_losses, r.dominant_class
             FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id
            WHERE s.kind = 'client' AND s.mountpoint = $2 AND s.started_at > now() - make_interval(days => $1))
         SELECT json_build_object(
           'days', $1, 'mountpoint', $2::text,
           'sessions', (SELECT count(*) FROM rs),
           'sessions_served', (SELECT count(*) FROM rs WHERE time_vbs_s > 0),
           'hours', (SELECT round((COALESCE(sum(dur_s), 0) / 3600)::numeric, 1) FROM rs),
           'hours_vbs', (SELECT round((COALESCE(sum(time_vbs_s), 0) / 3600)::numeric, 1) FROM rs),
           'fix_pct_served', (SELECT round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) FROM rs WHERE time_vbs_s > dur_s / 2),
           'fix_pct_fallback', (SELECT round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) FROM rs WHERE COALESCE(time_vbs_s, 0) <= dur_s / 2),
           'ttff_median_served_s', (SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) FROM rs WHERE time_vbs_s > dur_s / 2 AND ttff_s IS NOT NULL),
           'ttff_median_fallback_s', (SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) FROM rs WHERE COALESCE(time_vbs_s, 0) <= dur_s / 2 AND ttff_s IS NOT NULL),
           'by_class', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) FROM (
               SELECT COALESCE(dominant_class, 'inconnu') AS class, count(*) AS sessions FROM rs GROUP BY 1) c), '[]'::json),
           'probe_scores', COALESCE((SELECT json_agg(p) FROM (
               SELECT replace(mountpoint, 'VBS:', '') AS probe, round(avg(score)) AS score, count(*) AS windows
                 FROM stream_qc WHERE mountpoint LIKE 'VBS:%' AND at > now() - make_interval(days => $1) GROUP BY mountpoint) p), '[]'::json))",
    )
    .bind(days as i32)
    .bind(&st.cfg.vbs.mountpoint)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}
