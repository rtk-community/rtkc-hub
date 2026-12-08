//! Moteur GNSS : PPP temps réel sur les bases (`/ppp/…`) et combinaison SSR (`/ssr/…`).
//! Les services `gnss-ppp live` et `gnss-ssr` écrivent leurs états en base ; l'API les expose
//! et règle leur configuration (ligne `ssr_config`, table `ssr_sources`).

use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use crate::{castercfg, ppp, ssr};
use axum::extract::{Path, Query, State};
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

const PPP_STATE_COLS: &str = "s.status, s.detail, s.updated_at, s.since, s.at, s.x, s.y, s.z, s.lat, s.lon, s.h,
    s.sigma_e, s.sigma_n, s.sigma_u, s.de, s.dn, s.du, s.n_sat, s.n_obs, s.n_rejected, s.fixed, s.ratio, s.rms_code, s.rms_phase,
    s.ztd_wet, s.epochs, s.mean_x, s.mean_y, s.mean_z, s.mean_n, s.ssr_mountpoint, s.ssr_age_s, s.feed, s.ar";

// ---------------------------------------------------------------------------------------------
// PPP

/// Vue d'ensemble : réglages et dernier état de chaque base suivie.
pub async fn ppp_status(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let settings = ppp::settings(&st.pool).await?;
    let bases: Value = sqlx::query_scalar(sqlx::AssertSqlSafe(format!(
        "SELECT COALESCE(json_agg(row_to_json(r) ORDER BY r.mountpoint), '[]'::json) FROM (
            SELECT b.mountpoint, b.identifier, b.origin, b.state, b.ref_source, b.ref_x IS NOT NULL AS has_reference,
                   {PPP_STATE_COLS}
              FROM bases b LEFT JOIN base_ppp_state s ON s.mountpoint = b.mountpoint
             WHERE b.ppp_enabled) r"
    )))
    .fetch_one(&st.pool)
    .await?;
    let ssr_state: Value = sqlx::query_scalar(
        "SELECT COALESCE((SELECT row_to_json(s) FROM ssr_state s WHERE id = 1), 'null'::json)",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({
        "settings": settings,
        "bases": bases,
        "combined": ssr_state,
    })))
}

/// Dernier état PPP d'une base.
pub async fn ppp_base(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Option<Value> = sqlx::query_scalar(sqlx::AssertSqlSafe(format!(
        "SELECT row_to_json(r) FROM (
            SELECT b.mountpoint, b.ppp_enabled, b.ref_source, b.ref_x, b.ref_y, b.ref_z, {PPP_STATE_COLS}
              FROM bases b LEFT JOIN base_ppp_state s ON s.mountpoint = b.mountpoint WHERE b.mountpoint = $1) r"
    )))
    .bind(&mp)
    .fetch_optional(&st.pool)
    .await?;
    v.map(Json).ok_or(ApiError::NotFound)
}

#[derive(Deserialize)]
pub struct HistoryQuery {
    /// Fenêtre (heures, défaut 24, maximum 720).
    hours: Option<f64>,
}

/// Historique des solutions (écarts à la référence, écarts-types, fixation).
pub async fn ppp_history(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<HistoryQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let hours = q.hours.unwrap_or(24.0).clamp(0.1, 720.0);
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(row_to_json(r) ORDER BY r.at), '[]'::json) FROM (
            SELECT at, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, ztd_wet, x, y, z
              FROM base_ppp WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)) r",
    )
    .bind(&mp)
    .bind(hours * 3600.0)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct AdoptQuery {
    /// Nombre minimal de solutions fixées moyennées (défaut 60).
    min_n: Option<i64>,
}

/// Adopte la moyenne des solutions fixées comme coordonnées de référence de la base.
pub async fn ppp_adopt(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<AdoptQuery>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let min_n = q.min_n.unwrap_or(60).max(1);
    match ppp::adopt_reference(&st.pool, &mp, min_n).await? {
        Some((pos, n)) => {
            crate::alerts::resolve(&st.pool, &format!("ppp:offset:{mp}")).await;
            let _ = castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
            Ok(Json(json!({"adopted": true, "ecef": pos, "n": n})))
        }
        None => Err(ApiError::BadRequest(format!(
            "pas assez de solutions fixées moyennées (minimum {min_n}) pour {mp}"
        ))),
    }
}

#[derive(Deserialize)]
pub struct PppSettingsBody {
    ppp_mountpoint: Option<String>,
    ppp_interval_s: Option<f64>,
    ppp_log_interval_s: Option<f64>,
    ppp_offset_warn_m: Option<f64>,
    ppp_ar: Option<bool>,
    atmo_enabled: Option<bool>,
    ppp_iono_constraint: Option<bool>,
    /// Rayon de recherche d'une base de référence pour la ligne de base RTK (km).
    rtk_max_km: Option<f64>,
    /// Nombre de voisines par base contrôlée (1 à 6).
    rtk_neighbours: Option<i32>,
}

