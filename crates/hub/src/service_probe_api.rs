//! Rovers de contrôle, côté base de données : enregistrement des cycles (gnss-qc), métriques, et API
//! `/api/v1/service-probes` — liste avec le dernier résultat et un court historique (équipe),
//! création, modification et suppression (opérateurs et administrateurs).
//!
//! Les routes sont rassemblées dans [`routes`], à fusionner dans le routeur de `/api/v1`. La
//! logique de mesure et de classement, sans base, est dans `service_probe`.

use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::service_probe::{
    alert_key, Hysteresis, Measurement, Route, State as ServiceState, Verdict,
};
use crate::state::AppState;
use axum::extract::{Path, Query, State};
use axum::routing::{get, patch};
use axum::{Json, Router};
use gnss_codec::geo::Ecef;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::PgPool;

/// Rovers de contrôle actifs au plus : chacun ouvre une connexion par cycle sur le caster.
pub const MAX_ENABLED: i64 = 16;
/// Bornes de l'intervalle entre deux cycles (s), comme la contrainte de la table.
pub const INTERVAL_S: std::ops::RangeInclusive<i32> = 30..=3600;

/// Routes des rovers de contrôle, relatives à `/api/v1`.
pub fn routes() -> Router<AppState> {
    Router::new()
        .route("/service-probes", get(list).post(create))
        .route("/service-probes/{id}", patch(update).delete(remove))
        .route("/service-probes/{id}/results", get(results))
}

/// Liste : réglages, dernier état, dernier résultat et les 30 derniers cycles en abrégé.
pub async fn list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let probes = list_probes(&st.pool).await?;
    let (host, port) = match crate::service_probe::public_host(&st.cfg) {
        Some(h) => (
            Some(h),
            Some(st.cfg.public_caster_port.unwrap_or(st.cfg.caster_port)),
        ),
        None => (None, None),
    };
    Ok(Json(json!({
        "probes": probes,
        // Adresse publique que les rovers de contrôle essaient ; absente : chemin interne seulement.
        "public_caster": {"host": host, "port": port},
        "max_enabled": MAX_ENABLED,
    })))
}

pub async fn list_probes(pool: &PgPool) -> sqlx::Result<Value> {
    sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.name), '[]'::json) FROM (
           SELECT p.id, p.name, p.mountpoint, p.lat, p.lon, p.alt, p.via_public, p.enabled, p.interval_s,
                  CASE WHEN NOT p.enabled THEN 'disabled' ELSE COALESCE(p.state, 'pending') END AS state,
                  p.state_since, p.last_at, p.last_public, p.last_endpoint, p.last_error, p.last_reasons,
                  p.failures, p.successes, p.alert_open, p.created_at,
                  (SELECT row_to_json(r) FROM (
                     SELECT at, ok, state, public_path, endpoint, connect_ms, first_frame_ms, frames, bytes, crc_errors,
                            epochs, latency_ms_avg, latency_ms_max, sats, has_1005, station_id, served_by, error, reasons
                       FROM service_probe_results WHERE probe_id = p.id ORDER BY at DESC, id DESC LIMIT 1) r) AS last_result,
                  (SELECT COALESCE(json_agg(h ORDER BY h.at, h.id), '[]'::json) FROM (
                     SELECT id, at, state, public_path, connect_ms, first_frame_ms, round(latency_ms_avg) AS latency_ms_avg
                       FROM service_probe_results WHERE probe_id = p.id ORDER BY at DESC, id DESC LIMIT 30) h) AS history,
                  (SELECT round(100.0 * count(*) FILTER (WHERE ok) / NULLIF(count(*), 0), 1)
                     FROM service_probe_results WHERE probe_id = p.id AND at > now() - interval '24 hours') AS ok_pct_24h
             FROM service_probes p) t",
    )
    .fetch_one(pool)
    .await
}

#[derive(Deserialize)]
pub struct ResultsQuery {
    hours: Option<i32>,
    limit: Option<i64>,
}

/// Historique des cycles d'un rover de contrôle (24 h par défaut, 2000 lignes au plus).
pub async fn results(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    Query(q): Query<ResultsQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    match probe_results(&st.pool, id, q.hours.unwrap_or(24), q.limit.unwrap_or(500)).await? {
        Some(v) => Ok(Json(v)),
        None => Err(ApiError::NotFound),
    }
}

