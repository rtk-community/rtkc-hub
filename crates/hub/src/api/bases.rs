//! Bases, bancs d'essai, séries QC et positions ; inscription et télémétrie depuis les bases.

use crate::auth::{self, AuthUser, Role};
use crate::castercfg::valid_mountpoint;
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::{Path, Query, State};
use axum::http::HeaderMap;
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

/// Colonnes publiques d'une base (jamais les secrets).
const BASE_COLS: &str = "b.mountpoint, b.origin, b.state, b.owner_id, b.identifier, b.country, b.network, b.lat, b.lon,
    b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.ref_point, b.antenna_real, b.arp_height_m, b.remote_host, b.remote_port, b.bench, b.qc_enabled, b.health_score,
    b.health_detail, b.last_qc_at, b.receiver, b.last_seen_at, b.created_at, b.updated_at, b.str_line, b.vpn_required,
    b.vbs_excluded, b.ppp_enabled, b.rtk_enabled, b.rtk_reference, b.ginan_enabled, b.ginan_id, b.decipede_id, b.decipede,
    (SELECT row_to_json(d) FROM (SELECT served_at, reference_generation, base_mode FROM decipede_served ds
        WHERE ds.mountpoint = b.mountpoint ORDER BY served_at DESC LIMIT 1) d) AS decipede_served,
    (SELECT address FROM vpn_peers v WHERE v.mountpoint = b.mountpoint) AS vpn_address";

const STATES: [&str; 5] = ["validation", "active", "degraded", "quarantine", "archived"];

#[derive(Deserialize)]
pub struct ListQuery {
    origin: Option<String>,
    state: Option<String>,
    q: Option<String>,
    qc: Option<bool>,
    bench: Option<String>,
    limit: Option<i64>,
    offset: Option<i64>,
}

pub async fn list(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<ListQuery>,
) -> ApiResult<Json<Value>> {
    let owner_only = (u.role == Role::Owner).then_some(u.id);
    let sql = format!(
        "SELECT json_build_object('total', (SELECT count(*) FROM bases b WHERE {w}),
                                  'items', COALESCE((SELECT json_agg(t) FROM (SELECT {BASE_COLS},
                                       (SELECT count(*) FROM sessions s WHERE s.ended_at IS NULL AND s.kind = 'client'
                                          AND (s.mountpoint = b.mountpoint OR s.virtual_mountpoint = b.mountpoint)) AS clients_now
                                     FROM bases b WHERE {w}
                                     ORDER BY b.qc_enabled DESC, b.mountpoint LIMIT $7 OFFSET $8) t), '[]'::json))",
        w = "($1::text IS NULL OR b.origin = $1) AND ($2::text IS NULL OR b.state = $2)
             AND ($3::text IS NULL OR b.mountpoint ILIKE '%' || $3 || '%' OR b.identifier ILIKE '%' || $3 || '%')
             AND ($4::bool IS NULL OR b.qc_enabled = $4) AND ($5::text IS NULL OR b.bench = $5)
             AND ($6::bigint IS NULL OR b.owner_id = $6)"
    );
    let v: Value = sqlx::query_scalar(sqlx::AssertSqlSafe(sql))
        .bind(q.origin)
        .bind(q.state)
        .bind(q.q)
        .bind(q.qc)
        .bind(q.bench)
        .bind(owner_only)
        .bind(q.limit.unwrap_or(200).clamp(1, 2000))
        .bind(q.offset.unwrap_or(0).max(0))
        .fetch_one(&st.pool)
        .await?;
    Ok(Json(v))
}

pub(crate) async fn load(st: &AppState, mp: &str) -> ApiResult<Value> {
    let v: Option<Value> = sqlx::query_scalar(sqlx::AssertSqlSafe(format!(
        // `network` (verdict du réseau de lignes de base, plus bas) masque la colonne du même nom :
        // le nom du réseau de la base est rendu aussi sous `network_name`.
        "SELECT row_to_json(t) FROM (SELECT {BASE_COLS}, b.network AS network_name,
            (SELECT row_to_json(q) FROM (SELECT * FROM stream_qc WHERE mountpoint = b.mountpoint ORDER BY at DESC LIMIT 1) q) AS last_qc,
            (SELECT count(*) FROM sessions s WHERE s.ended_at IS NULL AND s.kind = 'client'
               AND (s.mountpoint = b.mountpoint OR s.virtual_mountpoint = b.mountpoint)) AS clients_now,
            (SELECT count(*) FROM alerts a WHERE a.mountpoint = b.mountpoint AND a.resolved_at IS NULL) AS alerts_open,
            (SELECT row_to_json(w) FROM (SELECT verdict, confidence, summary, since, updated_at, last_action, action_at FROM base_watch WHERE mountpoint = b.mountpoint) w) AS watch,
            (SELECT row_to_json(k) FROM base_rtk_state k WHERE k.mountpoint = b.mountpoint) AS rtk,
            (SELECT COALESCE(json_agg(l ORDER BY l.is_primary DESC, l.baseline_km), '[]'::json) FROM base_rtk_links l WHERE l.mountpoint = b.mountpoint) AS rtk_links,
            (SELECT row_to_json(h) FROM (SELECT updated_at, at, mode, detail, frame, sigma_h, sigma_u, omega_rtk, score, threshold,
                    rtk_reference, de, dn, du, n_fused, n_single, n_inconsistent, n_refused, last_fused_at, inconsistent_since
               FROM base_hybrid_state WHERE mountpoint = b.mountpoint) h) AS hybrid,
            (SELECT row_to_json(n) FROM base_network n WHERE n.mountpoint = b.mountpoint) AS network
           FROM bases b WHERE b.mountpoint = $1) t"
    )))
    .bind(mp)
    .fetch_optional(&st.pool)
    .await?;
    v.ok_or(ApiError::NotFound)
}

pub(crate) async fn check_owner(st: &AppState, u: &AuthUser, mp: &str) -> ApiResult<()> {
    if u.role >= Role::Operator {
        return Ok(());
    }
    if u.role == Role::Owner {
        let owner: Option<Option<i64>> =
            sqlx::query_scalar("SELECT owner_id FROM bases WHERE mountpoint = $1")
                .bind(mp)
                .fetch_optional(&st.pool)
                .await?;
        if owner.flatten() == Some(u.id) {
            return Ok(());
        }
    }
    Err(ApiError::Forbidden)
}

