//! Événements des appareils de rover (contrat R7) : la base servie se dégrade, est mise en
//! quarantaine, revient, change de coordonnée de référence, est remplacée par NEAR, ou le rover
//! sort de la couverture. Mêmes règles de curseur que les événements des stations (document 11) :
//! séquence contiguë par appareil, lecture longue, `410 events_expired`, `409 cursor_ahead`.
//! Aucun événement ne contient la position du rover.

use super::rover::{public_bases, PublicBase};
use super::rover_devices::{gateway_device_of, Device};
use super::station::{instance_id, request_id, utc, SQuery, StationError, API_VERSION};
use crate::state::AppState;
use axum::extract::State;
use axum::http::{HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::{PgPool, Row};
use std::collections::HashMap;
use std::time::Duration;

pub const RETENTION_DAYS: i64 = 7;
const SILENT_DEGRADED_S: f64 = 10.0;

/// Ajoute un événement à la suite d'un appareil (séquence contiguë, dans une transaction).
#[allow(clippy::too_many_arguments)]
pub async fn emit(
    pool: &PgPool,
    device: &str,
    kind: &str,
    severity: &str,
    session_id: Option<i64>,
    mountpoint: Option<&str>,
    data: Value,
    message: &str,
) -> anyhow::Result<i64> {
    let mut tx = pool.begin().await?;
    let seq: i64 = sqlx::query_scalar(
        "UPDATE rover_devices SET event_seq = event_seq + 1 WHERE id = $1 RETURNING event_seq",
    )
    .bind(device)
    .fetch_one(&mut *tx)
    .await?;
    sqlx::query(
        "INSERT INTO rover_events (device_id, seq, type, severity, session_id, mountpoint, data, message)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8)",
    )
    .bind(device)
    .bind(seq)
    .bind(kind)
    .bind(severity)
    .bind(session_id)
    .bind(mountpoint)
    .bind(&data)
    .bind(message)
    .execute(&mut *tx)
    .await?;
    tx.commit().await?;
    Ok(seq)
}

/// État d'une base servie, ramené à ce qui déclenche un événement.
#[derive(Debug, Clone, PartialEq)]
pub struct Seen {
    pub served: Option<String>,
    pub degraded: bool,
    pub quarantined: bool,
    pub reference_generation: Option<i64>,
    pub out_of_coverage: bool,
}

pub fn seen_of(
    served: Option<&str>,
    base: Option<&PublicBase>,
    distance_km: Option<f64>,
    max_km: f64,
) -> Seen {
    let degraded = base.is_some_and(|b| {
        b.state == "degraded" || b.health == "poor" || b.age_s.is_none_or(|a| a > SILENT_DEGRADED_S)
    });
    Seen {
        served: served.map(str::to_string),
        degraded,
        quarantined: base.is_some_and(|b| b.state == "quarantine"),
        reference_generation: base.map(|b| b.reference_generation),
        out_of_coverage: distance_km.is_some_and(|d| d > max_km),
    }
}

/// Événements à émettre pour un passage de `old` à `new` (type, gravité, message, données).
pub fn transitions(
    old: Option<&Seen>,
    new: &Seen,
) -> Vec<(&'static str, &'static str, String, Value)> {
    let mut v = Vec::new();
    let mp = new.served.clone().unwrap_or_default();
    let Some(old) = old else {
        // Première observation de la session : on ne signale que ce qui est déjà anormal.
        if new.quarantined {
            v.push((
                "base_quarantined",
                "warning",
                format!("la base {mp} est en quarantaine"),
                json!({}),
            ));
        } else if new.degraded {
            v.push((
                "base_degraded",
                "warning",
                format!("la base {mp} est dégradée ou muette"),
                json!({}),
            ));
        }
        if new.out_of_coverage {
            v.push((
                "out_of_coverage",
                "warning",
                "ligne de base au-delà de la couverture".into(),
                json!({}),
            ));
        }
        return v;
    };
    if old.served.is_some() && new.served.is_some() && old.served != new.served {
        v.push((
            "base_switched",
            "info",
            format!("NEAR sert désormais {mp}"),
            json!({ "from": old.served, "to": new.served }),
        ));
    }
    let same_base = old.served == new.served;
    if !old.quarantined && new.quarantined {
        v.push((
            "base_quarantined",
            "warning",
            format!("la base {mp} est en quarantaine"),
            json!({}),
        ));
    } else if !old.degraded && new.degraded && !new.quarantined {
        v.push((
            "base_degraded",
            "warning",
            format!("la base {mp} est dégradée ou muette"),
            json!({}),
        ));
    } else if (old.degraded || old.quarantined) && !new.degraded && !new.quarantined && same_base {
        v.push((
            "base_restored",
            "info",
            format!("la base {mp} est revenue à la normale"),
            json!({}),
        ));
    }
    if same_base {
        if let (Some(a), Some(b)) = (old.reference_generation, new.reference_generation) {
            if b > a {
                v.push((
                    "reference_changed",
                    "warning",
                    format!("coordonnée de référence de {mp} mise à jour : les points relevés avant et après ne sont plus dans la même référence"),
                    json!({ "reference_generation": { "from": a, "to": b } }),
                ));
            }
        }
    }
    if !old.out_of_coverage && new.out_of_coverage {
        v.push((
            "out_of_coverage",
            "warning",
            "ligne de base au-delà de la couverture".into(),
            json!({}),
        ));
    }
    v
}

/// Un passage de surveillance : compare l'état des bases servies aux sessions des appareils.
pub async fn watch_once(st: &AppState) -> anyhow::Result<usize> {
    let rows = sqlx::query(
        "SELECT s.id, s.user_hash, s.mountpoint, s.virtual_mountpoint, s.distance_km, s.vbs_active,
                d.id AS device_id
           FROM sessions s LEFT JOIN rover_devices d ON d.ntrip_user_hash = s.user_hash AND d.revoked_at IS NULL
          WHERE s.ended_at IS NULL AND s.kind = 'client' AND s.user_hash IS NOT NULL",
    )
    .fetch_all(&st.pool)
    .await?;
    let mut sessions: Vec<(String, i64, Option<String>, Option<f64>)> = Vec::new();
    for r in &rows {
        let hash: String = r.get("user_hash");
        let device = r
            .get::<Option<String>, _>("device_id")
            .or_else(|| gateway_device_of(&hash));
        let Some(device) = device else { continue };
        let vbs: bool = r.get("vbs_active");
        let requested: Option<String> = r.get("mountpoint");
        let served = if vbs {
            requested
        } else {
            r.get::<Option<String>, _>("virtual_mountpoint")
                .or(requested)
        };
        sessions.push((device, r.get("id"), served, r.get("distance_km")));
    }
    // Sessions terminées : on oublie leur dernier état.
    sqlx::query(
        "DELETE FROM rover_watch w WHERE NOT EXISTS
           (SELECT 1 FROM sessions s WHERE s.id = w.session_id AND s.ended_at IS NULL)",
    )
    .execute(&st.pool)
    .await?;
    if sessions.is_empty() {
        return Ok(0);
    }
    let bases = public_bases(st)
        .await
        .map_err(|_| anyhow::anyhow!("bases"))?;
    let by_mp: HashMap<&str, &PublicBase> =
        bases.iter().map(|b| (b.mountpoint.as_str(), b)).collect();
    let mut emitted = 0;
    for (device, sid, served, dist) in sessions {
        let base = served.as_deref().and_then(|m| by_mp.get(m).copied());
        let new = seen_of(served.as_deref(), base, dist, st.cfg.rover_max_distance_km);
        let old = sqlx::query(
            "SELECT served, degraded, quarantined, reference_generation, out_of_coverage
               FROM rover_watch WHERE device_id = $1 AND session_id = $2",
        )
        .bind(&device)
        .bind(sid)
        .fetch_optional(&st.pool)
        .await?
        .map(|r| Seen {
            served: r.get("served"),
            degraded: r.get("degraded"),
            quarantined: r.get("quarantined"),
            reference_generation: r.get("reference_generation"),
            out_of_coverage: r.get("out_of_coverage"),
        });
        if old.as_ref() == Some(&new) {
            continue;
        }
        for (kind, sev, msg, data) in transitions(old.as_ref(), &new) {
            emit(
                &st.pool,
                &device,
                kind,
                sev,
                Some(sid),
                new.served.as_deref(),
                data,
                &msg,
            )
            .await?;
            emitted += 1;
        }
        sqlx::query(
            "INSERT INTO rover_watch (device_id, session_id, served, degraded, quarantined, reference_generation, out_of_coverage)
             VALUES ($1, $2, $3, $4, $5, $6, $7)
             ON CONFLICT (device_id, session_id) DO UPDATE SET served = EXCLUDED.served,
               degraded = EXCLUDED.degraded, quarantined = EXCLUDED.quarantined,
               reference_generation = EXCLUDED.reference_generation,
               out_of_coverage = EXCLUDED.out_of_coverage, updated_at = now()",
        )
        .bind(&device)
        .bind(sid)
        .bind(&new.served)
        .bind(new.degraded)
        .bind(new.quarantined)
        .bind(new.reference_generation)
        .bind(new.out_of_coverage)
        .execute(&st.pool)
        .await?;
    }
    Ok(emitted)
}

/// Surveillance toutes les 10 s, et purge des événements au-delà de 7 jours chaque heure.
pub fn spawn(st: AppState) {
    tokio::spawn(async move {
        // Travaux RINEX interrompus par un redémarrage : marqués en échec (à redemander).
        let _ = sqlx::query(
            "UPDATE rinex_jobs SET state = 'failed', error = 'interrompu par un redémarrage du hub', finished_at = now()
              WHERE state IN ('queued', 'running')",
        )
        .execute(&st.pool)
        .await;
        let mut tick = tokio::time::interval(Duration::from_secs(10));
        let mut n = 0u64;
        loop {
            tick.tick().await;
            if let Err(e) = watch_once(&st).await {
                tracing::warn!("événements des rovers : {e:#}");
            }
            n += 1;
            // Constats du flux (document 10) : comparés chaque minute, au rythme de l'analyse.
            if n % 6 == 3 {
                if let Err(e) = super::station::advice_watch(&st).await {
                    tracing::warn!("constats du flux des stations : {e:#}");
                }
            }
            if n % 360 == 1 {
                super::rover_rinex::purge_jobs(&st).await;
                super::rover_ppk::purge_jobs(&st).await;
                if let Err(e) = super::station::notify_expiring_tokens(&st).await {
                    tracing::warn!("avis d'échéance des jetons : {e:#}");
                }
                let _ = sqlx::query(
                    "DELETE FROM rover_events WHERE at < now() - make_interval(days => $1)",
                )
                .bind(RETENTION_DAYS as i32)
                .execute(&st.pool)
                .await;
            }
        }
    });
}

#[derive(Deserialize)]
pub struct EventsQuery {
    #[serde(default)]
    after: i64,
    #[serde(default = "default_wait")]
    wait_s: u64,
}

fn default_wait() -> u64 {
    30
}

fn reply(v: Value) -> Response {
    let mut r = (StatusCode::OK, v.to_string()).into_response();
    let h = r.headers_mut();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    h.insert("api-version", HeaderValue::from_static(API_VERSION));
    if let Ok(v) = HeaderValue::from_str(&request_id()) {
        h.insert("x-request-id", v);
    }
    r
}

/// Événements d'un appareil après `after` (200 au plus), dans la forme du contrat R7.
pub async fn load_events(
    pool: &sqlx::PgPool,
    device_id: &str,
    after: i64,
) -> Result<Vec<Value>, sqlx::Error> {
    let rows = sqlx::query(
        "SELECT seq, at, type, severity, session_id, mountpoint, data, message
           FROM rover_events WHERE device_id = $1 AND seq > $2 ORDER BY seq LIMIT 200",
    )
    .bind(device_id)
    .bind(after)
    .fetch_all(pool)
    .await?;
    Ok(rows
        .iter()
        .map(|r| {
            let mut e = json!({
                "seq": r.get::<i64, _>("seq"), "at_utc": utc(r.get::<Horodate, _>("at")),
                "type": r.get::<String, _>("type"), "severity": r.get::<String, _>("severity"),
                "session_id": r.get::<Option<i64>, _>("session_id").map(|s| format!("s-{s}")),
                "mountpoint": r.get::<Option<String>, _>("mountpoint"),
                "message": r.get::<String, _>("message"),
            });
            if let (Value::Object(o), Value::Object(extra)) = (&mut e, r.get::<Value, _>("data")) {
                o.extend(extra);
            }
            e
        })
        .collect())
}

pub async fn events(
    State(st): State<AppState>,
    d: Device,
    SQuery(q): SQuery<EventsQuery>,
) -> Result<Response, StationError> {
    d.require_scope("session:read")?;
    let instance = instance_id(&st).await?;
    let wait = Duration::from_secs(q.wait_s.min(60));
    let deadline = tokio::time::Instant::now() + wait;
    loop {
        let (last, oldest): (i64, Option<i64>) = sqlx::query_as(
            "SELECT d.event_seq, (SELECT min(seq) FROM rover_events e WHERE e.device_id = d.id)
               FROM rover_devices d WHERE d.id = $1",
        )
        .bind(&d.id)
        .fetch_one(&st.pool)
        .await?;
        let oldest = oldest.unwrap_or(last + 1);
        if q.after > last {
            return Err(StationError::new(
                StatusCode::CONFLICT,
                "cursor_ahead",
                "curseur au-delà du dernier événement : resynchroniser (vérifier hub_instance_id)",
            )
            .details(json!({ "oldest_available_seq": oldest, "last_seq": last,
                             "hub_instance_id": instance })));
        }
        if q.after + 1 < oldest && q.after < last {
            return Err(StationError::new(
                StatusCode::GONE,
                "events_expired",
                format!("événements purgés : reprendre à partir de {}", oldest - 1),
            )
            .details(json!({ "oldest_available_seq": oldest, "last_seq": last,
                             "hub_instance_id": instance })));
        }
        if last > q.after || tokio::time::Instant::now() >= deadline {
            let events = load_events(&st.pool, &d.id, q.after).await?;
            return Ok(reply(json!({
                "api_version": API_VERSION, "hub_instance_id": instance, "time_scale": "UTC",
                "observed_at_utc": utc(Horodate::now()), "stale_after_s": 120,
                "device_id": d.id, "oldest_available_seq": oldest, "last_seq": last,
                "retention_days": RETENTION_DAYS, "events": events,
            })));
        }
        tokio::time::sleep(Duration::from_secs(1)).await;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn s(served: &str, degraded: bool, gen: i64) -> Seen {
        Seen {
            served: Some(served.into()),
            degraded,
            quarantined: false,
            reference_generation: Some(gen),
            out_of_coverage: false,
        }
    }

    fn kinds(v: &[(&'static str, &'static str, String, Value)]) -> Vec<&'static str> {
        v.iter().map(|e| e.0).collect()
    }

    #[test]
    fn premiere_observation_silencieuse_si_tout_va_bien() {
        assert!(transitions(None, &s("A", false, 1)).is_empty());
        assert_eq!(
            kinds(&transitions(None, &s("A", true, 1))),
            vec!["base_degraded"]
        );
    }

    #[test]
    fn degradation_puis_retour() {
        assert_eq!(
            kinds(&transitions(Some(&s("A", false, 1)), &s("A", true, 1))),
            vec!["base_degraded"]
        );
        assert_eq!(
            kinds(&transitions(Some(&s("A", true, 1)), &s("A", false, 1))),
            vec!["base_restored"]
        );
    }

    #[test]
    fn bascule_near_et_nouvelle_reference() {
        assert_eq!(
            kinds(&transitions(Some(&s("A", false, 1)), &s("B", false, 7))),
            vec!["base_switched"]
        );
        assert_eq!(
            kinds(&transitions(Some(&s("A", false, 1)), &s("A", false, 2))),
            vec!["reference_changed"]
        );
    }

    #[test]
    fn quarantaine_et_couverture() {
        let mut q = s("A", true, 1);
        q.quarantined = true;
        q.out_of_coverage = true;
        assert_eq!(
            kinds(&transitions(Some(&s("A", false, 1)), &q)),
            vec!["base_quarantined", "out_of_coverage"]
        );
    }
}

// ---------------------------------------------------------------------------------------------
// R7 : message de l'opérateur aux rovers

#[derive(Deserialize)]
pub struct Zone {
    lat: f64,
    lon: f64,
    radius_km: f64,
}

#[derive(Deserialize)]
pub struct RoverMessage {
    message: String,
    severity: Option<String>,
    /// Bases servies visées : les appareils qu'elles servent en ce moment reçoivent le message.
    #[serde(default)]
    mountpoints: Vec<String>,
    /// Zone (centre, rayon) : ramenée aux bases publiques qu'elle contient. La position des rovers
    /// n'est jamais utilisée.
    zone: Option<Zone>,
    /// Tous les appareils non révoqués.
    #[serde(default)]
    all: bool,
}

/// `POST /api/v1/rover-messages` (opérateur) : `operator_message` aux appareils servis par des
/// bases données, par les bases d'une zone, ou à tous.
pub async fn operator_message(
    State(st): State<AppState>,
    u: crate::auth::AuthUser,
    crate::error::Body(b): crate::error::Body<RoverMessage>,
) -> crate::error::ApiResult<axum::Json<Value>> {
    use crate::error::ApiError;
    u.require(crate::auth::Role::Operator)?;
    let msg = b.message.trim();
    if msg.is_empty() || msg.chars().count() > 500 {
        return Err(ApiError::BadRequest("message de 1 à 500 caractères".into()));
    }
    let sev = b.severity.unwrap_or_else(|| "info".into());
    if !["info", "warning", "critical"].contains(&sev.as_str()) {
        return Err(ApiError::BadRequest(
            "gravité : info, warning ou critical".into(),
        ));
    }
    let scopes =
        usize::from(b.all) + usize::from(!b.mountpoints.is_empty()) + usize::from(b.zone.is_some());
    if scopes != 1 {
        return Err(ApiError::BadRequest(
            "une seule cible : all, mountpoints ou zone".into(),
        ));
    }
    let (scope, mps): (&str, Vec<String>) = if b.all {
        ("all", Vec::new())
    } else if let Some(z) = &b.zone {
        if !(-90.0..=90.0).contains(&z.lat)
            || !(-180.0..=180.0).contains(&z.lon)
            || !(0.0..=2000.0).contains(&z.radius_km)
        {
            return Err(ApiError::BadRequest(
                "zone : lat, lon et radius_km (≤ 2000) valides".into(),
            ));
        }
        let bases = public_bases(&st)
            .await
            .map_err(|_| ApiError::Internal(anyhow::anyhow!("bases publiques")))?;
        let mps = bases
            .iter()
            .filter(|p| gnss_codec::geo::haversine_km(p.lat, p.lon, z.lat, z.lon) <= z.radius_km)
            .map(|p| p.mountpoint.clone())
            .collect();
        ("zone", mps)
    } else {
        ("mountpoints", b.mountpoints.clone())
    };
    let devices: Vec<String> = if b.all {
        sqlx::query_scalar("SELECT id FROM rover_devices WHERE revoked_at IS NULL ORDER BY id")
            .fetch_all(&st.pool)
            .await?
    } else {
        sqlx::query_scalar(
            "SELECT DISTINCT w.device_id FROM rover_watch w
               JOIN rover_devices d ON d.id = w.device_id AND d.revoked_at IS NULL
              WHERE w.served = ANY($1) ORDER BY 1",
        )
        .bind(&mps)
        .fetch_all(&st.pool)
        .await?
    };
    for d in &devices {
        emit(
            &st.pool,
            d,
            "operator_message",
            &sev,
            None,
            None,
            json!({ "scope": scope }),
            msg,
        )
        .await
        .map_err(ApiError::Internal)?;
    }
    tracing::info!(user = %u.name, scope, devices = devices.len(), "message aux rovers");
    Ok(axum::Json(
        json!({ "sent_to": devices.len(), "scope": scope, "mountpoints": mps }),
    ))
}
