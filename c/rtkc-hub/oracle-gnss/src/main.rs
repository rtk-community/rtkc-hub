//! Oracle Rust des calculs GNSS du hub C : lit une commande par ligne sur l'entrée standard et
//! répond une ligne, avec le VRAI code du hub (`rtkc_hub::archive`, `rtkc_hub::ppk`) et
//! des crates du moteur (`gnss_engine::crinex`, `gnss_engine::rinexqc`, `gnss_codec::nmea`).
//! L'outil C `mh-gnss` parle le même protocole ; `tools/compare_gnss.py` envoie les mêmes lignes
//! aux deux et compare réponses et fichiers produits.
//!
//! Deux fonctions privées du hub sont recopiées à l'identique, faute d'être publiques :
//! `rover_ws::accept_gga` (quatre lignes autour de `gnss_codec::nmea::parse_gga`) et
//! `rinex_portal::gz` (GzEncoder de flate2, niveau par défaut).
//!
//! Commandes (textes en hexadécimal, « - » pour vide) :
//!   rinex DOSSIER BASE DE_MS A_MS PAS SYSTEMES XYZ|- ANTENNE RECEPTEUR SORTIE
//!   lire FICHIER
//!   gga TEXTE
//!   gz FICHIER SORTIE
//!   crx FICHIER PROGRAMME DATE SORTIE
//!   qc FICHIER
//!   ppk DOSSIER BASE JOURNAL X Y Z Q RECEPTEUR MAINTENANT_S SORTIE
//!   antex CHEMIN                      (ppp::load_antex puis receiver_names, PPP_ANTEX = CHEMIN)
//!   str LIGNE                         (ntrip::parse_str_line, engine::str_category)
//!   streams CORPS                     (flux classés de engine::ssr_sourcetable)
//!   frame REF_FRAME BASE              (ppp::frame_of ; « ~ » : absent)
//!   reserved COMPTE HOTE LISTE        (ssr::reserved_accounts, ssr::is_reserved_account)
//!   ginan_pick JSON                   (ginan::pick_id ; {identifier, mountpoint, taken})
//!   ginan_sinex TEXTE                 (ginan::sinex_antenna)
//!   ginan_station JSON                (ginan::station ; {base, atx, now, ref_frame})
//!   ginan_rendu JSON                  (ginan::station puis render_stations et render_secret, comme sync)
//!   ginan_epoch BITS                  (ginan::apriori_epoch ; BITS : f64 en hexadécimal)
//!   ginan_silent JSON                 (ginan::silent ; {live, last_seen, first_written, n, now})
//!   ginan_write CHEMIN CONTENU MODE   (ginan::write_if_changed ; MODE en octal)
//!   ppp_calc JSON                     (ppp : ref_point_of, is_null_antenna, arp_to_point_enu, shift_enu,
//!                                      change_frame, to_frame, frame_mismatch, solid_fix, status_of, offset_enu)
//!   ppp_edge JSON                     (ppp::LiveEdge::late sur une suite [[époque, maintenant], …])
//!   ppp_mean JSON                     (ppp::Mean : push puis value)
//!   ppp_db JSON                       (ppp : settings, targets, set_status, store_solution, check_offset,
//!                                      adopt_reference, store_atmo sur une base PostgreSQL ; {url, ref_frame, ops})
//!   rtk_pair JSON                     (rtk::pair_key ; {sec, frac})
//!   rtk_message JSON                  (rtk::motion_message ; {culprit, base, reference, jump})
//!   rtk_db JSON                       (rtk : targets, set_status, store_solution, set_antennas, prune_links,
//!                                      motion_detected, motion_cleared, run_network ; {url, ref_frame, ops})
//!   hybrid JSON                       (hybrid::HybridHub neuf : on_rtk, on_ppp, reset, puis store de
//!                                      chaque Step ; {url, ref_frame, events})
//!     Les commandes rtk_db et hybrid fixent l'heure du Rust (Horodate::now) par la variable
//!     MH_HEURE_FIGEE_MS, que lit tools/heure_figee.c chargé par LD_PRELOAD.
//!   ginan_migrer URL                  (db::connect puis db::migrate ; URL en hexadécimal)
//!   ginan_sync JSON                   (ginan::sync sur une base PostgreSQL ; {url, dir, caster,
//!                                      atx, now, managed, ref_frame} ; réponse : le Report en JSON)
//!   ssr_calc JSON                     (ssr.rs sans base : effective_username, uses_reserved_account,
//!                                      group, auth_present, endpoint, ginan_echo,
//!                                      ginan_orbit_mountpoint, combine_config, compare_ok,
//!                                      is_reserved_account ; {env, caster_host, caster_port, cfg,
//!                                      src, sources, rms, user, host})
//!   ssr_db JSON                       (ssr.rs sur une base : config, sources, set_source_status,
//!                                      store_source_stats, store_source_comparison (heure fixée),
//!                                      set_state, fresh_station_atmo, set_active ; {env, url, ops})
//!   ssr_flux JSON                     (données d'essai : éphémérides et corrections d'un monde
//!                                      simulé, repère annoncé ; réponse : les trames RTCM)
//!   ssr_debut JSON, ssr_phase JSON, ssr_fin
//!                                     (service gnss-ssr, module ssr.rs : un scénario, ses tours de
//!                                      boucle à heure fixée, l'état en mémoire des lecteurs)
//!   ssr_main -                        (le vrai main de gnss-ssr, pour le banc en direct)
//!   survey_days JSON                  (survey::days et Day::fill de toutes les familles)
//!   survey_fetch JSON                 (survey::fetch ; {url, dest})
//!   survey_find JSON                  (survey::find_products ; {dir, download, a, b, final_only})
//!   survey_manual JSON                (survey::manual_products ; {dir, a, b})
//!   survey_assemble JSON              (survey::assemble ; {sum, a, b, antenna, arp, kind, bia})
//!   sim_traj JSON                     (sim_scenarios::Trajectoire pas à pas ; voir scenarios.rs)
//!   sim_alea JSON                     (sim_scenarios::Alea : dérivée et tirages)
//!   sim_parse TEXTE                   (Scenario::parse)
//!   (premier argument post, ppk, record, convert, live ou survey : le vrai main de gnss-ppp ;
//!   lancé par un lien nommé gnss-sim : le vrai main de gnss-sim)
//!
//! Les commandes ginan_* portent leurs paramètres en JSON (hexadécimal) ; un réel y est écrit par
//! ses 64 bits en hexadécimal, `null` pour une colonne NULL.
//!
//! `engine::str_category` et le tri de `engine::ssr_sourcetable` (module privé `api::engine`) sont
//! recopiés à l'identique.

mod leve;
mod live;
mod scenarios;
mod ssr;

use horodate::Horodate;
use rtkc_hub::{archive, ppk};
use std::io::{BufRead, Write};
use std::path::Path;

fn unhex(s: &str) -> Option<Vec<u8>> {
    if s == "-" {
        return Some(Vec::new());
    }
    if !s.len().is_multiple_of(2) {
        return None;
    }
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(s.get(i..i + 2)?, 16).ok())
        .collect()
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn text(s: &str) -> Option<String> {
    String::from_utf8(unhex(s)?).ok()
}

