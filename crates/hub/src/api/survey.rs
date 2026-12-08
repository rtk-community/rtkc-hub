//! Levé absolu des bases (`crate::survey`) : création, suivi, annulation, adoption du résultat ;
//! noms d'antennes connus des fichiers ANTEX du hub.

use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use crate::{castercfg, ppp};
use axum::extract::{Path, Query, State};
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

const COLS: &str =
    "id, mountpoint, created_by, created_at, starts_at, ends_at, status, detail, bytes, epochs,
    antenna, arp_height_m, products, product_files, next_try_at, result, computed_at, updated_at";

#[derive(Deserialize)]
pub struct NewSurvey {
    /// Durée d'enregistrement (h) : 1 à 72, 24 par défaut.
    hours: Option<f64>,
}

/// `POST /bases/{mp}/surveys` (opérateur) : lance l'enregistrement.
pub async fn create(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Body(b): Body<NewSurvey>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let hours = b.hours.unwrap_or(24.0);
    if !(0.02..=72.0).contains(&hours) {
        return Err(ApiError::BadRequest("durée de 1 min à 72 h".into()));
    }
    let base: Option<(Option<String>, Option<f64>)> = sqlx::query_as(
        "SELECT base_antenna(mountpoint, receiver), arp_height_m FROM bases WHERE mountpoint = $1 AND state <> 'archived'",
    )
    .bind(&mp)
    .fetch_optional(&st.pool)
    .await?;
    let (antenna, arp) = base.ok_or(ApiError::NotFound)?;
    let busy: bool = sqlx::query_scalar(
        "SELECT EXISTS (SELECT 1 FROM abs_surveys WHERE mountpoint = $1 AND status IN ('recording', 'waiting_products', 'computing'))",
    )
    .bind(&mp)
    .fetch_one(&st.pool)
    .await?;
    if busy {
        return Err(ApiError::Conflict(format!(
            "un levé de {mp} est déjà en cours"
        )));
    }
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO abs_surveys (mountpoint, created_by, ends_at, antenna, arp_height_m)
         VALUES ($1, $2, now() + make_interval(secs => $3), $4, $5) RETURNING id",
    )
    .bind(&mp)
    .bind(&u.name)
    .bind(hours * 3600.0)
    .bind(antenna.map(|a| a.split_whitespace().collect::<Vec<_>>().join(" ")))
    .bind(arp)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({ "id": id })))
}

/// `GET /bases/{mp}/surveys` : levés de la base, du plus récent au plus ancien.
pub async fn list(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        let own: Option<Option<i64>> =
            sqlx::query_scalar("SELECT owner_id FROM bases WHERE mountpoint = $1")
                .bind(&mp)
                .fetch_optional(&st.pool)
                .await?;
        if own.flatten() != Some(u.id) {
            return Err(ApiError::Forbidden);
        }
    } else {
        u.require_staff()?;
    }
    let v: Value = sqlx::query_scalar(sqlx::AssertSqlSafe(format!(
        "SELECT COALESCE(json_agg(t ORDER BY t.id DESC), '[]'::json) FROM (SELECT {COLS} FROM abs_surveys WHERE mountpoint = $1) t"
    )))
    .bind(&mp)
    .fetch_one(&st.pool)
    .await?;
    let frame: Option<Option<String>> =
        sqlx::query_scalar("SELECT ref_frame FROM bases WHERE mountpoint = $1")
            .bind(&mp)
            .fetch_optional(&st.pool)
            .await?;
    Ok(Json(json!({
        "surveys": v,
        "frame": ppp::frame_of(frame.flatten().as_deref()).name(),
    })))
}

/// `POST /surveys/{id}/cancel` (opérateur) : arrête un levé non terminé.
pub async fn cancel(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let n = sqlx::query(
        "UPDATE abs_surveys SET status = 'cancelled', next_try_at = NULL, detail = $2, updated_at = now()
          WHERE id = $1 AND status IN ('recording', 'waiting_products', 'computing', 'done')",
    )
    .bind(id)
    .bind(format!("annulé par {}", u.name))
    .execute(&st.pool)
    .await?
    .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    Ok(Json(json!({ "cancelled": true })))
}

