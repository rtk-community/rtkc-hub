//! Commandes ssr_* de l'oracle (étape 5 de la migration, docs/migration-c/inventaire.md) : le VRAI
//! code de `crates/hub/src/ssr.rs` et de `crates/hub/src/bin/gnss_ssr.rs`.
//!
//! Le service n'est pas une bibliothèque : build.rs recopie `bin/gnss_ssr.rs` dans OUT_DIR (sans
//! ses lignes `//!` ni `#![…]`, refusées par `include!`) et le module `svc` l'inclut tel quel. Ses
//! fonctions privées (reader, refresh_stats, combine_once, ginan_task, main) y sont appelées sans
//! changement. Seul le corps de la boucle de `main` (un tour d'une seconde) est recopié ici, dans
//! `pas`, parce qu'il n'est pas une fonction ; `ssr_main` lance le vrai `main`.

use crate::{bits, fix_now, hz, now_of, opt_s, set_env};
use rtkc_hub::config::Config;
use rtkc_hub::ssr::{self, CombinedState, SourceStats, SsrConfig, SsrSource};
use serde_json::Value;
use std::cell::RefCell;

pub(crate) mod svc {
    include!(concat!(env!("OUT_DIR"), "/gnss_ssr.rs"));

    /// État de la boucle de `main` gardé d'une commande à l'autre.
    pub(crate) struct Boucle {
        pool: PgPool,
        cfg: Arc<Config>,
        sources: Sources,
        publisher: Option<Publisher>,
        iod: (u8, BTreeSet<Sat>),
        last_active: Vec<i64>,
        last_stats_ms: i64,
        next_combine_ms: i64,
        last_reload_ms: i64,
        sc: Option<SsrConfig>,
    }

    impl Boucle {
        pub(crate) fn pool(&self) -> PgPool {
            self.pool.clone()
        }

        pub(crate) fn new(pool: PgPool, cfg: Arc<Config>) -> Self {
            Boucle {
                pool,
                cfg,
                sources: HashMap::new(),
                publisher: None,
                iod: (1, BTreeSet::new()),
                last_active: Vec::new(),
                last_stats_ms: 0,
                next_combine_ms: 0,
                last_reload_ms: 0,
                sc: None,
            }
        }
    }

