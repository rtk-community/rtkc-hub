//! État de la solution du rover, construit phrase après phrase : position, qualité, hauteurs,
//! précisions (GST), DOP, satellites utilisés et en vue par constellation, vitesse, route, heure.
//!
//! La GGA fait foi pour la position et la qualité ; une GGA marque une nouvelle époque. Les séries
//! GSA et GSV sont rassemblées puis publiées d'un bloc quand une autre phrase arrive, pour que
//! l'API ne montre jamais une série à moitié lue.

use std::collections::{BTreeMap, BTreeSet};

use serde::Serialize;

use crate::nmea::{self, Constellation, Gga, Gsa, Gst, Gsv, Rmc, Sentence, UtcTime, Vtg};

/// Au-delà, une GST, une série GSA ou une série GSV n'est plus montrée (ms).
pub const GST_STALE_MS: i64 = 5_000;
pub const GSA_STALE_MS: i64 = 5_000;
pub const GSV_STALE_MS: i64 = 15_000;
/// Une position plus ancienne n'est pas envoyée au caster (ms).
pub const POSITION_FRESH_MS: i64 = 5_000;

const KNOT_MPS: f64 = 1852.0 / 3600.0;

/// Qualité de la solution (champ 6 de la GGA).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Quality {
    /// Pas de solution.
    #[default]
    None,
    Autonomous,
    Dgnss,
    Pps,
    /// RTK fixe.
    Fixed,
    /// RTK flottant.
    Float,
    DeadReckoning,
    Manual,
    Simulation,
    Unknown,
}

impl Quality {
    pub fn from_gga(code: u8) -> Self {
        match code {
            0 => Self::None,
            1 => Self::Autonomous,
            2 => Self::Dgnss,
            3 => Self::Pps,
            4 => Self::Fixed,
            5 => Self::Float,
            6 => Self::DeadReckoning,
            7 => Self::Manual,
            8 => Self::Simulation,
            _ => Self::Unknown,
        }
    }

    /// Une vraie position mesurée (ni saisie à la main, ni simulée).
    pub fn is_position(self) -> bool {
        matches!(
            self,
            Self::Autonomous
                | Self::Dgnss
                | Self::Pps
                | Self::Fixed
                | Self::Float
                | Self::DeadReckoning
        )
    }
}

/// Un satellite en vue.
#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct SatInView {
    pub constellation: Constellation,
    pub prn: u16,
    pub elevation_deg: Option<i16>,
    pub azimuth_deg: Option<u16>,
    /// Meilleur rapport signal sur bruit parmi les signaux suivis.
    pub snr_dbhz: Option<u8>,
    /// Utilisé dans la solution (GSA).
    pub used: bool,
}

/// Solution du rover, telle que servie par l'API.
#[derive(Debug, Clone, Default, PartialEq, Serialize)]
pub struct Fix {
    /// Position mesurée disponible (qualité autre que « none », « manual », « simulation »).
    pub valid: bool,
    pub quality: Quality,
    /// Code brut de la GGA.
    pub quality_code: Option<u8>,
    pub lat: Option<f64>,
    pub lon: Option<f64>,
    pub height_msl_m: Option<f64>,
    pub height_ellipsoidal_m: Option<f64>,
    pub geoid_separation_m: Option<f64>,
    /// Écarts-types (GST), en mètres.
    pub sigma_lat_m: Option<f64>,
    pub sigma_lon_m: Option<f64>,
    pub sigma_height_m: Option<f64>,
    pub hdop: Option<f64>,
    pub pdop: Option<f64>,
    pub vdop: Option<f64>,
    /// Âge des corrections vu par le récepteur (GGA).
    pub correction_age_s: Option<f64>,
    pub reference_station_id: Option<u16>,
    pub speed_mps: Option<f64>,
    pub course_deg: Option<f64>,
    /// `hh:mm:ss.ss`.
    pub utc_time: Option<String>,
    /// `AAAA-MM-JJ` (RMC).
    pub utc_date: Option<String>,
    pub satellites_used: Option<u32>,
    pub satellites_used_by_constellation: BTreeMap<Constellation, u32>,
    pub satellites_in_view: Option<u32>,
    pub satellites_in_view_by_constellation: BTreeMap<Constellation, u32>,
    pub satellites: Vec<SatInView>,
    /// Horloge de l'appareil à la dernière GGA (ms Unix).
    pub updated_ms: Option<i64>,
    #[serde(skip)]
    pub utc: Option<UtcTime>,
}