/// Cycles d'un rover de contrôle, du plus récent au plus ancien ; `None` s'il n'existe pas.
pub async fn probe_results(
    pool: &PgPool,
    id: i64,
    hours: i32,
    limit: i64,
) -> sqlx::Result<Option<Value>> {
    let known: Option<i64> = sqlx::query_scalar("SELECT id FROM service_probes WHERE id = $1")
        .bind(id)
        .fetch_optional(pool)
        .await?;
    if known.is_none() {
        return Ok(None);
    }
    sqlx::query_scalar(
        "SELECT COALESCE(json_agg(r ORDER BY r.at DESC, r.id DESC), '[]'::json) FROM (
           SELECT id, at, ok, state, public_path, endpoint, connect_ms, first_frame_ms, frames, bytes, crc_errors, epochs,
                  latency_ms_avg, latency_ms_max, sats, has_1005, station_id, served_by, error, reasons
             FROM service_probe_results
            WHERE probe_id = $1 AND at > now() - make_interval(hours => $2)
            ORDER BY at DESC, id DESC LIMIT $3) r",
    )
    .bind(id)
    .bind(hours.clamp(1, 24 * 31))
    .bind(limit.clamp(1, 2000))
    .fetch_one(pool)
    .await
    .map(Some)
}

#[derive(Deserialize, Default)]
pub struct NewProbe {
    pub name: String,
    pub mountpoint: String,
    pub lat: Option<f64>,
    pub lon: Option<f64>,
    pub alt: Option<f64>,
    pub via_public: Option<bool>,
    pub enabled: Option<bool>,
    pub interval_s: Option<i32>,
}

/// Nom d'un rover de contrôle : il entre dans la clé d'alerte et dans les métriques.
pub fn check_name(name: &str) -> Result<(), ApiError> {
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
    Ok(())
}

pub fn check_mountpoint(mp: &str) -> Result<(), ApiError> {
    if !crate::castercfg::valid_mountpoint(mp) {
        return Err(ApiError::BadRequest("point de montage invalide".into()));
    }
    Ok(())
}

/// Position annoncée : latitude et longitude ensemble ou pas du tout, dans leurs bornes.
pub fn check_position(
    lat: Option<f64>,
    lon: Option<f64>,
    alt: Option<f64>,
) -> Result<(), ApiError> {
    match (lat, lon) {
        (None, None) if alt.is_none() => Ok(()),
        (None, None) => Err(ApiError::BadRequest(
            "altitude sans position : donner aussi la latitude et la longitude".into(),
        )),
        (Some(lat), Some(lon))
            if (-90.0..=90.0).contains(&lat)
                && (-180.0..=180.0).contains(&lon)
                && alt.is_none_or(|a| (-1_000.0..=10_000.0).contains(&a)) =>
        {
            Ok(())
        }
        (Some(_), Some(_)) => Err(ApiError::BadRequest("position invalide".into())),
        _ => Err(ApiError::BadRequest(
            "position : latitude et longitude vont ensemble".into(),
        )),
    }
}

pub fn check_interval(interval_s: i32) -> Result<(), ApiError> {
    if !INTERVAL_S.contains(&interval_s) {
        return Err(ApiError::BadRequest(format!(
            "intervalle : de {} à {} secondes",
            INTERVAL_S.start(),
            INTERVAL_S.end()
        )));
    }
    Ok(())
}

async fn check_capacity(pool: &PgPool, except: Option<i64>) -> ApiResult<()> {
    let n: i64 = sqlx::query_scalar(
        "SELECT count(*) FROM service_probes WHERE enabled AND id IS DISTINCT FROM $1",
    )
    .bind(except)
    .fetch_one(pool)
    .await?;
    if n >= MAX_ENABLED {
        return Err(ApiError::BadRequest(format!(
            "{MAX_ENABLED} rovers de contrôle actifs au plus"
        )));
    }
    Ok(())
}

fn unique(e: sqlx::Error) -> ApiError {
    match e {
        sqlx::Error::Database(d) if d.is_unique_violation() => {
            ApiError::Conflict("un rover de contrôle porte déjà ce nom".into())
        }
        e => ApiError::Internal(e.into()),
    }
}