    /// Un tour de la boucle de `main` : corps recopié mot pour mot, `continue` devenu `return`,
    /// variables locales devenues champs de `Boucle`.
    pub(crate) async fn pas(b: &mut Boucle) {
        let Boucle {
            pool,
            cfg,
            sources,
            publisher,
            iod,
            last_active,
            last_stats_ms,
            next_combine_ms,
            last_reload_ms,
            sc,
        } = b;
        let now_ms = now_unix_ms();
        // Configuration et sources : toutes les 10 s.
        if now_ms - *last_reload_ms >= 10_000 {
            *last_reload_ms = now_ms;
            let c = match ssr::config(pool).await {
                Ok(c) => c,
                Err(e) => {
                    tracing::warn!("configuration SSR : {e}");
                    return;
                }
            };
            if !c.enabled {
                for (_, (_, _, h)) in sources.drain() {
                    h.abort();
                }
                *publisher = None;
                if sc.as_ref().is_none_or(|p| p.enabled) {
                    ssr::set_state(pool, "disabled", None, None).await;
                    let _ = sqlx::query("DELETE FROM ssr_source_state")
                        .execute(&*pool)
                        .await;
                }
                *sc = Some(c);
                return;
            }
            if publisher.as_ref().is_none_or(|p| {
                p.mountpoint != c.output_mountpoint || p.password != c.output_password
            }) {
                *publisher = Some(Publisher {
                    conn: None,
                    mountpoint: c.output_mountpoint.clone(),
                    password: c.output_password.clone(),
                    sent_msgs: publisher.as_ref().map(|p| p.sent_msgs).unwrap_or(0),
                    sent_bytes: publisher.as_ref().map(|p| p.sent_bytes).unwrap_or(0),
                });
            }
            *sc = Some(c);
            let wanted: HashMap<i64, SsrSource> = match ssr::sources(pool, true).await {
                Ok(v) => v.into_iter().map(|s| (s.id, s)).collect(),
                Err(e) => {
                    tracing::warn!("sources SSR : {e}");
                    return;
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
                .execute(&*pool)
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
            return;
        };
        // Statistiques des sources toutes les 10 s.
        if now_ms - *last_stats_ms >= 10_000 {
            *last_stats_ms = now_ms;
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
                if let Err(e) = ssr::store_source_stats(pool, src, &status, &stats).await {
                    tracing::warn!("état de la source {} : {e}", src.name);
                }
            }
        }
        // Combinaison à la cadence configurée.
        if now_ms >= *next_combine_ms {
            *next_combine_ms = now_ms + (c.update_interval_s.max(1.0) * 1000.0) as i64;
            if let Some(p) = publisher.as_mut() {
                if let Err(e) = combine_once(pool, cfg, c, sources, p, iod, last_active).await {
                    tracing::warn!("combinaison : {e:#}");
                    ssr::set_state(pool, "error", Some(&e.to_string()), None).await;
                }
            }
        }
    }

    /// État en mémoire des sources (par identifiant) : (identifiant, état, statistiques).
    pub(crate) fn etat_sources(b: &Boucle) -> Vec<(i64, String, SourceStats)> {
        let mut v: Vec<_> = b
            .sources
            .iter()
            .map(|(id, (_, sh, _))| (*id, sh.status.recover().clone(), sh.stats.recover().clone()))
            .collect();
        v.sort_by_key(|x| x.0);
        v
    }

    pub(crate) fn publication(b: &Boucle) -> Option<(u64, u64)> {
        b.publisher.as_ref().map(|p| (p.sent_msgs, p.sent_bytes))
    }

    pub(crate) fn iod_actives(b: &Boucle) -> (u8, Vec<Sat>, Vec<i64>) {
        (
            b.iod.0,
            b.iod.1.iter().copied().collect(),
            b.last_active.clone(),
        )
    }

    pub(crate) fn arreter(b: &mut Boucle) {
        for (_, (_, _, h)) in b.sources.drain() {
            h.abort();
        }
    }

    /// Le vrai `main` du service (banc en direct).
    pub(crate) fn lancer() -> anyhow::Result<()> {
        main()
    }
}

// ---------------------------------------------------------------------------------- lecture

fn f(v: &Value) -> Option<f64> {
    now_of(v)
}

fn s(v: &Value) -> Option<String> {
    v.as_str().map(str::to_string)
}

fn opt_i32(v: &Value) -> Option<Option<i32>> {
    if v.is_null() {
        return Some(None);
    }
    Some(Some(i32::try_from(v.as_i64()?).ok()?))
}

fn config_of(v: &Value) -> Option<SsrConfig> {
    Some(SsrConfig {
        enabled: v["enabled"].as_bool()?,
        output_mountpoint: s(&v["output_mountpoint"])?,
        output_password: s(&v["output_password"])?,
        update_interval_s: f(&v["update_interval_s"])?,
        max_clock_dev_m: f(&v["max_clock_dev_m"])?,
        max_orbit_dev_m: f(&v["max_orbit_dev_m"])?,
        min_providers: i32::try_from(v["min_providers"].as_i64()?).ok()?,
        phase_bias_from: opt_s(&v["phase_bias_from"])?,
        provider_id: i32::try_from(v["provider_id"].as_i64()?).ok()?,
        solution_id: i32::try_from(v["solution_id"].as_i64()?).ok()?,
        ppp_mountpoint: opt_s(&v["ppp_mountpoint"])?,
        ppp_interval_s: f(&v["ppp_interval_s"])?,
        ppp_log_interval_s: f(&v["ppp_log_interval_s"])?,
        ppp_offset_warn_m: f(&v["ppp_offset_warn_m"])?,
        ppp_ar: v["ppp_ar"].as_bool()?,
        atmo_enabled: v["atmo_enabled"].as_bool()?,
        ppp_iono_constraint: v["ppp_iono_constraint"].as_bool()?,
        eph_enabled: v["eph_enabled"].as_bool()?,
        eph_mountpoint: s(&v["eph_mountpoint"])?,
        ginan_enabled: v["ginan_enabled"].as_bool()?,
        ginan_mountpoint: s(&v["ginan_mountpoint"])?,
        ginan_orbit_mountpoint: opt_s(&v["ginan_orbit_mountpoint"])?,
    })
}

fn source_of(v: &Value) -> Option<SsrSource> {
    Some(SsrSource {
        id: v["id"].as_i64()?,
        name: s(&v["name"])?,
        kind: s(&v["kind"])?,
        host: opt_s(&v["host"])?,
        port: opt_i32(&v["port"])?,
        mountpoint: s(&v["mountpoint"])?,
        auth_env: opt_s(&v["auth_env"])?,
        username: opt_s(&v["username"])?,
        password: opt_s(&v["password"])?,
        weight: f(&v["weight"])?,
        enabled: v["enabled"].as_bool()?,
        failover_group: opt_s(&v["failover_group"])?,
        priority: i32::try_from(v["priority"].as_i64()?).ok()?,
        tls: v["tls"].as_bool()?,
    })
}

fn opt_bits(v: &Value) -> Option<Option<f64>> {
    if v.is_null() {
        return Some(None);
    }
    f(v).map(Some)
}

/// u64 écrit en décimal dans une chaîne (au-delà de i64, que l'outil C ne lit pas en nombre JSON).
fn u64s(v: &Value) -> Option<u64> {
    v.as_str()?.parse().ok()
}

fn stats_of(v: &Value) -> Option<SourceStats> {
    let u = |k: &str| u64s(&v[k]);
    let mut msg_counts = std::collections::BTreeMap::new();
    for e in v["msg_counts"].as_array()? {
        msg_counts.insert(u16::try_from(e[0].as_u64()?).ok()?, u64s(&e[1])?);
    }
    let opt_u = |k: &str| -> Option<Option<u64>> {
        if v[k].is_null() {
            Some(None)
        } else {
            v[k].as_u64().map(Some)
        }
    };
    Some(SourceStats {
        bytes: u("bytes")?,
        frames: u("frames")?,
        messages: u("messages")?,
        msg_counts,
        n_sats: u("n_sats")? as usize,
        n_orbit: u("n_orbit")? as usize,
        n_clock: u("n_clock")? as usize,
        n_code_bias: u("n_code_bias")? as usize,
        n_phase_bias: u("n_phase_bias")? as usize,
        n_eph: u("n_eph")? as usize,
        age_orbit_s: opt_bits(&v["age_orbit_s"])?,
        age_clock_s: opt_bits(&v["age_clock_s"])?,
        provider_id: match opt_u("provider_id")? {
            Some(x) => Some(u16::try_from(x).ok()?),
            None => None,
        },
        solution_id: match opt_u("solution_id")? {
            Some(x) => Some(u8::try_from(x).ok()?),
            None => None,
        },
        last_rx_ms: v["last_rx_ms"].as_i64()?,
        crs_announced: opt_s(&v["crs_announced"])?,
        crs_check: match v["crs_check"].as_str() {
            None if v["crs_check"].is_null() => None,
            Some("ok") => Some("ok"),
            Some("different") => Some("different"),
            Some("inconnu") => Some("inconnu"),
            _ => return None,
        },
        stale_rejected: u("stale_rejected")?,
        older_ignored: u("older_ignored")?,
    })
}

// ---------------------------------------------------------------------------------- écriture

fn o_hz(v: Option<&str>) -> String {
    v.map(|x| hz(x.as_bytes())).unwrap_or_else(|| "~".into())
}

fn o_bits(v: Option<f64>) -> String {
    v.map(bits).unwrap_or_else(|| "~".into())
}

fn o_num<T: ToString>(v: Option<T>) -> String {
    v.map(|x| x.to_string()).unwrap_or_else(|| "~".into())
}

fn b01(b: bool) -> &'static str {
    if b {
        "1"
    } else {
        "0"
    }
}

