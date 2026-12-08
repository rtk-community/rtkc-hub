//! Évaluation des rovers à partir de leurs trames GGA, telles que le caster patché les publie
//! (`/api/v1/net`, objet `gga`) : type d'usage d'après le mouvement, logiciel d'après le
//! User-Agent, qualité du fix (temps en fixe, TTFF, pertes de fix) et règles de modération.
//!
//! Tout est calculé en mémoire, sur une fenêtre glissante de 10 minutes ; fonctions pures, testées
//! sans base de données. Les seuils tiennent compte de la précision des positions publiées par le
//! caster (flottants 32 bits, environ 0,4 m) et du bruit d'un positionnement autonome (quelques m).

use gnss_codec::geo::haversine_km;
use serde::Serialize;
use std::collections::{HashMap, VecDeque};

/// Fenêtre d'évaluation.
pub const WINDOW_MS: i64 = 10 * 60_000;
/// Au-delà, un déplacement entre deux GGA est un saut (540 km/h) : position falsifiée ou erronée.
pub const JUMP_SPEED_MS: f64 = 150.0;
/// Base de temps des vitesses : moyenner sur 30 s efface le bruit de position.
const BASELINE_MS: i64 = 30_000;

/// Une trame GGA valide, datée par le caster à sa réception.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Sample {
    pub t_ms: i64,
    pub lat: f64,
    pub lon: f64,
    pub alt: Option<f64>,
    /// 1 autonome, 2 DGNSS, 4 RTK fixe, 5 RTK flottant (autres : comptés comme autonome).
    pub quality: i32,
    pub nsats: Option<i32>,
    pub hdop: Option<f64>,
    pub diff_age: Option<f64>,
    /// Heure UTC du fix en secondes du jour (champ 1 de la GGA).
    pub utc_s: Option<f64>,
}

/// Lit « hhmmss.ss ».
pub fn parse_utc(s: &str) -> Option<f64> {
    if s.len() < 6 || !s.is_char_boundary(6) {
        return None;
    }
    let h: f64 = s[0..2].parse().ok()?;
    let m: f64 = s[2..4].parse().ok()?;
    let sec: f64 = s[4..].parse().ok()?;
    (h < 24.0 && m < 60.0 && sec < 61.0).then_some(h * 3600.0 + m * 60.0 + sec)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Default)]
#[serde(rename_all = "snake_case")]
pub enum Class {
    #[default]
    Inconnu,
    Statique,
    Pieton,
    Agricole,
    Vehicule,
    Drone,
    PositionFixe,
    Mobile,
}

impl Class {
    pub fn as_str(self) -> &'static str {
        match self {
            Class::Inconnu => "inconnu",
            Class::Statique => "statique",
            Class::Pieton => "pieton",
            Class::Agricole => "agricole",
            Class::Vehicule => "vehicule",
            Class::Drone => "drone",
            Class::PositionFixe => "position_fixe",
            Class::Mobile => "mobile",
        }
    }
    pub fn label(self) -> &'static str {
        match self {
            Class::Inconnu => "pas encore évalué",
            Class::Statique => "statique (levé, piquetage, base mobile)",
            Class::Pieton => "à pied",
            Class::Agricole => "engin agricole (lent, allers-retours)",
            Class::Vehicule => "véhicule",
            Class::Drone => "drone",
            Class::PositionFixe => "position déclarée fixe (GGA figée)",
            Class::Mobile => "mobile, usage indéterminé",
        }
    }
}