/// Réglages du PPP (mountpoint SSR, cadence, seuil d'alerte, AR).
pub async fn ppp_update_settings(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<PppSettingsBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if let Some(m) = &b.ppp_mountpoint {
        let m = m.trim();
        if !m.is_empty() && !castercfg::valid_mountpoint(m) {
            return Err(ApiError::BadRequest("mountpoint SSR invalide".into()));
        }
        sqlx::query("UPDATE ssr_config SET ppp_mountpoint = NULLIF($1, ''), updated_at = now() WHERE id = 1")
            .bind(m)
            .execute(&st.pool)
            .await?;
    }
    if let Some(v) = b.ppp_interval_s {
        sqlx::query("UPDATE ssr_config SET ppp_interval_s = $1, updated_at = now() WHERE id = 1")
            .bind(v.clamp(1.0, 60.0))
            .execute(&st.pool)
            .await?;
    }
    if let Some(v) = b.ppp_log_interval_s {
        sqlx::query(
            "UPDATE ssr_config SET ppp_log_interval_s = $1, updated_at = now() WHERE id = 1",
        )
        .bind(v.clamp(5.0, 3600.0))
        .execute(&st.pool)
        .await?;
    }
    if let Some(v) = b.ppp_offset_warn_m {
        sqlx::query(
            "UPDATE ssr_config SET ppp_offset_warn_m = $1, updated_at = now() WHERE id = 1",
        )
        .bind(v.clamp(0.001, 10.0))
        .execute(&st.pool)
        .await?;
    }
    if let Some(v) = b.ppp_ar {
        sqlx::query("UPDATE ssr_config SET ppp_ar = $1, updated_at = now() WHERE id = 1")
            .bind(v)
            .execute(&st.pool)
            .await?;
    }
    if let Some(v) = b.atmo_enabled {
        sqlx::query("UPDATE ssr_config SET atmo_enabled = $1, updated_at = now() WHERE id = 1")
            .bind(v)
            .execute(&st.pool)
            .await?;
    }
    if let Some(v) = b.ppp_iono_constraint {
        sqlx::query(
            "UPDATE ssr_config SET ppp_iono_constraint = $1, updated_at = now() WHERE id = 1",
        )
        .bind(v)
        .execute(&st.pool)
        .await?;
    }
    if let Some(v) = b.rtk_max_km {
        if !(1.0..=500.0).contains(&v) {
            return Err(ApiError::BadRequest(
                "rtk_max_km : entre 1 et 500 km".into(),
            ));
        }
        sqlx::query("UPDATE ssr_config SET rtk_max_km = $1, updated_at = now() WHERE id = 1")
            .bind(v)
            .execute(&st.pool)
            .await?;
    }
    if let Some(v) = b.rtk_neighbours {
        if !(1..=6).contains(&v) {
            return Err(ApiError::BadRequest("rtk_neighbours : entre 1 et 6".into()));
        }
        sqlx::query("UPDATE ssr_config SET rtk_neighbours = $1, updated_at = now() WHERE id = 1")
            .bind(v)
            .execute(&st.pool)
            .await?;
    }
    Ok(Json(json!(ppp::settings(&st.pool).await?)))
}

// ---------------------------------------------------------------------------------------------
// SSR

fn source_json(s: &ssr::SsrSource, state: Option<Value>) -> Value {
    // Les identifiants sont fournis au service gnss-ssr (pas au back-office) : c'est lui qui dit
    // si la variable est présente ; à défaut, l'environnement du back-office.
    let auth_present = match s.auth_env.as_deref().map(str::trim) {
        _ if s.password.as_deref().is_some_and(|p| !p.is_empty()) => Some(true),
        Some(v) if !v.is_empty() => state
            .as_ref()
            .and_then(|st| st.get("auth_present").and_then(|b| b.as_bool()))
            .or_else(|| s.auth_present()),
        _ => None,
    };
    json!({
        "id": s.id, "name": s.name, "kind": s.kind, "host": s.host, "port": s.port, "mountpoint": s.mountpoint,
        "auth_env": s.auth_env, "auth_present": auth_present, "username": s.username,
        "has_password": s.password.as_deref().is_some_and(|p| !p.is_empty()),
        "weight": s.weight, "enabled": s.enabled, "failover_group": s.failover_group, "priority": s.priority,
        "tls": s.tls, "state": state,
    })
}