fn config_line(c: &SsrConfig) -> String {
    [
        b01(c.enabled).to_string(),
        hz(c.output_mountpoint.as_bytes()),
        hz(c.output_password.as_bytes()),
        bits(c.update_interval_s),
        bits(c.max_clock_dev_m),
        bits(c.max_orbit_dev_m),
        c.min_providers.to_string(),
        o_hz(c.phase_bias_from.as_deref()),
        c.provider_id.to_string(),
        c.solution_id.to_string(),
        o_hz(c.ppp_mountpoint.as_deref()),
        bits(c.ppp_interval_s),
        bits(c.ppp_log_interval_s),
        bits(c.ppp_offset_warn_m),
        b01(c.ppp_ar).into(),
        b01(c.atmo_enabled).into(),
        b01(c.ppp_iono_constraint).into(),
        b01(c.eph_enabled).into(),
        hz(c.eph_mountpoint.as_bytes()),
        b01(c.ginan_enabled).into(),
        hz(c.ginan_mountpoint.as_bytes()),
        o_hz(c.ginan_orbit_mountpoint.as_deref()),
    ]
    .join(" ")
}

fn source_line(s: &SsrSource) -> String {
    [
        s.id.to_string(),
        hz(s.name.as_bytes()),
        hz(s.kind.as_bytes()),
        o_hz(s.host.as_deref()),
        o_num(s.port),
        hz(s.mountpoint.as_bytes()),
        o_hz(s.auth_env.as_deref()),
        o_hz(s.username.as_deref()),
        o_hz(s.password.as_deref()),
        bits(s.weight),
        b01(s.enabled).into(),
        o_hz(s.failover_group.as_deref()),
        s.priority.to_string(),
        b01(s.tls).into(),
    ]
    .join(" ")
}

