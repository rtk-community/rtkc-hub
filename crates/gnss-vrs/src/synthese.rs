//! Observations virtuelles : mesures du maître le plus proche, translatées au point demandé.
//!
//! La géométrie est refaite avec les éphémérides radiodiffusées et le temps de trajet propre
//! à chaque point (Sagnac compris). On y ajoute la correction interpolée : la part dispersive,
//! ramenée de la première fréquence à la bande du signal par (f₁/f)², et la part non dispersive
//! (troposphère et orbite), la même sur toutes les bandes. Le modèle de retard est ensuite
//! ramené à la hauteur du point : l'interpolation horizontale vaut pour la hauteur des sommets.
//! Tout ce qui est ajouté est en mètres,
//! donc les ambiguïtés que verra le rover restent entières. Un satellite sans correction n'est
//! pas émis.
//!
//! La calibration d'antenne de la base d'ancrage (PCO et PCV de l'ANTEX, dans la direction de
//! chaque satellite) est retirée, comme le cœur la retire de chaque base : la station virtuelle
//! est un point sans antenne (`ADVNULLANTENNA`, la convention Centipède, ce qu'annonce le mode
//! tuiles). Avant le 20/11, elle gardait l'antenne de sa base d'ancrage : sur les données
//! réelles du RGP, un rover qui la croyait sans antenne sortait 3 à 7 cm trop bas.
//!
//! La sortie est du RTCM 3 : un 1005, ou un 1006 si une hauteur d'antenne est donnée, puis les
//! MSM7. L'encodeur de phase est celui de l'appelant : il faut le garder d'une époque à l'autre
//! pour qu'un décalage entier de cycles reste constant.

use gnss_codec::station::{encode_1005, StationPosition};
use gnss_codec::try_encode_frame;
use gnss_engine::eph::NavStore;
use gnss_engine::models::{
    azimuth_elevation, geometric_range, phase_windup, sun_moon_ecef, Geodetic, V3,
};
use gnss_engine::netrtk::{NetCore, NetEpoch};
use gnss_engine::obs::{msm_signal_ok, EpochObs, Msm7Encoder, ObsSignal, SatObs};
use gnss_engine::sat::{frequency, Sat, C};
use gnss_engine::time::Epoch;

use crate::tropo::{self, LectureL2};
use crate::{interpoler, Methode};

/// Ce qu'il faut pour fabriquer une époque virtuelle.
pub struct Demande<'a> {
    pub nav: &'a NavStore,
    /// Coordonnées planes des stations, le même ordre que le cœur (est, nord, m).
    pub coords: &'a [(f64, f64)],
    pub est_m: f64,
    pub nord_m: f64,
    /// Repère virtuel (ECEF, m), celui qu'annoncera le 1005/1006.
    pub position: V3,
    /// Mesures des bases, une case par station. La base d'ancrage doit en avoir.
    pub bases: &'a [Option<&'a EpochObs>],
    pub station_id: u16,
    /// `Some` : message 1006 avec cette hauteur d'antenne (m). `None` : 1005.
    pub hauteur_antenne_m: Option<f64>,
    pub methode: Methode,
}

/// Une époque virtuelle et ses trames.
#[derive(Debug, Clone)]
pub struct Synthese {
    pub epoch: EpochObs,
    pub ancrage: usize,
    pub triangle: Option<usize>,
    /// Le point est dans un triangle du maillage.
    pub interieur: bool,
    pub n_sat: usize,
    /// Le côté du triangle le moins fourni : satellites fermés.
    pub fermes_min: usize,
    /// Plus grand écart-type interpolé de l'époque (m).
    pub sigma_iono_m: f64,
    pub sigma_nondisp_m: f64,
    /// Écart-type zénithal de la troposphère à publier au rover (m).
    pub sigma_tropo_m: f64,
    /// Trames RTCM3 concaténées : 1005 ou 1006, puis MSM7.
    pub rtcm: Vec<u8>,
}