fn ms(t: i64) -> Horodate {
    Horodate::from_timestamp_millis(t).unwrap_or_default()
}

fn sys_of(name: &str) -> Option<gnss_engine::sat::Sys> {
    use gnss_engine::sat::sys_from_letter;
    let c = match name {
        "GPS" => 'G',
        "GLO" => 'R',
        "GAL" => 'E',
        "BDS" => 'C',
        "QZS" => 'J',
        _ => return None,
    };
    sys_from_letter(c)
}

/// rover_ws::accept_gga
fn accept_gga(text: &str) -> Option<String> {
    let t = text.trim();
    if t.len() > 120 || !t.starts_with('$') || !t.contains('*') {
        return None;
    }
    gnss_codec::nmea::parse_gga(t)?;
    Some(format!("{t}\r\n"))
}

/// rinex_portal::gz
fn gz(text: &str) -> Vec<u8> {
    let mut e = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::default());
    let _ = e.write_all(text.as_bytes());
    e.finish().unwrap_or_default()
}

fn rinex(f: &[&str]) -> Option<String> {
    let dir = Path::new(f.get(1)?);
    let mp = f.get(2)?;
    let from = ms(f.get(3)?.parse().ok()?);
    let to = ms(f.get(4)?.parse().ok()?);
    let interval: f64 = f.get(5)?.parse().ok()?;
    let systems: Vec<_> = text(f.get(6)?)?.split(',').filter_map(sys_of).collect();
    let xyz = match *f.get(7)? {
        "-" => None,
        s => {
            let v: Vec<f64> = s.split(',').filter_map(|x| x.parse().ok()).collect();
            (v.len() == 3).then(|| [v[0], v[1], v[2]])
        }
    };
    let req = archive::Request {
        mountpoint: mp.to_string(),
        from,
        to,
        interval_s: interval,
        systems,
        approx_xyz: xyz,
        antenna_type: text(f.get(8)?)?,
        antenna_height_m: 0.0,
        receiver_type: text(f.get(9)?)?,
    };
    let out = f.get(10)?;
    let files = archive::hours(dir, mp, req.from, req.to);
    Some(match archive::build(&files, &req) {
        Err(e) => format!("err {e}"),
        Ok(p) => {
            std::fs::write(format!("{out}.obs"), &p.obs).ok()?;
            std::fs::write(format!("{out}.nav"), &p.nav).ok()?;
            let mut s = format!(
                "ok {} {} {} {}",
                p.epochs,
                p.expected,
                p.ephemerides,
                files.len()
            );
            for (a, b) in &p.gaps {
                s += &format!(" {}:{}", a.timestamp_millis(), b.timestamp_millis());
            }
            s
        }
    })
}

/// Bloc de calcul de rover_ppk::run_job_inner (sans la base de données).
fn ppk_case(f: &[&str]) -> Option<String> {
    let archive_dir = Path::new(f.get(1)?);
    let mp = f.get(2)?;
    let rover_bytes = std::fs::read(f.get(3)?).ok()?;
    let base_pos = [
        f.get(4)?.parse::<f64>().ok()?,
        f.get(5)?.parse::<f64>().ok()?,
        f.get(6)?.parse::<f64>().ok()?,
    ];
    let qv: f64 = f.get(7)?.parse().ok()?;
    let base_receiver = text(f.get(8)?)?;
    let now_s: f64 = f.get(9)?.parse().ok()?;
    let out = f.get(10)?;
    let res = (|| -> anyhow_like::Result<(ppk::Summary, Horodate, Horodate, String)> {
        let rover = ppk::decode_bounded(&rover_bytes, Some(now_s)).map_err(anyhow_like::msg)?;
        let (Some(e0), Some(e1)) = (rover.epochs.first(), rover.epochs.last()) else {
            return Err(anyhow_like::msg(
                "aucune époque d'observation (MSM) dans le journal du rover",
            ));
        };
        let (first, last) = (e0.t.to_unix_utc(), e1.t.to_unix_utc());
        if last - first > 6.0 * 3600.0 {
            return Err(anyhow_like::msg("journal de plus de 6 h"));
        }
        let date = |s: f64| {
            Horodate::from_timestamp(s as i64, 0)
                .ok_or_else(|| anyhow_like::msg("date du journal du rover hors plage"))
        };
        let (from, to) = (date((first - 1.0).floor())?, date((last + 1.0).ceil())?);
        let files = archive::hours(archive_dir, mp, from, to);
        if files.is_empty() {
            return Err(anyhow_like::msg(
                "aucune donnée archivée de la base pour la période du journal",
            ));
        }
        let mut base_bytes = Vec::new();
        for (p, _) in &files {
            base_bytes.extend_from_slice(
                &archive::read_hour(p).map_err(|e| anyhow_like::msg(e.to_string()))?,
            );
        }
        let base = ppk::decode(&base_bytes, Some(first));
        if base.epochs.is_empty() {
            return Err(anyhow_like::msg(
                "aucune époque d'observation de la base dans la période",
            ));
        }
        let mut nav = base.nav;
        nav.merge(&rover.nav);
        let opts = ppk::Options {
            q: qv,
            avoid_gps_l2w_base: gnss_engine::baseline::l2w_unreliable(&base_receiver),
            deadline: None,
            ..Default::default()
        };
        let r = ppk::run(&base.epochs, &rover.epochs, &nav, base_pos, &opts);
        Ok((r.summary, from, to, ppk::csv(&r.epochs)))
    })();
    Some(match res {
        Err(e) => format!("err {e}"),
        Ok((summary, from, to, csv)) => {
            std::fs::write(format!("{out}.csv"), csv).ok()?;
            let sv = serde_json::to_value(&summary).ok()?;
            format!(
                "ok {} {} {}",
                from.timestamp(),
                to.timestamp(),
                serde_json::to_string(&sv).ok()?
            )
        }
    })
}

/// Erreurs textuelles (comme anyhow, affichées par `{e}`), sans dépendance de plus.
mod anyhow_like {
    pub struct Error(pub String);
    impl std::fmt::Display for Error {
        fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
            f.write_str(&self.0)
        }
    }
    pub type Result<T> = std::result::Result<T, Error>;
    pub fn msg(s: impl ToString) -> Error {
        Error(s.to_string())
    }
}

/// engine::str_category (api/engine.rs, module privé) recopiée à l'identique.
fn str_category(s: &ntrip::StrLine) -> &'static str {
    let fmt = s.format.to_ascii_uppercase();
    let msgs: Vec<u16> = s
        .format_details
        .split(',')
        .filter_map(|m| m.trim().split('(').next()?.trim().parse().ok())
        .collect();
    let any = |r: std::ops::RangeInclusive<u16>| msgs.iter().any(|m| r.contains(m));
    if fmt.contains("SSR") || any(1057..=1068) || any(1240..=1270) || msgs.contains(&4076) {
        "ssr"
    } else if any(1071..=1137) || any(1001..=1012) {
        "obs"
    } else if msgs
        .iter()
        .any(|m| matches!(m, 1019 | 1020 | 1041 | 1042 | 1044 | 1045 | 1046))
    {
        "eph"
    } else if msgs.is_empty() && fmt.replace(' ', "").starts_with("RTCM3") {
        "obs"
    } else {
        "autre"
    }
}

