//! Le service par tuiles : un flux par tuile occupée, partagé par tous les rovers de la tuile.
//!
//! À chaque époque du réseau :
//! 1. chaque tuile qui a au moins un abonné est **admise** ou non (voir [`Refus`]) ; admise,
//!    sa station virtuelle est fabriquée **une fois**, au centre de la tuile, par la synthèse du
//!    mode VRS ([`crate::juger`]) ;
//! 2. ses trames RTCM (convention ci-dessous) sont écrites une fois et remises à chaque abonné
//!    par un pointeur partagé (`Arc`) : cent rovers dans une tuile coûtent une synthèse ;
//! 3. un rover dont la tuile est refusée, ou dont la propre position est hors du réseau ou dans
//!    une zone retirée, est **renvoyé vers la base la plus proche**, avec la règle du refus,
//!    comme le fait le mode VRS (le caster sert alors cette base).
//!
//! **Convention de sortie** (consigne Centipède, `docs/antenne/1033-et-calibration.md` § 1.3 sur
//! la branche `travail/antenne-1033`) : la station virtuelle est un point sans antenne, ses
//! mesures sont celles d'un centre de phase confondu avec le point annoncé, pour toutes les
//! fréquences. Elle est donc décrite comme une base `ADVNULLANTENNA` : 1005 et 1006 avec la même
//! position et une hauteur nulle, 1033 et 1008 avec le même nom sur 20 caractères
//! (`ADVNULLANTENNA  NONE`), puis les MSM7. Les messages de station partent toutes les
//! [`Reglages::periode_station_s`] secondes, et tout de suite à un rover qui arrive.
//!
//! Le mode VRS ([`crate::service`], [`crate::repetition`]) n'est pas touché : ce module
//! n'utilise que ses fonctions publiques.

use std::collections::{BTreeMap, BTreeSet};
use std::sync::Arc;

use gnss_codec::bits::BitWriter;
use gnss_codec::station::{encode_1005, encode_1033, ReceiverInfo, StationPosition};
use gnss_codec::try_encode_frame;
use gnss_engine::bases::SurveillanceBases;
use gnss_engine::eph::NavStore;
use gnss_engine::models::{norm, sub, Geodetic, V3};
use gnss_engine::netrtk::{NetCore, NetEpoch};
use gnss_engine::obs::{EpochObs, Msm7Encoder};
use gnss_engine::sat::Sat;
use gnss_engine::time::Epoch;

use super::pavage::{Affectation, Pavage, Tuile};
use crate::geometrie::{dans_le_triangle, poids_barycentriques, Plan};
use crate::temoin;
use crate::{juger, Decision, Demande, Methode, Motif};

/// Nom d'antenne des 1033 et 1008, forme IGS sur 20 caractères (type sur 16, radôme).
pub const ANTENNE_NULLE: &str = "ADVNULLANTENNA  NONE";
/// Type de récepteur annoncé dans le 1033 : une station calculée, pas un matériel.
pub const RECEPTEUR: &str = "RTKC VBS TUILES";

/// Pourquoi une tuile, ou un rover, n'est pas servi. Les règles sont celles du mode VRS
/// (en-tête `X-VBS-Rule` de la réponse 404 au caster).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum Refus {
    /// Le centre de la tuile, ou le rover, n'est dans aucun triangle du maillage.
    Hors,
    /// Le triangle a une fermeture non nulle à cette époque.
    Ouvert,
    /// Moins de trois bases fixées autour : trop peu de satellites corrigés ou fermés.
    Peu,
    /// Une base du triangle est mise de côté par la surveillance des bases.
    Base,
    /// La zone est retirée par la station témoin.
    Temoin,
    /// Le champ d'erreurs est trop pentu pour la distance du rover au centre de la tuile.
    Pente,
}

impl Refus {
    pub fn regle(self) -> &'static str {
        match self {
            Refus::Hors => "HORS",
            Refus::Ouvert => "OUVERT",
            Refus::Peu => "PEU",
            Refus::Base => "BASE",
            Refus::Temoin => "TEMOIN",
            Refus::Pente => "PENTE",
        }
    }

    fn de(m: Motif) -> Self {
        match m {
            Motif::HorsDuReseau => Refus::Hors,
            Motif::TriangleOuvert => Refus::Ouvert,
            Motif::TropPeuDeSatellites => Refus::Peu,
        }
    }
}

/// Ce qui retire une zone du service, en plus du cœur : la surveillance des bases déplacées et
/// la station témoin. Chacune est facultative.
#[derive(Clone, Copy, Default)]
pub struct Gardes<'a> {
    pub bases: Option<&'a SurveillanceBases>,
    pub temoin: Option<&'a temoin::Garde>,
}

