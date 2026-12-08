//! Contrôle qualité d'un flux RTCM, par fenêtres de quelques secondes.
//!
//! Score santé (0–100), barème public :
//! - disponibilité  30 : des données ont été reçues dans la fenêtre
//! - latence        15 : moyenne < 1 s → 15, < 2 s → 10, < 5 s → 5
//! - complétude     20 : 1005/1006 vu < 60 s (8), 1033 < 300 s (4), éphémérides < 300 s (4),
//!   1230 < 60 s si GLONASS observé (4, accordé d'office sans GLONASS)
//! - satellites     15 : 15 × min(1, satellites / 24)
//! - bandes         10 : ≥ 2 bandes sur la constellation la mieux suivie → 7, ≥ 3 → 10
//! - position       10 : écart à la référence < 2 cm → 10, < 5 cm → 5, référence inconnue → 5

use gnss_codec::classify::{family, Family};
use gnss_codec::geo::{ecef_distance, Ecef};
use gnss_codec::msm::{decode_msm_header, Constellation, MsmEpoch};
use gnss_codec::station::{decode_1005, decode_1033, ReceiverInfo, StationPosition};
use gnss_codec::time::latency_ms;
use gnss_codec::{Frame, Framer};
use serde::Serialize;
use std::collections::{BTreeMap, BTreeSet};

/// Résultat d'une fenêtre d'analyse.
#[derive(Debug, Clone, Serialize)]
pub struct QcWindow {
    pub mountpoint: String,
    pub window_s: u32,
    pub bytes: u64,
    pub frames: u32,
    pub crc_errors: u32,
    pub epochs: u32,
    pub latency_ms_avg: Option<f64>,
    pub latency_ms_max: Option<f64>,
    pub msg_counts: BTreeMap<u16, u32>,
    /// Dernière réception de chaque type de message (ms Unix), d'une fenêtre à l'autre.
    pub last_by_type: BTreeMap<u16, i64>,
    /// Satellites par constellation (code RINEX : G, R, E, C, J, S, I).
    pub sats: BTreeMap<String, u32>,
    pub bands: BTreeMap<String, Vec<String>>,
    pub has_1005: bool,
    pub has_1033: bool,
    pub has_1230: bool,
    pub has_eph: bool,
    pub position: Option<StationPosition>,
    pub pos_dev_m: Option<f64>,
    pub receiver: Option<ReceiverInfo>,
    pub score: u32,
    pub score_detail: BTreeMap<&'static str, f64>,
}

#[derive(Debug, Default)]
pub struct Analyzer {
    pub mountpoint: String,
    framer: Framer,
    reference: Option<Ecef>,
    // Fenêtre courante
    bytes: u64,
    frames: u32,
    crc_base: u64,
    msg_counts: BTreeMap<u16, u32>,
    last_by_type: BTreeMap<u16, i64>,
    sats: BTreeMap<Constellation, BTreeSet<u8>>,
    bands: BTreeMap<Constellation, BTreeSet<&'static str>>,
    epochs: BTreeSet<(Constellation, i64)>,
    latencies: Vec<f64>,
    // Dernières occurrences (ms Unix), conservées d'une fenêtre à l'autre
    last_1005: Option<i64>,
    last_1033: Option<i64>,
    last_1230: Option<i64>,
    last_eph: Option<i64>,
    glonass_seen: bool,
    pub last_position: Option<StationPosition>,
    pub last_receiver: Option<ReceiverInfo>,
    pub last_data_ms: Option<i64>,
}

impl Analyzer {
    pub fn new(mountpoint: &str, reference: Option<Ecef>) -> Self {
        Self {
            mountpoint: mountpoint.to_string(),
            reference,
            ..Default::default()
        }
    }

    pub fn set_reference(&mut self, r: Option<Ecef>) {
        self.reference = r;
    }

    /// Pousse des octets bruts reçus à l'instant `now_ms` ; rend les trames extraites.
    pub fn push(&mut self, data: &[u8], now_ms: i64) -> Vec<Frame> {
        self.bytes += data.len() as u64;
        if !data.is_empty() {
            self.last_data_ms = Some(now_ms);
        }
        self.framer.push(data);
        let frames = self.framer.drain_frames();
        for f in &frames {
            self.on_frame(f, now_ms);
        }
        frames
    }