pub async fn get_one(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        check_owner(&st, &u, &mp).await?;
    }
    Ok(Json(load(&st, &mp).await?))
}

#[derive(Deserialize)]
pub struct NewBase {
    mountpoint: String,
    /// local (défaut) ou remote.
    origin: Option<String>,
    identifier: Option<String>,
    country: Option<String>,
    network: Option<String>,
    lat: Option<f64>,
    lon: Option<f64>,
    owner_id: Option<i64>,
    bench: Option<String>,
    qc_enabled: Option<bool>,
    state: Option<String>,
    remote_host: Option<String>,
    remote_port: Option<i32>,
    remote_user: Option<String>,
    remote_password: Option<String>,
    ref_x: Option<f64>,
    ref_y: Option<f64>,
    ref_z: Option<f64>,
}

pub async fn create(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NewBase>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if !valid_mountpoint(&b.mountpoint) {
        return Err(ApiError::BadRequest(
            "mountpoint invalide (lettres, chiffres, _ - . ; 100 car. max)".into(),
        ));
    }
    let origin = b.origin.as_deref().unwrap_or("local");
    if !matches!(origin, "local" | "remote") {
        return Err(ApiError::BadRequest(
            "origin : local ou remote (les bases proxy sont synchronisées automatiquement)".into(),
        ));
    }
    if origin == "remote" && b.remote_host.is_none() {
        return Err(ApiError::BadRequest(
            "remote_host requis pour une base remote".into(),
        ));
    }
    let state = b.state.as_deref().unwrap_or("active");
    if !STATES.contains(&state) {
        return Err(ApiError::BadRequest("état inconnu".into()));
    }
    if let Some(why) = super::engine::mountpoint_taken(&st.pool, &b.mountpoint).await? {
        return Err(ApiError::Conflict(format!(
            "ce mountpoint est déjà pris : {why}"
        )));
    }
    let password = (origin == "local").then(|| auth::random_token(16));
    let have_ref = b.ref_x.is_some() && b.ref_y.is_some() && b.ref_z.is_some();
    sqlx::query(
        "INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, country, network, lat, lon, bench, qc_enabled,
                            source_user, source_password, remote_host, remote_port, remote_user, remote_password,
                            ref_x, ref_y, ref_z, ref_source)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21)",
    )
    .bind(&b.mountpoint)
    .bind(origin)
    .bind(state)
    .bind(b.owner_id)
    .bind(b.identifier.unwrap_or_else(|| b.mountpoint.clone()))
    .bind(b.country.unwrap_or_else(|| "FRA".into()))
    .bind(b.network.unwrap_or_default())
    .bind(b.lat)
    .bind(b.lon)
    .bind(&b.bench)
    .bind(b.qc_enabled.unwrap_or(true))
    .bind(password.as_ref().map(|_| b.mountpoint.clone()))
    .bind(&password)
    .bind(&b.remote_host)
    .bind(b.remote_port.unwrap_or(2101))
    .bind(&b.remote_user)
    .bind(&b.remote_password)
    .bind(b.ref_x)
    .bind(b.ref_y)
    .bind(b.ref_z)
    .bind(have_ref.then_some("declared"))
    .execute(&st.pool)
    .await?;
    let reloaded = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    let mut v = load(&st, &b.mountpoint).await?;
    v["source_credentials"] = match &password {
        Some(pw) => json!({ "mountpoint": b.mountpoint, "user": b.mountpoint, "password": pw,
                            "note": "affiché une seule fois ; RTKBase : mot de passe NTRIP du mountpoint" }),
        None => Value::Null,
    };
    v["caster_reloaded"] = json!(reloaded.is_ok());
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct UpdateBase {
    identifier: Option<String>,
    country: Option<String>,
    network: Option<String>,
    lat: Option<f64>,
    lon: Option<f64>,
    qc_enabled: Option<bool>,
    /// Chaîne vide = retirer du banc.
    bench: Option<String>,
    /// 0 = aucun propriétaire.
    owner_id: Option<i64>,
    ref_x: Option<f64>,
    ref_y: Option<f64>,
    ref_z: Option<f64>,
    remote_host: Option<String>,
    remote_port: Option<i32>,
    remote_user: Option<String>,
    remote_password: Option<String>,
    /// La source doit se connecter par le tunnel WireGuard.
    vpn_required: Option<bool>,
    /// Ne pas donner cette base à vbsd.
    vbs_excluded: Option<bool>,
    /// Suivi PPP temps réel (gnss-ppp).
    ppp_enabled: Option<bool>,
    /// Base donnée à Ginan (mode réseau, module `ginan`).
    ginan_enabled: Option<bool>,
    /// Contrôle par ligne de base RTK depuis une base voisine ; référence imposée (vide : automatique).
    rtk_enabled: Option<bool>,
    rtk_reference: Option<String>,
    /// Revenir à la position déclarée par la station (dernière 1005 enregistrée ; vide sinon).
    reset_reference: Option<bool>,
    /// Repère des coordonnées de référence (ETRF2000, ITRF2020 ; vide : repère du réseau).
    ref_frame: Option<String>,
    /// Point de la référence : `arp`, `apc_l1` (centre de phase L1, convention ADVNULLANTENNA),
    /// `marker` ; vide : déduit de l'antenne annoncée.
    ref_point: Option<String>,
    /// Antenne réelle, nom ANTEX (vide : celle de la station) ; hauteur de l'ARP (m, négatif : retirer).
    antenna_real: Option<String>,
    arp_height_m: Option<f64>,
    /// Station Decipede associée (identifiant matériel, 16 hexadécimaux) ; chaîne vide = dissocier.
    decipede_id: Option<String>,
    /// Réglages servis à la station Decipede (`signal_group`, `ntp_server`, `tilt_alarm_deg`, …).
    decipede: Option<Value>,
}

