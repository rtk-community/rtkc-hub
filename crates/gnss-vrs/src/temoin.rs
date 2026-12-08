//! Station témoin : une base réelle, tenue hors du calcul du réseau, reçoit en continu la
//! station virtuelle comme un rover, et vérifie sa propre position.
//!
//! Sa position est connue (celle qu'elle diffuse, 1005 ou 1006) et ses mesures ne servent pas
//! au cœur : elle est le seul contrôle indépendant de ce que le service envoie. Le service lui
//! synthétise la station virtuelle à sa position, comme à un rover, en passe les trames RTCM
//! (1005/1006, 1033, MSM7) par le même décodeur qu'un rover, et calcule la ligne de base
//! station virtuelle → témoin avec le même moteur et les mêmes réglages que le rover du banc.
//!
//! [`Garde`] juge les époques fixées, sur deux critères :
//! - **fixations fausses** : [`ReglagesTemoin::depassements`] époques au-delà des seuils de la
//!   fausse fixation (5 cm en plan, 10 cm en hauteur) parmi les [`ReglagesTemoin::fenetre`]
//!   dernières ;
//! - **biais** : la moyenne des [`ReglagesTemoin::biais_n`] dernières époques fixées s'écarte
//!   de plus de [`ReglagesTemoin::biais_plan_m`] en plan ou de [`ReglagesTemoin::biais_haut_m`]
//!   en hauteur. C'est l'erreur d'une base qui a bougé de quelques centimètres : chaque époque
//!   reste sous le seuil de la fausse fixation, le cœur ne la voit pas (ses triangles ferment),
//!   et tous les rovers de la zone sont décalés d'autant.
//!
//! L'un ou l'autre retire la zone (le triangle du maillage qui contient le témoin) du service
//! et lève une alerte. Elle revient quand le témoin a de nouveau fixé juste, sans biais, assez
//! longtemps. Une époque flottante ne juge rien : un rover voit lui-même qu'il n'est pas fixé.
//!
//! Le témoin continue de recevoir la station virtuelle pendant le retrait : c'est ce qui permet
//! de rendre la zone.
//!
//! **Remise à zéro ciblée.** Le filtre du témoin, comme celui d'un rover, garde un retard
//! troposphérique qui ne bouge que lentement (marche aléatoire de `q_ztd`). Une station virtuelle
//! fausse pendant une heure s'y range en partie, et il l'y garde des heures après que la station
//! virtuelle est redevenue juste : le témoin voit alors un biais qui n'existe plus. Le filtre du
//! témoin repart donc de zéro au retrait de sa zone, puis, tant qu'elle reste retirée, au plus
//! toutes les [`ReglagesTemoin::relance_s`] secondes s'il a encore vu une époque fausse ou un
//! biais depuis la dernière fois. Le témoin qui rend la zone juge ainsi une station virtuelle
//! qu'il n'a reçue que juste.

use std::collections::{BTreeMap, VecDeque};

use gnss_codec::frame::Framer;
use gnss_codec::station::{decode_1005, decode_1033, ReceiverInfo};
use gnss_engine::baseline::{l2w_unreliable, Baseline, BaselineConfig};
use gnss_engine::eph::NavStore;
use gnss_engine::models::{azimuth_elevation, norm, sub, AntennaModel, Geodetic, V3};
use gnss_engine::obs::EpochObs;
use gnss_engine::products::Antex;
use gnss_engine::sat::C;
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;

/// Seuils et durées du jugement.
#[derive(Debug, Clone, Copy)]
pub struct ReglagesTemoin {
    /// Écart en plan (m) au-delà duquel une époque fixée est fausse.
    pub seuil_plan_m: f64,
    /// Écart en hauteur (m), en valeur absolue.
    pub seuil_haut_m: f64,
    /// Nombre d'époques fixées regardées pour les fixations fausses.
    pub fenetre: usize,
    /// Époques fausses, parmi la fenêtre, qui retirent la zone.
    pub depassements: usize,
    /// Nombre d'époques fixées moyennées pour le biais.
    pub biais_n: usize,
    /// Biais en plan (m) qui retire la zone : norme de l'écart moyen (est, nord).
    pub biais_plan_m: f64,
    /// Biais en hauteur (m), en valeur absolue.
    pub biais_haut_m: f64,
    /// Durée (s) sans époque fausse ni biais avant de rendre une zone retirée.
    pub retour_s: f64,
    /// Époques fixées justes, d'affilée, avant de rendre une zone retirée.
    pub justes_retour: usize,
    /// Zone retirée : délai minimal (s) entre deux remises à zéro du filtre du témoin.
    pub relance_s: f64,
    /// Biais jugé sur la mesure sans filtre (biais connu du site, [`crate::biais_site`]) :
    /// nombre de mesures moyennées. Plus bruitée époque par époque que le filtre, elle se
    /// moyenne plus longtemps.
    pub biais_sans_filtre_n: usize,
}