impl Gardes<'_> {
    /// Refus d'un triangle (zone), ou `None` s'il est sûr.
    pub fn zone(&self, core: &NetCore, triangle: Option<usize>) -> Option<Refus> {
        let t = triangle?;
        if let (Some(b), Some(tri)) = (self.bases, core.triangles.get(t)) {
            if b.zone_ecartee(&tri.stations) {
                return Some(Refus::Base);
            }
        }
        if self.temoin.is_some_and(|g| g.retiree(t)) {
            return Some(Refus::Temoin);
        }
        None
    }
}

/// Hauteur de la station virtuelle d'une tuile.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Hauteur {
    /// Hauteurs des trois bases du triangle qui contient le centre, interpolées au centre
    /// (hors du maillage : celle de la base la plus proche).
    Bases,
    /// La même hauteur pour toutes les tuiles (m au-dessus de l'ellipsoïde).
    Fixe(f64),
}

/// Réglages du service.
#[derive(Debug, Clone, Copy)]
pub struct Reglages {
    /// Marge de sortie avant de changer de tuile (m).
    pub marge_m: f64,
    /// Période des messages de station (1005, 1006, 1033, 1008), en secondes.
    pub periode_station_s: f64,
    pub methode: Methode,
    pub hauteur: Hauteur,
    /// Écart prévu maximal (m) entre la station virtuelle de la tuile et un rover : pente du
    /// champ pour le pire satellite (triangles du centre et du rover) × distance du rover au
    /// centre. Au-delà, le rover reçoit sa propre station virtuelle, à sa position (mode VRS) ;
    /// `None` : pas de contrôle, le flux de la tuile est servi à toute distance.
    pub ecart_max_m: Option<f64>,
    /// Retour au flux de la tuile : l'écart prévu doit rester sous la moitié du seuil pendant
    /// ce temps (s), pour ne pas faire repartir le rover à chaque variation du champ.
    pub retour_s: f64,
    /// Une station virtuelle personnelle est replacée à la position du rover quand il s'en est
    /// éloigné de plus de cette distance (m).
    pub suivi_perso_m: f64,
}

impl Default for Reglages {
    fn default() -> Self {
        Reglages {
            marge_m: 1_000.0,
            periode_station_s: 10.0,
            methode: Methode::Lineaire,
            hauteur: Hauteur::Bases,
            ecart_max_m: Some(ECART_MAX_M),
            retour_s: 600.0,
            suivi_perso_m: 5_000.0,
        }
    }
}

/// Écart prévu maximal par défaut (m) : au-delà de 2 cm pour le pire satellite, les fausses
/// fixations du rover d'évaluation montent nettement (banc du 19/11/2026, voir
/// `docs/vbs/vbs-rtkc.md` § 3.3) ; en deçà, elles restent celles du mode VRS.
pub const ECART_MAX_M: f64 = 0.02;
/// Identifiant RTCM des stations virtuelles personnelles : 0, que n'a aucune tuile (1 à 4095).
pub const ID_PERSONNELLE: u16 = 0;

/// Pentes du champ d'erreurs dans un triangle, satellite par satellite (m par m de distance,
/// première fréquence pour l'ionosphère) : ce que voit de plus un rover à une distance donnée
/// de la station virtuelle. C'est l'indice de perturbation du réseau (L. Wanninger, « Ionospheric
/// disturbance indices for RTK and network RTK positioning », ION GNSS 2004), calculé ici par
/// satellite sur le triangle qui contient le point.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Pentes {
    /// Plus grande pente ionosphérique (m/m) sur les satellites du triangle.
    pub iono: f64,
    /// Plus grande pente non dispersive (troposphère et orbite, m/m).
    pub nondisp: f64,
    /// Satellites comptés.
    pub n: usize,
    /// Pente totale (ionosphère et non dispersive) de chaque satellite (m/m).
    pub par_satellite: BTreeMap<Sat, f64>,
}

impl Pentes {
    /// Pentes de chaque satellite, de la plus forte à la plus faible.
    pub fn triees(&self) -> Vec<f64> {
        let mut v: Vec<f64> = self.par_satellite.values().copied().collect();
        v.sort_by(|a, b| b.total_cmp(a));
        v
    }

    /// Le pire des deux champs, satellite par satellite.
    pub fn pire(&self, autre: &Pentes) -> Pentes {
        let mut out = self.clone();
        out.iono = out.iono.max(autre.iono);
        out.nondisp = out.nondisp.max(autre.nondisp);
        out.n = out.n.min(autre.n);
        for (s, g) in &autre.par_satellite {
            let v = out.par_satellite.entry(*s).or_insert(*g);
            *v = v.max(*g);
        }
        out
    }