/// Fabrique l'époque virtuelle et ses trames. `None` s'il n'y a pas de base d'ancrage, pas de
/// correction utilisable, ou pas de géométrie radiodiffusée.
pub fn synthetiser(
    core: &NetCore,
    epoch: &NetEpoch,
    demande: &Demande<'_>,
    encodeur: &mut Msm7Encoder,
) -> Option<Synthese> {
    let mut faite = composer(core, epoch, demande)?;
    faite.rtcm = ecrire_rtcm(demande, &faite.epoch, encodeur)?;
    Some(faite)
}

/// Époque virtuelle, sans toucher à l'encodeur : un refus ne doit pas avancer son état.
fn composer(core: &NetCore, epoch: &NetEpoch, demande: &Demande<'_>) -> Option<Synthese> {
    if demande.coords.len() != core.stations.len() || demande.bases.len() != core.stations.len() {
        return None;
    }
    if !demande.position.iter().all(|v| v.is_finite()) {
        return None;
    }
    let champ = interpoler(
        core,
        epoch,
        demande.est_m,
        demande.nord_m,
        demande.coords,
        demande.methode,
    );
    let ancrage = champ.ancrage?;
    let maitre = demande.bases.get(ancrage).and_then(|o| *o)?;
    let maitre_ecef = core.stations.get(ancrage)?.marker;
    let mut sats = Vec::new();
    let mut sigma_iono_m = 0.0_f64;
    let mut sigma_nondisp_m = 0.0_f64;
    let (sun, _) = sun_moon_ecef(maitre.t);
    let geo_m = Geodetic::from_ecef(&maitre_ecef);
    let geo_v = Geodetic::from_ecef(&demande.position);
    let horloge_m = horloge_virtuelle(&champ.satellites);
    let antenne = core.stations.get(ancrage)?.antenna.as_ref();
    for corr in &champ.satellites {
        let Some(src) = maitre.sat(corr.sat) else {
            continue;
        };
        let Some(f1) = frequency(corr.sat.sys, 1, src.glo_channel) else {
            continue;
        };
        let Some(code0) = src.signals.iter().find_map(|s| s.code) else {
            continue;
        };
        let Some((rho_m, pos_m)) = visee(demande.nav, corr.sat, maitre.t, &maitre_ecef, code0)
        else {
            continue;
        };
        let Some((rho_v, pos_v)) = visee(demande.nav, corr.sat, maitre.t, &demande.position, rho_m)
        else {
            continue;
        };
        let d_rho = rho_v - rho_m;
        let d_tropo = match champ.triangle {
            Some(t) => {
                tropo::ecart_altitude(core, t, champ.poids, &pos_v, &demande.position, maitre.t)
            }
            None => 0.0,
        };
        // L'enroulement dépend de la direction de visée : on retire celui du maître et on met
        // celui du point virtuel (écart ramené près de zéro, voir `ecart_enroulement`).
        let d_vent = ecart_enroulement(
            (&maitre_ecef, &geo_m, &pos_m),
            (&demande.position, &geo_v, &pos_v),
            &sun,
        );
        if !d_rho.is_finite() {
            continue;
        }
        // Direction du satellite vue de la base d'ancrage, pour sa calibration d'antenne.
        let (az_m, el_m) = azimuth_elevation(&geo_m, &maitre_ecef, &pos_m);
        let mut signals = Vec::new();
        for sig in &src.signals {
            if !msm_signal_ok(corr.sat.sys, sig.sig) {
                continue;
            }
            let antenne_m = antenne
                .filter(|_| el_m.is_finite() && el_m > 0.0)
                .map(|a| a.receiver_correction(corr.sat.sys, sig.sig.band, az_m, el_m))
                .filter(|x| x.is_finite())
                .unwrap_or(0.0);
            let Some(signal) = decaler(
                corr.sat,
                src.glo_channel,
                sig,
                &Decalage {
                    iono_l1_m: corr.iono_m,
                    nondisp_m: corr.nondisp_m - horloge_m + d_tropo,
                    d_rho_m: d_rho,
                    d_vent_cycles: d_vent,
                    f1_hz: f1,
                    antenne_m,
                },
            ) else {
                continue;
            };
            signals.push(signal);
        }
        if signals.is_empty() {
            continue;
        }
        sigma_iono_m = sigma_iono_m.max(corr.sigma_iono_m);
        sigma_nondisp_m = sigma_nondisp_m.max(corr.sigma_nondisp_m);
        sats.push(SatObs {
            sat: corr.sat,
            glo_channel: src.glo_channel,
            signals,
        });
    }
    if sats.is_empty() {
        return None;
    }
    let virtuelle = EpochObs {
        t: maitre.t,
        station_id: demande.station_id,
        sats,
    };
    let n_sat = virtuelle.sats.len();
    Some(Synthese {
        epoch: virtuelle,
        ancrage,
        triangle: champ.triangle,
        interieur: champ.interieur,
        n_sat,
        fermes_min: 0,
        sigma_iono_m,
        sigma_nondisp_m,
        sigma_tropo_m: sigma_tropo(core, &champ, &demande.position),
        rtcm: Vec::new(),
    })
}