fn stats_line(s: &SourceStats) -> String {
    let counts: Vec<String> = s
        .msg_counts
        .iter()
        .map(|(t, n)| format!("{t}:{n}"))
        .collect();
    [
        s.bytes.to_string(),
        s.frames.to_string(),
        s.messages.to_string(),
        if counts.is_empty() {
            "-".into()
        } else {
            counts.join(",")
        },
        s.n_sats.to_string(),
        s.n_orbit.to_string(),
        s.n_clock.to_string(),
        s.n_code_bias.to_string(),
        s.n_phase_bias.to_string(),
        s.n_eph.to_string(),
        o_bits(s.age_orbit_s),
        o_bits(s.age_clock_s),
        o_num(s.provider_id),
        o_num(s.solution_id),
        s.last_rx_ms.to_string(),
        o_hz(s.crs_announced.as_deref()),
        o_hz(s.crs_check),
        s.stale_rejected.to_string(),
        s.older_ignored.to_string(),
    ]
    .join(" ")
}

// ---------------------------------------------------------------------------------- ssr_calc

thread_local! {
    static CONFIG: RefCell<Option<Config>> = const { RefCell::new(None) };
}

/// Config du service (Config::from_env une fois, adresse du caster local changée par cas).
fn config_service(host: &str, port: u16) -> Option<Config> {
    CONFIG.with(|c| {
        let mut c = c.borrow_mut();
        if c.is_none() {
            *c = Config::from_env().ok();
        }
        let mut cfg = c.clone()?;
        cfg.caster_host = host.to_string();
        cfg.caster_port = port;
        Some(cfg)
    })
}

fn set_envs(j: &Value) -> Option<()> {
    if let Some(env) = j["env"].as_object() {
        for (k, v) in env {
            set_env(k, opt_s(v)?.as_deref());
        }
    }
    Some(())
}

