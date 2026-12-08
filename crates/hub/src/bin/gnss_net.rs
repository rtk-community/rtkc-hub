//! gnss-net : le cœur réseau hors ligne, sur fichiers (chantier C-4, étape 3,
//! `docs/rtk-reseau.md`).
//!
//! Lit un RINEX 3 d'observations par base, les éphémérides radiodiffusées et les coordonnées
//! publiées des bases ; fait tourner `gnss_engine::netrtk` (voie large, voie étroite, fermeture
//! des triangles, corrections) ; écrit un bilan JSON : par liaison, par triangle, coût du calcul
//! et, si la vérité du simulateur est fournie, écarts à cette vérité.
//!
//!   gnss-net --dir <dossier> [options]
//!   gnss-net --obs <rinex> --obs <rinex> … --nav <nav> --coords <csv> [options]
//!
//!   --dir <dossier>     dossier de `gnss-sim network` : tous les `*.obs`, `brdc.nav`,
//!                       `coordonnees.csv`, et `truth.json` s'il existe
//!   --obs <fichier>     RINEX 3 d'observations d'une base (répétable)
//!   --nav <fichier>     éphémérides radiodiffusées (répétable)
//!   --coords <csv>      coordonnées des repères : lignes « station,x,y,z » (ECEF, m). Une base
//!                       qui n'y est pas est écartée (`--approx` : prendre la position approchée
//!                       de son en-tête, pour un essai seulement)
//!   --atx <fichier>     calibrations d'antennes (appliquées si toutes les bases en ont une)
//!   --truth <json>      vérité du simulateur (`truth.json`)
//!   --max-km <km>       longueur maximale d'une liaison (défaut : 100)
//!   --elev <degrés>     masque d'élévation (défaut : 10)
//!   --systems G,E       constellations (défaut : G,E)
//!   --start <s> --end <s>   fenêtre, en secondes GPS depuis le 6/01/1980
//!   --json <fichier>    bilan (défaut : sortie standard)
//!   --corrections <csv> corrections de chaque époque, en double différence, par liaison
//!
//! Code de sortie : 0, ou 1 si la vérité est fournie et qu'un entier est faux ou qu'un triangle
//! ne ferme pas (l'essai d'acceptation du simulateur).

use gnss_engine::eph::NavStore;
use gnss_engine::models::Geodetic;
use gnss_engine::netrtk::{L2Code, L2Tracked, NetConfig, NetCore, NetStation, Stage, TruthStats};
use gnss_engine::obs::EpochObs;
use gnss_engine::products::{parse_antex, parse_rinex_nav, parse_rinex_obs, Antex, RinexObs};
use gnss_engine::sat::{sys_from_letter, sys_letter, Sys};
use gnss_engine::simnet::NetworkTruth;
use gnss_engine::time::Epoch;
use rtkc_hub::textfile::read_lossy;
use serde_json::json;
use std::collections::BTreeMap;
use std::fmt::Write as _;
use std::path::{Path, PathBuf};

const USAGE: &str = "usage : gnss-net --dir <dossier> | --obs <rinex>… --nav <nav> --coords <csv> \
[--approx] [--atx <f>] [--truth <json>] [--max-km <km>] [--elev <deg>] [--systems G,E] \
[--start <s> --end <s>] [--l2 declare|suivi] [--json <f>] [--corrections <csv>]";

#[derive(Debug, Default, Clone, PartialEq)]
struct Args {
    obs: Vec<String>,
    nav: Vec<String>,
    coords: Option<String>,
    approx: bool,
    atx: Option<String>,
    truth: Option<String>,
    max_km: Option<f64>,
    elev: Option<f64>,
    systems: Option<String>,
    start: Option<f64>,
    end: Option<f64>,
    /// Règle du code GPS L2 : un code déclaré pour le réseau, ou par base d'après les satellites
    /// suivis (défaut : celle du moteur).
    l2_by_tracking: Option<bool>,
    json: Option<String>,
    corrections: Option<String>,
}

