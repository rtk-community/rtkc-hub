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
//!
//! `engine::str_category` et le tri de `engine::ssr_sourcetable` (module privé `api::engine`) sont
//! recopiés à l'identique.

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
    let systems: Vec<_> = text(f.get(6)?)?
        .split(',')
        .filter_map(sys_of)
        .collect();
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
            base_bytes.extend_from_slice(&archive::read_hour(p).map_err(|e| anyhow_like::msg(e.to_string()))?);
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
        "lire" => Some(match archive::read_hour(Path::new(f.get(1).unwrap_or(&""))) {
            Ok(b) => format!("ok {}", hex(&b)),
            Err(e) => format!("err {e}"),
        }),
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
                serde_json::json!([s.mountpoint, s.identifier, s.format, s.format_details,
                    s.nav_system, s.network, s.country, s.generator, s.authentication, str_category(&s)])
            ),
            None => "none".into(),
        }),
        "streams" => text(f.get(1).unwrap_or(&"")).map(|b| format!("ok {}", streams(&b))),
        "frame" => (|| {
            let r = opt_text(f.get(1)?)?;
            let b = opt_text(f.get(2)?)?;
            set_env("REF_FRAME", r.as_deref());
            Some(format!("ok {}", rtkc_hub::ppp::frame_of(b.as_deref()).name()))
        })(),
        "reserved" => (|| {
            let u = text(f.get(1)?)?;
            let h = text(f.get(2)?)?;
            let l = opt_text(f.get(3)?)?;
            set_env("SSR_RESERVED_ACCOUNTS", l.as_deref());
            let r = rtkc_hub::ssr::reserved_accounts();
            Some(format!("ok {}", rtkc_hub::ssr::is_reserved_account(&u, &h, &r) as u8))
        })(),
        _ => None,
    };
    r.unwrap_or_else(|| "skip".into())
}

fn main() {
    let stdin = std::io::stdin();
    let mut out = std::io::stdout().lock();
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        let _ = writeln!(out, "{}", answer(line.trim_end()));
        let _ = out.flush();
    }
}
