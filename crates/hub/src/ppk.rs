//! Post-traitement cinématique (PPK) : un journal brut de rover (RTCM 3 : MSM, éphémérides) et les
//! observations archivées d'une base du hub donnent, époque par époque, la position du rover par
//! ligne de base (`gnss_engine::baseline`, ambiguïtés fixées), comme en RTK mais après coup — le
//! besoin de la photogrammétrie par drone, où le lien radio manque souvent pendant le vol.
//!
//! Chemin : décodage des deux flux (`gnss_engine::stream::Feeder`, éphémérides des deux côtés
//! réunies), appariement des époques à la même seconde GPS, filtre de ligne de base en mode
//! cinématique (marche aléatoire de la position), sortie CSV (temps UTC, latitude, longitude,
//! hauteur ellipsoïdale, état, σ ENU, satellites, ratio) et bilan. Aucune extrapolation : une
//! époque sans paire est absente.
//!
//! Second chemin d'entrée, pour le banc « lignes de base réelles » (`bench/mrtklib`) : deux
//! fichiers RINEX 3 de stations de référence publiques (RGP, EPN) et des éphémérides
//! radiodiffusées (`read_rinex_pair`, `rinex_setup`). Le calcul est le même ; seuls changent la
//! lecture et la prise en compte des antennes (hauteur de l'en-tête RINEX, calibration ANTEX).

use std::fmt::Write as _;

use gnss_engine::baseline::{Baseline, BaselineConfig};
use gnss_engine::eph::NavStore;
use gnss_engine::models::{AntennaModel, Geodetic};
use gnss_engine::obs::EpochObs;
use gnss_engine::ppp::PosMode;
use gnss_engine::products::{
    parse_rinex_nav, parse_rinex_obs, AntennaMatch, Antex, RinexObs, RinexObsHeader,
};
use gnss_engine::sat::Sys;
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;
use serde::Serialize;

/// Densité de la marche aléatoire de position par défaut (m²/s) : un drone à 15 m/s peut se
/// trouver n'importe où à ±40 m après une seconde ; les mesures de phase font le reste.
pub const DEFAULT_Q: f64 = 1_500.0;
/// Tolérance d'appariement des époques (s).
const PAIR_TOL_S: f64 = 0.05;

/// Durée minimale d'un arc avant que son ambiguïté soit candidate à la fixation (s), et nombre
/// minimal d'époques (à sa première époque, un arc n'a encore subi aucun contrôle de saut de
/// cycle). L'ancien réglage, 10 époques quelle que soit la cadence, valait 10 s à 1 Hz mais
/// 4,5 min à 30 s : entre stations de référence, jamais de fixation avant la dixième époque. Le
/// compte se fait désormais en temps (`min_arc_epochs`) : 10 époques à 1 Hz (inchangé), 2 à 30 s.
pub const MIN_ARC_S: f64 = 10.0;
pub const MIN_ARC_EPOCHS: u32 = 2;

/// Variance flottante maximale (cycles²) d'une ambiguïté candidate, en PPK. Le défaut du moteur
/// (0,25, `ArConfig::max_var_cycles2`) a été réglé sur le PPP, où une fixation prématurée était
/// fausse ; en ligne de base il retardait seul la première fixation (à 30 s, les ambiguïtés ne
/// passaient sous 0,25 cycle² qu'entre la 4e et la 8e époque), alors que le contrôle « position
/// déterminée » (`max_pos_var_ratio`) y arrête déjà les fixations qui ne déterminent rien.
/// Mesures du 10/11/2026 (première fixation médiane, toutes sans fausse fixation en
/// GPS + Galileo) : paire simulée à 8,7 km, 30 s, 14 démarrages à froid : 5,0 min à 0,25,
/// 1,0 min à 1, 0,5 min à 4 ; ligne de base nulle réelle du poste d’essai (trois récepteurs de marques
/// différentes), 30 s, 18 démarrages : 5 min, 1 à 1,5 min, 0,5 min ; la même à 1 Hz,
/// 123 démarrages : 60 s, 12 s, 10 s. La valeur 1 (écart-type d'un cycle) prend l'essentiel du
/// gain ; aller au-delà demande des lignes de base réelles non nulles (multitrajet, atmosphère).
pub const MAX_VAR_CYCLES2: f64 = 1.0;

/// Cadence d'une série d'époques (s) : médiane des écarts entre époques successives, au
/// millième ; `None` s'il y a moins de deux époques.
pub fn sampling_interval(epochs: &[EpochObs]) -> Option<f64> {
    let mut dt: Vec<f64> = epochs
        .windows(2)
        .map(|w| w[1].t.diff(w[0].t))
        .filter(|d| *d > 1e-3)
        .collect();
    if dt.is_empty() {
        return None;
    }
    dt.sort_by(|a, b| a.total_cmp(b));
    Some((dt[dt.len() / 2] * 1e3).round() / 1e3)
}

/// Arc minimal, en époques, pour une cadence donnée : `MIN_ARC_S` secondes d'arc et au moins
/// `MIN_ARC_EPOCHS` époques. Cadence inconnue : 10 époques, l'ancien réglage.
pub fn min_arc_epochs(interval_s: Option<f64>) -> u32 {
    match interval_s {
        Some(dt) if dt > 0.0 => {
            (((MIN_ARC_S / dt) - 1e-6).ceil().min(1e6) as u32).max(MIN_ARC_EPOCHS)
        }
        _ => 10,
    }
}