/// Part commune à tous les satellites de la correction non dispersive (m).
///
/// Les corrections sont des simples différences entre bases : elles portent l'écart d'horloge
/// entre la base d'ancrage et les autres sommets, pondéré comme le reste. Laissé dans les
/// mesures, il donne à la station virtuelle une horloge qui n'est plus celle de l'instant où
/// elles ont été prises (celui de la base d'ancrage). Un mobile déduit de la pseudodistance
/// l'instant d'émission : 50 µs d'écart déplacent chaque satellite de 4 cm au plus sur sa ligne
/// de visée, différemment pour chacun. Les récepteurs qui laissent dériver leur horloge d'une
/// demi-milliseconde (mosaic, F9P) en donnent autant ; ceux qui la tiennent à zéro (UM980) n'en
/// donnent pas.
///
/// On retire donc la médiane de la constellation la plus fournie, la même valeur pour tous les
/// satellites : c'est un changement d'horloge du récepteur virtuel, sans effet sur la position.
pub(crate) fn horloge_virtuelle(satellites: &[crate::champ::ErreurPoint]) -> f64 {
    let mut par_systeme: Vec<(gnss_engine::sat::Sys, Vec<f64>)> = Vec::new();
    for s in satellites {
        if !s.nondisp_m.is_finite() {
            continue;
        }
        match par_systeme.iter_mut().find(|(sys, _)| *sys == s.sat.sys) {
            Some((_, v)) => v.push(s.nondisp_m),
            None => par_systeme.push((s.sat.sys, vec![s.nondisp_m])),
        }
    }
    // Le plus de satellites ; à égalité, la première constellation rencontrée (liste triée).
    let mut choisie: Option<&mut Vec<f64>> = None;
    for (_, v) in &mut par_systeme {
        if choisie.as_ref().is_none_or(|c| v.len() > c.len()) {
            choisie = Some(v);
        }
    }
    let Some(v) = choisie else {
        return 0.0;
    };
    v.sort_by(|a, b| a.total_cmp(b));
    let n = v.len();
    if n % 2 == 1 {
        v[n / 2]
    } else {
        0.5 * (v[n / 2 - 1] + v[n / 2])
    }
}

fn sigma_tropo(core: &NetCore, champ: &crate::champ::Resultat, point: &V3) -> f64 {
    let Some(t) = champ.triangle else {
        return 0.0;
    };
    let Some((distances, denivele)) = tropo::geometrie(core, t, champ.poids, point) else {
        return 0.0;
    };
    tropo::incertitude(distances, champ.poids, denivele)
}

/// « codes L2 incompatibles sur le côté A-B (2X), … », ou vide.
fn raison_l2(core: &NetCore, triangle: usize) -> String {
    let Some(tri) = core.triangles.get(triangle) else {
        return String::new();
    };
    let mut cotes = Vec::new();
    for (idx, _) in tri.links {
        let Some(lien) = core.links.get(idx) else {
            continue;
        };
        let nom = format!(
            "{}-{}",
            court(
                core.stations
                    .get(lien.a)
                    .map(|s| s.name.as_str())
                    .unwrap_or("?")
            ),
            court(
                core.stations
                    .get(lien.b)
                    .map(|s| s.name.as_str())
                    .unwrap_or("?")
            )
        );
        cotes.push((nom, tropo::lire_l2(&lien.signals())));
    }
    let refs: Vec<(&str, LectureL2)> = cotes.iter().map(|(n, c)| (n.as_str(), *c)).collect();
    tropo::raison_codes(&refs)
}

