//! Service de combinaison SSR : lit les sources configurées (`ssr_sources`), combine orbites,
//! horloges et biais (moteur `gnss-engine`, module `combine`) et publie le flux IGS SSR combiné
//! sur le caster local (mountpoint de `ssr_config`). Les états sont écrits dans
//! `ssr_source_state` et `ssr_state` pour l'API et l'interface.
//!
//! Chaque source est lue par un `Feeder` (tramage, éphémérides, corrections) ; les éphémérides
//! de toutes les sources (y compris celles de genre `eph`, typiquement le flux d'une base)
//! forment le magasin auquel les corrections sont rapportées.
//!
//! Le service écrit aussi la partie « réseau » de la configuration de Ginan (`HUB_GINAN_DIR`,
//! module `ginan`) quand Ginan est activé dans `ssr_config`.
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use gnss_codec::frame::msg_type;
use gnss_codec::ssr::encode_ssr_igs_split;
use gnss_codec::time::now_unix_ms;
use gnss_engine::combine::{combine, combine_biases, to_messages, CombineConfig, ProviderInput};
use gnss_engine::eph::NavStore;
use gnss_engine::sat::Sat;
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;
use rtkc_hub::alerts::{self, Level};
use rtkc_hub::config::{self, Config};
use rtkc_hub::db;
use rtkc_hub::ssr::{self, CombinedState, SourceStats, SsrConfig, SsrSource};
use rtkc_hub::sync::Recover;
use sqlx::PgPool;
use std::collections::{BTreeSet, HashMap};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::task::JoinHandle;

struct Shared {
    feeder: Mutex<Feeder>,
    stats: Mutex<SourceStats>,
    status: Mutex<String>,
}

type Sources = HashMap<i64, (SsrSource, Arc<Shared>, JoinHandle<()>)>;

/// Configuration de Ginan (mode réseau) : régénérée toutes les `HUB_GINAN_INTERVAL_S` secondes
/// (60 par défaut) dans `HUB_GINAN_DIR`, réécrite seulement quand elle change.
async fn ginan_task(pool: PgPool, cfg: Arc<Config>) {
    let env = |k: &str| {
        std::env::var(k)
            .ok()
            .map(|v| v.trim().to_string())
            .filter(|v| !v.is_empty())
    };
    let dir = env("HUB_GINAN_DIR").map(std::path::PathBuf::from);
    let caster = env("HUB_GINAN_CASTER")
        .unwrap_or_else(|| format!("{}:{}", cfg.caster_host, cfg.caster_port));
    let every = env("HUB_GINAN_INTERVAL_S")
        .and_then(|v| v.parse::<u64>().ok())
        .unwrap_or(60)
        .max(5);
    // ANTEX chargé au premier passage où Ginan est activé (PCO L1 des bases Centipède).
    let mut atx: Option<Option<gnss_engine::products::Antex>> = None;
    let mut last = String::new();
    loop {
        let on: bool = sqlx::query_scalar("SELECT ginan_enabled FROM ssr_config WHERE id = 1")
            .fetch_one(&pool)
            .await
            .unwrap_or(false);
        if on && atx.is_none() {
            atx = Some(rtkc_hub::ppp::load_antex());
        }
        let now_s = now_unix_ms() as f64 / 1000.0;
        let a = atx.as_ref().and_then(|a| a.as_ref());
        match rtkc_hub::ginan::sync(
            &pool,
            dir.as_deref(),
            &caster,
            a,
            now_s,
            cfg.ginan_managed,
        )
        .await
        {
            Ok(r) => {
                let line = format!(
                    "{} : {} station(s), {} écartée(s){}",
                    r.status,
                    r.stations.len(),
                    r.skipped.len(),
                    r.detail
                        .as_deref()
                        .map(|d| format!(" — {d}"))
                        .unwrap_or_default()
                );
                if r.written || line != last {
                    tracing::info!("Ginan : {line}");
                }
                last = line;
            }
            Err(e) => tracing::warn!("Ginan : {e:#}"),
        }
        tokio::time::sleep(Duration::from_secs(every)).await;
    }
}

