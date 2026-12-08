//! API des rovers v1, niveau public (`docs/contrat-api-rover/`, documents R3 et R4) : carte des
//! bases avec leur santé et leur fraîcheur, et base conseillée pour un point ou une zone.
//!
//! Aucune donnée personnelle : les positions demandées ne sont ni conservées ni journalisées (la
//! trace HTTP du back-office ne garde que le chemin, sans les paramètres) ; aucune coordonnée
//! précise de base (arrondi à 0,01°), aucun propriétaire, identifiant ni adresse de station.
//! Erreurs au format du document 5 des stations.

use super::station::{instance_id, request_id, utc, SQuery, StationError, API_VERSION};
use crate::state::AppState;
use axum::extract::{Path, State};
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use gnss_codec::geo::haversine_km;
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;

type RResult = Result<Response, StationError>;

/// Une base est « fraîche » si le caster l'a vue il y a moins de ce délai (sondage du caster et
/// fenêtres QC de 10 s).
const FRESH_S: f64 = 30.0;
/// Fenêtre QC au-delà de laquelle la santé est inconnue.
const QC_RECENT_S: i64 = 120;
const LONG_BASELINE_KM: f64 = 20.0;
/// Détour accepté pour préférer une base aux signaux propres (seuils IGS) à la plus proche.
const CLEAN_SIGNAL_DETOUR_KM: f64 = 5.0;
const MAX_BASES: usize = 500;

fn reply(v: Value, max_age: u32) -> Response {
    let rid = request_id();
    let mut h = HeaderMap::new();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    h.insert("api-version", HeaderValue::from_static(API_VERSION));
    if let Ok(v) = HeaderValue::from_str(&format!("public, max-age={max_age}")) {
        h.insert("cache-control", v);
    }
    if let Ok(v) = HeaderValue::from_str(&rid) {
        h.insert("x-request-id", v);
    }
    (StatusCode::OK, h, v.to_string()).into_response()
}

fn bad(code: &'static str, msg: impl Into<String>) -> StationError {
    StationError::new(StatusCode::UNPROCESSABLE_ENTITY, code, msg)
}

fn system_name(code: &str) -> &str {
    match code {
        "G" => "GPS",
        "R" => "GLO",
        "E" => "GAL",
        "C" => "BDS",
        "J" => "QZS",
        "S" => "SBAS",
        "I" => "IRN",
        other => other,
    }
}

/// Vue publique d'une base.
#[derive(Debug, Clone)]
pub struct PublicBase {
    pub mountpoint: String,
    pub network: String,
    pub kind: &'static str,
    pub lat: f64,
    pub lon: f64,
    pub state: String,
    pub health: &'static str,
    pub age_s: Option<f64>,
    pub systems: Vec<String>,
    pub signals: Vec<String>,
    pub messages: Vec<u16>,
    pub reference_generation: i64,
    pub position_verdict: String,
    pub near_eligible: bool,
    /// Qualité par signal de la dernière minute analysée (seuils IGS : multitrajet, sauts,
    /// complétude) : `good`, `degraded` ou `unknown` (pas d'analyse depuis 10 min).
    pub signal_quality: &'static str,
    /// Repère de la coordonnée émise par la base (lot rover R5) : le sien s'il est déclaré, sinon
    /// celui du réseau (`REF_FRAME`, ETRF2000 : RGF93 v2b / ETRS89). Une position RTK du rover
    /// est dans ce repère.
    pub reference_frame: &'static str,
    /// Point auquel se rapporte la coordonnée émise : `arp`, `apc_l1` (bases Centipède qui
    /// annoncent ADVNULLANTENNA) ou `marker`.
    pub reference_point: &'static str,
}

impl PublicBase {
    pub fn fresh(&self) -> bool {
        self.age_s.is_some_and(|a| a < FRESH_S)
    }

    /// Utilisable pour un conseil : vivante, saine, position non mise en cause par le réseau.
    pub fn healthy(&self) -> bool {
        self.fresh()
            && matches!(self.state.as_str(), "active" | "validation")
            && matches!(self.health, "good" | "fair" | "unknown")
            && self.position_verdict != "moved"
    }