fn parse_args(a: &[String]) -> anyhow::Result<Args> {
    let mut p = Args::default();
    let mut dir: Option<String> = None;
    let mut i = 0;
    let number = |name: &str, v: &str| -> anyhow::Result<f64> {
        v.parse::<f64>()
            .ok()
            .filter(|x| x.is_finite())
            .ok_or_else(|| anyhow::anyhow!("{name} : nombre attendu, lu « {v} »"))
    };
    while i < a.len() {
        let name = a[i].as_str();
        if name == "--approx" {
            p.approx = true;
            i += 1;
            continue;
        }
        let v = a
            .get(i + 1)
            .ok_or_else(|| anyhow::anyhow!("{name} : valeur manquante\n{USAGE}"))?;
        match name {
            "--dir" => dir = Some(v.clone()),
            "--obs" => p.obs.push(v.clone()),
            "--nav" => p.nav.push(v.clone()),
            "--coords" => p.coords = Some(v.clone()),
            "--atx" => p.atx = Some(v.clone()),
            "--truth" => p.truth = Some(v.clone()),
            "--max-km" => p.max_km = Some(number(name, v)?),
            "--elev" => p.elev = Some(number(name, v)?),
            "--systems" => p.systems = Some(v.clone()),
            "--start" => p.start = Some(number(name, v)?),
            "--end" => p.end = Some(number(name, v)?),
            "--l2" => {
                p.l2_by_tracking = Some(match v.as_str() {
                    "declare" => false,
                    "suivi" => true,
                    _ => anyhow::bail!("--l2 : « declare » ou « suivi » attendu, lu « {v} »"),
                })
            }
            "--json" => p.json = Some(v.clone()),
            "--corrections" => p.corrections = Some(v.clone()),
            _ => anyhow::bail!("option inconnue : {name}\n{USAGE}"),
        }
        i += 2;
    }
    if let Some(d) = dir {
        let d = Path::new(&d);
        let mut obs: Vec<PathBuf> = std::fs::read_dir(d)
            .map_err(|e| anyhow::anyhow!("{} : {e}", d.display()))?
            .filter_map(|e| e.ok().map(|e| e.path()))
            .filter(|f| f.extension().is_some_and(|x| x == "obs"))
            .collect();
        obs.sort();
        p.obs
            .extend(obs.iter().map(|f| f.to_string_lossy().into_owned()));
        let file = |name: &str| d.join(name).to_string_lossy().into_owned();
        if p.nav.is_empty() {
            p.nav.push(file("brdc.nav"));
        }
        if p.coords.is_none() {
            p.coords = Some(file("coordonnees.csv"));
        }
        if p.truth.is_none() && d.join("truth.json").exists() {
            p.truth = Some(file("truth.json"));
        }
    }
    anyhow::ensure!(
        p.obs.len() >= 2,
        "il faut au moins deux bases (--obs)\n{USAGE}"
    );
    anyhow::ensure!(!p.nav.is_empty(), "éphémérides manquantes (--nav)\n{USAGE}");
    anyhow::ensure!(
        p.coords.is_some() || p.approx,
        "coordonnées manquantes (--coords, ou --approx pour un essai)\n{USAGE}"
    );
    Ok(p)
}

fn parse_systems(s: &str) -> anyhow::Result<Vec<Sys>> {
    let mut out = Vec::new();
    for c in s.chars().filter(|c| c.is_ascii_alphabetic()) {
        let sys = sys_from_letter(c.to_ascii_uppercase())
            .filter(|s| *s != Sys::Glonass)
            .ok_or_else(|| anyhow::anyhow!("constellation non traitée : {c}"))?;
        if !out.contains(&sys) {
            out.push(sys);
        }
    }
    anyhow::ensure!(!out.is_empty(), "aucune constellation dans « {s} »");
    Ok(out)
}

/// Coordonnées « station,x,y,z » (ECEF, m) par code de quatre caractères ; lignes vides, de titre
/// ou commençant par # ignorées (le format du banc « lignes de base »).
fn parse_coords(text: &str) -> anyhow::Result<BTreeMap<String, [f64; 3]>> {
    let mut out = BTreeMap::new();
    for line in text.lines() {
        let line = line.split('#').next().unwrap_or("").trim();
        if line.is_empty() {
            continue;
        }
        let f: Vec<&str> = line.split(',').map(str::trim).collect();
        if matches!(f[0].to_lowercase().as_str(), "station" | "nom") {
            continue;
        }
        let xyz: Vec<f64> = f
            .iter()
            .skip(1)
            .take(3)
            .filter_map(|v| v.parse().ok())
            .collect();
        anyhow::ensure!(
            xyz.len() == 3,
            "coordonnées illisibles : « {line} » (attendu : station,x,y,z)"
        );
        out.insert(code4(f[0]), [xyz[0], xyz[1], xyz[2]]);
    }
    Ok(out)
}

/// Code de station : quatre premiers caractères, en majuscules.
fn code4(name: &str) -> String {
    name.trim()
        .chars()
        .take(4)
        .collect::<String>()
        .to_uppercase()
}

/// Une base lue : son fichier, ses mesures, ce qu'on en a retenu.
struct Base {
    file: String,
    name: String,
    rinex: RinexObs,
    station: NetStation,
    coords_published: bool,
    calibration: Option<String>,
}

/// Mémoire du processus (Mo) : résidente, et son maximum. `None` hors de Linux.
fn memory_mb() -> Option<(f64, f64)> {
    let text = std::fs::read_to_string("/proc/self/status").ok()?;
    let field = |name: &str| -> Option<f64> {
        let line = text.lines().find(|l| l.starts_with(name))?;
        let kb: f64 = line.split_whitespace().nth(1)?.parse().ok()?;
        Some(kb / 1024.0)
    };
    Some((field("VmRSS:")?, field("VmHWM:")?))
}

fn gps_seconds(t: Epoch) -> f64 {
    let (w, tow) = t.to_gps();
    w as f64 * 604_800.0 + tow
}

fn pct(part: u64, total: u64) -> f64 {
    if total == 0 {
        0.0
    } else {
        100.0 * part as f64 / total as f64
    }
}