    /// Écart prévu (m) entre la station virtuelle et un rover à `d_m` mètres, dans la pire
    /// direction, pour le pire satellite.
    pub fn ecart_m(&self, d_m: f64) -> f64 {
        d_m * self.iono.hypot(self.nondisp)
    }
}

/// Pentes du champ dans le triangle `t` (coordonnées planes des stations dans `coords`).
pub fn pentes(core: &NetCore, epoch: &NetEpoch, coords: &[(f64, f64)], t: usize) -> Pentes {
    let Some(tri) = core.triangles.get(t) else {
        return Pentes::default();
    };
    let p = |i: usize| coords.get(tri.stations[i]).copied();
    let (Some(a), Some(b), Some(c)) = (p(0), p(1), p(2)) else {
        return Pentes::default();
    };
    let (x1, y1, x2, y2) = (b.0 - a.0, b.1 - a.1, c.0 - a.0, c.1 - a.1);
    let det = x1 * y2 - x2 * y1;
    if !det.is_finite() || det.abs() < 1.0 {
        return Pentes::default();
    }
    let erreurs = crate::erreurs_triangle(core, epoch, t);
    // Valeur d'un sommet (dans l'ordre du triangle) pour un satellite.
    let val = |e: &crate::ErreurTriangle, k: usize, iono: bool| {
        e.sommets
            .iter()
            .find(|s| s.station == tri.stations[k])
            .map(|s| if iono { s.iono_m } else { s.nondisp_m })
            .unwrap_or(f64::NAN)
    };
    // Chaque sommet porte un terme commun à tous les satellites d'une constellation (horloge,
    // biais, origine des entiers) : on retire sa médiane, comme le ferait une double différence.
    let mut communs: BTreeMap<(gnss_engine::sat::Sys, usize, bool), f64> = BTreeMap::new();
    for sys in erreurs.iter().map(|e| e.sat.sys).collect::<BTreeSet<_>>() {
        for k in 0..3 {
            for iono in [true, false] {
                let mut v: Vec<f64> = erreurs
                    .iter()
                    .filter(|e| e.sat.sys == sys)
                    .map(|e| val(e, k, iono))
                    .filter(|x| x.is_finite())
                    .collect();
                if v.is_empty() {
                    continue;
                }
                v.sort_by(|a, b| a.total_cmp(b));
                communs.insert((sys, k, iono), v[v.len() / 2]);
            }
        }
    }
    let mut out = Pentes::default();
    for e in &erreurs {
        let pente = |iono: bool| {
            let c = |k: usize| {
                val(e, k, iono)
                    - communs
                        .get(&(e.sat.sys, k, iono))
                        .copied()
                        .unwrap_or(f64::NAN)
            };
            let (d1, d2) = (c(1) - c(0), c(2) - c(0));
            let gx = (d1 * y2 - d2 * y1) / det;
            let gy = (x1 * d2 - x2 * d1) / det;
            gx.hypot(gy)
        };
        let (gi, gn) = (pente(true), pente(false));
        if gi.is_finite() && gn.is_finite() {
            out.iono = out.iono.max(gi);
            out.nondisp = out.nondisp.max(gn);
            out.n += 1;
            out.par_satellite.insert(e.sat, gi.hypot(gn));
        }
    }
    out
}

/// Ce que le réseau donne à une époque.
pub struct Reseau<'a> {
    pub core: &'a NetCore,
    pub epoch: &'a NetEpoch,
    pub nav: &'a NavStore,
    /// Mesures des bases, une case par station du cœur.
    pub bases: &'a [Option<&'a EpochObs>],
    pub t: Epoch,
}

/// Le flux d'une tuile.
pub struct Flux {
    pub tuile: Tuile,
    pub station_id: u16,
    /// Point annoncé (ECEF) : centre de la tuile, à la hauteur choisie.
    pub centre: V3,
    /// Le même point dans le plan du réseau (est, nord).
    centre_reseau: (f64, f64),
    encodeur: Msm7Encoder,
    abonnes: BTreeSet<u64>,
    /// Abonnés arrivés depuis la dernière époque : ils reçoivent l'en-tête tout de suite.
    arrivants: BTreeSet<u64>,
    /// 1005, 1006, 1033, 1008 : ne changent jamais pour une tuile.
    entete: Arc<[u8]>,
    derniere_station: Option<Epoch>,
    /// Tuile tenue même sans abonné (banc hors ligne).
    epinglee: bool,
    /// Dernière décision : servie (`None`) ou refusée.
    pub refus: Option<Refus>,
    /// Dernière époque fabriquée, et ses trames.
    pub derniere: Option<EpochObs>,
    pub octets: Option<Arc<[u8]>>,
    /// Époques fabriquées, époques refusées.
    pub servies: u64,
    pub refusees: BTreeMap<Refus, u64>,
}

