//! Service de contrôle qualité temps réel : s'abonne aux bases surveillées (qc_enabled ou locales),
//! analyse leurs flux par fenêtres de 10 s, écrit les résultats et ouvre/résout les alertes.
//! Sondes VBS : s'abonne au mountpoint VBS depuis des positions fictives (GGA) et évalue le flux
//! reçu comme celui d'une base (`VBS:<sonde>` dans stream_qc).
//! Rovers de contrôle (`service_probes`) : se connecte comme un rover client, par cycles, et mesure
//! le service réellement rendu sur un point de montage (voir `service_probe`).
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use gnss_codec::geo::Ecef;
use gnss_codec::time::now_unix_ms;
use rtkc_hub::alerts::{self, Level};
use rtkc_hub::config::{self, Config};
use rtkc_hub::qc::{compare_bench, Analyzer, QcWindow};
use rtkc_hub::service_probe::{self, AlertAction, Hysteresis};
use rtkc_hub::sky::SkyAnalyzer;
use rtkc_hub::sync::Recover;
use rtkc_hub::{db, poller, streams};
use serde_json::json;
use sqlx::PgPool;
use std::collections::HashMap;
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::task::JoinHandle;

/// Fenêtre du suivi du ciel (skyplot, SNR, suite des messages) : une ligne `stream_sky` par minute.
const SKY_WINDOW_S: u64 = 60;
const WINDOW_S: u32 = 10;

/// Dernier état connu de chaque flux, pour la comparaison des bancs.
type Snapshots = Arc<Mutex<HashMap<String, QcWindow>>>;

/// Éphémérides communes à tous les suivis du ciel (recours des flux qui n'en envoient pas).
static SHARED_NAV: std::sync::OnceLock<rtkc_hub::sky::SharedNav> = std::sync::OnceLock::new();

/// Éphémérides des bases vers le flux `EPH` du réseau (ephstream) ; file bornée, une trame
/// perdue n'a pas d'importance (les bases les répètent).
static EPH_TX: std::sync::OnceLock<tokio::sync::mpsc::Sender<gnss_codec::Frame>> =
    std::sync::OnceLock::new();

/// Fenêtres du ciel de tous les flux, pour repérer deux mountpoints qui portent les mêmes
/// observations (même récepteur configuré pour deux mountpoints, ou ports série échangés après un
/// redémarrage USB).
static DUPLICATES: std::sync::OnceLock<Mutex<rtkc_hub::sky::DuplicateWatch>> =
    std::sync::OnceLock::new();