/// Configuration, sources et états de la combinaison.
pub async fn ssr_status(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let cfg = ssr::config(&st.pool).await?;
    let sources = ssr::sources(&st.pool, false).await?;
    let states: Vec<(i64, Value)> =
        sqlx::query_as("SELECT source_id, row_to_json(s) FROM ssr_source_state s")
            .fetch_all(&st.pool)
            .await?;
    let notes: Vec<(i64, String)> = sqlx::query_as("SELECT id, notes FROM ssr_sources")
        .fetch_all(&st.pool)
        .await?;
    // Écarts au combiné des 14 derniers jours (relevé par minute) : décider de mêler une source
    // observatrice sur plusieurs jours.
    let daily = ssr::daily_comparison(&st.pool, 14).await?;
    let sources: Vec<Value> = sources
        .iter()
        .map(|s| {
            let mut v = source_json(
                s,
                states
                    .iter()
                    .find(|(id, _)| *id == s.id)
                    .map(|(_, v)| v.clone()),
            );
            v["daily"] = json!(daily
                .iter()
                .filter(|(id, _)| *id == s.id)
                .map(|(_, d)| d.clone())
                .collect::<Vec<_>>());
            v["notes"] = json!(notes
                .iter()
                .find(|(id, _)| *id == s.id)
                .map(|(_, n)| n.clone())
                .unwrap_or_default());
            v
        })
        .collect();
    let state: Value = sqlx::query_scalar(
        "SELECT COALESCE((SELECT row_to_json(s) FROM ssr_state s WHERE id = 1), 'null'::json)",
    )
    .fetch_one(&st.pool)
    .await?;
    let consumers: Value = sqlx::query_scalar(
        "SELECT json_build_object(
            'sessions', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND mountpoint = $1),
            'ppp_bases', (SELECT count(*) FROM bases WHERE ppp_enabled))",
    )
    .bind(&cfg.output_mountpoint)
    .fetch_one(&st.pool)
    .await?;
    // Ginan (mode réseau) : dernière génération des fichiers par gnss-ssr.
    let ginan: Value = sqlx::query_scalar(
        "SELECT COALESCE((SELECT row_to_json(g) FROM ginan_state g WHERE id = 1), 'null'::json)",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({
        "config": cfg,
        "sources": sources,
        "state": state,
        "consumers": consumers,
        "ginan": ginan,
    })))
}

#[derive(Deserialize)]
pub struct SsrConfigBody {
    enabled: Option<bool>,
    output_mountpoint: Option<String>,
    update_interval_s: Option<f64>,
    max_clock_dev_m: Option<f64>,
    max_orbit_dev_m: Option<f64>,
    min_providers: Option<i32>,
    /// Chaîne vide : aucun biais de phase repris.
    phase_bias_from: Option<String>,
    provider_id: Option<i32>,
    solution_id: Option<i32>,
    /// Flux d'éphémérides du réseau.
    eph_enabled: Option<bool>,
    eph_mountpoint: Option<String>,
    /// Ginan en mode réseau : activation, point de montage de son flux SSR, flux SSR dont il part
    /// pour les orbites (absent : inchangé ; null : sortie combinée ; "" : aucun).
    ginan_enabled: Option<bool>,
    ginan_mountpoint: Option<String>,
    #[serde(default, deserialize_with = "double_option")]
    ginan_orbit_mountpoint: Option<Option<String>>,
}

/// Distingue un champ absent (`None`) d'un `null` explicite (`Some(None)`).
fn double_option<'de, D>(d: D) -> Result<Option<Option<String>>, D::Error>
where
    D: serde::Deserializer<'de>,
{
    Ok(Some(Option::<String>::deserialize(d)?))
}

/// Points de montage publiés par le hub lui-même (sortie SSR combinée, éphémérides, Ginan).
pub(crate) async fn hub_mountpoints(pool: &sqlx::PgPool) -> sqlx::Result<[String; 3]> {
    let (a, b, c): (String, String, String) = sqlx::query_as(
        "SELECT output_mountpoint, eph_mountpoint, ginan_mountpoint FROM ssr_config WHERE id = 1",
    )
    .fetch_one(pool)
    .await?;
    Ok([a, b, c])
}

/// Contrôle des collisions dans les deux sens : un nom pris par une base (non archivée) ou par
/// un flux publié par le hub. `Some(raison)` si le nom est pris.
pub(crate) async fn mountpoint_taken(
    pool: &sqlx::PgPool,
    m: &str,
) -> sqlx::Result<Option<&'static str>> {
    let base: bool = sqlx::query_scalar(
        "SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1 AND state <> 'archived')",
    )
    .bind(m)
    .fetch_one(pool)
    .await?;
    if base {
        return Ok(Some("celui d'une base"));
    }
    let hub = hub_mountpoints(pool).await?;
    Ok(hub
        .iter()
        .any(|h| h.trim() == m)
        .then_some("celui d'un flux du hub (sortie SSR, éphémérides ou Ginan)"))
}