#[derive(Debug, Clone)]
pub struct Options {
    /// Densité de bruit de la marche aléatoire de position (m²/s) ; 0 = rover immobile.
    pub q: f64,
    pub base_antenna: Option<AntennaModel>,
    pub rover_antenna: Option<AntennaModel>,
    pub avoid_gps_l2w_base: bool,
    pub avoid_gps_l2w_rover: bool,
    /// Constellations traitées ; `None` : celles de la ligne de base par défaut (GPS, Galileo).
    pub systems: Option<Vec<Sys>>,
    /// Masque d'élévation (degrés) ; `None` : celui de la ligne de base par défaut.
    pub elevation_mask_deg: Option<f64>,
    /// Décalage du point de référence de l'antenne (ARP) du rover par rapport au point rendu
    /// (E, N, U, m). Avec la hauteur d'antenne de l'en-tête RINEX, la position rendue est celle
    /// du repère de la station, comparable aux coordonnées publiées. Nul par défaut.
    pub rover_arp_offset_enu: [f64; 3],
    /// Heure limite du calcul (journal déposé par un rover, audit F-06) : au-delà, le calcul
    /// s'arrête et rend ce qu'il a, avec une erreur. `None` : sans limite.
    pub deadline: Option<std::time::Instant>,
}

impl Default for Options {
    fn default() -> Self {
        Options {
            q: DEFAULT_Q,
            base_antenna: None,
            rover_antenna: None,
            avoid_gps_l2w_base: false,
            avoid_gps_l2w_rover: false,
            systems: None,
            elevation_mask_deg: None,
            rover_arp_offset_enu: [0.0; 3],
            deadline: None,
        }
    }
}

/// Flux RTCM 3 décodé : époques d'observation dans l'ordre et éphémérides.
pub struct Decoded {
    pub epochs: Vec<EpochObs>,
    pub nav: NavStore,
    pub frames: u64,
    /// Position 1005/1006 vue dans le flux, s'il y en a une (base).
    pub position: Option<[f64; 3]>,
}

/// Bornes d'un journal déposé par un rover (audit extérieur F-06, étape 1 du § 4).
pub mod bornes {
    /// Cadence maximale admise (Hz).
    pub const MAX_RATE_HZ: f64 = 20.0;
    /// Durée maximale d'un journal (h).
    pub const MAX_SPAN_H: f64 = 6.0;
    /// Nombre maximal d'époques : 6 h à 20 Hz.
    pub const MAX_EPOCHS: usize = (MAX_SPAN_H * 3600.0 * MAX_RATE_HZ) as usize;
    /// Intervalles plus courts que la cadence maximale tolérés (gigue, reprise) avant refus.
    pub const MAX_FAST_INTERVALS: usize = 50;
    /// Durée maximale d'un calcul (s).
    pub const MAX_COMPUTE_S: u64 = 10 * 60;
}

/// Décode un journal de rover en s'arrêtant **dès** qu'une borne est dépassée : trop
/// d'époques, cadence au-delà de 20 Hz, durée au-delà de 6 h. Rend la raison du refus.
pub fn decode_bounded(bytes: &[u8], near_unix_s: Option<f64>) -> Result<Decoded, String> {
    use bornes::*;
    let mut feeder = Feeder::replay();
    let mut now = Epoch::from_unix_utc(
        near_unix_s.unwrap_or_else(|| gnss_codec::time::now_unix_ms() as f64 / 1000.0),
    );
    let mut epochs: Vec<EpochObs> = Vec::new();
    let mut fast = 0usize;
    let min_dt = 1.0 / MAX_RATE_HZ - 1e-3;
    let mut accept = |e: EpochObs, epochs: &mut Vec<EpochObs>| -> Result<(), String> {
        let Some(l) = epochs.last() else {
            epochs.push(e);
            return Ok(());
        };
        let dt = e.t.diff(l.t);
        if dt <= 1e-3 {
            return Ok(());
        }
        if dt < min_dt {
            fast += 1;
            if fast > MAX_FAST_INTERVALS {
                return Err(format!(
                    "cadence au-delà de {MAX_RATE_HZ} Hz : journal refusé"
                ));
            }
        }
        if e.t.diff(epochs[0].t) > MAX_SPAN_H * 3600.0 {
            return Err(format!("journal de plus de {MAX_SPAN_H} h"));
        }
        if epochs.len() >= MAX_EPOCHS {
            return Err(format!("plus de {MAX_EPOCHS} époques : journal refusé"));
        }
        epochs.push(e);
        Ok(())
    };
    for chunk in bytes.chunks(4096) {
        for e in feeder.push(chunk, now) {
            now = e.t;
            accept(e, &mut epochs)?;
        }
    }
    while let Some(e) = feeder.flush() {
        accept(e, &mut epochs)?;
    }
    let mut position = None;
    let mut framer = gnss_codec::Framer::new();
    framer.push(bytes);
    for f in framer.drain_frames() {
        if matches!(f.msg_type(), 1005 | 1006) {
            if let Some(p) = gnss_codec::station::decode_1005(f.payload()) {
                position = Some([p.x, p.y, p.z]);
            }
        }
    }
    let frames = feeder.stats.frames;
    Ok(Decoded {
        epochs,
        nav: feeder.nav,
        frames,
        position,
    })
}

/// Décode un fichier RTCM 3. `near` : instant Unix approximatif (s) pour lever l'ambiguïté de la
/// semaine GPS des MSM (par défaut, maintenant).
pub fn decode(bytes: &[u8], near_unix_s: Option<f64>) -> Decoded {
    let mut feeder = Feeder::replay();
    let mut now = Epoch::from_unix_utc(
        near_unix_s.unwrap_or_else(|| gnss_codec::time::now_unix_ms() as f64 / 1000.0),
    );
    let mut epochs: Vec<EpochObs> = Vec::new();
    let mut position = None;
    let mut framer = gnss_codec::Framer::new();
    framer.push(bytes);
    for f in framer.drain_frames() {
        if matches!(f.msg_type(), 1005 | 1006) {
            if let Some(p) = gnss_codec::station::decode_1005(f.payload()) {
                position = Some([p.x, p.y, p.z]);
            }
        }
    }
    for chunk in bytes.chunks(4096) {
        for e in feeder.push(chunk, now) {
            now = e.t;
            if epochs.last().is_none_or(|l| e.t.diff(l.t) > 1e-3) {
                epochs.push(e);
            }
        }
    }
    while let Some(e) = feeder.flush() {
        if epochs.last().is_none_or(|l| e.t.diff(l.t) > 1e-3) {
            epochs.push(e);
        }
    }
    let frames = feeder.stats.frames;
    Decoded {
        epochs,
        nav: feeder.nav,
        frames,
        position,
    }
}

