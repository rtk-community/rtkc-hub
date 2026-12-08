//! Suivi du ciel et des signaux d'une base : azimut/élévation des satellites (éphémérides du flux
//! et position de la station), C/N0 par signal, pertes de verrouillage, et « suite » des messages
//! RTCM (types par salve, cadence, intervalles). Alimente `stream_sky` (une ligne par minute) pour
//! le skyplot, la courbe SNR/élévation d'une base et les graphiques globaux du réseau.

use gnss_codec::frame::Framer;
use gnss_codec::sat::{Sat, Sys};
use gnss_engine::eph::NavStore;
use gnss_engine::models::{azimuth_elevation, Geodetic};
use gnss_engine::obs::EpochObs;
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;
use serde::Serialize;
use serde_json::{json, Value};
use std::collections::{BTreeMap, HashMap};

/// Observations accumulées pour un satellite dans la fenêtre.
#[derive(Default, Debug)]
struct SatAcc {
    cnr: BTreeMap<String, Vec<f64>>,
    n: u32,
    slips: u32,
    az: Option<f64>,
    el: Option<f64>,
}

/// Instantané d'un satellite (JSON de `stream_sky.sats`).
#[derive(Debug, Serialize, Clone)]
pub struct SatSnap {
    pub sat: String,
    pub sys: String,
    pub az: Option<f64>,
    pub el: Option<f64>,
    /// C/N0 médian par signal (dB-Hz), p. ex. {"1C": 45.0, "2W": 38.0}.
    pub cnr: BTreeMap<String, f64>,
    pub n: u32,
    pub slips: u32,
}

/// Suite des messages RTCM sur la fenêtre.
#[derive(Debug, Serialize, Clone, Default)]
pub struct Suite {
    /// Séquence de types la plus fréquente dans une salve (une époque), et sa part des salves.
    pub pattern: String,
    pub pattern_share: f64,
    /// Nombre de salves et cadence moyenne entre salves (s).
    pub bursts: u32,
    pub cadence_s: Option<f64>,
    /// Gigue de la cadence (écart-type, s).
    pub jitter_s: Option<f64>,
    /// Par type : nombre et intervalle moyen (s).
    pub types: BTreeMap<u16, TypeStat>,
    /// Datation des époques : pas de la grille (1 s, ou la cadence si plus rapide), fraction
    /// médiane de la seconde, et plus grand écart à la grille (s, signé).
    pub epoch_grid_s: Option<f64>,
    pub epoch_fraction_s: Option<f64>,
    pub epoch_off_grid_s: Option<f64>,
    /// Phases reçues et phases signalées en demi-cycle non résolu.
    pub phases: u32,
    pub half_cycles: u32,
    /// Signaux observés, système + bande + attribut (« G1C », « E5Q »…).
    pub signals: Vec<String>,
    /// Qualité par signal (multitrajet, sauts, complétude), seuils IGS.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub sigqc: Option<gnss_engine::sigqc::SigQcWindow>,
    /// Identifiants de station (MSM) vus dans la fenêtre ; plus d'un : sources mêlées.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub station_ids: Vec<u16>,
}

#[derive(Debug, Serialize, Clone, Default)]
pub struct TypeStat {
    pub n: u32,
    pub interval_s: Option<f64>,
}

/// Éphémérides mises en commun entre les bases suivies : un flux sans éphémérides (beaucoup de
/// stations n'envoient que MSM + 1005/1033) obtient quand même azimut et élévation.
pub type SharedNav = std::sync::Arc<std::sync::Mutex<NavStore>>;

pub struct SkyAnalyzer {
    feeder: Feeder,
    shared: Option<SharedNav>,
    shared_sync_n: usize,
    framer: Framer,
    sigqc: gnss_engine::sigqc::SignalQc,
    station: Option<([f64; 3], Geodetic)>,
    sats: HashMap<Sat, SatAcc>,
    // Suite : salves (types) et instants d'arrivée.
    burst: Vec<u16>,
    last_frame_ms: i64,
    burst_starts: Vec<i64>,
    bursts: HashMap<String, u32>,
    type_times: HashMap<u16, Vec<i64>>,
    window_start_ms: i64,
    // Datation, demi-cycles et signaux des époques.
    epoch_fracs: Vec<f64>,
    phases: u32,
    half_cycles: u32,
    signals: std::collections::BTreeSet<String>,
    station_ids: std::collections::BTreeSet<u16>,
    /// Identifiant analysé (le premier vu) ; les autres sont seulement relevés : deux
    /// récepteurs mêlés faussaient C/N0, complétude et multitrajet (audit du 8/11).
    primary_id: Option<u16>,
}