/// Flux classés de engine::ssr_sourcetable (corps lu, lignes STR) recopiés à l'identique.
fn streams(body: &str) -> serde_json::Value {
    use serde_json::{json, Value};
    let lines: Vec<ntrip::StrLine> = body.lines().filter_map(ntrip::parse_str_line).collect();
    let mut items: Vec<Value> = lines
        .iter()
        .map(|s| {
            json!({ "mountpoint": s.mountpoint, "identifier": s.identifier, "format": s.format,
                    "messages": s.format_details, "nav_system": s.nav_system, "network": s.network,
                    "country": s.country, "generator": s.generator, "authentication": s.authentication,
                    "category": str_category(s) })
        })
        .collect();
    items.sort_by(|a, b| {
        let rank = |v: &Value| match v["category"].as_str() {
            Some("ssr") => 0,
            Some("eph") => 1,
            Some("obs") => 2,
            _ => 3,
        };
        rank(a)
            .cmp(&rank(b))
            .then_with(|| a["mountpoint"].as_str().cmp(&b["mountpoint"].as_str()))
    });
    Value::Array(items)
}

fn opt_text(s: &str) -> Option<Option<String>> {
    if s == "~" {
        Some(None)
    } else {
        text(s).map(Some)
    }
}

fn set_env(k: &str, v: Option<&str>) {
    match v {
        Some(v) => std::env::set_var(k, v),
        None => std::env::remove_var(k),
    }
}

fn answer(line: &str) -> String {
    let f: Vec<&str> = line.split(' ').collect();
    let r = match f.first().copied().unwrap_or("") {
        "rinex" => rinex(&f),
        "lire" => Some(
            match archive::read_hour(Path::new(f.get(1).unwrap_or(&""))) {
                Ok(b) => format!("ok {}", hex(&b)),
                Err(e) => format!("err {e}"),
            },
        ),
        "gga" => text(f.get(1).unwrap_or(&"")).map(|t| match accept_gga(&t) {
            Some(g) => format!("ok {}", hex(g.as_bytes())),
            None => "none".into(),
        }),
        "gz" => (|| {
            let t = String::from_utf8(std::fs::read(f.get(1)?).ok()?).ok()?;
            let g = gz(&t);
            std::fs::write(f.get(2)?, &g).ok()?;
            Some(format!("ok {}", g.len()))
        })(),
        "crx" => (|| {
            let t = String::from_utf8(std::fs::read(f.get(1)?).ok()?).ok()?;
            Some(
                match gnss_engine::crinex::compress(&t, &text(f.get(2)?)?, &text(f.get(3)?)?) {
                    Ok(c) => {
                        std::fs::write(f.get(4)?, c.as_bytes()).ok()?;
                        format!("ok {}", c.len())
                    }
                    Err(e) => format!("err {e}"),
                },
            )
        })(),
        "qc" => (|| {
            let t = String::from_utf8(std::fs::read(f.get(1)?).ok()?).ok()?;
            let qc = gnss_engine::rinexqc::check_obs(&t);
            let v = serde_json::json!({
                "version": qc.version, "conform": qc.conform, "errors": qc.errors,
                "warnings": qc.warnings, "findings": qc.findings.iter().take(10).collect::<Vec<_>>(),
                "sats": qc.sats.len(), "slips": qc.sats.iter().map(|s| s.slips).sum::<usize>(),
            });
            Some(format!("ok {v}"))
        })(),
        "ppk" => ppk_case(&f),
        "antex" => text(f.get(1).unwrap_or(&"")).map(|p| {
            std::env::set_var("PPP_ANTEX", p);
            let names = rtkc_hub::ppp::load_antex()
                .map(|a| a.receiver_names())
                .unwrap_or_default();
            format!("ok {}", serde_json::json!(names))
        }),
        "str" => text(f.get(1).unwrap_or(&"")).map(|l| match ntrip::parse_str_line(&l) {
            Some(s) => format!(
                "ok {}",
                serde_json::json!([
                    s.mountpoint,
                    s.identifier,
                    s.format,
                    s.format_details,
                    s.nav_system,
                    s.network,
                    s.country,
                    s.generator,
                    s.authentication,
                    str_category(&s)
                ])
            ),
            None => "none".into(),
        }),
        "streams" => text(f.get(1).unwrap_or(&"")).map(|b| format!("ok {}", streams(&b))),
        "frame" => (|| {
            let r = opt_text(f.get(1)?)?;
            let b = opt_text(f.get(2)?)?;
            set_env("REF_FRAME", r.as_deref());
            Some(format!(
                "ok {}",
                rtkc_hub::ppp::frame_of(b.as_deref()).name()
            ))
        })(),
        "reserved" => (|| {
            let u = text(f.get(1)?)?;
            let h = text(f.get(2)?)?;
            let l = opt_text(f.get(3)?)?;
            set_env("SSR_RESERVED_ACCOUNTS", l.as_deref());
            let r = rtkc_hub::ssr::reserved_accounts();
            Some(format!(
                "ok {}",
                rtkc_hub::ssr::is_reserved_account(&u, &h, &r) as u8
            ))
        })(),
        "ginan_pick" => (|| {
            let j = json_arg(f.get(1)?)?;
            let taken: std::collections::HashSet<String> = j["taken"]
                .as_array()?
                .iter()
                .filter_map(|x| x.as_str().map(String::from))
                .collect();
            Some(
                match rtkc_hub::ginan::pick_id(
                    j["identifier"].as_str()?,
                    j["mountpoint"].as_str()?,
                    &taken,
                ) {
                    Some(id) => format!("ok {}", hz(id.as_bytes())),
                    None => "none".into(),
                },
            )
        })(),
        "ginan_sinex" => {
            text(f.get(1).unwrap_or(&"")).map(|a| match rtkc_hub::ginan::sinex_antenna(&a) {
                Some(s) => format!("ok {}", hz(s.as_bytes())),
                None => "none".into(),
            })
        }
        "ginan_station" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ginan_station(&j)),
        "ginan_rendu" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ginan_rendu(&j)),
        "ginan_epoch" => (|| {
            let now = f64::from_bits(u64::from_str_radix(f.get(1)?, 16).ok()?);
            let (t, l) = rtkc_hub::ginan::apriori_epoch(now);
            Some(format!(
                "ok {} {} {}",
                hz(l.as_bytes()),
                t.sec,
                bits(t.frac)
            ))
        })(),
        "ginan_silent" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ginan_silent(&j)),
        "ginan_write" => ginan_write(&f),
        "ppp_calc" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ppp_calc(&j)),
        "ppp_edge" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ppp_edge(&j)),
        "ppp_mean" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ppp_mean(&j)),
        "ppp_db" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ppp_db(&j)),
        "rtk_pair" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| rtk_pair(&j)),
        "rtk_message" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| rtk_message(&j)),
        "rtk_db" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| rtk_db(&j)),
        "hybrid" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| hybrid(&j)),
        "ginan_migrer" => text(f.get(1).unwrap_or(&"")).map(|u| ginan_migrer(&u)),
        "ginan_sync" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ginan_sync(&j)),
        "ssr_calc" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ssr::calc(&j)),
        "ssr_db" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ssr::db(&j)),
        "ssr_flux" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ssr::flux(&j)),
        "ssr_debut" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ssr::debut(&j)),
        "ssr_phase" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| ssr::phase(&j)),
        "ssr_fin" => Some(ssr::fin()),
        "ssr_main" => Some(ssr::main_service()),
        "live_debut" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| live::debut(&j)),
        "live_phase" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| live::phase(&j)),
        "live_fin" => Some(live::fin()),
        "survey_days" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| leve::days(&j)),
        "survey_fetch" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| leve::fetch(&j)),
        "survey_find" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| leve::find(&j)),
        "survey_manual" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| leve::manual(&j)),
        "survey_assemble" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| leve::assemble(&j)),
        "sim_traj" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| scenarios::traj(&j)),
        "sim_alea" => json_arg(f.get(1).unwrap_or(&"")).and_then(|j| scenarios::alea(&j)),
        "sim_parse" => text(f.get(1).unwrap_or(&"")).map(|s| scenarios::parse(&s)),
        _ => None,
    };
    r.unwrap_or_else(|| "skip".into())
}