pub async fn create(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NewProbe>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let id = insert_probe(&st.pool, &b).await?;
    Ok(Json(json!({"id": id, "name": b.name.trim()})))
}

/// Contrôle la saisie et crée le rover de contrôle ; rend son identifiant.
pub async fn insert_probe(pool: &PgPool, b: &NewProbe) -> ApiResult<i64> {
    let name = b.name.trim();
    let mountpoint = b.mountpoint.trim();
    check_name(name)?;
    check_mountpoint(mountpoint)?;
    check_position(b.lat, b.lon, b.alt)?;
    let interval_s = b.interval_s.unwrap_or(60);
    check_interval(interval_s)?;
    let enabled = b.enabled.unwrap_or(true);
    if enabled {
        check_capacity(pool, None).await?;
    }
    sqlx::query_scalar(
        "INSERT INTO service_probes (name, mountpoint, lat, lon, alt, via_public, enabled, interval_s)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8) RETURNING id",
    )
    .bind(name)
    .bind(mountpoint)
    .bind(b.lat)
    .bind(b.lon)
    .bind(b.lat.map(|_| b.alt.unwrap_or(100.0)))
    .bind(b.via_public.unwrap_or(true))
    .bind(enabled)
    .bind(interval_s)
    .fetch_one(pool)
    .await
    .map_err(unique)
}

#[derive(Deserialize, Default)]
pub struct ProbePatch {
    pub mountpoint: Option<String>,
    pub lat: Option<f64>,
    pub lon: Option<f64>,
    pub alt: Option<f64>,
    /// Retire la position annoncée (plus de GGA).
    #[serde(default)]
    pub clear_position: bool,
    pub via_public: Option<bool>,
    pub enabled: Option<bool>,
    pub interval_s: Option<i32>,
}

/// Modifie un rover de contrôle. Le nom ne change pas : il identifie l'alerte et les métriques.
pub async fn update(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    Body(b): Body<ProbePatch>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let name = apply_patch(&st.pool, id, &b).await?;
    Ok(Json(json!({"id": id, "name": name})))
}

/// Contrôle la saisie et applique la modification ; rend le nom du rover de contrôle.
pub async fn apply_patch(pool: &PgPool, id: i64, b: &ProbePatch) -> ApiResult<String> {
    let mountpoint = b.mountpoint.as_deref().map(str::trim);
    if let Some(mp) = mountpoint {
        check_mountpoint(mp)?;
    }
    if b.clear_position && (b.lat.is_some() || b.lon.is_some() || b.alt.is_some()) {
        return Err(ApiError::BadRequest(
            "clear_position ne se combine pas avec une position".into(),
        ));
    }
    if b.lat.is_some() || b.lon.is_some() {
        check_position(b.lat, b.lon, b.alt)?;
    } else if b.alt.is_some_and(|a| !(-1_000.0..=10_000.0).contains(&a)) {
        return Err(ApiError::BadRequest("altitude invalide".into()));
    }
    if let Some(i) = b.interval_s {
        check_interval(i)?;
    }
    if b.enabled == Some(true) {
        check_capacity(pool, Some(id)).await?;
    }
    // L'altitude seule ne s'applique qu'à une position déjà donnée. L'état est remis à zéro :
    // l'ancien classement ne dit rien du nouveau réglage.
    let name: Option<String> = sqlx::query_scalar(
        "UPDATE service_probes SET
                mountpoint = COALESCE($2, mountpoint),
                lat = CASE WHEN $6 THEN NULL ELSE COALESCE($3, lat) END,
                lon = CASE WHEN $6 THEN NULL ELSE COALESCE($4, lon) END,
                alt = CASE WHEN $6 THEN NULL
                           WHEN COALESCE($3, lat) IS NULL THEN NULL
                           ELSE COALESCE($5, alt, 100) END,
                via_public = COALESCE($7, via_public),
                enabled = COALESCE($8, enabled),
                interval_s = COALESCE($9, interval_s),
                state = NULL, state_since = NULL, last_error = NULL, last_reasons = NULL,
                failures = 0, successes = 0
          WHERE id = $1 RETURNING name",
    )
    .bind(id)
    .bind(mountpoint)
    .bind(b.lat)
    .bind(b.lon)
    .bind(b.alt)
    .bind(b.clear_position)
    .bind(b.via_public)
    .bind(b.enabled)
    .bind(b.interval_s)
    .fetch_optional(pool)
    .await?;
    let Some(name) = name else {
        return Err(ApiError::NotFound);
    };
    if b.enabled == Some(false) {
        close_alert(pool, id, &name).await;
    }
    Ok(name)
}