impl Flux {
    pub fn abonnes(&self) -> usize {
        self.abonnes.len()
    }

    /// Les messages de station, tels qu'envoyés à un rover qui arrive.
    pub fn entete(&self) -> Arc<[u8]> {
        Arc::clone(&self.entete)
    }
}

/// Un rover et sa position.
#[derive(Debug, Clone)]
pub struct Abonne {
    pub position: V3,
    pub affectation: Affectation,
    /// Triangle du maillage qui contient le rover, s'il est dans le réseau.
    pub triangle: Option<usize>,
    /// Station virtuelle personnelle, quand le flux de la tuile n'est pas sûr pour lui.
    pub personnelle: Option<Personnelle>,
    /// Depuis quand l'écart prévu est sous la moitié du seuil (retour au flux de la tuile).
    calme_depuis: Option<Epoch>,
}

/// La station virtuelle propre à un rover (mode VRS), avec la même convention de sortie.
#[derive(Debug, Clone)]
pub struct Personnelle {
    pub position: V3,
    encodeur: Msm7Encoder,
    entete: Arc<[u8]>,
    derniere_station: Option<Epoch>,
    /// Le rover vient d'y passer : il reçoit l'en-tête.
    arrivee: bool,
    pub derniere: Option<EpochObs>,
}

impl Personnelle {
    fn nouvelle(position: V3) -> Self {
        Personnelle {
            position,
            encodeur: Msm7Encoder::new(),
            entete: trames_station(ID_PERSONNELLE, &position).into(),
            derniere_station: None,
            arrivee: true,
            derniere: None,
        }
    }
}

/// Ce que reçoit un rover à une époque.
#[derive(Debug, Clone)]
pub enum Envoi {
    /// Le flux de sa tuile. `entete` : les messages de station, pour un rover qui vient
    /// d'arriver dans la tuile (à envoyer avant `octets`).
    Tuile {
        tuile: Tuile,
        station_id: u16,
        entete: Option<Arc<[u8]>>,
        octets: Arc<[u8]>,
    },
    /// Sa station virtuelle personnelle (identifiant [`ID_PERSONNELLE`]) : le flux de sa tuile
    /// n'est pas sûr à sa distance du centre, ou la tuile est refusée alors que sa propre
    /// position est servie.
    Personnelle {
        entete: Option<Arc<[u8]>>,
        octets: Arc<[u8]>,
        /// Écart prévu (m) avec le flux de la tuile, qui a décidé.
        ecart_m: f64,
    },
    /// Repli : la base la plus proche (rang dans le cœur), et la règle du refus.
    Repli { base: Option<usize>, refus: Refus },
}

/// Le service par tuiles.
pub struct ServiceTuiles {
    pub pavage: Pavage,
    pub reglages: Reglages,
    plan: Plan,
    coords: Vec<(f64, f64)>,
    marqueurs: Vec<V3>,
    /// Sommets des triangles du maillage, dans l'ordre du cœur.
    triangles: Vec<[usize; 3]>,
    flux: BTreeMap<Tuile, Flux>,
    abonnes: BTreeMap<u64, Abonne>,
    /// Stations virtuelles fabriquées depuis le début (une par tuile servie et par époque,
    /// plus une par station personnelle et par époque).
    pub syntheses: u64,
    /// Dont stations personnelles.
    pub personnelles: u64,
}

impl ServiceTuiles {
    /// Service pour les stations du cœur. `None` si le cœur n'a aucune station.
    pub fn nouveau(pavage: Pavage, reglages: Reglages, core: &NetCore) -> Option<Self> {
        let marqueurs: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
        let plan = Plan::du_reseau(&marqueurs)?;
        let coords = marqueurs.iter().map(|m| plan.projeter(m)).collect();
        Some(ServiceTuiles {
            pavage,
            reglages,
            plan,
            coords,
            marqueurs,
            triangles: core.triangles.iter().map(|t| t.stations).collect(),
            flux: BTreeMap::new(),
            abonnes: BTreeMap::new(),
            syntheses: 0,
            personnelles: 0,
        })
    }