impl Default for ReglagesTemoin {
    /// Fixations fausses : seuils du banc (5 cm, 10 cm), trois sur les dix dernières fixées
    /// (une époque isolée ne suffit pas). Biais : moyenne des 20 dernières fixées (10 minutes à
    /// 30 s), 3 cm en plan, 5 cm en hauteur. Retour après 30 minutes sans époque fausse ni
    /// biais, et vingt époques justes d'affilée. Pendant un retrait, le filtre du témoin repart
    /// de zéro au plus tous les quarts d'heure. Sur la mesure sans filtre, le biais est la
    /// moyenne de 60 mesures (30 minutes).
    fn default() -> Self {
        ReglagesTemoin {
            seuil_plan_m: crate::preuve::SEUIL_PLAN_M,
            seuil_haut_m: crate::preuve::SEUIL_HAUT_M,
            fenetre: 10,
            depassements: 3,
            biais_n: 20,
            biais_plan_m: 0.03,
            biais_haut_m: 0.05,
            retour_s: 1800.0,
            justes_retour: 20,
            relance_s: 900.0,
            biais_sans_filtre_n: 60,
        }
    }
}

/// Ce que le témoin a calculé à une époque.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Constat {
    pub t: Epoch,
    pub fixe: bool,
    /// Écart à la position connue : est, nord, haut (m).
    pub est_m: f64,
    pub nord_m: f64,
    pub haut_m: f64,
}

impl Constat {
    /// Écart en plan (m).
    pub fn plan_m(&self) -> f64 {
        self.est_m.hypot(self.nord_m)
    }

    /// Époque fixée au-delà des seuils de la fausse fixation.
    pub fn fausse(&self, r: &ReglagesTemoin) -> bool {
        self.fixe && (self.plan_m() > r.seuil_plan_m || self.haut_m.abs() > r.seuil_haut_m)
    }
}

/// Changement d'état d'une zone.
#[derive(Debug, Clone, PartialEq)]
pub enum Evenement {
    Retrait {
        t: Epoch,
        zone: usize,
        raison: String,
    },
    Retour {
        t: Epoch,
        zone: usize,
    },
}

#[derive(Default)]
struct Suivi {
    /// Dernières époques fixées : vrai si fausse.
    recentes: VecDeque<bool>,
    /// Dernières époques fixées : écart (est, nord, haut).
    ecarts: VecDeque<[f64; 3]>,
    /// Dernières mesures sans filtre, biais connu du site retiré.
    sans_filtre: VecDeque<[f64; 3]>,
    retiree_depuis: Option<Epoch>,
    /// Dernière époque fausse, ou dernière où le biais dépassait.
    dernier_ecart: Option<Epoch>,
    justes_daffilee: usize,
    /// Dernière remise à zéro du filtre du témoin demandée pour cette zone.
    relance: Option<Epoch>,
    /// Remise à zéro demandée, pas encore prise par l'appelant.
    a_relancer: bool,
}

impl Suivi {
    /// Écart moyen (plan, haut) des époques gardées, si elles sont `n`.
    fn biais(&self, n: usize) -> Option<(f64, f64)> {
        moyenne(&self.ecarts, n)
    }

    fn vider(&mut self) {
        self.recentes.clear();
        self.ecarts.clear();
        self.sans_filtre.clear();
    }
}

/// Écart moyen (plan, haut) des `n` derniers, s'ils y sont tous.
fn moyenne(v: &VecDeque<[f64; 3]>, n: usize) -> Option<(f64, f64)> {
    if n == 0 || v.len() < n {
        return None;
    }
    let m = |i: usize| v.iter().map(|e| e[i]).sum::<f64>() / n as f64;
    Some((m(0).hypot(m(1)), m(2)))
}

/// L'état des zones surveillées.
pub struct Garde {
    reglages: ReglagesTemoin,
    zones: BTreeMap<usize, Suivi>,
}

impl Garde {
    pub fn new(reglages: ReglagesTemoin) -> Self {
        Garde {
            reglages,
            zones: BTreeMap::new(),
        }
    }

    pub fn reglages(&self) -> &ReglagesTemoin {
        &self.reglages
    }

    /// La zone est retirée du service.
    pub fn retiree(&self, zone: usize) -> bool {
        self.zones
            .get(&zone)
            .is_some_and(|s| s.retiree_depuis.is_some())
    }

    /// Le filtre du témoin doit repartir de zéro (une fois par demande). Voir le module.
    pub fn prendre_relance(&mut self, zone: usize) -> bool {
        match self.zones.get_mut(&zone) {
            Some(s) if s.a_relancer => {
                s.a_relancer = false;
                true
            }
            _ => false,
        }
    }