/// Un rover de contrôle arrêté ou supprimé ne laisse pas d'alerte ouverte derrière lui.
async fn close_alert(pool: &PgPool, id: i64, name: &str) {
    crate::alerts::resolve(pool, &alert_key(name)).await;
    let _ = sqlx::query("UPDATE service_probes SET alert_open = false WHERE id = $1")
        .bind(id)
        .execute(pool)
        .await;
}

pub async fn remove(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if !delete_probe(&st.pool, id).await? {
        return Err(ApiError::NotFound);
    }
    Ok(Json(json!({"id": id, "deleted": true})))
}

/// Supprime un rover de contrôle, ses résultats (cascade) et referme son alerte.
pub async fn delete_probe(pool: &PgPool, id: i64) -> sqlx::Result<bool> {
    let name: Option<String> =
        sqlx::query_scalar("DELETE FROM service_probes WHERE id = $1 RETURNING name")
            .bind(id)
            .fetch_optional(pool)
            .await?;
    let Some(name) = name else {
        return Ok(false);
    };
    close_alert(pool, id, &name).await;
    Ok(true)
}

/// Le rover de contrôle dont on enregistre un cycle.
#[derive(Debug, Clone, Copy)]
pub struct ProbeRef<'a> {
    pub id: i64,
    pub name: &'a str,
    pub mountpoint: &'a str,
}

/// Enregistre un cycle d'un rover de contrôle et son dernier état.
pub async fn record(
    pool: &PgPool,
    probe: ProbeRef<'_>,
    route: &Route,
    m: &Measurement,
    v: &Verdict,
    h: &Hysteresis,
) -> anyhow::Result<()> {
    // Base servie : celle dont la position connue est à moins de 50 m de la 1005 reçue.
    let mut served_by: Option<String> = None;
    if let Some([x, y, z]) = m.position {
        let bases: Vec<(String, f64, f64, f64)> = sqlx::query_as(
            "SELECT mountpoint, ref_x, ref_y, ref_z FROM bases WHERE ref_x IS NOT NULL AND state <> 'archived'",
        )
        .fetch_all(pool)
        .await?;
        served_by = crate::vbs::nearest_known_base(Ecef { x, y, z }, &bases)
            .filter(|(_, km)| *km < 0.05)
            .map(|(mp, _)| mp);
    }
    let ok = v.state == ServiceState::Ok;
    let int = |v: Option<u32>| v.map(|v| v.min(i32::MAX as u32) as i32);
    sqlx::query(
        "INSERT INTO service_probe_results (probe_id, ok, state, public_path, endpoint, connect_ms, first_frame_ms, frames, bytes,
                                            crc_errors, epochs, latency_ms_avg, latency_ms_max, sats, has_1005, station_id,
                                            served_by, error, reasons)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19)",
    )
    .bind(probe.id)
    .bind(ok)
    .bind(v.state.as_str())
    .bind(route.public)
    .bind(route.label())
    .bind(int(m.connect_ms))
    .bind(int(m.first_frame_ms))
    .bind(m.frames.min(i32::MAX as u32) as i32)
    .bind(m.bytes.min(i64::MAX as u64) as i64)
    .bind(m.crc_errors.min(i32::MAX as u32) as i32)
    .bind(m.epochs.min(i32::MAX as u32) as i32)
    .bind(m.latency_ms_avg)
    .bind(m.latency_ms_max)
    .bind(json!(m.sats))
    .bind(m.has_1005)
    .bind(m.station_id)
    .bind(&served_by)
    .bind(&m.error)
    .bind(json!(v.reasons))
    .execute(pool)
    .await?;
    // `state_since` ne bouge que si l'état change.
    sqlx::query(
        "UPDATE service_probes SET state = $2,
                state_since = CASE WHEN state_since IS NULL OR state IS DISTINCT FROM $2 THEN now() ELSE state_since END,
                last_at = now(), last_public = $3, last_endpoint = $4, last_error = $5, last_reasons = $6,
                failures = $7, successes = $8, alert_open = $9
          WHERE id = $1",
    )
    .bind(probe.id)
    .bind(v.state.as_str())
    .bind(route.public)
    .bind(route.label())
    .bind(v.reasons.first())
    .bind(json!(v.reasons))
    .bind(h.failures.min(i32::MAX as u32) as i32)
    .bind(h.successes.min(i32::MAX as u32) as i32)
    .bind(h.open)
    .execute(pool)
    .await?;
    crate::alerts::notify_event(
        pool,
        json!({ "type": "service_probe", "probe": probe.name, "mountpoint": probe.mountpoint, "state": v.state.as_str(),
                "public_path": route.public, "connect_ms": m.connect_ms, "first_frame_ms": m.first_frame_ms,
                "latency_ms": m.latency_ms_avg, "sats": m.total_sats(), "reasons": v.reasons }),
    )
    .await;
    Ok(())
}