// ---- ginan ----

fn hz(b: &[u8]) -> String {
    if b.is_empty() {
        "-".into()
    } else {
        hex(b)
    }
}

/// Réel par ses 64 bits ; un NaN calculé s'écrit « nan » quel que soit son signe (seule tolérance
/// du port, `c_port/REGLES.md` § 4 : invisible dans stations.yaml, « NaN », et dans ginan_state, null).
fn bits(x: f64) -> String {
    if x.is_nan() {
        return "nan".into();
    }
    format!("{:016x}", x.to_bits())
}

fn json_arg(h: &str) -> Option<serde_json::Value> {
    serde_json::from_str(&text(h)?).ok()
}

fn f64_of(v: &serde_json::Value) -> Option<Option<f64>> {
    if v.is_null() {
        return Some(None);
    }
    Some(Some(f64::from_bits(
        u64::from_str_radix(v.as_str()?, 16).ok()?,
    )))
}

fn opt_s(v: &serde_json::Value) -> Option<Option<String>> {
    if v.is_null() {
        return Some(None);
    }
    v.as_str().map(|s| Some(s.to_string()))
}

fn base_of(v: &serde_json::Value) -> Option<rtkc_hub::ginan::Base> {
    Some(rtkc_hub::ginan::Base {
        mountpoint: v["mountpoint"].as_str()?.into(),
        origin: v["origin"].as_str()?.into(),
        identifier: v["identifier"].as_str()?.into(),
        ginan_id: opt_s(&v["ginan_id"])?,
        ref_x: f64_of(&v["ref_x"])?,
        ref_y: f64_of(&v["ref_y"])?,
        ref_z: f64_of(&v["ref_z"])?,
        ref_frame: opt_s(&v["ref_frame"])?,
        ref_point: opt_s(&v["ref_point"])?,
        announced_antenna: opt_s(&v["announced_antenna"])?,
        antenna: opt_s(&v["antenna"])?,
        antenna_serial: opt_s(&v["antenna_serial"])?,
        arp_height_m: f64_of(&v["arp_height_m"])?,
        receiver_type: opt_s(&v["receiver_type"])?,
    })
}

fn settings_of(v: &serde_json::Value) -> Option<rtkc_hub::ginan::Settings> {
    Some(rtkc_hub::ginan::Settings {
        ginan_enabled: v["ginan_enabled"].as_bool()?,
        ginan_mountpoint: v["ginan_mountpoint"].as_str()?.into(),
        ginan_password: opt_s(&v["ginan_password"])?,
        ginan_orbit_mountpoint: opt_s(&v["ginan_orbit_mountpoint"])?,
        enabled: v["enabled"].as_bool()?,
        output_mountpoint: v["output_mountpoint"].as_str()?.into(),
        eph_enabled: v["eph_enabled"].as_bool()?,
        eph_mountpoint: v["eph_mountpoint"].as_str()?.into(),
        provider_id: i32::try_from(v["provider_id"].as_i64()?).ok()?,
        solution_id: i32::try_from(v["solution_id"].as_i64()?).ok()?,
    })
}

/// ANTEX lu comme le ferait ppp::load_antex pour un seul fichier (texte UTF-8, parse_antex).
fn atx_of(v: &serde_json::Value) -> Option<Option<gnss_engine::products::Antex>> {
    if v.is_null() {
        return Some(None);
    }
    let t = std::fs::read_to_string(v.as_str()?).ok();
    Some(t.and_then(|t| gnss_engine::products::parse_antex(&t).ok()))
}

fn now_of(v: &serde_json::Value) -> Option<f64> {
    Some(f64::from_bits(u64::from_str_radix(v.as_str()?, 16).ok()?))
}

fn station_line(s: &rtkc_hub::ginan::Station) -> String {
    format!(
        "{} {} {} {} {} {} {}",
        hz(s.id.as_bytes()),
        hz(s.mountpoint.as_bytes()),
        hz(s.antenna_type.as_bytes()),
        s.receiver_type
            .as_deref()
            .map(|r| hz(r.as_bytes()))
            .unwrap_or_else(|| "~".into()),
        bits(s.apriori_itrf2020[0]),
        bits(s.apriori_itrf2020[1]),
        bits(s.apriori_itrf2020[2])
    )
}

fn ginan_station(j: &serde_json::Value) -> Option<String> {
    set_env("REF_FRAME", opt_s(&j["ref_frame"])?.as_deref());
    let atx = atx_of(&j["atx"])?;
    let (t, _) = rtkc_hub::ginan::apriori_epoch(now_of(&j["now"])?);
    let b = base_of(&j["base"])?;
    Some(match rtkc_hub::ginan::station(&b, atx.as_ref(), t) {
        Ok(s) => format!("ok {}", station_line(&s)),
        Err(e) => format!("err {}", hz(e.as_bytes())),
    })
}

/// Comme la boucle de ginan::sync : stations et bases écartées, puis les deux fichiers.
fn ginan_rendu(j: &serde_json::Value) -> Option<String> {
    use rtkc_hub::ginan;
    set_env("REF_FRAME", opt_s(&j["ref_frame"])?.as_deref());
    let atx = atx_of(&j["atx"])?;
    let (t, label) = ginan::apriori_epoch(now_of(&j["now"])?);
    let s = settings_of(&j["settings"])?;
    let mut stations = Vec::new();
    let mut skipped = Vec::new();
    for b in j["bases"].as_array()? {
        let b = base_of(b)?;
        match ginan::station(&b, atx.as_ref(), t) {
            Ok(st) => stations.push(st),
            Err(reason) => skipped.push(ginan::Skipped {
                mountpoint: b.mountpoint.clone(),
                reason,
            }),
        }
    }
    let y = ginan::render_stations(&s, j["caster"].as_str()?, &stations, &skipped, &label);
    let secret = match s.ginan_password.as_deref().filter(|p| !p.is_empty()) {
        Some(pw) => hz(ginan::render_secret(pw).as_bytes()),
        None => "~".into(),
    };
    let orbit = match s.orbit_mountpoint() {
        Some(m) => hz(m.as_bytes()),
        None => "~".into(),
    };
    let (p, sol) = s.stream_ids();
    Some(format!(
        "ok {} {} {} {} {} {}",
        hz(label.as_bytes()),
        hz(y.as_bytes()),
        secret,
        orbit,
        p,
        sol
    ))
}