/// Logiciel du rover d'après le User-Agent, et l'usage qu'il suggère. Heuristique par sous-chaîne.
pub fn software(ua: Option<&str>) -> (String, Option<Class>) {
    let Some(ua) = ua.map(str::trim).filter(|u| !u.is_empty()) else {
        return ("inconnu".into(), None);
    };
    let l = ua.to_ascii_lowercase();
    const KNOWN: &[(&[&str], &str, Option<Class>)] = &[
        (&["agopengps", "agio"], "AgOpenGPS", Some(Class::Agricole)),
        (
            &[
                "mission planner",
                "ardupilot",
                "qgroundcontrol",
                "mavproxy",
                "px4",
            ],
            "station sol de drone",
            Some(Class::Drone),
        ),
        (&["rtkbase"], "RTKBase", None),
        (&["rtklib", "str2str", "rtknavi", "rtkrcv"], "RTKLIB", None),
        (&["emlid", "reachview", "reach"], "Emlid", None),
        (&["sw maps", "swmaps"], "SW Maps", None),
        (&["lefebure"], "Lefebure NTRIP Client", None),
        (&["qfield"], "QField", None),
        (&["u-center", "ucenter", "u-blox", "ublox"], "u-blox", None),
        (&["septentrio"], "Septentrio", None),
        (&["trimble"], "Trimble", None),
        (&["leica"], "Leica", None),
        (&["bnc", "bkg ntrip"], "BNC (BKG)", None),
        (&["rtkchub"], "Hub de RTK Community (simulateur)", None),
    ];
    for (keys, label, hint) in KNOWN {
        if keys.iter().any(|k| l.contains(k)) {
            return ((*label).into(), *hint);
        }
    }
    // « NTRIP Truc/1.2 » → « Truc »
    let name = ua
        .strip_prefix("NTRIP ")
        .or_else(|| ua.strip_prefix("Ntrip "))
        .unwrap_or(ua);
    let name = name.split(['/', ' ']).next().unwrap_or(name);
    (name.chars().take(40).collect(), None)
}

fn dist_m(a: &Sample, b: &Sample) -> f64 {
    haversine_km(a.lat, a.lon, b.lat, b.lon) * 1000.0
}

fn bearing_deg(a: &Sample, b: &Sample) -> f64 {
    let (p1, p2) = (a.lat.to_radians(), b.lat.to_radians());
    let dl = (b.lon - a.lon).to_radians();
    let y = dl.sin() * p2.cos();
    let x = p1.cos() * p2.sin() - p1.sin() * p2.cos() * dl.cos();
    (y.atan2(x).to_degrees() + 360.0) % 360.0
}

fn quantile(v: &mut [f64], q: f64) -> Option<f64> {
    if v.is_empty() {
        return None;
    }
    v.sort_by(|a, b| a.total_cmp(b));
    let i = ((v.len() - 1) as f64 * q).round() as usize;
    Some(v[i])
}

/// Mesures de mouvement sur la fenêtre.
#[derive(Debug, Clone, Default, Serialize)]
pub struct Motion {
    pub samples: usize,
    pub span_s: f64,
    /// Plus grand écart au centre de la fenêtre.
    pub spread_m: f64,
    pub speed_median_ms: Option<f64>,
    pub speed_p90_ms: Option<f64>,
    pub vertical_p90_ms: Option<f64>,
    pub alt_range_m: Option<f64>,
    pub u_turns: u32,
    pub frozen_utc: bool,
    pub identical_positions: bool,
}

#[derive(Debug, Clone, Default)]
pub struct Track {
    pub samples: VecDeque<Sample>,
    pub started_ms: i64,
    pub gga_count: i64,
    pub gga_bad: i64,
    /// (date, total valides, total invalides) à chaque tour, pour les taux sur la fenêtre.
    counts: VecDeque<(i64, i64, i64)>,
    pub first_gga_ms: Option<i64>,
    pub first_fix_ms: Option<i64>,
    /// Secondes passées en fixe, flottant, DGNSS, autonome.
    pub time_fix_s: f64,
    pub time_float_s: f64,
    pub time_dgnss_s: f64,
    pub time_single_s: f64,
    pub fix_losses: u32,
    pub travelled_m: f64,
    pub max_speed_ms: f64,
    pub alt_min: Option<f64>,
    pub alt_max: Option<f64>,
    pub distance_max_km: Option<f64>,
    pub jumps: u32,
    /// Dates des sauts sur la fenêtre et vitesse correspondante.
    jump_log: VecDeque<(i64, f64)>,
    pub class_seconds: HashMap<Class, f64>,
    pub class: Class,
    pub confidence: f64,
    last_classified_ms: Option<i64>,
}