    /// Nouvelle position d'un rover (sa GGA). L'inscrit s'il est nouveau. Rend
    /// `Some((ancienne, nouvelle))` s'il change de tuile.
    pub fn position(&mut self, id: u64, ecef: V3) -> Option<(Tuile, Tuile)> {
        if !ecef.iter().all(|v| v.is_finite()) {
            return None;
        }
        let (e, n) = self.pavage.plan(&ecef);
        let triangle = self.triangle_de(self.plan.projeter(&ecef)).map(|(t, _)| t);
        let marge = self.reglages.marge_m;
        let abonne = self.abonnes.entry(id).or_insert(Abonne {
            position: ecef,
            affectation: Affectation::default(),
            triangle,
            personnelle: None,
            calme_depuis: None,
        });
        abonne.position = ecef;
        abonne.triangle = triangle;
        let avant = abonne.affectation.tuile;
        let changement = abonne.affectation.suivre(&self.pavage, e, n, marge);
        let apres = abonne.affectation.tuile;
        if avant != apres {
            if let Some(a) = avant {
                self.quitter(a, id);
            }
            if let Some(t) = apres {
                self.rejoindre(t, id);
            }
        }
        changement
    }

    /// Le rover se déconnecte.
    pub fn retirer(&mut self, id: u64) {
        if let Some(a) = self.abonnes.remove(&id) {
            if let Some(t) = a.affectation.tuile {
                self.quitter(t, id);
            }
        }
    }

    /// Pentes du champ dans le triangle qui contient le point (ECEF), ou rien hors du maillage.
    pub fn pentes_au(&self, r: &Reseau<'_>, point: &V3) -> Option<Pentes> {
        let (t, _) = self.triangle_de(self.plan.projeter(point))?;
        Some(pentes(r.core, r.epoch, &self.coords, t))
    }

    /// Tient la tuile même sans abonné (fabrication hors ligne d'un parcours).
    pub fn epingler(&mut self, t: Tuile) {
        self.ouvrir(t).epinglee = true;
    }

    pub fn abonne(&self, id: u64) -> Option<&Abonne> {
        self.abonnes.get(&id)
    }

    pub fn flux(&self, t: Tuile) -> Option<&Flux> {
        self.flux.get(&t)
    }

    /// Tuiles tenues (au moins un abonné, ou épinglées).
    pub fn tuiles(&self) -> impl Iterator<Item = &Flux> {
        self.flux.values()
    }

    /// Une époque du réseau : admet et fabrique chaque tuile tenue (une synthèse par tuile),
    /// puis dit à chaque abonné ce qu'il reçoit.
    pub fn epoque(&mut self, r: &Reseau<'_>, gardes: &Gardes<'_>) -> BTreeMap<u64, Envoi> {
        let periode = self.reglages.periode_station_s;
        let methode = self.reglages.methode;
        let mut faites = 0u64;
        // Tuiles utiles : épinglées, ou qu'au moins un abonné prendrait. Une tuile dont tous les
        // abonnés ont leur station personnelle n'est pas fabriquée.
        let mut champs: BTreeMap<usize, Pentes> = BTreeMap::new();
        let mut utiles: BTreeSet<Tuile> = BTreeSet::new();
        for a in self.abonnes.values() {
            let Some(f) = a.affectation.tuile.and_then(|t| self.flux.get(&t)) else {
                continue;
            };
            if utiles.contains(&f.tuile) || self.refus_rover(r, gardes, a).is_some() {
                continue;
            }
            if self.ecart_et_choix(r, a, f, &mut champs).1 {
                utiles.insert(f.tuile);
            }
        }
        for f in self.flux.values_mut() {
            if !f.epinglee && !utiles.contains(&f.tuile) {
                f.octets = None;
                f.derniere = None;
                f.refus = None;
                continue;
            }
            let demande = Demande {
                nav: r.nav,
                coords: &self.coords,
                est_m: f.centre_reseau.0,
                nord_m: f.centre_reseau.1,
                position: f.centre,
                bases: r.bases,
                station_id: f.station_id,
                hauteur_antenne_m: None,
                methode,
            };
            let decision = juger(r.core, r.epoch, &demande);
            let faite = match decision {
                Some(Decision::Sert(faite)) => match gardes.zone(r.core, faite.triangle) {
                    Some(refus) => Err(refus),
                    None => Ok(faite),
                },
                Some(Decision::Refuse { motif, .. }) => Err(Refus::de(motif)),
                None => Err(Refus::Hors),
            };
            match faite {
                Ok(faite) => {
                    let mut octets = Vec::new();
                    let due = f
                        .derniere_station
                        .is_none_or(|d| r.t.diff(d) >= periode - 1e-6 || r.t.diff(d) < 0.0);
                    if due {
                        octets.extend_from_slice(&f.entete);
                        f.derniere_station = Some(r.t);
                    }
                    for charge in f.encodeur.encode(&faite.epoch, f.station_id) {
                        if let Ok(trame) = try_encode_frame(&charge) {
                            octets.extend(trame);
                        }
                    }
                    f.octets = Some(octets.into());
                    f.derniere = Some(faite.epoch);
                    f.refus = None;
                    f.servies += 1;
                    faites += 1;
                }
                Err(refus) => {
                    f.octets = None;
                    f.derniere = None;
                    f.refus = Some(refus);
                    *f.refusees.entry(refus).or_insert(0) += 1;
                }
            }
        }
        self.syntheses += faites;

        let mut envois = BTreeMap::new();
        let ids: Vec<u64> = self.abonnes.keys().copied().collect();
        for id in ids {
            let envoi = self.envoi(r, gardes, id, &mut champs);
            envois.insert(id, envoi);
        }
        // Les arrivants servis ont reçu l'en-tête ; ceux qui ne l'ont pas été l'auront quand
        // leur tuile sera servie.
        for f in self.flux.values_mut() {
            if f.octets.is_some() {
                f.arrivants.clear();
            }
        }
        envois
    }