    fn json(&self) -> Value {
        let r2 = |v: f64| (v * 100.0).round() / 100.0;
        json!({
            "mountpoint": self.mountpoint, "network": self.network, "kind": self.kind,
            "approx": { "lat": r2(self.lat), "lon": r2(self.lon), "precision_deg": 0.01 },
            "state": self.state, "health": self.health, "fresh": self.fresh(),
            "age_s": self.age_s.map(|a| (a * 10.0).round() / 10.0),
            "systems": self.systems, "signals": self.signals, "messages": self.messages,
            "reference_generation": self.reference_generation,
            "position_verdict": self.position_verdict,
            "served_by_near": self.near_eligible,
            "signal_quality": self.signal_quality,
            "reference_frame": self.reference_frame,
            "reference_point": self.reference_point,
        })
    }
}

pub fn health_class(score: Option<i32>) -> &'static str {
    match score {
        Some(s) if s >= 80 => "good",
        Some(s) if s >= 50 => "fair",
        Some(_) => "poor",
        None => "unknown",
    }
}

/// Bases publiques : servies par ce caster (locales) ou suivies d'un caster amont (relais),
/// non archivées, avec une position. Les bases « remote » (lues sur un caster externe, non
/// déclarées ici, ex. bancs cachés) ne sont pas publiques.
pub async fn public_bases(st: &AppState) -> Result<Vec<PublicBase>, StationError> {
    let rows = sqlx::query(
        "SELECT b.mountpoint, b.origin, b.state, b.network, b.lat, b.lon,
                extract(epoch FROM now() - b.last_seen_at)::float8 AS age_s,
                q.score, q.sats, q.bands, q.msg_counts,
                COALESCE(s.reference_generation, 0) AS reference_generation,
                CASE WHEN n.mountpoint IS NULL OR n.updated_at < now() - interval '10 minutes' THEN 'unknown'
                     WHEN NOT n.identifiable THEN 'ambiguous'
                     ELSE n.verdict END AS verdict,
                (k.suite -> 'sigqc' ->> 'igs_ok')::bool AS igs_ok,
                b.ref_frame, b.ref_point, b.receiver->>'antenna' AS announced_antenna
           FROM bases b
           LEFT JOIN LATERAL (
                SELECT score, sats, bands, msg_counts FROM stream_qc
                 WHERE mountpoint = b.mountpoint AND at > now() - make_interval(secs => $1)
                 ORDER BY at DESC LIMIT 1) q ON true
           LEFT JOIN LATERAL (
                SELECT suite FROM stream_sky
                 WHERE mountpoint = b.mountpoint AND at > now() - interval '10 minutes'
                 ORDER BY at DESC LIMIT 1) k ON true
           LEFT JOIN station_state s ON s.mountpoint = b.mountpoint
           LEFT JOIN base_network n ON n.mountpoint = b.mountpoint
          WHERE b.origin IN ('local', 'proxy') AND b.state <> 'archived'
            AND b.lat IS NOT NULL AND b.lon IS NOT NULL
          ORDER BY b.mountpoint",
    )
    .bind(QC_RECENT_S as f64)
    .fetch_all(&st.pool)
    .await?;
    let mut out = Vec::with_capacity(rows.len());
    for r in rows {
        let origin: String = r.get("origin");
        let state: String = r.get("state");
        let sats: Option<Value> = r.get("sats");
        let bands: Option<Value> = r.get("bands");
        let msgs: Option<Value> = r.get("msg_counts");
        let mut systems: Vec<String> = sats
            .as_ref()
            .and_then(|v| v.as_object())
            .map(|o| {
                o.iter()
                    .filter(|(_, n)| n.as_u64().unwrap_or(0) > 0)
                    .map(|(k, _)| system_name(k).to_string())
                    .collect()
            })
            .unwrap_or_default();
        systems.sort();
        let mut signals: Vec<String> = bands
            .as_ref()
            .and_then(|v| v.as_object())
            .map(|o| {
                o.values()
                    .filter_map(|b| b.as_array())
                    .flatten()
                    .filter_map(|s| s.as_str().map(str::to_string))
                    .collect()
            })
            .unwrap_or_default();
        signals.sort();
        signals.dedup();
        let mut messages: Vec<u16> = msgs
            .as_ref()
            .and_then(|v| v.as_object())
            .map(|o| o.keys().filter_map(|k| k.parse().ok()).collect())
            .unwrap_or_default();
        messages.sort_unstable();
        // Flux sans observations (SSR seul, éphémérides) : pas une base RTK pour un rover.
        let observational = |t: &u16| matches!(t, 1001..=1012 | 1071..=1137);
        let ssr_only = !messages.is_empty() && !messages.iter().any(observational);
        let near_eligible = !ssr_only
            && (origin == "proxy"
                || matches!(state.as_str(), "validation" | "active" | "degraded"));
        out.push(PublicBase {
            mountpoint: r.get("mountpoint"),
            network: if origin == "proxy" {
                r.get::<String, _>("network")
            } else {
                "local".into()
            },
            kind: if ssr_only {
                "corrections"
            } else if origin == "proxy" {
                "relay"
            } else {
                "real"
            },
            lat: r.get("lat"),
            lon: r.get("lon"),
            state,
            health: health_class(r.get("score")),
            age_s: r.get("age_s"),
            systems,
            signals,
            messages,
            reference_generation: r.get("reference_generation"),
            position_verdict: r.get("verdict"),
            near_eligible,
            signal_quality: match r.get::<Option<bool>, _>("igs_ok") {
                Some(true) => "good",
                Some(false) => "degraded",
                None => "unknown",
            },
            reference_frame: crate::ppp::frame_of(
                r.get::<Option<String>, _>("ref_frame").as_deref(),
            )
            .name(),
            reference_point: crate::ppp::ref_point_of(
                r.get::<Option<String>, _>("ref_point").as_deref(),
                r.get::<Option<String>, _>("announced_antenna").as_deref(),
            )
            .name(),
        });
    }
    Ok(out)
}