fn instant_of(v: &serde_json::Value) -> Option<Option<horodate::Horodate>> {
    if v.is_null() {
        return Some(None);
    }
    let a = v.as_array()?;
    let s = a.first()?.as_i64()?;
    let n = u32::try_from(a.get(1)?.as_i64()?).ok()?;
    Horodate::from_timestamp(s, n).map(Some)
}

fn ginan_silent(j: &serde_json::Value) -> Option<String> {
    let st = rtkc_hub::ginan::Stream {
        live: j["live"].as_bool()?,
        last_seen: instant_of(&j["last_seen"])?,
        ..Default::default()
    };
    let first = instant_of(&j["first_written"])?;
    let now = instant_of(&j["now"])??;
    let n = usize::try_from(j["n"].as_u64()?).ok()?;
    Some(format!(
        "ok {}",
        rtkc_hub::ginan::silent(&st, first, n, now) as u8
    ))
}

fn ginan_write(f: &[&str]) -> Option<String> {
    let path = text(f.get(1)?)?;
    let content = text(f.get(2)?)?;
    let mode = u32::from_str_radix(f.get(3)?, 8).ok()?;
    Some(
        match rtkc_hub::ginan::write_if_changed(Path::new(&path), &content, mode) {
            Ok(c) => format!("ok {}", c as u8),
            Err(e) => format!("err {}", hz(e.to_string().as_bytes())),
        },
    )
}

// ---- ppp ----

fn v3(v: &serde_json::Value) -> Option<[f64; 3]> {
    let a = v.as_array()?;
    Some([now_of(a.first()?)?, now_of(a.get(1)?)?, now_of(a.get(2)?)?])
}

fn bits3(p: &[f64; 3]) -> String {
    format!("{} {} {}", bits(p[0]), bits(p[1]), bits(p[2]))
}

fn sol_of(v: &serde_json::Value) -> Option<gnss_engine::ppp::Solution> {
    let u = |k: &str| v[k].as_u64();
    let ar = if v["ar"].is_null() {
        None
    } else {
        Some(serde_json::from_value::<gnss_engine::ar::ArSummary>(v["ar"].clone()).ok()?)
    };
    Some(gnss_engine::ppp::Solution {
        t: gnss_engine::time::Epoch::from_unix_utc(now_of(&v["t"])?),
        pos: v3(&v["pos"])?,
        cov: [[0.0; 3]; 3],
        sigma_enu: v3(&v["sigma"])?,
        ztd_wet: now_of(&v["ztd_wet"])?,
        ztd_sigma: 0.0,
        zhd: 0.0,
        clk: Vec::new(),
        n_sat: usize::try_from(u("n_sat")?).ok()?,
        n_obs: usize::try_from(u("n_obs")?).ok()?,
        n_rejected: usize::try_from(u("n_rejected")?).ok()?,
        rms_code: now_of(&v["rms_code"])?,
        rms_phase: now_of(&v["rms_phase"])?,
        epochs: u("epochs")?,
        fixed: v["fixed"].as_bool()?,
        ratio: now_of(&v["ratio"])?,
        sats: Vec::new(),
        ar,
    })
}

fn ppp_calc(j: &serde_json::Value) -> Option<String> {
    use rtkc_hub::ppp;
    set_env("REF_FRAME", opt_s(&j["env"])?.as_deref());
    let stored = opt_s(&j["ref_point"])?;
    let announced = opt_s(&j["announced"])?;
    let atx = atx_of(&j["atx"])?;
    let model = atx.as_ref().and_then(|a| {
        a.receiver(
            j["antenna"].as_str().unwrap_or(""),
            j["serial"].as_str().unwrap_or(""),
        )
    });
    let height = f64_of(&j["height"])?;
    let rp = ppp::ref_point_of(stored.as_deref(), announced.as_deref());
    let pos = v3(&j["pos"])?;
    let sol = sol_of(&j["sol"])?;
    let from = ppp::frame_of(opt_s(&j["from"])?.as_deref());
    let to = ppp::frame_of(opt_s(&j["to"])?.as_deref());
    let changed = ppp::change_frame(&pos, from, to, sol.t);
    let itrf = sol.pos;
    let t = sol.t;
    let solid = ppp::solid_fix(&sol);
    let status = ppp::status_of(&sol);
    let in_frame = ppp::to_frame(sol, to);
    let mism = ppp::frame_mismatch(&v3(&j["declared"])?, &in_frame.pos, to, &itrf, t);
    Some(format!(
        "ok {} {} {} {} {} {} {} {} {} {} {} {}",
        rp.name(),
        hz(rp.label().as_bytes()),
        u8::from(ppp::is_null_antenna(announced.as_deref())),
        ppp::arp_to_point_enu(rp, model, height)
            .map(|d| bits3(&d))
            .unwrap_or_else(|| "~".into()),
        bits3(&ppp::shift_enu(&pos, &v3(&j["d"])?)),
        bits3(&changed),
        to.name(),
        bits3(&in_frame.pos),
        mism.unwrap_or("~"),
        u8::from(solid),
        status,
        bits3(&ppp::offset_enu(&pos, &v3(&j["ref"])?)),
    ))
}

fn ppp_edge(j: &serde_json::Value) -> Option<String> {
    let mut e = rtkc_hub::ppp::LiveEdge::default();
    let mut out = Vec::new();
    for x in j.as_array()? {
        let late = e.late(now_of(x.get(0)?)?, now_of(x.get(1)?)?);
        out.push(format!("{}:{}", u8::from(late), bits(e.lag_s)));
    }
    Some(format!("ok {} {}", out.join(","), e.skipped))
}

fn ppp_mean(j: &serde_json::Value) -> Option<String> {
    let mut m = rtkc_hub::ppp::Mean::default();
    for x in j.as_array()? {
        m.push(&v3(x)?);
    }
    Some(format!(
        "ok {} {}",
        m.value().map(|v| bits3(&v)).unwrap_or_else(|| "~".into()),
        m.n
    ))
}

fn feed_of(v: &serde_json::Value) -> Option<rtkc_hub::ppp::FeedInfo> {
    let u = |k: &str| v[k].as_u64();
    Some(rtkc_hub::ppp::FeedInfo {
        frames: u("frames")?,
        ephemerides: u("ephemerides")?,
        msm: u("msm")?,
        epochs: u("epochs")?,
        processed: u("processed")?,
        errors: u("errors")?,
        last_error: opt_s(&v["last_error"])?,
        ssr_sats: usize::try_from(u("ssr_sats")?).ok()?,
        ssr_messages: u("ssr_messages")?,
        provider: v["provider"].as_str()?.to_string(),
        antenna_model: opt_s(&v["antenna_model"])?,
        point: opt_s(&v["point"])?,
        late: u("late")?,
        lag_s: now_of(&v["lag_s"])?,
    })
}