pub async fn ssr_update_config(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<SsrConfigBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    // 1. Validation complète avant toute écriture (une erreur ne laisse rien d'appliqué à moitié).
    let cur = hub_mountpoints(&st.pool).await?;
    let names = ["sortie combinée", "éphémérides", "Ginan"];
    let asked = [
        b.output_mountpoint.as_deref().map(str::trim),
        b.eph_mountpoint.as_deref().map(str::trim),
        b.ginan_mountpoint.as_deref().map(str::trim),
    ];
    let fin: Vec<String> = asked
        .iter()
        .zip(cur.iter())
        .map(|(a, c)| a.map(str::to_string).unwrap_or_else(|| c.clone()))
        .collect();
    for (i, a) in asked.iter().enumerate() {
        let Some(m) = a else { continue };
        if *m == cur[i].trim() {
            continue;
        }
        if !castercfg::valid_mountpoint(m) {
            return Err(ApiError::BadRequest(format!(
                "mountpoint invalide ({})",
                names[i]
            )));
        }
        let base: bool = sqlx::query_scalar(
            "SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1 AND state <> 'archived')",
        )
        .bind(m)
        .fetch_one(&st.pool)
        .await?;
        if base {
            return Err(ApiError::BadRequest(format!(
                "mountpoint {} : celui d'une base",
                names[i]
            )));
        }
        if let Some(j) = (0..3).find(|&j| j != i && fin[j].trim() == *m) {
            return Err(ApiError::BadRequest(format!(
                "mountpoint {} : déjà celui du flux {}",
                names[i], names[j]
            )));
        }
    }
    let orbit = b
        .ginan_orbit_mountpoint
        .as_ref()
        .map(|v| v.as_deref().map(str::trim).map(str::to_string));
    if let Some(Some(m)) = &orbit {
        if !m.is_empty() && !castercfg::valid_mountpoint(m) {
            return Err(ApiError::BadRequest(
                "mountpoint des orbites de Ginan invalide".into(),
            ));
        }
    }
    // 2. Écriture en une transaction.
    let mut tx = st.pool.begin().await?;
    macro_rules! set {
        ($col:literal, $val:expr) => {
            if let Some(v) = $val {
                sqlx::query(concat!(
                    "UPDATE ssr_config SET ",
                    $col,
                    " = $1, updated_at = now() WHERE id = 1"
                ))
                .bind(v)
                .execute(&mut *tx)
                .await?;
            }
        };
    }
    set!("output_mountpoint", asked[0].map(str::to_string));
    set!("eph_mountpoint", asked[1].map(str::to_string));
    set!("ginan_mountpoint", asked[2].map(str::to_string));
    set!("enabled", b.enabled);
    set!(
        "update_interval_s",
        b.update_interval_s.map(|v| v.clamp(1.0, 60.0))
    );
    set!(
        "max_clock_dev_m",
        b.max_clock_dev_m.map(|v| v.clamp(0.01, 10.0))
    );
    set!(
        "max_orbit_dev_m",
        b.max_orbit_dev_m.map(|v| v.clamp(0.01, 10.0))
    );
    set!("min_providers", b.min_providers.map(|v| v.clamp(1, 16)));
    set!(
        "phase_bias_from",
        b.phase_bias_from
            .map(|v| (!v.trim().is_empty()).then(|| v.trim().to_string()))
    );
    set!("provider_id", b.provider_id.map(|v| v.clamp(0, 65535)));
    set!("solution_id", b.solution_id.map(|v| v.clamp(0, 15)));
    set!("eph_enabled", b.eph_enabled);
    if let Some(v) = orbit {
        sqlx::query(
            "UPDATE ssr_config SET ginan_orbit_mountpoint = $1, updated_at = now() WHERE id = 1",
        )
        .bind(v)
        .execute(&mut *tx)
        .await?;
    }
    set!("ginan_enabled", b.ginan_enabled);
    tx.commit().await?;
    // 3. La sourcetable et source.auth du caster portent la sortie combinée. Un échec n'annule
    // pas l'enregistrement (le rechargement est retenté par le hub) mais il est signalé.
    let mut out = json!(ssr::config(&st.pool).await?);
    if let Err(e) = castercfg::sync(&st.pool, &st.cfg, &st.mapi).await {
        tracing::warn!("caster non rechargé après la configuration SSR : {e:#}");
        out["caster_warning"] = json!(
            "configuration enregistrée, mais le caster n'a pas encore été rechargé : nouvel essai automatique"
        );
    }
    Ok(Json(out))
}

#[derive(Deserialize)]
pub struct SourceBody {
    name: Option<String>,
    kind: Option<String>,
    host: Option<String>,
    port: Option<i32>,
    mountpoint: Option<String>,
    auth_env: Option<String>,
    /// Identifiants de la source ; mot de passe jamais rendu ("" = retirer).
    username: Option<String>,
    password: Option<String>,
    weight: Option<f64>,
    enabled: Option<bool>,
    notes: Option<String>,
    failover_group: Option<String>,
    priority: Option<i32>,
    tls: Option<bool>,
}

fn check_kind(k: &str) -> ApiResult<()> {
    if k == "ssr" || k == "eph" {
        Ok(())
    } else {
        Err(ApiError::BadRequest("genre : ssr ou eph".into()))
    }
}

fn check_auth_env(v: &str) -> ApiResult<()> {
    // Un nom de variable, jamais une valeur : lettres, chiffres, soulignés ; et seulement une
    // variable SSR_AUTH_…, jamais une autre variable du service (DATABASE_URL…), dont la valeur
    // partirait vers l'hôte de la source (audit de décembre 2026, P-09).
    if v.is_empty() || ssr::AUTH_ENV_NAME_OK(v) {
        Ok(())
    } else {
        Err(ApiError::BadRequest(
            "auth_env doit être un nom de variable d'environnement commençant par SSR_AUTH_ (les identifiants eux-mêmes ne sont jamais enregistrés)".into(),
        ))
    }
}