    /// Ce que reçoit un abonné à cette époque (voir le module).
    fn envoi(
        &mut self,
        r: &Reseau<'_>,
        gardes: &Gardes<'_>,
        id: u64,
        champs: &mut BTreeMap<usize, Pentes>,
    ) -> Envoi {
        let Some(a) = self.abonnes.get(&id) else {
            return Envoi::Repli {
                base: None,
                refus: Refus::Hors,
            };
        };
        if let Some(refus) = self.refus_rover(r, gardes, a) {
            let envoi = self.repli(r, a, refus);
            if let Some(a) = self.abonnes.get_mut(&id) {
                a.personnelle = None;
                a.calme_depuis = None;
            }
            return envoi;
        }
        let flux = a.affectation.tuile.and_then(|t| self.flux.get(&t));
        let seuil = self.reglages.ecart_max_m;
        let (ecart, veut) = match flux {
            Some(f) => self.ecart_et_choix(r, a, f, champs),
            None => (0.0, false),
        };
        let tuile_sure = veut && flux.is_some_and(|f| f.octets.is_some());
        if tuile_sure {
            let Some(f) = flux else {
                return self.repli(r, a, Refus::Hors);
            };
            let Some(octets) = f.octets.as_ref() else {
                return self.repli(r, a, f.refus.unwrap_or(Refus::Hors));
            };
            let envoi = Envoi::Tuile {
                tuile: f.tuile,
                station_id: f.station_id,
                entete: (f.arrivants.contains(&id) || a.personnelle.is_some()).then(|| f.entete()),
                octets: Arc::clone(octets),
            };
            if let Some(a) = self.abonnes.get_mut(&id) {
                a.personnelle = None;
                a.calme_depuis = None;
            }
            return envoi;
        }
        // Le flux de la tuile n'est pas sûr pour ce rover, ou la tuile est refusée.
        let refus_tuile = flux.and_then(|f| f.refus);
        if seuil.is_none() {
            return self.repli(r, a, refus_tuile.unwrap_or(Refus::Hors));
        }
        let calme = seuil.is_some_and(|s| ecart <= 0.5 * s);
        let position = a.position;
        let suivi = self.reglages.suivi_perso_m;
        let methode = self.reglages.methode;
        let periode = self.reglages.periode_station_s;
        let Some(a) = self.abonnes.get_mut(&id) else {
            return Envoi::Repli {
                base: None,
                refus: Refus::Hors,
            };
        };
        a.calme_depuis = if calme {
            a.calme_depuis.or(Some(r.t))
        } else {
            None
        };
        let replacer = a
            .personnelle
            .as_ref()
            .is_none_or(|p| norm(&sub(&p.position, &position)) > suivi);
        if replacer {
            a.personnelle = Some(Personnelle::nouvelle(position));
        }
        let Some(perso) = a.personnelle.as_mut() else {
            return Envoi::Repli {
                base: None,
                refus: Refus::Hors,
            };
        };
        let pos = self.plan.projeter(&perso.position);
        let demande = Demande {
            nav: r.nav,
            coords: &self.coords,
            est_m: pos.0,
            nord_m: pos.1,
            position: perso.position,
            bases: r.bases,
            station_id: ID_PERSONNELLE,
            hauteur_antenne_m: None,
            methode,
        };
        let faite = match juger(r.core, r.epoch, &demande) {
            Some(Decision::Sert(faite)) => match gardes.zone(r.core, faite.triangle) {
                Some(refus) => Err(refus),
                None => Ok(faite),
            },
            Some(Decision::Refuse { motif, .. }) => Err(Refus::de(motif)),
            None => Err(Refus::Hors),
        };
        match faite {
            Ok(faite) => {
                let mut octets = Vec::new();
                let due = perso
                    .derniere_station
                    .is_none_or(|d| r.t.diff(d) >= periode - 1e-6 || r.t.diff(d) < 0.0);
                if due {
                    octets.extend_from_slice(&perso.entete);
                    perso.derniere_station = Some(r.t);
                }
                for charge in perso.encodeur.encode(&faite.epoch, ID_PERSONNELLE) {
                    if let Ok(trame) = try_encode_frame(&charge) {
                        octets.extend(trame);
                    }
                }
                let entete = perso.arrivee.then(|| Arc::clone(&perso.entete));
                perso.arrivee = false;
                perso.derniere = Some(faite.epoch);
                self.syntheses += 1;
                self.personnelles += 1;
                Envoi::Personnelle {
                    entete,
                    octets: octets.into(),
                    ecart_m: ecart,
                }
            }
            Err(refus) => {
                perso.derniere = None;
                let a = self.abonnes.get(&id).cloned();
                match a {
                    Some(a) => self.repli(r, &a, refus),
                    None => Envoi::Repli { base: None, refus },
                }
            }
        }
    }