    fn on_frame(&mut self, f: &Frame, now_ms: i64) {
        self.frames += 1;
        let t = f.msg_type();
        *self.msg_counts.entry(t).or_default() += 1;
        self.last_by_type.insert(t, now_ms);
        let payload = f.payload();
        match family(t) {
            Family::Msm => {
                if let Some(h) = decode_msm_header(payload) {
                    if h.constellation == Constellation::Glonass {
                        self.glonass_seen = true;
                    }
                    self.sats
                        .entry(h.constellation)
                        .or_default()
                        .extend(h.satellites.iter().copied());
                    self.bands
                        .entry(h.constellation)
                        .or_default()
                        .extend(h.bands());
                    let key = match h.epoch {
                        MsmEpoch::GpsTow(t) | MsmEpoch::BdsTow(t) => t as i64,
                        MsmEpoch::Glonass { day, tod_ms } => {
                            day as i64 * 86_400_000 + tod_ms as i64
                        }
                    };
                    // Latence mesurée une fois par époque et par constellation (premier message).
                    if self.epochs.insert((h.constellation, key)) {
                        if let Some(l) = latency_ms(&h.epoch, now_ms) {
                            // Une latence absurde (horloge du récepteur ou de l'hôte fausse) est écartée.
                            if (-5_000..=600_000).contains(&l) {
                                self.latencies.push(l as f64);
                            }
                        }
                    }
                }
            }
            Family::Station => {
                if t == 1005 || t == 1006 {
                    if let Some(p) = decode_1005(payload) {
                        self.last_1005 = Some(now_ms);
                        self.last_position = Some(p);
                    }
                } else if t == 1033 {
                    if let Some(r) = decode_1033(payload) {
                        self.last_1033 = Some(now_ms);
                        self.last_receiver = Some(r);
                    }
                }
            }
            Family::GlonassBias => self.last_1230 = Some(now_ms),
            Family::Ephemeris => self.last_eph = Some(now_ms),
            _ => {}
        }
    }

    /// Clôt la fenêtre courante et rend son bilan.
    pub fn close_window(&mut self, window_s: u32, now_ms: i64) -> QcWindow {
        let within = |t: Option<i64>, s: i64| t.map(|t| now_ms - t <= s * 1000).unwrap_or(false);
        let has_1005 = within(self.last_1005, 60);
        let has_1033 = within(self.last_1033, 300);
        let has_1230 = within(self.last_1230, 60);
        let has_eph = within(self.last_eph, 300);

        let latency_ms_avg = (!self.latencies.is_empty())
            .then(|| self.latencies.iter().sum::<f64>() / self.latencies.len() as f64);
        let latency_ms_max = self
            .latencies
            .iter()
            .cloned()
            .fold(None, |m: Option<f64>, v| Some(m.map_or(v, |m| m.max(v))));

        let sats: BTreeMap<String, u32> = self
            .sats
            .iter()
            .map(|(c, s)| (c.code().to_string(), s.len() as u32))
            .collect();
        let bands: BTreeMap<String, Vec<String>> = self
            .bands
            .iter()
            .map(|(c, b)| {
                (
                    c.code().to_string(),
                    b.iter().map(|s| s.to_string()).collect(),
                )
            })
            .collect();
        let total_sats: u32 = sats.values().sum();
        let max_bands = self.bands.values().map(|b| b.len()).max().unwrap_or(0);

        let pos_dev_m = match (self.reference, self.last_position) {
            (Some(r), Some(p)) => Some(ecef_distance(
                r,
                Ecef {
                    x: p.x,
                    y: p.y,
                    z: p.z,
                },
            )),
            _ => None,
        };

        let mut d = BTreeMap::new();
        d.insert("disponibilite", if self.frames > 0 { 30.0 } else { 0.0 });
        d.insert(
            "latence",
            match latency_ms_avg {
                Some(l) if l < 1000.0 => 15.0,
                Some(l) if l < 2000.0 => 10.0,
                Some(l) if l < 5000.0 => 5.0,
                _ => 0.0,
            },
        );
        let glonass_ok = !self.glonass_seen || has_1230;
        d.insert(
            "completude",
            (if has_1005 { 8.0 } else { 0.0 })
                + (if has_1033 { 4.0 } else { 0.0 })
                + (if has_eph { 4.0 } else { 0.0 })
                + (if glonass_ok { 4.0 } else { 0.0 }),
        );
        d.insert("satellites", 15.0 * (total_sats as f64 / 24.0).min(1.0));
        d.insert(
            "bandes",
            match max_bands {
                0 | 1 => 0.0,
                2 => 7.0,
                _ => 10.0,
            },
        );
        d.insert(
            "position",
            match pos_dev_m {
                Some(m) if m < 0.02 => 10.0,
                Some(m) if m < 0.05 => 5.0,
                Some(_) => 0.0,
                None => 5.0,
            },
        );
        let score = d.values().sum::<f64>().round() as u32;

        let crc_now = self.framer.crc_errors;
        let w = QcWindow {
            mountpoint: self.mountpoint.clone(),
            window_s,
            bytes: self.bytes,
            frames: self.frames,
            crc_errors: (crc_now - self.crc_base) as u32,
            epochs: self.epochs.len() as u32,
            latency_ms_avg,
            latency_ms_max,
            msg_counts: std::mem::take(&mut self.msg_counts),
            last_by_type: self.last_by_type.clone(),
            sats,
            bands,
            has_1005,
            has_1033,
            has_1230,
            has_eph,
            position: self.last_position,
            pos_dev_m,
            receiver: self.last_receiver.clone(),
            score,
            score_detail: d,
        };
        self.crc_base = crc_now;
        self.bytes = 0;
        self.frames = 0;
        self.sats.clear();
        self.bands.clear();
        self.epochs.clear();
        self.latencies.clear();
        w
    }
}