    /// Juge une époque du témoin de la zone. Rend le changement d'état, s'il y en a un.
    pub fn noter(&mut self, zone: usize, c: &Constat) -> Option<Evenement> {
        self.juger(zone, c, None)
    }

    /// Comme [`Garde::noter`], mais le biais se juge sur la mesure sans filtre du témoin,
    /// biais connu du site retiré (`mesure` : est, nord, haut ; `None` si elle manque à cette
    /// époque), moyennée sur [`ReglagesTemoin::biais_sans_filtre_n`] mesures. Les fixations
    /// fausses se jugent toujours sur le filtre : ce sont celles d'un rover.
    pub fn noter_sans_filtre(
        &mut self,
        zone: usize,
        c: &Constat,
        mesure: Option<[f64; 3]>,
    ) -> Option<Evenement> {
        self.juger(zone, c, Some(mesure))
    }

    fn juger(
        &mut self,
        zone: usize,
        c: &Constat,
        sans_filtre: Option<Option<[f64; 3]>>,
    ) -> Option<Evenement> {
        if !c.fixe {
            return None;
        }
        let r = self.reglages;
        let s = self.zones.entry(zone).or_default();
        let fausse = c.fausse(&r);
        s.recentes.push_back(fausse);
        while s.recentes.len() > r.fenetre.max(1) {
            s.recentes.pop_front();
        }
        s.ecarts.push_back([c.est_m, c.nord_m, c.haut_m]);
        while s.ecarts.len() > r.biais_n.max(1) {
            s.ecarts.pop_front();
        }
        let (n_biais, mesure_biais) = match sans_filtre {
            None => (r.biais_n, None),
            Some(m) => {
                if let Some(m) = m {
                    s.sans_filtre.push_back(m);
                }
                while s.sans_filtre.len() > r.biais_sans_filtre_n.max(1) {
                    s.sans_filtre.pop_front();
                }
                (
                    r.biais_sans_filtre_n,
                    Some(moyenne(&s.sans_filtre, r.biais_sans_filtre_n)),
                )
            }
        };
        let biais = mesure_biais
            .unwrap_or_else(|| s.biais(r.biais_n))
            .filter(|(p, h)| *p > r.biais_plan_m || h.abs() > r.biais_haut_m);
        let source = if sans_filtre.is_some() {
            " (mesure sans filtre, biais connu du site retiré)"
        } else {
            ""
        };
        if fausse || biais.is_some() {
            s.dernier_ecart = Some(c.t);
            s.justes_daffilee = 0;
        } else {
            s.justes_daffilee += 1;
        }
        if s.retiree_depuis.is_some() {
            let echue = s.relance.is_none_or(|d| c.t.diff(d) >= r.relance_s);
            if (fausse || biais.is_some()) && echue {
                s.relance = Some(c.t);
                s.a_relancer = true;
                s.vider();
            }
            let calme = s.dernier_ecart.is_none_or(|d| c.t.diff(d) >= r.retour_s);
            if calme && s.justes_daffilee >= r.justes_retour {
                s.retiree_depuis = None;
                s.vider();
                return Some(Evenement::Retour { t: c.t, zone });
            }
            return None;
        }
        let n = s.recentes.iter().filter(|x| **x).count();
        let raison = if fausse && n >= r.depassements.max(1) {
            format!(
                "{n} époques fixées fausses sur les {} dernières (seuils {:.0} cm en plan, {:.0} cm en hauteur) ; dernière : {:.1} cm en plan, {:+.1} cm en hauteur",
                r.fenetre,
                r.seuil_plan_m * 100.0,
                r.seuil_haut_m * 100.0,
                c.plan_m() * 100.0,
                c.haut_m * 100.0
            )
        } else if let Some((p, h)) = biais {
            format!(
                "biais sur les {} dernières époques fixées{source} : {:.1} cm en plan, {:+.1} cm en hauteur (seuils {:.0} cm et {:.0} cm)",
                n_biais,
                p * 100.0,
                h * 100.0,
                r.biais_plan_m * 100.0,
                r.biais_haut_m * 100.0
            )
        } else {
            return None;
        };
        s.retiree_depuis = Some(c.t);
        s.relance = Some(c.t);
        s.a_relancer = true;
        s.vider();
        Some(Evenement::Retrait {
            t: c.t,
            zone,
            raison,
        })
    }
}

/// La station virtuelle telle que le témoin l'a reçue, pour une époque.
struct Recue {
    obs: EpochObs,
    position: V3,
    /// Le 1005/1006 annonce une station calculée : un point sans antenne.
    calculee: bool,
    materiel: Option<ReceiverInfo>,
    zone: Option<usize>,
}