/// Dernier cycle d'un rover de contrôle, pour les métriques.
#[derive(sqlx::FromRow)]
struct ProbeMetric {
    name: String,
    mountpoint: String,
    state: String,
    last_public: Option<bool>,
    connect_ms: Option<i32>,
    first_frame_ms: Option<i32>,
    latency_ms_avg: Option<f64>,
}

/// Métriques des rovers de contrôle : dernier cycle de chaque rover actif, s'il est récent (un
/// service gnss-qc arrêté ne laisse pas un « ok » figé).
pub async fn metrics(pool: &PgPool) -> sqlx::Result<String> {
    let rows: Vec<ProbeMetric> = sqlx::query_as(
        "SELECT p.name, p.mountpoint, p.state, p.last_public, r.connect_ms, r.first_frame_ms, r.latency_ms_avg
           FROM service_probes p
           LEFT JOIN LATERAL (SELECT connect_ms, first_frame_ms, latency_ms_avg FROM service_probe_results
                               WHERE probe_id = p.id ORDER BY at DESC LIMIT 1) r ON true
          WHERE p.enabled AND p.state IS NOT NULL
            AND p.last_at > now() - make_interval(secs => 3 * p.interval_s + 60)
          ORDER BY p.name",
    )
    .fetch_all(pool)
    .await?;
    Ok(render_metrics(&rows))
}