/// Lit les fichiers, fait tourner le cœur réseau, rend le bilan et le verdict d'acceptation
/// (`false` : la vérité est fournie et un entier est faux ou un triangle ne ferme pas).
fn run(p: &Args) -> anyhow::Result<(serde_json::Value, bool)> {
    let coords = match &p.coords {
        Some(f) => parse_coords(&read_lossy(f)?).map_err(|e| anyhow::anyhow!("{f} : {e}"))?,
        None => BTreeMap::new(),
    };
    let atx: Option<Antex> = match &p.atx {
        Some(f) => Some(parse_antex(&read_lossy(f)?).map_err(|e| anyhow::anyhow!("{f} : {e}"))?),
        None => None,
    };
    let mut nav = NavStore::new();
    for f in &p.nav {
        parse_rinex_nav(&read_lossy(f)?, &mut nav).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
    }
    let mut notes: Vec<String> = Vec::new();
    let mut bases: Vec<Base> = Vec::new();
    for f in &p.obs {
        let mut rinex =
            parse_rinex_obs(&read_lossy(f)?).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
        rinex.epochs.retain(|e| {
            let g = gps_seconds(e.t);
            p.start.is_none_or(|s| g >= s) && p.end.is_none_or(|x| g <= x)
        });
        let h = &rinex.header;
        let mut name = code4(&h.marker);
        if name.is_empty() {
            name = code4(
                &Path::new(f)
                    .file_stem()
                    .map(|s| s.to_string_lossy().into_owned())
                    .unwrap_or_default(),
            );
        }
        let (marker, published) = match (coords.get(&name), h.approx_xyz) {
            (Some(xyz), _) => (*xyz, true),
            (None, Some(xyz)) if p.approx => (xyz, false),
            _ => {
                notes.push(format!("{name} : absente des coordonnées, écartée ({f})"));
                continue;
            }
        };
        if bases.iter().any(|b| b.name == name) {
            notes.push(format!("{name} : en double, {f} écarté"));
            continue;
        }
        if rinex.epochs.is_empty() {
            notes.push(format!("{name} : aucune époque dans la fenêtre, écartée"));
            continue;
        }
        let mut station = NetStation::new(&name, marker);
        // En-tête RINEX : (H, E, N) ; le cœur attend (E, N, H).
        station.arp_enu = [
            h.antenna_delta_hen[1],
            h.antenna_delta_hen[2],
            h.antenna_delta_hen[0],
        ];
        station.receiver = h.receiver_type.trim().to_string();
        station.bands = phase_bands(&h.obs_types);
        station.phase_codes = phase_codes(&h.obs_types);
        let mut tracked = L2Tracked::default();
        for e in &rinex.epochs {
            tracked.add(e);
        }
        station.l2_tracked = Some(tracked);
        let mut calibration = None;
        if let Some(a) = &atx {
            let ant = h.antenna_type.trim();
            if let Some((m, _)) = a
                .receiver_or_no_radome(ant, &h.antenna_serial)
                .filter(|_| !ant.is_empty())
            {
                calibration = Some(m.name.clone());
                station.antenna = Some(m.clone());
            }
        }
        bases.push(Base {
            file: f.clone(),
            name,
            rinex,
            station,
            coords_published: published,
            calibration,
        });
    }
    anyhow::ensure!(
        bases.len() >= 2,
        "moins de deux bases utilisables : {notes:?}"
    );
    // Calibrations : toutes ou aucune (en corriger une partie fausserait davantage qu'aucune).
    let antennas_applied = atx.is_some() && bases.iter().all(|b| b.station.antenna.is_some());
    if atx.is_some() && !antennas_applied {
        for b in bases.iter().filter(|b| b.station.antenna.is_none()) {
            notes.push(format!(
                "{} : antenne « {} » absente de l'ANTEX ; aucune calibration appliquée au réseau",
                b.name,
                b.rinex.header.antenna_type.trim()
            ));
        }
        for b in &mut bases {
            b.station.antenna = None;
        }
    }
    let truth: Option<NetworkTruth> = match &p.truth {
        Some(f) => Some(
            NetworkTruth::from_json(&std::fs::read(f)?)
                .map_err(|e| anyhow::anyhow!("{f} : {e}"))?,
        ),
        None => None,
    };
    let mut cfg = NetConfig::default();
    if let Some(v) = p.max_km {
        cfg.max_link_km = v;
    }
    if let Some(v) = p.elev {
        cfg.elevation_mask_deg = v;
    }
    if let Some(v) = p.l2_by_tracking {
        cfg.l2_by_tracking = v;
    }
    if let Some(s) = &p.systems {
        cfg.systems = parse_systems(s)?;
        cfg.wl.systems = cfg.systems.clone();
        cfg.nl.systems = cfg.systems.clone();
    }
    // Époques : la réunion des instants de toutes les bases, à la milliseconde.
    let key = |t: Epoch| t.sec * 1000 + (t.frac * 1000.0).round() as i64;
    let mut times: BTreeMap<i64, Epoch> = BTreeMap::new();
    for b in &bases {
        for e in &b.rinex.epochs {
            times.entry(key(e.t)).or_insert(e.t);
        }
    }
    let mut steps: Vec<f64> = times
        .values()
        .zip(times.values().skip(1))
        .map(|(a, b)| b.diff(*a))
        .collect();
    steps.sort_by(|a, b| a.total_cmp(b));
    let interval_s = steps.get(steps.len() / 2).copied().unwrap_or(0.0);
    // Un trou de trois époques (ou deux minutes à cadence lente) remet un satellite à zéro.
    cfg.max_gap_s = cfg.max_gap_s.max(3.5 * interval_s);
    let mut core = NetCore::new(cfg, bases.iter().map(|b| b.station.clone()).collect());
    anyhow::ensure!(
        !core.links.is_empty(),
        "aucune liaison de moins de {} km entre ces bases",
        core.cfg.max_link_km
    );
    let truth_start = truth
        .as_ref()
        .map(|t| Epoch::from_gps(t.start_gps_week, t.start_gps_tow));
    let mut truth_stats = TruthStats::default();
    let mut failures = 0u64;
    let mut cursor = vec![0usize; bases.len()];
    let mut csv = String::new();
    if p.corrections.is_some() {
        csv.push_str(
            "gps_s,base_a,base_b,sat,ref,wl,n1,iono_l1_m,non_dispersif_m,sigma_iono_m,sigma_non_dispersif_m,ferme\n",
        );
    }
    let mem_before = memory_mb();
    let clock = std::time::Instant::now();
    for (k, t) in &times {
        let mut obs: Vec<Option<&EpochObs>> = Vec::with_capacity(bases.len());
        for (i, b) in bases.iter().enumerate() {
            let e = b.rinex.epochs.get(cursor[i]).filter(|e| key(e.t) == *k);
            if e.is_some() {
                cursor[i] += 1;
            }
            obs.push(e);
        }
        let out = core.process(*t, &obs, &nav);
        failures += out.failures.len() as u64;
        if let (Some(tr), Some(t0)) = (&truth, truth_start) {
            let kt = (t.diff(t0) / tr.interval_s).round();
            if kt >= 0.0 && (t.diff(t0) - kt * tr.interval_s).abs() < 1e-3 {
                truth_stats.compare(&core, &out, tr, kt as usize);
            }
        }
        if p.corrections.is_some() {
            for le in &out.links {
                let l = &core.links[le.link];
                for d in le.double_differences() {
                    let _ = writeln!(
                        csv,
                        "{:.3},{},{},{},{},{},{},{:.4},{:.4},{:.4},{:.4},{}",
                        gps_seconds(*t),
                        core.stations[l.a].name,
                        core.stations[l.b].name,
                        d.sat,
                        d.reference,
                        d.wl,
                        d.n1,
                        d.iono_m,
                        d.nondisp_m,
                        d.sigma_iono_m,
                        d.sigma_nondisp_m,
                        u8::from(d.closed),
                    );
                }
            }
        }
    }
    let cpu_s = clock.elapsed().as_secs_f64();
    let mem_after = memory_mb();
    if let Some(f) = &p.corrections {
        std::fs::write(f, csv)?;
    }
    // Bilan.
    let station_json: Vec<_> = bases
        .iter()
        .map(|b| {
            let g = Geodetic::from_ecef(&b.station.marker);
            json!({
                "name": b.name,
                "file": b.file,
                "receiver": b.station.receiver,
                "antenna": b.rinex.header.antenna_type.trim(),
                "calibration": b.calibration,
                "coords_published": b.coords_published,
                "lat_deg": g.lat.to_degrees(),
                "lon_deg": g.lon.to_degrees(),
                "h_m": g.h,
                "epochs": b.rinex.epochs.len(),
            })
        })
        .collect();
    let name = |i: usize| core.stations[i].name.clone();
    let mut link_epochs = 0u64;
    let link_json: Vec<_> = core
        .links
        .iter()
        .map(|l| {
            let s = &l.stats;
            link_epochs += s.epochs;
            // Fermeture par liaison : les triangles qui la contiennent.
            let in_triangle = core
                .triangles
                .iter()
                .any(|t| t.stations.contains(&l.a) && t.stations.contains(&l.b));
            json!({
                "a": name(l.a),
                "b": name(l.b),
                "km": l.len_m / 1e3,
                "dh_m": l.dh_m,
                "signals": l.signals(),
                "in_triangle": in_triangle,
                "wl_pct": pct(s.wl_sat_epochs, s.sat_epochs),
                "nl_pct": pct(s.nl_sat_epochs, s.sat_epochs),
                "closed_pct": pct(s.closed_sat_epochs, s.sat_epochs),
                "stats": s,
            })
        })
        .collect();
    let mut totals = [0u64; 6];
    // « Sans majorité », par constellation : [voie large, voie étroite].
    let mut no_majority: BTreeMap<Sys, [u64; 2]> = BTreeMap::new();
    // « Trop peu de satellites » (groupes de moins de trois), de même.
    let mut too_few: BTreeMap<Sys, [u64; 2]> = BTreeMap::new();
    let by_sys = |m: &BTreeMap<Sys, [u64; 2]>| -> serde_json::Value {
        m.iter()
            .map(|(sys, v)| (sys_letter(*sys).to_string(), json!(v)))
            .collect::<serde_json::Map<String, serde_json::Value>>()
            .into()
    };
    let triangle_json: Vec<_> = core
        .triangles
        .iter()
        .zip(&core.closures)
        .map(|(t, c)| {
            totals[0] += c.wl_checked;
            totals[1] += c.wl_failed;
            totals[2] += c.nl_checked;
            totals[3] += c.nl_failed;
            totals[4] += c.wl_incomparable;
            totals[5] += c.nl_incomparable;
            for (sys, v) in &c.no_majority {
                let t = no_majority.entry(*sys).or_default();
                t[0] += v[0];
                t[1] += v[1];
            }
            for (sys, v) in &c.too_few {
                let t = too_few.entry(*sys).or_default();
                t[0] += v[0];
                t[1] += v[1];
            }
            let km: Vec<f64> = t
                .links
                .iter()
                .map(|(l, _)| core.links[*l].len_m / 1e3)
                .collect();
            json!({
                "stations": t.stations.iter().map(|i| name(*i)).collect::<Vec<_>>(),
                "km": km,
                "wl_checked": c.wl_checked,
                "wl_failed": c.wl_failed,
                "wl_closed_pct": pct(c.wl_checked - c.wl_failed, c.wl_checked),
                "nl_checked": c.nl_checked,
                "nl_failed": c.nl_failed,
                "nl_closed_pct": pct(c.nl_checked - c.nl_failed, c.nl_checked),
                "wl_incomparable": c.wl_incomparable,
                "nl_incomparable": c.nl_incomparable,
                "wl_no_majority": c.no_majority_total(Stage::WideLane),
                "nl_no_majority": c.no_majority_total(Stage::NarrowLane),
                "no_majority": by_sys(&c.no_majority),
                "wl_too_few": c.too_few_total(Stage::WideLane),
                "nl_too_few": c.too_few_total(Stage::NarrowLane),
                "too_few": by_sys(&c.too_few),
            })
        })
        .collect();
    let epochs = core.epochs.max(1) as f64;
    let accepted = truth.is_none()
        || (truth_stats.wl_wrong == 0
            && truth_stats.nl_wrong == 0
            && failures == 0
            && truth_stats.corrections > 0);
    let report = json!({
        "format": "gnss-net/1",
        "engine_version": env!("CARGO_PKG_VERSION"),
        "config": core.cfg,
        "start_gps_s": times.values().next().map(|t| gps_seconds(*t)),
        "end_gps_s": times.values().next_back().map(|t| gps_seconds(*t)),
        "interval_s": interval_s,
        "epochs": core.epochs,
        "antennas_applied": antennas_applied,
        "notes": notes,
        "stations": station_json,
        "links": link_json,
        "triangles": triangle_json,
        "closure": {
            "wl_checked": totals[0],
            "wl_failed": totals[1],
            "wl_closed_pct": pct(totals[0] - totals[1], totals[0]),
            "nl_checked": totals[2],
            "nl_failed": totals[3],
            "nl_closed_pct": pct(totals[2] - totals[3], totals[2]),
            "wl_incomparable": totals[4],
            "nl_incomparable": totals[5],
            "wl_no_majority": no_majority.values().map(|v| v[0]).sum::<u64>(),
            "nl_no_majority": no_majority.values().map(|v| v[1]).sum::<u64>(),
            "no_majority": by_sys(&no_majority),
            "wl_too_few": too_few.values().map(|v| v[0]).sum::<u64>(),
            "nl_too_few": too_few.values().map(|v| v[1]).sum::<u64>(),
            "too_few": by_sys(&too_few),
            "events": failures,
        },
        "l2_plan": core.l2_plan.map(l2_letter),
        "l2_rule": if core.cfg.l2_by_tracking { "suivi" } else { "declare" },
        // Bases dont le code n'est pas celui du réseau (version fine).
        "l2_stations": core
            .stations
            .iter()
            .zip(&core.l2_stations)
            .filter(|(_, c)| **c != core.l2_plan)
            .map(|(s, c)| (s.name.clone(), json!(c.map(l2_letter))))
            .collect::<serde_json::Map<_, _>>(),
        // Par base : satellites × époques GPS avec une phase L1, et parmi eux L2 P(Y), L2C.
        "l2_tracked": core
            .stations
            .iter()
            .filter_map(|s| {
                s.l2_tracked
                    .map(|t| (s.name.clone(), json!([t.l1, t.py, t.civil])))
            })
            .collect::<serde_json::Map<_, _>>(),
        "band_plan": core
            .band_plan
            .iter()
            .map(|(sys, (b1, b2))| (sys_letter(*sys).to_string(), json!([b1, b2])))
            .collect::<serde_json::Map<_, _>>(),
        "truth": truth.as_ref().map(|_| &truth_stats),
        "accepted": truth.as_ref().map(|_| accepted),
        "cost": {
            "cpu_s": cpu_s,
            "ms_per_epoch": 1e3 * cpu_s / epochs,
            "us_per_link_epoch": 1e6 * cpu_s / link_epochs.max(1) as f64,
            "stations": bases.len(),
            "links": core.links.len(),
            "triangles": core.triangles.len(),
            // Part d'un cœur de cette machine qu'il faudrait pour suivre la cadence des fichiers.
            "core_share_pct": if interval_s > 0.0 { 100.0 * cpu_s / (epochs * interval_s) } else { 0.0 },
            "rss_before_mb": mem_before.map(|m| m.0),
            "rss_after_mb": mem_after.map(|m| m.0),
            "rss_peak_mb": mem_after.map(|m| m.1),
        },
    });
    Ok((report, accepted))
}