/// Refuse un compte réservé à une autre machine (`SSR_RESERVED_ACCOUNTS`).
fn check_reserved(username: Option<&str>, auth_env: &str, host: Option<&str>) -> ApiResult<()> {
    let reserved = ssr::reserved_accounts();
    // Une ancienne ligne peut nommer une autre variable : seule SSR_AUTH_… est lue (P-09).
    let from_env = ssr::AUTH_ENV_NAME_OK(auth_env.trim())
        .then(|| std::env::var(auth_env.trim()).ok())
        .flatten()
        .and_then(|v| v.split_once(':').map(|(u, _)| u.to_string()));
    for u in username.map(str::to_string).into_iter().chain(from_env) {
        if ssr::is_reserved_account(&u, host.unwrap_or(""), &reserved) {
            return Err(ApiError::BadRequest(format!(
                "le compte {u} est réservé à une autre machine (SSR_RESERVED_ACCOUNTS) : une seconde connexion couperait la sienne"
            )));
        }
    }
    Ok(())
}

pub async fn ssr_create_source(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<SourceBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let name = b
        .name
        .as_deref()
        .map(str::trim)
        .filter(|v| !v.is_empty())
        .ok_or_else(|| ApiError::BadRequest("nom requis".into()))?;
    let mountpoint = b
        .mountpoint
        .as_deref()
        .map(str::trim)
        .filter(|v| !v.is_empty())
        .ok_or_else(|| ApiError::BadRequest("mountpoint requis".into()))?;
    let kind = b.kind.as_deref().unwrap_or("ssr");
    check_kind(kind)?;
    let auth_env = b.auth_env.as_deref().map(str::trim).unwrap_or("");
    check_auth_env(auth_env)?;
    let host = b.host.as_deref().map(str::trim).filter(|h| !h.is_empty());
    check_reserved(b.username.as_deref(), auth_env, host)?;
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO ssr_sources (name, kind, host, port, mountpoint, auth_env, weight, enabled, notes, username, password, failover_group, priority, tls)
         VALUES ($1, $2, $3, $4, $5, NULLIF($6, ''), $7, $8, $9, NULLIF($10, ''), NULLIF($11, ''), NULLIF($12, ''), $13, $14) RETURNING id",
    )
    .bind(name)
    .bind(kind)
    .bind(host)
    .bind(b.port)
    .bind(mountpoint)
    .bind(auth_env)
    .bind(b.weight.unwrap_or(1.0).max(0.0))
    .bind(b.enabled.unwrap_or(true))
    .bind(b.notes.unwrap_or_default())
    .bind(b.username.unwrap_or_default().trim().to_string())
    .bind(b.password.unwrap_or_default())
    .bind(b.failover_group.unwrap_or_default().trim().to_string())
    .bind(b.priority.unwrap_or(1).clamp(1, 99))
    .bind(b.tls.unwrap_or(false) && host.is_some())
    .fetch_one(&st.pool)
    .await
    .map_err(|e| match e {
        sqlx::Error::Database(d) if d.is_unique_violation() => ApiError::Conflict("nom déjà utilisé".into()),
        e => e.into(),
    })?;
    Ok(Json(json!({"id": id})))
}

pub async fn ssr_update_source(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    Body(b): Body<SourceBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    macro_rules! set {
        ($col:literal, $val:expr) => {
            if let Some(v) = $val {
                let n = sqlx::query(concat!(
                    "UPDATE ssr_sources SET ",
                    $col,
                    " = $2 WHERE id = $1"
                ))
                .bind(id)
                .bind(v)
                .execute(&st.pool)
                .await?
                .rows_affected();
                if n == 0 {
                    return Err(ApiError::NotFound);
                }
            }
        };
    }
    if let Some(k) = &b.kind {
        check_kind(k)?;
    }
    if let Some(a) = &b.auth_env {
        check_auth_env(a.trim())?;
    }
    // Source résultante active avec un compte réservé : refusée (la désactiver reste possible).
    type Cur = (Option<String>, Option<String>, Option<String>, bool);
    let cur: Option<Cur> =
        sqlx::query_as("SELECT username, auth_env, host, enabled FROM ssr_sources WHERE id = $1")
            .bind(id)
            .fetch_optional(&st.pool)
            .await?;
    let (cu, ca, ch, ce) = cur.ok_or(ApiError::NotFound)?;
    // Ginan qui part des orbites combinées ne se mêle pas à la combinaison : ses orbites y
    // reviendraient en écho (comptées deux fois). Le poids 0 (comparée seulement) reste permis.
    if b.weight.is_some_and(|w| w > 0.0) {
        let name: String = sqlx::query_scalar("SELECT name FROM ssr_sources WHERE id = $1")
            .bind(id)
            .fetch_one(&st.pool)
            .await?;
        let name = b.name.as_deref().map(str::trim).unwrap_or(&name);
        if name == crate::ginan::SOURCE_NAME {
            let g = crate::ginan::settings(&st.pool)
                .await
                .map_err(|e| ApiError::BadRequest(format!("réglages de Ginan illisibles : {e}")))?;
            if g.orbit_mountpoint() == Some(g.output_mountpoint.as_str()) {
                return Err(ApiError::Conflict(format!(
                    "Ginan part des orbites combinées ({}) : la mêler (poids > 0) les compterait deux fois ; donner à Ginan un autre flux d'orbites (Moteur → Ginan), ou la garder en poids 0",
                    g.output_mountpoint
                )));
            }
        }
    }
    if b.enabled.unwrap_or(ce) {
        let user = b.username.clone().or(cu);
        let env = b.auth_env.clone().or(ca).unwrap_or_default();
        let host = b.host.clone().or(ch);
        check_reserved(
            user.as_deref(),
            env.trim(),
            host.as_deref().map(str::trim).filter(|h| !h.is_empty()),
        )?;
    }
    set!(
        "name",
        b.name
            .map(|v| v.trim().to_string())
            .filter(|v| !v.is_empty())
    );
    set!("kind", b.kind);
    set!(
        "host",
        b.host
            .map(|v| (!v.trim().is_empty()).then(|| v.trim().to_string()))
    );
    set!("port", b.port);
    set!(
        "mountpoint",
        b.mountpoint
            .map(|v| v.trim().to_string())
            .filter(|v| !v.is_empty())
    );
    set!(
        "auth_env",
        b.auth_env
            .map(|v| (!v.trim().is_empty()).then(|| v.trim().to_string()))
    );
    set!("weight", b.weight.map(|v| v.max(0.0)));
    set!("enabled", b.enabled);
    set!("notes", b.notes);
    set!(
        "username",
        b.username
            .map(|v| (!v.trim().is_empty()).then(|| v.trim().to_string()))
    );
    set!("password", b.password.map(|v| (!v.is_empty()).then_some(v)));
    set!(
        "failover_group",
        b.failover_group
            .map(|v| (!v.trim().is_empty()).then(|| v.trim().to_string()))
    );
    set!("priority", b.priority.map(|v| v.clamp(1, 99)));
    set!("tls", b.tls);
    let s: Option<ssr::SsrSource> = sqlx::query_as(
        "SELECT id, name, kind, host, port, mountpoint, auth_env, username, password, weight, enabled, failover_group, priority, tls FROM ssr_sources WHERE id = $1",
    )
    .bind(id)
    .fetch_optional(&st.pool)
    .await?;
    s.map(|s| Json(source_json(&s, None)))
        .ok_or(ApiError::NotFound)
}