#[derive(sqlx::FromRow, Clone, PartialEq)]
struct Target {
    mountpoint: String,
    origin: String,
    ref_x: Option<f64>,
    ref_y: Option<f64>,
    ref_z: Option<f64>,
    bench: Option<String>,
}

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    config::init_tracing();
    let cfg = Arc::new(Config::from_env()?);
    let probe_settings = Arc::new(service_probe::Settings::from_env()?);
    let pool = db::connect(&cfg.database_url, 5).await?;
    rtkc_hub::reports::spawn_writer(pool.clone(), "gnss-qc");
    // Le back-office applique les migrations ; on attend qu'elles soient là.
    loop {
        if sqlx::query("SELECT 1 FROM stream_qc LIMIT 1")
            .execute(&pool)
            .await
            .is_ok()
        {
            break;
        }
        tracing::info!("en attente du schéma (back-office)…");
        tokio::time::sleep(Duration::from_secs(5)).await;
    }
    let snapshots: Snapshots = Arc::default();
    let mut tasks: HashMap<String, (Target, JoinHandle<()>)> = HashMap::new();

    // Flux d'éphémérides du réseau : publié sur le caster depuis les éphémérides de toutes les
    // bases suivies.
    {
        let (tx, rx) = tokio::sync::mpsc::channel(1024);
        let _ = EPH_TX.set(tx);
        tokio::spawn(eph_publisher(pool.clone(), cfg.clone(), rx));
    }
    let mut probe_tasks: HashMap<i64, (Probe, JoinHandle<()>)> = HashMap::new();
    let mut service_tasks: HashMap<i64, (ServiceProbe, JoinHandle<()>)> = HashMap::new();

    // Comparaison des bancs toutes les 30 s.
    {
        let pool = pool.clone();
        let snaps = snapshots.clone();
        tokio::spawn(async move {
            let mut tick = tokio::time::interval(Duration::from_secs(30));
            loop {
                tick.tick().await;
                if let Err(e) = benches(&pool, &snaps).await {
                    tracing::warn!("comparaison des bancs : {e:#}");
                }
            }
        });
    }

    // Archive RTCM des bases locales (post-traitement, contrat des rovers R9) : purge horaire.
    if cfg.archive_days > 0 {
        let dir = cfg.archive_dir.clone();
        let days = cfg.archive_days;
        tracing::info!(
            "archive RTCM des bases locales dans {} ({days} jours)",
            dir.display()
        );
        tokio::spawn(async move {
            let mut tick = tokio::time::interval(Duration::from_secs(3600));
            loop {
                tick.tick().await;
                let (d, n) = (dir.clone(), days);
                // Heures closes compressées (HH.rtcm3.gz), sauf HUB_ARCHIVE_GZIP=0.
                let gzip = std::env::var("HUB_ARCHIVE_GZIP").map_or(true, |v| v != "0");
                let (removed, (packed, saved)) = tokio::task::spawn_blocking(move || {
                    let now = horodate::Horodate::now();
                    let removed = rtkc_hub::archive::purge(&d, n, now);
                    let packed = if gzip {
                        rtkc_hub::archive::compress_closed(&d, now)
                    } else {
                        (0, 0)
                    };
                    (removed, packed)
                })
                .await
                .unwrap_or((0, (0, 0)));
                if removed > 0 {
                    tracing::info!("archive : {removed} jours purgés");
                }
                if packed > 0 {
                    tracing::info!(
                        "archive : {packed} heures compressées, {} Mo gagnés",
                        saved / 1_000_000
                    );
                }
            }
        });
    }

    let mut tick = tokio::time::interval(Duration::from_secs(30));
    loop {
        tick.tick().await;
        let wanted: Vec<Target> = match sqlx::query_as(
            "SELECT mountpoint, origin, ref_x, ref_y, ref_z, bench FROM bases
              WHERE state NOT IN ('archived', 'quarantine') AND (qc_enabled OR origin = 'local')",
        )
        .fetch_all(&pool)
        .await
        {
            Ok(v) => v,
            Err(e) => {
                tracing::warn!("liste des bases : {e}");
                continue;
            }
        };
        let wanted_map: HashMap<String, Target> = wanted
            .into_iter()
            .map(|t| (t.mountpoint.clone(), t))
            .collect();
        // Arrêt des suivis retirés ou modifiés.
        tasks.retain(|mp, (t, h)| {
            let keep = wanted_map.get(mp) == Some(t) && !h.is_finished();
            if !keep {
                h.abort();
            }
            keep
        });
        for (mp, t) in wanted_map {
            if tasks.contains_key(&mp) {
                continue;
            }
            tracing::info!("suivi QC de {mp} ({})", t.origin);
            let h = tokio::spawn(follow(
                pool.clone(),
                cfg.clone(),
                t.clone(),
                snapshots.clone(),
            ));
            tasks.insert(mp, (t, h));
        }
        snapshots.recover().retain(|mp, _| tasks.contains_key(mp));

        // Sondes VBS.
        if cfg.vbs.enabled {
            let probes: Vec<Probe> = sqlx::query_as(
                "SELECT id, name, lat, lon, alt FROM vbs_probes WHERE enabled ORDER BY id",
            )
            .fetch_all(&pool)
            .await
            .unwrap_or_default();
            let wanted: HashMap<i64, Probe> = probes.into_iter().map(|p| (p.id, p)).collect();
            probe_tasks.retain(|id, (p, h)| {
                let keep = wanted.get(id) == Some(p) && !h.is_finished();
                if !keep {
                    h.abort();
                }
                keep
            });
            for (id, p) in wanted {
                if probe_tasks.contains_key(&id) {
                    continue;
                }
                tracing::info!("sonde VBS {} ({:.4}, {:.4})", p.name, p.lat, p.lon);
                let h = tokio::spawn(follow_probe(pool.clone(), cfg.clone(), p.clone()));
                probe_tasks.insert(id, (p, h));
            }
        }

        // Rovers de contrôle. La table arrive avec la migration 0060 : tant qu'elle manque
        // (back-office plus ancien), on ne touche à rien.
        let service: Vec<ServiceProbe> = match sqlx::query_as(
            "SELECT id, name, mountpoint, lat, lon, alt, via_public, interval_s
               FROM service_probes WHERE enabled ORDER BY id",
        )
        .fetch_all(&pool)
        .await
        {
            Ok(v) => v,
            Err(e) => {
                tracing::debug!("liste des rovers de contrôle : {e}");
                continue;
            }
        };
        let wanted: HashMap<i64, ServiceProbe> = service.into_iter().map(|p| (p.id, p)).collect();
        // Un rover retiré, arrêté ou renommé ne laisse pas d'alerte ouverte derrière lui.
        let mut orphans: Vec<String> = Vec::new();
        service_tasks.retain(|id, (p, h)| {
            let keep = wanted.get(id) == Some(p) && !h.is_finished();
            if !keep {
                h.abort();
                if wanted.get(id).is_none_or(|w| w.name != p.name) {
                    orphans.push(p.name.clone());
                }
            }
            keep
        });
        for name in orphans {
            alerts::resolve(&pool, &service_probe::alert_key(&name)).await;
        }
        for (id, p) in wanted {
            if service_tasks.contains_key(&id) {
                continue;
            }
            tracing::info!(
                "rover de contrôle {} sur {} (toutes les {} s)",
                p.name,
                p.mountpoint,
                p.interval_s
            );
            let h = tokio::spawn(follow_service_probe(
                pool.clone(),
                cfg.clone(),
                probe_settings.clone(),
                p.clone(),
            ));
            service_tasks.insert(id, (p, h));
        }
    }
}