impl Fix {
    /// GGA à envoyer au caster (NEAR, VRS), construite par `gnss_codec::nmea::build_gga_full`.
    ///
    /// Cette fonction écrit une ondulation du géoïde nulle : la hauteur écrite est donc la hauteur
    /// ellipsoïdale quand elle est connue, pour que le caster retrouve le bon point en ECEF.
    pub fn caster_gga(&self, now_ms: i64) -> Option<String> {
        if !self.valid {
            return None;
        }
        let (lat, lon) = (self.lat?, self.lon?);
        let utc_hms = match self.utc {
            Some(t) => (t.hour as u32, t.minute as u32, t.second.min(59.99)),
            None => {
                let day_ms = now_ms.rem_euclid(86_400_000);
                (
                    (day_ms / 3_600_000) as u32,
                    (day_ms / 60_000 % 60) as u32,
                    (day_ms % 60_000) as f64 / 1000.0,
                )
            }
        };
        let g = gnss_codec::nmea::GgaFields {
            lat,
            lon,
            alt_m: self
                .height_ellipsoidal_m
                .or(self.height_msl_m)
                .unwrap_or(0.0),
            utc_hms,
            quality: self.quality_code.unwrap_or(1),
            nsats: self.satellites_used.unwrap_or(0).min(99) as u8,
            hdop: self.hdop.unwrap_or(1.0).min(99.9),
            diff_age_s: None,
        };
        Some(gnss_codec::nmea::build_gga_full(&g))
    }
}

/// Construit le [`Fix`] à partir des phrases.
#[derive(Debug, Default)]
pub struct FixTracker {
    fix: Fix,
    gga_used: Option<u32>,
    gst_ms: Option<i64>,
    gsa_building: Option<BTreeMap<Constellation, BTreeSet<u16>>>,
    gsa_used: BTreeMap<Constellation, BTreeSet<u16>>,
    gsa_ms: Option<i64>,
    gsv_building: Option<GsvBurst>,
    gsv_sats: Vec<SatInView>,
    gsv_in_view: BTreeMap<Constellation, u32>,
    gsv_ms: Option<i64>,
    /// Nombre de GGA lues.
    pub epochs: u64,
}

#[derive(Debug, Default)]
struct GsvBurst {
    sats: BTreeMap<(Constellation, u16), SatInView>,
}

impl FixTracker {
    pub fn new() -> Self {
        Self::default()
    }

    /// Lit une phrase brute ; rend `true` si c'était une GGA (nouvelle époque).
    pub fn push_line(&mut self, line: &str, now_ms: i64) -> bool {
        match nmea::parse_sentence(line) {
            Ok(s) => self.push(&s, now_ms),
            Err(_) => false,
        }
    }

