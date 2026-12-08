//! Mesures et rapport de la flotte : compteurs de chaque rover (taille fixe), regroupements par
//! scénario et pour toute la flotte, centiles p50/p95/p99, rapport JSON et Markdown.

use serde::Serialize;
use std::collections::BTreeMap;
use std::sync::atomic::{AtomicU64, Ordering};

/// Bornes hautes des classes d'histogramme (ms). La dernière classe est « au-delà ».
pub const BORNES_MS: [u32; 32] = [
    5, 10, 20, 30, 50, 75, 100, 150, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1250, 1500,
    1750, 2000, 2500, 3000, 4000, 5000, 7500, 10_000, 15_000, 20_000, 30_000, 60_000, 120_000,
];
pub const NB_CLASSES: usize = BORNES_MS.len() + 1;

fn classe(ms: f64) -> usize {
    BORNES_MS
        .iter()
        .position(|&b| ms <= b as f64)
        .unwrap_or(BORNES_MS.len())
}

/// Centile lu dans un histogramme : borne haute de la classe (ms) ; `None` si vide.
fn centile_classes(c: &[u64], q: f64) -> Option<f64> {
    let total: u64 = c.iter().sum();
    if total == 0 {
        return None;
    }
    let rang = ((q * total as f64).ceil() as u64).max(1);
    let mut cumul = 0;
    for (i, &n) in c.iter().enumerate() {
        cumul += n;
        if cumul >= rang {
            return Some(BORNES_MS.get(i).map_or(f64::INFINITY, |&b| b as f64));
        }
    }
    None
}

/// Histogramme compact (un par rover : 132 octets).
#[derive(Clone, Debug)]
pub struct Histo {
    c: [u32; NB_CLASSES],
}

impl Default for Histo {
    fn default() -> Self {
        Histo { c: [0; NB_CLASSES] }
    }
}

impl Histo {
    pub fn ajouter(&mut self, ms: f64) {
        let i = classe(ms);
        self.c[i] = self.c[i].saturating_add(1);
    }
    pub fn nombre(&self) -> u64 {
        self.c.iter().map(|&n| n as u64).sum()
    }
    pub fn classes(&self) -> Vec<u64> {
        self.c.iter().map(|&n| n as u64).collect()
    }
}

/// Histogramme partagé entre rovers (paliers de montée en charge).
pub struct HistoAtomique {
    c: [AtomicU64; NB_CLASSES],
}

impl Default for HistoAtomique {
    fn default() -> Self {
        HistoAtomique {
            c: std::array::from_fn(|_| AtomicU64::new(0)),
        }
    }
}

impl HistoAtomique {
    pub fn ajouter(&self, ms: f64) {
        self.c[classe(ms)].fetch_add(1, Ordering::Relaxed);
    }
    pub fn centiles(&self) -> Centiles {
        let c: Vec<u64> = self.c.iter().map(|a| a.load(Ordering::Relaxed)).collect();
        Centiles::depuis_classes(&c)
    }
}

/// p50, p95, p99 et nombre d'échantillons (ms).
#[derive(Clone, Debug, Default, Serialize, PartialEq)]
pub struct Centiles {
    pub n: u64,
    pub p50: Option<f64>,
    pub p95: Option<f64>,
    pub p99: Option<f64>,
    pub max: Option<f64>,
}

fn fini(x: Option<f64>) -> Option<f64> {
    x.filter(|v| v.is_finite())
}

impl Centiles {
    /// Centiles exacts d'une liste de valeurs.
    pub fn exacts(v: &mut [f64]) -> Centiles {
        v.sort_by(|a, b| a.total_cmp(b));
        let at = |q: f64| -> Option<f64> {
            if v.is_empty() {
                return None;
            }
            let i = ((q * v.len() as f64).ceil() as usize).clamp(1, v.len()) - 1;
            v.get(i).copied()
        };
        Centiles {
            n: v.len() as u64,
            p50: at(0.50),
            p95: at(0.95),
            p99: at(0.99),
            max: v.last().copied(),
        }
    }