pub async fn update(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Body(b): Body<UpdateBase>,
) -> ApiResult<Json<Value>> {
    check_owner(&st, &u, &mp).await?;
    let operator = u.role >= Role::Operator;
    let mut tx = st.pool.begin().await?;
    macro_rules! set {
        ($col:literal, $val:expr) => {
            if let Some(v) = $val {
                sqlx::query(concat!(
                    "UPDATE bases SET ",
                    $col,
                    " = $2, updated_at = now() WHERE mountpoint = $1"
                ))
                .bind(&mp)
                .bind(v)
                .execute(&mut *tx)
                .await?;
            }
        };
    }
    set!("identifier", b.identifier);
    set!("country", b.country);
    set!("network", b.network);
    set!("lat", b.lat);
    set!("lon", b.lon);
    if operator {
        set!("qc_enabled", b.qc_enabled);
        set!("bench", b.bench.map(|v| (!v.is_empty()).then_some(v)));
        set!("owner_id", b.owner_id.map(|v| (v != 0).then_some(v)));
        set!("remote_host", b.remote_host);
        set!("remote_port", b.remote_port);
        set!("remote_user", b.remote_user);
        set!("remote_password", b.remote_password);
        set!("vpn_required", b.vpn_required);
        set!("vbs_excluded", b.vbs_excluded);
        set!("ppp_enabled", b.ppp_enabled);
        set!("ginan_enabled", b.ginan_enabled);
        set!("rtk_enabled", b.rtk_enabled);
        if let Some(id) = &b.decipede_id {
            let v = if id.trim().is_empty() {
                None
            } else {
                Some(super::decipede::hardware_id(id).ok_or_else(|| {
                    ApiError::BadRequest("decipede_id : 16 caractères hexadécimaux".into())
                })?)
            };
            if sqlx::query(
                "UPDATE bases SET decipede_id = $2, updated_at = now() WHERE mountpoint = $1",
            )
            .bind(&mp)
            .bind(&v)
            .execute(&mut *tx)
            .await
            .is_err()
            {
                return Err(ApiError::Conflict(
                    "cet identifiant Decipede est déjà associé à une autre base".into(),
                ));
            }
        }
        if let Some(d) = &b.decipede {
            if !d.is_object() {
                return Err(ApiError::BadRequest("decipede : objet attendu".into()));
            }
            set!("decipede", Some(d.clone()));
        }
        if let Some(f) = &b.ref_frame {
            let v = match f.trim() {
                "" => None,
                f => Some(
                    gnss_engine::frames::RefFrame::parse(f)
                        .ok_or_else(|| {
                            ApiError::BadRequest(
                                "repère inconnu : ETRF2000 (RGF93 v2b, ETRS89) ou ITRF2020".into(),
                            )
                        })?
                        .name()
                        .to_string(),
                ),
            };
            set!("ref_frame", Some(v));
        }
        if let Some(p) = &b.ref_point {
            let v = match p.trim() {
                "" => None,
                p => Some(
                    crate::ppp::RefPoint::parse(p)
                        .ok_or_else(|| {
                            ApiError::BadRequest(
                                "point de référence : arp, apc_l1 (centre de phase L1) ou marker"
                                    .into(),
                            )
                        })?
                        .name()
                        .to_string(),
                ),
            };
            set!("ref_point", Some(v));
        }
        if let Some(a) = &b.antenna_real {
            let a = a.split_whitespace().collect::<Vec<_>>().join(" ");
            if a.len() > 40 {
                return Err(ApiError::BadRequest(
                    "nom d'antenne trop long (ANTEX : 20 caractères)".into(),
                ));
            }
            set!("antenna_real", Some((!a.is_empty()).then_some(a)));
        }
        if let Some(h) = b.arp_height_m {
            if !(h < 0.0 || h <= 100.0) {
                return Err(ApiError::BadRequest(
                    "hauteur d'ARP hors domaine (0 à 100 m)".into(),
                ));
            }
            set!("arp_height_m", Some((h >= 0.0).then_some(h)));
        }
        if let Some(r) = b.rtk_reference.as_deref().map(str::trim) {
            if r == mp {
                return Err(ApiError::BadRequest(
                    "une base ne peut pas être sa propre référence RTK".into(),
                ));
            }
            if !r.is_empty() {
                let exists: bool =
                    sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)")
                        .bind(r)
                        .fetch_one(&mut *tx)
                        .await?;
                if !exists {
                    return Err(ApiError::BadRequest(format!(
                        "référence RTK inconnue : {r}"
                    )));
                }
            }
            set!(
                "rtk_reference",
                Some((!r.is_empty()).then(|| r.to_string()))
            );
        }
        if b.reset_reference == Some(true) {
            sqlx::query(
                "UPDATE bases SET (ref_x, ref_y, ref_z, ref_source) = (
                   SELECT p.x, p.y, p.z, 'rtcm1005' FROM base_positions p
                    WHERE p.mountpoint = $1 AND p.source = 'rtcm1005' ORDER BY p.at DESC LIMIT 1), updated_at = now()
                 WHERE mountpoint = $1",
            )
            .bind(&mp)
            .execute(&mut *tx)
            .await?;
        }
        if let (Some(x), Some(y), Some(z)) = (b.ref_x, b.ref_y, b.ref_z) {
            let r = (x * x + y * y + z * z).sqrt();
            if !(6_300_000.0..=6_400_000.0).contains(&r) {
                return Err(ApiError::BadRequest(
                    "position de référence ECEF invalide".into(),
                ));
            }
            sqlx::query("UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = 'manual', updated_at = now() WHERE mountpoint = $1")
                .bind(&mp)
                .bind(x)
                .bind(y)
                .bind(z)
                .execute(&mut *tx)
                .await?;
        }
    }
    tx.commit().await?;
    if b.vpn_required == Some(false) {
        crate::alerts::resolve(&st.pool, &format!("vpn:outside:{mp}")).await;
    }
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    Ok(Json(load(&st, &mp).await?))
}

/// Action groupée : `mountpoints` explicites ou `filter` (mêmes critères que la liste) ;
/// `set` : options à appliquer à toutes. Opérateur.
#[derive(Deserialize)]
pub struct BulkBody {
    mountpoints: Option<Vec<String>>,
    filter: Option<ListQuery>,
    set: BulkSet,
}

#[derive(Deserialize, Default)]
pub struct BulkSet {
    qc_enabled: Option<bool>,
    ppp_enabled: Option<bool>,
    ginan_enabled: Option<bool>,
    rtk_enabled: Option<bool>,
    vbs_excluded: Option<bool>,
    vpn_required: Option<bool>,
}

