//! Boucles de fond du back-office : sessions et trafic (5 s), sourcetables et positions (60 s),
//! configuration du caster, notifications d'alertes, purge quotidienne.

use crate::alerts::{self, Level};
use crate::state::AppState;
use horodate::Horodate;
use serde_json::json;
use std::collections::HashMap;
use std::time::Duration;

#[derive(Default)]
struct PollMemory {
    /// Octets vus au tour précédent par session caster (reçus, envoyés).
    prev: HashMap<i64, (i64, i64)>,
    /// Suivi des rovers (GGA, classe, signalements) par session caster.
    rovers: crate::rover_watch::RoverWatch,
    failures: u32,
}

fn parse_start(s: &Option<String>) -> Horodate {
    s.as_deref()
        .and_then(|s| Horodate::parse_from_rfc3339(s).ok())
        .unwrap_or_else(Horodate::now)
}

/// Genre d'une session du caster tel que le hub l'enregistre.
///
/// Seuls les abonnements internes (QC, relais, inspection, rovers de contrôle) sont mis à part,
/// dans le genre `hub` ; une source poussée par le relais reste une source. Les tirages de vbsd
/// (ses bases) et ceux du caster vers vbsd (un amont par rover servi, nommé « lat/lon/alt?c=id »)
/// ont leur propre genre. Seul le genre `client` entre dans les statistiques des rovers et dans
/// leur suivi (`RoverWatch::observe`, qui écrit `gga_points`).
pub fn session_kind<'a>(
    kind: &'a str,
    user_agent: Option<&str>,
    mountpoint: Option<&str>,
) -> &'a str {
    let internal = user_agent.is_some_and(|u| u.starts_with("NTRIP RtkcHub-internal"));
    let vbsd_client = user_agent.is_some_and(|u| u.starts_with("NTRIP vbs-engine"));
    let vbs_upstream = kind == "source_fetcher" && mountpoint.is_some_and(|m| m.contains('/'));
    if internal && kind == "client" {
        "hub"
    } else if vbsd_client && kind == "client" {
        "vbsd"
    } else if vbs_upstream {
        "vbs_upstream"
    } else {
        kind
    }
}