impl Track {
    pub fn new(started_ms: i64) -> Self {
        Track {
            started_ms,
            class: Class::Inconnu,
            ..Default::default()
        }
    }

    /// Compteurs du caster à ce tour (valides, invalides).
    pub fn counts(&mut self, now_ms: i64, count: i64, bad: i64) {
        self.gga_count = count;
        self.gga_bad = bad;
        self.counts.push_back((now_ms, count, bad));
        while self
            .counts
            .front()
            .is_some_and(|(t, _, _)| now_ms - t > WINDOW_MS)
        {
            self.counts.pop_front();
        }
    }

    /// GGA valides et invalides reçues sur la fenêtre, et durée couverte (s).
    pub fn window_counts(&self) -> (i64, i64, f64) {
        match (self.counts.front(), self.counts.back()) {
            (Some(a), Some(b)) => (b.1 - a.1, b.2 - a.2, (b.0 - a.0) as f64 / 1000.0),
            _ => (0, 0, 0.0),
        }
    }

    /// Ajoute une nouvelle GGA valide. Retourne la vitesse si le déplacement est un saut.
    pub fn push(&mut self, s: Sample) -> Option<f64> {
        let mut jump = None;
        if self.first_gga_ms.is_none() {
            self.first_gga_ms = Some(s.t_ms);
        }
        if s.quality == 4 && self.first_fix_ms.is_none() {
            self.first_fix_ms = Some(s.t_ms);
        }
        if let Some(a) = s.alt {
            self.alt_min = Some(self.alt_min.map_or(a, |m| m.min(a)));
            self.alt_max = Some(self.alt_max.map_or(a, |m| m.max(a)));
        }
        if let Some(p) = self.samples.back().copied() {
            let dt = (s.t_ms - p.t_ms) as f64 / 1000.0;
            if dt <= 0.0 {
                return None;
            }
            // Temps attribué à la qualité précédente, sans compter les trous de plus d'une minute.
            let credit = dt.min(60.0);
            match p.quality {
                4 => self.time_fix_s += credit,
                5 => self.time_float_s += credit,
                2 => self.time_dgnss_s += credit,
                _ => self.time_single_s += credit,
            }
            if p.quality == 4 && s.quality != 4 {
                self.fix_losses += 1;
            }
            let d = dist_m(&p, &s);
            let v = d / dt;
            if v > JUMP_SPEED_MS && d > 1000.0 {
                self.jumps += 1;
                self.jump_log.push_back((s.t_ms, v));
                jump = Some(v);
            } else {
                // Le bruit de position ne compte pas comme déplacement.
                let noise = match s.quality {
                    4 => 0.5,
                    5 => 1.0,
                    _ => 5.0,
                };
                if d > noise {
                    self.travelled_m += d;
                }
            }
        }
        self.samples.push_back(s);
        while self
            .samples
            .front()
            .is_some_and(|f| s.t_ms - f.t_ms > WINDOW_MS)
        {
            self.samples.pop_front();
        }
        while self
            .jump_log
            .front()
            .is_some_and(|(t, _)| s.t_ms - t > WINDOW_MS)
        {
            self.jump_log.pop_front();
        }
        jump
    }

    /// Sauts sur la fenêtre (nombre, vitesse la plus forte).
    pub fn recent_jumps(&self) -> (usize, f64) {
        (
            self.jump_log.len(),
            self.jump_log.iter().map(|j| j.1).fold(0.0, f64::max),
        )
    }

    pub fn last(&self) -> Option<&Sample> {
        self.samples.back()
    }

    /// Vitesse sur les 30 dernières secondes (m/s).
    pub fn current_speed(&self) -> Option<f64> {
        let b = self.samples.back()?;
        let a = self
            .samples
            .iter()
            .rev()
            .find(|a| b.t_ms - a.t_ms >= BASELINE_MS / 2)?;
        Some(dist_m(a, b) / ((b.t_ms - a.t_ms) as f64 / 1000.0))
    }