fn atmo_of(v: &serde_json::Value) -> Option<gnss_engine::atmo::StationAtmo> {
    Some(gnss_engine::atmo::StationAtmo {
        station: v["station"].as_str()?.to_string(),
        pos: gnss_engine::models::Geodetic {
            lat: now_of(&v["lat"])?,
            lon: now_of(&v["lon"])?,
            h: now_of(&v["h"])?,
        },
        t: gnss_engine::time::Epoch::from_unix_utc(now_of(&v["t"])?),
        zhd: now_of(&v["zhd"])?,
        zwd: now_of(&v["zwd"])?,
        zwd_sigma: now_of(&v["zwd_sigma"])?,
        slants: serde_json::from_value(v["slants"].clone()).ok()?,
    })
}

fn target_line(t: &rtkc_hub::ppp::Target) -> String {
    let o = |s: &Option<String>| {
        s.as_deref()
            .map(|x| hz(x.as_bytes()))
            .unwrap_or_else(|| "~".into())
    };
    let f = |x: Option<f64>| x.map(bits).unwrap_or_else(|| "~".into());
    format!(
        "{} {} {} {} {} {} {} {} {} {} {} {} {} {}",
        hz(t.mountpoint.as_bytes()),
        hz(t.origin.as_bytes()),
        f(t.ref_x),
        f(t.ref_y),
        f(t.ref_z),
        o(&t.antenna),
        o(&t.antenna_serial),
        o(&t.ref_frame),
        o(&t.announced_antenna),
        o(&t.ref_point),
        f(t.arp_height_m),
        t.ref_point().name(),
        t.reference()
            .map(|r| bits3(&r))
            .unwrap_or_else(|| "~".into()),
        t.frame().name()
    )
}

async fn ppp_op(pool: &sqlx::PgPool, op: &serde_json::Value) -> Option<String> {
    use rtkc_hub::ppp;
    let mp = || op["mp"].as_str().map(str::to_string);
    Some(match op["op"].as_str()? {
        "settings" => match ppp::settings(pool).await {
            Ok(s) => format!("ok {}", serde_json::to_string(&s).ok()?),
            Err(_) => "err".into(),
        },
        "targets" => match ppp::targets(pool).await {
            Ok(t) => format!(
                "ok {}",
                t.iter().map(target_line).collect::<Vec<_>>().join(";")
            ),
            Err(_) => "err".into(),
        },
        "status" => {
            ppp::set_status(
                pool,
                &mp()?,
                op["status"].as_str()?,
                opt_s(&op["detail"])?.as_deref(),
            )
            .await;
            "ok".into()
        }
        "store" => {
            let sol = sol_of(&op["sol"])?;
            let reference = if op["reference"].is_null() {
                None
            } else {
                Some(v3(&op["reference"])?)
            };
            let mean = ppp::Mean {
                sum: v3(&op["mean"]["sum"])?,
                n: op["mean"]["n"].as_i64()?,
            };
            let age = f64_of(&op["age"])?;
            let feed = feed_of(&op["feed"])?;
            let ssr = op["ssr"].as_str()?.to_string();
            match ppp::store_solution(
                pool,
                &mp()?,
                &sol,
                reference,
                &mean,
                &ssr,
                age,
                &feed,
                op["log"].as_bool()?,
            )
            .await
            {
                Ok(()) => "ok".into(),
                Err(_) => "err".into(),
            }
        }
        "offset" => {
            let sol = sol_of(&op["sol"])?;
            let reference = if op["reference"].is_null() {
                None
            } else {
                Some(v3(&op["reference"])?)
            };
            let hint = opt_s(&op["hint"])?;
            ppp::check_offset(
                pool,
                &mp()?,
                &sol,
                reference,
                now_of(&op["warn"])?,
                hint.as_deref(),
            )
            .await;
            "ok".into()
        }
        "adopt" => match ppp::adopt_reference(pool, &mp()?, op["min_n"].as_i64()?).await {
            Ok(Some((p, n))) => format!("ok {} {n}", bits3(&p)),
            Ok(None) => "none".into(),
            Err(_) => "err".into(),
        },
        "atmo" => match ppp::store_atmo(pool, &atmo_of(&op["atmo"])?).await {
            Ok(()) => "ok".into(),
            Err(_) => "err".into(),
        },
        _ => return None,
    })
}

/// Opérations de ppp.rs sur une base, dans l'ordre ; une réponse par opération (« skip » si
/// l'opération ne se lit pas).
fn ppp_db(j: &serde_json::Value) -> Option<String> {
    set_env("REF_FRAME", opt_s(&j["ref_frame"])?.as_deref());
    let url = j["url"].as_str()?.to_string();
    let ops = j["ops"].as_array()?.clone();
    let rt = runtime().ok()?;
    rt.block_on(async {
        let pool = rtkc_hub::db::connect(&url, 2).await.ok()?;
        let mut out = Vec::new();
        for op in &ops {
            let r = ppp_op(&pool, op).await.unwrap_or_else(|| "skip".into());
            out.push(hz(r.as_bytes()));
        }
        pool.close().await;
        Some(format!("ok {}", out.join(" ")))
    })
}

// ---- rtk et hybrid ----

/// Heure du Rust fixée (ms) : lue par tools/heure_figee.c (LD_PRELOAD).
fn fix_now(ms: Option<i64>) {
    set_env("MH_HEURE_FIGEE_MS", ms.map(|m| m.to_string()).as_deref());
}

fn rtk_pair(j: &serde_json::Value) -> Option<String> {
    let t = gnss_engine::time::Epoch {
        sec: j["sec"].as_i64()?,
        frac: now_of(&j["frac"])?,
    };
    Some(match rtkc_hub::rtk::pair_key(&t) {
        Some(k) => format!("ok {k}"),
        None => "none".into(),
    })
}

fn rtk_message(j: &serde_json::Value) -> Option<String> {
    use gnss_engine::motion::Culprit;
    let base = j["base"].as_str()?.to_string();
    let reference = j["reference"].as_str()?.to_string();
    let c = match j["culprit"].as_str()? {
        "base" => Culprit::Base(base.clone()),
        "reference" => Culprit::Reference(reference.clone()),
        _ => Culprit::Either {
            base: base.clone(),
            reference: reference.clone(),
        },
    };
    let (who, msg) = rtkc_hub::rtk::motion_message(&c, (&base, &reference), v3(&j["jump"])?);
    Some(format!("ok {} {}", hz(who.as_bytes()), hz(msg.as_bytes())))
}