/// Position d'une époque.
#[derive(Debug, Clone, Serialize)]
pub struct PpkEpoch {
    pub t_unix: f64,
    pub lat: f64,
    pub lon: f64,
    pub h: f64,
    pub x: f64,
    pub y: f64,
    pub z: f64,
    /// `fixed`, `float`.
    pub status: &'static str,
    pub sigma_e: f64,
    pub sigma_n: f64,
    pub sigma_u: f64,
    pub n_sat: usize,
    pub ratio: f64,
}

#[derive(Debug, Clone, Default, Serialize)]
pub struct Summary {
    pub rover_epochs: usize,
    pub base_epochs: usize,
    pub paired: usize,
    pub solved: usize,
    pub fixed: usize,
    pub fixed_pct: f64,
    pub first_unix: Option<f64>,
    pub last_unix: Option<f64>,
    pub baseline_km: Option<f64>,
    pub mean_sigma_h_fixed_mm: Option<f64>,
    pub mean_sigma_u_fixed_mm: Option<f64>,
    pub n_sat_mean: Option<f64>,
    pub errors: usize,
    pub last_error: Option<String>,
    /// Cadence du rover (s) et arc minimal qui en découle, en époques, avant de tenter la fixation.
    pub interval_s: Option<f64>,
    pub min_arc_epochs: u32,
}

pub struct Result_ {
    pub epochs: Vec<PpkEpoch>,
    pub summary: Summary,
    /// Codes de signal retenus par la ligne de base en fin de calcul (« G1C G2W E1C E5Q »).
    pub signals: String,
}

/// Deux fichiers RINEX 3 d'observations (base, rover) et leurs éphémérides radiodiffusées.
pub struct RinexPair {
    pub base: RinexObs,
    pub rover: RinexObs,
    pub nav: NavStore,
}

/// Lit une paire de fichiers RINEX 3 (non compressés) et un ou plusieurs fichiers de navigation.
pub fn read_rinex_pair(
    base_obs: &str,
    rover_obs: &str,
    nav_files: &[String],
) -> anyhow::Result<RinexPair> {
    let read = |f: &str| -> anyhow::Result<RinexObs> {
        let text = crate::textfile::read_lossy(f)?;
        parse_rinex_obs(&text).map_err(|e| anyhow::anyhow!("{f} : {e}"))
    };
    let base = read(base_obs)?;
    let rover = read(rover_obs)?;
    let mut nav = NavStore::new();
    for f in nav_files {
        let text = crate::textfile::read_lossy(f)?;
        parse_rinex_nav(&text, &mut nav).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
    }
    Ok(RinexPair { base, rover, nav })
}

/// Ce que l'en-tête RINEX dit d'une station, et ce qui en a été fait.
#[derive(Debug, Clone, Serialize)]
pub struct RinexStation {
    pub marker: String,
    pub receiver: String,
    pub antenna: String,
    /// Décalage de l'antenne lu dans l'en-tête (H, E, N, m).
    pub antenna_delta_hen: [f64; 3],
    /// Calibration trouvée dans l'ANTEX fourni (celle du radôme, ou à défaut celle du même type
    /// sans radôme).
    pub antenna_in_antex: bool,
    /// Comment : `exact` (type et radôme de l'en-tête) ou `no_radome` (radôme non calibré :
    /// calibration du même type sans radôme, à signaler avec les résultats) ; absent si aucune.
    pub antenna_calibration: Option<AntennaMatch>,
    /// Nom de la calibration utilisée dans l'ANTEX (« … NONE » pour un repli).
    pub antenna_model: Option<String>,
}

/// Réglages tirés des en-têtes d'une paire RINEX.
#[derive(Debug, Clone, Serialize)]
pub struct RinexSetup {
    pub base: RinexStation,
    pub rover: RinexStation,
    /// Position ECEF de l'ARP de la base : son repère plus la hauteur d'antenne de l'en-tête.
    pub base_arp: [f64; 3],
    /// Les calibrations d'antenne sont appliquées (les deux sont connues) ou non.
    pub antennas_applied: bool,
}

fn rinex_station(h: &RinexObsHeader, found: Option<&(AntennaModel, AntennaMatch)>) -> RinexStation {
    RinexStation {
        marker: h.marker.trim().to_string(),
        receiver: h.receiver_type.trim().to_string(),
        antenna: h.antenna_type.trim().to_string(),
        antenna_delta_hen: h.antenna_delta_hen,
        antenna_in_antex: found.is_some(),
        antenna_calibration: found.map(|(_, how)| *how),
        antenna_model: found.map(|(m, _)| m.name.clone()),
    }
}

/// Prépare une paire RINEX pour `run` : `base_marker` est la position publiée du **repère** de la
/// base ; l'ARP de la base s'en déduit par la hauteur d'antenne de son en-tête, et le rover est
/// rendu à son repère de la même façon. Les calibrations ANTEX ne sont appliquées que si les deux
/// antennes sont connues (comme en RTK temps réel : en corriger une seule fausserait davantage
/// qu'aucune). Une antenne dont le radôme n'est pas calibré prend la calibration du même type sans
/// radôme (`Antex::receiver_or_no_radome`), ce que le compte rendu signale
/// (`antenna_calibration`). Rend les options complétées, l'ARP de la base et le compte rendu.
pub fn rinex_setup(
    pair: &RinexPair,
    base_marker: [f64; 3],
    atx: Option<&Antex>,
    mut opts: Options,
) -> (Options, RinexSetup) {
    let (hb, hr) = (&pair.base.header, &pair.rover.header);
    let lookup = |h: &RinexObsHeader| {
        let name = h.antenna_type.trim();
        match atx {
            Some(a) if !name.is_empty() => a
                .receiver_or_no_radome(name, &h.antenna_serial)
                .map(|(m, how)| (m.clone(), how)),
            _ => None,
        }
    };
    let (ant_b, ant_r) = (lookup(hb), lookup(hr));
    let applied = ant_b.is_some() && ant_r.is_some();
    // En-tête RINEX : (H, E, N) ; le moteur attend (E, N, U).
    let enu = |h: &RinexObsHeader| {
        [
            h.antenna_delta_hen[1],
            h.antenna_delta_hen[2],
            h.antenna_delta_hen[0],
        ]
    };
    let base_arp = gnss_engine::models::add(
        &base_marker,
        &Geodetic::from_ecef(&base_marker).from_enu(&enu(hb)),
    );
    let setup = RinexSetup {
        base: rinex_station(hb, ant_b.as_ref()),
        rover: rinex_station(hr, ant_r.as_ref()),
        base_arp,
        antennas_applied: applied,
    };
    opts.rover_arp_offset_enu = enu(hr);
    if applied {
        opts.base_antenna = ant_b.map(|(m, _)| m);
        opts.rover_antenna = ant_r.map(|(m, _)| m);
    }
    (opts, setup)
}