pub async fn bulk(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<BulkBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let mps: Vec<String> = match (b.mountpoints, b.filter) {
        (Some(v), _) if !v.is_empty() => v,
        (_, Some(q)) => sqlx::query_scalar(
            "SELECT mountpoint FROM bases b WHERE ($1::text IS NULL OR b.origin = $1) AND ($2::text IS NULL OR b.state = $2)
             AND ($3::text IS NULL OR b.mountpoint ILIKE '%' || $3 || '%' OR b.identifier ILIKE '%' || $3 || '%')
             AND ($4::bool IS NULL OR b.qc_enabled = $4) AND ($5::text IS NULL OR b.bench = $5)",
        )
        .bind(q.origin)
        .bind(q.state)
        .bind(q.q)
        .bind(q.qc)
        .bind(q.bench)
        .fetch_all(&st.pool)
        .await?,
        _ => return Err(ApiError::BadRequest("mountpoints ou filter requis".into())),
    };
    if mps.len() > 5000 {
        return Err(ApiError::BadRequest("5000 bases au plus par action".into()));
    }
    let mut tx = st.pool.begin().await?;
    let mut n: u64 = 0;
    macro_rules! set {
        ($col:literal, $val:expr) => {
            if let Some(v) = $val {
                n = n.max(
                    sqlx::query(concat!(
                        "UPDATE bases SET ",
                        $col,
                        " = $2, updated_at = now() WHERE mountpoint = ANY($1) AND ",
                        $col,
                        " IS DISTINCT FROM $2"
                    ))
                    .bind(&mps)
                    .bind(v)
                    .execute(&mut *tx)
                    .await?
                    .rows_affected(),
                );
            }
        };
    }
    set!("qc_enabled", b.set.qc_enabled);
    set!("ppp_enabled", b.set.ppp_enabled);
    set!("ginan_enabled", b.set.ginan_enabled);
    set!("rtk_enabled", b.set.rtk_enabled);
    set!("vbs_excluded", b.set.vbs_excluded);
    set!("vpn_required", b.set.vpn_required);
    tx.commit().await?;
    if b.set.vpn_required == Some(false) {
        for mp in &mps {
            crate::alerts::resolve(&st.pool, &format!("vpn:outside:{mp}")).await;
        }
    }
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    tracing::info!(user = %u.name, bases = mps.len(), changed = n, "action groupée sur les bases");
    Ok(Json(json!({ "selected": mps.len(), "changed": n })))
}

pub async fn archive(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    set_state_inner(&st, &mp, "archived", "archive").await
}

#[derive(Deserialize)]
pub struct StateBody {
    state: String,
}

pub async fn set_state(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Body(b): Body<StateBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    set_state_inner(&st, &mp, &b.state, "manual").await
}

pub(crate) async fn set_state_inner(
    st: &AppState,
    mp: &str,
    state: &str,
    reason: &str,
) -> ApiResult<Json<Value>> {
    if !STATES.contains(&state) {
        return Err(ApiError::BadRequest("état inconnu".into()));
    }
    // Auteur et motif lus par le déclencheur de l'événement state_changed (document 11).
    let mut tx = st.pool.begin().await?;
    sqlx::query(
        "SELECT set_config('hub.actor', 'operator', true), set_config('hub.reason', $1, true)",
    )
    .bind(reason)
    .execute(&mut *tx)
    .await?;
    let n = sqlx::query("UPDATE bases SET state = $2, updated_at = now() WHERE mountpoint = $1")
        .bind(mp)
        .bind(state)
        .execute(&mut *tx)
        .await?
        .rows_affected();
    tx.commit().await?;
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    // La base est déjà à jour en base. Régénérer la sourcetable, recharger le caster
    // et couper la source (quarantaine, archivage) prend plusieurs secondes sur une
    // machine chargée : ce travail part en arrière-plan, la réponse ne l'attend pas.
    spawn_caster_followup(st, mp, state);
    // Événement de journal : ouvert puis clos aussitôt (visible dans l'historique des alertes).
    let key = format!(
        "base:state:{mp}:{state}:{}",
        horodate::Horodate::now().timestamp()
    );
    crate::alerts::raise(
        &st.pool,
        &key,
        crate::alerts::Level::Info,
        "base",
        Some(mp),
        &format!("état → {state}"),
        None,
    )
    .await;
    crate::alerts::resolve(&st.pool, &key).await;
    Ok(Json(load(st, mp).await?))
}

/// Détache un futur du chemin de réponse. Déposer le `JoinHandle` laisse la tâche
/// tourner : elle n'est pas annulée, elle n'est plus attendue.
fn detach(work: impl std::future::Future<Output = ()> + Send + 'static) {
    let _detached = tokio::spawn(work);
}

fn spawn_caster_followup(st: &AppState, mp: &str, state: &str) {
    let pool = st.pool.clone();
    let cfg = st.cfg.clone();
    let mapi = st.mapi.clone();
    let mp = mp.to_string();
    let state = state.to_string();
    detach(caster_followup(pool, cfg, mapi, mp, state));
}

async fn caster_followup(
    pool: sqlx::PgPool,
    cfg: std::sync::Arc<crate::config::Config>,
    mapi: crate::mapi::Mapi,
    mp: String,
    state: String,
) {
    if let Err(e) = crate::castercfg::sync(&pool, &cfg, &mapi).await {
        tracing::warn!("configuration du caster après changement d'état de {mp} : {e:#}");
    }
    // Un second changement a pu repasser la base active pendant que sync tournait.
    if !matches!(state.as_str(), "quarantine" | "archived") {
        return;
    }
    let current: Option<String> =
        sqlx::query_scalar("SELECT state FROM bases WHERE mountpoint = $1")
            .bind(&mp)
            .fetch_optional(&pool)
            .await
            .ok()
            .flatten();
    if current.as_deref() != Some(state.as_str()) {
        return;
    }
    let Ok(sessions) = mapi.net().await else {
        return;
    };
    for s in sessions
        .iter()
        .filter(|s| s.kind == "source" && s.mountpoint.as_deref() == Some(mp.as_str()))
    {
        if let Err(e) = mapi.drop_session(s.id).await {
            tracing::warn!("coupure de la source {mp} (session {}) : {e:#}", s.id);
        }
    }
}

pub async fn regenerate_credentials(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    check_owner(&st, &u, &mp).await?;
    let pw = auth::random_token(16);
    let n = sqlx::query("UPDATE bases SET source_user = mountpoint, source_password = $2, updated_at = now() WHERE mountpoint = $1 AND origin = 'local'")
        .bind(&mp)
        .bind(&pw)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::BadRequest(
            "seules les bases locales ont des identifiants de source".into(),
        ));
    }
    crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    Ok(Json(
        json!({ "mountpoint": mp, "user": mp, "password": pw }),
    ))
}