/// Satellites fermés sur le côté le plus pauvre du triangle.
fn fermes_min(core: &NetCore, epoch: &NetEpoch, triangle: usize) -> usize {
    let Some(tri) = core.triangles.get(triangle) else {
        return 0;
    };
    tri.links
        .iter()
        .map(|(idx, _)| {
            epoch
                .links
                .iter()
                .find(|l| l.link == *idx)
                .map(|l| l.sats.iter().filter(|s| s.closed).count())
                .unwrap_or(0)
        })
        .min()
        .unwrap_or(0)
}

/// Quatre premiers caractères (pas octets : un nom accentué ne doit pas faire paniquer).
fn court(nom: &str) -> &str {
    let n = nom.char_indices().nth(4).map_or(nom.len(), |(i, _)| i);
    &nom[..n]
}

fn ecrire_rtcm(
    demande: &Demande<'_>,
    epoch: &EpochObs,
    encodeur: &mut Msm7Encoder,
) -> Option<Vec<u8>> {
    let hauteur = demande
        .hauteur_antenne_m
        .filter(|h| h.is_finite() && *h >= 0.0);
    let position = StationPosition {
        msg_type: if hauteur.is_some() { 1006 } else { 1005 },
        station_id: demande.station_id,
        itrf_year: 0,
        gps: true,
        glonass: false,
        galileo: true,
        // Station calculée, pas une antenne physique.
        non_physical: true,
        single_oscillator: true,
        quarter_cycle: 0,
        x: demande.position[0],
        y: demande.position[1],
        z: demande.position[2],
        antenna_height: hauteur,
    };
    let mut rtcm = try_encode_frame(&encode_1005(&position)).ok()?;
    for charge in encodeur.encode(epoch, demande.station_id) {
        if let Ok(trame) = try_encode_frame(&charge) {
            rtcm.extend(trame);
        }
    }
    Some(rtcm)
}

/// Distance géométrique radiodiffusée (m), Sagnac compris, au temps d'émission propre au point.
/// `portee0` amorce le temps de trajet (la pseudodistance du maître, ou la portée déjà calculée).
///
/// Le temps de trajet itéré est géométrique (r/c) : l'instant d'émission en temps GPS est
/// `t_rx − r/c`. Le biais d'horloge du satellite n'y entre pas (il ne déplace que l'heure lue
/// par le satellite, pas sa position) ; le retrancher prenait chaque satellite là où il était
/// une fraction de milliseconde plus tôt.
pub(crate) fn visee(
    nav: &NavStore,
    sat: Sat,
    t_rx: Epoch,
    rcv: &V3,
    portee0: f64,
) -> Option<(f64, V3)> {
    if !rcv.iter().all(|v| v.is_finite()) {
        return None;
    }
    let mut tau = if portee0.is_finite() && portee0 > 1.0e6 {
        portee0 / C
    } else {
        2.0e7 / C
    };
    let mut range = None;
    for _ in 0..8 {
        let t_tx = t_rx - tau;
        let eph = nav.select(sat, t_tx)?;
        let s = eph.state(t_tx);
        if !s.pos.iter().all(|v| v.is_finite()) {
            return None;
        }
        let (r, _, _) = geometric_range(rcv, &s.pos);
        if !r.is_finite() || r < 1.0e6 {
            return None;
        }
        tau = r / C;
        range = Some((r, s.pos));
    }
    range
}