    /// Écart prévu entre le flux de la tuile `f` et le rover `a` (pire satellite, triangles du
    /// centre et du rover), et si le rover prendrait ce flux (seuil, retour après un calme assez
    /// long). Ne regarde pas si la tuile est servie à cette époque.
    fn ecart_et_choix(
        &self,
        r: &Reseau<'_>,
        a: &Abonne,
        f: &Flux,
        champs: &mut BTreeMap<usize, Pentes>,
    ) -> (f64, bool) {
        let Some(s) = self.reglages.ecart_max_m else {
            return (0.0, true);
        };
        let p = self.plan.projeter(&a.position);
        let d = (p.0 - f.centre_reseau.0).hypot(p.1 - f.centre_reseau.1);
        let mut champ = Pentes::default();
        let tris = [self.triangle_de(f.centre_reseau).map(|x| x.0), a.triangle];
        for t in tris.into_iter().flatten() {
            let c = champs
                .entry(t)
                .or_insert_with(|| pentes(r.core, r.epoch, &self.coords, t));
            champ = champ.pire(c);
        }
        let ecart = champ.ecart_m(d);
        let veut = if a.personnelle.is_none() {
            ecart <= s
        } else {
            // Retour seulement après un calme assez long.
            let depuis = if ecart <= 0.5 * s {
                a.calme_depuis.or(Some(r.t))
            } else {
                None
            };
            depuis.is_some_and(|d| r.t.diff(d) >= self.reglages.retour_s)
        };
        (ecart, veut)
    }

    /// La position du rover elle-même : dans le maillage, triangle fermé, zone non retirée.
    /// C'est la zone que sert le mode VRS : une tuile servie ne l'étend pas.
    fn refus_rover(&self, r: &Reseau<'_>, gardes: &Gardes<'_>, a: &Abonne) -> Option<Refus> {
        let Some(t) = a.triangle else {
            return Some(Refus::Hors);
        };
        if r.epoch.failures.iter().any(|f| f.triangle == t) {
            return Some(Refus::Ouvert);
        }
        gardes.zone(r.core, Some(t))
    }

    /// Base la plus proche du rover qui a une mesure à cette époque.
    fn repli(&self, r: &Reseau<'_>, a: &Abonne, refus: Refus) -> Envoi {
        let base = self
            .marqueurs
            .iter()
            .enumerate()
            .filter(|(k, _)| r.bases.get(*k).is_some_and(|o| o.is_some()))
            .min_by(|x, y| norm(&sub(x.1, &a.position)).total_cmp(&norm(&sub(y.1, &a.position))))
            .map(|(k, _)| k);
        Envoi::Repli { base, refus }
    }

    fn rejoindre(&mut self, t: Tuile, id: u64) {
        let f = self.ouvrir(t);
        f.abonnes.insert(id);
        f.arrivants.insert(id);
    }

    fn quitter(&mut self, t: Tuile, id: u64) {
        let fermer = match self.flux.get_mut(&t) {
            Some(f) => {
                f.abonnes.remove(&id);
                f.arrivants.remove(&id);
                f.abonnes.is_empty() && !f.epinglee
            }
            None => false,
        };
        if fermer {
            self.flux.remove(&t);
        }
    }