pub async fn ssr_delete_source(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let n = sqlx::query("DELETE FROM ssr_sources WHERE id = $1")
        .bind(id)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    Ok(Json(json!({"deleted": true})))
}

/* ----- Surveillance automatique des bases ----- */

pub async fn watch_get(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let c = crate::watch::config(&st.pool).await?;
    let counts: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_object_agg(verdict, n), '{}'::json) FROM (SELECT verdict, count(*) AS n FROM base_watch w JOIN bases b USING (mountpoint) WHERE b.state <> 'archived' GROUP BY verdict) t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({ "config": c, "counts": counts })))
}

#[derive(Deserialize)]
pub struct WatchBody {
    enabled: Option<bool>,
    move_warn_m: Option<f64>,
    move_crit_m: Option<f64>,
    sustain_min: Option<i32>,
    auto_degrade: Option<bool>,
    auto_quarantine: Option<bool>,
    auto_restore: Option<bool>,
    notify_owner: Option<bool>,
    auto_correct: Option<bool>,
    correct_after_h: Option<f64>,
}

pub async fn watch_patch(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<WatchBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    macro_rules! set {
        ($col:literal, $val:expr) => {
            if let Some(v) = $val {
                sqlx::query(concat!(
                    "UPDATE watch_config SET ",
                    $col,
                    " = $1, updated_at = now() WHERE id = 1"
                ))
                .bind(v)
                .execute(&st.pool)
                .await?;
            }
        };
    }
    if let Some(v) = b.move_warn_m {
        if !(0.005..=5.0).contains(&v) {
            return Err(ApiError::BadRequest(
                "move_warn_m : entre 0,005 et 5 m".into(),
            ));
        }
    }
    if let Some(v) = b.move_crit_m {
        if !(0.01..=50.0).contains(&v) {
            return Err(ApiError::BadRequest(
                "move_crit_m : entre 0,01 et 50 m".into(),
            ));
        }
    }
    set!("enabled", b.enabled);
    set!("move_warn_m", b.move_warn_m);
    set!("move_crit_m", b.move_crit_m);
    set!("sustain_min", b.sustain_min.map(|v| v.clamp(1, 1440)));
    set!("auto_degrade", b.auto_degrade);
    set!("auto_quarantine", b.auto_quarantine);
    set!("auto_restore", b.auto_restore);
    set!("notify_owner", b.notify_owner);
    set!("auto_correct", b.auto_correct);
    set!(
        "correct_after_h",
        b.correct_after_h.map(|v| v.clamp(0.5, 720.0))
    );
    watch_get(State(st), u).await
}

#[derive(Deserialize)]
pub struct WatchQuery {
    verdict: Option<String>,
    limit: Option<i64>,
}