impl SkyAnalyzer {
    pub fn new(station_ecef: Option<[f64; 3]>) -> Self {
        let mut s = SkyAnalyzer {
            feeder: Feeder::new(),
            shared: None,
            shared_sync_n: 0,
            framer: Framer::default(),
            sigqc: gnss_engine::sigqc::SignalQc::new(),
            station: None,
            sats: HashMap::new(),
            burst: Vec::new(),
            last_frame_ms: 0,
            burst_starts: Vec::new(),
            bursts: HashMap::new(),
            type_times: HashMap::new(),
            window_start_ms: 0,
            epoch_fracs: Vec::new(),
            phases: 0,
            half_cycles: 0,
            signals: Default::default(),
            station_ids: Default::default(),
            primary_id: None,
        };
        s.set_station(station_ecef);
        s
    }

    pub fn set_station(&mut self, ecef: Option<[f64; 3]>) {
        self.station = ecef
            .filter(|p| p.iter().any(|v| *v != 0.0))
            .map(|p| (p, Geodetic::from_ecef(&p)));
    }

    /// Branche le magasin commun : les éphémérides du flux y sont versées, et il sert de recours
    /// pour les satellites dont le flux n'a pas d'éphéméride.
    pub fn with_shared_nav(mut self, shared: SharedNav) -> Self {
        self.shared = Some(shared);
        self
    }

    pub fn nav(&self) -> &NavStore {
        &self.feeder.nav
    }

    /// Octets reçus à `now_ms` (ms Unix).
    pub fn push(&mut self, data: &[u8], now_ms: i64) {
        if self.window_start_ms == 0 {
            self.window_start_ms = now_ms;
        }
        // Suite des messages : salves séparées par un silence > 150 ms.
        self.framer.push(data);
        while let Some(f) = self.framer.next_frame() {
            let t = f.msg_type();
            if self.last_frame_ms > 0 && now_ms - self.last_frame_ms > 150 && !self.burst.is_empty()
            {
                self.close_burst();
            }
            if self.burst.is_empty() {
                self.burst_starts.push(now_ms);
            }
            self.burst.push(t);
            self.type_times.entry(t).or_default().push(now_ms);
            self.last_frame_ms = now_ms;
        }
        // Observations : éphémérides et époques MSM.
        let now = Epoch::from_unix_utc(now_ms as f64 / 1000.0);
        for epoch in self.feeder.push(data, now) {
            self.station_ids.insert(epoch.station_id);
            if *self.primary_id.get_or_insert(epoch.station_id) == epoch.station_id {
                self.on_epoch(&epoch);
            }
        }
        // Nouvelles éphémérides du flux : versées au magasin commun.
        if let Some(shared) = &self.shared {
            let n = self.feeder.nav.len();
            if n != self.shared_sync_n {
                self.shared_sync_n = n;
                if let Ok(mut g) = shared.lock() {
                    for sat in self.feeder.nav.sats() {
                        for e in self.feeder.nav.all(sat) {
                            g.insert(e.clone());
                        }
                    }
                }
            }
        }
    }

    fn close_burst(&mut self) {
        if self.burst.is_empty() {
            return;
        }
        let key = self
            .burst
            .iter()
            .map(|t| t.to_string())
            .collect::<Vec<_>>()
            .join(" ");
        *self.bursts.entry(key).or_default() += 1;
        self.burst.clear();
    }