fn envelope(instance: &str, stale_after_s: u32) -> serde_json::Map<String, Value> {
    let mut m = serde_json::Map::new();
    m.insert("api_version".into(), json!(API_VERSION));
    m.insert("hub_instance_id".into(), json!(instance));
    m.insert("time_scale".into(), json!("UTC"));
    m.insert("observed_at_utc".into(), json!(utc(Horodate::now())));
    m.insert("stale_after_s".into(), json!(stale_after_s));
    m
}

// ---------------------------------------------------------------------------------------------
// R3 : carte des bases

#[derive(Deserialize)]
pub struct BasesQuery {
    /// `lon_min,lat_min,lon_max,lat_max`
    bbox: Option<String>,
    /// Reprise après ce point de montage (pagination).
    after: Option<String>,
}

pub fn parse_bbox(s: &str) -> Option<(f64, f64, f64, f64)> {
    let v: Vec<f64> = s
        .split(',')
        .map(|x| x.trim().parse::<f64>())
        .collect::<Result<_, _>>()
        .ok()?;
    let [a, b, c, d] = v.as_slice() else {
        return None;
    };
    let ok = (-180.0..=180.0).contains(a)
        && (-180.0..=180.0).contains(c)
        && (-90.0..=90.0).contains(b)
        && (-90.0..=90.0).contains(d)
        && a <= c
        && b <= d;
    ok.then_some((*a, *b, *c, *d))
}

pub async fn bases(State(st): State<AppState>, SQuery(q): SQuery<BasesQuery>) -> RResult {
    let bbox = match q.bbox.as_deref() {
        None => None,
        Some(s) => Some(parse_bbox(s).ok_or_else(|| {
            StationError::new(
                StatusCode::BAD_REQUEST,
                "invalid_query",
                "bbox : lon_min,lat_min,lon_max,lat_max attendus",
            )
        })?),
    };
    let instance = instance_id(&st).await?;
    let all = public_bases(&st).await?;
    let mut sel: Vec<&PublicBase> = all
        .iter()
        .filter(|b| {
            bbox.is_none_or(|(a, bb, c, d)| b.lon >= a && b.lon <= c && b.lat >= bb && b.lat <= d)
        })
        .filter(|b| q.after.as_deref().is_none_or(|a| b.mountpoint.as_str() > a))
        .collect();
    let next = (sel.len() > MAX_BASES).then(|| sel[MAX_BASES - 1].mountpoint.clone());
    sel.truncate(MAX_BASES);
    let mut m = envelope(&instance, 60);
    m.insert(
        "bases".into(),
        Value::Array(sel.iter().map(|b| b.json()).collect()),
    );
    m.insert("next".into(), json!(next));
    Ok(reply(Value::Object(m), 15))
}

