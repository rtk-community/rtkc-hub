//! Exploitation : sessions, carte des rovers, statistiques, alertes, relais, inspection RTCM.

use crate::auth::{self, AuthUser, Role};
use crate::castercfg::valid_mountpoint;
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use crate::transform::Rules;
use axum::extract::{Path, Query, State};
use axum::http::header;
use axum::response::{IntoResponse, Response};
use axum::Json;
use gnss_codec::classify::{decode_full_json, family};
use gnss_codec::msm::decode_msm_header;
use gnss_codec::Framer;
use serde::Deserialize;
use serde_json::{json, Value};
use std::time::{Duration, Instant};

#[derive(Deserialize)]
pub struct SessionsQuery {
    active: Option<bool>,
    kind: Option<String>,
    mountpoint: Option<String>,
    limit: Option<i64>,
}

pub async fn sessions(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<SessionsQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    // Position arrondie à ~100 m, comme la carte et la liste des rovers (vie privée, R10) : cette
    // route la rendait à pleine précision, y compris aux comptes en lecture seule et aux comptes IA.
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t), '[]'::json) FROM (
           SELECT id, caster_id, kind, mountpoint, virtual_mountpoint, ip, port, user_agent, started_at, last_seen_at, ended_at,
                  received_bytes, sent_bytes, round(lat::numeric, 3) AS lat, round(lon::numeric, 3) AS lon, distance_km, rtt_us,
                  extract(epoch FROM (COALESCE(ended_at, now()) - started_at))::bigint AS duration_s
             FROM sessions
            WHERE ($1::bool IS NULL OR (ended_at IS NULL) = $1) AND ($2::text IS NULL OR kind = $2)
              AND ($3::text IS NULL OR mountpoint = $3 OR virtual_mountpoint = $3)
            ORDER BY started_at DESC LIMIT $4) t",
    )
    .bind(q.active)
    .bind(q.kind)
    .bind(q.mountpoint)
    .bind(q.limit.unwrap_or(500).clamp(1, 5000))
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn drop_session(
    State(st): State<AppState>,
    u: AuthUser,
    Path(caster_id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    // Les numéros de session du caster repartent de 1 à chaque redémarrage : on ne coupe qu'une
    // session encore ouverte d'après la dernière collecte.
    let open: Option<i64> =
        sqlx::query_scalar("SELECT id FROM sessions WHERE caster_id = $1 AND ended_at IS NULL")
            .bind(caster_id)
            .fetch_optional(&st.pool)
            .await?;
    if open.is_none() {
        return Err(ApiError::NotFound);
    }
    let r = st
        .mapi
        .drop_session(caster_id)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    Ok(Json(json!({ "caster_id": caster_id, "result": r })))
}

pub async fn rovers_map(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    // Positions des rovers connectés + bases (GeoJSON). Traces : 24 h, arrondies à ~100 m pour la vie privée.
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object('type', 'FeatureCollection', 'features', COALESCE((
           SELECT json_agg(f) FROM (
             SELECT json_build_object('type', 'Feature',
                      'geometry', json_build_object('type', 'Point', 'coordinates', json_build_array(round(lon::numeric, 3), round(lat::numeric, 3))),
                      'properties', json_build_object('kind', 'rover', 'mountpoint', COALESCE(virtual_mountpoint, mountpoint),
                                                      'distance_km', distance_km, 'since', started_at)) AS f
               FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND lat IS NOT NULL
             UNION ALL
             SELECT json_build_object('type', 'Feature',
                      'geometry', json_build_object('type', 'Point', 'coordinates', json_build_array(lon, lat)),
                      'properties', json_build_object('kind', 'base', 'mountpoint', mountpoint, 'origin', origin, 'state', state,
                                                      'score', health_score, 'bench', bench))
               FROM bases WHERE lat IS NOT NULL AND state <> 'archived' AND (origin <> 'proxy' OR qc_enabled)
           ) x), '[]'::json))",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct HoursQuery {
    hours: Option<i64>,
    days: Option<i64>,
}

pub async fn stats_network(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<HoursQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let hours = q.hours.unwrap_or(24).clamp(1, 24 * 90);
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object(
           'hours', $1,
           'traffic', COALESCE((SELECT json_agg(t ORDER BY t.hour) FROM (
               SELECT date_trunc('hour', minute) AS hour, sum(rx_bytes) AS rx_bytes, sum(tx_bytes) AS tx_bytes
                 FROM traffic WHERE minute > now() - make_interval(hours => $1) GROUP BY 1) t), '[]'::json),
           'sessions', COALESCE((SELECT json_agg(s ORDER BY s.hour) FROM (
               SELECT date_trunc('hour', started_at) AS hour, count(*) FILTER (WHERE kind = 'client') AS clients,
                      count(DISTINCT ip) FILTER (WHERE kind = 'client') AS distinct_ips
                 FROM sessions WHERE started_at > now() - make_interval(hours => $1) GROUP BY 1) s), '[]'::json),
           'top_mountpoints', COALESCE((SELECT json_agg(m) FROM (
               SELECT mountpoint, sum(tx_bytes) AS tx_bytes, max(clients_max) AS clients_max
                 FROM traffic WHERE minute > now() - make_interval(hours => $1)
                GROUP BY mountpoint ORDER BY sum(tx_bytes) DESC LIMIT 20) m), '[]'::json))",
    )
    .bind(hours as i32)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn stats_base(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<HoursQuery>,
) -> ApiResult<Json<Value>> {
    if u.role == Role::Owner {
        let owner: Option<Option<i64>> =
            sqlx::query_scalar("SELECT owner_id FROM bases WHERE mountpoint = $1")
                .bind(&mp)
                .fetch_optional(&st.pool)
                .await?;
        if owner.flatten() != Some(u.id) {
            return Err(ApiError::Forbidden);
        }
    }
    let days = q.days.unwrap_or(30).clamp(1, 365);
    let v: Value = sqlx::query_scalar(
        "SELECT json_build_object('mountpoint', $1::text, 'days', $2, 'daily', COALESCE((SELECT json_agg(d ORDER BY d.day) FROM (
            SELECT date_trunc('day', minute) AS day, sum(rx_bytes) AS rx_bytes, sum(tx_bytes) AS tx_bytes,
                   max(clients_max) AS clients_max, count(*) FILTER (WHERE rx_bytes > 0) AS minutes_with_data,
                   round(100.0 * count(*) FILTER (WHERE rx_bytes > 0) / 1440.0, 1) AS availability_pct
              FROM traffic WHERE mountpoint = $1 AND minute > now() - make_interval(days => $2) GROUP BY 1) d), '[]'::json),
           'sessions', (SELECT count(*) FROM sessions WHERE kind = 'client' AND (mountpoint = $1 OR virtual_mountpoint = $1)
                          AND started_at > now() - make_interval(days => $2)),
           'qc_avg', (SELECT round(avg(score)) FROM stream_qc WHERE mountpoint = $1 AND at > now() - make_interval(days => $2)))",
    )
    .bind(&mp)
    .bind(days as i32)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