    pub fn motion(&self) -> Motion {
        let s: Vec<&Sample> = self.samples.iter().collect();
        let mut m = Motion {
            samples: s.len(),
            ..Default::default()
        };
        if s.len() < 2 {
            return m;
        }
        m.span_s = (s[s.len() - 1].t_ms - s[0].t_ms) as f64 / 1000.0;
        let (clat, clon) = (
            s.iter().map(|p| p.lat).sum::<f64>() / s.len() as f64,
            s.iter().map(|p| p.lon).sum::<f64>() / s.len() as f64,
        );
        m.spread_m = s
            .iter()
            .map(|p| haversine_km(p.lat, p.lon, clat, clon) * 1000.0)
            .fold(0.0, f64::max);
        m.identical_positions = s.iter().all(|p| p.lat == s[0].lat && p.lon == s[0].lon);
        let utc: Vec<f64> = s.iter().rev().take(3).filter_map(|p| p.utc_s).collect();
        m.frozen_utc = utc.len() == 3 && utc.iter().all(|u| *u == utc[0]);

        // Vitesses horizontale et verticale sur une base de 30 s, sans les sauts.
        let mut hs = Vec::new();
        let mut vs = Vec::new();
        let mut j = 0;
        for i in 0..s.len() {
            while j < i && s[i].t_ms - s[j + 1].t_ms >= BASELINE_MS {
                j += 1;
            }
            let dt = (s[i].t_ms - s[j].t_ms) as f64 / 1000.0;
            if dt * 1000.0 < BASELINE_MS as f64 * 0.8 {
                continue;
            }
            let v = dist_m(s[j], s[i]) / dt;
            if v > JUMP_SPEED_MS {
                continue;
            }
            hs.push(v);
            if let (Some(a), Some(b)) = (s[j].alt, s[i].alt) {
                // Altitude d'un fix autonome : trop bruitée pour une vitesse verticale.
                if s[i].quality != 1 || (b - a).abs() > 20.0 {
                    vs.push(((b - a) / dt).abs());
                }
            }
        }
        m.speed_median_ms = quantile(&mut hs.clone(), 0.5);
        m.speed_p90_ms = quantile(&mut hs, 0.9);
        m.vertical_p90_ms = quantile(&mut vs, 0.9);
        let alts: Vec<f64> = s.iter().filter_map(|p| p.alt).collect();
        if !alts.is_empty() {
            let (lo, hi) = alts
                .iter()
                .fold((f64::MAX, f64::MIN), |(lo, hi), a| (lo.min(*a), hi.max(*a)));
            m.alt_range_m = Some(hi - lo);
        }

        // Demi-tours : caps successifs entre points espacés d'au moins 15 m.
        let mut pts: Vec<&Sample> = vec![s[0]];
        for p in &s[1..] {
            if dist_m(pts[pts.len() - 1], p) >= 15.0 {
                pts.push(p);
            }
        }
        let caps: Vec<f64> = pts.windows(2).map(|w| bearing_deg(w[0], w[1])).collect();
        for w in caps.windows(2) {
            let d = (w[1] - w[0]).abs() % 360.0;
            if d.min(360.0 - d) >= 150.0 {
                m.u_turns += 1;
            }
        }
        m
    }

    /// Classe le rover sur la fenêtre ; `hint` vient du logiciel. Met à jour la classe courante
    /// et le temps passé dans chaque classe.
    pub fn classify(&mut self, now_ms: i64, hint: Option<Class>) -> (Class, f64) {
        let (c, conf) = classify_motion(&self.motion(), self.last().map(|s| s.quality), hint);
        if let Some(t) = self.last_classified_ms {
            let dt = ((now_ms - t) as f64 / 1000.0).clamp(0.0, 60.0);
            *self.class_seconds.entry(self.class).or_default() += dt;
        }
        self.last_classified_ms = Some(now_ms);
        self.class = c;
        self.confidence = conf;
        (c, conf)
    }