pub async fn base_one(State(st): State<AppState>, Path(mp): Path<String>) -> RResult {
    let instance = instance_id(&st).await?;
    let all = public_bases(&st).await?;
    let b = all.iter().find(|b| b.mountpoint == mp).ok_or_else(|| {
        StationError::new(
            StatusCode::NOT_FOUND,
            "mountpoint_unknown",
            "base inconnue ou non publique",
        )
    })?;
    let mut m = envelope(&instance, 60);
    m.insert("base".into(), b.json());
    Ok(reply(Value::Object(m), 15))
}

// ---------------------------------------------------------------------------------------------
// R4 : base conseillée

#[derive(Deserialize)]
pub struct PointQuery {
    lat: f64,
    lon: f64,
}

fn check_point(lat: f64, lon: f64) -> Result<(), StationError> {
    if !lat.is_finite() || !lon.is_finite() || lat.abs() > 90.0 || lon.abs() > 180.0 {
        return Err(StationError::new(
            StatusCode::BAD_REQUEST,
            "invalid_query",
            "lat et lon en degrés décimaux attendus",
        ));
    }
    Ok(())
}

/// Couverture VBS au point : tuile servie la plus proche à moins d'un pas de grille.
async fn vbs_available(st: &AppState, lat: f64, lon: f64) -> Result<bool, StationError> {
    if !st.cfg.vbs.enabled {
        return Ok(false);
    }
    let tiles: Vec<(f64, f64, bool)> = sqlx::query_as(
        "SELECT clat, clon, served FROM vbs_coverage
          WHERE clat BETWEEN $1 - 1 AND $1 + 1 AND clon BETWEEN $2 - 1.5 AND $2 + 1.5",
    )
    .bind(lat)
    .bind(lon)
    .fetch_all(&st.pool)
    .await?;
    let step = st.cfg.vbs.coverage_step_km.max(1.0);
    Ok(tiles
        .iter()
        .map(|&(a, o, s)| (haversine_km(lat, lon, a, o), s))
        .filter(|(d, _)| *d <= step)
        .min_by(|a, b| a.0.total_cmp(&b.0))
        .is_some_and(|(_, s)| s))
}

/// Conseil pour un point, indépendant de la base de données (essais unitaires).
pub fn advise_point(
    bases: &[PublicBase],
    lat: f64,
    lon: f64,
    vbs: bool,
    vbs_mount: &str,
    max_km: f64,
) -> Value {
    let mut cands: Vec<(f64, &PublicBase)> = bases
        .iter()
        .filter(|b| b.near_eligible)
        .map(|b| (haversine_km(lat, lon, b.lat, b.lon), b))
        .collect();
    cands.sort_by(|a, b| a.0.total_cmp(&b.0));
    let r1 = |v: f64| (v * 10.0).round() / 10.0;
    let mut reasons: Vec<&str> = Vec::new();
    let mut warnings: Vec<&str> = Vec::new();
    let nearest = cands.first();
    let mut best = cands.iter().find(|(_, b)| b.healthy());
    // Qualité par signal : une base saine mais hors des seuils IGS (multitrajet, sauts) cède la
    // place à une base propre si elle n'allonge la ligne de base que de peu.
    let mut signal_skipped = false;
    if let Some((d0, b0)) = best {
        if b0.signal_quality == "degraded" {
            if let Some(c) = cands.iter().find(|(d, b)| {
                b.healthy() && b.signal_quality == "good" && *d - d0 <= CLEAN_SIGNAL_DETOUR_KM
            }) {
                best = Some(c);
                signal_skipped = true;
            }
        }
    }
    let recommended = match (nearest, best) {
        (Some((_, n)), Some((d, b))) if n.mountpoint == b.mountpoint => {
            reasons.push("nearest_healthy");
            json!({ "mountpoint": "NEAR", "resolves_to": b.mountpoint, "baseline_km": r1(*d), "kind": "near",
                    "reference_frame": b.reference_frame, "reference_point": b.reference_point })
        }
        (Some(_), Some((d, b))) => {
            // NEAR prendrait la plus proche, qui n'est pas saine (ou dont les signaux sont
            // dégradés) : on nomme la base.
            reasons.push(if signal_skipped {
                "nearest_signal_degraded_skipped"
            } else {
                "nearest_degraded_skipped"
            });
            json!({ "mountpoint": b.mountpoint, "resolves_to": b.mountpoint, "baseline_km": r1(*d), "kind": b.kind,
                    "reference_frame": b.reference_frame, "reference_point": b.reference_point })
        }
        _ => Value::Null,
    };
    if vbs {
        reasons.push("vbs_available");
    }
    match best {
        Some((d, _)) if *d > max_km => warnings.push("out_of_coverage"),
        Some((d, _)) if *d > LONG_BASELINE_KM => warnings.push("long_baseline"),
        None => warnings.push("out_of_coverage"),
        _ => {}
    }
    let mut alternatives: Vec<Value> = cands
        .iter()
        .take(5)
        .map(|(d, b)| {
            json!({ "mountpoint": b.mountpoint, "baseline_km": r1(*d), "kind": b.kind,
                    "health": b.health, "state": b.state, "fresh": b.fresh(),
                    "signal_quality": b.signal_quality, "usable": b.healthy(),
                    "reference_frame": b.reference_frame, "reference_point": b.reference_point })
        })
        .collect();
    if vbs {
        alternatives.push(json!({ "mountpoint": vbs_mount, "baseline_km": 0.0, "kind": "virtual", "available": true }));
    }
    json!({
        "recommended": recommended, "alternatives": alternatives,
        "reasons": reasons, "warnings": warnings,
    })
}