    /// Centiles d'un histogramme (borne haute de la classe ; `None` au-delà de 120 s).
    pub fn depuis_classes(c: &[u64]) -> Centiles {
        Centiles {
            n: c.iter().sum(),
            p50: fini(centile_classes(c, 0.50)),
            p95: fini(centile_classes(c, 0.95)),
            p99: fini(centile_classes(c, 0.99)),
            max: fini(centile_classes(c, 1.0)),
        }
    }
}

/// Compteurs d'un rover, de taille bornée.
#[derive(Clone, Debug, Default)]
pub struct StatsRover {
    pub connexions: u32,
    pub connexion_ms: Option<f64>,
    pub premier_rtcm_ms: Option<f64>,
    pub octets: u64,
    pub trames: Vec<(u16, u64)>,
    pub crc_faux: u32,
    pub age: Histo,
    pub age_somme_ms: f64,
    pub age_max_ms: f64,
    pub derniere_epoque: Option<u32>,
    pub station: Option<u16>,
    pub stations: Vec<u16>,
    pub changements_base: u32,
    pub arp: Option<[f64; 3]>,
    pub changements_arp: u32,
    pub reconnexions: u32,
    pub reconnexion_ms: Vec<f64>,
    pub erreurs: Vec<(&'static str, u32)>,
    pub gga: u64,
}

/// Au plus tant de stations distinctes gardées par rover.
const MAX_STATIONS: usize = 16;
/// Au plus tant de durées de reconnexion gardées par rover.
const MAX_RECONNEXIONS: usize = 64;

impl StatsRover {
    pub fn trame(&mut self, type_msg: u16) {
        match self.trames.iter_mut().find(|(t, _)| *t == type_msg) {
            Some((_, n)) => *n += 1,
            None => {
                if self.trames.len() < 32 {
                    self.trames.push((type_msg, 1));
                }
            }
        }
    }

    pub fn erreur(&mut self, genre: &'static str) {
        match self.erreurs.iter_mut().find(|(g, _)| *g == genre) {
            Some((_, n)) => *n += 1,
            None => self.erreurs.push((genre, 1)),
        }
    }

    /// Station de référence vue dans une 1005/1006 : compte les bascules NEAR/VBS.
    pub fn station_vue(&mut self, id: u16, arp: Option<[f64; 3]>) {
        if self.station.is_some_and(|s| s != id) {
            self.changements_base += 1;
        }
        self.station = Some(id);
        if !self.stations.contains(&id) && self.stations.len() < MAX_STATIONS {
            self.stations.push(id);
        }
        if let Some(p) = arp {
            if let Some(q) = self.arp {
                let d =
                    ((p[0] - q[0]).powi(2) + (p[1] - q[1]).powi(2) + (p[2] - q[2]).powi(2)).sqrt();
                if d > 10.0 {
                    self.changements_arp += 1;
                }
            }
            self.arp = Some(p);
        }
    }

    pub fn age(&mut self, ms: f64) {
        self.age.ajouter(ms);
        self.age_somme_ms += ms;
        self.age_max_ms = self.age_max_ms.max(ms);
    }