/// Lit une source en continu.
async fn reader(pool: PgPool, cfg: Arc<Config>, src: SsrSource, shared: Arc<Shared>) {
    let mut backoff = Duration::from_secs(2);
    loop {
        // Compte réservé à une autre machine : jamais de connexion (une seconde session sur le
        // même compte coupe la première chez IGS/EUREF).
        if src.uses_reserved_account() {
            *shared.status.recover() = "reserved".into();
            ssr::set_source_status(
                &pool,
                src.id,
                "reserved",
                Some(
                    "compte réservé à une autre machine (SSR_RESERVED_ACCOUNTS) : aucune connexion",
                ),
            )
            .await;
            tokio::time::sleep(Duration::from_secs(60)).await;
            continue;
        }
        *shared.status.recover() = "connecting".into();
        ssr::set_source_status(&pool, src.id, "connecting", None).await;
        let ep = src.endpoint(&cfg);
        match ntrip::Client::connect(&ep, &src.mountpoint, ntrip::Version::V2, None).await {
            Ok(mut client) => {
                backoff = Duration::from_secs(2);
                *shared.status.recover() = "up".into();
                alerts::resolve(&pool, &format!("ssr:source:{}", src.name)).await;
                let mut buf = vec![0u8; 16 * 1024];
                // Tramage propre au comptage et au repère annoncé (1300/1302) : persistant, pour
                // ne pas perdre les trames à cheval sur deux lectures.
                let mut framer = gnss_codec::frame::Framer::new();
                // Nouvelle session : un paquet entamé sur l'ancienne ne doit pas être complété
                // par celle-ci (les corrections et éphémérides déjà connues sont gardées).
                shared.feeder.recover().reset_framing();
                let silent = Duration::from_secs(cfg.silent_after_s.max(30) as u64);
                loop {
                    let n = match tokio::time::timeout(silent, client.read(&mut buf)).await {
                        Ok(Ok(n)) if n > 0 => n,
                        Ok(Ok(_)) => {
                            tracing::warn!("source SSR {} : fin de flux", src.name);
                            break;
                        }
                        Ok(Err(e)) => {
                            tracing::warn!("source SSR {} : {e}", src.name);
                            break;
                        }
                        Err(_) => {
                            tracing::warn!(
                                "source SSR {} : muette depuis {} s",
                                src.name,
                                silent.as_secs()
                            );
                            *shared.status.recover() = "silent".into();
                            break;
                        }
                    };
                    let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
                    let crs = {
                        let mut f = shared.feeder.recover();
                        let before = f.stats;
                        // Comptage par type avant distribution (le Feeder ne garde pas le détail).
                        let mut counts: Vec<u16> = Vec::new();
                        let mut crs = None;
                        framer.push(&buf[..n]);
                        for fr in framer.drain_frames() {
                            let t = msg_type(fr.payload());
                            if t == gnss_codec::crs::MSG_SERVICE_CRS
                                || t == gnss_codec::crs::MSG_RTCM_CRS
                            {
                                crs = gnss_codec::crs::decode_crs(fr.payload()).or(crs);
                            }
                            counts.push(t);
                        }
                        let _ = f.push(&buf[..n], now);
                        let after = f.stats;
                        let mut s = shared.stats.recover();
                        s.bytes += n as u64;
                        s.frames += after.frames - before.frames;
                        s.messages +=
                            (after.ssr - before.ssr) + (after.ephemerides - before.ephemerides);
                        for c in counts {
                            *s.msg_counts.entry(c).or_default() += 1;
                        }
                        if after.ssr > before.ssr || after.ephemerides > before.ephemerides {
                            s.last_rx_ms = now_unix_ms();
                        }
                        crs
                    };
                    if let Some(c) = crs {
                        note_crs(&pool, &src, &shared, c).await;
                    }
                }
            }
            Err(e) => {
                tracing::debug!("source SSR {} : connexion impossible ({e})", src.name);
                *shared.status.recover() = "down".into();
                ssr::set_source_status(&pool, src.id, "down", Some(&e.to_string())).await;
                alerts::raise(
                    &pool,
                    &format!("ssr:source:{}", src.name),
                    Level::Warning,
                    "ssr",
                    None,
                    &format!("source SSR {} injoignable : {e}", src.name),
                    None,
                )
                .await;
            }
        }
        tokio::time::sleep(rtkc_hub::streams::jitter(backoff)).await;
        backoff = (backoff * 2).min(Duration::from_secs(60));
    }
}