/// Export CSV du trafic quotidien par mountpoint (données ouvertes, compatible ODbL côté Centipède).
pub async fn stats_export(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<HoursQuery>,
) -> ApiResult<Response> {
    u.require_staff()?;
    let days = q.days.unwrap_or(30).clamp(1, 365);
    let rows: Vec<(horodate::Horodate, String, i64, i64, i32)> = sqlx::query_as(
        "SELECT date_trunc('day', minute), mountpoint, sum(rx_bytes)::bigint, sum(tx_bytes)::bigint, max(clients_max)
           FROM traffic WHERE minute > now() - make_interval(days => $1) GROUP BY 1, 2 ORDER BY 1, 2",
    )
    .bind(days as i32)
    .fetch_all(&st.pool)
    .await?;
    let mut csv = String::from("jour,mountpoint,octets_recus,octets_envoyes,clients_max\n");
    for (d, m, rx, tx, c) in rows {
        csv.push_str(&format!(
            "{},{},{rx},{tx},{c}\n",
            d.format("%Y-%m-%d"),
            m.replace(',', " ")
        ));
    }
    Ok((
        [
            (header::CONTENT_TYPE, "text/csv; charset=utf-8"),
            (
                header::CONTENT_DISPOSITION,
                "attachment; filename=\"trafic.csv\"",
            ),
        ],
        csv,
    )
        .into_response())
}