/// Garde les époques dont la seconde GPS (semaine × 604 800 + seconde de semaine) est dans
/// `[start, end]` ; une borne absente ne filtre pas.
pub fn window(epochs: &mut Vec<EpochObs>, start_gps_s: Option<f64>, end_gps_s: Option<f64>) {
    epochs.retain(|e| {
        let (w, tow) = e.t.to_gps();
        let g = w as f64 * 604_800.0 + tow;
        start_gps_s.is_none_or(|s| g >= s) && end_gps_s.is_none_or(|x| g <= x)
    });
}

/// Apparie les époques (même seconde GPS, à 50 ms) et passe chaque paire dans la ligne de base.
pub fn run(
    base: &[EpochObs],
    rover: &[EpochObs],
    nav: &NavStore,
    base_pos: [f64; 3],
    opts: &Options,
) -> Result_ {
    let mut bcfg = BaselineConfig::default();
    bcfg.ppp.mode = if opts.q > 0.0 {
        PosMode::Kinematic { q: opts.q }
    } else {
        PosMode::Static
    };
    bcfg.ppp.rcv_antenna = opts.rover_antenna.clone();
    bcfg.ref_antenna = opts.base_antenna.clone();
    bcfg.avoid_gps_l2w_a = opts.avoid_gps_l2w_base;
    bcfg.avoid_gps_l2w_b = opts.avoid_gps_l2w_rover;
    if let Some(systems) = &opts.systems {
        bcfg.ppp.systems = systems.clone();
    }
    if let Some(elev) = opts.elevation_mask_deg {
        bcfg.ppp.elevation_mask_deg = elev;
    }
    bcfg.ppp.arp_offset_enu = opts.rover_arp_offset_enu;
    // Arc minimal compté en temps, d'après la cadence du rover, et seuil de variance propre aux
    // lignes de base (voir `MIN_ARC_S` et `MAX_VAR_CYCLES2`).
    let interval_s = sampling_interval(rover);
    let min_arc = min_arc_epochs(interval_s);
    if let Some(ar) = bcfg.ppp.ar.as_mut() {
        ar.min_arc_epochs = min_arc;
        ar.max_var_cycles2 = MAX_VAR_CYCLES2;
    }
    // Lettres des constellations traitées : les codes de signal rendus se limitent à elles.
    let letters: Vec<char> = bcfg
        .ppp
        .systems
        .iter()
        .map(|s| gnss_codec::sat::sys_letter(*s))
        .collect();
    let mut bl = Baseline::new(bcfg, base_pos);
    let mut out = Vec::new();
    let mut summary = Summary {
        rover_epochs: rover.len(),
        base_epochs: base.len(),
        interval_s,
        min_arc_epochs: min_arc,
        ..Default::default()
    };
    let (mut sh, mut su, mut ns) = (0.0, 0.0, 0usize);
    let mut i = 0usize;
    for r in rover {
        if opts.deadline.is_some_and(|d| std::time::Instant::now() > d) {
            summary.last_error = Some("durée maximale du calcul atteinte".into());
            break;
        }
        while i < base.len() && r.t.diff(base[i].t) > PAIR_TOL_S {
            i += 1;
        }
        let Some(b) = base.get(i) else { break };
        if (b.t.diff(r.t)).abs() > PAIR_TOL_S {
            continue;
        }
        summary.paired += 1;
        match bl.process_pair(b, r, nav) {
            Ok(s) => {
                summary.solved += 1;
                let g = Geodetic::from_ecef(&s.pos);
                let fixed = s.fixed;
                if fixed {
                    summary.fixed += 1;
                    sh += (s.sigma_enu[0].powi(2) + s.sigma_enu[1].powi(2)).sqrt();
                    su += s.sigma_enu[2];
                }
                ns += s.n_sat;
                let t_unix = s.t.to_unix_utc();
                summary.first_unix.get_or_insert(t_unix);
                summary.last_unix = Some(t_unix);
                out.push(PpkEpoch {
                    t_unix,
                    lat: g.lat.to_degrees(),
                    lon: g.lon.to_degrees(),
                    h: g.h,
                    x: s.pos[0],
                    y: s.pos[1],
                    z: s.pos[2],
                    status: if fixed { "fixed" } else { "float" },
                    sigma_e: s.sigma_enu[0],
                    sigma_n: s.sigma_enu[1],
                    sigma_u: s.sigma_enu[2],
                    n_sat: s.n_sat,
                    ratio: s.ratio,
                });
            }
            Err(e) => {
                summary.errors += 1;
                summary.last_error = Some(e.to_string());
            }
        }
    }
    if summary.solved > 0 {
        summary.fixed_pct = 100.0 * summary.fixed as f64 / summary.solved as f64;
        summary.n_sat_mean = Some(ns as f64 / summary.solved as f64);
        if let Some(last) = out.last() {
            let d = gnss_engine::models::sub(&[last.x, last.y, last.z], &base_pos);
            summary.baseline_km = Some(gnss_engine::models::norm(&d) / 1000.0);
        }
    }
    if summary.fixed > 0 {
        summary.mean_sigma_h_fixed_mm = Some(1000.0 * sh / summary.fixed as f64);
        summary.mean_sigma_u_fixed_mm = Some(1000.0 * su / summary.fixed as f64);
    }
    Result_ {
        epochs: out,
        summary,
        signals: bl
            .signal_codes()
            .split(' ')
            .filter(|c| c.chars().next().is_some_and(|l| letters.contains(&l)))
            .collect::<Vec<_>>()
            .join(" "),
    }
}