/// Une station témoin : sa base, hors du réseau, et la ligne de base qu'elle calcule.
pub struct Temoin {
    pub nom: String,
    /// Position connue (ARP diffusé par la base, 1005/1006).
    pub arp: Option<V3>,
    /// Matériel diffusé par la base (1033).
    pub materiel: Option<ReceiverInfo>,
    mesures: BTreeMap<i64, EpochObs>,
    recues: BTreeMap<i64, Recue>,
    ligne: Option<Baseline>,
    reference: Option<V3>,
    decodeur: Feeder,
}

/// Garde au plus ce nombre de secondes de mesures et de stations virtuelles en attente.
const ATTENTE_MAX_S: i64 = 600;

impl Temoin {
    pub fn new(nom: &str) -> Self {
        Temoin {
            nom: nom.to_string(),
            arp: None,
            materiel: None,
            mesures: BTreeMap::new(),
            recues: BTreeMap::new(),
            ligne: None,
            reference: None,
            decodeur: Feeder::new(),
        }
    }

    /// Remise à zéro ciblée : la prochaine époque repart d'un filtre neuf (entiers, retard
    /// troposphérique, position). Les mesures et stations virtuelles en attente sont gardées.
    pub fn relancer(&mut self) {
        self.ligne = None;
        self.reference = None;
    }

    /// Le filtre du témoin est en place (il a déjà calculé une époque depuis sa création ou sa
    /// dernière remise à zéro).
    pub fn filtre_en_place(&self) -> bool {
        self.ligne.is_some()
    }

    /// La mesure du témoin à l'époque `t`, si elle est arrivée.
    pub fn mesure_a(&self, t: Epoch) -> Option<&EpochObs> {
        self.mesures.get(&cle(t))
    }

    /// Les mesures du témoin en attente (au plus dix minutes).
    pub fn mesures_en_attente(&self) -> impl Iterator<Item = &EpochObs> {
        self.mesures.values()
    }

    /// Une époque mesurée par la base témoin.
    pub fn mesure(&mut self, obs: EpochObs) {
        self.mesures.insert(cle(obs.t), obs);
        Self::purger(&mut self.mesures);
    }

    /// La station virtuelle servie à la position du témoin à l'époque `t` (ses trames, telles
    /// qu'un rover les reçoit), et le triangle dont elle vient.
    pub fn virtuelle(&mut self, t: Epoch, rtcm: &[u8], zone: Option<usize>) {
        let mut position = None;
        let mut calculee = false;
        let mut materiel = None;
        let mut trames = Framer::default();
        trames.push(rtcm);
        while let Some(trame) = trames.next_frame() {
            match trame.msg_type() {
                1005 | 1006 => {
                    if let Some(p) = decode_1005(trame.payload()) {
                        position = Some([p.x, p.y, p.z]);
                        calculee = p.non_physical;
                    }
                }
                1033 => materiel = decode_1033(trame.payload()),
                _ => {}
            }
        }
        self.decodeur.reset_framing();
        let obs = self.decodeur.push(rtcm, t).into_iter().last();
        if let (Some(obs), Some(position)) = (obs, position) {
            self.recues.insert(
                cle(t),
                Recue {
                    obs,
                    position,
                    calculee,
                    materiel,
                    zone,
                },
            );
            Self::purger(&mut self.recues);
        }
    }

    /// Calcule les époques où le témoin a ses mesures et la station virtuelle. Rend, pour
    /// chacune, la zone et le constat.
    pub fn calculer(&mut self, nav: &NavStore, atx: &Antex) -> Vec<(Option<usize>, Constat)> {
        let Some(arp) = self.arp else {
            return Vec::new();
        };
        let pretes: Vec<i64> = self
            .recues
            .keys()
            .filter(|k| self.mesures.contains_key(k))
            .copied()
            .collect();
        let mut constats = Vec::new();
        for k in pretes {
            let (Some(recue), Some(obs)) = (self.recues.remove(&k), self.mesures.remove(&k)) else {
                continue;
            };
            let deplacee = self
                .reference
                .is_none_or(|r| norm(&sub(&r, &recue.position)) > 0.01);
            if deplacee {
                self.ligne = Some(Baseline::new(
                    reglage_ligne(
                        recue.materiel.as_ref(),
                        recue.calculee,
                        self.materiel.as_ref(),
                        atx,
                    ),
                    recue.position,
                ));
                self.reference = Some(recue.position);
            }
            let Some(ligne) = self.ligne.as_mut() else {
                continue;
            };
            if let Ok(sol) = ligne.process_pair(&recue.obs, &obs, nav) {
                let enu = Geodetic::from_ecef(&arp).to_enu(&sub(&sol.pos, &arp));
                constats.push((
                    recue.zone,
                    Constat {
                        t: obs.t,
                        fixe: sol.fixed,
                        est_m: enu[0],
                        nord_m: enu[1],
                        haut_m: enu[2],
                    },
                ));
            }
        }
        // Les mesures plus anciennes que la dernière station virtuelle reçue n'en auront plus.
        if let Some(&dernier) = self.recues.keys().next_back() {
            self.mesures.retain(|k, _| *k > dernier - 60);
        }
        constats
    }