#[derive(Deserialize)]
pub struct SeriesQuery {
    hours: Option<f64>,
}

pub async fn qc_series(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<SeriesQuery>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        check_owner(&st, &u, &mp).await?;
    }
    let hours = q.hours.unwrap_or(6.0).clamp(0.1, 24.0 * 31.0);
    // Au-delà de 6 h, agrégation par tranches pour garder des réponses légères.
    let bucket_s = if hours <= 6.0 {
        10.0
    } else {
        (hours * 3600.0 / 720.0).ceil()
    };
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (
           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,
                  round(avg(score)) AS score, avg(latency_ms_avg) AS latency_ms, max(latency_ms_max) AS latency_ms_max,
                  sum(bytes) AS bytes, sum(frames) AS frames, sum(crc_errors) AS crc_errors, avg(pos_dev_m) AS pos_dev_m,
                  (array_agg(sats ORDER BY at DESC))[1] AS sats, (array_agg(bands ORDER BY at DESC))[1] AS bands
             FROM stream_qc WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)
             GROUP BY 1) t",
    )
    .bind(&mp)
    .bind(hours * 3600.0)
    .bind(bucket_s)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(
        json!({ "mountpoint": mp, "bucket_s": bucket_s, "points": v }),
    ))
}

pub async fn positions(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        check_owner(&st, &u, &mp).await?;
    }
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.at DESC), '[]'::json) FROM
           (SELECT at, source, x, y, z, lat, lon, h FROM base_positions WHERE mountpoint = $1 ORDER BY at DESC LIMIT 500) t",
    )
    .bind(&mp)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn list_benches(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.name), '[]'::json) FROM (
           SELECT n.name, n.description, n.created_at,
                  (SELECT json_agg(b.mountpoint ORDER BY b.mountpoint) FROM bases b WHERE b.bench = n.name) AS mountpoints,
                  (SELECT value FROM settings WHERE key = 'bench:' || n.name) AS comparison
             FROM benches n) t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct NewBench {
    name: String,
    description: Option<String>,
    mountpoints: Option<Vec<String>>,
}

pub async fn create_bench(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NewBench>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if !valid_mountpoint(&b.name) {
        return Err(ApiError::BadRequest("nom de banc invalide".into()));
    }
    sqlx::query("INSERT INTO benches (name, description) VALUES ($1, $2) ON CONFLICT (name) DO UPDATE SET description = EXCLUDED.description")
        .bind(&b.name)
        .bind(b.description.unwrap_or_default())
        .execute(&st.pool)
        .await?;
    if let Some(m) = b.mountpoints {
        sqlx::query("UPDATE bases SET bench = $1, qc_enabled = true WHERE mountpoint = ANY($2)")
            .bind(&b.name)
            .bind(&m)
            .execute(&st.pool)
            .await?;
    }
    get_bench(State(st), u, Path(b.name)).await
}

pub async fn get_bench(
    State(st): State<AppState>,
    u: AuthUser,
    Path(name): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Option<Value> = sqlx::query_scalar(sqlx::AssertSqlSafe(format!(
        "SELECT json_build_object('name', n.name, 'description', n.description,
            'comparison', (SELECT value FROM settings WHERE key = 'bench:' || n.name),
            'members', COALESCE((SELECT json_agg(t ORDER BY t.mountpoint) FROM (SELECT {BASE_COLS} FROM bases b WHERE b.bench = n.name) t), '[]'::json))
         FROM benches n WHERE n.name = $1"
    )))
    .bind(&name)
    .fetch_optional(&st.pool)
    .await?;
    v.map(Json).ok_or(ApiError::NotFound)
}

// --- Tunnel WireGuard ------------------------------------------------------------------------

/// Crée (ou recrée) le pair WireGuard d'une base et rend sa configuration, une seule fois.
pub async fn vpn_create(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    check_owner(&st, &u, &mp).await?;
    if !st.vpn.enabled {
        return Err(ApiError::BadRequest(
            "VPN désactivé (WG_ENABLE=1 dans .env, puis ./deploy/install.sh)".into(),
        ));
    }
    let server_pub = crate::vpn::server_public_key(&st.vpn)
        .await
        .ok_or_else(|| {
            ApiError::BadRequest(
                "clé publique du serveur WireGuard absente (WG_DIR/server.pub)".into(),
            )
        })?;
    let endpoint = st
        .vpn
        .endpoint
        .clone()
        .ok_or_else(|| ApiError::BadRequest("WG_ENDPOINT non défini".into()))?;
    let exists: Option<String> =
        sqlx::query_scalar("SELECT mountpoint FROM bases WHERE mountpoint = $1")
            .bind(&mp)
            .fetch_optional(&st.pool)
            .await?;
    if exists.is_none() {
        return Err(ApiError::NotFound);
    }
    let (private_key, public_key) = crate::vpn::keypair();
    let mut tx = st.pool.begin().await?;
    let current: Option<(String, String)> =
        sqlx::query_as("SELECT address, public_key FROM vpn_peers WHERE mountpoint = $1")
            .bind(&mp)
            .fetch_optional(&mut *tx)
            .await?;
    let previous_key = current.as_ref().map(|c| c.1.clone());
    let address = match current {
        Some((a, _)) => a,
        None => crate::vpn::allocate(&st.pool, &st.vpn).await?,
    };
    sqlx::query(
        "INSERT INTO vpn_peers (mountpoint, address, public_key) VALUES ($1, $2, $3)
         ON CONFLICT (mountpoint) DO UPDATE SET public_key = EXCLUDED.public_key, created_at = now()",
    )
    .bind(&mp)
    .bind(&address)
    .bind(&public_key)
    .execute(&mut *tx)
    .await?;
    tx.commit().await?;
    crate::securite::evenement(
        &st,
        "pair-wireguard",
        &format!(
            "Pair WireGuard {} pour la base {mp} (adresse {address}).",
            if previous_key.is_some() {
                "remplacé"
            } else {
                "nouveau"
            }
        ),
    )
    .await;
    if let Err(e) = crate::vpn::write_peers(&st.pool, &st.vpn).await {
        // Le fichier des pairs n'a pas pu être écrit : on remet la base dans son état précédent
        // (pair absent, ou ancienne clé) pour ne pas laisser un pair enregistré mais jamais appliqué.
        let undo = match &previous_key {
            None => {
                sqlx::query("DELETE FROM vpn_peers WHERE mountpoint = $1")
                    .bind(&mp)
                    .execute(&st.pool)
                    .await
            }
            Some(k) => {
                sqlx::query("UPDATE vpn_peers SET public_key = $2 WHERE mountpoint = $1")
                    .bind(&mp)
                    .bind(k)
                    .execute(&st.pool)
                    .await
            }
        };
        if let Err(u) = undo {
            tracing::error!("VPN {mp} : retour à l'état précédent impossible : {u}");
        }
        tracing::error!(
            "VPN {mp} : écriture de {}/peers.conf impossible : {e:#}",
            st.vpn.dir.display()
        );
        return Err(ApiError::BadRequest(format!(
            "écriture du fichier des pairs WireGuard impossible ({e}) : sur le Pi, sudo chown -R 10001 data/wireguard"
        )));
    }
    let server = st.vpn.server_address();
    Ok(Json(json!({
        "mountpoint": mp,
        "address": address,
        "wireguard_config": crate::vpn::client_config(&private_key, &address, &server_pub, &endpoint, &server),
        "ntrip_server": { "host": server, "port": 2101, "mountpoint": mp },
        "note": "clé privée affichée une seule fois ; une nouvelle génération révoque la précédente"
    })))
}