    pub fn reconnexion(&mut self, ms: f64) {
        self.reconnexions += 1;
        if self.reconnexion_ms.len() < MAX_RECONNEXIONS {
            self.reconnexion_ms.push(ms);
        }
    }
}

/// Ligne du rapport détaillé (un rover).
#[derive(Clone, Debug, Serialize)]
pub struct RoverRapport {
    pub id: u32,
    pub groupe: String,
    pub scenario: String,
    pub montage: String,
    pub graine: u64,
    pub lat0: f64,
    pub lon0: f64,
    pub session_s: f64,
    pub duree_reelle_s: f64,
    pub temps_simule_s: f64,
    pub distance_km: f64,
    pub connexions: u32,
    pub connexion_ms: Option<f64>,
    pub premier_rtcm_ms: Option<f64>,
    pub octets: u64,
    pub trames: BTreeMap<u16, u64>,
    pub crc_faux: u32,
    pub age_moyen_ms: Option<f64>,
    pub age_max_ms: Option<f64>,
    pub ages: u64,
    pub stations: Vec<u16>,
    pub changements_base: u32,
    pub changements_position_base: u32,
    pub masques: u32,
    pub coupures: u32,
    pub coupures_reseau: u32,
    pub reconnexions: u32,
    pub reconnexion_ms_max: Option<f64>,
    pub gga_envoyees: u64,
    pub erreurs: BTreeMap<String, u32>,
    pub interrompu: bool,
    #[serde(skip)]
    pub age_classes: Vec<u64>,
    #[serde(skip)]
    pub reconnexion_ms: Vec<f64>,
}

/// Regroupement (un scénario, ou toute la flotte).
#[derive(Clone, Debug, Default)]
pub struct Agregat {
    rovers: u64,
    connectes: u64,
    sans_rtcm: u64,
    interrompus: u64,
    connexion_ms: Vec<f64>,
    premier_rtcm_ms: Vec<f64>,
    reconnexion_ms: Vec<f64>,
    age: Vec<u64>,
    age_max_ms: f64,
    octets: u64,
    trames: BTreeMap<u16, u64>,
    crc_faux: u64,
    changements_base: u64,
    changements_position_base: u64,
    masques: u64,
    coupures: u64,
    coupures_reseau: u64,
    reconnexions: u64,
    gga: u64,
    distance_km: f64,
    temps_simule_s: f64,
    erreurs: BTreeMap<String, u64>,
}

impl Agregat {
    pub fn ajouter(&mut self, r: &RoverRapport) {
        if self.age.is_empty() {
            self.age = vec![0; NB_CLASSES];
        }
        self.rovers += 1;
        if r.connexions > 0 {
            self.connectes += 1;
        }
        if r.premier_rtcm_ms.is_none() {
            self.sans_rtcm += 1;
        }
        if r.interrompu {
            self.interrompus += 1;
        }
        self.connexion_ms.extend(r.connexion_ms);
        self.premier_rtcm_ms.extend(r.premier_rtcm_ms);
        self.reconnexion_ms.extend(r.reconnexion_ms.iter().copied());
        for (a, b) in self.age.iter_mut().zip(&r.age_classes) {
            *a += b;
        }
        self.age_max_ms = self.age_max_ms.max(r.age_max_ms.unwrap_or(0.0));
        self.octets += r.octets;
        for (t, n) in &r.trames {
            *self.trames.entry(*t).or_default() += n;
        }
        self.crc_faux += r.crc_faux as u64;
        self.changements_base += r.changements_base as u64;
        self.changements_position_base += r.changements_position_base as u64;
        self.masques += r.masques as u64;
        self.coupures += r.coupures as u64;
        self.coupures_reseau += r.coupures_reseau as u64;
        self.reconnexions += r.reconnexions as u64;
        self.gga += r.gga_envoyees;
        self.distance_km += r.distance_km;
        self.temps_simule_s += r.temps_simule_s;
        for (g, n) in &r.erreurs {
            *self.erreurs.entry(g.clone()).or_default() += *n as u64;
        }
    }