pub async fn advice_get(State(st): State<AppState>, SQuery(q): SQuery<PointQuery>) -> RResult {
    check_point(q.lat, q.lon)?;
    let instance = instance_id(&st).await?;
    let bases = public_bases(&st).await?;
    let vbs = vbs_available(&st, q.lat, q.lon).await?;
    let a = advise_point(
        &bases,
        q.lat,
        q.lon,
        vbs,
        &st.cfg.vbs.mountpoint,
        st.cfg.rover_max_distance_km,
    );
    let mut m = envelope(&instance, 120);
    if let Value::Object(o) = a {
        m.extend(o);
    }
    Ok(no_store(reply(Value::Object(m), 0)))
}

fn no_store(mut r: Response) -> Response {
    r.headers_mut()
        .insert("cache-control", HeaderValue::from_static("no-store"));
    r
}

/// Zone : polygone GeoJSON `{"type":"Polygon","coordinates":[[[lon,lat],…]]}`.
#[derive(Deserialize)]
pub struct ZoneBody {
    #[serde(default)]
    lat: Option<f64>,
    #[serde(default)]
    lon: Option<f64>,
    #[serde(default)]
    zone: Option<Value>,
}

/// Sommets (lat, lon) d'un polygone GeoJSON, contrôlés.
pub fn parse_polygon(v: &Value) -> Result<Vec<(f64, f64)>, &'static str> {
    if v["type"] != "Polygon" {
        return Err("zone : polygone GeoJSON attendu");
    }
    let ring = v["coordinates"][0]
        .as_array()
        .ok_or("zone : coordonnées absentes")?;
    let mut pts = Vec::new();
    for p in ring {
        let lon = p[0].as_f64().ok_or("zone : sommet invalide")?;
        let lat = p[1].as_f64().ok_or("zone : sommet invalide")?;
        if lat.abs() > 90.0 || lon.abs() > 180.0 {
            return Err("zone : sommet hors domaine");
        }
        pts.push((lat, lon));
    }
    if pts.len() > 1 && pts.first() == pts.last() {
        pts.pop();
    }
    if pts.len() < 3 {
        return Err("zone : au moins trois sommets");
    }
    if pts.len() > 200 {
        return Err("zone : au plus 200 sommets");
    }
    Ok(pts)
}

/// Aire approchée (km²) par projection équirectangulaire locale.
pub fn area_km2(pts: &[(f64, f64)]) -> f64 {
    let lat0 = pts.iter().map(|p| p.0).sum::<f64>() / pts.len() as f64;
    let kx = 111.32 * lat0.to_radians().cos();
    let ky = 110.57;
    let mut a = 0.0;
    for i in 0..pts.len() {
        let (y1, x1) = pts[i];
        let (y2, x2) = pts[(i + 1) % pts.len()];
        a += (x1 * kx) * (y2 * ky) - (x2 * kx) * (y1 * ky);
    }
    (a / 2.0).abs()
}