/// Résumé en clair du bilan (sortie d'erreur).
fn summary(r: &serde_json::Value) -> String {
    let f = |v: &serde_json::Value| v.as_f64().unwrap_or(0.0);
    let u = |v: &serde_json::Value| v.as_u64().unwrap_or(0);
    let mut s = String::new();
    let c = &r["cost"];
    let _ = writeln!(
        s,
        "gnss-net : {} bases, {} liaisons, {} triangles, {} époques à {} s",
        u(&c["stations"]),
        u(&c["links"]),
        u(&c["triangles"]),
        u(&r["epochs"]),
        f(&r["interval_s"]),
    );
    for l in r["links"].as_array().into_iter().flatten() {
        let first = |v: &serde_json::Value| match v.as_f64() {
            Some(x) => format!("{:.0} s", x),
            None => "jamais".into(),
        };
        let _ = writeln!(
            s,
            "  {}-{} {:6.1} km [{}] : voie large {:3.0} %, étroite {:3.0} %, fermés {:3.0} % ; premières fixations {} / {}",
            l["a"].as_str().unwrap_or(""),
            l["b"].as_str().unwrap_or(""),
            f(&l["km"]),
            l["signals"].as_str().unwrap_or(""),
            f(&l["wl_pct"]),
            f(&l["nl_pct"]),
            f(&l["closed_pct"]),
            first(&l["stats"]["first_wl_s"]),
            first(&l["stats"]["first_nl_s"]),
        );
    }
    let cl = &r["closure"];
    let _ = writeln!(
        s,
        "fermetures : voie large {} contrôlées, {} non nulles ; voie étroite {} contrôlées, {} non nulles ; non comparables (paires de fréquences différentes) : {} et {} ; sans majorité (groupe mis en doute) : {} et {} ; trop peu de satellites (moins de trois, non contrôlés) : {} et {}",
        u(&cl["wl_checked"]),
        u(&cl["wl_failed"]),
        u(&cl["nl_checked"]),
        u(&cl["nl_failed"]),
        u(&cl["wl_incomparable"]),
        u(&cl["nl_incomparable"]),
        u(&cl["wl_no_majority"]),
        u(&cl["nl_no_majority"]),
        u(&cl["wl_too_few"]),
        u(&cl["nl_too_few"]),
    );
    if let Some(t) = r["truth"].as_object() {
        let _ = writeln!(
            s,
            "vérité : entiers faux {} / {} (voie large) et {} / {} (voie étroite) ; ionosphère {:.1} mm, non dispersif {:.1} mm (moyennes quadratiques, {} corrections) : {}",
            u(&t["wl_wrong"]),
            u(&t["wl_checked"]),
            u(&t["nl_wrong"]),
            u(&t["nl_checked"]),
            1e3 * f(&t["iono_rms_m"]),
            1e3 * f(&t["nondisp_rms_m"]),
            u(&t["corrections"]),
            if r["accepted"].as_bool() == Some(true) { "accepté" } else { "REFUSÉ" },
        );
    }
    let _ = writeln!(
        s,
        "coût : {:.2} ms par époque ({:.0} µs par liaison), {:.2} % d'un cœur à cette cadence ; mémoire prise par le calcul {:.1} Mo ({:.0} Mo au plus pour le processus, fichiers lus compris)",
        f(&c["ms_per_epoch"]),
        f(&c["us_per_link_epoch"]),
        f(&c["core_share_pct"]),
        f(&c["rss_after_mb"]) - f(&c["rss_before_mb"]),
        f(&c["rss_peak_mb"]),
    );
    for n in r["notes"].as_array().into_iter().flatten() {
        let _ = writeln!(s, "note : {}", n.as_str().unwrap_or(""));
    }
    s
}