/// Un tour de collecte des sessions.
async fn poll_sessions(st: &AppState, mem: &mut PollMemory) -> anyhow::Result<()> {
    let sessions = match st.mapi.net().await {
        Ok(s) => {
            if mem.failures >= 2 {
                alerts::resolve(&st.pool, "caster:down").await;
            }
            mem.failures = 0;
            s
        }
        Err(e) => {
            mem.failures += 1;
            if mem.failures == 2 {
                alerts::raise(
                    &st.pool,
                    "caster:down",
                    Level::Critical,
                    "caster",
                    None,
                    &format!("caster injoignable : {e}"),
                    None,
                )
                .await;
            }
            let _ = st.events.send(
                json!({"type": "live", "caster_up": false, "at": Horodate::now().to_rfc3339()})
                    .to_string(),
            );
            return Ok(());
        }
    };
    let now = Horodate::now();
    let now_ms = now.timestamp_millis();
    let minute = now.timestamp() - now.timestamp() % 60;
    let minute = Horodate::from_timestamp(minute, 0).unwrap_or(now);

    // Sessions ouvertes connues : on ferme celles qui ont disparu ou dont l'identifiant a été
    // réutilisé après un redémarrage du caster (date de début différente).
    let open: Vec<(i64, Horodate)> =
        sqlx::query_as("SELECT caster_id, started_at FROM sessions WHERE ended_at IS NULL")
            .fetch_all(&st.pool)
            .await?;
    let current: HashMap<i64, Horodate> = sessions
        .iter()
        .map(|s| (s.id, parse_start(&s.start)))
        .collect();
    let stale: Vec<i64> = open
        .iter()
        .filter(|(id, started)| match current.get(id) {
            None => true,
            Some(s) => (*s - *started).whole_seconds().abs() > 5,
        })
        .map(|(id, _)| *id)
        .collect();
    if !stale.is_empty() {
        // Fin de session : la dernière position est arrondie à 0,1° (vie privée, contrat R10).
        sqlx::query(
            "UPDATE sessions SET ended_at = last_seen_at,
                    lat = round(lat::numeric, 1)::float8, lon = round(lon::numeric, 1)::float8
              WHERE ended_at IS NULL AND caster_id = ANY($1)",
        )
        .bind(&stale)
        .execute(&st.pool)
        .await?;
        for id in &stale {
            mem.rovers.forget(*id);
            if !current.contains_key(id) {
                mem.prev.remove(id);
            }
        }
        sqlx::query(
            "UPDATE rover_flags f SET closed_at = now() FROM sessions s
              WHERE f.closed_at IS NULL AND f.session_id = s.id AND s.ended_at IS NOT NULL",
        )
        .execute(&st.pool)
        .await?;
    }

    let mut traffic: HashMap<String, (i64, i64, i32)> = HashMap::new();
    let (mut n_sources, mut n_clients, mut rx_total, mut tx_total) = (0, 0, 0i64, 0i64);
    let mut source_mounts: Vec<String> = Vec::new();
    let mut client_ips: Vec<&str> = Vec::new();

    for s in &sessions {
        // Les appels à l'API admin (dont les nôtres) ne sont pas des sessions d'usage.
        if s.kind == "adm" {
            continue;
        }
        let kind = session_kind(&s.kind, s.user_agent.as_deref(), s.mountpoint.as_deref());
        let vbs_active = s.vbs.as_ref().is_some_and(|v| v.active);
        let started = current[&s.id];
        let rtt = s.tcp_info.as_ref().and_then(|t| t.rtt);
        let (lat, lon) = s
            .position
            .map(|p| (Some(p.lat), Some(p.lon)))
            .unwrap_or((None, None));
        let sid: i64 = sqlx::query_scalar(
            "INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, ip, port, user_agent, started_at, last_seen_at,
                                   received_bytes, sent_bytes, lat, lon, distance_km, rtt_us, vbs_active, user_hash)
             VALUES ($1, $2, $3, $4, $5, $6, $7, $8, now(), $9, $10, $11, $12, $13, $14, $15, $16)
             ON CONFLICT (caster_id) WHERE ended_at IS NULL DO UPDATE SET
               last_seen_at = now(), mountpoint = EXCLUDED.mountpoint, virtual_mountpoint = EXCLUDED.virtual_mountpoint,
               received_bytes = EXCLUDED.received_bytes, sent_bytes = EXCLUDED.sent_bytes,
               lat = COALESCE(EXCLUDED.lat, sessions.lat), lon = COALESCE(EXCLUDED.lon, sessions.lon),
               distance_km = EXCLUDED.distance_km, rtt_us = EXCLUDED.rtt_us, vbs_active = EXCLUDED.vbs_active,
               user_hash = COALESCE(EXCLUDED.user_hash, sessions.user_hash)
             RETURNING id",
        )
        .bind(s.id)
        .bind(kind)
        .bind(&s.mountpoint)
        .bind(&s.virtual_mountpoint)
        .bind(&s.ip)
        .bind(s.port)
        .bind(&s.user_agent)
        .bind(started)
        .bind(s.received_bytes)
        .bind(s.sent_bytes)
        .bind(lat)
        .bind(lon)
        // Servi par le VBS : la « base » est le point du rover lui-même, la distance n'a pas de sens.
        .bind(if vbs_active { None } else { s.distance_km })
        .bind(rtt)
        .bind(vbs_active)
        .bind(
            s.user
                .as_deref()
                .filter(|u| s.kind == "client" && crate::api::rover_devices::is_hub_user(u))
                .map(crate::api::rover_devices::user_hash),
        )
        .fetch_one(&st.pool)
        .await?;

        // Deltas d'octets par session (jamais négatifs : un compteur ne recule pas).
        let (prx, ptx) = mem
            .prev
            .get(&s.id)
            .copied()
            .unwrap_or((s.received_bytes, s.sent_bytes));
        let drx = (s.received_bytes - prx).max(0);
        let dtx = (s.sent_bytes - ptx).max(0);
        mem.prev.insert(s.id, (s.received_bytes, s.sent_bytes));
        match kind {
            "source" | "source_fetcher" => {
                n_sources += 1;
                rx_total += drx;
                if let Some(m) = &s.mountpoint {
                    traffic.entry(m.clone()).or_default().0 += drx;
                    source_mounts.push(m.clone());
                }
            }
            "client" => {
                n_clients += 1;
                tx_total += dtx;
                // Trafic compté sur la base servie ; un rover servi par le VBS sur le mountpoint VBS.
                let served = if vbs_active {
                    s.mountpoint.clone()
                } else {
                    s.virtual_mountpoint
                        .clone()
                        .or_else(|| s.mountpoint.clone())
                };
                if let Some(m) = served {
                    let e = traffic.entry(m).or_default();
                    e.1 += dtx;
                    e.2 += 1;
                }
                if let Some(ip) = &s.ip {
                    client_ips.push(ip);
                }
                if let Err(e) = mem
                    .rovers
                    .observe(st, s, sid, started.timestamp_millis(), now_ms)
                    .await
                {
                    tracing::warn!("suivi du rover {} : {e:#}", s.id);
                }
            }
            "vbsd" => {
                tx_total += dtx;
                if let Some(m) = &s.mountpoint {
                    traffic.entry(m.clone()).or_default().1 += dtx;
                }
            }
            "vbs_upstream" => {
                rx_total += drx;
                if let Some(m) = &s.mountpoint {
                    // Un seul compteur pour tous les amonts vbsd.
                    let _ = m;
                    traffic
                        .entry(format!("{}:vbsd", st.cfg.vbs.mountpoint))
                        .or_default()
                        .0 += drx;
                }
            }
            _ => {}
        }
    }

    for (m, (rx, tx, clients)) in &traffic {
        sqlx::query(
            "INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max) VALUES ($1, $2, $3, $4, $5)
             ON CONFLICT (minute, mountpoint) DO UPDATE SET rx_bytes = traffic.rx_bytes + EXCLUDED.rx_bytes,
               tx_bytes = traffic.tx_bytes + EXCLUDED.tx_bytes, clients_max = GREATEST(traffic.clients_max, EXCLUDED.clients_max)",
        )
        .bind(minute)
        .bind(m)
        .bind(rx)
        .bind(tx)
        .bind(clients)
        .execute(&st.pool)
        .await?;
    }
    if let Err(e) = mem.rovers.per_ip(st, &client_ips, now_ms).await {
        tracing::warn!("règles par adresse : {e:#}");
    }
    if let Err(e) = crate::vbs::track_probes(&st.pool, &st.cfg, &sessions).await {
        tracing::warn!("sondes VBS : {e:#}");
    }

    if !source_mounts.is_empty() {
        // Verrous pris dans l'ordre des mountpoints, comme l'import de la sourcetable
        // (poll_tables), pour ne pas s'interbloquer avec lui sur un gros proxy (crtk.net : > 1 300 bases).
        source_mounts.sort();
        source_mounts.dedup();
        sqlx::query(
            "UPDATE bases SET last_seen_at = now() WHERE mountpoint IN
               (SELECT mountpoint FROM bases WHERE mountpoint = ANY($1) ORDER BY mountpoint FOR UPDATE)",
        )
        .bind(&source_mounts)
        .execute(&st.pool)
        .await?;
    }

    // Bases « VPN obligatoire » : une source arrivée hors du tunnel est coupée.
    if st.vpn.enabled {
        let required: Vec<String> =
            sqlx::query_scalar("SELECT mountpoint FROM bases WHERE vpn_required")
                .fetch_all(&st.pool)
                .await?;
        for s in sessions.iter().filter(|s| s.kind == "source") {
            let (Some(mp), Some(ip)) = (&s.mountpoint, &s.ip) else {
                continue;
            };
            if !required.contains(mp) {
                continue;
            }
            if st.vpn.contains(ip) {
                alerts::resolve(&st.pool, &format!("vpn:outside:{mp}")).await;
            } else {
                let _ = st.mapi.drop_session(s.id).await;
                alerts::raise(
                    &st.pool,
                    &format!("vpn:outside:{mp}"),
                    Level::Warning,
                    "vpn",
                    Some(mp),
                    &format!("source refusée hors tunnel depuis {ip}"),
                    None,
                )
                .await;
            }
        }
    }

    let _ = st.events.send(
        json!({
            "type": "live", "caster_up": true, "sources": n_sources, "clients": n_clients,
            "kbps_in": rx_total as f64 * 8.0 / 5.0 / 1000.0, "kbps_out": tx_total as f64 * 8.0 / 5.0 / 1000.0,
            "at": now.to_rfc3339(),
        })
        .to_string(),
    );
    Ok(())
}