fn inside(pts: &[(f64, f64)], lat: f64, lon: f64) -> bool {
    let mut c = false;
    let n = pts.len();
    let mut j = n - 1;
    for i in 0..n {
        let (yi, xi) = pts[i];
        let (yj, xj) = pts[j];
        if (yi > lat) != (yj > lat) && lon < (xj - xi) * (lat - yi) / (yj - yi) + xi {
            c = !c;
        }
        j = i;
    }
    c
}

/// Points d'échantillonnage de la zone : sommets et grille intérieure (≈ 1 km, au plus ~2 500).
pub fn sample_zone(pts: &[(f64, f64)]) -> Vec<(f64, f64)> {
    let (mut la0, mut la1, mut lo0, mut lo1) = (90.0f64, -90.0f64, 180.0f64, -180.0f64);
    for &(a, o) in pts {
        la0 = la0.min(a);
        la1 = la1.max(a);
        lo0 = lo0.min(o);
        lo1 = lo1.max(o);
    }
    let step = ((la1 - la0).max(lo1 - lo0) / 50.0).max(0.009);
    let mut s: Vec<(f64, f64)> = pts.to_vec();
    let mut a = la0;
    while a <= la1 {
        let mut o = lo0;
        while o <= lo1 {
            if inside(pts, a, o) {
                s.push((a, o));
            }
            o += step;
        }
        a += step;
    }
    s
}

pub fn advise_zone(bases: &[PublicBase], pts: &[(f64, f64)]) -> Value {
    let healthy: Vec<&PublicBase> = bases
        .iter()
        .filter(|b| b.near_eligible && b.healthy())
        .collect();
    let mut used: Vec<String> = Vec::new();
    let mut worst = 0.0f64;
    for (lat, lon) in sample_zone(pts) {
        if let Some((d, b)) = healthy
            .iter()
            .map(|b| (haversine_km(lat, lon, b.lat, b.lon), b))
            .min_by(|a, b| a.0.total_cmp(&b.0))
        {
            worst = worst.max(d);
            if !used.contains(&b.mountpoint) {
                used.push(b.mountpoint.clone());
            }
        }
    }
    used.sort();
    json!({
        "max_baseline_km": if healthy.is_empty() { Value::Null } else { json!((worst * 10.0).round() / 10.0) },
        "bases_used": used,
    })
}

pub async fn advice_post(State(st): State<AppState>, body: axum::body::Bytes) -> RResult {
    let b: ZoneBody = serde_json::from_slice(&body).map_err(|_| {
        StationError::new(
            StatusCode::BAD_REQUEST,
            "invalid_body",
            "JSON attendu : {\"lat\",\"lon\"} ou {\"zone\": polygone GeoJSON}",
        )
    })?;
    let instance = instance_id(&st).await?;
    let bases = public_bases(&st).await?;
    let mut m = envelope(&instance, 120);
    match (b.lat, b.lon, b.zone) {
        (Some(lat), Some(lon), None) => {
            check_point(lat, lon)?;
            let vbs = vbs_available(&st, lat, lon).await?;
            if let Value::Object(o) = advise_point(
                &bases,
                lat,
                lon,
                vbs,
                &st.cfg.vbs.mountpoint,
                st.cfg.rover_max_distance_km,
            ) {
                m.extend(o);
            }
        }
        (None, None, Some(z)) => {
            let pts = parse_polygon(&z).map_err(|e| bad("invalid_zone", e))?;
            let area = area_km2(&pts);
            if area > 2500.0 {
                return Err(bad(
                    "zone_too_large",
                    format!("zone de {area:.0} km² (2 500 km² au plus)"),
                ));
            }
            let n = pts.len() as f64;
            let (clat, clon) = (
                pts.iter().map(|p| p.0).sum::<f64>() / n,
                pts.iter().map(|p| p.1).sum::<f64>() / n,
            );
            let vbs = vbs_available(&st, clat, clon).await?;
            let mut a = advise_point(
                &bases,
                clat,
                clon,
                vbs,
                &st.cfg.vbs.mountpoint,
                st.cfg.rover_max_distance_km,
            );
            let zone = advise_zone(&bases, &pts);
            if zone["bases_used"].as_array().is_some_and(|u| u.len() > 1) {
                if let Some(w) = a["warnings"].as_array_mut() {
                    w.push(json!("zone_split"));
                }
            }
            if zone["max_baseline_km"]
                .as_f64()
                .is_some_and(|d| d > LONG_BASELINE_KM)
            {
                if let Some(w) = a["warnings"].as_array_mut() {
                    if !w.iter().any(|x| x == "long_baseline") {
                        w.push(json!("long_baseline"));
                    }
                }
            }
            if let Value::Object(o) = a {
                m.extend(o);
            }
            m.insert("zone".into(), zone);
            m.insert("zone_area_km2".into(), json!(area.round()));
        }
        _ => {
            return Err(StationError::new(
                StatusCode::BAD_REQUEST,
                "invalid_body",
                "donner soit lat et lon, soit zone",
            ))
        }
    }
    Ok(no_store(reply(Value::Object(m), 0)))
}