    pub fn rapport(&mut self) -> AgregatRapport {
        AgregatRapport {
            rovers: self.rovers,
            connectes: self.connectes,
            jamais_connectes: self.rovers - self.connectes,
            sans_rtcm: self.sans_rtcm,
            interrompus: self.interrompus,
            connexion_ms: Centiles::exacts(&mut self.connexion_ms),
            premier_rtcm_ms: Centiles::exacts(&mut self.premier_rtcm_ms),
            age_correction_ms: Centiles::depuis_classes(&self.age),
            age_correction_max_ms: self.age_max_ms,
            reconnexion_ms: Centiles::exacts(&mut self.reconnexion_ms),
            octets: self.octets,
            trames: self.trames.clone(),
            crc_faux: self.crc_faux,
            changements_base: self.changements_base,
            changements_position_base: self.changements_position_base,
            masques: self.masques,
            coupures: self.coupures,
            coupures_reseau: self.coupures_reseau,
            reconnexions: self.reconnexions,
            gga_envoyees: self.gga,
            distance_km: self.distance_km,
            heures_simulees: self.temps_simule_s / 3600.0,
            erreurs: self.erreurs.clone(),
        }
    }
}

#[derive(Clone, Debug, Serialize)]
pub struct AgregatRapport {
    pub rovers: u64,
    pub connectes: u64,
    pub jamais_connectes: u64,
    pub sans_rtcm: u64,
    pub interrompus: u64,
    pub connexion_ms: Centiles,
    pub premier_rtcm_ms: Centiles,
    pub age_correction_ms: Centiles,
    pub age_correction_max_ms: f64,
    pub reconnexion_ms: Centiles,
    pub octets: u64,
    pub trames: BTreeMap<u16, u64>,
    pub crc_faux: u64,
    pub changements_base: u64,
    pub changements_position_base: u64,
    pub masques: u64,
    pub coupures: u64,
    pub coupures_reseau: u64,
    pub reconnexions: u64,
    pub gga_envoyees: u64,
    pub distance_km: f64,
    pub heures_simulees: f64,
    pub erreurs: BTreeMap<String, u64>,
}

/// Un palier de montée en charge.
#[derive(Clone, Debug, Serialize)]
pub struct PalierRapport {
    pub cible: usize,
    pub lances: usize,
    pub connectes: usize,
    pub duree_s: f64,
    pub connexion_ms: Centiles,
    pub premier_rtcm_ms: Centiles,
    pub age_correction_ms: Centiles,
    pub erreurs: u64,
    pub octets_par_s: f64,
    pub cpu_machine_pct: Option<f64>,
    pub mem_disponible_pct: Option<f64>,
    pub rss_simulateur_mo: Option<f64>,
}

#[derive(Clone, Debug, Serialize)]
pub struct Descripteurs {
    pub souple_avant: u64,
    pub souple: u64,
    pub dur: u64,
    pub besoin: u64,
}

#[derive(Clone, Debug, Serialize)]
pub struct Simulateur {
    pub rss_fin_mo: Option<f64>,
    pub rss_max_mo: Option<f64>,
    pub cpu_s: Option<f64>,
    pub cpu_moyen_pct: Option<f64>,
    /// Mémoire du processus par rover simultané (Kio), grossièrement : (pic − départ) / pic de
    /// rovers connectés.
    pub kio_par_rover: Option<f64>,
}

/// Rapport complet de la flotte.
#[derive(Clone, Debug, Serialize)]
pub struct Rapport {
    pub caster: String,
    pub debut: String,
    pub duree_s: f64,
    pub echelle_temps: f64,
    pub fin: String,
    pub arret_securite: Option<String>,
    pub rovers_prevus: usize,
    pub rovers_lances: usize,
    pub connectes_max: usize,
    pub connectes_a_l_arret: usize,
    pub descripteurs: Option<Descripteurs>,
    pub simulateur: Simulateur,
    pub global: AgregatRapport,
    pub scenarios: BTreeMap<String, AgregatRapport>,
    pub paliers: Vec<PalierRapport>,
}

fn ms(c: &Centiles) -> String {
    let f = |x: Option<f64>| x.map_or("–".to_string(), |v| format!("{v:.0}"));
    format!("{} / {} / {}", f(c.p50), f(c.p95), f(c.p99))
}

impl Rapport {
    /// Résumé court en Markdown.
    pub fn markdown(&self) -> String {
        let mut s = String::new();
        s.push_str("# Rapport de flotte simulée\n\n");
        s.push_str(&format!(
            "- Caster : `{}` ; début {} ; durée {:.0} s ; temps accéléré ×{}\n",
            self.caster, self.debut, self.duree_s, self.echelle_temps
        ));
        s.push_str(&format!("- Fin : {}\n", self.fin));
        s.push_str(&format!(
            "- Rovers : {} prévus, {} lancés, {} connectés au plus fort, {} à l'arrêt\n",
            self.rovers_prevus, self.rovers_lances, self.connectes_max, self.connectes_a_l_arret
        ));
        if let Some(d) = &self.descripteurs {
            s.push_str(&format!(
                "- Descripteurs : limite {} (dure {}), besoin {}\n",
                d.souple, d.dur, d.besoin
            ));
        }
        let m = &self.simulateur;
        let f = |x: Option<f64>, u: &str| x.map_or("–".to_string(), |v| format!("{v:.1} {u}"));
        s.push_str(&format!(
            "- Simulateur : mémoire max {}, processeur {} ({}), {} par rover\n\n",
            f(m.rss_max_mo, "Mo"),
            f(m.cpu_s, "s"),
            f(m.cpu_moyen_pct, "%"),
            f(m.kio_par_rover, "Kio")
        ));
        s.push_str("Temps en ms, p50 / p95 / p99.\n\n");
        s.push_str("| Scénario | Rovers | Connectés | Connexion | 1re trame | Âge correction | Bascules de base | Coupures (réseau) | Reconnexions | Erreurs |\n");
        s.push_str("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n");
        let ligne = |nom: &str, a: &AgregatRapport| {
            let err: u64 = a.erreurs.values().sum();
            format!(
                "| {nom} | {} | {} | {} | {} | {} | {} | {} ({}) | {} | {} |\n",
                a.rovers,
                a.connectes,
                ms(&a.connexion_ms),
                ms(&a.premier_rtcm_ms),
                ms(&a.age_correction_ms),
                a.changements_base,
                a.coupures,
                a.coupures_reseau,
                a.reconnexions,
                err
            )
        };
        for (nom, a) in &self.scenarios {
            s.push_str(&ligne(nom, a));
        }
        s.push_str(&ligne("**total**", &self.global));
        if !self.global.erreurs.is_empty() {
            s.push_str("\nErreurs : ");
            let e: Vec<String> = self
                .global
                .erreurs
                .iter()
                .map(|(k, v)| format!("{k} {v}"))
                .collect();
            s.push_str(&e.join(", "));
            s.push('\n');
        }
        if !self.paliers.is_empty() {
            s.push_str("\n## Paliers\n\n| Cible | Connectés | Connexion | 1re trame | Âge correction | Erreurs | Processeur machine | Mémoire libre |\n| --- | --- | --- | --- | --- | --- | --- | --- |\n");
            for p in &self.paliers {
                s.push_str(&format!(
                    "| {} | {} | {} | {} | {} | {} | {} | {} |\n",
                    p.cible,
                    p.connectes,
                    ms(&p.connexion_ms),
                    ms(&p.premier_rtcm_ms),
                    ms(&p.age_correction_ms),
                    p.erreurs,
                    f(p.cpu_machine_pct, "%"),
                    f(p.mem_disponible_pct, "%"),
                ));
            }
        }
        s
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn centiles_exacts_et_par_classes() {
        let mut v: Vec<f64> = (1..=100).map(|x| x as f64).collect();
        let c = Centiles::exacts(&mut v);
        assert_eq!(
            (c.p50, c.p95, c.p99, c.max),
            (Some(50.0), Some(95.0), Some(99.0), Some(100.0))
        );
        assert_eq!(Centiles::exacts(&mut []).p50, None);
        let h = HistoAtomique::default();
        for _ in 0..90 {
            h.ajouter(80.0);
        }
        for _ in 0..10 {
            h.ajouter(900.0);
        }
        let c = h.centiles();
        assert_eq!(c.n, 100);
        assert_eq!(c.p50, Some(100.0));
        assert_eq!(c.p95, Some(900.0));
        h.ajouter(1e9);
        assert_eq!(h.centiles().max, None);
    }

    #[test]
    fn stats_rover_bornees_et_bascules() {
        let mut s = StatsRover::default();
        s.station_vue(1, Some([0.0, 0.0, 0.0]));
        s.station_vue(1, Some([1.0, 0.0, 0.0]));
        s.station_vue(2, Some([100.0, 0.0, 0.0]));
        assert_eq!((s.changements_base, s.changements_arp), (1, 1));
        for i in 0..100 {
            s.station_vue(i, None);
            s.trame(i);
        }
        assert_eq!(s.stations.len(), MAX_STATIONS);
        assert_eq!(s.trames.len(), 32);
        s.erreur("x");
        s.erreur("x");
        assert_eq!(s.erreurs, vec![("x", 2)]);
    }
}