#[derive(Deserialize)]
pub struct AdoptBody {
    /// Point adopté : `l1_pc` (centre de phase L1, à diffuser avec ADVNULLANTENNA), `arp` ou `marker`.
    point: String,
}

/// `POST /surveys/{id}/adopt` (opérateur) : le point choisi, dans le repère de la base, devient
/// sa position de référence.
pub async fn adopt(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    Body(b): Body<AdoptBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let row: Option<(String, Option<Value>, String)> =
        sqlx::query_as("SELECT mountpoint, result, status FROM abs_surveys WHERE id = $1")
            .bind(id)
            .fetch_optional(&st.pool)
            .await?;
    let (mp, result, status) = row.ok_or(ApiError::NotFound)?;
    let result = result
        .filter(|_| status == "done")
        .ok_or_else(|| ApiError::BadRequest("levé sans résultat".into()))?;
    if !matches!(b.point.as_str(), "l1_pc" | "arp" | "marker") {
        return Err(ApiError::BadRequest("point : l1_pc, arp ou marker".into()));
    }
    let frame: Option<String> =
        sqlx::query_scalar("SELECT ref_frame FROM bases WHERE mountpoint = $1")
            .bind(&mp)
            .fetch_one(&st.pool)
            .await?;
    let frame = ppp::frame_of(frame.as_deref());
    let key = match frame {
        gnss_engine::frames::RefFrame::Etrf2000 => "etrf2000",
        gnss_engine::frames::RefFrame::Itrf2020 => "itrf2020",
    };
    let p = result[key][&b.point]
        .as_array()
        .and_then(|a| {
            Some([
                a.first()?.as_f64()?,
                a.get(1)?.as_f64()?,
                a.get(2)?.as_f64()?,
            ])
        })
        .ok_or_else(|| {
            ApiError::BadRequest(format!(
                "point {} non calculé (antenne ou hauteur d'ARP inconnue)",
                b.point
            ))
        })?;
    // Le point choisi devient celui de la référence : les solutions PPP et RTK y seront exprimées.
    let point = crate::ppp::RefPoint::parse(&b.point).unwrap_or(crate::ppp::RefPoint::Arp);
    sqlx::query(
        "UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = $5, ref_point = $6, updated_at = now() WHERE mountpoint = $1",
    )
    .bind(&mp)
    .bind(p[0])
    .bind(p[1])
    .bind(p[2])
    .bind(format!("levé absolu {id}"))
    .bind(point.name())
    .execute(&st.pool)
    .await?;
    let _ = castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    Ok(Json(
        json!({ "adopted": true, "mountpoint": mp, "frame": frame.name(), "point": b.point }),
    ))
}

#[derive(Deserialize)]
pub struct AntexQuery {
    q: Option<String>,
}

static ANTEX: std::sync::OnceLock<Vec<String>> = std::sync::OnceLock::new();

/// `GET /antex/antennas?q=` : noms d'antennes récepteur des fichiers ANTEX du hub (50 au plus).
pub async fn antennas(u: AuthUser, Query(q): Query<AntexQuery>) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let names = ANTEX.get_or_init(|| {
        ppp::load_antex()
            .map(|a| a.receiver_names())
            .unwrap_or_default()
    });
    let needle =
        q.q.unwrap_or_default()
            .to_ascii_uppercase()
            .replace(['-', ' '], "");
    let hits: Vec<&String> = names
        .iter()
        .filter(|n| {
            needle.is_empty()
                || n.to_ascii_uppercase()
                    .replace(['-', ' '], "")
                    .contains(&needle)
        })
        .take(50)
        .collect();
    Ok(Json(json!({ "loaded": names.len(), "antennas": hits })))
}