/// Repère annoncé par une source (1300/1302) : retenu, et alerte s'il n'est pas celui que le hub
/// suppose pour les corrections SSR (IGS20 ≈ ITRF2020, voir `ppp::to_frame`).
async fn note_crs(
    pool: &PgPool,
    src: &SsrSource,
    shared: &Shared,
    c: gnss_codec::crs::AnnouncedCrs,
) {
    use gnss_codec::crs::{crs_family, CrsFamily};
    let check = match crs_family(&c.name) {
        CrsFamily::Itrf2020 => "ok",
        CrsFamily::Unknown => "inconnu",
        _ => "different",
    };
    let changed = {
        let mut s = shared.stats.recover();
        let changed = s.crs_announced.as_deref() != Some(c.name.as_str());
        s.crs_announced = Some(c.name.clone());
        s.crs_check = Some(check);
        changed
    };
    if !changed {
        return;
    }
    let key = format!("ssr:crs:{}", src.name);
    if check == "ok" {
        tracing::info!(
            "source SSR {} : repère annoncé {} (attendu)",
            src.name,
            c.name
        );
        alerts::resolve(pool, &key).await;
    } else {
        tracing::warn!(
            "source SSR {} : repère annoncé {} ({check})",
            src.name,
            c.name
        );
        alerts::raise(
            pool,
            &key,
            Level::Warning,
            "ssr",
            None,
            &format!(
                "source SSR {} : repère annoncé « {} », alors que le hub suppose IGS20 (ITRF2020) pour les corrections SSR",
                src.name, c.name
            ),
            None,
        )
        .await;
    }
}

/// Complète les statistiques d'une source depuis son magasin.
fn refresh_stats(shared: &Shared, now: Epoch) {
    let f = shared.feeder.recover();
    let mut s = shared.stats.recover();
    s.n_sats = f.ssr.sats.len();
    s.n_orbit = f.ssr.sats.values().filter(|x| x.orbit.is_some()).count();
    s.n_clock = f.ssr.sats.values().filter(|x| x.clock.is_some()).count();
    s.n_code_bias = f
        .ssr
        .sats
        .values()
        .filter(|x| !x.code_bias.is_empty())
        .count();
    s.n_phase_bias = f
        .ssr
        .sats
        .values()
        .filter(|x| !x.phase_bias.is_empty())
        .count();
    s.n_eph = f.nav.len();
    s.provider_id = f.ssr.provider_id;
    s.stale_rejected = f.ssr.stale_rejected;
    s.older_ignored = f.ssr.older_ignored;
    s.solution_id = f.ssr.solution_id;
    let ages = |pick: &dyn Fn(&gnss_engine::ssr::SsrSat) -> Option<Epoch>| -> Option<f64> {
        f.ssr
            .sats
            .values()
            .filter_map(pick)
            .map(|e| now.diff(e))
            .fold(None, |m: Option<f64>, a| Some(m.map_or(a, |m| m.min(a))))
    };
    s.age_orbit_s = ages(&|x| x.orbit.as_ref().map(|o| o.epoch));
    s.age_clock_s = ages(&|x| x.clock.as_ref().map(|c| c.epoch));
}