fn rtk_target_of(v: &serde_json::Value) -> Option<rtkc_hub::rtk::RtkTarget> {
    Some(rtkc_hub::rtk::RtkTarget {
        mountpoint: v["mountpoint"].as_str()?.to_string(),
        origin: "local".into(),
        ref_x: f64_of(&v["ref"][0])?,
        ref_y: f64_of(&v["ref"][1])?,
        ref_z: f64_of(&v["ref"][2])?,
        reference: opt_s(&v["reference"])?,
        reference_x: None,
        reference_y: None,
        reference_z: None,
        baseline_km: f64_of(&v["baseline_km"])?,
        rank: if v["rank"].is_null() {
            None
        } else {
            Some(v["rank"].as_i64()?)
        },
        antenna: None,
        antenna_serial: None,
        reference_antenna: None,
        reference_antenna_serial: None,
        receiver_model: None,
        reference_receiver_model: None,
        ref_frame: None,
        reference_ref_frame: None,
        announced_antenna: None,
        reference_announced_antenna: None,
        ref_point: None,
        reference_ref_point: None,
        arp_height_m: None,
        reference_arp_height_m: None,
    })
}

fn rtk_target_line(t: &rtkc_hub::rtk::RtkTarget) -> String {
    let o = |s: &Option<String>| {
        s.as_deref()
            .map(|x| hz(x.as_bytes()))
            .unwrap_or_else(|| "~".into())
    };
    let f = |x: Option<f64>| x.map(bits).unwrap_or_else(|| "~".into());
    let p = |x: Option<[f64; 3]>| x.map(|r| bits3(&r)).unwrap_or_else(|| "~".into());
    format!(
        "{} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {}",
        hz(t.mountpoint.as_bytes()),
        hz(t.origin.as_bytes()),
        f(t.ref_x),
        f(t.ref_y),
        f(t.ref_z),
        o(&t.reference),
        f(t.reference_x),
        f(t.reference_y),
        f(t.reference_z),
        f(t.baseline_km),
        t.rank.map(|r| r.to_string()).unwrap_or_else(|| "~".into()),
        o(&t.antenna),
        o(&t.antenna_serial),
        o(&t.reference_antenna),
        o(&t.reference_antenna_serial),
        o(&t.receiver_model),
        o(&t.reference_receiver_model),
        o(&t.ref_frame),
        o(&t.reference_ref_frame),
        o(&t.announced_antenna),
        o(&t.reference_announced_antenna),
        o(&t.ref_point),
        o(&t.reference_ref_point),
        f(t.arp_height_m),
        f(t.reference_arp_height_m),
        t.frame().name(),
        t.reference_frame().name(),
        t.point().name(),
        t.reference_point().name(),
        p(t.declared()),
        p(t.reference_pos()),
        u8::from(t.is_primary()),
        "."
    )
}

async fn rtk_op(pool: &sqlx::PgPool, op: &serde_json::Value) -> Option<String> {
    use rtkc_hub::rtk;
    fix_now(op["now_ms"].as_i64());
    Some(match op["op"].as_str()? {
        "targets" => match rtk::targets(pool).await {
            Ok(t) => format!(
                "ok {}",
                t.iter().map(rtk_target_line).collect::<Vec<_>>().join(";")
            ),
            Err(_) => "err".into(),
        },
        "status" => {
            rtk::set_status(
                pool,
                &rtk_target_of(&op["target"])?,
                op["status"].as_str()?,
                opt_s(&op["detail"])?.as_deref(),
            )
            .await;
            "ok".into()
        }
        "store" => {
            let mean = rtkc_hub::ppp::Mean {
                sum: v3(&op["mean"]["sum"])?,
                n: op["mean"]["n"].as_i64()?,
            };
            let c = rtk::RtkCounters {
                n_epochs: op["counters"]["n_epochs"].as_i64()?,
                n_fixed: op["counters"]["n_fixed"].as_i64()?,
                signals: op["counters"]["signals"].as_str()?.to_string(),
            };
            match rtk::store_solution(
                pool,
                &rtk_target_of(&op["target"])?,
                &sol_of(&op["sol"])?,
                v3(&op["reference_used"])?,
                &mean,
                &c,
                op["log"].as_bool()?,
            )
            .await
            {
                Ok(()) => "ok".into(),
                Err(_) => "err".into(),
            }
        }
        "antennas" => {
            rtk::set_antennas(pool, &rtk_target_of(&op["target"])?, op["note"].as_str()?).await;
            "ok".into()
        }
        "prune" => {
            let mut keep = Vec::new();
            for k in op["keep"].as_array()? {
                keep.push((k[0].as_str()?.to_string(), k[1].as_str()?.to_string()));
            }
            rtk::prune_links(pool, &keep).await;
            "ok".into()
        }
        "motion" => {
            rtk::motion_detected(
                pool,
                op["base"].as_str()?,
                op["reference"].as_str()?,
                v3(&op["jump"])?,
                op["now_ms"].as_i64()?,
            )
            .await;
            "ok".into()
        }
        "cleared" => {
            rtk::motion_cleared(pool, op["base"].as_str()?, op["reference"].as_str()?).await;
            "ok".into()
        }
        "network" => match rtk::run_network(pool, now_of(&op["warn"])?).await {
            Ok(s) => format!("ok {}", serde_json::to_string(&s).ok()?),
            Err(_) => "err".into(),
        },
        _ => return None,
    })
}

/// Opérations de rtk.rs sur une base, dans l'ordre (mouvements gardés d'une commande à l'autre,
/// comme dans un processus gnss-ppp).
fn rtk_db(j: &serde_json::Value) -> Option<String> {
    set_env("REF_FRAME", opt_s(&j["ref_frame"])?.as_deref());
    let url = j["url"].as_str()?.to_string();
    let ops = j["ops"].as_array()?.clone();
    let rt = runtime().ok()?;
    let r = rt.block_on(async {
        let pool = rtkc_hub::db::connect(&url, 2).await.ok()?;
        let mut out = Vec::new();
        for op in &ops {
            let r = rtk_op(&pool, op).await.unwrap_or_else(|| "skip".into());
            out.push(hz(r.as_bytes()));
        }
        pool.close().await;
        Some(format!("ok {}", out.join(" ")))
    });
    fix_now(None);
    r
}

fn branch_of(v: &serde_json::Value) -> Option<gnss_engine::hybrid::Branch> {
    use gnss_engine::hybrid::Kind;
    let c = v["cov"].as_array()?;
    let mut cov = [[0.0; 3]; 3];
    for (k, x) in c.iter().enumerate().take(9) {
        cov[k / 3][k % 3] = now_of(x)?;
    }
    let ar = if v["ar"].is_null() {
        None
    } else {
        Some(gnss_engine::ar::ArSummary {
            fixed: v["ar"]["fixed"].as_bool()?,
            n_fixed: usize::try_from(v["ar"]["n_fixed"].as_u64()?).ok()?,
            n_candidates: usize::try_from(v["ar"]["n_candidates"].as_u64()?).ok()?,
            ..Default::default()
        })
    };
    let s = gnss_engine::ppp::Solution {
        t: gnss_engine::time::Epoch {
            sec: v["sec"].as_i64()?,
            frac: now_of(&v["frac"])?,
        },
        pos: v3(&v["pos"])?,
        cov,
        sigma_enu: [0.0; 3],
        ztd_wet: 0.0,
        ztd_sigma: 0.0,
        zhd: 0.0,
        clk: Vec::new(),
        n_sat: 0,
        n_obs: 0,
        n_rejected: 0,
        rms_code: 0.0,
        rms_phase: 0.0,
        epochs: 0,
        fixed: v["fixed"].as_bool()?,
        ratio: 0.0,
        sats: Vec::new(),
        ar,
    };
    let kind = if v["kind"].as_str()? == "rtk" {
        Kind::Rtk
    } else {
        Kind::Ppp
    };
    let frame = rtkc_hub::ppp::frame_of(opt_s(&v["frame"])?.as_deref());
    Some(rtkc_hub::hybrid::HybridHub::branch(kind, &s, frame))
}