/// Rover de contrôle (`service_probes`) : réglages qui, modifiés, relancent sa tâche.
#[derive(sqlx::FromRow, Clone, PartialEq)]
struct ServiceProbe {
    id: i64,
    name: String,
    mountpoint: String,
    lat: Option<f64>,
    lon: Option<f64>,
    alt: Option<f64>,
    via_public: bool,
    interval_s: i32,
}

/// Fait tourner un rover de contrôle : un cycle de mesure par intervalle, indéfiniment.
async fn follow_service_probe(
    pool: PgPool,
    cfg: Arc<Config>,
    settings: Arc<service_probe::Settings>,
    p: ServiceProbe,
) {
    let key = service_probe::alert_key(&p.name);
    // Reprise : une alerte déjà ouverte (redémarrage, réglage modifié) attend ses cycles bons.
    let open: bool = sqlx::query_scalar(
        "SELECT EXISTS (SELECT 1 FROM alerts WHERE key = $1 AND resolved_at IS NULL)",
    )
    .bind(&key)
    .fetch_one(&pool)
    .await
    .unwrap_or(false);
    let mut hysteresis = Hysteresis::resumed(open);
    let mut last_state: Option<service_probe::State> = None;
    let interval = Duration::from_secs(p.interval_s.clamp(30, 3600) as u64);
    // Départs étalés : tous les rovers de contrôle ne frappent pas le caster à la même seconde.
    tokio::time::sleep(streams::jitter(Duration::from_secs(10))).await;
    loop {
        let started = tokio::time::Instant::now();
        let route = service_probe::route(&cfg, p.via_public, &settings);
        let gga = match (p.lat, p.lon) {
            (Some(lat), Some(lon)) => Some(service_probe::gga(
                lat,
                lon,
                p.alt.unwrap_or(100.0),
                horodate::Horodate::now(),
            )),
            _ => None,
        };
        let m =
            service_probe::measure(&route.endpoint, &p.mountpoint, gga.as_deref(), &settings).await;
        let verdict = service_probe::classify(&m, &settings);
        let action = hysteresis.observe(verdict.state, &settings);
        let message = service_probe::alert_message(
            verdict.state,
            &p.mountpoint,
            &verdict,
            &route,
            p.via_public,
        );
        let data = json!({ "probe": p.name, "mountpoint": p.mountpoint, "public_path": route.public,
                           "endpoint": route.label(), "reasons": verdict.reasons });
        match action {
            AlertAction::None => {}
            AlertAction::Raise(state) => {
                let level = if state == service_probe::State::Down {
                    Level::Critical
                } else {
                    Level::Warning
                };
                // Pas de base nommée : NEAR ou VBS n'en sont pas, et l'alerte concerne l'exploitant.
                alerts::raise(&pool, &key, level, "service", None, &message, Some(data)).await;
            }
            AlertAction::Escalate => {
                alerts::escalate(&pool, &key, Level::Critical, &message).await;
            }
            AlertAction::Resolve => {
                alerts::resolve(&pool, &key).await;
            }
        }
        if let Err(e) = rtkc_hub::service_probe_api::record(
            &pool,
            rtkc_hub::service_probe_api::ProbeRef {
                id: p.id,
                name: &p.name,
                mountpoint: &p.mountpoint,
            },
            &route,
            &m,
            &verdict,
            &hysteresis,
        )
        .await
        {
            tracing::warn!(
                "rover de contrôle {} : résultat non enregistré ({e:#})",
                p.name
            );
        }
        if last_state != Some(verdict.state) {
            tracing::info!(
                "rover de contrôle {} sur {} par {} : {}{}",
                p.name,
                p.mountpoint,
                route.label(),
                verdict.state.as_str(),
                if verdict.reasons.is_empty() {
                    String::new()
                } else {
                    format!(" ({})", verdict.reasons.join(" ; "))
                }
            );
        }
        last_state = Some(verdict.state);
        tokio::time::sleep_until(started + interval).await;
    }
}

#[derive(sqlx::FromRow, Clone, PartialEq)]
struct Probe {
    id: i64,
    name: String,
    lat: f64,
    lon: f64,
    alt: f64,
}