/// Éphémérides de toutes les sources réunies.
fn merged_nav(sources: &Sources) -> NavStore {
    let mut nav = NavStore::new();
    for (_, shared, _) in sources.values() {
        let f = shared.feeder.recover();
        for sat in f.nav.sats() {
            for e in f.nav.all(sat) {
                nav.insert(e.clone());
            }
        }
    }
    nav
}

struct Publisher {
    conn: Option<ntrip::Source>,
    mountpoint: String,
    password: String,
    sent_msgs: u64,
    sent_bytes: u64,
}

impl Publisher {
    async fn send(&mut self, cfg: &Config, bytes: &[u8]) -> anyhow::Result<()> {
        let mut conn = match self.conn.take() {
            Some(c) => c,
            None => {
                let ep = ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port)
                    .with_auth("hub", self.password.clone())
                    .internal();
                ntrip::Source::connect(&ep, &self.mountpoint, ntrip::Version::V2).await?
            }
        };
        // Connexion gardée seulement si l'envoi réussit : la suivante se reconnecte.
        conn.send(bytes).await?;
        self.conn = Some(conn);
        self.sent_bytes += bytes.len() as u64;
        Ok(())
    }
}

/// Un cycle de combinaison et de publication.
#[allow(clippy::too_many_arguments)]
async fn combine_once(
    pool: &PgPool,
    cfg: &Config,
    sc: &SsrConfig,
    sources: &Sources,
    publisher: &mut Publisher,
    iod: &mut (u8, BTreeSet<Sat>),
    last_active: &mut Vec<i64>,
) -> anyhow::Result<()> {
    let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
    // Bascule : par groupe, la source la plus prioritaire qui reçoit (données < 30 s) ; une
    // source qui ne reçoit plus cède la place, et la reprend quand elle revient.
    let now_ms = now_unix_ms();
    let mut by_group: HashMap<String, Vec<&SsrSource>> = HashMap::new();
    for (s, shared, _) in sources.values() {
        if s.kind != "ssr" {
            continue;
        }
        let fresh = {
            let st = shared.stats.recover();
            st.last_rx_ms > 0 && now_ms - st.last_rx_ms < 30_000 && st.n_sats > 0
        };
        if fresh {
            by_group.entry(s.group()).or_default().push(s);
        }
    }
    let mut ordered: Vec<&SsrSource> = by_group
        .into_values()
        .filter_map(|mut v| {
            v.sort_by_key(|s| (s.priority, s.id));
            v.into_iter().next()
        })
        .collect();
    ordered.sort_by_key(|s| s.id);
    let active_ids: Vec<i64> = ordered.iter().map(|s| s.id).collect();
    if *last_active != active_ids {
        let names: Vec<&str> = ordered.iter().map(|s| s.name.as_str()).collect();
        tracing::info!("sources SSR combinées : {}", names.join(", "));
        for (s, _, _) in sources.values() {
            if s.kind == "ssr" && !active_ids.contains(&s.id) && last_active.contains(&s.id) {
                alerts::raise(
                    pool,
                    &format!("ssr:failover:{}", s.group()),
                    Level::Warning,
                    "ssr",
                    None,
                    &format!(
                        "source SSR {} hors service : bascule dans le groupe {}",
                        s.name,
                        s.group()
                    ),
                    None,
                )
                .await;
            }
        }
        for s in &ordered {
            if !last_active.contains(&s.id) {
                alerts::resolve(pool, &format!("ssr:failover:{}", s.group())).await;
            }
        }
        *last_active = active_ids.clone();
    }
    ssr::set_active(pool, &active_ids).await;
    let ccfg: CombineConfig =
        sc.combine_config(&ordered.iter().map(|s| (*s).clone()).collect::<Vec<_>>());
    let nav = merged_nav(sources);
    if ordered.is_empty() {
        ssr::set_state(pool, "waiting", Some("aucune source SSR active"), None).await;
        return Ok(());
    }
    if nav.is_empty() {
        ssr::set_state(
            pool,
            "waiting",
            Some("aucune éphéméride : ajouter une source de genre « eph » (flux d'une base)"),
            None,
        )
        .await;
        return Ok(());
    }
    // Magasins verrouillés le temps de la combinaison (quelques ms, sans point d'attente).
    let guards: Vec<_> = ordered
        .iter()
        .map(|s| (s.id, sources[&s.id].1.feeder.recover()))
        .collect();
    let inputs: Vec<ProviderInput> = ordered
        .iter()
        .zip(guards.iter())
        .map(|(s, (_, g))| ProviderInput {
            name: s.name.clone(),
            store: &g.ssr,
            // Ginan qui part des orbites combinées : comparé seulement (écho sinon).
            weight: if sc.ginan_echo(s) {
                0.0
            } else {
                s.weight.max(0.0)
            },
        })
        .collect();
    let n_prov = inputs.len();
    let res = combine(now, &nav, &inputs, &ccfg);
    let (code, phase) = combine_biases(now, &inputs, &ccfg, 1.0);
    drop(inputs);
    drop(guards);
    for (p, s) in res.providers.iter().zip(ordered.iter()) {
        ssr::store_source_comparison(
            pool,
            s.id,
            &p.clock_offset_m,
            &p.rms,
            p.n_used,
            p.n_rejected,
            p.n_compared,
        )
        .await;
    }
    if res.sats.is_empty() {
        ssr::set_state(
            pool,
            "waiting",
            Some("aucun satellite combiné : corrections absentes, périmées ou sans éphéméride correspondante"),
            None,
        )
        .await;
        return Ok(());
    }
    // IOD SSR : change quand le jeu de satellites change.
    let set: BTreeSet<Sat> = res.sats.iter().map(|s| s.sat).collect();
    if set != iod.1 {
        iod.0 = (iod.0 % 15) + 1;
        iod.1 = set;
    }
    let mut msgs = to_messages(&res, &nav, &code, &phase, &ccfg, iod.0);
    // Atmosphère régionale : champ VTEC ajusté sur les bases fixées (lignes fraîches < 90 s).
    let mut atmo_json = None;
    if sc.atmo_enabled {
        match ssr::fresh_station_atmo(pool, 90.0).await {
            Ok(stations) if !stations.is_empty() => {
                if let Some(model) = gnss_engine::atmo::fit(&stations, 100.0) {
                    let model = gnss_engine::atmo::RegionalModel { t: now, ..model };
                    msgs.push(gnss_engine::atmo::to_message(&model, &ccfg, iod.0));
                    // ZWD : bases au ZWD convergé seulement (absent juste après un départ du PPP).
                    let zwd0 = model.zwd_at(model.lat0, model.lon0, model.h0);
                    let zwd_sigma = model.zwd_nodes.iter().map(|n| n.4).reduce(f64::max);
                    atmo_json = Some(serde_json::json!({
                        "n_stations": stations.len(), "stations": stations.iter().map(|s| s.station.clone()).collect::<Vec<_>>(),
                        "n_obs": model.n_obs, "lat0": model.lat0.to_degrees(), "lon0": model.lon0.to_degrees(),
                        "vtec_tecu": model.a[0], "sigma_tecu": model.sigma_vtec,
                        "grad_lat_tecu_deg": model.a[1], "grad_lon_tecu_deg": model.a[2],
                        "zwd_m": zwd0, "zwd_sigma_m": zwd_sigma, "zwd_stations": model.zwd_nodes.len(), "h0": model.h0,
                        "station_bias": model.station_bias.iter().map(|(s, sys, b)| serde_json::json!({"station": s, "sys": format!("{sys:?}"), "tecu": b})).collect::<Vec<_>>(),
                    }));
                }
            }
            Ok(_) => {
                atmo_json = Some(
                    serde_json::json!({"n_stations": 0, "detail": "aucune base fixée récente (suivi PPP et extraction activés ?)"}),
                )
            }
            Err(e) => tracing::warn!("atmosphère des bases : {e}"),
        }
    }
    let mut bytes = Vec::new();
    let mut n_msgs = 0u64;
    for m in &msgs {
        // Satellite hors plage écarté, message découpé si besoin : jamais de valeur repliée.
        let enc = encode_ssr_igs_split(m);
        for e in enc.problems() {
            tracing::warn!("SSR combiné : {e}");
        }
        bytes.extend(enc.frames());
        n_msgs += enc.payloads.len() as u64;
    }
    let spread_o = res.sats.iter().map(|s| s.spread_orbit).fold(0.0, f64::max);
    let spread_c = res.sats.iter().map(|s| s.spread_clock).fold(0.0, f64::max);
    let sats_json: Vec<serde_json::Value> = res
        .sats
        .iter()
        .map(|s| {
            serde_json::json!({
                "sat": format!("{}{:02}", sys_letter(s.sat.sys), s.sat.prn),
                "n": s.n_providers, "spread_orbit": s.spread_orbit, "spread_clock": s.spread_clock, "iode": s.iode,
            })
        })
        .collect();
    let sent = publisher.send(cfg, &bytes).await;
    publisher.sent_msgs += if sent.is_ok() { n_msgs } else { 0 };
    let st = CombinedState {
        n_sats: res.sats.len(),
        n_providers: n_prov,
        n_eph: nav.len(),
        spread_orbit_m: spread_o,
        spread_clock_m: spread_c,
        messages_sent: publisher.sent_msgs,
        bytes_sent: publisher.sent_bytes,
        iod_ssr: iod.0,
        sats: sats_json,
        atmo: atmo_json,
    };
    match sent {
        Ok(()) => {
            ssr::set_state(pool, "publishing", None, Some(&st)).await;
            alerts::resolve(pool, "ssr:publish").await;
        }
        Err(e) => {
            ssr::set_state(
                pool,
                "error",
                Some(&format!("publication impossible : {e}")),
                Some(&st),
            )
            .await;
            alerts::raise(
                pool,
                "ssr:publish",
                Level::Warning,
                "ssr",
                Some(&sc.output_mountpoint),
                &format!("flux SSR combiné non publié : {e}"),
                None,
            )
            .await;
        }
    }
    Ok(())
}