    fn on_epoch(&mut self, e: &EpochObs) {
        // Temps d'émission approché (≈ 75 ms avant réception) pour la géométrie : suffisant
        // pour l'azimut et l'élévation (erreur < 0,01°).
        let t_tx = e.t - 0.075;
        self.epoch_fracs.push(e.t.frac);
        self.sigqc.push(e);
        for so in &e.sats {
            let acc = self.sats.entry(so.sat).or_default();
            acc.n += 1;
            for sig in &so.signals {
                self.signals.insert(format!(
                    "{}{}{}",
                    sys_code(so.sat.sys),
                    sig.sig.band,
                    sig.sig.attr
                ));
                if sig.phase.is_some() {
                    self.phases += 1;
                    if sig.half_cycle {
                        self.half_cycles += 1;
                    }
                }
                if let Some(c) = sig.cnr {
                    if c > 0.0 {
                        acc.cnr
                            .entry(format!("{}{}", sig.sig.band, sig.sig.attr))
                            .or_default()
                            .push(c);
                    }
                }
                if sig.slip {
                    acc.slips += 1;
                }
            }
            if let Some((ecef, geo)) = &self.station {
                let pos = match self.feeder.nav.select(so.sat, t_tx) {
                    Some(eph) => Some(eph.state(t_tx).pos),
                    None => self.shared.as_ref().and_then(|sh| {
                        let g = sh.lock().ok()?;
                        g.select(so.sat, t_tx).map(|e| e.state(t_tx).pos)
                    }),
                };
                if let Some(pos) = pos {
                    let (az, el) = azimuth_elevation(geo, ecef, &pos);
                    acc.az = Some(az.to_degrees().rem_euclid(360.0));
                    acc.el = Some(el.to_degrees());
                }
            }
        }
    }

    /// Clôt la fenêtre : instantané des satellites et suite des messages, puis remise à zéro.
    pub fn close_window(&mut self, now_ms: i64) -> (Vec<SatSnap>, Suite) {
        self.close_burst();
        let elevations: HashMap<Sat, f64> = self
            .sats
            .iter()
            .filter_map(|(s, a)| a.el.map(|e| (*s, e)))
            .collect();
        let sigqc =
            (!self.sats.is_empty()).then(|| self.sigqc.close(&|s| elevations.get(&s).copied()));
        let mut sats: Vec<SatSnap> = self
            .sats
            .drain()
            .map(|(sat, acc)| SatSnap {
                sat: sat.to_string(),
                sys: sys_code(sat.sys).to_string(),
                az: acc.az.map(|v| (v * 10.0).round() / 10.0),
                el: acc.el.map(|v| (v * 10.0).round() / 10.0),
                cnr: acc
                    .cnr
                    .into_iter()
                    .map(|(k, mut v)| {
                        v.sort_by(f64::total_cmp);
                        (k, (v[v.len() / 2] * 10.0).round() / 10.0)
                    })
                    .collect(),
                n: acc.n,
                slips: acc.slips,
            })
            .collect();
        sats.sort_by(|a, b| a.sat.cmp(&b.sat));

        let total: u32 = self.bursts.values().sum();
        let (pattern, best) = self
            .bursts
            .iter()
            .max_by_key(|(_, n)| **n)
            .map(|(k, n)| (k.clone(), *n))
            .unwrap_or_default();
        let (cadence_s, jitter_s) = intervals(&self.burst_starts);
        let span_s = ((now_ms - self.window_start_ms).max(1)) as f64 / 1000.0;
        let types = self
            .type_times
            .iter()
            .map(|(t, times)| {
                let n = times.len() as u32;
                let interval_s = if n >= 2 {
                    intervals(times).0
                } else if n == 1 {
                    Some(span_s)
                } else {
                    None
                };
                (*t, TypeStat { n, interval_s })
            })
            .collect();
        let (epoch_grid_s, epoch_fraction_s, epoch_off_grid_s) =
            epoch_grid(&self.epoch_fracs, cadence_s);
        let suite = Suite {
            epoch_grid_s,
            epoch_fraction_s,
            epoch_off_grid_s,
            phases: self.phases,
            half_cycles: self.half_cycles,
            signals: std::mem::take(&mut self.signals).into_iter().collect(),
            station_ids: std::mem::take(&mut self.station_ids).into_iter().collect(),
            sigqc,
            pattern,
            pattern_share: if total > 0 {
                best as f64 / total as f64
            } else {
                0.0
            },
            bursts: total,
            cadence_s,
            jitter_s,
            types,
        };
        self.bursts.clear();
        self.burst_starts.clear();
        self.type_times.clear();
        self.epoch_fracs.clear();
        self.phases = 0;
        self.half_cycles = 0;
        self.window_start_ms = now_ms;
        (sats, suite)
    }
}