/// Synchronise les bases vues par le proxy (sourcetables distantes) et les positions 1005 du caster.
async fn poll_tables(st: &AppState) -> anyhow::Result<()> {
    let tables = st.mapi.sourcetables().await?;
    let (mut mps, mut ids, mut countries, mut networks, mut lats, mut lons, mut strs) =
        (vec![], vec![], vec![], vec![], vec![], vec![], vec![]);
    // Mountpoints triés : l'UPSERT verrouille les lignes dans l'ordre d'entrée, le même que
    // celui de la mise à jour de last_seen_at (poll) ; sinon les deux s'interbloquent.
    let mut entries: Vec<(&String, &crate::mapi::SourcetableEntry)> = tables
        .iter()
        .filter(|t| t.host != "LOCAL")
        .flat_map(|t| t.mountpoints.iter())
        .collect();
    entries.sort_by(|a, b| a.0.cmp(b.0));
    entries.dedup_by(|a, b| a.0 == b.0);
    {
        for (mp, e) in entries {
            if e.r#virtual {
                continue;
            }
            let p = ntrip::parse_str_line(&e.str);
            mps.push(mp.clone());
            ids.push(p.as_ref().map(|p| p.identifier.clone()).unwrap_or_default());
            countries.push(p.as_ref().map(|p| p.country.clone()).unwrap_or_default());
            networks.push(p.as_ref().map(|p| p.network.clone()).unwrap_or_default());
            lats.push(e.lat);
            lons.push(e.lon);
            strs.push(e.str.clone());
        }
    }
    if !mps.is_empty() {
        sqlx::query(
            "INSERT INTO bases (mountpoint, origin, identifier, country, network, lat, lon, str_line)
             SELECT * FROM UNNEST($1::text[], array_fill('proxy'::text, ARRAY[cardinality($1::text[])]), $2::text[], $3::text[], $4::text[], $5::float8[], $6::float8[], $7::text[])
             ON CONFLICT (mountpoint) DO UPDATE SET identifier = EXCLUDED.identifier, country = EXCLUDED.country,
               network = EXCLUDED.network, lat = EXCLUDED.lat, lon = EXCLUDED.lon, str_line = EXCLUDED.str_line, updated_at = now()
             WHERE bases.origin = 'proxy'",
        )
        .bind(&mps)
        .bind(&ids)
        .bind(&countries)
        .bind(&networks)
        .bind(&lats)
        .bind(&lons)
        .bind(&strs)
        .execute(&st.pool)
        .await?;
    }

    // Positions 1005/1006 vues par le caster.
    let rtcm = st.mapi.rtcm().await?;
    for (mp, info) in rtcm {
        let Some(p) = info.pos else { continue };
        let (x, y, z) = (p.x as f64 * 1e-4, p.y as f64 * 1e-4, p.z as f64 * 1e-4);
        record_position(&st.pool, &mp, "rtcm1005", x, y, z).await?;
    }
    Ok(())
}