/// Suit une sonde VBS : abonnement au mountpoint VBS avec la GGA de la sonde toutes les 10 s.
async fn follow_probe(pool: PgPool, cfg: Arc<Config>, p: Probe) {
    let mp = format!("VBS:{}", p.name);
    let mut analyzer = Analyzer::new(&mp, None);
    let mut backoff = Duration::from_secs(2);
    let gga = || {
        let t = horodate::Horodate::now();
        gnss_codec::nmea::build_gga_full(&gnss_codec::nmea::GgaFields {
            lat: p.lat,
            lon: p.lon,
            alt_m: p.alt,
            utc_hms: (t.hour(), t.minute(), t.second() as f64),
            quality: 1,
            nsats: 12,
            hdop: 1.0,
            diff_age_s: None,
        })
    };
    loop {
        let ep = ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port).internal();
        match ntrip::Client::connect(&ep, &cfg.vbs.mountpoint, ntrip::Version::V2, Some(&gga()))
            .await
        {
            Ok(mut client) => {
                backoff = Duration::from_secs(2);
                if let Err(e) = run_probe(&pool, &cfg, &p, &mut analyzer, &mut client, &gga).await {
                    tracing::warn!("sonde {} : flux interrompu ({e})", p.name);
                }
            }
            Err(e) => {
                tracing::debug!("sonde {} : connexion impossible ({e})", p.name);
                let _ = sqlx::query("UPDATE vbs_probes SET served_kind = 'down', detail = $2, last_qc_at = now() WHERE id = $1")
                    .bind(p.id)
                    .bind(json!({"error": e.to_string()}))
                    .execute(&pool)
                    .await;
            }
        }
        tokio::time::sleep(rtkc_hub::streams::jitter(backoff)).await;
        backoff = (backoff * 2).min(Duration::from_secs(60));
    }
}

async fn run_probe(
    pool: &PgPool,
    cfg: &Config,
    p: &Probe,
    a: &mut Analyzer,
    client: &mut ntrip::Client,
    gga: &(dyn Fn() -> String + Sync),
) -> anyhow::Result<()> {
    let mut buf = vec![0u8; 16 * 1024];
    let mut window = tokio::time::interval(Duration::from_secs(WINDOW_S as u64));
    window.tick().await;
    let mut gga_tick = tokio::time::interval(Duration::from_secs(10));
    gga_tick.tick().await;
    let mut silent_windows = 0u32;
    loop {
        tokio::select! {
            r = client.read(&mut buf) => {
                let n = r?;
                if n == 0 {
                    anyhow::bail!("fin de flux");
                }
                a.push(&buf[..n], now_unix_ms());
            }
            _ = gga_tick.tick() => {
                client.send_gga(&gga()).await?;
            }
            _ = window.tick() => {
                let w = a.close_window(WINDOW_S, now_unix_ms());
                silent_windows = if w.frames == 0 { silent_windows + 1 } else { 0 };
                store_probe(pool, cfg, p, &w).await?;
                if silent_windows as i64 * WINDOW_S as i64 > cfg.silent_after_s {
                    anyhow::bail!("aucune donnée depuis {} s", silent_windows * WINDOW_S);
                }
            }
        }
    }
}