/// Datation des époques sur la fenêtre : pas de la grille attendue (1 s, ou la cadence des
/// salves si elle est plus rapide : 0,1 / 0,2 / 0,25 / 0,5 s), fraction médiane de la seconde, et
/// plus grand écart à la grille (signé, s). Rien sans époque.
fn epoch_grid(fracs: &[f64], cadence_s: Option<f64>) -> (Option<f64>, Option<f64>, Option<f64>) {
    if fracs.is_empty() {
        return (None, None, None);
    }
    let grid = match cadence_s {
        Some(c) if c < 0.9 => [0.1, 0.2, 0.25, 0.5]
            .into_iter()
            .min_by(|a, b| (a - c).abs().total_cmp(&(b - c).abs()))
            .unwrap_or(1.0),
        _ => 1.0,
    };
    let mut sorted = fracs.to_vec();
    sorted.sort_by(f64::total_cmp);
    let median = sorted[sorted.len() / 2];
    let worst = fracs
        .iter()
        .map(|f| {
            let k = (f / grid).round();
            f - k * grid
        })
        .max_by(|a, b| a.abs().total_cmp(&b.abs()))
        .unwrap_or(0.0);
    let ms = |v: f64| (v * 1000.0).round() / 1000.0;
    (Some(grid), Some(ms(median)), Some(ms(worst)))
}

/// Moyenne et écart-type des intervalles (s) entre instants successifs (ms).
fn intervals(times: &[i64]) -> (Option<f64>, Option<f64>) {
    if times.len() < 2 {
        return (None, None);
    }
    let d: Vec<f64> = times
        .windows(2)
        .map(|w| (w[1] - w[0]) as f64 / 1000.0)
        .collect();
    let mean = d.iter().sum::<f64>() / d.len() as f64;
    let var = d.iter().map(|x| (x - mean).powi(2)).sum::<f64>() / d.len() as f64;
    (
        Some((mean * 1000.0).round() / 1000.0),
        Some((var.sqrt() * 1000.0).round() / 1000.0),
    )
}

pub fn sys_code(s: Sys) -> &'static str {
    s.code()
}

/// Ligne `stream_sky` prête à insérer.
pub fn to_json(sats: &[SatSnap], suite: &Suite) -> (Value, Value) {
    (
        json!(sats),
        serde_json::to_value(suite).unwrap_or(Value::Null),
    )
}

/// Signaux communs minimaux pour juger deux fenêtres du ciel.
pub const DUP_MIN_COMMON: usize = 30;
/// Part de C/N0 strictement égaux (au dixième) au-delà de laquelle deux flux sont jugés identiques.
/// Deux récepteurs distincts sur la même antenne diffèrent de 0,1 à 0,7 dB sur presque tous les
/// signaux ; l'égalité fortuite au dixième reste rare (≈ 10 à 20 %).
pub const DUP_MIN_EQUAL_RATIO: f64 = 0.8;
/// Fenêtres consécutives jugées identiques avant l'alerte.
pub const DUP_STREAK: u32 = 3;

/// Compare deux fenêtres du ciel : (signaux communs, signaux de C/N0 égal au dixième).
pub fn cnr_overlap(a: &[SatSnap], b: &[SatSnap]) -> (usize, usize) {
    let idx: HashMap<&str, &SatSnap> = b.iter().map(|s| (s.sat.as_str(), s)).collect();
    let (mut common, mut equal) = (0, 0);
    for sa in a {
        let Some(sb) = idx.get(sa.sat.as_str()) else {
            continue;
        };
        for (sig, va) in &sa.cnr {
            if let Some(vb) = sb.cnr.get(sig) {
                common += 1;
                if (va * 10.0).round() == (vb * 10.0).round() {
                    equal += 1;
                }
            }
        }
    }
    (common, equal)
}

/// Deux fenêtres portent-elles les mêmes observations (même récepteur derrière deux mountpoints) ?
pub fn looks_duplicated(common: usize, equal: usize) -> bool {
    common >= DUP_MIN_COMMON && equal as f64 >= DUP_MIN_EQUAL_RATIO * common as f64
}