    /// Classe dominante de la session (la plus longue), ou la classe courante.
    pub fn dominant(&self) -> Class {
        self.class_seconds
            .iter()
            .filter(|(c, _)| **c != Class::Inconnu)
            .max_by(|a, b| a.1.total_cmp(b.1))
            .map(|(c, _)| *c)
            .unwrap_or(self.class)
    }

    /// Temps jusqu'au premier fix, depuis la première GGA.
    pub fn ttff_s(&self) -> Option<f64> {
        Some((self.first_fix_ms? - self.first_gga_ms?) as f64 / 1000.0)
    }
}

pub fn classify_motion(m: &Motion, quality: Option<i32>, hint: Option<Class>) -> (Class, f64) {
    if m.samples < 3 || m.span_s < 20.0 {
        return (Class::Inconnu, 0.0);
    }
    let conf = (m.samples as f64 / 12.0).min(1.0) * (m.span_s / 120.0).clamp(0.3, 1.0);
    if m.frozen_utc {
        return (Class::PositionFixe, 0.9);
    }
    if m.identical_positions && matches!(quality, Some(1) | Some(2)) && m.span_s >= 60.0 {
        // Un fix autonome bouge toujours de quelques décimètres : une position strictement
        // identique est saisie à la main ou rejouée.
        return (Class::PositionFixe, 0.7);
    }
    let static_radius = match quality {
        Some(4) => 1.0,
        Some(5) => 2.5,
        _ => 15.0,
    };
    let med = m.speed_median_ms.unwrap_or(0.0);
    let p90 = m.speed_p90_ms.unwrap_or(0.0);
    if m.spread_m <= static_radius || (p90 < 0.15 && m.spread_m <= static_radius * 3.0) {
        return (Class::Statique, conf);
    }
    let climbing = m.vertical_p90_ms.unwrap_or(0.0) >= 1.0
        && m.alt_range_m.unwrap_or(0.0) >= 10.0
        && m.vertical_p90_ms.unwrap_or(0.0) >= 0.5 * med.max(0.1);
    if climbing || (hint == Some(Class::Drone) && med > 0.3) {
        return (Class::Drone, conf);
    }
    let slow = (0.4..=4.5).contains(&med);
    if slow && (m.u_turns >= 2 || (hint == Some(Class::Agricole) && med <= 6.0)) {
        return (Class::Agricole, conf);
    }
    if hint == Some(Class::Agricole) && med > 0.3 && med <= 6.0 {
        return (Class::Agricole, conf * 0.8);
    }
    if med >= 4.5 || p90 >= 8.0 {
        return (Class::Vehicule, conf);
    }
    if (0.3..=2.2).contains(&med) {
        return (Class::Pieton, conf * 0.8);
    }
    (Class::Mobile, conf * 0.6)
}

/// Signalement produit par l'évaluation d'une session.
#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct Flag {
    pub code: &'static str,
    pub level: &'static str,
    pub message: String,
    pub details: serde_json::Value,
}

/// Contexte d'une session pour les règles de modération.
pub struct SessionContext {
    pub now_ms: i64,
    pub source_virtual: bool,
    pub distance_km: Option<f64>,
    pub max_distance_km: f64,
}