/// Entrée « rover » de `GET /api/v1/meta` (document R1).
pub fn meta_entry(st: &AppState) -> Value {
    let mut features = vec![
        "bases",
        "advice",
        "websocket",
        "devices",
        "session",
        "events",
    ];
    if st.cfg.archive_days > 0 {
        features.push("rinex");
    }
    json!({
        "levels": ["public", "device"],
        "features": features,
        "ntrip": { "port": 2101, "near_mountpoint": "NEAR",
                   "vbs_mountpoint": if st.cfg.vbs.enabled { json!(st.cfg.vbs.mountpoint) } else { Value::Null } },
        "websocket": { "path": "/api/v1/rover/ntrip/{mountpoint}", "ticket": "/api/v1/rover/ws-ticket",
                       "subprotocol": "ntrip.v2.rtkc" },
        // R11 : quotas en vigueur (requêtes par minute).
        "quotas": { "per_address_per_min": super::rover_devices::PUBLIC_PER_MIN,
                    "per_device_per_min": super::rover_devices::DEVICE_PER_MIN },
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn base(
        mp: &str,
        lat: f64,
        lon: f64,
        state: &str,
        health: &'static str,
        age: f64,
    ) -> PublicBase {
        PublicBase {
            mountpoint: mp.into(),
            network: "local".into(),
            kind: "real",
            lat,
            lon,
            state: state.into(),
            health,
            age_s: Some(age),
            systems: vec![],
            signals: vec![],
            messages: vec![],
            reference_generation: 1,
            position_verdict: "stable".into(),
            near_eligible: true,
            signal_quality: "unknown",
            reference_frame: "ETRF2000",
            reference_point: "arp",
        }
    }

    #[test]
    fn signaux_degrades_cedent_a_une_base_propre_voisine() {
        let mut a = base("A", 45.00, 3.00, "active", "good", 1.0);
        a.signal_quality = "degraded";
        let mut b = base("B", 45.03, 3.00, "active", "good", 1.0); // ≈ 3,3 km plus loin
        b.signal_quality = "good";
        let mut c = base("C", 45.20, 3.00, "active", "good", 1.0); // ≈ 22 km plus loin
        c.signal_quality = "good";
        // B est propre et à moins de 5 km de détour : nommée à la place de NEAR.
        let adv = advise_point(&[a.clone(), b.clone()], 45.0, 3.0, false, "VBS", 50.0);
        assert_eq!(adv["recommended"]["mountpoint"], "B");
        assert_eq!(adv["reasons"][0], "nearest_signal_degraded_skipped");
        assert_eq!(adv["alternatives"][0]["signal_quality"], "degraded");
        // C seule est propre mais trop loin : A reste conseillée par NEAR.
        let adv = advise_point(&[a.clone(), c], 45.0, 3.0, false, "VBS", 50.0);
        assert_eq!(adv["recommended"]["mountpoint"], "NEAR");
        assert_eq!(adv["recommended"]["resolves_to"], "A");
        // Deux bases dégradées ou inconnues : la plus proche.
        b.signal_quality = "degraded";
        let adv = advise_point(&[a, b], 45.0, 3.0, false, "VBS", 50.0);
        assert_eq!(adv["recommended"]["resolves_to"], "A");
        assert_eq!(adv["reasons"][0], "nearest_healthy");
    }

    #[test]
    fn classes_de_sante() {
        assert_eq!(health_class(Some(95)), "good");
        assert_eq!(health_class(Some(60)), "fair");
        assert_eq!(health_class(Some(10)), "poor");
        assert_eq!(health_class(None), "unknown");
    }

    #[test]
    fn la_plus_proche_saine_passe_par_near() {
        let b = vec![
            base("A", 45.00, 3.00, "active", "good", 1.0),
            base("B", 45.30, 3.00, "active", "good", 1.0),
        ];
        let a = advise_point(&b, 45.01, 3.0, false, "VBS", 50.0);
        assert_eq!(a["recommended"]["mountpoint"], "NEAR");
        assert_eq!(a["recommended"]["resolves_to"], "A");
        assert_eq!(a["reasons"][0], "nearest_healthy");
        assert!(a["warnings"].as_array().unwrap().is_empty());
    }

    #[test]
    fn la_plus_proche_degradee_est_ecartee_et_la_base_nommee() {
        let b = vec![
            base("A", 45.00, 3.00, "degraded", "poor", 1.0),
            base("B", 45.10, 3.00, "active", "good", 1.0),
        ];
        let a = advise_point(&b, 45.0, 3.0, true, "VBS", 50.0);
        assert_eq!(a["recommended"]["mountpoint"], "B");
        assert_eq!(a["reasons"][0], "nearest_degraded_skipped");
        assert!(a["reasons"]
            .as_array()
            .unwrap()
            .contains(&json!("vbs_available")));
        let alt = a["alternatives"].as_array().unwrap();
        assert_eq!(alt[0]["mountpoint"], "A");
        assert_eq!(alt[0]["usable"], false);
        assert_eq!(alt.last().unwrap()["kind"], "virtual");
    }

    #[test]
    fn muette_ou_deplacee_n_est_pas_conseillee() {
        let mut moved = base("A", 45.0, 3.0, "active", "good", 1.0);
        moved.position_verdict = "moved".into();
        let silent = base("B", 45.0, 3.01, "active", "good", 600.0);
        let a = advise_point(&[moved, silent], 45.0, 3.0, false, "VBS", 50.0);
        assert!(a["recommended"].is_null());
        assert_eq!(a["warnings"][0], "out_of_coverage");
    }

    #[test]
    fn ligne_de_base_longue_et_hors_couverture() {
        let b = vec![base("A", 45.0, 3.0, "active", "good", 1.0)];
        let a = advise_point(&b, 45.25, 3.0, false, "VBS", 50.0); // ≈ 28 km
        assert_eq!(a["warnings"][0], "long_baseline");
        let a = advise_point(&b, 46.0, 3.0, false, "VBS", 50.0); // ≈ 111 km
        assert_eq!(a["warnings"][0], "out_of_coverage");
    }

    #[test]
    fn zone_polygone_aire_et_bases_utilisees() {
        let z = json!({"type":"Polygon","coordinates":[[[3.0,45.0],[3.2,45.0],[3.2,45.1],[3.0,45.1],[3.0,45.0]]]});
        let pts = parse_polygon(&z).unwrap();
        assert_eq!(pts.len(), 4);
        let a = area_km2(&pts);
        assert!((a - 175.0).abs() < 10.0, "{a}"); // ≈ 15,7 km × 11,1 km
        let b = vec![
            base("O", 45.05, 2.95, "active", "good", 1.0),
            base("E", 45.05, 3.25, "active", "good", 1.0),
        ];
        let r = advise_zone(&b, &pts);
        assert_eq!(r["bases_used"], json!(["E", "O"]));
        assert!(r["max_baseline_km"].as_f64().unwrap() < 15.0);
        assert!(parse_polygon(&json!({"type":"Point","coordinates":[3.0,45.0]})).is_err());
    }

    #[test]
    fn bbox() {
        assert_eq!(parse_bbox("2,44,4,46"), Some((2.0, 44.0, 4.0, 46.0)));
        assert!(parse_bbox("4,44,2,46").is_none());
        assert!(parse_bbox("2,44,4").is_none());
        assert!(parse_bbox("2,95,4,96").is_none());
    }
}