/// Enregistre une position de base si elle diffère de plus d'1 cm de la dernière de même source,
/// et l'adopte comme référence si la base n'en a pas.
pub async fn record_position(
    pool: &sqlx::PgPool,
    mp: &str,
    source: &str,
    x: f64,
    y: f64,
    z: f64,
) -> anyhow::Result<()> {
    let last: Option<(f64, f64, f64)> =
        sqlx::query_as("SELECT x, y, z FROM base_positions WHERE mountpoint = $1 AND source = $2 ORDER BY at DESC LIMIT 1")
            .bind(mp)
            .bind(source)
            .fetch_optional(pool)
            .await?;
    let moved = last
        .map(|(lx, ly, lz)| ((lx - x).powi(2) + (ly - y).powi(2) + (lz - z).powi(2)).sqrt() > 0.01)
        .unwrap_or(true);
    if moved {
        let llh = gnss_codec::geo::ecef_to_llh(gnss_codec::geo::Ecef { x, y, z });
        sqlx::query("INSERT INTO base_positions (mountpoint, source, x, y, z, lat, lon, h) VALUES ($1, $2, $3, $4, $5, $6, $7, $8)")
            .bind(mp)
            .bind(source)
            .bind(x)
            .bind(y)
            .bind(z)
            .bind(llh.lat)
            .bind(llh.lon)
            .bind(llh.h)
            .execute(pool)
            .await?;
        sqlx::query("UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = $5 WHERE mountpoint = $1 AND ref_x IS NULL")
            .bind(mp)
            .bind(x)
            .bind(y)
            .bind(z)
            .bind(source)
            .execute(pool)
            .await?;
    }
    Ok(())
}