    /// Lit une phrase découpée ; rend `true` si c'était une GGA (nouvelle époque).
    pub fn push(&mut self, s: &Sentence, now_ms: i64) -> bool {
        if s.kind != "GSA" {
            self.commit_gsa(now_ms);
        }
        if s.kind != "GSV" {
            self.commit_gsv(now_ms);
        }
        let hint = Constellation::from_talker(s.talker);
        match s.kind {
            "GGA" => {
                let Some(g) = Gga::from_sentence(s) else {
                    return false;
                };
                self.apply_gga(&g, now_ms);
                return true;
            }
            "GST" => {
                if let Some(g) = Gst::from_sentence(s) {
                    self.fix.sigma_lat_m = g.sigma_lat_m;
                    self.fix.sigma_lon_m = g.sigma_lon_m;
                    self.fix.sigma_height_m = g.sigma_alt_m;
                    self.gst_ms = Some(now_ms);
                }
            }
            "RMC" => {
                if let Some(r) = Rmc::from_sentence(s) {
                    if let Some(d) = r.date {
                        self.fix.utc_date = Some(d.display());
                    }
                    if r.valid {
                        self.fix.speed_mps = r.speed_knots.map(|k| k * KNOT_MPS);
                        self.fix.course_deg = r.course_deg;
                    }
                }
            }
            "VTG" => {
                if let Some(v) = Vtg::from_sentence(s) {
                    if v.mode != Some('N') {
                        self.fix.speed_mps = v
                            .speed_kmh
                            .map(|k| k / 3.6)
                            .or(v.speed_knots.map(|k| k * KNOT_MPS));
                        self.fix.course_deg = v.course_true_deg;
                    }
                }
            }
            "GSA" => {
                if let Some(a) = Gsa::from_sentence(s) {
                    let hint = a.system.or(hint);
                    let b = self.gsa_building.get_or_insert_with(BTreeMap::new);
                    for p in a.prns {
                        b.entry(Constellation::classify(p, hint))
                            .or_default()
                            .insert(p);
                    }
                    self.fix.pdop = a.pdop;
                    self.fix.vdop = a.vdop;
                    if self.fix.hdop.is_none() {
                        self.fix.hdop = a.hdop;
                    }
                }
            }
            "GSV" => {
                if let Some(v) = Gsv::from_sentence(s) {
                    let b = self.gsv_building.get_or_insert_with(GsvBurst::default);
                    for sat in v.sats {
                        let c = Constellation::classify(sat.prn, hint);
                        let e = b.sats.entry((c, sat.prn)).or_insert(SatInView {
                            constellation: c,
                            prn: sat.prn,
                            elevation_deg: None,
                            azimuth_deg: None,
                            snr_dbhz: None,
                            used: false,
                        });
                        e.elevation_deg = sat.elevation_deg.or(e.elevation_deg);
                        e.azimuth_deg = sat.azimuth_deg.or(e.azimuth_deg);
                        e.snr_dbhz = match (e.snr_dbhz, sat.snr_dbhz) {
                            (Some(a), Some(b)) => Some(a.max(b)),
                            (a, b) => a.or(b),
                        };
                    }
                }
            }
            _ => {}
        }
        false
    }

    fn apply_gga(&mut self, g: &Gga, now_ms: i64) {
        self.epochs += 1;
        let f = &mut self.fix;
        f.quality = Quality::from_gga(g.quality);
        f.quality_code = Some(g.quality);
        f.lat = g.lat;
        f.lon = g.lon;
        f.valid = f.quality.is_position() && g.lat.is_some();
        f.height_msl_m = g.alt_msl_m;
        f.geoid_separation_m = g.geoid_sep_m;
        f.height_ellipsoidal_m = match (g.alt_msl_m, g.geoid_sep_m) {
            (Some(a), Some(n)) => Some(a + n),
            _ => None,
        };
        f.hdop = g.hdop;
        f.correction_age_s = g.diff_age_s;
        f.reference_station_id = g.diff_age_s.and(g.diff_station);
        f.utc = g.time;
        f.utc_time = g.time.map(|t| t.display());
        f.updated_ms = Some(now_ms);
        self.gga_used = g.satellites.map(u32::from);
    }

    fn commit_gsa(&mut self, now_ms: i64) {
        if let Some(b) = self.gsa_building.take() {
            self.gsa_used = b;
            self.gsa_ms = Some(now_ms);
        }
    }

    fn commit_gsv(&mut self, now_ms: i64) {
        if let Some(b) = self.gsv_building.take() {
            let mut in_view: BTreeMap<Constellation, u32> = BTreeMap::new();
            for (c, _) in b.sats.keys() {
                *in_view.entry(*c).or_default() += 1;
            }
            self.gsv_in_view = in_view;
            self.gsv_sats = b.sats.into_values().collect();
            self.gsv_ms = Some(now_ms);
        }
    }