/// Comparaison des récepteurs d'un banc (même antenne) : écart de chaque ARP 1005/1006 à la moyenne.
#[derive(Debug, Clone, Serialize)]
pub struct BenchMember {
    pub mountpoint: String,
    pub score: Option<u32>,
    pub sats: u32,
    pub east_m: Option<f64>,
    pub north_m: Option<f64>,
    pub up_m: Option<f64>,
    pub antenna_height_m: Option<f64>,
    pub receiver: Option<String>,
}

/// Membre de banc : mountpoint, score, satellites, position 1005, récepteur.
pub type BenchInput = (
    String,
    Option<u32>,
    u32,
    Option<StationPosition>,
    Option<String>,
);

pub fn compare_bench(members: &[BenchInput]) -> Vec<BenchMember> {
    let pos: Vec<Ecef> = members
        .iter()
        .filter_map(|m| {
            m.3.map(|p| Ecef {
                x: p.x,
                y: p.y,
                z: p.z,
            })
        })
        .collect();
    let mean = (!pos.is_empty()).then(|| {
        let n = pos.len() as f64;
        Ecef {
            x: pos.iter().map(|p| p.x).sum::<f64>() / n,
            y: pos.iter().map(|p| p.y).sum::<f64>() / n,
            z: pos.iter().map(|p| p.z).sum::<f64>() / n,
        }
    });
    members
        .iter()
        .map(|(mp, score, sats, p, rx)| {
            let enu = match (mean, p) {
                (Some(m), Some(p)) => Some(gnss_codec::geo::enu_delta(
                    m,
                    Ecef {
                        x: p.x,
                        y: p.y,
                        z: p.z,
                    },
                )),
                _ => None,
            };
            BenchMember {
                mountpoint: mp.clone(),
                score: *score,
                sats: *sats,
                east_m: enu.map(|e| e.0),
                north_m: enu.map(|e| e.1),
                up_m: enu.map(|e| e.2),
                antenna_height_m: p.and_then(|p| p.antenna_height),
                receiver: rx.clone(),
            }
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_codec::bits::BitWriter;
    use gnss_codec::encode_frame;
    use gnss_codec::station::{encode_1005, encode_1033};
    use gnss_codec::time::gps_tow_ms;

    fn msm(msg_type: u16, epoch: u32, sats: &[u8], sigs: &[u8]) -> Vec<u8> {
        let mut w = BitWriter::new();
        w.u(msg_type as u64, 12);
        w.u(1, 12);
        w.u(epoch as u64, 30);
        w.u(0, 1 + 3 + 7 + 2 + 2 + 1 + 3);
        let mut sm = 0u64;
        for &s in sats {
            sm |= 1u64 << (64 - s as u32);
        }
        let mut gm = 0u64;
        for &s in sigs {
            gm |= 1u64 << (32 - s as u32);
        }
        w.u(sm, 64);
        w.u(gm, 32);
        let n = sats.len() * sigs.len();
        w.u((1u64 << n) - 1, n);
        encode_frame(&w.into_bytes())
    }

    #[test]
    fn fenetre_complete_et_score() {
        let now: i64 = 1_793_437_200_000;
        let tow = gps_tow_ms(now) as u32;
        let refp = StationPosition {
            msg_type: 1006,
            station_id: 1,
            itrf_year: 0,
            gps: true,
            glonass: false,
            galileo: true,
            x: 4_627_851.765_2,
            y: 119_640.071_1,
            z: 4_372_993.526_3,
            antenna_height: Some(0.0),
            ..Default::default()
        };
        let mut a = Analyzer::new(
            "STN",
            Some(Ecef {
                x: refp.x,
                y: refp.y,
                z: refp.z + 0.01,
            }),
        );
        let mut stream = Vec::new();
        stream.extend(encode_frame(&encode_1005(&refp)));
        stream.extend(encode_frame(&encode_1033(&ReceiverInfo {
            receiver: "SEPT MOSAIC-X5".into(),
            ..Default::default()
        })));
        stream.extend(encode_frame(&[0x3F, 0xE0, 0x00])); // 1022… non : 0x3FE = 1022 → transformation, ignoré
        stream.extend(encode_frame(&[0x41, 0x60, 0x00])); // 1046 éphémérides Galileo
        stream.extend(msm(
            1077,
            tow - 400,
            &[1, 3, 7, 8, 11, 14, 17, 19, 22, 30],
            &[2, 16, 22],
        ));
        stream.extend(msm(
            1097,
            tow - 600,
            &[2, 4, 5, 9, 11, 12, 24, 26, 31, 33, 34, 36, 3, 7],
            &[2, 14, 22],
        ));
        a.push(&stream, now);
        let w = a.close_window(10, now);
        assert_eq!(w.frames, 6);
        assert_eq!(w.sats["G"], 10);
        assert_eq!(w.sats["E"], 14);
        assert_eq!(w.bands["E"], vec!["E1", "E5a", "E5b"]);
        assert!((w.latency_ms_avg.unwrap() - 500.0).abs() < 1.0);
        assert!(w.has_1005 && w.has_1033 && w.has_eph);
        assert!((w.pos_dev_m.unwrap() - 0.01).abs() < 1e-3);
        // 30 + 15 + 20 (sans GLONASS, 1230 non exigé) + 15 + 10 + 10 = 100
        assert_eq!(w.score, 100, "{:?}", w.score_detail);

        // Fenêtre suivante sans données : disponibilité perdue, compteurs remis à zéro.
        let w2 = a.close_window(10, now + 10_000);
        assert_eq!(w2.frames, 0);
        assert!(w2.score <= 70);
    }

    #[test]
    fn banc_meme_antenne() {
        let p = |dz: f64| {
            Some(StationPosition {
                msg_type: 1005,
                station_id: 1,
                itrf_year: 0,
                gps: true,
                glonass: true,
                galileo: true,
                x: 4_627_851.0,
                y: 119_640.0,
                z: 4_372_993.0 + dz,
                antenna_height: None,
                ..Default::default()
            })
        };
        let m = vec![
            ("STN".to_string(), Some(95), 30, p(0.0), None),
            ("STN2".to_string(), Some(90), 28, p(0.0), None),
            ("STN3".to_string(), Some(80), 25, p(0.08), None),
            ("STN4".to_string(), None, 0, None, None),
        ];
        let r = compare_bench(&m);
        assert_eq!(r.len(), 4);
        // Écart de 8 cm en Z ECEF, moyenne à 2,7 cm : STN3 est à 5,3 cm du centre du banc.
        let d = (r[2].east_m.unwrap().powi(2)
            + r[2].north_m.unwrap().powi(2)
            + r[2].up_m.unwrap().powi(2))
        .sqrt();
        assert!((d - 0.0533).abs() < 1e-3, "{d}");
        assert!(r[0].up_m.unwrap() < 0.0);
        assert!(r[3].east_m.is_none());
    }
}