/// Bases locales muettes (aucune session source depuis `silent_after_s`).
async fn check_local_silence(st: &AppState) -> anyhow::Result<()> {
    let rows: Vec<(String, bool)> = sqlx::query_as(
        "SELECT mountpoint, (last_seen_at IS NULL OR last_seen_at < now() - make_interval(secs => $1)) AS silent
           FROM bases WHERE origin = 'local' AND state IN ('active', 'degraded')",
    )
    .bind(st.cfg.silent_after_s as f64)
    .fetch_all(&st.pool)
    .await?;
    for (mp, silent) in rows {
        alerts::set(
            &st.pool,
            silent,
            &format!("base:silent:{mp}"),
            Level::Critical,
            "base",
            Some(&mp),
            "aucune source connectée",
            None,
        )
        .await;
    }
    Ok(())
}

/// Surveillance des services du hub eux-mêmes (QC, relais) : un service arrêté ne se signale pas seul.
async fn check_hub_services(st: &AppState) -> anyhow::Result<()> {
    let (monitored, last_qc): (i64, Option<f64>) = sqlx::query_as(
        "SELECT (SELECT count(*) FROM bases WHERE state NOT IN ('archived', 'quarantine') AND (qc_enabled OR origin = 'local')),
                (SELECT extract(epoch FROM now() - max(at))::float8 FROM stream_qc)",
    )
    .fetch_one(&st.pool)
    .await?;
    // Alerte seulement si un flux surveillé est vivant (vu < 2 min) et que le QC n'a rien écrit depuis 5 min.
    let alive: i64 = sqlx::query_scalar(
        "SELECT count(*) FROM bases WHERE (qc_enabled OR origin = 'local') AND last_seen_at > now() - interval '2 minutes'",
    )
    .fetch_one(&st.pool)
    .await?;
    let stalled = monitored > 0 && alive > 0 && last_qc.map(|s| s > 300.0).unwrap_or(true);
    alerts::set(
        &st.pool,
        stalled,
        "hub:qc_stalled",
        Level::Critical,
        "hub",
        None,
        "le service QC n'écrit plus de résultats depuis 5 min",
        None,
    )
    .await;

    let stale: Vec<String> = sqlx::query_scalar(
        "SELECT target_mount FROM transform_rules WHERE enabled AND (status_at IS NULL OR status_at < now() - interval '5 minutes')
           AND created_at < now() - interval '5 minutes'",
    )
    .fetch_all(&st.pool)
    .await?;
    alerts::set(
        &st.pool,
        !stale.is_empty(),
        "hub:transform_stalled",
        Level::Warning,
        "hub",
        None,
        &format!(
            "relais sans compte rendu depuis 5 min : {}",
            stale.join(", ")
        ),
        None,
    )
    .await;
    Ok(())
}