/// Écrit la fenêtre d'une sonde et qualifie ce qui est servi : la 1005 d'une base connue
/// (pass-through de vbsd, ou repli NEAR du caster), ou une position synthétique (la tuile).
async fn store_probe(pool: &PgPool, cfg: &Config, p: &Probe, w: &QcWindow) -> anyhow::Result<()> {
    let (px, py, pz) = w
        .position
        .map(|q| (Some(q.x), Some(q.y), Some(q.z)))
        .unwrap_or((None, None, None));
    sqlx::query(
        "INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max, msg_counts,
                                sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y, pos_z, pos_dev_m, score)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20)",
    )
    .bind(&w.mountpoint)
    .bind(w.window_s as i32)
    .bind(w.bytes as i64)
    .bind(w.frames as i32)
    .bind(w.crc_errors as i32)
    .bind(w.epochs as i32)
    .bind(w.latency_ms_avg)
    .bind(w.latency_ms_max)
    .bind(json!(w.msg_counts))
    .bind(json!(w.sats))
    .bind(json!(w.bands))
    .bind(w.has_1005)
    .bind(w.has_1033)
    .bind(w.has_1230)
    .bind(w.has_eph)
    .bind(px)
    .bind(py)
    .bind(pz)
    .bind(w.pos_dev_m)
    .bind(w.score as i32)
    .execute(pool)
    .await?;

    let (mut kind, mut served_by, mut station_id, mut plat, mut plon, mut pdist) =
        (None::<&str>, None::<String>, None::<i32>, None, None, None);
    if w.frames == 0 {
        kind = Some("down");
    } else if let Some(pos) = w.position {
        station_id = Some(pos.station_id as i32);
        let llh = gnss_codec::geo::ecef_to_llh(Ecef {
            x: pos.x,
            y: pos.y,
            z: pos.z,
        });
        plat = Some(llh.lat);
        plon = Some(llh.lon);
        pdist = Some(gnss_codec::geo::haversine_km(
            llh.lat, llh.lon, p.lat, p.lon,
        ));
        let bases: Vec<(String, f64, f64, f64)> = sqlx::query_as(
            "SELECT mountpoint, ref_x, ref_y, ref_z FROM bases WHERE ref_x IS NOT NULL AND state <> 'archived'",
        )
        .fetch_all(pool)
        .await?;
        match rtkc_hub::vbs::nearest_known_base(
            Ecef {
                x: pos.x,
                y: pos.y,
                z: pos.z,
            },
            &bases,
        ) {
            Some((mp, km)) if km < 0.05 => {
                // Une base physique : pass-through de vbsd ou repli NEAR ; le poller tranche
                // d'après vbs.active (served_kind est affiné dans l'API).
                kind = Some("passthrough");
                served_by = Some(mp);
            }
            _ => kind = Some("synthesised"),
        }
    }
    sqlx::query(
        "UPDATE vbs_probes SET served_kind = COALESCE($2, served_kind), served_by = CASE WHEN $2 = 'synthesised' THEN NULL ELSE COALESCE($3, served_by) END,
                station_id = COALESCE($4, station_id), pos_lat = COALESCE($5, pos_lat), pos_lon = COALESCE($6, pos_lon),
                pos_dist_km = COALESCE($7, pos_dist_km), score = $8, last_qc_at = now(),
                detail = $9
          WHERE id = $1",
    )
    .bind(p.id)
    .bind(kind)
    .bind(&served_by)
    .bind(station_id)
    .bind(plat)
    .bind(plon)
    .bind(pdist)
    .bind(w.score as i32)
    .bind(json!({"sats": w.sats, "bands": w.bands, "latency_ms": w.latency_ms_avg, "msg": w.msg_counts, "score": w.score_detail}))
    .execute(pool)
    .await?;
    alerts::set(
        pool,
        w.frames == 0,
        &format!("vbs:probe:silent:{}", p.name),
        Level::Warning,
        "vbs",
        None,
        &format!(
            "sonde VBS {} : aucune donnée reçue sur {}",
            p.name, cfg.vbs.mountpoint
        ),
        None,
    )
    .await;
    alerts::notify_event(
        pool,
        json!({ "type": "vbs_probe", "probe": p.name, "score": w.score, "kind": kind, "served_by": served_by,
                "station_id": station_id, "frames": w.frames }),
    )
    .await;
    Ok(())
}

/// Suit un mountpoint indéfiniment (reconnexion avec délai croissant).
async fn follow(pool: PgPool, cfg: Arc<Config>, t: Target, snaps: Snapshots) {
    let reference = match (t.ref_x, t.ref_y, t.ref_z) {
        (Some(x), Some(y), Some(z)) => Some(Ecef { x, y, z }),
        _ => None,
    };
    let mut analyzer = Analyzer::new(&t.mountpoint, reference);
    let mut sky = SkyAnalyzer::new(reference.map(|r| [r.x, r.y, r.z]))
        .with_shared_nav(SHARED_NAV.get_or_init(Default::default).clone());
    let mut backoff = Duration::from_secs(2);
    let mut down_since: Option<i64> = None;
    let mut archive = (cfg.archive_days > 0 && t.origin == "local")
        .then(|| rtkc_hub::archive::Archiver::new(&cfg.archive_dir, &t.mountpoint))
        .flatten();
    loop {
        let ep = match streams::endpoint_for(&pool, &cfg, &t.mountpoint).await {
            Ok(ep) => ep,
            Err(e) => {
                tracing::warn!("{} : {e}", t.mountpoint);
                tokio::time::sleep(Duration::from_secs(30)).await;
                continue;
            }
        };
        match ntrip::Client::connect(&ep, &t.mountpoint, ntrip::Version::V2, None).await {
            Ok(mut client) => {
                backoff = Duration::from_secs(2);
                if down_since.take().is_some() {
                    alerts::resolve(&pool, &format!("qc:unreachable:{}", t.mountpoint)).await;
                }
                if let Err(e) = run(
                    &pool,
                    &cfg,
                    &t,
                    &mut analyzer,
                    &mut sky,
                    &mut client,
                    &snaps,
                    &mut archive,
                )
                .await
                {
                    tracing::warn!("{} : flux interrompu ({e})", t.mountpoint);
                }
            }
            Err(e) => {
                tracing::debug!("{} : connexion impossible ({e})", t.mountpoint);
                let now = now_unix_ms();
                let since = *down_since.get_or_insert(now);
                if now - since > cfg.silent_after_s * 1000 {
                    alerts::raise(
                        &pool,
                        &format!("qc:unreachable:{}", t.mountpoint),
                        Level::Critical,
                        "qc",
                        Some(&t.mountpoint),
                        &format!("flux injoignable : {e}"),
                        Some(json!({ "host": ep.host, "port": ep.port })),
                    )
                    .await;
                }
            }
        }
        tokio::time::sleep(rtkc_hub::streams::jitter(backoff)).await;
        backoff = (backoff * 2).min(Duration::from_secs(60));
    }
}