/// Lit les options, calcule, écrit le bilan ; rend le verdict d'acceptation.
fn cli(a: &[String]) -> anyhow::Result<bool> {
    let p = parse_args(a)?;
    let (report, accepted) = run(&p)?;
    eprint!("{}", summary(&report));
    let text = serde_json::to_string_pretty(&report)?;
    match &p.json {
        Some(f) => std::fs::write(f, text)?,
        None => println!("{text}"),
    }
    Ok(accepted)
}

fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    if a.is_empty() || a.iter().any(|x| x == "--help" || x == "-h") {
        eprintln!("{USAGE}");
        std::process::exit(2);
    }
    match cli(&a) {
        Ok(true) => {}
        Ok(false) => std::process::exit(1),
        Err(e) => {
            // Une ligne, sans trace : le banc `bench/reseau` la relit.
            eprintln!("gnss-net : {e:#}");
            std::process::exit(2);
        }
    }
}

/// Bandes de phase déclarées par l'en-tête RINEX, par constellation (`L1C`, `L5Q` → 1, 5).
fn phase_bands(
    types: &std::collections::HashMap<Sys, Vec<String>>,
) -> std::collections::BTreeMap<Sys, std::collections::BTreeSet<u8>> {
    types
        .iter()
        .map(|(sys, codes)| {
            let bands = codes
                .iter()
                .filter(|c| c.starts_with('L'))
                .filter_map(|c| c[1..].chars().next()?.to_digit(10))
                .filter_map(|d| u8::try_from(d).ok())
                .collect();
            (*sys, bands)
        })
        .filter(|(_, b): &(Sys, std::collections::BTreeSet<u8>)| !b.is_empty())
        .collect()
}