pub async fn vpn_delete(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let n = sqlx::query("DELETE FROM vpn_peers WHERE mountpoint = $1")
        .bind(&mp)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    crate::vpn::write_peers(&st.pool, &st.vpn).await?;
    Ok(Json(json!({ "ok": true })))
}

pub async fn vpn_list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let peers: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.address), '[]'::json) FROM (
           SELECT v.mountpoint, v.address, v.public_key, v.created_at, b.vpn_required, b.last_seen_at
             FROM vpn_peers v JOIN bases b USING (mountpoint)) t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({
        "enabled": st.vpn.enabled, "endpoint": st.vpn.endpoint, "server_address": st.vpn.server_address(),
        "server_public_key": crate::vpn::server_public_key(&st.vpn).await, "peers": peers
    })))
}

// --- API conjointes proposées à un agent (côté RTKBase) -------------------------------------------

#[derive(Deserialize)]
pub struct Register {
    mountpoint: String,
    identifier: Option<String>,
    lat: f64,
    lon: f64,
    country: Option<String>,
    contact: Option<String>,
    receiver: Option<String>,
    antenna: Option<String>,
}

/// Inscriptions par heure et par adresse (route publique ; le plafond global reste de 20 par heure).
const REGISTER_PER_HOUR: f64 = 10.0;
/// Télémétries par minute et par adresse, comptées avant la vérification du jeton.
const TELEMETRY_PER_MIN: f64 = 60.0;

/// Quota par adresse d'une route publique de ce module, compté avant tout travail coûteux.
fn public_quota(
    what: &str,
    capacity: f64,
    per_hour: bool,
    ext: &axum::http::Extensions,
    headers: &HeaderMap,
) -> ApiResult<()> {
    let ip = crate::clientip::client_ip(ext, headers)
        .map(|ip| ip.to_string())
        .unwrap_or_else(|| "inconnue".into());
    let l = super::rover_devices::limiter();
    let key = format!("{what}:{ip}");
    let now = std::time::Instant::now();
    if per_hour {
        l.check_per_hour(&key, capacity, now)
    } else {
        l.check(&key, capacity, now)
    }
    .map_err(ApiError::TooMany)
}

/// Longueur et contenu d'un texte libre d'inscription : la route est publique et l'identifiant
/// part dans la sourcetable du caster (une ligne par base).
fn short_text(v: Option<&str>, max: usize) -> bool {
    v.is_none_or(|s| s.chars().count() <= max && !s.chars().any(char::is_control))
}

fn register_texts_ok(b: &Register) -> bool {
    short_text(b.identifier.as_deref(), 100)
        && short_text(b.country.as_deref(), 8)
        && short_text(b.contact.as_deref(), 200)
        && short_text(b.receiver.as_deref(), 100)
        && short_text(b.antenna.as_deref(), 100)
}

/// Inscription en libre-service depuis une base (bouton RTKBase proposé à un agent).
/// La base est créée « en validation » ; un opérateur l'active après 24 h de QC.
pub async fn register(
    State(st): State<AppState>,
    ext: axum::http::Extensions,
    headers: HeaderMap,
    Body(b): Body<Register>,
) -> ApiResult<Json<Value>> {
    public_quota("reg", REGISTER_PER_HOUR, true, &ext, &headers)?;
    if !valid_mountpoint(&b.mountpoint)
        || !(-90.0..=90.0).contains(&b.lat)
        || !(-180.0..=180.0).contains(&b.lon)
    {
        return Err(ApiError::BadRequest(
            "mountpoint ou position invalide".into(),
        ));
    }
    if !register_texts_ok(&b) {
        return Err(ApiError::BadRequest(
            "champ trop long ou illisible (identifiant, pays, contact, récepteur, antenne)".into(),
        ));
    }
    let pending: i64 = sqlx::query_scalar("SELECT count(*) FROM bases WHERE state = 'validation' AND created_at > now() - interval '1 hour'")
        .fetch_one(&st.pool)
        .await?;
    if pending >= 20 {
        return Err(ApiError::Conflict(
            "trop d'inscriptions en attente, réessayer plus tard".into(),
        ));
    }
    if super::engine::mountpoint_taken(&st.pool, &b.mountpoint)
        .await?
        .is_some()
    {
        return Err(ApiError::Conflict("ce mountpoint est déjà pris".into()));
    }
    let password = auth::random_token(16);
    let token = auth::random_token(32);
    sqlx::query(
        "INSERT INTO bases (mountpoint, origin, state, identifier, country, lat, lon, qc_enabled, source_user, source_password, api_token_hash, receiver)
         VALUES ($1, 'local', 'validation', $2, $3, $4, $5, true, $1, $6, $7, $8)",
    )
    .bind(&b.mountpoint)
    .bind(b.identifier.unwrap_or_else(|| b.mountpoint.clone()))
    .bind(b.country.unwrap_or_else(|| "FRA".into()))
    .bind(b.lat)
    .bind(b.lon)
    .bind(&password)
    .bind(auth::hash_password(&token)?)
    .bind(json!({ "declared_receiver": b.receiver, "declared_antenna": b.antenna, "contact": b.contact }))
    .execute(&st.pool)
    .await?;
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    crate::alerts::raise(
        &st.pool,
        &format!("base:register:{}", b.mountpoint),
        crate::alerts::Level::Warning,
        "inscription",
        Some(&b.mountpoint),
        "nouvelle base en validation",
        None,
    )
    .await;
    Ok(Json(json!({
        "mountpoint": b.mountpoint, "state": "validation",
        "ntrip": { "user": b.mountpoint, "password": password, "port": st.cfg.caster_port },
        "api_token": token,
        "note": "mot de passe et jeton affichés une seule fois"
    })))
}