/// ssr.rs sans base : identifiants, comptes réservés, groupe, point de connexion, écho de Ginan,
/// réglages de combinaison, écarts tolérés.
pub(crate) fn calc(j: &Value) -> Option<String> {
    set_envs(j)?;
    let cfg = config_service(
        j["caster_host"].as_str()?,
        u16::try_from(j["caster_port"].as_u64()?).ok()?,
    )?;
    let sc = config_of(&j["cfg"])?;
    let src = source_of(&j["src"])?;
    let mut list = Vec::new();
    for v in j["sources"].as_array()? {
        list.push(source_of(v)?);
    }
    let r = j["rms"].as_array()?;
    let rms = [f(&r[0])?, f(&r[1])?, f(&r[2])?, f(&r[3])?];
    let ep = src.endpoint(&cfg);
    let cc = sc.combine_config(&list);
    let out = [
        o_hz(src.effective_username().as_deref()),
        b01(src.uses_reserved_account()).into(),
        hz(src.group().as_bytes()),
        o_num(src.auth_present().map(b01)),
        hz(ep.host.as_bytes()),
        ep.port.to_string(),
        o_hz(ep.user.as_deref()),
        o_hz(ep.password.as_deref()),
        o_hz(ep.agent.as_deref()),
        b01(ep.tls).into(),
        ep.ca_pem.as_deref().map(hz).unwrap_or_else(|| "~".into()),
        b01(sc.ginan_echo(&src)).into(),
        o_hz(sc.ginan_orbit_mountpoint()),
        bits(cc.max_clock_dev_m),
        bits(cc.max_orbit_dev_m),
        cc.min_providers.to_string(),
        o_num(cc.phase_bias_from),
        bits(cc.update_interval_s),
        cc.provider_id.to_string(),
        cc.solution_id.to_string(),
        b01(ssr::compare_ok(&rms)).into(),
        b01(ssr::is_reserved_account(
            j["user"].as_str()?,
            j["host"].as_str()?,
            &ssr::reserved_accounts(),
        ))
        .into(),
    ];
    Some(format!("ok {}", out.join(" ")))
}

// ---------------------------------------------------------------------------------- ssr_db

fn atmo_line(a: &gnss_engine::atmo::StationAtmo) -> String {
    let mut v = vec![
        hz(a.station.as_bytes()),
        bits(a.pos.lat),
        bits(a.pos.lon),
        bits(a.pos.h),
        a.t.sec.to_string(),
        bits(a.t.frac),
        bits(a.zhd),
        bits(a.zwd),
        bits(a.zwd_sigma),
        a.slants.len().to_string(),
    ];
    for s in &a.slants {
        v.push(format!(
            "{}:{}:{}:{}:{}:{}:{}:{}",
            s.sat,
            bits(s.az),
            bits(s.el),
            bits(s.lat_pp),
            bits(s.lon_pp),
            bits(s.mf),
            bits(s.stec_tecu),
            bits(s.sigma_tecu)
        ));
    }
    v.join(" ")
}

fn state_of(v: &Value) -> Option<Option<CombinedState>> {
    if v.is_null() {
        return Some(None);
    }
    let u = |k: &str| u64s(&v[k]);
    let sats: Value = serde_json::from_str(v["sats"].as_str()?).ok()?;
    let atmo = match v["atmo"].as_str() {
        Some(t) => Some(serde_json::from_str::<Value>(t).ok()?),
        None if v["atmo"].is_null() => None,
        None => return None,
    };
    Some(Some(CombinedState {
        n_sats: u("n_sats")? as usize,
        n_providers: u("n_providers")? as usize,
        n_eph: u("n_eph")? as usize,
        spread_orbit_m: f(&v["spread_orbit_m"])?,
        spread_clock_m: f(&v["spread_clock_m"])?,
        messages_sent: u("messages_sent")?,
        bytes_sent: u("bytes_sent")?,
        iod_ssr: u8::try_from(v["iod_ssr"].as_u64()?).ok()?,
        sats: sats.as_array()?.clone(),
        atmo,
    }))
}