pub fn session_flags(t: &Track, ctx: &SessionContext) -> Vec<Flag> {
    let mut f = Vec::new();
    let age_s = (ctx.now_ms - t.started_ms) as f64 / 1000.0;
    if ctx.source_virtual && t.gga_count == 0 && age_s >= 30.0 {
        f.push(Flag {
            code: "gga_absente",
            level: "info",
            message: "le rover demande une base virtuelle (NEAR) sans envoyer de GGA : aucune base ne peut lui être servie".into(),
            details: serde_json::json!({"age_s": age_s.round()}),
        });
    }
    let (ok, bad, span) = t.window_counts();
    if bad >= 5 && bad as f64 >= ok as f64 {
        f.push(Flag {
            code: "gga_invalides",
            level: "warning",
            message: format!(
                "{bad} GGA rejetées sur {} (sans fix, mal formées ou somme de contrôle fausse)",
                ok + bad
            ),
            details: serde_json::json!({"valid": ok, "invalid": bad}),
        });
    }
    if span >= 60.0 && (ok + bad) as f64 / span > 2.0 {
        f.push(Flag {
            code: "gga_trop_frequente",
            level: "info",
            message: format!(
                "{:.1} GGA par seconde : une toutes les 1 à 10 s suffit",
                (ok + bad) as f64 / span
            ),
            details: serde_json::json!({"per_s": ((ok + bad) as f64 / span * 10.0).round() / 10.0}),
        });
    }
    let (n, vmax) = t.recent_jumps();
    if n > 0 {
        f.push(Flag {
            code: "saut_position",
            level: "warning",
            message: format!(
                "{n} saut(s) de position impossible(s) ({:.0} km/h) : position falsifiée ou récepteur défaillant",
                vmax * 3.6
            ),
            details: serde_json::json!({"jumps": n, "max_speed_kmh": (vmax * 3.6).round()}),
        });
    }
    if let Some(d) = ctx.distance_km.filter(|d| *d > ctx.max_distance_km) {
        f.push(Flag {
            code: "hors_couverture",
            level: "info",
            message: format!(
                "à {d:.0} km de la base servie (au-delà de {:.0} km) : RTK dégradé ou impossible",
                ctx.max_distance_km
            ),
            details: serde_json::json!({"distance_km": (d * 10.0).round() / 10.0}),
        });
    }
    if t.class == Class::PositionFixe {
        f.push(Flag {
            code: "position_fixe",
            level: "info",
            message: "GGA figée ou position saisie : le rover ne transmet pas sa position réelle"
                .into(),
            details: serde_json::Value::Null,
        });
    }
    f
}

#[cfg(test)]
mod tests {
    use super::*;

    const LAT0: f64 = 45.0;
    const LON0: f64 = 4.0;

    /// Point à `east` m à l'est et `north` m au nord de (LAT0, LON0).
    fn at(t_s: f64, east: f64, north: f64, alt: f64, quality: i32) -> Sample {
        let lat = LAT0 + north / 111_195.0;
        let lon = LON0 + east / (111_195.0 * LAT0.to_radians().cos());
        Sample {
            t_ms: (t_s * 1000.0) as i64,
            lat,
            lon,
            alt: Some(alt),
            quality,
            nsats: Some(14),
            hdop: Some(0.8),
            diff_age: Some(1.0),
            utc_s: Some(36_000.0 + t_s),
        }
    }

    fn run(points: impl Iterator<Item = Sample>, hint: Option<Class>) -> (Track, Class) {
        let mut t = Track::new(0);
        let mut last = 0;
        for p in points {
            t.push(p);
            last = p.t_ms;
        }
        let (c, _) = t.classify(last, hint);
        (t, c)
    }

    #[test]
    fn heure_utc() {
        assert_eq!(parse_utc("123519.00"), Some(45_319.0));
        assert_eq!(parse_utc("1235"), None);
        assert_eq!(parse_utc("993519"), None);
    }

    #[test]
    fn statique_en_fixe_avec_bruit() {
        let pts = (0..60).map(|i| {
            // ±0,2 m : bruit d'un fix RTK et pas des flottants 32 bits du caster (0,4 m en latitude).
            let n = ((i * 7919) % 13) as f64 / 13.0 * 0.4 - 0.2;
            at(i as f64 * 5.0, n, -n * 0.6, 200.0 + n * 0.02, 4)
        });
        let (t, c) = run(pts, None);
        assert_eq!(c, Class::Statique);
        assert!(t.travelled_m < 5.0, "parcouru {}", t.travelled_m);
        assert_eq!(t.fix_losses, 0);
        assert!(t.time_fix_s > 290.0);
    }