fn l2_letter(c: L2Code) -> &'static str {
    match c {
        L2Code::Py => "W",
        L2Code::Civil => "C",
    }
}

/// Codes de phase déclarés par l'en-tête RINEX, par constellation et par bande
/// (`L2W`, `L2X` → (GPS, 2) : W, X).
fn phase_codes(
    types: &std::collections::HashMap<Sys, Vec<String>>,
) -> BTreeMap<(Sys, u8), std::collections::BTreeSet<char>> {
    let mut out: BTreeMap<(Sys, u8), std::collections::BTreeSet<char>> = BTreeMap::new();
    for (sys, codes) in types {
        for c in codes.iter().filter(|c| c.starts_with('L')) {
            let mut it = c[1..].chars();
            let band = it
                .next()
                .and_then(|d| d.to_digit(10))
                .and_then(|d| u8::try_from(d).ok());
            if let (Some(band), Some(attr)) = (band, it.next()) {
                out.entry((*sys, band)).or_default().insert(attr);
            }
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_engine::products::{
        write_rinex_nav_dated, write_rinex_obs_dated, RinexObsHeader, RinexVersion,
    };
    use gnss_engine::sim::SimConfig;
    use gnss_engine::simnet::{self, NetReceiver, NetworkConfig};

    fn args(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    /// Écrit dans `dir` les fichiers d'un triangle simulé de 30 km, comme `gnss-sim network`.
    fn triangle(dir: &Path, duration_s: f64) {
        let world = SimConfig {
            duration_s,
            interval_s: 30.0,
            seed: 31,
            ..Default::default()
        };
        let centre = world.marker;
        let mut cfg = NetworkConfig::new(centre, world);
        let a = cfg.atmosphere;
        for (k, (e, n)) in simnet::triangle(30.0).into_iter().enumerate() {
            let mut r = NetReceiver::base(&format!("B{:03}", k + 1), a.geodetic_at(e, n, 100.0));
            r.arp_h = 1.5 * k as f64;
            cfg.receivers.push(r);
        }
        let run = simnet::simulate(&cfg);
        let created = cfg.world.start.to_unix_utc();
        let truth = NetworkTruth::from_run(&cfg, &run);
        let mut coords = String::from("station,x,y,z\n");
        for (k, r) in run.receivers.iter().enumerate() {
            let w = cfg.receiver_config(k).unwrap();
            let m = r.receiver.marker.to_ecef();
            let mut h = RinexObsHeader {
                marker: r.receiver.name.clone(),
                receiver_type: "RTKC GNSS-SIM".into(),
                antenna_delta_hen: [w.arp_offset_enu[2], 0.0, 0.0],
                interval: Some(30.0),
                approx_xyz: Some([m[0] + 0.4, m[1], m[2] - 0.3]),
                ..Default::default()
            };
            for (sys, sigs) in &w.signals {
                let t = sigs
                    .iter()
                    .flat_map(|s| [format!("C{s}"), format!("L{s}")])
                    .collect();
                h.obs_types.insert(*sys, t);
            }
            std::fs::write(
                dir.join(format!("{}.obs", r.receiver.name)),
                write_rinex_obs_dated(&h, &r.obs, created),
            )
            .unwrap();
            let _ = writeln!(
                coords,
                "{},{:.4},{:.4},{:.4}",
                r.receiver.name, m[0], m[1], m[2]
            );
        }
        std::fs::write(
            dir.join("brdc.nav"),
            write_rinex_nav_dated(&run.nav, RinexVersion::V304, created),
        )
        .unwrap();
        std::fs::write(dir.join("truth.json"), truth.to_json().unwrap()).unwrap();
        std::fs::write(dir.join("coordonnees.csv"), coords).unwrap();
    }

    #[test]
    fn options() {
        assert!(parse_args(&args(&["--obs", "a.obs"])).is_err());
        assert!(parse_args(&args(&["--obs", "a", "--obs", "b", "--nav", "n"])).is_err());
        let p = parse_args(&args(&[
            "--obs",
            "a",
            "--obs",
            "b",
            "--nav",
            "n",
            "--coords",
            "c.csv",
            "--max-km",
            "150",
            "--elev",
            "12",
            "--systems",
            "G",
            "--start",
            "10",
            "--end",
            "20",
        ]))
        .unwrap();
        assert_eq!(p.obs, ["a", "b"]);
        assert_eq!(
            (p.max_km, p.elev, p.start, p.end),
            (Some(150.0), Some(12.0), Some(10.0), Some(20.0))
        );
        assert!(parse_args(&args(&[
            "--obs", "a", "--obs", "b", "--nav", "n", "--approx"
        ]))
        .is_ok());
        assert!(parse_args(&args(&["--max-km", "loin"])).is_err());
        assert!(parse_args(&args(&["--inconnue", "1"])).is_err());
        assert_eq!(parse_systems("G,E").unwrap(), [Sys::Gps, Sys::Galileo]);
        assert!(parse_systems("R").is_err());
        let c =
            parse_coords("station,x,y,z\n# commentaire\nTLSE00FRA, 1, 2, 3\n\nmars,4,5,6 # fin\n")
                .unwrap();
        assert_eq!(c["TLSE"], [1.0, 2.0, 3.0]);
        assert_eq!(c["MARS"], [4.0, 5.0, 6.0]);
        assert!(parse_coords("TLSE,1,2\n").is_err());
    }

    /// Les fichiers d'un triangle simulé de 30 km (hauteurs d'antenne différentes), relus et
    /// passés dans le cœur réseau : aucun entier faux, fermetures nulles, corrections au
    /// centimètre, et le bilan a tout ce que le banc `bench/reseau` lit.
    #[test]
    fn triangle_simule_sur_fichiers() {
        let tmp = tempfile::tempdir().unwrap();
        triangle(tmp.path(), 2400.0);
        let dir = tmp.path().to_str().unwrap();
        let csv = tmp.path().join("corrections.csv");
        let p = parse_args(&args(&[
            "--dir",
            dir,
            "--corrections",
            csv.to_str().unwrap(),
        ]))
        .unwrap();
        assert_eq!(p.obs.len(), 3);
        assert!(p.truth.is_some());
        let (r, accepted) = run(&p).unwrap();
        eprint!("{}", summary(&r));
        assert!(accepted);
        assert_eq!(r["accepted"], json!(true));
        // Les trois en-têtes déclarent L2W : c'est le code GPS L2 du réseau.
        assert_eq!(r["l2_plan"], json!("W"));
        assert_eq!(r["l2_rule"], json!("suivi"));
        assert_eq!(r["l2_stations"], json!({}));
        let suivi = r["l2_tracked"].as_object().unwrap();
        assert_eq!(suivi.len(), 3);
        for v in suivi.values() {
            assert!(v[0].as_u64().unwrap() > 500 && v[1].as_u64().unwrap() > 500);
        }
        assert_eq!(r["epochs"], json!(81));
        assert_eq!(r["interval_s"], json!(30.0));
        assert_eq!(r["links"].as_array().unwrap().len(), 3);
        assert_eq!(r["triangles"].as_array().unwrap().len(), 1);
        let t = &r["truth"];
        assert_eq!(
            (t["wl_wrong"].as_u64(), t["nl_wrong"].as_u64()),
            (Some(0), Some(0))
        );
        assert!(t["corrections"].as_u64().unwrap() > 500);
        assert!(t["iono_rms_m"].as_f64().unwrap() < 0.015);
        assert!(t["nondisp_rms_m"].as_f64().unwrap() < 0.020);
        assert_eq!(r["closure"]["nl_failed"], json!(0));
        assert_eq!(r["closure"]["wl_no_majority"], json!(0));
        assert_eq!(r["closure"]["no_majority"], json!({}));
        assert_eq!(r["triangles"][0]["nl_no_majority"], json!(0));
        // « Trop peu de satellites » : présents dans le bilan, total = somme par constellation.
        for (i, k) in ["wl_too_few", "nl_too_few"].into_iter().enumerate() {
            let par_sys: u64 = r["closure"]["too_few"]
                .as_object()
                .unwrap()
                .values()
                .map(|v| v[i].as_u64().unwrap())
                .sum();
            assert_eq!(r["closure"][k].as_u64(), Some(par_sys));
            assert_eq!(r["triangles"][0][k], r["closure"][k]);
        }
        assert!(r["closure"]["nl_checked"].as_u64().unwrap() > 300);
        for l in r["links"].as_array().unwrap() {
            assert!(l["nl_pct"].as_f64().unwrap() > 40.0);
            assert_eq!(l["signals"], json!("G 1C+2W, E 1C+5Q"));
            assert_eq!(l["in_triangle"], json!(true));
        }
        assert!(r["cost"]["ms_per_epoch"].as_f64().unwrap() > 0.0);
        let lines = std::fs::read_to_string(&csv).unwrap();
        assert!(lines.lines().count() > 500);
        assert!(lines.starts_with("gps_s,base_a,base_b,sat,ref,wl,n1,"));
        // Sans coordonnées publiées : refus, sauf avec --approx (positions fausses de 50 cm :
        // les entiers ne se fixent pas ou la vérité le dit, mais rien ne plante).
        std::fs::remove_file(tmp.path().join("coordonnees.csv")).unwrap();
        assert!(run(&p).is_err());
        // Fenêtre : la première demi-heure seulement.
        triangle(tmp.path(), 2400.0);
        let start = r["start_gps_s"].as_f64().unwrap();
        let p2 = Args {
            end: Some(start + 600.0),
            corrections: None,
            ..p.clone()
        };
        let (r2, _) = run(&p2).unwrap();
        assert_eq!(r2["epochs"], json!(21));
    }
}