    fn purger<T>(m: &mut BTreeMap<i64, T>) {
        if let Some(&dernier) = m.keys().next_back() {
            m.retain(|k, _| *k > dernier - ATTENTE_MAX_S);
        }
    }
}

/// Réglages de la ligne de base du témoin : ceux du rover du banc (`repetition mobile`). Une
/// référence `calculee` (station virtuelle) est un point sans antenne : seule l'antenne du témoin
/// est calibrée. Avant le 20/11, aucune ne l'était : juste seulement si le témoin et la base
/// d'ancrage avaient la même antenne.
fn reglage_ligne(
    reference: Option<&ReceiverInfo>,
    calculee: bool,
    temoin: Option<&ReceiverInfo>,
    atx: &Antex,
) -> BaselineConfig {
    let mut cfg = BaselineConfig::default();
    let antenne = |m: Option<&ReceiverInfo>| -> Option<AntennaModel> {
        m.and_then(|m| atx.receiver_or_no_radome(&m.antenna, &m.antenna_serial))
            .map(|(a, _)| a.clone())
    };
    let (a_ref, a_temoin) = (antenne(reference), antenne(temoin));
    if calculee {
        cfg.ppp.rcv_antenna = a_temoin;
    } else if a_ref.is_some() && a_temoin.is_some() {
        cfg.ref_antenna = a_ref;
        cfg.ppp.rcv_antenna = a_temoin;
    }
    cfg.avoid_gps_l2w_a = reference.is_some_and(|m| l2w_unreliable(&m.receiver));
    cfg.avoid_gps_l2w_b = temoin.is_some_and(|m| l2w_unreliable(&m.receiver));
    if let Some(ar) = cfg.ppp.ar.as_mut() {
        ar.min_arc_step_s = 30.0;
    }
    cfg.ppp.noise_correlation_s = crate::preuve::CORRELATION_MESURES_S;
    cfg
}

fn cle(t: Epoch) -> i64 {
    t.sec + t.frac.round() as i64
}

/// Essai seulement : l'antenne d'une base monte de `haut_m` sans que ses coordonnées déclarées
/// changent (une base qui a bougé). Chaque satellite se rapproche de `haut_m · sin(élévation)` :
/// code et phase raccourcis d'autant.
pub fn deplacer_antenne(e: &mut EpochObs, arp: &V3, haut_m: f64, nav: &NavStore) {
    deplacer_antenne_enu(e, arp, [0.0, 0.0, haut_m], nav);
}