/// C/N0 à résolution grossière : toutes les valeurs sont des multiples de 0,5 dB-Hz (MSM4 : C/N0 au
/// dB près, médianes au demi-dB près). Deux récepteurs distincts derrière un même séparateur
/// d'antenne y tombent souvent sur les mêmes valeurs : l'égalité à 80 % ne prouve plus rien.
pub fn coarse_cnr(a: &[SatSnap]) -> bool {
    let mut n = 0usize;
    for s in a {
        for v in s.cnr.values() {
            n += 1;
            if ((v * 2.0).round() - v * 2.0).abs() > 1e-6 {
                return false;
            }
        }
    }
    n > 0
}

/// Critère strict (tous les C/N0 communs égaux) quand les deux flux sont déclarés sur une même
/// antenne (même banc) ou que l'un d'eux est à résolution grossière ; sinon `looks_duplicated`.
/// Une vraie copie (même récepteur lu deux fois) est identique à 100 % ; deux récepteurs distincts,
/// même de même modèle sur la même antenne, ne le sont pas sur trente signaux et trois fenêtres.
pub fn looks_duplicated_strict(common: usize, equal: usize, strict: bool) -> bool {
    if strict {
        common >= DUP_MIN_COMMON && equal == common
    } else {
        looks_duplicated(common, equal)
    }
}

/// Verdict pour un mountpoint après sa dernière fenêtre.
#[derive(Debug, PartialEq)]
pub enum DupVerdict {
    /// Identique à `other` depuis `DUP_STREAK` fenêtres au moins.
    Duplicate {
        other: String,
        common: usize,
        equal: usize,
    },
    /// Pas identique à un autre flux.
    Distinct,
    /// De nouveau distinct après un verdict `Duplicate` : l'alerte peut être levée.
    Cleared,
    /// Série en cours, pas encore de verdict.
    Pending,
}

/// Suivi des flux dupliqués entre mountpoints : dernière fenêtre de chacun et série en cours.
#[derive(Default)]
pub struct DuplicateWatch {
    /// Par mountpoint : fin de la dernière fenêtre, liste triée des satellites (filtre rapide :
    /// deux copies d'un même flux voient exactement les mêmes satellites), fenêtre, banc (antenne
    /// partagée déclarée).
    last: HashMap<String, (i64, String, Vec<SatSnap>, Option<String>)>,
    streak: HashMap<String, (String, u32)>,
    alerted: std::collections::HashSet<String>,
}