    #[test]
    fn statique_en_autonome_bruit_metrique() {
        let pts = (0..40).map(|i| {
            let n = ((i * 31) % 11) as f64 / 11.0 * 6.0 - 3.0; // ±3 m
            at(i as f64 * 5.0, n, n * 0.5, 200.0 + n, 1)
        });
        assert_eq!(run(pts, None).1, Class::Statique);
    }

    #[test]
    fn pieton() {
        let pts = (0..40).map(|i| at(i as f64 * 5.0, i as f64 * 5.0 * 1.2, 0.0, 200.0, 4));
        assert_eq!(run(pts, None).1, Class::Pieton);
    }

    #[test]
    fn engin_agricole_par_allers_retours() {
        // Passes de 100 m à 2,5 m/s, décalées de 6 m.
        let mut pts = Vec::new();
        let mut t = 0.0;
        for pass in 0..6 {
            for k in 0..=20 {
                let x = if pass % 2 == 0 {
                    k as f64 * 5.0
                } else {
                    100.0 - k as f64 * 5.0
                };
                pts.push(at(t, x, pass as f64 * 6.0, 200.0, 4));
                t += 2.0;
            }
        }
        let (tr, c) = run(pts.into_iter(), None);
        assert_eq!(c, Class::Agricole, "{:?}", tr.motion());
    }

    #[test]
    fn vehicule() {
        let pts = (0..40).map(|i| at(i as f64 * 5.0, i as f64 * 5.0 * 15.0, 0.0, 200.0, 5));
        assert_eq!(run(pts, None).1, Class::Vehicule);
    }

    #[test]
    fn drone_qui_monte() {
        let pts = (0..40).map(|i| {
            let t = i as f64 * 3.0;
            at(t, t * 1.0, 0.0, 200.0 + (t * 2.0).min(60.0), 4)
        });
        assert_eq!(run(pts, None).1, Class::Drone);
    }

    #[test]
    fn gga_figee() {
        let mut pts: Vec<Sample> = (0..10)
            .map(|i| at(i as f64 * 5.0, 0.0, 0.0, 200.0, 1))
            .collect();
        for p in &mut pts {
            p.utc_s = Some(36_000.0);
        }
        assert_eq!(run(pts.into_iter(), None).1, Class::PositionFixe);
    }

    #[test]
    fn saut_et_signalements() {
        let mut t = Track::new(0);
        t.push(at(0.0, 0.0, 0.0, 200.0, 4));
        t.push(at(5.0, 1.0, 0.0, 200.0, 4));
        assert_eq!(
            t.push(at(10.0, 50_000.0, 0.0, 200.0, 4))
                .map(|v| v > 1000.0),
            Some(true)
        );
        t.counts(0, 0, 0);
        t.counts(70_000, 10, 30);
        let flags = session_flags(
            &t,
            &SessionContext {
                now_ms: 70_000,
                source_virtual: true,
                distance_km: Some(72.0),
                max_distance_km: 50.0,
            },
        );
        let codes: Vec<&str> = flags.iter().map(|f| f.code).collect();
        assert_eq!(codes, ["gga_invalides", "saut_position", "hors_couverture"]);
    }

    #[test]
    fn ttff_et_pertes_de_fix() {
        let mut t = Track::new(0);
        for (i, q) in [1, 1, 5, 5, 4, 4, 5, 4].iter().enumerate() {
            t.push(at(i as f64 * 5.0, 0.0, 0.0, 200.0, *q));
        }
        assert_eq!(t.ttff_s(), Some(20.0));
        assert_eq!(t.fix_losses, 1);
        assert_eq!(t.time_single_s, 10.0);
    }

    #[test]
    fn logiciels() {
        assert_eq!(
            software(Some("NTRIP AgOpenGPS/5.8")).1,
            Some(Class::Agricole)
        );
        assert_eq!(software(Some("NTRIP RTKLIB/demo5")).0, "RTKLIB");
        assert_eq!(software(Some("NTRIP JaneClient/2.1")).0, "JaneClient");
        assert_eq!(software(None).0, "inconnu");
    }
}