/// Essai seulement : l'antenne d'une base se déplace de `d` (est, nord, haut ; m) sans que ses
/// coordonnées déclarées changent. Chaque satellite se rapproche de `u · d` (u : sa direction).
pub fn deplacer_antenne_enu(e: &mut EpochObs, arp: &V3, d_enu: V3, nav: &NavStore) {
    let g = Geodetic::from_ecef(arp);
    for s in &mut e.sats {
        let Some(eph) = nav.select(s.sat, e.t) else {
            continue;
        };
        let (az, el) = azimuth_elevation(&g, arp, &eph.state(e.t).pos);
        let d =
            d_enu[0] * el.cos() * az.sin() + d_enu[1] * el.cos() * az.cos() + d_enu[2] * el.sin();
        let frequences: Vec<Option<f64>> =
            s.signals.iter().map(|x| s.frequency(x.sig.band)).collect();
        for (x, f) in s.signals.iter_mut().zip(frequences) {
            if let Some(c) = x.code.as_mut() {
                *c -= d;
            }
            if let (Some(p), Some(f)) = (x.phase.as_mut(), f) {
                *p -= d * f / C;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Une station virtuelle (1005 « calculée ») est un point sans antenne : seule l'antenne du
    /// témoin est calibrée, même si un 1033 annonce une antenne. Une vraie base : les deux, s'ils
    /// sont connus tous les deux.
    #[test]
    fn la_station_virtuelle_est_jugee_sans_antenne() {
        let mut atx = Antex::default();
        for nom in ["TRM57971.00     NONE", "ASH701945E_M    NONE"] {
            atx.receivers.insert(
                (nom.to_string(), String::new()),
                AntennaModel {
                    name: nom.into(),
                    ..Default::default()
                },
            );
        }
        let info = |antenne: &str| ReceiverInfo {
            station_id: 1,
            antenna: antenne.into(),
            antenna_setup_id: 0,
            antenna_serial: String::new(),
            receiver: "TRIMBLE NETR9".into(),
            firmware: String::new(),
            receiver_serial: String::new(),
        };
        let ancre = info("ASH701945E_M    NONE");
        let temoin = info("TRM57971.00     NONE");
        let nom = |a: &Option<AntennaModel>| a.as_ref().map(|m| m.name.clone());
        let virtuelle = reglage_ligne(Some(&ancre), true, Some(&temoin), &atx);
        assert_eq!(nom(&virtuelle.ref_antenna), None);
        assert_eq!(
            nom(&virtuelle.ppp.rcv_antenna).as_deref(),
            Some("TRM57971.00     NONE")
        );
        let virtuelle_sans_1033 = reglage_ligne(None, true, Some(&temoin), &atx);
        assert_eq!(
            nom(&virtuelle_sans_1033.ppp.rcv_antenna).as_deref(),
            Some("TRM57971.00     NONE")
        );
        let base = reglage_ligne(Some(&ancre), false, Some(&temoin), &atx);
        assert_eq!(
            nom(&base.ref_antenna).as_deref(),
            Some("ASH701945E_M    NONE")
        );
        assert_eq!(
            nom(&reglage_ligne(None, false, Some(&temoin), &atx)
                .ppp
                .rcv_antenna),
            None
        );
    }

    fn constat(s: i64, fixe: bool, haut_m: f64) -> Constat {
        Constat {
            t: Epoch::new(s, 0.0),
            fixe,
            est_m: 0.01,
            nord_m: 0.0,
            haut_m,
        }
    }

    #[test]
    fn un_biais_de_six_centimetres_retire_la_zone_quatre_non() {
        let mut g = Garde::new(ReglagesTemoin::default());
        for i in 0..60 {
            assert_eq!(
                g.noter(4, &constat(i * 30, true, -0.04)),
                None,
                "époque {i}"
            );
        }
        let mut g = Garde::new(ReglagesTemoin::default());
        let mut retrait = None;
        for i in 0..60 {
            if let Some(e) = g.noter(4, &constat(i * 30, true, -0.06)) {
                retrait = Some((i, e));
                break;
            }
        }
        let Some((i, Evenement::Retrait { raison, .. })) = retrait else {
            panic!("pas de retrait : {retrait:?}");
        };
        // Dès que la moyenne porte sur 20 époques ; aucune n'est une fausse fixation.
        assert_eq!(i, 19);
        assert!(raison.starts_with("biais"), "{raison}");
        // Le biais en plan se lit sur l'écart moyen : du bruit autour de zéro ne s'additionne pas.
        let mut g = Garde::new(ReglagesTemoin::default());
        for i in 0..60 {
            let e = if i % 2 == 0 { 0.03 } else { -0.03 };
            let c = Constat {
                t: Epoch::new(i * 30, 0.0),
                fixe: true,
                est_m: e,
                nord_m: -e,
                haut_m: 0.0,
            };
            assert_eq!(g.noter(5, &c), None, "époque {i}");
        }
    }

    #[test]
    fn une_epoque_fausse_isolee_ne_retire_rien() {
        let mut g = Garde::new(ReglagesTemoin::default());
        for i in 0..40 {
            let haut = if i % 15 == 7 { 0.30 } else { 0.01 };
            assert_eq!(g.noter(3, &constat(i * 30, true, haut)), None, "époque {i}");
        }
        assert!(!g.retiree(3));
    }

    #[test]
    fn trois_fausses_sur_dix_retirent_la_zone_puis_elle_revient() {
        let r = ReglagesTemoin::default();
        let mut g = Garde::new(r);
        let mut s = 0;
        for _ in 0..10 {
            assert_eq!(g.noter(2, &constat(s, true, 0.01)), None);
            s += 30;
        }
        assert_eq!(g.noter(2, &constat(s, true, 0.15)), None);
        s += 30;
        assert_eq!(g.noter(2, &constat(s, true, 0.02)), None);
        s += 30;
        assert_eq!(g.noter(2, &constat(s, true, -0.12)), None);
        s += 30;
        let retrait = g.noter(2, &constat(s, true, 0.20));
        assert!(
            matches!(retrait, Some(Evenement::Retrait { zone: 2, .. })),
            "{retrait:?}"
        );
        assert!(g.retiree(2));
        // Une autre zone n'est pas touchée.
        assert!(!g.retiree(1));
        let derniere_fausse = s;
        // Flottantes : ne jugent rien, ne rendent rien.
        for _ in 0..100 {
            s += 30;
            assert_eq!(g.noter(2, &constat(s, false, 0.5)), None);
        }
        // Justes, mais pas encore 30 minutes après la dernière fausse : toujours retirée.
        s = derniere_fausse;
        let mut retour = None;
        for _ in 0..200 {
            s += 30;
            if let Some(e) = g.noter(2, &constat(s, true, 0.01)) {
                retour = Some((s, e));
                break;
            }
        }
        let Some((quand, e)) = retour else {
            panic!("la zone n'est jamais revenue");
        };
        assert_eq!(
            e,
            Evenement::Retour {
                t: Epoch::new(quand, 0.0),
                zone: 2
            }
        );
        assert_eq!(quand - derniere_fausse, 1800);
        assert!(!g.retiree(2));
    }

    #[test]
    fn une_fausse_pendant_le_retrait_repousse_le_retour() {
        let r = ReglagesTemoin {
            depassements: 1,
            ..ReglagesTemoin::default()
        };
        let mut g = Garde::new(r);
        assert!(matches!(
            g.noter(0, &constat(0, true, 0.2)),
            Some(Evenement::Retrait { .. })
        ));
        // 25 justes, une fausse à 1 000 s, puis des justes : retour 1 800 s après la fausse.
        let mut retour = None;
        for i in 1..200 {
            let s = i * 40;
            let haut = if s == 1000 { 0.2 } else { 0.01 };
            if let Some(Evenement::Retour { t, .. }) = g.noter(0, &constat(s, true, haut)) {
                retour = Some(t.sec);
                break;
            }
        }
        assert_eq!(retour, Some(2800));
    }

    #[test]
    fn le_filtre_du_temoin_repart_au_retrait_puis_au_plus_tous_les_quarts_d_heure() {
        let r = ReglagesTemoin {
            depassements: 1,
            ..ReglagesTemoin::default()
        };
        let mut g = Garde::new(r);
        // Rien à relancer tant que la zone est servie.
        assert_eq!(g.noter(1, &constat(0, true, 0.01)), None);
        assert!(!g.prendre_relance(1));
        // Retrait : une remise à zéro, prise une seule fois.
        assert!(matches!(
            g.noter(1, &constat(30, true, 0.2)),
            Some(Evenement::Retrait { .. })
        ));
        assert!(g.prendre_relance(1));
        assert!(!g.prendre_relance(1));
        // Fausses pendant le retrait : pas de nouvelle remise à zéro avant 900 s.
        for s in [60, 300, 900] {
            assert_eq!(g.noter(1, &constat(s, true, 0.2)), None);
            assert!(!g.prendre_relance(1), "{s} s");
        }
        assert_eq!(g.noter(1, &constat(930, true, 0.2)), None);
        assert!(g.prendre_relance(1));
        // Justes ensuite : plus de remise à zéro, et la zone revient 1 800 s après la dernière fausse.
        let mut retour = None;
        for i in 1..200 {
            let s = 930 + i * 30;
            if let Some(e) = g.noter(1, &constat(s, true, 0.01)) {
                retour = Some((s, e));
                break;
            }
            assert!(!g.prendre_relance(1), "{s} s");
        }
        assert!(
            matches!(retour, Some((2730, Evenement::Retour { zone: 1, .. }))),
            "{retour:?}"
        );
        // Une zone jamais retirée n'a rien à relancer.
        assert!(!g.prendre_relance(7));
    }

    #[test]
    fn un_biais_pendant_le_retrait_relance_aussi_le_filtre() {
        let mut g = Garde::new(ReglagesTemoin::default());
        let mut s = 0;
        while !matches!(
            g.noter(2, &constat(s, true, -0.06)),
            Some(Evenement::Retrait { .. })
        ) {
            s += 30;
            assert!(s < 3000, "pas de retrait");
        }
        assert!(g.prendre_relance(2));
        // Le biais reste : il faut de nouveau 20 époques pour le lire, puis 900 s depuis la
        // dernière remise à zéro.
        let retrait = s;
        let mut relance = None;
        for i in 1..100 {
            let t = retrait + i * 30;
            assert_eq!(g.noter(2, &constat(t, true, -0.06)), None);
            if g.prendre_relance(2) {
                relance = Some(t - retrait);
                break;
            }
        }
        assert_eq!(relance, Some(900));
    }

    #[test]
    fn relancer_le_temoin_repart_d_un_filtre_neuf() {
        let mut t = Temoin::new("SET1");
        assert!(!t.filtre_en_place());
        t.ligne = Some(Baseline::new(
            BaselineConfig::default(),
            [4.6e6, 3.0e5, 4.4e6],
        ));
        t.reference = Some([4.6e6, 3.0e5, 4.4e6]);
        assert!(t.filtre_en_place());
        t.relancer();
        assert!(!t.filtre_en_place());
        assert_eq!(t.reference, None);
    }

    #[test]
    fn le_biais_sans_filtre_se_juge_sur_trente_minutes_et_les_fausses_sur_le_filtre() {
        // Le filtre voit −6 cm (il retirerait la zone en 20 époques) ; la mesure sans filtre,
        // biais du site retiré, voit −1 cm : rien n'est retiré.
        let mut g = Garde::new(ReglagesTemoin::default());
        for i in 0..120 {
            let e = g.noter_sans_filtre(3, &constat(i * 30, true, -0.06), Some([0.0, 0.0, -0.01]));
            assert_eq!(e, None, "époque {i}");
        }
        // La mesure sans filtre voit −6 cm : retrait dès 60 mesures, raison explicite.
        let mut g = Garde::new(ReglagesTemoin::default());
        let mut retrait = None;
        for i in 0..120 {
            if let Some(e) =
                g.noter_sans_filtre(3, &constat(i * 30, true, 0.0), Some([0.0, 0.0, -0.06]))
            {
                retrait = Some((i, e));
                break;
            }
        }
        let Some((i, Evenement::Retrait { raison, .. })) = retrait else {
            panic!("pas de retrait : {retrait:?}");
        };
        assert_eq!(i, 59);
        assert!(raison.contains("sans filtre"), "{raison}");
        // Une mesure manquante ne compte pas ; les fixations fausses du filtre retirent toujours.
        let mut g = Garde::new(ReglagesTemoin::default());
        let mut evenement = None;
        for i in 0..10 {
            evenement = evenement.or(g.noter_sans_filtre(3, &constat(i * 30, true, 0.3), None));
        }
        assert!(
            matches!(&evenement, Some(Evenement::Retrait { raison, .. }) if raison.contains("fausses")),
            "{evenement:?}"
        );
    }

    #[test]
    fn un_deplacement_a_plat_raccourcit_selon_l_azimut() {
        let Some(ex) = crate::service::reseau_triangle() else {
            panic!("réseau d'exemple indisponible");
        };
        let m = &ex.memoire;
        let Some(avant) = m.bases[0].clone() else {
            panic!("pas de mesure à la base 0");
        };
        let arp = m.core.stations[0].marker;
        // 10 cm vers l'est : un satellite à l'est se rapproche, un à l'ouest s'éloigne.
        let mut apres = avant.clone();
        deplacer_antenne_enu(&mut apres, &arp, [0.10, 0.0, 0.0], &m.nav);
        let g = Geodetic::from_ecef(&arp);
        let mut vus = 0;
        for (a, b) in avant.sats.iter().zip(&apres.sats) {
            let (Some(ca), Some(cb)) = (
                a.signals.first().and_then(|x| x.code),
                b.signals.first().and_then(|x| x.code),
            ) else {
                continue;
            };
            let Some(eph) = m.nav.select(a.sat, avant.t) else {
                continue;
            };
            let (az, el) = azimuth_elevation(&g, &arp, &eph.state(avant.t).pos);
            assert!(
                (ca - cb - 0.10 * el.cos() * az.sin()).abs() < 1e-6,
                "{}",
                a.sat
            );
            vus += 1;
        }
        assert!(vus > 3);
        // En hauteur, c'est la montée d'antenne d'avant.
        let mut haut = avant.clone();
        deplacer_antenne_enu(&mut haut, &arp, [0.0, 0.0, 0.5], &m.nav);
        let mut aussi = avant.clone();
        deplacer_antenne(&mut aussi, &arp, 0.5, &m.nav);
        assert_eq!(haut, aussi);
    }

    #[test]
    fn une_antenne_qui_monte_raccourcit_code_et_phase() {
        let Some(ex) = crate::service::reseau_triangle() else {
            panic!("réseau d'exemple indisponible");
        };
        let m = &ex.memoire;
        let Some(avant) = m.bases[0].clone() else {
            panic!("pas de mesure à la base 0");
        };
        let arp = m.core.stations[0].marker;
        let mut apres = avant.clone();
        deplacer_antenne(&mut apres, &arp, 0.5, &m.nav);
        let g = Geodetic::from_ecef(&arp);
        let mut vus = 0;
        for (a, b) in avant.sats.iter().zip(&apres.sats) {
            let Some(eph) = m.nav.select(a.sat, avant.t) else {
                continue;
            };
            let (_, el) = azimuth_elevation(&g, &arp, &eph.state(avant.t).pos);
            let attendu = 0.5 * el.sin();
            assert!(attendu > 0.0 && attendu <= 0.5);
            for (x, y) in a.signals.iter().zip(&b.signals) {
                if let (Some(c0), Some(c1)) = (x.code, y.code) {
                    assert!((c0 - c1 - attendu).abs() < 1e-6, "{} code", a.sat);
                }
                if let (Some(p0), Some(p1), Some(f)) = (x.phase, y.phase, a.frequency(x.sig.band)) {
                    assert!(
                        ((p0 - p1) * C / f - attendu).abs() < 1e-6,
                        "{} phase",
                        a.sat
                    );
                }
            }
            vus += 1;
        }
        assert!(vus >= 4, "{vus} satellites seulement");
        // Sans éphéméride, rien ne bouge.
        let mut sans = avant.clone();
        deplacer_antenne(&mut sans, &arp, 0.5, &NavStore::default());
        assert_eq!(sans, avant);
    }
}