/// Diagnostic par base (toutes, ou d'un verdict), les anomalies d'abord.
pub async fn watch_bases(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<WatchQuery>,
) -> ApiResult<Json<Value>> {
    let owner_only = (u.role == Role::Owner).then_some(u.id);
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t), '[]'::json) FROM (
           SELECT w.mountpoint, w.verdict, w.confidence, w.summary, w.evidence, w.since, w.updated_at, w.last_action, w.action_at, w.prior_state,
                  b.state, b.origin, b.identifier, b.owner_id, b.health_score, b.last_seen_at,
                  (SELECT username FROM users WHERE id = b.owner_id) AS owner
             FROM base_watch w JOIN bases b USING (mountpoint)
            WHERE b.state <> 'archived' AND ($1::text IS NULL OR w.verdict = $1) AND ($3::bigint IS NULL OR b.owner_id = $3)
            ORDER BY CASE w.verdict WHEN 'moved' THEN 0 WHEN 'silent' THEN 1 WHEN 'equipment' THEN 2 WHEN 'network' THEN 3 WHEN 'unknown' THEN 4 ELSE 5 END,
                     w.confidence DESC, w.mountpoint LIMIT $2) t",
    )
    .bind(q.verdict)
    .bind(q.limit.unwrap_or(500).clamp(1, 5000))
    .bind(owner_only)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

/// Réseau de lignes de base : résultat de l'ajustement par station et liaisons.
pub async fn network(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object(
           'stations', COALESCE((SELECT json_agg(t ORDER BY CASE t.verdict WHEN 'moved' THEN 0 WHEN 'ambiguous' THEN 1 ELSE 2 END, t.mountpoint)
              FROM (SELECT n.*, b.state, b.identifier, b.ref_source FROM base_network n JOIN bases b USING (mountpoint)) t), '[]'::json),
           'links', COALESCE((SELECT json_agg(l ORDER BY l.mountpoint, l.is_primary DESC, l.baseline_km) FROM base_rtk_links l), '[]'::json),
           'window_min', $1)",
    )
    .bind(crate::rtk::NETWORK_WINDOW_MIN)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct NetworkAdopt {
    /// Stations à aligner ; absentes : toutes les stations identifiables du réseau.
    mountpoints: Option<Vec<String>>,
}

/// Aligne les positions de référence sur l'ajustement réseau (position déclarée + déplacement) :
/// les biais constants (antennes non calibrées, références d'origines différentes) disparaissent,
/// et la surveillance ne mesure plus que les changements. Opérateur.
pub async fn network_adopt(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NetworkAdopt>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let rows: Vec<(String, f64, f64, f64, f64, f64, f64)> = sqlx::query_as(
        "UPDATE bases b SET ref_x = n.x, ref_y = n.y, ref_z = n.z, ref_source = 'réseau', updated_at = now()
           FROM base_network n
          WHERE n.mountpoint = b.mountpoint AND n.identifiable AND n.updated_at > now() - interval '10 minutes'
            AND ($1::text[] IS NULL OR b.mountpoint = ANY($1))
          RETURNING b.mountpoint, n.de, n.dn, n.du, n.x, n.y, n.z",
    )
    .bind(b.mountpoints)
    .fetch_all(&st.pool)
    .await?;
    for (mp, de, dn, du, ..) in &rows {
        let key = format!(
            "network:adopt:{mp}:{}",
            horodate::Horodate::now().timestamp()
        );
        crate::alerts::raise(
            &st.pool,
            &key,
            crate::alerts::Level::Info,
            "réseau",
            Some(mp),
            &format!(
                "référence alignée sur le réseau par {} : E {:+.3} N {:+.3} U {:+.3} m",
                u.name, de, dn, du
            ),
            None,
        )
        .await;
        crate::alerts::resolve(&st.pool, &key).await;
        crate::alerts::resolve(&st.pool, &format!("watch:moved:{mp}")).await;
    }
    // Les écarts relatifs aux anciennes références n'ont plus de sens dans l'historique.
    let names: Vec<&String> = rows.iter().map(|r| &r.0).collect();
    sqlx::query("UPDATE base_network SET de = 0, dn = 0, du = 0, verdict = 'stable' WHERE mountpoint = ANY($1)")
        .bind(&names)
        .execute(&st.pool)
        .await?;
    let _ = castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    tracing::info!(user = %u.name, n = rows.len(), "références alignées sur le réseau");
    Ok(Json(json!({ "adopted": rows.len(), "mountpoints": names })))
}

// ---------------------------------------------------------------------------------------------
// Sourcetable d'un caster SSR : choisir le point de montage parmi les flux du caster SSR lui-même

#[derive(Deserialize)]
pub struct SourcetableQuery {
    host: String,
    port: Option<i32>,
    #[serde(default)]
    tls: bool,
    /// Identifiants saisis (jamais enregistrés ici) ; sinon ceux d'une source existante.
    username: Option<String>,
    password: Option<String>,
    source_id: Option<i64>,
}