async fn db_op(pool: &sqlx::PgPool, op: &Value) -> Option<String> {
    Some(match op["op"].as_str()? {
        "config" => match ssr::config(pool).await {
            Ok(c) => format!("ok {}", config_line(&c)),
            Err(_) => "err".into(),
        },
        "sources" => match ssr::sources(pool, op["enabled_only"].as_bool()?).await {
            Ok(v) => {
                let l: Vec<String> = v.iter().map(source_line).collect();
                format!("ok {} {}", v.len(), l.join(" | "))
            }
            Err(_) => "err".into(),
        },
        "status" => {
            ssr::set_source_status(
                pool,
                op["id"].as_i64()?,
                op["status"].as_str()?,
                opt_s(&op["detail"])?.as_deref(),
            )
            .await;
            "ok".into()
        }
        "stats" => {
            let src = source_of(&op["src"])?;
            let st = stats_of(&op["stats"])?;
            match ssr::store_source_stats(pool, &src, op["status"].as_str()?, &st).await {
                Ok(()) => "ok".into(),
                Err(_) => "err".into(),
            }
        }
        "comparaison" => {
            let mut off = Vec::new();
            for e in op["offsets"].as_array()? {
                off.push((crate::sys_of(e[0].as_str()?)?, f(&e[1])?));
            }
            let r = op["rms"].as_array()?;
            let rms = [f(&r[0])?, f(&r[1])?, f(&r[2])?, f(&r[3])?];
            fix_now(Some(op["now_ms"].as_i64()?));
            ssr::store_source_comparison(
                pool,
                op["id"].as_i64()?,
                &off,
                &rms,
                op["n_used"].as_u64()? as usize,
                op["n_rejected"].as_u64()? as usize,
                op["n_compared"].as_u64()? as usize,
            )
            .await;
            fix_now(None);
            "ok".into()
        }
        "state" => {
            let st = state_of(&op["st"])?;
            ssr::set_state(
                pool,
                op["status"].as_str()?,
                opt_s(&op["detail"])?.as_deref(),
                st.as_ref(),
            )
            .await;
            "ok".into()
        }
        "atmo" => match ssr::fresh_station_atmo(pool, f(&op["max_age"])?).await {
            Ok(v) => {
                let l: Vec<String> = v.iter().map(atmo_line).collect();
                format!("ok {} {}", v.len(), l.join(" | "))
            }
            Err(_) => "err".into(),
        },
        "active" => {
            let mut ids = Vec::new();
            for x in op["ids"].as_array()? {
                ids.push(x.as_i64()?);
            }
            ssr::set_active(pool, &ids).await;
            "ok".into()
        }
        _ => return None,
    })
}

/// Opérations de ssr.rs sur une base, dans l'ordre ; une réponse par opération.
pub(crate) fn db(j: &Value) -> Option<String> {
    set_envs(j)?;
    let url = j["url"].as_str()?.to_string();
    let ops = j["ops"].as_array()?.clone();
    let rt = crate::runtime().ok()?;
    rt.block_on(async {
        let pool = rtkc_hub::db::connect(&url, 2).await.ok()?;
        let mut out = Vec::new();
        for op in &ops {
            let r = db_op(&pool, op).await.unwrap_or_else(|| "skip".into());
            out.push(hz(r.as_bytes()));
        }
        pool.close().await;
        Some(format!("ok {}", out.join(" ")))
    })
}

// ---------------------------------------------------------------------------------- ssr_flux

/// Générateur pseudo-aléatoire propre aux essais (splitmix64), sans dépendance.
struct Alea(u64);

impl Alea {
    fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        z ^ (z >> 31)
    }
    /// Uniforme dans [-1, 1).
    fn sym(&mut self) -> f64 {
        (self.next() >> 11) as f64 / (1u64 << 52) as f64 - 1.0
    }
}

thread_local! {
    static MONDES: RefCell<std::collections::HashMap<u64, std::rc::Rc<gnss_engine::sim::SimWorld>>> =
        RefCell::new(std::collections::HashMap::new());
}

fn monde(seed: u64) -> std::rc::Rc<gnss_engine::sim::SimWorld> {
    MONDES.with(|m| {
        m.borrow_mut()
            .entry(seed)
            .or_insert_with(|| {
                std::rc::Rc::new(gnss_engine::sim::SimWorld::new(
                    gnss_engine::sim::SimConfig {
                        seed,
                        ssr_offsets: true,
                        ..Default::default()
                    },
                ))
            })
            .clone()
    })
}