#[derive(Deserialize)]
pub struct AlertsQuery {
    open: Option<bool>,
    mountpoint: Option<String>,
    limit: Option<i64>,
}

pub async fn alerts(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<AlertsQuery>,
) -> ApiResult<Json<Value>> {
    let owner_only = (u.role == Role::Owner).then_some(u.id);
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t), '[]'::json) FROM (
           SELECT id, key, level, source, mountpoint, message, data, opened_at, resolved_at, acked_at, acked_by
             FROM alerts WHERE ($1::bool IS NULL OR (resolved_at IS NULL) = $1) AND ($2::text IS NULL OR mountpoint = $2)
              AND ($4::bigint IS NULL OR mountpoint IN (SELECT mountpoint FROM bases WHERE owner_id = $4))
            ORDER BY opened_at DESC LIMIT $3) t",
    )
    .bind(q.open)
    .bind(q.mountpoint)
    .bind(q.limit.unwrap_or(200).clamp(1, 2000))
    .bind(owner_only)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

pub async fn ack_alert(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let n = sqlx::query(
        "UPDATE alerts SET acked_at = now(), acked_by = $2 WHERE id = $1 AND acked_at IS NULL",
    )
    .bind(id)
    .bind(&u.name)
    .execute(&st.pool)
    .await?
    .rows_affected();
    if n == 0 {
        // Inexistante ou déjà acquittée.
        let exists: Option<i64> = sqlx::query_scalar("SELECT id FROM alerts WHERE id = $1")
            .bind(id)
            .fetch_optional(&st.pool)
            .await?;
        if exists.is_none() {
            return Err(ApiError::NotFound);
        }
    }
    Ok(Json(json!({ "ok": n == 1 })))
}

pub async fn list_transforms(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.id), '[]'::json) FROM
           (SELECT id, name, source_mount, target_mount, rules, enabled, status, status_at, created_at FROM transform_rules) t",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(v))
}

#[derive(Deserialize)]
pub struct NewTransform {
    name: String,
    source_mount: String,
    target_mount: String,
    rules: Rules,
    enabled: Option<bool>,
}

pub async fn create_transform(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<NewTransform>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if !valid_mountpoint(&b.source_mount)
        || !valid_mountpoint(&b.target_mount)
        || b.source_mount == b.target_mount
    {
        return Err(ApiError::BadRequest(
            "mountpoints source/cible invalides".into(),
        ));
    }
    b.rules.validate().map_err(ApiError::BadRequest)?;
    let exists: Option<String> =
        sqlx::query_scalar("SELECT mountpoint FROM bases WHERE mountpoint = $1")
            .bind(&b.target_mount)
            .fetch_optional(&st.pool)
            .await?;
    if exists.is_some() {
        return Err(ApiError::Conflict(
            "le mountpoint cible est déjà une base".into(),
        ));
    }
    let id: i64 = sqlx::query_scalar(
        "INSERT INTO transform_rules (name, source_mount, target_mount, rules, enabled, target_password) VALUES ($1, $2, $3, $4, $5, $6) RETURNING id",
    )
    .bind(&b.name)
    .bind(&b.source_mount)
    .bind(&b.target_mount)
    .bind(serde_json::to_value(&b.rules).map_err(|e| ApiError::Internal(e.into()))?)
    .bind(b.enabled.unwrap_or(true))
    .bind(auth::random_token(20))
    .fetch_one(&st.pool)
    .await?;
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    Ok(Json(json!({ "id": id })))
}

#[derive(Deserialize)]
pub struct UpdateTransform {
    name: Option<String>,
    rules: Option<Rules>,
    enabled: Option<bool>,
}

pub async fn update_transform(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
    Body(b): Body<UpdateTransform>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if let Some(r) = &b.rules {
        r.validate().map_err(ApiError::BadRequest)?;
        sqlx::query("UPDATE transform_rules SET rules = $2 WHERE id = $1")
            .bind(id)
            .bind(serde_json::to_value(r).map_err(|e| ApiError::Internal(e.into()))?)
            .execute(&st.pool)
            .await?;
    }
    if let Some(n) = &b.name {
        sqlx::query("UPDATE transform_rules SET name = $2 WHERE id = $1")
            .bind(id)
            .bind(n)
            .execute(&st.pool)
            .await?;
    }
    if let Some(e) = b.enabled {
        sqlx::query("UPDATE transform_rules SET enabled = $2 WHERE id = $1")
            .bind(id)
            .bind(e)
            .execute(&st.pool)
            .await?;
    }
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    Ok(Json(json!({ "ok": true })))
}