/// Nature d'un flux d'après sa ligne STR : `ssr` (corrections d'orbite, d'horloge, de biais, VTEC),
/// `eph` (éphémérides radiodiffusées seules), `obs` (observations d'une station), `autre`.
pub fn str_category(s: &ntrip::StrLine) -> &'static str {
    let fmt = s.format.to_ascii_uppercase();
    let msgs: Vec<u16> = s
        .format_details
        .split(',')
        .filter_map(|m| m.trim().split('(').next()?.trim().parse().ok())
        .collect();
    let any = |r: std::ops::RangeInclusive<u16>| msgs.iter().any(|m| r.contains(m));
    if fmt.contains("SSR") || any(1057..=1068) || any(1240..=1270) || msgs.contains(&4076) {
        "ssr"
    } else if any(1071..=1137) || any(1001..=1012) {
        "obs"
    } else if msgs
        .iter()
        .any(|m| matches!(m, 1019 | 1020 | 1041 | 1042 | 1044 | 1045 | 1046))
    {
        "eph"
    } else if msgs.is_empty() && fmt.replace(' ', "").starts_with("RTCM3") {
        // Flux RTCM 3 annoncé sans liste de messages : en pratique, celui d'une station.
        "obs"
    } else {
        "autre"
    }
}

/// `POST /api/v1/ssr/sourcetable` (opérateur) : lit la sourcetable du caster SSR indiqué (TLS
/// possible) et rend ses flux classés. Lecture **anonyme** : les identifiants éventuels sont
/// ignorés.
pub async fn ssr_sourcetable(
    State(st): State<AppState>,
    u: AuthUser,
    Body(q): Body<SourcetableQuery>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let host = q.host.trim();
    if host.is_empty() || host.contains('/') || host.contains(' ') {
        return Err(ApiError::BadRequest(
            "adresse du caster SSR requise (nom ou IP, sans URL)".into(),
        ));
    }
    let port = q.port.unwrap_or(if q.tls { 443 } else { 2101 });
    if !(1..=65535).contains(&port) {
        return Err(ApiError::BadRequest("port invalide".into()));
    }
    let mut ep = ntrip::Endpoint::new(host, port as u16).internal();
    if q.tls {
        ep = ep.with_tls(ssr::extra_ca());
    }
    // Jamais d'identifiant : une sourcetable est publique, et une connexion authentifiée de plus
    // sur un compte partagé peut couper la session d'une autre machine (2/11, campagne du poste d’essai).
    let _ = (&q.username, &q.password, &q.source_id, &st);
    let lines = match tokio::time::timeout(
        std::time::Duration::from_secs(30),
        ntrip::fetch_sourcetable(&ep, ntrip::Version::V2),
    )
    .await
    {
        Ok(Ok(l)) => l,
        Ok(Err(e)) => {
            return Err(ApiError::BadRequest(format!(
                "sourcetable de {host}:{port} illisible : {e}"
            )))
        }
        Err(_) => {
            return Err(ApiError::BadRequest(format!(
                "{host}:{port} ne répond pas (30 s){}",
                if q.tls {
                    ""
                } else {
                    " ; essayer TLS sur le port 443 ?"
                }
            )))
        }
    };
    let mut items: Vec<Value> = lines
        .iter()
        .map(|s| {
            json!({ "mountpoint": s.mountpoint, "identifier": s.identifier, "format": s.format,
                    "messages": s.format_details, "nav_system": s.nav_system, "network": s.network,
                    "country": s.country, "generator": s.generator, "authentication": s.authentication,
                    "category": str_category(s) })
        })
        .collect();
    items.sort_by(|a, b| {
        let rank = |v: &Value| match v["category"].as_str() {
            Some("ssr") => 0,
            Some("eph") => 1,
            Some("obs") => 2,
            _ => 3,
        };
        rank(a)
            .cmp(&rank(b))
            .then_with(|| a["mountpoint"].as_str().cmp(&b["mountpoint"].as_str()))
    });
    let count = |c: &str| items.iter().filter(|v| v["category"] == c).count();
    Ok(Json(json!({
        "host": host, "port": port, "tls": q.tls, "total": items.len(),
        "ssr": count("ssr"), "eph": count("eph"), "streams": items,
    })))
}

#[cfg(test)]
mod sourcetable_tests {
    use super::str_category;

    fn cat(line: &str) -> &'static str {
        str_category(&ntrip::parse_str_line(line).unwrap())
    }

    #[test]
    fn classement_des_flux() {
        assert_eq!(cat("STR;SSRA00XXX0;Essai;RTCM 3 SSR;1057(5),1058(5),1059(5);0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;"), "ssr");
        assert_eq!(cat("STR;CLK00XXX0;Essai;RTCM 3;1060(5),1066(5);0;GPS+GLO;NET;FRA;0;0;0;1;gen;none;B;N;3000;"), "ssr");
        assert_eq!(
            cat("STR;SSRA00RTK0;Combiné;IGS SSR;4076(5);0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;"),
            "ssr"
        );
        assert_eq!(cat("STR;BCEP00XXX0;Eph;RTCM 3.3;1019(5),1020(5),1045(5);0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;"), "eph");
        assert_eq!(cat("STR;BASE01;Base;RTCM 3.3;1005(10),1077(1),1087(1);2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;"), "obs");
        assert_eq!(
            cat("STR;BASE02;Base;RTCM 3.3;;2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;"),
            "obs"
        );
        assert_eq!(
            cat("STR;CMR01;Base;CMR+;;2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;"),
            "autre"
        );
    }
}