/// CSV des positions : une ligne par époque résolue.
pub fn csv(epochs: &[PpkEpoch]) -> String {
    let mut s = String::from(
        "utc,unix_s,lat_deg,lon_deg,h_ell_m,x_m,y_m,z_m,status,sigma_e_m,sigma_n_m,sigma_u_m,n_sat,ratio\n",
    );
    for e in epochs {
        let utc = horodate::Horodate::from_timestamp_millis((e.t_unix * 1000.0).round() as i64)
            .map(|d| d.to_rfc3339_millis())
            .unwrap_or_default();
        let _ = writeln!(
            s,
            "{utc},{:.3},{:.9},{:.9},{:.4},{:.4},{:.4},{:.4},{},{:.4},{:.4},{:.4},{},{:.2}",
            e.t_unix,
            e.lat,
            e.lon,
            e.h,
            e.x,
            e.y,
            e.z,
            e.status,
            e.sigma_e,
            e.sigma_n,
            e.sigma_u,
            e.n_sat,
            e.ratio
        );
    }
    s
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_engine::sim::{Motion, SimConfig, SimWorld};

    /// Diagnostic sur des fichiers (PPK_BASE, PPK_ROVER, PPK_BASE_POS=x,y,z) : par constellation,
    /// époques résolues et dernière erreur.
    #[test]
    #[ignore]
    fn diagnostic_fichiers() {
        let (Ok(bp), Ok(rp), Ok(pos)) = (
            std::env::var("PPK_BASE"),
            std::env::var("PPK_ROVER"),
            std::env::var("PPK_BASE_POS"),
        ) else {
            return;
        };
        let v: Vec<f64> = pos.split(',').map(|x| x.parse().unwrap()).collect();
        let base_pos = [v[0], v[1], v[2]];
        let near = gnss_codec::time::now_unix_ms() as f64 / 1000.0;
        let b = decode(&std::fs::read(&bp).unwrap(), Some(near));
        let r = decode(&std::fs::read(&rp).unwrap(), Some(near));
        let mut nav = b.nav.clone();
        nav.merge(&r.nav);
        let first_r = &r.epochs[0];
        eprintln!(
            "rover : {} époques, 1re {:?} ; base : {} époques, 1re {:?} ; nav {} sats",
            r.epochs.len(),
            first_r.t,
            b.epochs.len(),
            b.epochs[0].t,
            nav.sats().len()
        );
        for so in &first_r.sats {
            eprintln!(
                "  rover {:?} chan {:?} : {}",
                so.sat,
                so.glo_channel,
                so.signals
                    .iter()
                    .map(|x| format!(
                        "{}{} code {:?}",
                        x.sig.band,
                        x.sig.attr,
                        x.code.map(|c| c as i64)
                    ))
                    .collect::<Vec<_>>()
                    .join(" | ")
            );
        }
        for keep in ["G", "E", "C", "R", "GE", "GEC", "GERC"] {
            let filt = |e: &EpochObs| EpochObs {
                t: e.t,
                station_id: e.station_id,
                sats: e
                    .sats
                    .iter()
                    .filter(|s| keep.contains(gnss_codec::sat::sys_letter(s.sat.sys)))
                    .cloned()
                    .collect(),
            };
            let be: Vec<EpochObs> = b.epochs.iter().map(filt).collect();
            let re: Vec<EpochObs> = r.epochs.iter().map(filt).collect();
            let res = run(&be, &re, &nav, base_pos, &Options::default());
            eprintln!(
                "{keep:5} : appariées {} résolues {} fixées {} erreurs {} : {:?}",
                res.summary.paired,
                res.summary.solved,
                res.summary.fixed,
                res.summary.errors,
                res.summary.last_error
            );
        }
    }

    /// Base immobile et rover sur un cercle de 20 m (période 60 s, ≈ 2 m/s), deux mondes de même
    /// graine satellite : positions PPK au centimètre de la vérité, la plupart fixées.
    #[test]
    fn rover_en_cercle() {
        let start = Epoch::from_utc(2026, 10, 31, 10, 0, 0.0);
        let n = 150usize;
        let mk = |lat: f64, h: f64, rcv: u64, motion: Motion| SimConfig {
            start,
            duration_s: n as f64,
            interval_s: 1.0,
            marker: Geodetic {
                lat: lat.to_radians(),
                lon: 3.0f64.to_radians(),
                h,
            },
            seed: 7,
            receiver_seed: rcv,
            clk_rcv_s: 1.0e-4 * rcv as f64,
            motion,
            ..Default::default()
        };
        let mut wa = SimWorld::new(mk(45.0, 300.0, 1, Motion::Static));
        let mut wb = SimWorld::new(mk(
            45.001,
            305.0,
            2,
            Motion::Circle {
                radius_m: 20.0,
                period_s: 60.0,
            },
        ));
        let mut base = Vec::new();
        let mut rover = Vec::new();
        let mut truth = Vec::new();
        for k in 0..n {
            let t = start + k as f64;
            base.push(wa.next_epoch(t));
            // Une époque de rover sur dix manque (lien perdu) : pas d'extrapolation attendue.
            if k % 10 != 7 {
                rover.push(wb.next_epoch(t));
                truth.push(wb.truth_position(t));
            }
        }
        let mut nav = wa.nav.clone();
        nav.merge(&wb.nav);
        let base_pos = wa.truth_position(start);
        let res = run(&base, &rover, &nav, base_pos, &Options::default());
        let s = &res.summary;
        println!("{}", serde_json::to_string_pretty(s).unwrap());
        assert_eq!(s.paired, rover.len());
        assert!(s.solved >= rover.len() - 2, "{s:?}");
        assert!(s.fixed_pct > 60.0, "{s:?}");
        // Écart à la vérité sur les époques fixées de la seconde moitié (après convergence).
        let mut worst = 0.0f64;
        let mut n_fixed = 0;
        for (e, tr) in res.epochs.iter().zip(truth.iter()) {
            if e.status != "fixed" || e.t_unix < start.to_unix_utc() + 60.0 {
                continue;
            }
            let d = gnss_engine::models::sub(&[e.x, e.y, e.z], tr);
            let enu = Geodetic::from_ecef(tr).to_enu(&d);
            let h = (enu[0].powi(2) + enu[1].powi(2)).sqrt();
            worst = worst.max(h).max(enu[2].abs() / 2.0);
            n_fixed += 1;
        }
        assert!(n_fixed > 40, "{n_fixed}");
        assert!(worst < 0.03, "pire écart {worst:.3} m");
        let text = csv(&res.epochs);
        assert_eq!(text.lines().count(), res.epochs.len() + 1);
        assert!(text.lines().nth(1).unwrap().contains(",fixed,") || text.contains(",float,"));
    }

    /// Deux mondes simulés de mêmes satellites, à 12 km, cadence 30 s, antennes à des hauteurs
    /// différentes (1,5 m et 0,8 m) ; rend (dossier, fichiers base / rover / nav, repère vrai de
    /// la base, repère vrai du rover).
    fn paire_rinex(n: usize) -> (tempfile::TempDir, [String; 3], [f64; 3], [f64; 3]) {
        paire_rinex_antennes(
            n,
            [("ANTBASE        NONE", 0.0), ("ANTROVR        NONE", 0.0)],
        )
    }

    /// Comme `paire_rinex`, avec le nom d'antenne écrit dans chaque en-tête (base, rover) et le
    /// décalage vertical de son centre de phase au-dessus de l'ARP (m, le même sur toutes les
    /// bandes) : les mesures sont celles du centre de phase, l'en-tête ne donne que la hauteur de
    /// l'ARP.
    fn paire_rinex_antennes(
        n: usize,
        antennes: [(&str, f64); 2],
    ) -> (tempfile::TempDir, [String; 3], [f64; 3], [f64; 3]) {
        use gnss_engine::products::{write_rinex_nav, write_rinex_obs};
        let start = Epoch::from_utc(2026, 10, 31, 10, 0, 0.0);
        let mk = |lat: f64, lon: f64, h: f64, rcv: u64, arp_h: f64| SimConfig {
            start,
            duration_s: 30.0 * n as f64,
            interval_s: 30.0,
            marker: Geodetic {
                lat: lat.to_radians(),
                lon: lon.to_radians(),
                h,
            },
            seed: 7,
            receiver_seed: rcv,
            clk_rcv_s: 1.0e-4 * rcv as f64,
            arp_offset_enu: [0.0, 0.0, arp_h],
            ..Default::default()
        };
        let dir = tempfile::tempdir().unwrap();
        let mut truths = Vec::new();
        let mut paths = Vec::new();
        let mut nav = NavStore::new();
        for (name, mut cfg, (antenne, pco_up)) in [
            ("BASE", mk(45.0, 3.0, 300.0, 1, 1.5), antennes[0]),
            ("ROVR", mk(45.1, 3.05, 420.0, 2, 0.8), antennes[1]),
        ] {
            let arp = cfg.arp_offset_enu;
            cfg.arp_offset_enu[2] += pco_up;
            let mut header = RinexObsHeader {
                marker: name.into(),
                receiver_type: "RTKC GNSS-SIM".into(),
                antenna_type: antenne.into(),
                antenna_delta_hen: [arp[2], arp[0], arp[1]],
                interval: Some(30.0),
                ..Default::default()
            };
            for (sys, sigs) in &cfg.signals {
                let types = sigs
                    .iter()
                    .flat_map(|g| {
                        [
                            format!("C{}{}", g.band, g.attr),
                            format!("L{}{}", g.band, g.attr),
                        ]
                    })
                    .collect();
                header.obs_types.insert(*sys, types);
            }
            let mut w = SimWorld::new(cfg);
            let obs = w.generate();
            truths.push(w.truth_position(start));
            nav.merge(&w.nav);
            let f = dir.path().join(format!("{name}.obs"));
            std::fs::write(&f, write_rinex_obs(&header, &obs)).unwrap();
            paths.push(f.to_str().unwrap().to_string());
        }
        let f = dir.path().join("brdc.nav");
        std::fs::write(&f, write_rinex_nav(&nav)).unwrap();
        paths.push(f.to_str().unwrap().to_string());
        let [b, r, v]: [String; 3] = paths.try_into().unwrap();
        (dir, [b, r, v], truths[0], truths[1])
    }

    /// Chemin RINEX du banc « lignes de base réelles » : depuis le repère publié de la base et
    /// les hauteurs d'antenne des en-têtes, le repère du rover est retrouvé au centimètre, avec
    /// des ambiguïtés fixées ; sans la hauteur d'antenne de la base, l'écart vaudrait 0,7 m.
    #[test]
    fn paire_rinex_reperes_et_hauteurs_d_antenne() {
        let (_dir, [b, r, v], base_truth, rover_truth) = paire_rinex(120);
        let pair = read_rinex_pair(&b, &r, &[v]).unwrap();
        assert_eq!(pair.base.epochs.len(), pair.rover.epochs.len());
        assert!(pair.rover.epochs.len() >= 120);
        let opts = Options {
            q: 0.0,
            elevation_mask_deg: Some(15.0),
            ..Default::default()
        };
        let (opts, setup) = rinex_setup(&pair, base_truth, None, opts);
        // ARP de la base : 1,5 m au-dessus de son repère ; rover rendu à son repère (0,8 m).
        let up = gnss_engine::models::norm(&gnss_engine::models::sub(&setup.base_arp, &base_truth));
        assert!((up - 1.5).abs() < 1e-6, "{up}");
        assert_eq!(opts.rover_arp_offset_enu, [0.0, 0.0, 0.8]);
        assert_eq!(setup.base.marker, "BASE");
        assert_eq!(setup.rover.antenna_delta_hen, [0.8, 0.0, 0.0]);
        assert!(!setup.antennas_applied && opts.base_antenna.is_none());
        let res = run(
            &pair.base.epochs,
            &pair.rover.epochs,
            &pair.nav,
            setup.base_arp,
            &opts,
        );
        let s = &res.summary;
        assert_eq!(s.paired, pair.rover.epochs.len());
        assert!(s.fixed_pct > 50.0, "{s:?}");
        assert!(
            res.signals.contains("G1C") && res.signals.contains("E1C"),
            "{}",
            res.signals
        );
        let last = res
            .epochs
            .iter()
            .rev()
            .find(|e| e.status == "fixed")
            .unwrap();
        let d = gnss_engine::models::sub(&[last.x, last.y, last.z], &rover_truth);
        let enu = Geodetic::from_ecef(&rover_truth).to_enu(&d);
        assert!(
            enu[0].hypot(enu[1]) < 0.03 && enu[2].abs() < 0.05,
            "écart au repère du rover : {enu:?}"
        );

        // Galileo seul, sur la première demi-heure : la fenêtre et le choix des constellations
        // sont respectés (moins d'époques, aucun signal GPS retenu).
        let mut pair = pair;
        let (w, tow) = pair.rover.epochs[0].t.to_gps();
        let t0 = w as f64 * 604_800.0 + tow;
        window(&mut pair.base.epochs, Some(t0), Some(t0 + 1800.0));
        window(&mut pair.rover.epochs, Some(t0), Some(t0 + 1800.0));
        assert_eq!(pair.rover.epochs.len(), 61);
        let opts = Options {
            systems: Some(vec![Sys::Galileo]),
            ..opts
        };
        let res = run(
            &pair.base.epochs,
            &pair.rover.epochs,
            &pair.nav,
            setup.base_arp,
            &opts,
        );
        assert_eq!(res.summary.paired, 61);
        assert!(res.summary.solved > 50, "{:?}", res.summary);
        assert!(!res.signals.contains('G'), "{}", res.signals);
        assert!(res.summary.n_sat_mean.unwrap() < 12.0, "{:?}", res.summary);
    }

    /// Arc minimal compté en temps : 10 s d'arc et au moins deux époques, d'après la cadence
    /// mesurée sur les époques du rover (médiane, insensible aux trous).
    #[test]
    fn cadence_et_arc_minimal() {
        let t0 = Epoch::from_utc(2026, 10, 31, 10, 0, 0.0);
        let serie = |secondes: &[f64]| -> Vec<EpochObs> {
            secondes
                .iter()
                .map(|s| EpochObs {
                    t: t0 + *s,
                    station_id: 1,
                    sats: Vec::new(),
                })
                .collect()
        };
        assert_eq!(sampling_interval(&serie(&[])), None);
        assert_eq!(sampling_interval(&serie(&[0.0])), None);
        assert_eq!(
            sampling_interval(&serie(&[0.0, 30.0, 60.0, 90.0])),
            Some(30.0)
        );
        // Trous (lien perdu) et époque en double : la cadence reste celle du récepteur.
        assert_eq!(
            sampling_interval(&serie(&[0.0, 1.0, 2.0, 2.0, 3.0, 9.0, 10.0, 11.0])),
            Some(1.0)
        );
        assert_eq!(sampling_interval(&serie(&[0.0, 0.2, 0.4, 0.6])), Some(0.2));
        // 10 époques à 1 Hz (l'ancien réglage), 2 à 30 s (au lieu de 10 : 4,5 min), 10 s d'arc
        // au-delà de 1 Hz, et l'ancien réglage quand la cadence est inconnue.
        for (dt, n) in [
            (Some(1.0), 10),
            (Some(30.0), 2),
            (Some(15.0), 2),
            (Some(5.0), 2),
            (Some(2.0), 5),
            (Some(0.2), 50),
            (Some(0.1), 100),
            (Some(0.0), 10),
            (None, 10),
        ] {
            assert_eq!(min_arc_epochs(dt), n, "cadence {dt:?}");
        }
    }

    /// Délai de première fixation à 30 s (stations de référence) : avec l'arc minimal de
    /// 10 époques et le seuil de variance du PPP, jamais avant 4,5 min ; avec l'arc compté en
    /// temps et le seuil des lignes de base, dans les deux premières minutes, sans fausse
    /// fixation (plus de 5 cm en plan ou 10 cm en hauteur) ensuite.
    #[test]
    fn premiere_fixation_a_30_s() {
        let (_dir, [b, r, v], base_truth, rover_truth) = paire_rinex(40);
        let pair = read_rinex_pair(&b, &r, &[v]).unwrap();
        for q in [0.0, DEFAULT_Q] {
            let opts = Options {
                q,
                elevation_mask_deg: Some(15.0),
                ..Default::default()
            };
            let (opts, setup) = rinex_setup(&pair, base_truth, None, opts);
            let res = run(
                &pair.base.epochs,
                &pair.rover.epochs,
                &pair.nav,
                setup.base_arp,
                &opts,
            );
            assert_eq!(res.summary.interval_s, Some(30.0));
            assert_eq!(res.summary.min_arc_epochs, 2);
            let premiere = res
                .epochs
                .iter()
                .position(|e| e.status == "fixed")
                .expect("aucune époque fixée");
            assert!(
                premiere <= 4,
                "q = {q} : première fixation à l'époque {premiere}"
            );
            let geo = Geodetic::from_ecef(&rover_truth);
            for e in res.epochs.iter().filter(|e| e.status == "fixed") {
                let enu = geo.to_enu(&gnss_engine::models::sub(&[e.x, e.y, e.z], &rover_truth));
                assert!(
                    enu[0].hypot(enu[1]) < 0.05 && enu[2].abs() < 0.10,
                    "q = {q} : époque fixée fausse, {enu:?}"
                );
            }
            assert!(res.summary.fixed_pct > 85.0, "q = {q} : {:?}", res.summary);
        }
    }

    /// Calibrations d'antenne : appliquées seulement si les deux antennes sont dans l'ANTEX.
    #[test]
    fn antennes_les_deux_ou_aucune() {
        let (_dir, [b, r, v], base_truth, _) = paire_rinex(4);
        let pair = read_rinex_pair(&b, &r, &[v]).unwrap();
        let model = |name: &str| AntennaModel {
            name: name.into(),
            ..Default::default()
        };
        let mut atx = Antex::default();
        atx.receivers.insert(
            ("ANTBASE        NONE".into(), String::new()),
            model("ANTBASE        NONE"),
        );
        let (opts, setup) = rinex_setup(&pair, base_truth, Some(&atx), Options::default());
        assert!(setup.base.antenna_in_antex && !setup.rover.antenna_in_antex);
        assert_eq!(setup.base.antenna_calibration, Some(AntennaMatch::Exact));
        assert_eq!(setup.rover.antenna_calibration, None);
        assert!(!setup.antennas_applied);
        assert!(opts.base_antenna.is_none() && opts.rover_antenna.is_none());
        atx.receivers.insert(
            ("ANTROVR        NONE".into(), String::new()),
            model("ANTROVR        NONE"),
        );
        let (opts, setup) = rinex_setup(&pair, base_truth, Some(&atx), Options::default());
        assert!(setup.antennas_applied);
        assert_eq!(opts.base_antenna.unwrap().name, "ANTBASE        NONE");
        assert_eq!(opts.rover_antenna.unwrap().name, "ANTROVR        NONE");
        // Fichier absent : une erreur, pas une panique.
        assert!(read_rinex_pair("absent.obs", &r, &[]).is_err());
    }

    /// Radôme non calibré : la calibration du même type sans radôme est appliquée, et signalée.
    /// Paire simulée dont les centres de phase sont à 6 cm (base) et 15 cm (rover) au-dessus de
    /// l'ARP ; l'en-tête du rover annonce un radôme (« SCIS ») que l'ANTEX ne connaît pas. Avant,
    /// aucune calibration n'était appliquée à la paire : le repère du rover sortait 9 cm trop haut
    /// (la différence des deux centres de phase). Avec le repli, il est retrouvé au centimètre.
    #[test]
    fn calibration_sans_radome_en_repli() {
        let (_dir, [b, r, v], base_truth, rover_truth) = paire_rinex_antennes(
            80,
            [("ANTBASE        NONE", 0.06), ("ANTROVR        SCIS", 0.15)],
        );
        let pair = read_rinex_pair(&b, &r, &[v]).unwrap();
        let model = |name: &str, up: f64| AntennaModel {
            name: name.into(),
            pco: [('G', 1), ('G', 2), ('G', 5), ('E', 1), ('E', 5), ('E', 7)]
                .into_iter()
                .map(|k| (k, [0.0, 0.0, up]))
                .collect(),
            ..Default::default()
        };
        let mut atx = Antex::default();
        for (name, up) in [("ANTBASE        NONE", 0.06), ("ANTROVR        NONE", 0.15)] {
            atx.receivers
                .insert((name.into(), String::new()), model(name, up));
        }
        let opts = Options {
            q: 0.0,
            elevation_mask_deg: Some(15.0),
            ..Default::default()
        };
        // Écart vertical de la dernière solution fixée au repère vrai du rover (m).
        let hauteur = |atx: Option<&Antex>| {
            let (opts, setup) = rinex_setup(&pair, base_truth, atx, opts.clone());
            let res = run(
                &pair.base.epochs,
                &pair.rover.epochs,
                &pair.nav,
                setup.base_arp,
                &opts,
            );
            let last = res
                .epochs
                .iter()
                .rev()
                .find(|e| e.status == "fixed")
                .expect("aucune époque fixée");
            let d = gnss_engine::models::sub(&[last.x, last.y, last.z], &rover_truth);
            (Geodetic::from_ecef(&rover_truth).to_enu(&d)[2], setup, opts)
        };
        let (du, setup, opts) = hauteur(Some(&atx));
        assert!(setup.antennas_applied);
        assert_eq!(setup.base.antenna_calibration, Some(AntennaMatch::Exact));
        assert_eq!(
            setup.rover.antenna_calibration,
            Some(AntennaMatch::NoRadome)
        );
        assert_eq!(setup.rover.antenna, "ANTROVR        SCIS");
        assert_eq!(
            setup.rover.antenna_model.as_deref(),
            Some("ANTROVR        NONE")
        );
        assert_eq!(opts.rover_antenna.unwrap().name, "ANTROVR        NONE");
        assert!(du.abs() < 0.02, "avec le repli : {du:.3} m");
        // Le compte rendu JSON le dit en clair.
        let json = serde_json::to_value(&setup).unwrap();
        assert_eq!(json["rover"]["antenna_calibration"], "no_radome");
        assert_eq!(json["base"]["antenna_calibration"], "exact");
        // Sans calibration (ce que donnait la paire avant le repli) : 9 cm trop haut.
        let (du, setup, _) = hauteur(None);
        assert!(!setup.antennas_applied);
        assert!((du - 0.09).abs() < 0.02, "sans calibration : {du:.3} m");
    }

    #[test]
    fn csv_et_bilan_vides() {
        assert_eq!(csv(&[]).lines().count(), 1);
        let nav = NavStore::new();
        let r = run(&[], &[], &nav, [4e6, 3e5, 4.9e6], &Options::default());
        assert_eq!(r.summary.paired, 0);
        assert!(r.epochs.is_empty());
        let d = decode(b"pas du RTCM", Some(1_700_000_000.0));
        assert!(d.epochs.is_empty() && d.position.is_none());
    }
}