fn step_line(s: &rtkc_hub::hybrid::Step) -> String {
    let o = |x: Option<i64>| x.map(|v| v.to_string()).unwrap_or_else(|| "~".into());
    let f = |x: Option<f64>| x.map(bits).unwrap_or_else(|| "~".into());
    let out = match &s.result {
        Ok(o) => format!(
            "{} {} {} {} {} {}",
            bits3(&o.pos),
            o.cov
                .iter()
                .flatten()
                .map(|x| bits(*x))
                .collect::<Vec<_>>()
                .join(","),
            f(o.omega_rtk),
            f(o.score),
            bits(o.threshold),
            o.frame
        ),
        Err(_) => "-".into(),
    };
    format!(
        "{} {} {} {} {} {} {} {} {} {} {} {} {} {}",
        hz(s.mountpoint.as_bytes()),
        s.mode(),
        hz(s.detail().as_bytes()),
        s.t.sec,
        bits(s.t.frac),
        s.rtk_reference
            .as_deref()
            .map(|x| hz(x.as_bytes()))
            .unwrap_or_else(|| "~".into()),
        s.counters.n_fused,
        s.counters.n_single,
        s.counters.n_inconsistent,
        s.counters.n_refused,
        o(s.last_fused_ms),
        o(s.inconsistent_since_ms),
        u8::from(s.log),
        out
    )
}

/// HybridHub neuf, puis les événements dans l'ordre ; chaque Step rendu, et écrit si `store`.
fn hybrid(j: &serde_json::Value) -> Option<String> {
    use rtkc_hub::hybrid::HybridHub;
    set_env("REF_FRAME", opt_s(&j["ref_frame"])?.as_deref());
    let url = opt_s(&j["url"])?;
    let events = j["events"].as_array()?.clone();
    let rt = runtime().ok()?;
    let r = rt.block_on(async {
        let pool = match &url {
            Some(u) => Some(rtkc_hub::db::connect(u, 2).await.ok()?),
            None => None,
        };
        let hub = HybridHub::default();
        let mut out = Vec::new();
        for e in &events {
            let now = e["now_ms"].as_i64();
            fix_now(now);
            let r = (async {
                Some(match e["op"].as_str()? {
                    "rtk" => {
                        hub.on_rtk(
                            e["mp"].as_str()?,
                            e["reference"].as_str()?,
                            branch_of(&e["branch"])?,
                        );
                        "ok".to_string()
                    }
                    "reset" => {
                        hub.reset(e["mp"].as_str()?);
                        "ok".to_string()
                    }
                    "ppp" => match hub.on_ppp(e["mp"].as_str()?, branch_of(&e["branch"])?, now?) {
                        None => "none".to_string(),
                        Some(step) => {
                            let mut r = format!("ok {}", step_line(&step));
                            if let (Some(p), true) = (&pool, e["store"].as_bool()?) {
                                let declared = if e["declared"].is_null() {
                                    None
                                } else {
                                    Some(v3(&e["declared"])?)
                                };
                                let w = rtkc_hub::hybrid::store(p, &step, declared).await;
                                r.push_str(if w.is_ok() { " stored" } else { " err" });
                            }
                            r
                        }
                    },
                    _ => return None,
                })
            })
            .await
            .unwrap_or_else(|| "skip".into());
            out.push(hz(r.as_bytes()));
        }
        if let Some(p) = pool {
            p.close().await;
        }
        Some(format!("ok {}", out.join(" ")))
    });
    fix_now(None);
    r
}

fn runtime() -> Result<tokio::runtime::Runtime, String> {
    tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .map_err(|e| e.to_string())
}

async fn migrer(url: &str) -> Result<(), String> {
    let pool = rtkc_hub::db::connect(url, 2)
        .await
        .map_err(|e| format!("{e:#}"))?;
    let r = rtkc_hub::db::migrate(&pool)
        .await
        .map_err(|e| format!("{e:#}"));
    pool.close().await;
    r
}

fn ginan_migrer(url: &str) -> String {
    match runtime().and_then(|rt| rt.block_on(migrer(url))) {
        Ok(()) => "ok".into(),
        Err(e) => format!("err {}", hz(e.as_bytes())),
    }
}

/// ginan::sync une fois, comme la boucle de bin/gnss_ssr.rs (ANTEX, HUB_GINAN_DIR, adresse du caster).
fn ginan_sync(j: &serde_json::Value) -> Option<String> {
    set_env("REF_FRAME", opt_s(&j["ref_frame"])?.as_deref());
    let url = j["url"].as_str()?.to_string();
    let dir = opt_s(&j["dir"])?;
    let caster = j["caster"].as_str()?.to_string();
    let atx = atx_of(&j["atx"])?;
    let now = now_of(&j["now"])?;
    let managed = j["managed"].as_bool()?;
    let rt = match runtime() {
        Ok(rt) => rt,
        Err(e) => return Some(format!("err {}", hz(e.as_bytes()))),
    };
    Some(rt.block_on(async {
        let pool = match rtkc_hub::db::connect(&url, 2).await {
            Ok(p) => p,
            Err(e) => return format!("err {}", hz(format!("{e:#}").as_bytes())),
        };
        let r = rtkc_hub::ginan::sync(
            &pool,
            dir.as_deref().map(Path::new),
            &caster,
            atx.as_ref(),
            now,
            managed,
        )
        .await;
        pool.close().await;
        match r {
            Ok(r) => match serde_json::to_string(&r) {
                Ok(t) => format!("ok {}", hz(t.as_bytes())),
                Err(e) => format!("err {}", hz(e.to_string().as_bytes())),
            },
            Err(e) => format!("err {}", hz(format!("{e:#}").as_bytes())),
        }
    }))
}

fn main() {
    // Appelé par un lien nommé gnss-sim : le vrai main de gnss-sim.
    if std::env::args()
        .next()
        .is_some_and(|a0| Path::new(&a0).file_name().is_some_and(|n| n == "gnss-sim"))
    {
        leve::sim::lancer();
    }
    // Appelé comme gnss-ppp (`hub-gnss-oracle post …`) : le vrai main de gnss-ppp.
    if let Some(c) = std::env::args().nth(1) {
        if matches!(
            c.as_str(),
            "post" | "ppk" | "record" | "convert" | "live" | "survey"
        ) {
            leve::cli::lancer();
        }
    }
    let stdin = std::io::stdin();
    let mut out = std::io::stdout().lock();
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        let _ = writeln!(out, "{}", answer(line.trim_end()));
        let _ = out.flush();
    }
}