fn render_metrics(rows: &[ProbeMetric]) -> String {
    let mut out = String::new();
    let rows: Vec<&ProbeMetric> = rows
        .iter()
        .filter(|r| {
            check_name(&r.name).is_ok() && crate::castercfg::valid_mountpoint(&r.mountpoint)
        })
        .collect();
    let labels = |r: &ProbeMetric| {
        format!(
            "probe=\"{}\",mountpoint=\"{}\",path=\"{}\"",
            r.name,
            r.mountpoint,
            if r.last_public == Some(true) {
                "public"
            } else {
                "internal"
            }
        )
    };
    out.push_str("# HELP rtkc_hub_service_probe_state Service rendu aux rovers, vu par un rover de contrôle : 0 ok, 1 dégradé, 2 en panne.\n");
    out.push_str("# TYPE rtkc_hub_service_probe_state gauge\n");
    for r in &rows {
        let v = match r.state.as_str() {
            "ok" => 0,
            "degraded" => 1,
            _ => 2,
        };
        out.push_str(&format!(
            "rtkc_hub_service_probe_state{{{}}} {v}\n",
            labels(r)
        ));
    }
    let mut series = |name: &str, value: &dyn Fn(&ProbeMetric) -> Option<f64>| {
        out.push_str(&format!("# TYPE {name} gauge\n"));
        for r in &rows {
            if let Some(v) = value(r) {
                out.push_str(&format!("{name}{{{}}} {v}\n", labels(r)));
            }
        }
    };
    series("rtkc_hub_service_probe_connect_ms", &|r| {
        r.connect_ms.map(f64::from)
    });
    series("rtkc_hub_service_probe_first_frame_ms", &|r| {
        r.first_frame_ms.map(f64::from)
    });
    series("rtkc_hub_service_probe_correction_age_ms", &|r| {
        r.latency_ms_avg.map(f64::round)
    });
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn saisie_d_un_rover_de_controle() {
        assert!(check_name("lyon-centre_2").is_ok());
        for bad in ["", "a b", "é", "x:y", &"n".repeat(41)] {
            assert!(check_name(bad).is_err(), "{bad}");
        }
        assert!(check_mountpoint("NEAR").is_ok());
        assert!(check_mountpoint("NEAR/../x").is_err());
        assert!(check_mountpoint("").is_err());
        // Position : tout ou rien, dans les bornes.
        assert!(check_position(None, None, None).is_ok());
        assert!(check_position(Some(45.75), Some(4.85), None).is_ok());
        assert!(check_position(Some(45.75), Some(4.85), Some(180.0)).is_ok());
        assert!(check_position(Some(45.75), None, None).is_err());
        assert!(check_position(None, Some(4.85), None).is_err());
        assert!(check_position(None, None, Some(100.0)).is_err());
        assert!(check_position(Some(91.0), Some(4.85), None).is_err());
        assert!(check_position(Some(45.0), Some(181.0), None).is_err());
        assert!(check_position(Some(f64::NAN), Some(4.85), None).is_err());
        assert!(check_position(Some(45.0), Some(4.85), Some(1e9)).is_err());
        assert!(check_interval(30).is_ok() && check_interval(3600).is_ok());
        assert!(check_interval(29).is_err() && check_interval(3601).is_err());
    }

    #[test]
    fn metriques_des_rovers_de_controle() {
        let row = |name: &str, state: &str, public: bool, latency: Option<f64>| ProbeMetric {
            name: name.into(),
            mountpoint: "NEAR".into(),
            state: state.into(),
            last_public: Some(public),
            connect_ms: latency.map(|_| 42),
            first_frame_ms: latency.map(|_| 310),
            latency_ms_avg: latency,
        };
        let out = render_metrics(&[
            row("lyon", "ok", true, Some(412.4)),
            row("brest", "down", false, None),
            // Un nom qui casserait le format d'exposition n'est pas publié.
            row("x\"} 1\nfaux", "ok", true, Some(1.0)),
        ]);
        assert!(out.contains(
            "rtkc_hub_service_probe_state{probe=\"lyon\",mountpoint=\"NEAR\",path=\"public\"} 0\n"
        ));
        assert!(out.contains(
            "rtkc_hub_service_probe_state{probe=\"brest\",mountpoint=\"NEAR\",path=\"internal\"} 2\n"
        ));
        assert!(out.contains("rtkc_hub_service_probe_connect_ms{probe=\"lyon\",mountpoint=\"NEAR\",path=\"public\"} 42\n"));
        assert!(out.contains("rtkc_hub_service_probe_correction_age_ms{probe=\"lyon\",mountpoint=\"NEAR\",path=\"public\"} 412\n"));
        // En panne : pas de délais inventés.
        assert!(!out.contains("connect_ms{probe=\"brest\""));
        assert!(!out.contains("faux"));
    }

    /// Essai sur une vraie base PostgreSQL jetable (vide : les migrations y sont appliquées).
    /// `SERVICE_PROBE_TEST_DATABASE_URL=postgres://… cargo test -p rtkc-hub -- --ignored rovers_de_controle_sur_base_reelle`
    #[tokio::test]
    #[ignore = "demande une base PostgreSQL jetable via SERVICE_PROBE_TEST_DATABASE_URL"]
    async fn rovers_de_controle_sur_base_reelle() {
        use crate::service_probe::{classify, route, AlertAction, Settings};
        let url = std::env::var("SERVICE_PROBE_TEST_DATABASE_URL").expect("base d'essai requise");
        let pool = sqlx::postgres::PgPoolOptions::new()
            .max_connections(2)
            .connect(&url)
            .await
            .unwrap();
        crate::db::migrate(&pool).await.unwrap();
        sqlx::query("DELETE FROM service_probes")
            .execute(&pool)
            .await
            .unwrap();

        // Création : saisie contrôlée, nom unique, GGA seulement si la position est donnée.
        let new = |name: &str, lat: Option<f64>| NewProbe {
            name: name.into(),
            mountpoint: "NEAR".into(),
            lat,
            lon: lat.map(|_| 4.85),
            ..Default::default()
        };
        let id = insert_probe(&pool, &new("lyon", Some(45.75)))
            .await
            .unwrap();
        let bare = insert_probe(&pool, &new("sans-gga", None)).await.unwrap();
        assert!(matches!(
            insert_probe(&pool, &new("lyon", None)).await,
            Err(ApiError::Conflict(_))
        ));
        assert!(matches!(
            insert_probe(&pool, &new("pas bon", None)).await,
            Err(ApiError::BadRequest(_))
        ));
        let v = list_probes(&pool).await.unwrap();
        assert_eq!(v[0]["name"], "lyon");
        assert_eq!(v[0]["state"], "pending");
        assert_eq!(v[0]["alt"], 100.0);
        assert_eq!(v[0]["via_public"], true);
        assert_eq!(v[0]["interval_s"], 60);
        assert_eq!(v[0]["last_result"], Value::Null);
        assert_eq!(v[1]["lat"], Value::Null);
        assert_eq!(v[1]["alt"], Value::Null);

        // Trois cycles en panne : l'alerte s'ouvre au troisième ; deux bons la referment.
        let env = [
            ("JWT_SECRET", "0123456789abcdef0123456789abcdef0123"),
            ("DATABASE_URL", "postgres://x:y@127.0.0.1/none"),
            ("MAPI_PASSWORD", "x"),
        ];
        for (k, val) in env {
            if std::env::var_os(k).is_none() {
                std::env::set_var(k, val);
            }
        }
        let mut cfg = crate::config::Config::from_env().unwrap();
        cfg.public_url = None;
        cfg.public_caster_host = None;
        let s = Settings::default();
        let r = route(&cfg, true, &s);
        let probe = ProbeRef {
            id,
            name: "lyon",
            mountpoint: "NEAR",
        };
        let key = alert_key("lyon");
        let mut h = Hysteresis::default();
        let down = Measurement::failed("connexion impossible : refusée");
        let good = Measurement {
            connect_ms: Some(40),
            first_frame_ms: Some(300),
            frames: 60,
            bytes: 9_000,
            epochs: 10,
            latency_ms_avg: Some(350.4),
            latency_ms_max: Some(600.0),
            sats: std::collections::BTreeMap::from([("G".to_string(), 9), ("E".to_string(), 8)]),
            has_1005: true,
            station_id: Some(42),
            position: Some([4_627_851.765_2, 119_640.071_1, 4_372_993.526_3]),
            duration_ms: 10_000,
            ..Default::default()
        };
        let open = || async {
            sqlx::query_scalar::<_, i64>(
                "SELECT count(*) FROM alerts WHERE key = $1 AND resolved_at IS NULL",
            )
            .bind(&key)
            .fetch_one(&pool)
            .await
            .unwrap()
        };
        for (m, expected_open) in [(&down, 0), (&down, 0), (&down, 1), (&good, 1), (&good, 0)] {
            let v = classify(m, &s);
            match h.observe(v.state, &s) {
                AlertAction::Raise(_) => {
                    let msg = crate::service_probe::alert_message(v.state, "NEAR", &v, &r, true);
                    crate::alerts::raise(
                        &pool,
                        &key,
                        crate::alerts::Level::Critical,
                        "service",
                        None,
                        &msg,
                        None,
                    )
                    .await;
                }
                AlertAction::Resolve => {
                    crate::alerts::resolve(&pool, &key).await;
                }
                _ => {}
            }
            record(&pool, probe, &r, m, &v, &h).await.unwrap();
            assert_eq!(open().await, expected_open);
        }
        let v = list_probes(&pool).await.unwrap();
        let p = &v[0];
        assert_eq!(p["state"], "ok");
        assert_eq!(p["last_public"], false);
        assert_eq!(p["last_endpoint"], "caster:2101");
        assert_eq!(p["alert_open"], false);
        assert_eq!(p["successes"], 2);
        assert_eq!(p["ok_pct_24h"], 40.0);
        assert_eq!(p["history"].as_array().unwrap().len(), 5);
        assert_eq!(p["history"][0]["state"], "down");
        assert_eq!(p["history"][4]["latency_ms_avg"], 350.0);
        let last = &p["last_result"];
        assert_eq!(last["ok"], true);
        assert_eq!(last["connect_ms"], 40);
        assert_eq!(last["sats"]["G"], 9);
        assert_eq!(last["station_id"], 42);
        assert_eq!(last["public_path"], false);
        let all = probe_results(&pool, id, 24, 500).await.unwrap().unwrap();
        assert_eq!(all.as_array().unwrap().len(), 5);
        assert_eq!(all[0]["state"], "ok");
        assert_eq!(all[4]["error"], "connexion impossible : refusée");
        assert_eq!(all[4]["connect_ms"], Value::Null);
        assert!(probe_results(&pool, i64::MAX, 24, 500)
            .await
            .unwrap()
            .is_none());

        // Métriques : seul le rover qui a tourné récemment est publié.
        let out = metrics(&pool).await.unwrap();
        assert!(out.contains(
            "rtkc_hub_service_probe_state{probe=\"lyon\",mountpoint=\"NEAR\",path=\"internal\"} 0\n"
        ), "{out}");
        assert!(out.contains(
            "correction_age_ms{probe=\"lyon\",mountpoint=\"NEAR\",path=\"internal\"} 350\n"
        ));
        assert!(!out.contains("sans-gga"));

        // Modification : l'état repart de zéro ; l'arrêt referme l'alerte restée ouverte.
        let patch = ProbePatch {
            alt: Some(250.0),
            interval_s: Some(120),
            via_public: Some(false),
            ..Default::default()
        };
        assert_eq!(apply_patch(&pool, id, &patch).await.unwrap(), "lyon");
        // Altitude seule sur un rover sans position : elle reste vide.
        apply_patch(&pool, bare, &patch).await.unwrap();
        let v = list_probes(&pool).await.unwrap();
        assert_eq!(v[0]["alt"], 250.0);
        assert_eq!(v[0]["interval_s"], 120);
        assert_eq!(v[0]["state"], "pending");
        assert_eq!(v[1]["alt"], Value::Null);
        let clear = ProbePatch {
            clear_position: true,
            ..Default::default()
        };
        apply_patch(&pool, id, &clear).await.unwrap();
        assert_eq!(list_probes(&pool).await.unwrap()[0]["lat"], Value::Null);
        assert!(matches!(
            apply_patch(
                &pool,
                id,
                &ProbePatch {
                    interval_s: Some(5),
                    ..Default::default()
                }
            )
            .await,
            Err(ApiError::BadRequest(_))
        ));
        assert!(matches!(
            apply_patch(&pool, i64::MAX, &ProbePatch::default()).await,
            Err(ApiError::NotFound)
        ));
        crate::alerts::raise(
            &pool,
            &key,
            crate::alerts::Level::Warning,
            "service",
            None,
            "x",
            None,
        )
        .await;
        let stop = ProbePatch {
            enabled: Some(false),
            ..Default::default()
        };
        apply_patch(&pool, id, &stop).await.unwrap();
        assert_eq!(open().await, 0);
        assert_eq!(list_probes(&pool).await.unwrap()[0]["state"], "disabled");

        // Purge : les cycles plus vieux que la rétention partent, les autres restent.
        sqlx::query(
            "UPDATE service_probe_results SET at = now() - interval '40 days' WHERE NOT ok",
        )
        .execute(&pool)
        .await
        .unwrap();
        crate::db::purge(&pool, 30).await.unwrap();
        let left = probe_results(&pool, id, 24 * 31, 2000)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(left.as_array().unwrap().len(), 2);

        // Suppression : les résultats suivent.
        assert!(delete_probe(&pool, id).await.unwrap());
        assert!(!delete_probe(&pool, id).await.unwrap());
        let n: i64 = sqlx::query_scalar("SELECT count(*) FROM service_probe_results")
            .fetch_one(&pool)
            .await
            .unwrap();
        assert_eq!(n, 0);
        delete_probe(&pool, bare).await.unwrap();
    }
}