    fn ouvrir(&mut self, t: Tuile) -> &mut Flux {
        // Une ouverture est rare (un rover qui arrive dans une tuile vide) : le flux neuf est
        // préparé à chaque fois, et gardé seulement si la tuile n'en avait pas.
        let neuf = self.nouveau_flux(t);
        self.flux.entry(t).or_insert(neuf)
    }

    fn nouveau_flux(&self, t: Tuile) -> Flux {
        let provisoire = self.pavage.centre(t, 0.0);
        let h = match self.reglages.hauteur {
            Hauteur::Fixe(h) => h,
            Hauteur::Bases => self.hauteur_interpolee(self.plan.projeter(&provisoire)),
        };
        let centre = self.pavage.centre(t, h);
        let station_id = t.identifiant();
        Flux {
            tuile: t,
            station_id,
            centre,
            centre_reseau: self.plan.projeter(&centre),
            encodeur: Msm7Encoder::new(),
            abonnes: BTreeSet::new(),
            arrivants: BTreeSet::new(),
            entete: trames_station(station_id, &centre).into(),
            derniere_station: None,
            epinglee: false,
            refus: None,
            derniere: None,
            octets: None,
            servies: 0,
            refusees: BTreeMap::new(),
        }
    }

    /// Triangle du maillage qui contient le point (plan du réseau), et ses poids.
    fn triangle_de_core(
        coords: &[(f64, f64)],
        triangles: &[[usize; 3]],
        p: (f64, f64),
    ) -> Option<(usize, [f64; 3])> {
        triangles.iter().enumerate().find_map(|(k, s)| {
            let (a, b, c) = (*coords.get(s[0])?, *coords.get(s[1])?, *coords.get(s[2])?);
            let w = poids_barycentriques(a, b, c, p)?;
            dans_le_triangle(w).then_some((k, w))
        })
    }

    fn triangle_de(&self, p: (f64, f64)) -> Option<(usize, [f64; 3])> {
        Self::triangle_de_core(&self.coords, &self.triangles, p)
    }

    fn hauteur_interpolee(&self, p: (f64, f64)) -> f64 {
        let h = |i: usize| {
            self.marqueurs
                .get(i)
                .map(|m| Geodetic::from_ecef(m).h)
                .unwrap_or(0.0)
        };
        if let Some((k, w)) = self.triangle_de(p) {
            if let Some(s) = self.triangles.get(k) {
                return w[0] * h(s[0]) + w[1] * h(s[1]) + w[2] * h(s[2]);
            }
        }
        let proche = (0..self.coords.len()).min_by(|a, b| {
            let da = (self.coords[*a].0 - p.0).hypot(self.coords[*a].1 - p.1);
            let db = (self.coords[*b].0 - p.0).hypot(self.coords[*b].1 - p.1);
            da.total_cmp(&db)
        });
        proche.map(h).unwrap_or(0.0)
    }
}

/// 1005, puis 1006 de même position et de hauteur nulle, puis 1033 et 1008 au même nom.
pub fn trames_station(station_id: u16, position: &V3) -> Vec<u8> {
    let mut p = StationPosition {
        msg_type: 1005,
        station_id,
        itrf_year: 0,
        gps: true,
        glonass: false,
        galileo: true,
        non_physical: true,
        single_oscillator: true,
        quarter_cycle: 0,
        x: position[0],
        y: position[1],
        z: position[2],
        antenna_height: None,
    };
    let mut out = Vec::new();
    for charge in [
        encode_1005(&p),
        {
            p.msg_type = 1006;
            p.antenna_height = Some(0.0);
            encode_1005(&p)
        },
        encode_1033(&ReceiverInfo {
            station_id,
            antenna: ANTENNE_NULLE.into(),
            antenna_setup_id: 0,
            antenna_serial: String::new(),
            receiver: RECEPTEUR.into(),
            firmware: env!("CARGO_PKG_VERSION").into(),
            receiver_serial: String::new(),
        }),
        encode_1008(station_id, ANTENNE_NULLE),
    ] {
        if let Ok(t) = try_encode_frame(&charge) {
            out.extend(t);
        }
    }
    out
}

/// 1008 : nom d'antenne, numéro de montage 0, numéro de série vide.
pub fn encode_1008(station_id: u16, antenne: &str) -> Vec<u8> {
    let mut w = BitWriter::new();
    let nom = &antenne.as_bytes()[..antenne.len().min(31)];
    w.u(1008, 12);
    w.u(u64::from(station_id), 12);
    w.u(nom.len() as u64, 8);
    for c in nom {
        w.u(u64::from(*c), 8);
    }
    w.u(0, 8);
    w.u(0, 8);
    w.into_bytes()
}