/// Compare la fenêtre du ciel de `mp` à celles des autres flux ; alerte quand deux mountpoints
/// portent les mêmes C/N0 plusieurs minutes de suite.
async fn check_duplicate(
    pool: &PgPool,
    mp: &str,
    bench: Option<&str>,
    sats: &[rtkc_hub::sky::SatSnap],
) {
    use rtkc_hub::sky::DupVerdict;
    let verdict = DUPLICATES.get_or_init(Default::default).recover().observe(
        mp,
        now_unix_ms(),
        sats,
        (SKY_WINDOW_S as i64 * 1500).max(30_000),
        bench,
    );
    let key = format!("qc:duplicate:{mp}");
    match verdict {
        DupVerdict::Duplicate {
            other,
            common,
            equal,
        } => {
            alerts::raise(
                pool,
                &key,
                Level::Warning,
                "qc",
                Some(mp),
                &format!(
                    "observations identiques à {other} ({equal}/{common} C/N0 égaux) : même récepteur derrière deux mountpoints ? Vérifier le port série de chacun (de préférence /dev/serial/by-id)"
                ),
                Some(json!({ "other": other, "common": common, "equal": equal })),
            )
            .await;
        }
        DupVerdict::Cleared => {
            alerts::resolve(pool, &key).await;
        }
        DupVerdict::Distinct | DupVerdict::Pending => {}
    }
}

#[allow(clippy::too_many_arguments)]
async fn run(
    pool: &PgPool,
    cfg: &Config,
    t: &Target,
    a: &mut Analyzer,
    sky: &mut SkyAnalyzer,
    client: &mut ntrip::Client,
    snaps: &Snapshots,
    archive: &mut Option<rtkc_hub::archive::Archiver>,
) -> anyhow::Result<()> {
    let mut buf = vec![0u8; 16 * 1024];
    let mut window = tokio::time::interval(Duration::from_secs(WINDOW_S as u64));
    window.tick().await;
    let mut sky_tick = tokio::time::interval(Duration::from_secs(SKY_WINDOW_S));
    sky_tick.tick().await;
    let mut silent_windows = 0u32;
    let mut eph_framer = gnss_codec::Framer::new();
    loop {
        tokio::select! {
            r = client.read(&mut buf) => {
                let n = r?;
                if n == 0 {
                    anyhow::bail!("fin de flux");
                }
                let now = now_unix_ms();
                a.push(&buf[..n], now);
                sky.push(&buf[..n], now);
                if let Some(tx) = EPH_TX.get() {
                    eph_framer.push(&buf[..n]);
                    while let Some(f) = eph_framer.next_frame() {
                        if gnss_codec::eph::is_ephemeris(f.msg_type()) {
                            let _ = tx.try_send(f);
                        }
                    }
                }
                if let Some(ar) = archive.as_mut() {
                    ar.push(&buf[..n], horodate::Horodate::now());
                }
            }
            _ = sky_tick.tick() => {
                // Station : la 1005 du flux, sinon la référence.
                if let Some(p) = a.last_position.as_ref() {
                    sky.set_station(Some([p.x, p.y, p.z]));
                }
                let (sats, suite) = sky.close_window(now_unix_ms());
                if !sats.is_empty() {
                    check_duplicate(pool, &t.mountpoint, t.bench.as_deref(), &sats).await;
                }
                if !sats.is_empty() || suite.bursts > 0 {
                    let (sj, uj) = rtkc_hub::sky::to_json(&sats, &suite);
                    sqlx::query("INSERT INTO stream_sky (mountpoint, window_s, sats, suite) VALUES ($1, $2, $3, $4)")
                        .bind(&t.mountpoint)
                        .bind(SKY_WINDOW_S as i32)
                        .bind(sj)
                        .bind(uj)
                        .execute(pool)
                        .await?;
                }
            }
            _ = window.tick() => {
                let w = a.close_window(WINDOW_S, now_unix_ms());
                silent_windows = if w.frames == 0 { silent_windows + 1 } else { 0 };
                store(pool, cfg, t, &w).await?;
                snaps.recover().insert(t.mountpoint.clone(), w);
                // Un flux muet trop longtemps : on coupe pour se reconnecter.
                if silent_windows as i64 * WINDOW_S as i64 > cfg.silent_after_s {
                    anyhow::bail!("aucune donnée depuis {} s", silent_windows * WINDOW_S);
                }
            }
        }
    }
}

/// Réglage du flux d'éphémérides (`ssr_config`).
#[derive(sqlx::FromRow, Clone, PartialEq)]
struct EphConfig {
    eph_enabled: bool,
    eph_mountpoint: String,
    eph_password: Option<String>,
}