/// Enroulement de phase au point virtuel moins celui du maître (cycles), chacun vu de sa
/// position (récepteur, ses coordonnées géodésiques, satellite). Zéro si l'un n'est pas fini.
///
/// Chaque enroulement est une valeur principale (±½ cycle). Entre deux points du réseau, le vrai
/// écart ne vaut que quelques millièmes de cycle : on garde le représentant le plus proche de
/// zéro. Sans cela, quand l'un a franchi ±½ et pas encore l'autre (quelques secondes à 30 km),
/// la différence vaut un cycle entier : un saut aller-retour sans indicateur pour le rover.
fn ecart_enroulement(maitre: (&V3, &Geodetic, &V3), point: (&V3, &Geodetic, &V3), sun: &V3) -> f64 {
    let w_m = phase_windup(maitre.0, maitre.1, maitre.2, sun, None);
    let w_v = phase_windup(point.0, point.1, point.2, sun, None);
    let d = w_v - w_m;
    if d.is_finite() {
        d - d.round()
    } else {
        0.0
    }
}

/// Décalage à appliquer à chaque signal d'un satellite, en mètres sauf l'enroulement (cycles).
struct Decalage {
    iono_l1_m: f64,
    nondisp_m: f64,
    d_rho_m: f64,
    d_vent_cycles: f64,
    f1_hz: f64,
    /// Calibration d'antenne de la base d'ancrage pour ce signal (m), à retirer.
    antenne_m: f64,
}

/// Pseudodistance et phase d'un signal, décalées de la géométrie et de la correction.
/// L'ionosphère interpolée est celle de la première fréquence ; elle est ramenée à la bande
/// par (f₁/f)².
fn decaler(sat: Sat, glo: Option<i8>, sig: &ObsSignal, d: &Decalage) -> Option<ObsSignal> {
    let f = frequency(sat.sys, sig.sig.band, glo)?;
    if f <= 0.0 || d.f1_hz <= 0.0 {
        return None;
    }
    let d_iono = d.iono_l1_m * (d.f1_hz / f).powi(2);
    if !d_iono.is_finite() || !d.nondisp_m.is_finite() {
        return None;
    }
    let code = sig
        .code
        .map(|c| c + d.d_rho_m + d_iono + d.nondisp_m - d.antenne_m)
        .filter(|c| c.is_finite());
    let phase = sig
        .phase
        .map(|p| p + (d.d_rho_m - d_iono + d.nondisp_m - d.antenne_m) * f / C + d.d_vent_cycles)
        .filter(|p| p.is_finite());
    if code.is_none() && phase.is_none() {
        return None;
    }
    Some(ObsSignal {
        sig: sig.sig,
        code,
        phase,
        // Le Doppler du maître est recopié : le simulateur n'en fournit pas, et le filtre de
        // ligne de base n'en a pas besoin. Le décalage de taux entre les deux points est de
        // quelques mètres par seconde.
        doppler: sig.doppler,
        cnr: sig.cnr,
        lock_ms: sig.lock_ms,
        slip: sig.slip,
        half_cycle: sig.half_cycle,
    })
}

/// Satellites corrigés exigés. Six en laissent une (Sète, le 6 octobre) ; sept n'en laisse
/// aucune sur les trente cas ni à Marseille. Mesuré le 12 novembre 2026.
const SATELLITES_MIN: usize = 7;
/// Satellites fermés exigés sur chaque côté du triangle. À sept satellites corrigés, quatre
/// ne retire plus rien : un satellite corrigé est fermé sur les trois côtés.
const FERMES_COTE_MIN: usize = 4;

/// Pourquoi on ne sert pas cette époque.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Motif {
    /// Le point n'est dans aucun triangle. Servir serait extrapoler.
    HorsDuReseau,
    /// Le triangle qui contient le point a une fermeture non nulle.
    TriangleOuvert,
    /// Pas assez de satellites corrigés.
    TropPeuDeSatellites,
}

/// Ce que l'on publie, que l'on serve ou non.
#[derive(Debug, Clone, PartialEq)]
pub struct Qualite {
    pub interieur: bool,
    /// Le triangle retenu n'a aucune fermeture en échec à cette époque.
    pub ferme: bool,
    pub n_sat: usize,
    /// Minimum, sur les trois côtés, du nombre de satellites fermés.
    pub fermes_min: usize,
    pub sigma_iono_m: f64,
    pub sigma_nondisp_m: f64,
    /// Incertitude zénithale de la troposphère (m), pour le filtre du rover.
    pub sigma_tropo_m: f64,
    /// Refus pour codes L2 différents, sinon vide.
    pub raison: String,
    pub ancrage: Option<usize>,
    pub triangle: Option<usize>,
}