pub async fn delete_transform(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<i64>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let n = sqlx::query("DELETE FROM transform_rules WHERE id = $1")
        .bind(id)
        .execute(&st.pool)
        .await?
        .rows_affected();
    if n == 0 {
        return Err(ApiError::NotFound);
    }
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    Ok(Json(json!({ "ok": true })))
}

#[derive(Deserialize)]
pub struct InspectQuery {
    seconds: Option<u64>,
    /// Inclure le décodage complet de chaque message (rtcm-rs).
    full: Option<bool>,
}

/// Écoute un mountpoint quelques secondes et décode ce qui passe (diagnostic).
pub async fn inspect(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
    Query(q): Query<InspectQuery>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    if !valid_mountpoint(&mp) {
        return Err(ApiError::BadRequest("mountpoint invalide".into()));
    }
    let seconds = q.seconds.unwrap_or(5).clamp(1, 15);
    let ep = crate::streams::endpoint_for(&st.pool, &st.cfg, &mp).await?;
    let mut client = ntrip::Client::connect(&ep, &mp, ntrip::Version::V2, None)
        .await
        .map_err(|e| ApiError::Caster(e.to_string()))?;
    let mut framer = Framer::new();
    let mut frames = Vec::new();
    let mut buf = vec![0u8; 8192];
    let start = Instant::now();
    let mut bytes = 0usize;
    while start.elapsed() < Duration::from_secs(seconds) && frames.len() < 300 {
        let left = Duration::from_secs(seconds).saturating_sub(start.elapsed());
        match tokio::time::timeout(left, client.read(&mut buf)).await {
            Ok(Ok(0)) | Err(_) => break,
            Ok(Ok(n)) => {
                bytes += n;
                framer.push(&buf[..n]);
                for f in framer.drain_frames() {
                    let t = f.msg_type();
                    let mut item = json!({ "type": t, "family": family(t), "len": f.len() });
                    if let Some(h) = decode_msm_header(f.payload()) {
                        item["msm"] = json!({ "constellation": h.constellation, "level": h.level, "satellites": h.satellites.len(),
                                              "bands": h.bands(), "cells": h.cells, "epoch": h.epoch });
                    }
                    if q.full.unwrap_or(false) || matches!(t, 1005 | 1006 | 1033 | 1230 | 4076) {
                        item["decoded"] = decode_full_json(&f.raw);
                    }
                    frames.push(item);
                }
            }
            Ok(Err(e)) => return Err(ApiError::Caster(e.to_string())),
        }
    }
    Ok(Json(
        json!({ "mountpoint": mp, "seconds": seconds, "bytes": bytes, "crc_errors": framer.crc_errors, "frames": frames }),
    ))
}