/// Publie sur le caster les éphémérides dédoublonnées de toutes les bases suivies.
async fn eph_publisher(
    pool: PgPool,
    cfg: Arc<Config>,
    mut rx: tokio::sync::mpsc::Receiver<gnss_codec::Frame>,
) {
    use rtkc_hub::ephstream::EphStore;
    let mut store = EphStore::new();
    let mut conf: Option<EphConfig> = None;
    let mut source: Option<ntrip::Source> = None;
    let mut next_connect_ms = 0i64;
    let mut backoff = Duration::from_secs(2);
    let mut tick = tokio::time::interval(Duration::from_secs(5));
    let mut conf_tick = tokio::time::interval(Duration::from_secs(60));
    let mut log_tick = tokio::time::interval(Duration::from_secs(600));
    loop {
        let mut pending: Vec<Vec<u8>> = Vec::new();
        tokio::select! {
            _ = conf_tick.tick() => {
                let c: Option<EphConfig> = sqlx::query_as(
                    "SELECT eph_enabled, eph_mountpoint, eph_password FROM ssr_config WHERE id = 1")
                    .fetch_optional(&pool).await.ok().flatten();
                if c != conf {
                    // Point de montage ou mot de passe changé : nouvelle connexion.
                    source = None;
                    next_connect_ms = 0;
                    conf = c;
                }
            }
            f = rx.recv() => {
                let Some(f) = f else { return };
                let now = now_unix_ms();
                if store.push(&f, now).is_some() {
                    pending = store.due(now);
                }
            }
            _ = tick.tick() => {
                pending = store.due(now_unix_ms());
            }
            _ = log_tick.tick() => {
                if !store.is_empty() {
                    tracing::info!(
                        "flux d'éphémérides : {} satellites {:?}, {} reçues, {} doublons, {} publiées",
                        store.len(), store.summary(), store.received, store.duplicates, store.published);
                }
            }
        }
        if pending.is_empty() {
            continue;
        }
        let Some(c) = conf.as_ref().filter(|c| c.eph_enabled) else {
            continue;
        };
        let Some(pw) = c.eph_password.as_ref() else {
            continue;
        };
        let now = now_unix_ms();
        if source.is_none() {
            if now < next_connect_ms {
                continue;
            }
            let ep = ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port)
                .with_auth("hub", pw.clone())
                .internal();
            match ntrip::Source::connect(&ep, &c.eph_mountpoint, ntrip::Version::V2).await {
                Ok(s) => {
                    tracing::info!("flux d'éphémérides {} relié au caster", c.eph_mountpoint);
                    source = Some(s);
                    backoff = Duration::from_secs(2);
                }
                Err(e) => {
                    tracing::warn!("flux d'éphémérides {} : {e}", c.eph_mountpoint);
                    next_connect_ms =
                        now + rtkc_hub::streams::jitter(backoff).as_millis() as i64;
                    backoff = (backoff * 2).min(Duration::from_secs(120));
                    continue;
                }
            }
        }
        let mut bytes = Vec::new();
        for raw in &pending {
            bytes.extend_from_slice(raw);
        }
        if let Some(s) = source.as_mut() {
            if let Err(e) = s.send(&bytes).await {
                tracing::warn!("flux d'éphémérides : envoi interrompu ({e})");
                source = None;
                next_connect_ms = now + 2_000;
            }
        }
    }
}