impl DuplicateWatch {
    /// Enregistre la fenêtre de `mp` (fermée à `at_ms`) et la compare aux fenêtres des autres flux
    /// fermées depuis moins de `max_age_ms`. `group` : banc de la base (récepteurs déclarés sur une
    /// même antenne), qui impose le critère strict entre ses membres.
    pub fn observe(
        &mut self,
        mp: &str,
        at_ms: i64,
        sats: &[SatSnap],
        max_age_ms: i64,
        group: Option<&str>,
    ) -> DupVerdict {
        let mut names: Vec<&str> = sats.iter().map(|s| s.sat.as_str()).collect();
        names.sort_unstable();
        let fp = names.join(",");
        let coarse = coarse_cnr(sats);
        let mut best: Option<(String, usize, usize)> = None;
        for (other, (t, ofp, osats, ogroup)) in &self.last {
            if other == mp || *ofp != fp || (at_ms - t).abs() > max_age_ms {
                continue;
            }
            let same_antenna = group.is_some() && group == ogroup.as_deref();
            let strict = same_antenna || coarse || coarse_cnr(osats);
            let (c, e) = cnr_overlap(sats, osats);
            if looks_duplicated_strict(c, e, strict) && best.as_ref().is_none_or(|b| e > b.2) {
                best = Some((other.clone(), c, e));
            }
        }
        self.last.insert(
            mp.to_string(),
            (at_ms, fp, sats.to_vec(), group.map(str::to_string)),
        );
        match best {
            None => {
                self.streak.remove(mp);
                if self.alerted.remove(mp) {
                    DupVerdict::Cleared
                } else {
                    DupVerdict::Distinct
                }
            }
            Some((other, common, equal)) => {
                let e = self
                    .streak
                    .entry(mp.to_string())
                    .or_insert((other.clone(), 0));
                if e.0 != other {
                    *e = (other.clone(), 0);
                }
                e.1 += 1;
                if e.1 >= DUP_STREAK {
                    self.alerted.insert(mp.to_string());
                    DupVerdict::Duplicate {
                        other,
                        common,
                        equal,
                    }
                } else {
                    DupVerdict::Pending
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn grille_des_epoques() {
        assert_eq!(
            epoch_grid(&[0.0, 0.0], Some(1.0)),
            (Some(1.0), Some(0.0), Some(0.0))
        );
        // Datation à la milliseconde près de la seconde suivante : 1 ms d'écart.
        assert_eq!(epoch_grid(&[0.999, 0.999], Some(1.0)).2, Some(-0.001));
        // Décalage de 0,1 s à 1 Hz : hors grille.
        assert_eq!(epoch_grid(&[0.1, 0.1], Some(1.0)).2, Some(0.1));
        // 5 Hz : 0,2 / 0,4 sont sur la grille.
        assert_eq!(
            epoch_grid(&[0.2, 0.4, 0.6], Some(0.2)),
            (Some(0.2), Some(0.4), Some(0.0))
        );
        assert_eq!(epoch_grid(&[], None), (None, None, None));
    }

    #[test]
    fn intervalles() {
        let (m, j) = intervals(&[0, 1000, 2000, 3000]);
        assert_eq!((m, j), (Some(1.0), Some(0.0)));
        let (m, _) = intervals(&[0, 1000, 3000]);
        assert_eq!(m, Some(1.5));
        assert_eq!(intervals(&[5]), (None, None));
    }

    #[test]
    fn suite_des_messages() {
        use gnss_codec::frame::encode_frame;
        let mut a = SkyAnalyzer::new(None);
        // Trois salves 1005 1077 1087 à 1 s, séparées par un silence.
        let frame = |t: u16| {
            let mut p = vec![0u8; 8];
            p[0] = (t >> 4) as u8;
            p[1] = ((t & 0xf) << 4) as u8;
            encode_frame(&p)
        };
        for i in 0..3 {
            let t0 = 1_000_000 + i * 1000;
            a.push(&frame(1005), t0);
            a.push(&frame(1077), t0 + 10);
            a.push(&frame(1087), t0 + 20);
        }
        let (_, s) = a.close_window(1_003_000);
        assert_eq!(s.pattern, "1005 1077 1087");
        assert_eq!(s.bursts, 3);
        assert_eq!(s.cadence_s, Some(1.0));
        assert_eq!(s.types[&1077].n, 3);
    }

    /// Flux sans éphémérides : azimut et élévation viennent du magasin commun.
    #[test]
    fn ephemerides_communes() {
        use gnss_engine::sim::{SimConfig, SimWorld};
        let mut w = SimWorld::new(SimConfig {
            duration_s: 60.0,
            interval_s: 1.0,
            ..Default::default()
        });
        let t0 = w.cfg.start;
        let truth = w.truth_position(t0);
        let epochs: Vec<_> = (0..3).map(|i| w.next_epoch(t0 + 30.0 + i as f64)).collect();
        let push_all = |a: &mut SkyAnalyzer| {
            let mut ms = 0;
            for (i, e) in epochs.iter().enumerate() {
                ms = ((t0 + 30.2 + i as f64).to_unix_utc() * 1000.0) as i64;
                for f in gnss_engine::obs::encode_msm7(e, 1) {
                    a.push(&gnss_codec::frame::encode_frame(&f), ms);
                }
            }
            a.close_window(ms + 1000).0
        };
        // Sans magasin commun : satellites suivis, mais pas de géométrie.
        let seul = push_all(&mut SkyAnalyzer::new(Some(truth)));
        assert!(!seul.is_empty());
        assert!(seul.iter().all(|x| x.el.is_none()));
        // Avec les éphémérides d'un autre flux : élévation connue.
        let shared: SharedNav = std::sync::Arc::new(std::sync::Mutex::new(w.nav.clone()));
        let avec = push_all(&mut SkyAnalyzer::new(Some(truth)).with_shared_nav(shared));
        let n_el = avec.iter().filter(|x| x.el.is_some()).count();
        assert!(n_el * 2 > avec.len(), "{n_el} / {}", avec.len());
    }

    fn snap(sat: &str, cnr: &[(&str, f64)]) -> SatSnap {
        SatSnap {
            sat: sat.into(),
            sys: sat[..1].into(),
            az: None,
            el: None,
            cnr: cnr.iter().map(|(k, v)| (k.to_string(), *v)).collect(),
            n: 60,
            slips: 0,
        }
    }

    /// Dix satellites, quatre signaux chacun ; `d` décale les C/N0 en alternance (second récepteur).
    fn ciel(d: f64) -> Vec<SatSnap> {
        (1..=10)
            .map(|i| {
                let b = 40.0 + i as f64;
                let s = |k: usize| if (i + k).is_multiple_of(2) { d } else { -d };
                snap(
                    &format!("G{i:02}"),
                    &[
                        ("1C", b + s(0)),
                        ("2W", b - 2.0 + s(1)),
                        ("2X", b + 1.0 + s(2)),
                        ("5Q", b + 3.0 + s(3)),
                    ],
                )
            })
            .collect()
    }

    #[test]
    fn flux_identiques_reperes_apres_trois_fenetres() {
        let mut w = DuplicateWatch::default();
        let a = ciel(0.0);
        assert_eq!(w.observe("STN2", 0, &a, 90_000, None), DupVerdict::Distinct);
        assert_eq!(
            w.observe("STN3", 1_000, &a, 90_000, None),
            DupVerdict::Pending
        );
        w.observe("STN2", 60_000, &a, 90_000, None);
        assert_eq!(
            w.observe("STN3", 61_000, &a, 90_000, None),
            DupVerdict::Pending
        );
        w.observe("STN2", 120_000, &a, 90_000, None);
        match w.observe("STN3", 121_000, &a, 90_000, None) {
            DupVerdict::Duplicate {
                other,
                common,
                equal,
            } => {
                assert_eq!(other, "STN2");
                assert_eq!((common, equal), (40, 40));
            }
            v => panic!("{v:?}"),
        }
        // Les flux redeviennent distincts : alerte levée aussitôt, une seule fois.
        assert_eq!(
            w.observe("STN3", 181_000, &ciel(0.3), 90_000, None),
            DupVerdict::Cleared
        );
        assert_eq!(
            w.observe("STN3", 241_000, &ciel(0.3), 90_000, None),
            DupVerdict::Distinct
        );
    }

    #[test]
    fn deux_recepteurs_sur_la_meme_antenne_restent_distincts() {
        let (c, e) = cnr_overlap(&ciel(0.0), &ciel(0.3));
        assert_eq!(c, 40);
        assert!(!looks_duplicated(c, e), "{e}/{c}");
        // Fenêtre trop ancienne : pas de comparaison.
        let mut w = DuplicateWatch::default();
        let a = ciel(0.0);
        w.observe("A", 0, &a, 90_000, None);
        assert_eq!(
            w.observe("B", 200_000, &a, 90_000, None),
            DupVerdict::Distinct
        );
        // Trop peu de signaux communs : pas de verdict.
        assert!(!looks_duplicated(20, 20));
    }

    /// Second récepteur : `n_diff` signaux sur 40 diffèrent de `step` dB, les autres sont égaux.
    fn ciel_partiel(base: &[SatSnap], n_diff: usize, step: f64) -> Vec<SatSnap> {
        let mut k = 0usize;
        base.iter()
            .map(|s| {
                let mut s = s.clone();
                for v in s.cnr.values_mut() {
                    if k < n_diff {
                        *v += step;
                    }
                    k += 1;
                }
                s
            })
            .collect()
    }

    fn trois_fenetres(
        w: &mut DuplicateWatch,
        a: &[SatSnap],
        b: &[SatSnap],
        ga: Option<&str>,
        gb: Option<&str>,
    ) -> DupVerdict {
        let mut v = DupVerdict::Distinct;
        for k in 0..3 {
            w.observe("STN", k * 60_000, a, 90_000, ga);
            v = w.observe("STN2", k * 60_000 + 1_000, b, 90_000, gb);
        }
        v
    }

    #[test]
    fn trois_recepteurs_msm4_sur_un_separateur_ne_sont_pas_des_doublons() {
        // MSM4 : C/N0 au dB près ; 85 % de valeurs égales entre deux récepteurs distincts.
        let a = ciel(0.0);
        let b = ciel_partiel(&a, 6, 1.0);
        assert!(coarse_cnr(&a) && coarse_cnr(&b));
        let (c, e) = cnr_overlap(&a, &b);
        assert_eq!((c, e), (40, 34));
        assert!(looks_duplicated(c, e), "l'ancien critère les confondait");
        let mut w = DuplicateWatch::default();
        assert!(matches!(
            trois_fenetres(&mut w, &a, &b, None, None),
            DupVerdict::Distinct
        ));
        // Une vraie copie en MSM4 reste repérée.
        let mut w = DuplicateWatch::default();
        assert!(matches!(
            trois_fenetres(&mut w, &a, &a, None, None),
            DupVerdict::Duplicate { .. }
        ));
    }

    #[test]
    fn banc_declare_impose_le_critere_strict() {
        // MSM7 (C/N0 fins), 90 % égaux au dixième : membres d'un même banc → distincts ;
        // hors banc, l'ancien critère s'applique.
        let a: Vec<SatSnap> = ciel(0.0)
            .into_iter()
            .map(|mut s| {
                for v in s.cnr.values_mut() {
                    *v += 0.3125;
                }
                s
            })
            .collect();
        let b = ciel_partiel(&a, 4, 0.25);
        assert!(!coarse_cnr(&a));
        let mut w = DuplicateWatch::default();
        assert!(matches!(
            trois_fenetres(&mut w, &a, &b, Some("STN"), Some("STN")),
            DupVerdict::Distinct
        ));
        let mut w = DuplicateWatch::default();
        assert!(matches!(
            trois_fenetres(&mut w, &a, &b, Some("STN"), None),
            DupVerdict::Duplicate { .. }
        ));
        // Même banc, copie exacte : toujours repérée (ports série échangés).
        let mut w = DuplicateWatch::default();
        assert!(matches!(
            trois_fenetres(&mut w, &a, &a, Some("STN"), Some("STN")),
            DupVerdict::Duplicate { .. }
        ));
    }
}

#[cfg(test)]
mod sigqc_tests {
    use super::*;

    /// Base simulée (monde cohérent, 30 époques à 1 Hz, deux bandes) : la fenêtre porte un
    /// contrôle par signal — multitrajet faible, aucun saut, complétude totale, verdict IGS bon.
    #[test]
    fn qualite_par_signal_dans_la_fenetre() {
        use gnss_engine::sim::{SimConfig, SimWorld};
        let mut w = SimWorld::new(SimConfig {
            duration_s: 60.0,
            interval_s: 1.0,
            noise_code: 0.15, // bruit de code d'un bon récepteur géodésique
            ..Default::default()
        });
        let t0 = w.cfg.start;
        let truth = w.truth_position(t0);
        let shared: SharedNav = std::sync::Arc::new(std::sync::Mutex::new(w.nav.clone()));
        let mut a = SkyAnalyzer::new(Some(truth)).with_shared_nav(shared);
        let mut ms = 0;
        for i in 0..30 {
            let e = w.next_epoch(t0 + 30.0 + i as f64);
            ms = ((t0 + 30.2 + i as f64).to_unix_utc() * 1000.0) as i64;
            for f in gnss_engine::obs::encode_msm7(&e, 1) {
                a.push(&gnss_codec::frame::encode_frame(&f), ms);
            }
        }
        let (_, suite) = a.close_window(ms + 1000);
        let q = suite.sigqc.expect("qualité par signal");
        assert_eq!(q.epochs, 30);
        assert!(!q.mp_rms_m.is_empty(), "{q:?}");
        assert!(q.mp_rms_sys_m.values().all(|v| *v < 0.30), "{q:?}");
        assert_eq!(q.slips, 0);
        assert!(q.completeness.is_some_and(|c| c > 0.95), "{q:?}");
        assert_eq!(q.igs_ok, Some(true), "{q:?}");
    }
}