    /// La solution à l'instant `now_ms`, sans les données périmées.
    pub fn snapshot(&self, now_ms: i64) -> Fix {
        let fresh = |t: Option<i64>, max: i64| t.is_some_and(|t| now_ms - t <= max);
        let mut f = self.fix.clone();
        if !fresh(self.gst_ms, GST_STALE_MS) {
            f.sigma_lat_m = None;
            f.sigma_lon_m = None;
            f.sigma_height_m = None;
        }
        let gsa = fresh(self.gsa_ms, GSA_STALE_MS);
        if gsa {
            f.satellites_used_by_constellation = self
                .gsa_used
                .iter()
                .map(|(c, s)| (*c, s.len() as u32))
                .collect();
            f.satellites_used = Some(f.satellites_used_by_constellation.values().sum());
        } else {
            f.satellites_used = self.gga_used;
            f.pdop = None;
            f.vdop = None;
        }
        if fresh(self.gsv_ms, GSV_STALE_MS) {
            f.satellites_in_view_by_constellation = self.gsv_in_view.clone();
            f.satellites_in_view = Some(self.gsv_in_view.values().sum());
            f.satellites = self
                .gsv_sats
                .iter()
                .map(|s| SatInView {
                    used: gsa
                        && self
                            .gsa_used
                            .get(&s.constellation)
                            .is_some_and(|u| u.contains(&s.prn)),
                    ..*s
                })
                .collect();
        }
        f
    }

    /// Une position mesurée, lue depuis moins de [`POSITION_FRESH_MS`].
    pub fn fresh_position(&self, now_ms: i64) -> Option<Fix> {
        let f = self.snapshot(now_ms);
        (f.valid
            && f.updated_ms
                .is_some_and(|t| now_ms - t <= POSITION_FRESH_MS))
        .then_some(f)
    }

    /// GGA à envoyer au caster, si une position mesurée récente existe.
    pub fn caster_gga(&self, now_ms: i64) -> Option<String> {
        self.fresh_position(now_ms)?.caster_gga(now_ms)
    }