/// Flux d'une source simulée (données d'essai des faux casters) : éphémérides radiodiffusées
/// (1019/1046), corrections vraies d'un fournisseur (IGS SSR ou RTCM SSR) légèrement bruitées,
/// repère annoncé (1300). {seed, t (s Unix, f64 en bits), eph, ssr, fmt, prov, sol, iod, pseed,
/// sigma (m, bits), outlier, drop (bits), crs}.
pub(crate) fn flux(j: &Value) -> Option<String> {
    use gnss_codec::frame::encode_frame;
    use gnss_codec::ssr::SsrBody;
    let w = monde(j["seed"].as_u64()?);
    let t = gnss_engine::time::Epoch::from_unix_utc(f(&j["t"])?);
    let mut out = Vec::new();
    if let Some(c) = j["crs"].as_str() {
        out.extend(encode_frame(&gnss_codec::crs::encode_service_crs(c, 0)));
    }
    if j["eph"].as_bool()? {
        for sat in w.nav.sats() {
            for e in w.nav.all(sat) {
                let p = match e {
                    gnss_engine::eph::Ephemeris::Kepler(k) => gnss_engine::eph::to_rtcm(k),
                    gnss_engine::eph::Ephemeris::Glonass(g) => gnss_engine::eph::to_rtcm_glonass(g),
                };
                if let Some(p) = p {
                    out.extend(encode_frame(&p));
                }
            }
        }
    }
    if j["ssr"].as_bool()? {
        let cc = gnss_engine::combine::CombineConfig {
            provider_id: u16::try_from(j["prov"].as_u64()?).ok()?,
            solution_id: u8::try_from(j["sol"].as_u64()?).ok()?,
            ..Default::default()
        };
        let mut a = Alea(j["pseed"].as_u64()?);
        let sigma = f(&j["sigma"])?;
        let drop = f(&j["drop"])?;
        let outlier = j["outlier"].as_bool()?;
        let rtcm = j["fmt"].as_str()? == "rtcm";
        let iod = u8::try_from(j["iod"].as_u64()?).ok()?;
        let mut first = true;
        for mut m in w.truth_ssr_messages(t, &cc, iod) {
            if let SsrBody::OrbitClock(v) = &mut m.body {
                v.retain(|_| (a.sym() + 1.0) / 2.0 >= drop);
                for (o, c) in v.iter_mut() {
                    o.radial += sigma * a.sym();
                    o.along += sigma * a.sym();
                    o.cross += sigma * a.sym();
                    c.c0 += sigma * a.sym();
                    if outlier && first {
                        c.c0 += 2.0;
                        o.radial += 1.5;
                        first = false;
                    }
                }
            }
            let enc = if rtcm {
                gnss_codec::ssr::encode_ssr_rtcm_split(&m)
            } else {
                gnss_codec::ssr::encode_ssr_igs_split(&m)
            };
            out.extend(enc.frames());
        }
    }
    Some(format!("ok {}", hz(&out)))
}

// ---------------------------------------------------------------------------------- service

struct Service {
    rt: tokio::runtime::Runtime,
    b: svc::Boucle,
}

thread_local! {
    static SERVICE: RefCell<Option<Service>> = const { RefCell::new(None) };
}

/// Début d'un scénario du service : réserve de 5 connexions et Config::from_env (variables
/// d'environnement données), boucle neuve.
pub(crate) fn debut(j: &Value) -> Option<String> {
    set_envs(j)?;
    fin();
    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .ok()?;
    let cfg = std::sync::Arc::new(Config::from_env().ok()?);
    let pool = rt
        .block_on(rtkc_hub::db::connect(&cfg.database_url, 5))
        .ok()?;
    SERVICE.with(|s| {
        *s.borrow_mut() = Some(Service {
            rt,
            b: svc::Boucle::new(pool, cfg),
        })
    });
    Some("ok".into())
}