/// Lance toutes les boucles de fond.
pub fn spawn_all(st: AppState) {
    let s = st.clone();
    tokio::spawn(async move {
        let mut mem = PollMemory::default();
        let mut tick = tokio::time::interval(Duration::from_secs(5));
        loop {
            tick.tick().await;
            if let Err(e) = poll_sessions(&s, &mut mem).await {
                tracing::error!("collecte des sessions : {e:#}");
            }
        }
    });
    let s = st.clone();
    tokio::spawn(async move {
        let mut tick = tokio::time::interval(Duration::from_secs(60));
        loop {
            tick.tick().await;
            if let Err(e) = poll_tables(&s).await {
                tracing::warn!("synchronisation des sourcetables : {e:#}");
            }
            if let Err(e) = crate::castercfg::sync(&s.pool, &s.cfg, &s.mapi).await {
                tracing::warn!("configuration du caster : {e:#}");
            }
            if let Err(e) = check_local_silence(&s).await {
                tracing::warn!("surveillance des bases locales : {e:#}");
            }
            // Agent réseau d'abord : les modes communs retiennent les actions automatiques.
            let common = match crate::fleet::tick(&s.pool).await {
                Ok(c) => c,
                Err(e) => {
                    tracing::warn!("agent réseau : {e:#}");
                    crate::fleet::CommonMode::default()
                }
            };
            match crate::watch::run_once(&s.pool, s.cfg.silent_after_s as f64, &common).await {
                Ok(changes) if !changes.is_empty() => {
                    let _ = crate::castercfg::sync(&s.pool, &s.cfg, &s.mapi).await;
                    // Quarantaine : la source connectée est coupée, comme pour l'action manuelle.
                    if let Ok(sessions) = s.mapi.net().await {
                        for (mp, st) in &changes {
                            if st == "quarantine" {
                                for x in sessions.iter().filter(|x| {
                                    x.kind == "source"
                                        && x.mountpoint.as_deref() == Some(mp.as_str())
                                }) {
                                    let _ = s.mapi.drop_session(x.id).await;
                                }
                            }
                        }
                    }
                    s.vbs_refresh
                        .store(true, std::sync::atomic::Ordering::Relaxed);
                }
                Ok(_) => {}
                Err(e) => tracing::warn!("surveillance automatique : {e:#}"),
            }
            if let Err(e) = crate::api::receivers::check_stalled(&s.pool).await {
                tracing::warn!("ordres firmware sans suite : {e:#}");
            }
            if let Err(e) = check_hub_services(&s).await {
                tracing::warn!("surveillance des services du hub : {e:#}");
            }
        }
    });
    let s = st.clone();
    tokio::spawn(async move {
        let http = match reqwest::Client::builder()
            .timeout(Duration::from_secs(10))
            .build()
        {
            Ok(h) => h,
            Err(e) => {
                tracing::error!("client HTTP des notifications : {e} (alertes non envoyées)");
                return;
            }
        };
        let mut tick = tokio::time::interval(Duration::from_secs(10));
        loop {
            tick.tick().await;
            if let Err(e) = alerts::dispatch(&s.pool, &s.cfg, &http).await {
                tracing::warn!("notifications : {e:#}");
            }
        }
    });
    let s = st;
    tokio::spawn(async move {
        let mut tick = tokio::time::interval(Duration::from_secs(3600));
        loop {
            tick.tick().await;
            match crate::db::purge(&s.pool, s.cfg.retention_days).await {
                Ok(n) if n > 0 => tracing::info!("purge : {n} lignes supprimées"),
                Ok(_) => {}
                Err(e) => tracing::warn!("purge : {e:#}"),
            }
            // Vie privée des rovers (R10) : alerte si une donnée survit à sa rétention.
            match crate::db::privacy_check(&s.pool, s.cfg.retention_days).await {
                Ok(v) if v.is_empty() => {
                    crate::alerts::resolve(&s.pool, "privacy:rovers").await;
                }
                Ok(v) => {
                    crate::alerts::raise(
                        &s.pool,
                        "privacy:rovers",
                        crate::alerts::Level::Warning,
                        "vie privée",
                        None,
                        &format!(
                            "données de rovers au-delà de leur rétention : {}",
                            v.join(" ; ")
                        ),
                        None,
                    )
                    .await;
                }
                Err(e) => tracing::warn!("contrôle de vie privée : {e:#}"),
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::session_kind;

    #[test]
    fn genre_des_sessions_du_caster() {
        let internal = Some(ntrip::INTERNAL_USER_AGENT);
        // Abonnement interne du hub : hors rovers. Une source interne reste une source.
        assert_eq!(session_kind("client", internal, Some("NEAR")), "hub");
        assert_eq!(session_kind("source", internal, Some("EPH")), "source");
        assert_eq!(
            session_kind("client", Some("NTRIP vbs-engine/1"), Some("STN")),
            "vbsd"
        );
        assert_eq!(
            session_kind("source_fetcher", None, Some("45.1/4.2/200?c=7")),
            "vbs_upstream"
        );
        assert_eq!(
            session_kind("source_fetcher", None, Some("STN")),
            "source_fetcher"
        );
        // Un rover, avec ou sans agent : client.
        assert_eq!(
            session_kind("client", Some("NTRIP u-blox"), Some("NEAR")),
            "client"
        );
        assert_eq!(session_kind("client", None, None), "client");
    }
}