/// Servir, ou refuser en disant pourquoi.
#[derive(Debug, Clone)]
pub enum Decision {
    Sert(Synthese),
    Refuse { motif: Motif, qualite: Qualite },
}

/// Décide, sans encoder. `Sert` a alors des trames vides : l'appelant qui veut le flux passe
/// par [`servir`]. `None` si la demande est mal formée (tailles, position).
pub fn juger(core: &NetCore, epoch: &NetEpoch, demande: &Demande<'_>) -> Option<Decision> {
    if demande.coords.len() != core.stations.len() || demande.bases.len() != core.stations.len() {
        return None;
    }
    if !demande.position.iter().all(|v| v.is_finite()) {
        return None;
    }
    let champ = interpoler(
        core,
        epoch,
        demande.est_m,
        demande.nord_m,
        demande.coords,
        demande.methode,
    );
    let ferme = champ
        .triangle
        .is_some_and(|t| epoch.failures.iter().all(|f| f.triangle != t));
    let (sigma_iono_m, sigma_nondisp_m) =
        champ.satellites.iter().fold((0.0_f64, 0.0_f64), |a, s| {
            (a.0.max(s.sigma_iono_m), a.1.max(s.sigma_nondisp_m))
        });
    let mut qualite = Qualite {
        interieur: champ.interieur,
        ferme,
        n_sat: champ.satellites.len(),
        fermes_min: champ
            .triangle
            .map(|t| fermes_min(core, epoch, t))
            .unwrap_or(0),
        sigma_iono_m,
        sigma_nondisp_m,
        sigma_tropo_m: sigma_tropo(core, &champ, &demande.position),
        raison: String::new(),
        ancrage: champ.ancrage,
        triangle: champ.triangle,
    };
    // Dehors d'abord : un triangle ouvert ailleurs, ou même celui-ci, ne change pas le motif.
    if !champ.interieur {
        return Some(Decision::Refuse {
            motif: Motif::HorsDuReseau,
            qualite,
        });
    }
    if !ferme {
        return Some(Decision::Refuse {
            motif: Motif::TriangleOuvert,
            qualite,
        });
    }
    let mut faite = composer(core, epoch, demande);
    let n_sat = faite.as_ref().map(|s| s.n_sat).unwrap_or(0);
    qualite.n_sat = n_sat;
    if let Some(s) = faite.as_mut() {
        s.fermes_min = qualite.fermes_min;
    }
    if let Some(s) = faite.as_ref() {
        qualite.sigma_iono_m = s.sigma_iono_m;
        qualite.sigma_nondisp_m = s.sigma_nondisp_m;
    }
    if n_sat < SATELLITES_MIN || qualite.fermes_min < FERMES_COTE_MIN {
        if let Some(t) = champ.triangle {
            qualite.raison = raison_l2(core, t);
        }
        if qualite.raison.is_empty() {
            qualite.raison = format!(
                "{n_sat} satellites corrigés, minimum {} fermés par côté",
                qualite.fermes_min
            );
        }
        return Some(Decision::Refuse {
            motif: Motif::TropPeuDeSatellites,
            qualite,
        });
    }
    faite.map(Decision::Sert)
}

/// Décide de servir et, seulement dans ce cas, écrit les trames. Un refus n'avance pas
/// l'encodeur. `None` si la demande est mal formée ou si le 1005 ne tient pas dans une trame.
pub fn servir(
    core: &NetCore,
    epoch: &NetEpoch,
    demande: &Demande<'_>,
    encodeur: &mut Msm7Encoder,
) -> Option<Decision> {
    match juger(core, epoch, demande)? {
        Decision::Sert(mut faite) => {
            faite.rtcm = ecrire_rtcm(demande, &faite.epoch, encodeur)?;
            Some(Decision::Sert(faite))
        }
        refus => Some(refus),
    }
}