/// Télémétrie poussée par une base (`Authorization: Bearer <mountpoint>:<jeton>`).
pub async fn telemetry(
    State(st): State<AppState>,
    ext: axum::http::Extensions,
    headers: HeaderMap,
    Body(data): Body<Value>,
) -> ApiResult<Json<Value>> {
    // Avant la vérification du jeton (argon2, coûteuse) : les points de montage sont publics, un
    // inconnu pouvait sinon faire tourner ce calcul sans limite.
    public_quota("tel", TELEMETRY_PER_MIN, false, &ext, &headers)?;
    let auth = headers
        .get("authorization")
        .and_then(|v| v.to_str().ok())
        .and_then(|v| v.strip_prefix("Bearer "))
        .ok_or(ApiError::Unauthorized)?;
    let (mp, token) = auth.split_once(':').ok_or(ApiError::Unauthorized)?;
    let hash: Option<Option<String>> =
        sqlx::query_scalar("SELECT api_token_hash FROM bases WHERE mountpoint = $1")
            .bind(mp)
            .fetch_optional(&st.pool)
            .await?;
    let Some(Some(hash)) = hash else {
        return Err(ApiError::Unauthorized);
    };
    // Hors des fils du serveur HTTP, comme les autres vérifications de jeton.
    let secret = token.to_string();
    let ok = tokio::task::spawn_blocking(move || auth::verify_password(&secret, &hash))
        .await
        .unwrap_or(false);
    if !ok {
        return Err(ApiError::Unauthorized);
    }
    if data.to_string().len() > 16 * 1024 {
        return Err(ApiError::BadRequest(
            "télémétrie trop volumineuse (16 Ko max)".into(),
        ));
    }
    sqlx::query("INSERT INTO telemetry (mountpoint, data) VALUES ($1, $2)")
        .bind(mp)
        .bind(&data)
        .execute(&st.pool)
        .await?;
    Ok(Json(json!({ "ok": true })))
}

/// Ciel et signaux d'une base : dernier instantané (skyplot, C/N0 par signal, suite des messages)
/// et série des `hours` dernières heures (satellites, C/N0 moyen, pertes de verrouillage, cadence).
pub async fn sky(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<SeriesQuery>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        check_owner(&st, &u, &mp).await?;
    }
    let hours = q.hours.unwrap_or(6.0).clamp(0.1, 24.0 * 31.0);
    let last: Option<(horodate::Horodate, Value, Value)> = sqlx::query_as(
        "SELECT at, sats, suite FROM stream_sky WHERE mountpoint = $1 ORDER BY at DESC LIMIT 1",
    )
    .bind(&mp)
    .fetch_optional(&st.pool)
    .await?;
    let bucket_s = (hours * 3600.0 / 360.0).max(60.0).ceil();
    let series: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (
           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,
                  avg(jsonb_array_length(sats)) AS n_sats,
                  avg((SELECT avg(v::text::float8) FROM jsonb_array_elements(sats) e, jsonb_each(e->'cnr') kv(k, v))) AS cnr_avg,
                  sum((SELECT sum((e->>'slips')::int) FROM jsonb_array_elements(sats) e)) AS slips,
                  avg((suite->>'cadence_s')::float8) AS cadence_s,
                  avg((suite->>'jitter_s')::float8) AS jitter_s
             FROM stream_sky WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)
             GROUP BY 1) t",
    )
    .bind(&mp)
    .bind(hours * 3600.0)
    .bind(bucket_s)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({
        "mountpoint": mp, "bucket_s": bucket_s,
        "at": last.as_ref().map(|l| l.0), "sats": last.as_ref().map(|l| l.1.clone()).unwrap_or(json!([])),
        "suite": last.as_ref().map(|l| l.2.clone()).unwrap_or(Value::Null), "series": series,
    })))
}

/// Historique de la ligne de base RTK d'une base (écarts à la position déclarée).
pub async fn rtk_series(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<SeriesQuery>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        check_owner(&st, &u, &mp).await?;
    }
    let hours = q.hours.unwrap_or(6.0).clamp(0.1, 24.0 * 31.0);
    let bucket_s = (hours * 3600.0 / 720.0).max(30.0).ceil();
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (
           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,
                  avg(de) AS de, avg(dn) AS dn, avg(du) AS du, avg(sigma_u) AS sigma_u, avg(n_sat) AS n_sat,
                  avg(CASE WHEN fixed THEN 1.0 ELSE 0.0 END) AS fixed_ratio, (array_agg(reference ORDER BY at DESC))[1] AS reference
             FROM base_rtk WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2) GROUP BY 1) t",
    )
    .bind(&mp)
    .bind(hours * 3600.0)
    .bind(bucket_s)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(
        json!({ "mountpoint": mp, "bucket_s": bucket_s, "points": v }),
    ))
}

/// Historique du couplage RTK + PPP : écart à la référence, incertitudes, cohérence, part des
/// époques couplées par intervalle.
pub async fn hybrid_series(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<SeriesQuery>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        check_owner(&st, &u, &mp).await?;
    }
    let hours = q.hours.unwrap_or(6.0).clamp(0.1, 24.0 * 31.0);
    let bucket_s = (hours * 3600.0 / 720.0).max(30.0).ceil();
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (
           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,
                  avg(de) AS de, avg(dn) AS dn, avg(du) AS du, avg(sigma_h) AS sigma_h, avg(sigma_u) AS sigma_u,
                  avg(score) AS score, avg(omega_rtk) AS omega_rtk,
                  avg(CASE WHEN mode = 'fused' THEN 1.0 ELSE 0.0 END) AS fused_ratio,
                  avg(CASE WHEN mode = 'inconsistent' THEN 1.0 ELSE 0.0 END) AS inconsistent_ratio
             FROM base_hybrid WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2) GROUP BY 1) t",
    )
    .bind(&mp)
    .bind(hours * 3600.0)
    .bind(bucket_s)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(
        json!({ "mountpoint": mp, "bucket_s": bucket_s, "points": v }),
    ))
}