/// Fin d'un scénario : lecteurs arrêtés, réserve fermée.
pub(crate) fn fin() -> String {
    SERVICE.with(|s| {
        if let Some(mut sv) = s.borrow_mut().take() {
            svc::arreter(&mut sv.b);
            let pool = sv.b.pool();
            sv.rt.block_on(async {
                tokio::task::yield_now().await;
                pool.close().await;
            });
            drop(sv);
        }
    });
    fix_now(None);
    "ok".into()
}

fn etat_line(b: &svc::Boucle) -> String {
    let mut v = Vec::new();
    for (id, st, s) in svc::etat_sources(b) {
        v.push(format!("{id} {} {}", hz(st.as_bytes()), stats_line(&s)));
    }
    let p = svc::publication(b)
        .map(|(m, n)| format!("{m} {n}"))
        .unwrap_or_else(|| "~".into());
    let (iod, set, la) = svc::iod_actives(b);
    let set: Vec<String> = set.iter().map(|s| s.to_string()).collect();
    let la: Vec<String> = la.iter().map(|x| x.to_string()).collect();
    format!(
        "{} # pub {p} # iod {} {} # actives {}",
        v.join(" | "),
        iod,
        if set.is_empty() {
            "-".into()
        } else {
            set.join(",")
        },
        if la.is_empty() {
            "-".into()
        } else {
            la.join(",")
        }
    )
}

/// Attente des lecteurs : chaque source nommée a reçu au moins `bytes` octets et se trouve dans
/// l'état `status` (10 s au plus), puis 200 ms de plus pour les écritures en cours.
async fn attendre(b: &svc::Boucle, op: &Value) -> Option<String> {
    let want_bytes = op["bytes"].as_object().cloned().unwrap_or_default();
    let want_status = op["status"].as_object().cloned().unwrap_or_default();
    let fin = std::time::Instant::now() + std::time::Duration::from_secs(10);
    loop {
        let et = svc::etat_sources(b);
        let ok_b = want_bytes.iter().all(|(id, n)| {
            et.iter()
                .any(|(i, _, s)| i.to_string() == *id && Some(s.bytes) >= n.as_u64())
        });
        let ok_s = want_status.iter().all(|(id, st)| {
            et.iter()
                .any(|(i, s, _)| i.to_string() == *id && Some(s.as_str()) == st.as_str())
        });
        if ok_b && ok_s {
            tokio::time::sleep(std::time::Duration::from_millis(200)).await;
            return Some("ok".into());
        }
        if std::time::Instant::now() > fin {
            return Some(format!("timeout {}", etat_line(b)));
        }
        tokio::time::sleep(std::time::Duration::from_millis(10)).await;
    }
}

/// Une suite d'opérations du service : heure (fixe l'heure), pas (un tour de la boucle),
/// attendre, etat.
pub(crate) fn phase(j: &Value) -> Option<String> {
    let ops = j["ops"].as_array()?.clone();
    SERVICE.with(|s| {
        let mut g = s.borrow_mut();
        let sv = g.as_mut()?;
        let mut out = Vec::new();
        for op in &ops {
            let r: Option<String> = match op["op"].as_str()? {
                "heure" => {
                    fix_now(Some(op["ms"].as_i64()?));
                    Some("ok".into())
                }
                "pas" => {
                    sv.rt.block_on(svc::pas(&mut sv.b));
                    Some("ok".into())
                }
                "attendre" => sv.rt.block_on(attendre(&sv.b, op)),
                "etat" => Some(format!("ok {}", etat_line(&sv.b))),
                _ => None,
            };
            out.push(hz(r.unwrap_or_else(|| "skip".into()).as_bytes()));
        }
        Some(format!("ok {}", out.join(" ")))
    })
}

/// Le vrai `main` du service, sans fin (banc en direct ; arrêté par le banc).
pub(crate) fn main_service() -> String {
    match svc::lancer() {
        Ok(()) => "ok".into(),
        Err(e) => format!("err {}", hz(format!("{e:#}").as_bytes())),
    }
}