impl Decision {
    /// Indicateur publié dans les deux cas.
    pub fn qualite(&self) -> Qualite {
        match self {
            Decision::Sert(s) => Qualite {
                interieur: s.interieur,
                ferme: true,
                n_sat: s.n_sat,
                fermes_min: s.fermes_min,
                sigma_iono_m: s.sigma_iono_m,
                sigma_nondisp_m: s.sigma_nondisp_m,
                sigma_tropo_m: s.sigma_tropo_m,
                raison: String::new(),
                ancrage: Some(s.ancrage),
                triangle: s.triangle,
            },
            Decision::Refuse { qualite, .. } => qualite.clone(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_engine::eph::{EphSource, Ephemeris, KeplerEph};
    use gnss_engine::models::azimuth_elevation;
    use gnss_engine::sat::Sys;

    /// Orbite GPS plausible (demi-grand axe, inclinaison) ; `omega0` et `m0` varient d'un
    /// satellite à l'autre pour balayer des passages différents.
    fn kepler(prn: u8, toe: Epoch, omega0: f64, m0: f64, af0: f64) -> KeplerEph {
        KeplerEph {
            sat: Sat::new(Sys::Gps, prn),
            source: EphSource::GpsLnav,
            iode: 1,
            iodc: 1,
            toe,
            toc: toe,
            sqrt_a: 5_153.7,
            e: 0.01,
            i0: 0.96,
            omega0,
            omega: -0.5,
            m0,
            delta_n: 0.0,
            omega_dot: 0.0,
            idot: 0.0,
            cuc: 0.0,
            cus: 0.0,
            crc: 0.0,
            crs: 0.0,
            cic: 0.0,
            cis: 0.0,
            af0,
            af1: 0.0,
            af2: 0.0,
            tgd: [0.0; 2],
            ura_index: 0,
            health: 0,
            healthy: true,
        }
    }

    fn toulouse(est_km: f64) -> (V3, Geodetic) {
        let g0 = Geodetic {
            lat: 43.6_f64.to_radians(),
            lon: 1.4_f64.to_radians(),
            h: 150.0,
        };
        let p = gnss_engine::models::add(&g0.to_ecef(), &g0.from_enu(&[est_km * 1e3, 0.0, 0.0]));
        (p, Geodetic::from_ecef(&p))
    }

    /// L'écart d'enroulement entre le maître et un point à 30 km ne vaut que quelques
    /// millièmes de cycle et varie lentement. Chaque enroulement est pris dans sa valeur
    /// principale (±½ cycle) : quand l'un a franchi ±½ et pas encore l'autre, leur différence
    /// sautait d'un cycle entier, quelques époques, sur toutes les bandes du satellite, sans
    /// indicateur de saut. Le rover voyait un saut de cycle aller-retour.
    #[test]
    fn ecart_d_enroulement_continu_au_passage_de_la_coupure() {
        let (maitre, geo_m) = toulouse(0.0);
        let (point, geo_v) = toulouse(30.0);
        let t0 = Epoch::from_gps(2442, 3.0 * 86_400.0);
        let mut coupures = 0;
        let mut pire_saut: f64 = 0.0;
        let mut pire_ecart: f64 = 0.0;
        let mut secondes_fausses = 0;
        for k in 0..8u8 {
            let eph = kepler(k + 1, t0, 0.8 * k as f64, 0.7 * k as f64 + 0.3, 0.0);
            let mut avant: Option<(f64, f64)> = None;
            let mut t = t0.add_secs(-6.0 * 3600.0);
            while t.diff(t0) < 6.0 * 3600.0 {
                let pos = eph.position(t).0;
                let (_, el) = azimuth_elevation(&geo_m, &maitre, &pos);
                if el.to_degrees() < 10.0 {
                    avant = None;
                    t = t.add_secs(1.0);
                    continue;
                }
                let (sun, _) = sun_moon_ecef(t);
                let w_m = phase_windup(&maitre, &geo_m, &pos, &sun, None);
                let d = ecart_enroulement((&maitre, &geo_m, &pos), (&point, &geo_v, &pos), &sun);
                pire_ecart = pire_ecart.max(d.abs());
                if d.abs() > 0.5 {
                    secondes_fausses += 1;
                }
                if let Some((w_avant, d_avant)) = avant {
                    if (w_m - w_avant).abs() > 0.5 {
                        coupures += 1;
                    }
                    pire_saut = pire_saut.max((d - d_avant).abs());
                }
                avant = Some((w_m, d));
                t = t.add_secs(1.0);
            }
        }
        assert!(coupures > 0, "le banc doit franchir la coupure à ±½ cycle");
        assert!(
            pire_saut < 0.01 && pire_ecart < 0.05,
            "{coupures} coupures : saut {pire_saut:.3} cycle d'une seconde à l'autre, écart \
             {pire_ecart:.3}, {secondes_fausses} s décalées d'un cycle"
        );
    }

    /// Distance vraie : le signal reçu à `t_rx` (temps GPS) est parti à `t_rx − r/c`, quel que
    /// soit le biais d'horloge du satellite (il change l'heure affichée, pas sa position).
    fn portee_vraie(eph: &KeplerEph, t_rx: Epoch, rcv: &V3) -> f64 {
        let mut tau = 0.07;
        let mut r = 0.0;
        for _ in 0..10 {
            let pos = eph.position(t_rx - tau).0;
            r = geometric_range(rcv, &pos).0;
            tau = r / C;
        }
        r
    }

    /// L'écart de géométrie entre le maître et le point virtuel ne doit pas dépendre de
    /// l'horloge du satellite. `visee` retranchait ce biais du temps de trajet géométrique :
    /// chaque satellite était pris là où il était une fraction de milliseconde trop tôt
    /// (3,9 km/s × 0,8 ms ≈ 3 m le long de l'orbite), ce qui laisse dans l'écart maître-point
    /// un biais de quelques millimètres propre à chaque satellite.
    #[test]
    fn visee_independante_de_l_horloge_du_satellite() {
        let (maitre, _) = toulouse(0.0);
        let (point, _) = toulouse(30.0);
        let t0 = Epoch::from_gps(2442, 3.0 * 86_400.0);
        let mut pire: f64 = 0.0;
        let mut vus = 0;
        for k in 0..8u8 {
            let eph = kepler(k + 1, t0, 0.8 * k as f64, 0.7 * k as f64 + 0.3, 8.0e-4);
            let mut nav = NavStore::new();
            nav.insert(Ephemeris::Kepler(eph.clone()));
            let mut t = t0.add_secs(-3_600.0);
            while t.diff(t0) < 3_600.0 {
                let pos = eph.position(t).0;
                let geo_m = Geodetic::from_ecef(&maitre);
                let (_, el) = azimuth_elevation(&geo_m, &maitre, &pos);
                if el.to_degrees() > 10.0 {
                    let (rho_m, _) = visee(&nav, eph.sat, t, &maitre, 2.2e7).expect("maître");
                    let (rho_v, _) = visee(&nav, eph.sat, t, &point, rho_m).expect("point");
                    let vrai = portee_vraie(&eph, t, &point) - portee_vraie(&eph, t, &maitre);
                    pire = pire.max((rho_v - rho_m - vrai).abs());
                    vus += 1;
                }
                t = t.add_secs(60.0);
            }
        }
        assert!(vus > 100, "{vus}");
        assert!(
            pire < 1.0e-4,
            "écart maître-point faux de {:.2} mm",
            pire * 1e3
        );
    }

    /// Le nom court d'une base (quatre caractères) sert à motiver un refus : un nom accentué
    /// (« Orléans ») coupait un caractère en deux octets et faisait paniquer la réponse.
    #[test]
    fn nom_court_accentue_sans_panique() {
        assert_eq!(court("Orléans"), "Orlé");
        assert_eq!(court("SETE00FRA"), "SETE");
        assert_eq!(court("AB"), "AB");
    }
}