async fn store(pool: &PgPool, cfg: &Config, t: &Target, w: &QcWindow) -> anyhow::Result<()> {
    let (px, py, pz) = w
        .position
        .map(|p| (Some(p.x), Some(p.y), Some(p.z)))
        .unwrap_or((None, None, None));
    sqlx::query(
        "INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max, msg_counts,
                                sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y, pos_z, pos_dev_m, score,
                                health_detail, last_by_type)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21, $22)",
    )
    .bind(&w.mountpoint)
    .bind(w.window_s as i32)
    .bind(w.bytes as i64)
    .bind(w.frames as i32)
    .bind(w.crc_errors as i32)
    .bind(w.epochs as i32)
    .bind(w.latency_ms_avg)
    .bind(w.latency_ms_max)
    .bind(json!(w.msg_counts))
    .bind(json!(w.sats))
    .bind(json!(w.bands))
    .bind(w.has_1005)
    .bind(w.has_1033)
    .bind(w.has_1230)
    .bind(w.has_eph)
    .bind(px)
    .bind(py)
    .bind(pz)
    .bind(w.pos_dev_m)
    .bind(w.score as i32)
    .bind(json!(w.score_detail))
    .bind(json!(w.last_by_type))
    .execute(pool)
    .await?;
    sqlx::query(
        "UPDATE bases SET health_score = $2, health_detail = $3, last_qc_at = now(),
                last_seen_at = CASE WHEN $4 > 0 THEN now() ELSE last_seen_at END,
                receiver = CASE WHEN $5::jsonb IS NOT NULL THEN COALESCE(receiver, '{}'::jsonb) || $5::jsonb ELSE receiver END
          WHERE mountpoint = $1",
    )
    .bind(&w.mountpoint)
    .bind(w.score as i32)
    .bind(json!(w.score_detail))
    .bind(w.frames as i32)
    .bind(w.receiver.as_ref().map(|r| json!(r)))
    .execute(pool)
    .await?;
    if let Some(p) = w.position {
        poller::record_position(pool, &w.mountpoint, "rtcm1005", p.x, p.y, p.z).await?;
    }

    let mp = Some(t.mountpoint.as_str());
    let m = &t.mountpoint;
    let lat = w.latency_ms_avg.unwrap_or(0.0);
    alerts::set(
        pool,
        w.frames > 0 && lat > cfg.latency_warn_ms,
        &format!("qc:latency:{m}"),
        Level::Warning,
        "qc",
        mp,
        &format!(
            "latence moyenne {lat:.0} ms (> {:.0} ms)",
            cfg.latency_warn_ms
        ),
        None,
    )
    .await;
    let dev = w.pos_dev_m.unwrap_or(0.0);
    alerts::set(
        pool,
        dev > cfg.position_warn_m,
        &format!("qc:position:{m}"),
        Level::Warning,
        "qc",
        mp,
        &format!("position 1005 à {:.3} m de la référence", dev),
        None,
    )
    .await;
    let crc_ratio = if w.frames > 0 {
        w.crc_errors as f64 / w.frames as f64
    } else {
        0.0
    };
    alerts::set(
        pool,
        crc_ratio > 0.01,
        &format!("qc:crc:{m}"),
        Level::Warning,
        "qc",
        mp,
        &format!("{:.1} % de trames rejetées (CRC)", crc_ratio * 100.0),
        None,
    )
    .await;
    alerts::set(
        pool,
        w.frames > 0 && w.score < 50,
        &format!("qc:score:{m}"),
        Level::Warning,
        "qc",
        mp,
        &format!("score santé {}", w.score),
        Some(json!(w.score_detail)),
    )
    .await;
    alerts::notify_event(
        pool,
        json!({ "type": "qc", "mountpoint": m, "score": w.score, "latency_ms": w.latency_ms_avg,
        "sats": w.sats, "frames": w.frames }),
    )
    .await;
    Ok(())
}

/// Compare les membres de chaque banc (même antenne) et publie le résultat dans `settings`.
async fn benches(pool: &PgPool, snaps: &Snapshots) -> anyhow::Result<()> {
    let rows: Vec<(String, String)> = sqlx::query_as(
        "SELECT bench, mountpoint FROM bases WHERE bench IS NOT NULL ORDER BY bench, mountpoint",
    )
    .fetch_all(pool)
    .await?;
    let mut by_bench: HashMap<String, Vec<String>> = HashMap::new();
    for (b, m) in rows {
        by_bench.entry(b).or_default().push(m);
    }
    for (bench, mps) in by_bench {
        let members: Vec<_> = {
            let s = snaps.recover();
            mps.iter()
                .map(|m| match s.get(m) {
                    Some(w) => (
                        m.clone(),
                        Some(w.score),
                        w.sats.values().sum::<u32>(),
                        w.position,
                        w.receiver.as_ref().map(|r| r.receiver.clone()),
                    ),
                    None => (m.clone(), None, 0, None, None),
                })
                .collect()
        };
        let cmp = compare_bench(&members);
        // Même antenne : des ARP qui divergent de plus de 5 cm signalent une configuration incohérente.
        let spreads: Vec<f64> = cmp
            .iter()
            .filter_map(|c| Some((c.east_m?.powi(2) + c.north_m?.powi(2) + c.up_m?.powi(2)).sqrt()))
            .collect();
        // Écart à la moyenne du banc ; indéfini tant que moins de deux récepteurs ont une 1005.
        let max_dev: Option<f64> =
            (spreads.len() >= 2).then(|| spreads.iter().cloned().fold(0.0f64, f64::max));
        sqlx::query("INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now()) ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()")
            .bind(format!("bench:{bench}"))
            .bind(json!({ "at": horodate::Horodate::now(), "max_arp_spread_m": max_dev, "members": cmp }))
            .execute(pool)
            .await?;
        alerts::set(
            pool,
            max_dev.is_some_and(|d| d > 0.05),
            &format!("bench:spread:{bench}"),
            Level::Warning,
            "banc",
            None,
            &format!(
                "banc {bench} : positions 1005 écartées de {:.3} m pour une même antenne",
                max_dev.unwrap_or(0.0)
            ),
            None,
        )
        .await;
    }
    Ok(())
}