/// Historique du déplacement estimé par le réseau et vitesse de dérive sur la période.
pub async fn network_series(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<SeriesQuery>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        check_owner(&st, &u, &mp).await?;
    }
    let hours = q.hours.unwrap_or(24.0).clamp(1.0, 24.0 * 31.0);
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object(
           'points', COALESCE((SELECT json_agg(json_build_object('at', at, 'de', de, 'dn', dn, 'du', du, 'verdict', verdict) ORDER BY at)
                                 FROM base_network_history WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)), '[]'::json),
           'velocity', (SELECT CASE WHEN count(*) >= 6 AND extract(epoch FROM max(at) - min(at)) > 6 * 3600 THEN json_build_object(
                          'e_mm_day', regr_slope(de, extract(epoch FROM at)) * 86400000,
                          'n_mm_day', regr_slope(dn, extract(epoch FROM at)) * 86400000,
                          'u_mm_day', regr_slope(du, extract(epoch FROM at)) * 86400000,
                          'span_h', extract(epoch FROM max(at) - min(at)) / 3600) END
                          FROM base_network_history WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)))",
    )
    .bind(&mp)
    .bind(hours * 3600.0)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

/// Monitoring du ciel et des flux : chaque base (hors archivées), son suivi par gnss-qc et le
/// résumé de son dernier instantané `stream_sky` (satellites par constellation, géométrie connue,
/// C/N0 moyen, pertes de verrouillage, suite et cadence des messages, éphémérides dans le flux).
pub async fn monitoring(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    let owner_only = (u.role == Role::Owner).then_some(u.id);
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.followed DESC, t.mountpoint), '[]'::json) FROM (
           SELECT b.mountpoint, b.origin, b.state, b.identifier, b.qc_enabled, b.health_score,
                  (b.state NOT IN ('archived', 'quarantine') AND (b.qc_enabled OR b.origin = 'local')) AS followed,
                  k.at, k.n_sats, k.n_geo, k.by_sys, k.cnr_avg, k.slips,
                  (k.suite->>'cadence_s')::float8 AS cadence_s, (k.suite->>'jitter_s')::float8 AS jitter_s,
                  k.suite->>'pattern' AS pattern, (k.suite->>'pattern_share')::float8 AS pattern_share,
                  COALESCE(k.suite->'types' ?| ARRAY['1019','1020','1042','1044','1045','1046'], false) AS eph_in_stream
             FROM bases b
             LEFT JOIN LATERAL (
               SELECT s.at, s.suite, jsonb_array_length(s.sats) AS n_sats,
                      (SELECT count(*) FROM jsonb_array_elements(s.sats) e WHERE e ? 'el' AND e->>'el' IS NOT NULL) AS n_geo,
                      (SELECT jsonb_object_agg(sys, n) FROM (SELECT e->>'sys' AS sys, count(*) AS n
                         FROM jsonb_array_elements(s.sats) e GROUP BY 1) g) AS by_sys,
                      (SELECT round(avg(v::text::float8)::numeric, 1) FROM jsonb_array_elements(s.sats) e, jsonb_each(e->'cnr') kv(kk, v)) AS cnr_avg,
                      (SELECT COALESCE(sum((e->>'slips')::int), 0) FROM jsonb_array_elements(s.sats) e) AS slips
                 FROM stream_sky s WHERE s.mountpoint = b.mountpoint AND s.at > now() - interval '1 day'
                ORDER BY s.at DESC LIMIT 1) k ON true
            WHERE b.state <> 'archived' AND ($1::bigint IS NULL OR b.owner_id = $1)) t",
    )
    .bind(owner_only)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn demande(identifier: Option<&str>, contact: Option<&str>) -> Register {
        Register {
            mountpoint: "CT01".into(),
            identifier: identifier.map(str::to_string),
            lat: 45.0,
            lon: 3.0,
            country: Some("FRA".into()),
            contact: contact.map(str::to_string),
            receiver: None,
            antenna: None,
        }
    }

    #[test]
    fn inscription_publique_textes_bornes() {
        assert!(register_texts_ok(&demande(None, None)));
        assert!(register_texts_ok(&demande(
            Some("Clermont-Ferrand (école)"),
            Some("a@b.fr")
        )));
        // Un identifiant de 200 Ko n'entre ni en base ni dans la sourcetable.
        assert!(!register_texts_ok(&demande(
            Some(&"x".repeat(200_000)),
            None
        )));
        assert!(!register_texts_ok(&demande(None, Some(&"y".repeat(201)))));
        // Pas de saut de ligne ni de caractère de contrôle.
        assert!(!register_texts_ok(&demande(Some("a\nSTR;FAUX"), None)));
        // La longueur se compte en caractères, pas en octets.
        assert!(register_texts_ok(&demande(Some(&"é".repeat(100)), None)));
    }

    /// `set_state_inner` passe par `detach`. Si cette fonction attendait le futur,
    /// les 300 ms seraient comptées dans la réponse.
    #[tokio::test]
    async fn la_suite_caster_ne_retarde_pas_la_reponse() {
        let (tx, mut rx) = tokio::sync::oneshot::channel();
        let debut = std::time::Instant::now();
        detach(async move {
            tokio::time::sleep(std::time::Duration::from_millis(300)).await;
            let _ = tx.send(());
        });
        let ecoule = debut.elapsed();
        assert!(
            ecoule < std::time::Duration::from_millis(100),
            "la réponse a attendu le travail du caster : {ecoule:?}"
        );
        assert!(
            rx.try_recv().is_err(),
            "le travail du caster était déjà fini avant la réponse"
        );
        tokio::time::timeout(std::time::Duration::from_secs(2), rx)
            .await
            .expect("le travail du caster n'a pas fini")
            .ok();
    }

    #[test]
    fn quota_des_routes_publiques_par_adresse() {
        let ext = axum::http::Extensions::new();
        let h = HeaderMap::new();
        // Clé propre à cet essai (le limiteur est partagé par le processus).
        for _ in 0..3 {
            assert!(public_quota("essai-quota", 3.0, true, &ext, &h).is_ok());
        }
        assert!(matches!(
            public_quota("essai-quota", 3.0, true, &ext, &h),
            Err(ApiError::TooMany(_))
        ));
    }
}