    /// Au moins une GGA a été lue.
    pub fn has_epoch(&self) -> bool {
        self.epochs > 0
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::demux::tests::Rng;
    use crate::nmea::tests::{F9P, UM980};
    use crate::nmea::with_checksum;

    fn feed(t: &mut FixTracker, lines: &[&str], now: i64) {
        for l in lines {
            t.push_line(l, now);
        }
    }

    #[test]
    fn solution_f9p_complete() {
        let mut t = FixTracker::new();
        feed(&mut t, F9P, 1_000);
        let f = t.snapshot(1_000);
        assert!(f.valid);
        assert_eq!(f.quality, Quality::Fixed);
        assert!((f.lat.unwrap() - 48.835_8).abs() < 1e-6);
        assert!((f.height_ellipsoidal_m.unwrap() - 113.135).abs() < 1e-6);
        assert_eq!(f.sigma_height_m, Some(0.020));
        assert_eq!(f.correction_age_s, Some(1.0));
        assert_eq!(f.utc_time.as_deref(), Some("12:35:19.00"));
        assert_eq!(f.utc_date.as_deref(), Some("2026-11-02"));
        assert_eq!(f.pdop, Some(1.02));
        let used = &f.satellites_used_by_constellation;
        assert_eq!(used.get(&Constellation::Gps), Some(&9));
        assert_eq!(used.get(&Constellation::Glonass), Some(&4));
        assert_eq!(used.get(&Constellation::Galileo), Some(&5));
        assert_eq!(used.get(&Constellation::Beidou), Some(&3));
        assert_eq!(f.satellites_used, Some(21));
        let view = &f.satellites_in_view_by_constellation;
        assert_eq!(view.get(&Constellation::Gps), Some(&9));
        assert_eq!(view.get(&Constellation::Sbas), Some(&1));
        assert_eq!(view.get(&Constellation::Galileo), Some(&6));
        assert_eq!(f.satellites_in_view, Some(23));
        let g02 = f
            .satellites
            .iter()
            .find(|s| s.constellation == Constellation::Galileo && s.prn == 2)
            .unwrap();
        assert!(g02.used);
        assert!((f.speed_mps.unwrap() - 0.022 / 3.6).abs() < 1e-9);
        // Les précisions disparaissent quand la GST ne vient plus.
        assert_eq!(t.snapshot(1_000 + GST_STALE_MS + 1).sigma_lat_m, None);
    }

    #[test]
    fn solution_um980_flottante() {
        let mut t = FixTracker::new();
        feed(&mut t, UM980, 5_000);
        let f = t.snapshot(5_000);
        assert_eq!(f.quality, Quality::Float);
        assert_eq!(f.sigma_lat_m, Some(0.180));
        assert_eq!(f.course_deg, Some(123.4));
        assert_eq!(
            f.satellites_in_view_by_constellation
                .get(&Constellation::Beidou),
            Some(&3)
        );
        // GSA récente : on compte les satellites des GSA (9), pas les 28 de la GGA.
        assert_eq!(f.satellites_used, Some(9));
        assert_eq!(
            t.snapshot(5_000 + GSA_STALE_MS + 1).satellites_used,
            Some(28)
        );
    }

    #[test]
    fn gga_pour_le_caster() {
        let mut t = FixTracker::new();
        assert_eq!(t.caster_gga(0), None);
        t.push_line("$GPGGA,,,,,,0,,,,,,,,*66", 0);
        assert_eq!(t.caster_gga(0), None);
        feed(&mut t, F9P, 10_000);
        let g = t.caster_gga(10_500).unwrap();
        assert!(
            g.starts_with("$GPGGA,123519.00,4850.1480000,N,00220.1840000,E,4,"),
            "{g}"
        );
        assert!(crate::nmea::parse_sentence(&g).is_ok());
        // Position trop ancienne : rien n'est envoyé.
        assert_eq!(t.caster_gga(10_000 + POSITION_FRESH_MS + 1), None);
        // Position saisie à la main : pas une mesure.
        t.push_line(
            &with_checksum("GPGGA,123600,4850.148,N,00220.184,E,7,00,,67.0,M,46.1,M,,"),
            20_000,
        );
        assert_eq!(t.caster_gga(20_000), None);
    }

    #[test]
    fn phrases_valides_au_contenu_aleatoire_sans_panique() {
        let mut rng = Rng::new(7);
        let kinds = ["GGA", "GST", "RMC", "GSA", "GSV", "VTG"];
        let talkers = ["GP", "GN", "GL", "GA", "GB", "GQ", "GI", "BD", "XX"];
        let alphabet = b"0123456789.,-+NSEWAVTMKnaif*ZZ ";
        let mut t = FixTracker::new();
        for i in 0..20_000 {
            let mut body = format!(
                "{}{}",
                talkers[(rng.next() % talkers.len() as u64) as usize],
                kinds[(rng.next() % kinds.len() as u64) as usize]
            );
            let n = rng.next() % 120;
            for _ in 0..n {
                body.push(alphabet[(rng.next() % alphabet.len() as u64) as usize] as char);
            }
            t.push_line(&with_checksum(&body), i);
            let f = t.snapshot(i);
            let _ = f.caster_gga(i);
            let _ = serde_json::to_string(&f).unwrap();
        }
        // Et des phrases réelles abîmées champ par champ.
        for i in 0..20_000 {
            let l = F9P[(rng.next() % F9P.len() as u64) as usize];
            let body = &l[1..l.rfind('*').unwrap()];
            let mut fields: Vec<String> = body.split(',').map(String::from).collect();
            let k = 1 + (rng.next() as usize % (fields.len() - 1));
            let len = (rng.next() % 12) as usize;
            fields[k] = String::from_utf8_lossy(&rng.bytes(len))
                .chars()
                .filter(|c| c.is_ascii_graphic() && *c != '*' && *c != '$')
                .collect();
            t.push_line(&with_checksum(&fields.join(",")), i);
            let _ = t.snapshot(i).caster_gga(i);
        }
    }
}