/// Analyse globale des flux RTCM du réseau, à partir du dernier instantané `stream_sky` de chaque
/// base (moins de 10 min) : C/N0 par tranche d'élévation et constellation, satellites par
/// constellation, suites de messages, cadences, signaux observés.
pub async fn stats_rtcm(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let rows: Vec<(String, Value, Value)> = sqlx::query_as(
        "SELECT DISTINCT ON (s.mountpoint) s.mountpoint, s.sats, s.suite FROM stream_sky s JOIN bases b USING (mountpoint)
          WHERE s.at > now() - interval '10 minutes' AND b.state <> 'archived' ORDER BY s.mountpoint, s.at DESC",
    )
    .fetch_all(&st.pool)
    .await?;
    use std::collections::BTreeMap;
    // C/N0 par constellation et tranche d'élévation de 10°, toutes bases, signal principal.
    let mut cnr_el: BTreeMap<String, Vec<(f64, u32)>> = BTreeMap::new(); // sys -> [sum, n] par tranche 0..9
    let mut sats_per_base: BTreeMap<String, Vec<u32>> = BTreeMap::new(); // sys -> n par base
    let mut signals: BTreeMap<String, u32> = BTreeMap::new(); // "G:1C" -> bases l'observant
    let mut patterns: BTreeMap<String, u32> = BTreeMap::new();
    let mut cadences: Vec<f64> = Vec::new();
    let mut types: BTreeMap<String, u32> = BTreeMap::new(); // type -> bases l'émettant
    let mut slips_total = 0u64;
    let mut cells_total = 0u64;
    for (_mp, sats, suite) in &rows {
        let mut per_sys: BTreeMap<String, u32> = BTreeMap::new();
        let mut base_sigs: std::collections::BTreeSet<String> = Default::default();
        for sat in sats.as_array().into_iter().flatten() {
            let sys = sat["sys"].as_str().unwrap_or("?").to_string();
            *per_sys.entry(sys.clone()).or_default() += 1;
            slips_total += sat["slips"].as_u64().unwrap_or(0);
            if let Some(obj) = sat["cnr"].as_object() {
                // Signal principal : la bande la plus basse (L1/E1, B1I « 2I »).
                let primary = obj.keys().min().cloned();
                for (sig, v) in obj {
                    base_sigs.insert(format!("{sys}:{sig}"));
                    cells_total += 1;
                    if primary.as_deref() == Some(sig.as_str()) {
                        if let (Some(el), Some(c)) = (sat["el"].as_f64(), v.as_f64()) {
                            if el >= 0.0 {
                                let bin = ((el / 10.0).floor() as usize).min(8);
                                let e = cnr_el
                                    .entry(sys.clone())
                                    .or_insert_with(|| vec![(0.0, 0); 9]);
                                e[bin].0 += c;
                                e[bin].1 += 1;
                            }
                        }
                    }
                }
            }
        }
        for (sys, n) in per_sys {
            sats_per_base.entry(sys).or_default().push(n);
        }
        for sg in base_sigs {
            *signals.entry(sg).or_default() += 1;
        }
        if let Some(p) = suite["pattern"].as_str().filter(|p| !p.is_empty()) {
            *patterns.entry(p.to_string()).or_default() += 1;
        }
        if let Some(c) = suite["cadence_s"].as_f64() {
            cadences.push(c);
        }
        if let Some(obj) = suite["types"].as_object() {
            for t in obj.keys() {
                *types.entry(t.clone()).or_default() += 1;
            }
        }
    }
    let cnr_by_el: BTreeMap<String, Vec<Option<f64>>> = cnr_el
        .into_iter()
        .map(|(sys, bins)| {
            (
                sys,
                bins.iter()
                    .map(|(s, n)| (*n > 0).then(|| (s / *n as f64 * 10.0).round() / 10.0))
                    .collect(),
            )
        })
        .collect();
    let sats_stats: BTreeMap<String, Value> = sats_per_base
        .into_iter()
        .map(|(sys, mut v)| {
            v.sort_unstable();
            let n = v.len();
            (sys, json!({ "bases": n, "mean": v.iter().sum::<u32>() as f64 / n as f64, "min": v[0], "median": v[n / 2], "max": v[n - 1] }))
        })
        .collect();
    let mut pat: Vec<(String, u32)> = patterns.into_iter().collect();
    pat.sort_by_key(|a| std::cmp::Reverse(a.1));
    let cadence_hist: BTreeMap<String, u32> = cadences.iter().fold(BTreeMap::new(), |mut m, c| {
        let k = if *c < 0.75 {
            "0.5 s"
        } else if *c < 1.5 {
            "1 s"
        } else if *c < 3.0 {
            "2 s"
        } else if *c < 7.0 {
            "5 s"
        } else {
            "10 s +"
        };
        *m.entry(k.to_string()).or_default() += 1;
        m
    });
    Ok(Json(json!({
        "bases": rows.len(),
        "cnr_by_elevation": cnr_by_el, "elevation_bins": ["0-10","10-20","20-30","30-40","40-50","50-60","60-70","70-80","80-90"],
        "sats_per_base": sats_stats,
        "signals": signals,
        "patterns": pat.iter().take(12).map(|(p, n)| json!({ "pattern": p, "bases": n })).collect::<Vec<_>>(),
        "cadence": cadence_hist,
        "types": types,
        "slips_per_1000_cells": if cells_total > 0 { slips_total as f64 * 1000.0 / cells_total as f64 } else { 0.0 },
    })))
}