fn sys_letter(s: gnss_engine::sat::Sys) -> char {
    use gnss_engine::sat::Sys;
    match s {
        Sys::Gps => 'G',
        Sys::Glonass => 'R',
        Sys::Galileo => 'E',
        Sys::Beidou => 'C',
        Sys::Qzss => 'J',
        _ => 'S',
    }
}

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    config::init_tracing();
    let cfg = Arc::new(Config::from_env()?);
    let pool = db::connect(&cfg.database_url, 5).await?;
    rtkc_hub::reports::spawn_writer(pool.clone(), "gnss-ssr");
    loop {
        if sqlx::query("SELECT 1 FROM ssr_state LIMIT 1")
            .execute(&pool)
            .await
            .is_ok()
        {
            break;
        }
        tracing::info!("en attente du schéma (back-office)…");
        tokio::time::sleep(Duration::from_secs(5)).await;
    }
    tokio::spawn(ginan_task(pool.clone(), cfg.clone()));
    let mut sources: Sources = HashMap::new();
    let mut publisher: Option<Publisher> = None;
    let mut iod: (u8, BTreeSet<Sat>) = (1, BTreeSet::new());
    let mut last_active: Vec<i64> = Vec::new();
    let mut last_stats_ms = 0i64;
    let mut next_combine_ms = 0i64;
    let mut tick = tokio::time::interval(Duration::from_secs(1));
    let mut last_reload_ms = 0i64;
    let mut sc: Option<SsrConfig> = None;
    loop {
        tick.tick().await;
        let now_ms = now_unix_ms();
        // Configuration et sources : toutes les 10 s.
        if now_ms - last_reload_ms >= 10_000 {
            last_reload_ms = now_ms;
            let c = match ssr::config(&pool).await {
                Ok(c) => c,
                Err(e) => {
                    tracing::warn!("configuration SSR : {e}");
                    continue;
                }
            };
            if !c.enabled {
                for (_, (_, _, h)) in sources.drain() {
                    h.abort();
                }
                publisher = None;
                if sc.as_ref().is_none_or(|p| p.enabled) {
                    ssr::set_state(&pool, "disabled", None, None).await;
                    let _ = sqlx::query("DELETE FROM ssr_source_state")
                        .execute(&pool)
                        .await;
                }
                sc = Some(c);
                continue;
            }
            if publisher.as_ref().is_none_or(|p| {
                p.mountpoint != c.output_mountpoint || p.password != c.output_password
            }) {
                publisher = Some(Publisher {
                    conn: None,
                    mountpoint: c.output_mountpoint.clone(),
                    password: c.output_password.clone(),
                    sent_msgs: publisher.as_ref().map(|p| p.sent_msgs).unwrap_or(0),
                    sent_bytes: publisher.as_ref().map(|p| p.sent_bytes).unwrap_or(0),
                });
            }
            sc = Some(c);
            let wanted: HashMap<i64, SsrSource> = match ssr::sources(&pool, true).await {
                Ok(v) => v.into_iter().map(|s| (s.id, s)).collect(),
                Err(e) => {
                    tracing::warn!("sources SSR : {e}");
                    continue;
                }
            };
            sources.retain(|id, (s, _, h)| {
                let keep = wanted.get(id) == Some(s) && !h.is_finished();
                if !keep {
                    h.abort();
                }
                keep
            });
            let _ = sqlx::query("DELETE FROM ssr_source_state WHERE source_id NOT IN (SELECT id FROM ssr_sources WHERE enabled)")
                .execute(&pool)
                .await;
            for (id, s) in wanted {
                if sources.contains_key(&id) {
                    continue;
                }
                tracing::info!("source SSR {} ({}) : {}", s.name, s.kind, s.mountpoint);
                let shared = Arc::new(Shared {
                    feeder: Mutex::new(Feeder::new()),
                    stats: Mutex::new(SourceStats::default()),
                    status: Mutex::new("connecting".into()),
                });
                let h = tokio::spawn(reader(pool.clone(), cfg.clone(), s.clone(), shared.clone()));
                sources.insert(id, (s, shared, h));
            }
        }
        let Some(c) = sc.as_ref().filter(|c| c.enabled) else {
            continue;
        };
        // Statistiques des sources toutes les 10 s.
        if now_ms - last_stats_ms >= 10_000 {
            last_stats_ms = now_ms;
            let now = Epoch::from_unix_utc(now_ms as f64 / 1000.0);
            for (src, shared, _) in sources.values() {
                refresh_stats(shared, now);
                let (status, stats) = {
                    let st = shared.status.recover().clone();
                    let s = shared.stats.recover().clone();
                    (st, s)
                };
                let status = if status == "up"
                    && stats.last_rx_ms > 0
                    && now_ms - stats.last_rx_ms > cfg.silent_after_s.max(30) * 1000
                {
                    "silent".to_string()
                } else {
                    status
                };
                if let Err(e) = ssr::store_source_stats(&pool, src, &status, &stats).await {
                    tracing::warn!("état de la source {} : {e}", src.name);
                }
            }
        }
        // Combinaison à la cadence configurée.
        if now_ms >= next_combine_ms {
            next_combine_ms = now_ms + (c.update_interval_s.max(1.0) * 1000.0) as i64;
            if let Some(p) = publisher.as_mut() {
                if let Err(e) =
                    combine_once(&pool, &cfg, c, &sources, p, &mut iod, &mut last_active).await
                {
                    tracing::warn!("combinaison : {e:#}");
                    ssr::set_state(&pool, "error", Some(&e.to_string()), None).await;
                }
            }
        }
    }
}
