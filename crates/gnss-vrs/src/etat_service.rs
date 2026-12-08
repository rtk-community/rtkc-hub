//! État du moteur réseau, lu par le back-office du hub (contrat 22,
//! `docs/contrat-api/22-etat-moteur-reseau.md`, schéma [`SCHEMA`]).
//!
//! Le moteur écrit un fichier, le hub le lit : rien ne remonte du hub vers le moteur. Ce module
//! ne décide rien. Il recopie ce que le cœur réseau, la surveillance des bases, la station témoin
//! et le service (VRS ou tuiles) ont déjà décidé, sans toucher à un seuil, à une décision ni à
//! une sortie RTCM.
//!
//! - [`Suivi`] garde ce qu'une époque ne dit pas à elle seule : depuis quand une base, une
//!   liaison ou un témoin est dans son état, la raison d'une mise de côté, la position proposée ;
//! - [`Ecrivain`] écrit le fichier par remplacement atomique ([`ecrire_atomique`]) toutes les
//!   `--etat-cadence-s` secondes, et tout de suite quand la liste des bases mises de côté ou des
//!   zones retirées change ;
//! - [`borner`] coupe la liste des rovers au-delà de [`TAILLE_MAX_OCTETS`] (`rovers_tronques`).
//!
//! **Données personnelles** : aucune adresse IP, aucun nom d'utilisateur, aucune position de
//! rover. Un rover est un identifiant de session tiré au hasard ([`session_au_hasard`]) et le
//! numéro de sa tuile ; le fichier ne garde rien d'une session finie.
//!
//! **Heures** : `ecrit_le` et `moteur.demarre_le` sont l'heure du PC ; `epoque` et tous les
//! `depuis` sont l'heure des données (UTC). En direct elles ne diffèrent que du délai de la
//! chaîne ; en rejeu accéléré ou en démonstration elles peuvent s'écarter beaucoup.

use std::collections::{BTreeMap, BTreeSet};
use std::fs::{File, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use gnss_engine::bases::{EvenementBase, SurveillanceBases};
use gnss_engine::models::{norm, Geodetic, V3};
use gnss_engine::netrtk::{NetCore, NetEpoch};
use gnss_engine::time::{civil_from_days, Epoch, DAY_S};
use serde::{Deserialize, Serialize};

use crate::geometrie::{coordonnees, dans_le_triangle, poids_barycentriques, Plan};
use crate::tuiles::{Envoi, Refus, ServiceTuiles};

/// Version du schéma. Une évolution incompatible change le numéro. Les champs ajoutés depuis la
/// première version (`raison_code`, `position_proposee.repere`…, `temoins[].lat`/`lon`,
/// `reglages.tuiles`, `tuiles[].sommets`) sont **additifs** : le numéro ne change pas, un lecteur
/// qui ignore les champs inconnus lit toujours le fichier, et ces types lisent un fichier qui ne
/// les a pas (`Option` à `None`, liste vide).
pub const SCHEMA: &str = "rtkc.reseau.etat/1";
/// Taille maximale du fichier (octets) : au-delà, la liste des rovers est coupée.
pub const TAILLE_MAX_OCTETS: usize = 4 * 1024 * 1024;
/// Écriture régulière : toutes les 10 s par défaut, réglable de 2 à 60 s.
pub const CADENCE_DEFAUT_S: u64 = 10;
pub const CADENCE_MIN_S: u64 = 2;
pub const CADENCE_MAX_S: u64 = 60;
/// Une liaison est dite fixée quand au moins ce nombre de satellites y ont leur entier de voie
/// étroite à l'époque : le seuil du cœur pour sa première fixation (`LinkStats::first_nl_s`).
pub const SATELLITES_LIAISON_FIXEE: usize = 4;

// ---------------------------------------------------------------------------------------------
// Le fichier (schéma rtkc.reseau.etat/1)
// ---------------------------------------------------------------------------------------------

/// Le contenu du fichier, champ pour champ comme le contrat 22.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct EtatReseau {
    pub schema: String,
    pub moteur: Moteur,
    pub ecrit_le: String,
    /// Dernière époque calculée par le cœur ; `null` tant qu'il n'y en a aucune.
    pub epoque: Option<String>,
    /// Intervalle entre deux époques du réseau (s) ; `null` tant qu'il n'est pas connu.
    pub cadence_s: Option<u64>,
    pub reglages: ReglagesEtat,
    pub bases: Vec<BaseEtat>,
    pub liaisons: Vec<LiaisonEtat>,
    pub triangles: Vec<TriangleEtat>,
    pub temoins: Vec<TemoinEtat>,
    pub tuiles: Vec<TuileEtat>,
    pub rovers: Vec<RoverEtat>,
    pub rovers_tronques: u64,
    pub charge: Charge,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Moteur {
    pub nom: String,
    pub version: String,
    pub demarre_le: String,
}

/// Ce que sert le moteur.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum Mode {
    /// Une station virtuelle par rover, à sa position.
    #[serde(rename = "vrs")]
    Vrs,
    /// Une station virtuelle par tuile.
    #[serde(rename = "tuiles")]
    Tuiles,
    /// Les deux à la fois (deux écoutes).
    #[serde(rename = "vrs+tuiles")]
    VrsTuiles,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct ReglagesEtat {
    pub mode: Mode,
    /// Rayon de la tuile hexagonale (km, centre-sommet) ; `null` pour la grille de 0,05°.
    pub tuile_km: Option<f64>,
    /// Écart prévu maximal avant une station personnelle (cm) ; `null` sans contrôle de pente.
    pub pente_max_cm: Option<f64>,
    /// Temps sans époque valide avant de rendre un rover au caster (s) ; `null` si le service
    /// n'a pas ce réglage.
    pub refus_avant_renvoi_s: Option<f64>,
    /// Géométrie des tuiles que le moteur utilise vraiment (ajout additif ; `null` : aucune).
    #[serde(default)]
    pub tuiles: Option<GeometrieTuiles>,
}

/// Forme d'une tuile, valeurs fermées.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum FormeTuile {
    /// Hexagone régulier du VBS RTK Community (`tuiles charge --mode tuiles`), sur le plan tangent à
    /// l'origine du pavage.
    Hexagone,
    /// Case de la grille en degrés (0,05° de côté en latitude et en longitude).
    Carre,
}

/// Géométrie des tuiles (`reglages.tuiles`).
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct GeometrieTuiles {
    pub forme: FormeTuile,
    /// Hexagone : rayon centre-sommet (km). `null` pour la grille en degrés, dont la taille en km
    /// dépend de la latitude.
    pub taille_km: Option<f64>,
    /// Grille en degrés : côté de la case (degrés de latitude et de longitude). `null` pour
    /// l'hexagone.
    pub taille_deg: Option<f64>,
    /// Rotation de la tuile (degrés, sens des aiguilles d'une montre) par rapport à sa position
    /// de référence : hexagone un sommet au nord, case côtés nord-sud et est-ouest. Toujours 0
    /// aujourd'hui.
    pub orientation_deg: f64,
}

/// Arrondi des sommets des tuiles : 1e-5 degré (environ 1 m).
const DECIMALES_SOMMETS: i32 = 5;

/// La grille de 0,05° du service en continu et de `gnss-vrs ecoute|simule`.
pub fn geometrie_grille_degres() -> GeometrieTuiles {
    GeometrieTuiles {
        forme: FormeTuile::Carre,
        taille_km: None,
        taille_deg: Some(crate::service::TUILE_DEG),
        orientation_deg: 0.0,
    }
}

/// Sommets d'une case de la grille en degrés de centre (`lat`, `lon`) : nord-ouest, nord-est,
/// sud-est, sud-ouest (sens des aiguilles d'une montre), arrondis à 1e-5 degré.
pub fn sommets_grille_degres(lat: f64, lon: f64) -> Vec<[f64; 2]> {
    let d = crate::service::TUILE_DEG / 2.0;
    [(d, -d), (d, d), (-d, d), (-d, -d)]
        .iter()
        .map(|(dlat, dlon)| {
            [
                arrondi(lat + dlat, DECIMALES_SOMMETS),
                arrondi(lon + dlon, DECIMALES_SOMMETS),
            ]
        })
        .collect()
}

/// État d'une base, valeurs fermées.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EtatBase {
    EnService,
    MiseDeCote,
    SuiviPerdu,
    HorsReseau,
    Muette,
}

/// Code fermé de la raison d'une base (`bases[].raison_code`), à côté du texte français.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum RaisonBase {
    /// `mise_de_cote` : déplacement confirmé, vu par ses voisines.
    DeplacementVu,
    /// `mise_de_cote` : nouvelle position stable, proposée à l'administrateur.
    PositionProposee,
    /// `mise_de_cote` : nouvelle position appliquée d'office, réintégration après le calme.
    PositionAppliquee,
    /// `mise_de_cote` : revenue à sa position déclarée, réintégration après le calme.
    Revenue,
    /// `mise_de_cote` : tenue de côté par la surveillance sans événement noté par l'état.
    MiseDeCote,
    /// `suivi_perdu` : liaisons défixées ou muettes, décision de l'administrateur.
    SuiviPerdu,
    /// `hors_reseau` : station déclarée de surveillance seulement.
    StationSurveillance,
    /// `hors_reseau` : toutes ses liaisons sont de surveillance seulement.
    LiaisonSurveillance,
    /// `hors_reseau` : dans aucun triangle du maillage.
    HorsMaillage,
    /// `muette` : aucune mesure reçue récemment.
    Muette,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct BaseEtat {
    pub nom: String,
    pub lat: f64,
    pub lon: f64,
    pub dans_le_reseau: bool,
    pub etat: EtatBase,
    pub raison: Option<String>,
    /// Code fermé de `raison` (ajout additif) ; `null` exactement quand `raison` l'est.
    #[serde(default)]
    pub raison_code: Option<RaisonBase>,
    pub depuis: String,
    pub liaisons: usize,
    pub liaisons_fixees: usize,
    pub position_proposee: Option<PositionProposee>,
}

/// Repère des coordonnées du moteur, valeurs fermées.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum RepereCoordonnees {
    /// Celui de la position déclarée de la base (message RTCM 1005/1006 qu'elle diffuse, ou
    /// SINEX du jour dans le jumeau), sans aucune transformation : le moteur ne connaît pas son
    /// nom (le champ ITRF du 1005 n'est pas lu), le hub si (repère déclaré de la base).
    Declare,
}

/// Point de l'antenne auquel se rapportent les coordonnées, valeurs fermées.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PointAntenne {
    /// Point de référence de l'antenne (ARP), celui du message 1005 : le repère d'une base du
    /// cœur (`NetStation::marker`, `arp_enu` nul dans `gnss-vrs`).
    Arp,
    /// Centre de phase L1 (aucune commande de `gnss-vrs` ne l'écrit aujourd'hui).
    CentrePhaseL1,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct PositionProposee {
    pub lat: f64,
    pub lon: f64,
    pub h: f64,
    /// Longueur du saut en trois dimensions (cm).
    pub ecart_cm: f64,
    /// Repère de `lat`, `lon`, `h` (ajout additif).
    #[serde(default)]
    pub repere: Option<RepereCoordonnees>,
    /// Point de l'antenne de `lat`, `lon`, `h` (ajout additif).
    #[serde(default)]
    pub point: Option<PointAntenne>,
    /// Saut en plan (cm, positif ; ajout additif).
    #[serde(default)]
    pub ecart_plan_cm: Option<f64>,
    /// Saut vertical (cm, signé : positif vers le haut ; ajout additif).
    #[serde(default)]
    pub ecart_h_cm: Option<f64>,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct LiaisonEtat {
    pub a: String,
    pub b: String,
    pub km: f64,
    pub fixee: bool,
    pub satellites_fixes: usize,
    pub depuis: String,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct TriangleEtat {
    pub bases: Vec<String>,
    pub ferme: bool,
    pub ecart_max_cycles: Option<f64>,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct TemoinEtat {
    pub nom: String,
    /// Position de la station témoin (degrés, celle de son message 1005 ; ajout additif) :
    /// `null` tant qu'elle n'est pas reçue. Le témoin n'est pas une base du réseau.
    #[serde(default)]
    pub lat: Option<f64>,
    #[serde(default)]
    pub lon: Option<f64>,
    pub zone_retiree: bool,
    pub ecart_cm: Option<f64>,
    pub depuis: String,
}

/// Règle d'une tuile ou d'un rover, valeurs fermées (celles de l'en-tête `X-VBS-Rule`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Default, Serialize, Deserialize)]
pub enum Regle {
    #[default]
    #[serde(rename = "OK")]
    Ok,
    #[serde(rename = "BASE")]
    Base,
    #[serde(rename = "TEMOIN")]
    Temoin,
    #[serde(rename = "PEU")]
    Peu,
    #[serde(rename = "HORS")]
    Hors,
    #[serde(rename = "PENTE")]
    Pente,
    #[serde(rename = "OUVERT")]
    Ouvert,
}

impl Regle {
    /// La règle d'un en-tête `X-VBS-Rule` (`VRS` ou `SERT` : servi). `None` pour une règle qui
    /// n'a pas sa place dans l'état (`VIDE`, `CHEMIN` : le rover n'a jamais été servi).
    pub fn de_texte(regle: &str) -> Option<Regle> {
        Some(match regle {
            "VRS" | "SERT" | "OK" => Regle::Ok,
            "BASE" => Regle::Base,
            "TEMOIN" => Regle::Temoin,
            "PEU" => Regle::Peu,
            "HORS" => Regle::Hors,
            "PENTE" => Regle::Pente,
            "OUVERT" => Regle::Ouvert,
            _ => return None,
        })
    }

    pub fn de_refus(r: Refus) -> Regle {
        match r {
            Refus::Hors => Regle::Hors,
            Refus::Ouvert => Regle::Ouvert,
            Refus::Peu => Regle::Peu,
            Refus::Base => Regle::Base,
            Refus::Temoin => Regle::Temoin,
            Refus::Pente => Regle::Pente,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct TuileEtat {
    pub id: u16,
    pub lat: f64,
    pub lon: f64,
    pub servie: bool,
    pub regle: Regle,
    pub bases: Vec<String>,
    pub pente_cm: Option<f64>,
    pub abonnes: usize,
    /// Sommets `[lat, lon]` (degrés, arrondis à 1e-5) dans le sens des aiguilles d'une montre,
    /// polygone non refermé : 6 pour un hexagone, 4 pour une case (ajout additif ; vide dans un
    /// fichier qui ne l'a pas).
    #[serde(default)]
    pub sommets: Vec<[f64; 2]>,
}

/// Comment le rover demande sa station virtuelle.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ModeRover {
    /// À sa position (écoute `--ecoute`).
    Vrs,
    /// Par tuile (écoute `--ecoute-tuile`, `gnss-vrs ecoute`, service par tuiles).
    Vbs,
}

/// Ce qui sert le rover, valeurs fermées.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ServiPar {
    Tuile,
    Personnelle,
    BaseProche,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct RoverEtat {
    pub session: String,
    pub mode: ModeRover,
    pub tuile: Option<u16>,
    pub regle: Regle,
    pub servi_par: ServiPar,
    pub depuis: String,
    pub fixe_annonce: Option<bool>,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Charge {
    pub rovers: usize,
    pub flux_tuiles: usize,
    pub flux_personnels: usize,
    pub cpu_ms_par_s: Option<f64>,
    pub memoire_mio: Option<f64>,
}

// ---------------------------------------------------------------------------------------------
// Heures, arrondis, hasard
// ---------------------------------------------------------------------------------------------

/// `AAAA-MM-JJTHH:MM:SSZ` d'un instant en secondes Unix UTC.
pub fn iso_utc(unix_s: i64) -> String {
    let (a, m, j) = civil_from_days(unix_s.div_euclid(DAY_S));
    let s = unix_s.rem_euclid(DAY_S);
    format!(
        "{a:04}-{m:02}-{j:02}T{:02}:{:02}:{:02}Z",
        s / 3600,
        s % 3600 / 60,
        s % 60
    )
}

/// Heure du PC (s Unix UTC).
pub fn maintenant_unix() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}

/// Une époque GNSS en secondes Unix UTC.
pub fn unix_de(t: Epoch) -> i64 {
    t.to_unix_utc().round() as i64
}

fn arrondi(x: f64, decimales: i32) -> f64 {
    let f = 10f64.powi(decimales);
    (x * f).round() / f
}

/// Identifiant de session d'un rover : `r-` et 8 chiffres hexadécimaux tirés au hasard (système,
/// sinon la graine aléatoire de la bibliothèque standard). Rien ne le relie à l'adresse, au nom
/// ni à la position du rover.
pub fn session_au_hasard() -> String {
    let mut octets = [0u8; 4];
    let lu = File::open("/dev/urandom")
        .and_then(|mut f| f.read_exact(&mut octets))
        .is_ok();
    let n = if lu {
        u32::from_le_bytes(octets)
    } else {
        use std::hash::{BuildHasher, Hasher};
        let mut h = std::collections::hash_map::RandomState::new().build_hasher();
        h.write_u128(
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map(|d| d.as_nanos())
                .unwrap_or(0),
        );
        h.finish() as u32
    };
    format!("r-{n:08x}")
}

/// Une session qui n'est pas déjà dans `prises`.
pub fn session_nouvelle<'a>(prises: impl Iterator<Item = &'a str> + Clone) -> String {
    loop {
        let s = session_au_hasard();
        if !prises.clone().any(|p| p == s) {
            return s;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Suivi : ce que l'état garde d'une époque à l'autre
// ---------------------------------------------------------------------------------------------

/// Base mise de côté par la surveillance des bases : ce que ses événements ont dit.
#[derive(Debug, Clone, PartialEq)]
struct Cote {
    perdu: bool,
    raison: String,
    code: RaisonBase,
    depuis: i64,
    proposee: Option<PositionProposee>,
}

#[derive(Debug, Clone, Default)]
struct SuiviBase {
    cote: Option<Cote>,
    vu: Option<(EtatBase, i64)>,
}

/// Ce que le réseau donne à l'état, à une époque.
pub struct EntreeReseau<'a> {
    pub core: &'a NetCore,
    /// Dernière époque calculée, s'il y en a une.
    pub epoch: Option<&'a NetEpoch>,
    pub surveillance: Option<&'a SurveillanceBases>,
    /// Par station du cœur : vrai si la base n'a rien livré récemment.
    pub muettes: &'a [bool],
    /// Heure de l'époque (s Unix UTC).
    pub t: i64,
}

/// Bases, liaisons et triangles d'une époque.
pub struct EtatMaillage {
    pub bases: Vec<BaseEtat>,
    pub liaisons: Vec<LiaisonEtat>,
    pub triangles: Vec<TriangleEtat>,
}

/// Ce que l'état garde d'une époque à l'autre.
pub struct Suivi {
    demarre_le: i64,
    bases: BTreeMap<String, SuiviBase>,
    liaisons: BTreeMap<(String, String), (bool, i64)>,
    temoins: BTreeMap<String, (bool, i64)>,
    /// Dernière mesure du temps de calcul : instant du PC, secondes de calcul du processus.
    cpu: Option<(Instant, f64)>,
}

impl Default for Suivi {
    fn default() -> Self {
        Self::nouveau()
    }
}

/// Rend `depuis` pour une valeur suivie : inchangé si la valeur est la même, `t` sinon.
fn changement<K: Ord, V: PartialEq + Copy>(
    m: &mut BTreeMap<K, (V, i64)>,
    k: K,
    v: V,
    t: i64,
) -> i64 {
    match m.get(&k) {
        Some((avant, depuis)) if *avant == v => *depuis,
        _ => {
            m.insert(k, (v, t));
            t
        }
    }
}

impl Suivi {
    pub fn nouveau() -> Self {
        Suivi {
            demarre_le: maintenant_unix(),
            bases: BTreeMap::new(),
            liaisons: BTreeMap::new(),
            temoins: BTreeMap::new(),
            cpu: temps_cpu_s().map(|s| (Instant::now(), s)),
        }
    }

    /// En-tête du fichier : schéma, moteur, heure d'écriture.
    pub fn moteur(&self) -> Moteur {
        Moteur {
            nom: "gnss-vrs".into(),
            version: env!("CARGO_PKG_VERSION").into(),
            demarre_le: iso_utc(self.demarre_le),
        }
    }

    /// Un événement de la surveillance des bases (`noms` : noms des stations du cœur ;
    /// `auto` : la nouvelle position est appliquée d'office, comme dans le jumeau).
    pub fn noter_base(&mut self, e: &EvenementBase, noms: &[String], auto: bool) {
        let base = match e {
            EvenementBase::Ecartee { base, .. }
            | EvenementBase::Revenue { base, .. }
            | EvenementBase::NouvellePosition { base, .. }
            | EvenementBase::Reintegree { base, .. }
            | EvenementBase::SuiviPerdu { base, .. } => *base,
        };
        let Some(nom) = noms.get(base) else {
            return;
        };
        let suivi = self.bases.entry(nom.clone()).or_default();
        match e {
            EvenementBase::Ecartee { t, saut_m, .. } => {
                suivi.cote = Some(Cote {
                    perdu: false,
                    raison: format!(
                        "déplacement de {:.0} cm vu par ses voisines",
                        norm(saut_m) * 100.0
                    ),
                    code: RaisonBase::DeplacementVu,
                    depuis: unix_de(*t),
                    proposee: None,
                });
            }
            EvenementBase::SuiviPerdu { t, .. } => {
                let c = suivi.cote.get_or_insert(Cote {
                    perdu: true,
                    raison: String::new(),
                    code: RaisonBase::SuiviPerdu,
                    depuis: unix_de(*t),
                    proposee: None,
                });
                c.perdu = true;
                c.depuis = unix_de(*t);
                c.raison =
                    "plus suivie (liaisons défixées ou muettes) : décision de l'administrateur"
                        .into();
                c.code = RaisonBase::SuiviPerdu;
            }
            EvenementBase::NouvellePosition {
                t, saut_m, repere, ..
            } => {
                let c = suivi.cote.get_or_insert(Cote {
                    perdu: false,
                    raison: String::new(),
                    code: RaisonBase::MiseDeCote,
                    depuis: unix_de(*t),
                    proposee: None,
                });
                if auto {
                    c.raison = "nouvelle position appliquée, réintégration après le calme".into();
                    c.code = RaisonBase::PositionAppliquee;
                    c.proposee = None;
                } else {
                    let g = Geodetic::from_ecef(repere);
                    c.raison = "nouvelle position stable, proposée à l'administrateur".into();
                    c.code = RaisonBase::PositionProposee;
                    c.proposee = Some(PositionProposee {
                        lat: arrondi(g.lat.to_degrees(), 8),
                        lon: arrondi(g.lon.to_degrees(), 8),
                        h: arrondi(g.h, 3),
                        ecart_cm: arrondi(norm(saut_m) * 100.0, 1),
                        // Position déclarée plus le saut (`EvenementBase::NouvellePosition`) :
                        // même repère et même point que la position déclarée.
                        repere: Some(RepereCoordonnees::Declare),
                        point: Some(PointAntenne::Arp),
                        ecart_plan_cm: Some(arrondi(saut_m[0].hypot(saut_m[1]) * 100.0, 1)),
                        ecart_h_cm: Some(arrondi(saut_m[2] * 100.0, 1)),
                    });
                }
            }
            EvenementBase::Revenue { t, .. } => {
                let c = suivi.cote.get_or_insert(Cote {
                    perdu: false,
                    raison: String::new(),
                    code: RaisonBase::MiseDeCote,
                    depuis: unix_de(*t),
                    proposee: None,
                });
                c.raison = "revenue à sa position déclarée, réintégration après le calme".into();
                c.code = RaisonBase::Revenue;
                c.proposee = None;
            }
            EvenementBase::Reintegree { .. } => suivi.cote = None,
        }
    }

    /// Bases, liaisons et triangles du cœur à cette époque.
    pub fn maillage(&mut self, e: &EntreeReseau<'_>) -> EtatMaillage {
        let core = e.core;
        let nom = |i: usize| {
            core.stations
                .get(i)
                .map_or_else(|| format!("#{i}"), |s| s.name.clone())
        };
        let par_lien: BTreeMap<usize, usize> = e
            .epoch
            .map(|ep| ep.links.iter().map(|l| (l.link, l.n_nl)).collect())
            .unwrap_or_default();
        let mut fixee = vec![false; core.links.len()];
        let mut liaisons = Vec::with_capacity(core.links.len());
        for (i, l) in core.links.iter().enumerate() {
            let n = par_lien.get(&i).copied().unwrap_or(0);
            let f = n >= SATELLITES_LIAISON_FIXEE;
            fixee[i] = f;
            let (a, b) = (nom(l.a), nom(l.b));
            let depuis = changement(&mut self.liaisons, (a.clone(), b.clone()), f, e.t);
            liaisons.push(LiaisonEtat {
                a,
                b,
                km: arrondi(l.len_m / 1000.0, 1),
                fixee: f,
                satellites_fixes: n,
                depuis: iso_utc(depuis),
            });
        }

        let mut dans = vec![false; core.stations.len()];
        let mut triangles = Vec::with_capacity(core.triangles.len());
        for (k, tri) in core.triangles.iter().enumerate() {
            for s in tri.stations {
                if let Some(d) = dans.get_mut(s) {
                    *d = true;
                }
            }
            let pire = e.epoch.and_then(|ep| {
                ep.failures
                    .iter()
                    .filter(|f| f.triangle == k)
                    .map(|f| f.misclosure.unsigned_abs())
                    .max()
            });
            let tous_fixes = tri
                .links
                .iter()
                .all(|(l, _)| fixee.get(*l).copied().unwrap_or(false));
            let (ferme, ecart) = match pire {
                Some(p) => (false, Some(p as f64)),
                None if tous_fixes && e.epoch.is_some() => (true, Some(0.0)),
                None => (false, None),
            };
            triangles.push(TriangleEtat {
                bases: tri.stations.iter().map(|s| nom(*s)).collect(),
                ferme,
                ecart_max_cycles: ecart,
            });
        }

        let mut bases = Vec::with_capacity(core.stations.len());
        for (i, st) in core.stations.iter().enumerate() {
            let g = Geodetic::from_ecef(&st.marker);
            let liens: Vec<usize> = core
                .links
                .iter()
                .enumerate()
                .filter(|(_, l)| l.a == i || l.b == i)
                .map(|(k, _)| k)
                .collect();
            let fixes = liens.iter().filter(|k| fixee[**k]).count();
            let ecartee = e.surveillance.is_some_and(|s| s.ecartee(i));
            let suivi = self.bases.entry(st.name.clone()).or_default();
            if !ecartee {
                // Le cœur a le dernier mot : une base qu'il ne tient pas de côté est en service,
                // quoi qu'aient dit les événements.
                suivi.cote = None;
            }
            let (etat, raison, quand, proposee) = if ecartee {
                match &suivi.cote {
                    Some(c) if c.perdu => (
                        EtatBase::SuiviPerdu,
                        Some((c.raison.clone(), c.code)),
                        Some(c.depuis),
                        None,
                    ),
                    Some(c) => (
                        EtatBase::MiseDeCote,
                        Some((c.raison.clone(), c.code)),
                        Some(c.depuis),
                        c.proposee.clone(),
                    ),
                    None => (
                        EtatBase::MiseDeCote,
                        Some((
                            "mise de côté par la surveillance des bases".into(),
                            RaisonBase::MiseDeCote,
                        )),
                        None,
                        None,
                    ),
                }
            } else if !dans[i] {
                let (raison, code) = if core.cfg.surveillance_only.contains(&st.name) {
                    (
                        "station de surveillance seulement",
                        RaisonBase::StationSurveillance,
                    )
                } else if !liens.is_empty()
                    && liens.iter().all(|k| core.links[*k].surveillance_only)
                {
                    (
                        "liaison de surveillance seulement",
                        RaisonBase::LiaisonSurveillance,
                    )
                } else {
                    ("dans aucun triangle du maillage", RaisonBase::HorsMaillage)
                };
                (
                    EtatBase::HorsReseau,
                    Some((raison.into(), code)),
                    None,
                    None,
                )
            } else if e.muettes.get(i).copied().unwrap_or(false) {
                (
                    EtatBase::Muette,
                    Some(("aucune mesure reçue récemment".into(), RaisonBase::Muette)),
                    None,
                    None,
                )
            } else {
                (EtatBase::EnService, None, None, None)
            };
            let (raison, raison_code) = raison.unzip();
            let depuis = match suivi.vu {
                Some((avant, d)) if avant == etat => d,
                _ => quand.unwrap_or(e.t),
            };
            suivi.vu = Some((etat, depuis));
            bases.push(BaseEtat {
                nom: st.name.clone(),
                lat: arrondi(g.lat.to_degrees(), 6),
                lon: arrondi(g.lon.to_degrees(), 6),
                dans_le_reseau: dans[i],
                etat,
                raison,
                raison_code,
                depuis: iso_utc(depuis),
                liaisons: liens.len(),
                liaisons_fixees: fixes,
                position_proposee: proposee,
            });
        }
        EtatMaillage {
            bases,
            liaisons,
            triangles,
        }
    }

    /// Voit une époque sans rien écrire : les `depuis` restent à l'époque près entre deux
    /// écritures.
    pub fn observer(&mut self, e: &EntreeReseau<'_>) {
        let _ = self.maillage(e);
    }

    /// Une station témoin : position (ECEF, celle de son 1005, si elle est reçue), zone retirée
    /// ou non, dernier écart fixé (m).
    pub fn temoin(
        &mut self,
        nom: &str,
        position: Option<&V3>,
        zone_retiree: bool,
        ecart_m: Option<f64>,
        t: i64,
    ) -> TemoinEtat {
        let depuis = changement(&mut self.temoins, nom.to_string(), zone_retiree, t);
        let g = position.map(Geodetic::from_ecef);
        TemoinEtat {
            nom: nom.to_string(),
            lat: g.map(|g| arrondi(g.lat.to_degrees(), 6)),
            lon: g.map(|g| arrondi(g.lon.to_degrees(), 6)),
            zone_retiree,
            ecart_cm: ecart_m.map(|e| arrondi(e * 100.0, 1)),
            depuis: iso_utc(depuis),
        }
    }

    /// Charge du processus : temps de calcul depuis la mesure précédente (ms par seconde) et
    /// mémoire résidente (Mio), lus dans `/proc` (`null` ailleurs que sous Linux).
    pub fn charge(&mut self, rovers: usize, flux_tuiles: usize, flux_personnels: usize) -> Charge {
        let maintenant = temps_cpu_s().map(|s| (Instant::now(), s));
        let cpu = match (self.cpu, maintenant) {
            (Some((i0, c0)), Some((i1, c1))) => {
                let mur = i1.duration_since(i0).as_secs_f64();
                (mur > 0.0).then(|| arrondi((c1 - c0).max(0.0) * 1000.0 / mur, 1))
            }
            _ => None,
        };
        if maintenant.is_some() {
            self.cpu = maintenant;
        }
        Charge {
            rovers,
            flux_tuiles,
            flux_personnels,
            cpu_ms_par_s: cpu,
            memoire_mio: memoire_mio().map(|m| arrondi(m, 1)),
        }
    }

    /// Un état sans réseau ni rover, heure d'écriture comprise : l'appelant le remplit.
    pub fn etat(
        &self,
        epoque: Option<i64>,
        reglages: ReglagesEtat,
        maillage: EtatMaillage,
    ) -> EtatReseau {
        EtatReseau {
            schema: SCHEMA.into(),
            moteur: self.moteur(),
            ecrit_le: iso_utc(maintenant_unix()),
            epoque: epoque.map(iso_utc),
            cadence_s: None,
            reglages,
            bases: maillage.bases,
            liaisons: maillage.liaisons,
            triangles: maillage.triangles,
            temoins: Vec::new(),
            tuiles: Vec::new(),
            rovers: Vec::new(),
            rovers_tronques: 0,
            charge: Charge {
                rovers: 0,
                flux_tuiles: 0,
                flux_personnels: 0,
                cpu_ms_par_s: None,
                memoire_mio: None,
            },
        }
    }
}

impl EtatMaillage {
    pub fn vide() -> Self {
        EtatMaillage {
            bases: Vec::new(),
            liaisons: Vec::new(),
            triangles: Vec::new(),
        }
    }
}

/// Temps de calcul du processus (s), utilisateur et système, d'après `/proc/self/stat`.
/// L'unité du noyau (`USER_HZ`) vaut 100 sur Linux x86 et ARM.
fn temps_cpu_s() -> Option<f64> {
    let s = std::fs::read_to_string("/proc/self/stat").ok()?;
    // Le nom du programme est entre parenthèses et peut contenir des espaces.
    let apres = &s[s.rfind(')')? + 1..];
    let champs: Vec<&str> = apres.split_whitespace().collect();
    // Après la parenthèse : état (3), … utime (14), stime (15) dans la numérotation de proc(5).
    let utime: f64 = champs.get(11)?.parse().ok()?;
    let stime: f64 = champs.get(12)?.parse().ok()?;
    Some((utime + stime) / 100.0)
}

/// Mémoire résidente du processus (Mio), d'après `/proc/self/status`.
fn memoire_mio() -> Option<f64> {
    let s = std::fs::read_to_string("/proc/self/status").ok()?;
    let ligne = s.lines().find(|l| l.starts_with("VmRSS:"))?;
    let ko: f64 = ligne.split_whitespace().nth(1)?.parse().ok()?;
    Some(ko / 1024.0)
}

// ---------------------------------------------------------------------------------------------
// Rovers et tuiles
// ---------------------------------------------------------------------------------------------

/// Un rover tel que le service le voit, sans rien de personnel.
#[derive(Debug, Clone, PartialEq)]
pub struct RoverVu {
    pub session: String,
    pub mode: ModeRover,
    /// Tuile (identifiant RTCM) et son centre (degrés) : la seule position gardée.
    pub tuile: Option<(u16, f64, f64)>,
    pub regle: Regle,
    pub servi_par: ServiPar,
    /// Une époque lui a été envoyée à la dernière époque.
    pub servi: bool,
    /// Début de la session (s Unix UTC, heure des données).
    pub depuis: i64,
    pub fixe_annonce: Option<bool>,
    /// Triangle du cœur qui a décidé, s'il est connu.
    pub triangle: Option<usize>,
}

/// Les rovers du fichier, triés par session.
pub fn rovers_etat(rovers: &[RoverVu]) -> Vec<RoverEtat> {
    let mut v: Vec<RoverEtat> = rovers
        .iter()
        .map(|r| RoverEtat {
            session: r.session.clone(),
            mode: r.mode,
            tuile: r.tuile.map(|t| t.0),
            regle: r.regle,
            servi_par: r.servi_par,
            depuis: iso_utc(r.depuis),
            fixe_annonce: r.fixe_annonce,
        })
        .collect();
    v.sort_by(|a, b| a.session.cmp(&b.session));
    v
}

/// Tuiles de la grille de 0,05° occupées par des rovers servis par tuile : servie si au moins un
/// de ses rovers a reçu l'époque, règle du premier refus sinon. Pas de contrôle de pente sur
/// cette grille : `pente_cm` est `null`. Sommets : les quatre coins de la case
/// ([`sommets_grille_degres`]).
pub fn tuiles_des_rovers(rovers: &[RoverVu], core: Option<&NetCore>) -> Vec<TuileEtat> {
    let mut par_tuile: BTreeMap<u16, Vec<&RoverVu>> = BTreeMap::new();
    for r in rovers.iter().filter(|r| r.mode == ModeRover::Vbs) {
        if let Some((id, _, _)) = r.tuile {
            par_tuile.entry(id).or_default().push(r);
        }
    }
    par_tuile
        .into_iter()
        .filter_map(|(id, rs)| {
            let premier = rs.first()?;
            let (_, lat, lon) = premier.tuile?;
            let servie = rs.iter().any(|r| r.servi);
            let regle = if servie {
                Regle::Ok
            } else {
                rs.iter().map(|r| r.regle).min().unwrap_or(Regle::Hors)
            };
            let bases = rs
                .iter()
                .find_map(|r| r.triangle)
                .and_then(|t| noms_du_triangle(core?, t))
                .unwrap_or_default();
            Some(TuileEtat {
                id,
                lat: arrondi(lat, 4),
                lon: arrondi(lon, 4),
                servie,
                regle,
                bases,
                pente_cm: None,
                abonnes: rs.len(),
                sommets: sommets_grille_degres(lat, lon),
            })
        })
        .collect()
}

fn noms_du_triangle(core: &NetCore, t: usize) -> Option<Vec<String>> {
    let tri = core.triangles.get(t)?;
    tri.stations
        .iter()
        .map(|s| core.stations.get(*s).map(|x| x.name.clone()))
        .collect()
}

/// Sessions des rovers du service par tuiles : identifiant interne → session tirée au hasard et
/// début. Une session finie est oubliée.
#[derive(Debug, Default)]
pub struct Sessions {
    par_id: BTreeMap<u64, (String, i64)>,
}

impl Sessions {
    pub fn session(&mut self, id: u64, t: i64) -> (String, i64) {
        if let Some(s) = self.par_id.get(&id) {
            return s.clone();
        }
        let s = session_nouvelle(self.par_id.values().map(|(s, _)| s.as_str()));
        self.par_id.insert(id, (s.clone(), t));
        (s, t)
    }

    /// Ne garde que les identifiants encore présents.
    pub fn garder(&mut self, presents: &BTreeSet<u64>) {
        self.par_id.retain(|id, _| presents.contains(id));
    }
}

/// Ce que le service par tuiles donne à l'état à une époque : tuiles, rovers, flux.
pub struct EtatTuiles {
    pub reglages: ReglagesEtat,
    pub tuiles: Vec<TuileEtat>,
    pub rovers: Vec<RoverVu>,
    pub flux_tuiles: usize,
    pub flux_personnels: usize,
}

/// Lit le service par tuiles après une époque (`envois` : ce que chaque rover a reçu). La pente
/// d'une tuile est l'écart prévu au bord de la tuile (rayon), pour le pire satellite, dans le
/// triangle de son centre ([`ServiceTuiles::pentes_au`]).
pub fn depuis_service_tuiles(
    service: &ServiceTuiles,
    reseau: &crate::tuiles::Reseau<'_>,
    envois: &BTreeMap<u64, Envoi>,
    sessions: &mut Sessions,
) -> EtatTuiles {
    let t = unix_de(reseau.t);
    let core = reseau.core;
    let marqueurs: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let plan = Plan::du_reseau(&marqueurs);
    let coords = plan
        .as_ref()
        .map(|p| coordonnees(p, &marqueurs))
        .unwrap_or_default();
    let triangle_de = |centre: &V3| -> Option<usize> {
        let p = plan.as_ref()?.projeter(centre);
        core.triangles.iter().position(|tri| {
            let s = |i: usize| coords.get(tri.stations[i]).copied();
            match (s(0), s(1), s(2)) {
                (Some(a), Some(b), Some(c)) => {
                    poids_barycentriques(a, b, c, p).is_some_and(dans_le_triangle)
                }
                _ => false,
            }
        })
    };
    let rayon = service.pavage.rayon_m();
    let mut rovers = Vec::new();
    let mut flux_personnels = 0;
    for (id, envoi) in envois {
        let (session, depuis) = sessions.session(*id, t);
        let abonne = service.abonne(*id);
        let flux = abonne
            .and_then(|a| a.affectation.tuile)
            .and_then(|tu| service.flux(tu));
        let tuile = flux.map(|f| {
            let g = Geodetic::from_ecef(&f.centre);
            (f.station_id, g.lat.to_degrees(), g.lon.to_degrees())
        });
        let (regle, servi_par, servi) = match envoi {
            Envoi::Tuile { .. } => (Regle::Ok, ServiPar::Tuile, true),
            Envoi::Personnelle { .. } => {
                flux_personnels += 1;
                let regle = flux
                    .and_then(|f| f.refus)
                    .map_or(Regle::Pente, Regle::de_refus);
                (regle, ServiPar::Personnelle, true)
            }
            Envoi::Repli { refus, .. } => (Regle::de_refus(*refus), ServiPar::BaseProche, false),
        };
        rovers.push(RoverVu {
            session,
            mode: ModeRover::Vbs,
            tuile,
            regle,
            servi_par,
            servi,
            depuis,
            fixe_annonce: None,
            triangle: abonne.and_then(|a| a.triangle),
        });
    }
    sessions.garder(&envois.keys().copied().collect());
    let mut tuiles = Vec::new();
    let mut flux_tuiles = 0;
    for f in service.tuiles() {
        let g = Geodetic::from_ecef(&f.centre);
        let servie = f.octets.is_some();
        flux_tuiles += usize::from(servie);
        let regle = match (servie, f.refus) {
            (true, _) => Regle::Ok,
            (false, Some(r)) => Regle::de_refus(r),
            // Ni servie ni refusée : la tuile n'a pas été fabriquée, aucun de ses rovers ne la
            // prenait. Ils ont leur station personnelle (PENTE) ou sont refusés pour leur propre
            // position (sa règle).
            (false, None) => {
                let siens = rovers
                    .iter()
                    .filter(|r| r.tuile.is_some_and(|x| x.0 == f.station_id));
                let mut regles: Vec<Regle> = siens
                    .map(|r| match r.servi_par {
                        ServiPar::Personnelle => Regle::Pente,
                        _ => r.regle,
                    })
                    .collect();
                regles.sort_unstable();
                if regles.contains(&Regle::Pente) {
                    Regle::Pente
                } else {
                    regles.first().copied().unwrap_or(Regle::Hors)
                }
            }
        };
        let pente = service
            .pentes_au(reseau, &f.centre)
            .map(|p| arrondi(p.ecart_m(rayon) * 100.0, 1));
        tuiles.push(TuileEtat {
            id: f.station_id,
            lat: arrondi(g.lat.to_degrees(), 4),
            lon: arrondi(g.lon.to_degrees(), 4),
            servie,
            regle,
            bases: triangle_de(&f.centre)
                .and_then(|k| noms_du_triangle(core, k))
                .unwrap_or_default(),
            pente_cm: pente,
            abonnes: f.abonnes(),
            sommets: service
                .pavage
                .sommets(f.tuile)
                .iter()
                .map(|(lat, lon)| {
                    [
                        arrondi(*lat, DECIMALES_SOMMETS),
                        arrondi(*lon, DECIMALES_SOMMETS),
                    ]
                })
                .collect(),
        });
    }
    EtatTuiles {
        reglages: ReglagesEtat {
            mode: Mode::Tuiles,
            tuile_km: Some(arrondi(rayon / 1000.0, 3)),
            pente_max_cm: service.reglages.ecart_max_m.map(|m| arrondi(m * 100.0, 2)),
            refus_avant_renvoi_s: None,
            tuiles: Some(GeometrieTuiles {
                forme: FormeTuile::Hexagone,
                taille_km: Some(arrondi(rayon / 1000.0, 3)),
                taille_deg: None,
                // Pavage « pointe en haut » : un sommet au nord ([`crate::tuiles::Pavage`]).
                orientation_deg: 0.0,
            }),
        },
        tuiles,
        rovers,
        flux_tuiles,
        flux_personnels,
    }
}

/// L'état complet du service par tuiles après une époque : maillage (bases muettes : sans
/// mesure à cette époque), tuiles, rovers, charge. Le service par tuiles n'a pas de témoin nommé :
/// `temoins` reste vide ; `cadence_s` est à remplir par l'appelant.
pub fn etat_tuiles(
    suivi: &mut Suivi,
    sessions: &mut Sessions,
    service: &ServiceTuiles,
    reseau: &crate::tuiles::Reseau<'_>,
    envois: &BTreeMap<u64, Envoi>,
    surveillance: Option<&SurveillanceBases>,
) -> EtatReseau {
    let t = unix_de(reseau.t);
    let muettes: Vec<bool> = reseau.bases.iter().map(Option::is_none).collect();
    let maillage = suivi.maillage(&EntreeReseau {
        core: reseau.core,
        epoch: Some(reseau.epoch),
        surveillance,
        muettes: &muettes,
        t,
    });
    let et = depuis_service_tuiles(service, reseau, envois, sessions);
    let mut e = suivi.etat(Some(t), et.reglages, maillage);
    e.tuiles = et.tuiles;
    e.charge = suivi.charge(et.rovers.len(), et.flux_tuiles, et.flux_personnels);
    e.rovers = rovers_etat(&et.rovers);
    e
}

// ---------------------------------------------------------------------------------------------
// Écriture
// ---------------------------------------------------------------------------------------------

/// Sérialise l'état en au plus `max` octets : au-delà, la fin de la liste des rovers est retirée
/// et comptée dans `rovers_tronques`. Erreur si l'état est trop gros même sans aucun rover.
pub fn borner(etat: &mut EtatReseau, max: usize) -> Result<Vec<u8>, String> {
    let octets = serde_json::to_vec(etat).map_err(|e| e.to_string())?;
    if octets.len() <= max {
        return Ok(octets);
    }
    let rovers = std::mem::take(&mut etat.rovers);
    let total = rovers.len() as u64 + etat.rovers_tronques;
    // Le compte le plus long possible : la taille réelle ne peut qu'être plus petite.
    etat.rovers_tronques = total;
    let socle = serde_json::to_vec(etat).map_err(|e| e.to_string())?.len();
    let mut place = max.saturating_sub(socle);
    let mut gardes = Vec::new();
    for r in rovers {
        let n = serde_json::to_vec(&r).map_err(|e| e.to_string())?.len() + 1;
        if n > place {
            break;
        }
        place -= n;
        gardes.push(r);
    }
    etat.rovers_tronques = total - gardes.len() as u64;
    etat.rovers = gardes;
    let octets = serde_json::to_vec(etat).map_err(|e| e.to_string())?;
    if octets.len() > max {
        return Err(format!(
            "état de {} octets sans rover, plus que {max}",
            octets.len()
        ));
    }
    Ok(octets)
}

/// Remplace `chemin` par `octets` sans qu'un lecteur voie jamais un fichier à moitié écrit :
/// fichier provisoire dans le même dossier, `fsync`, droits `0640`, renommage, puis `fsync` du
/// dossier. En cas d'échec, l'ancien fichier reste tel quel et le provisoire est effacé.
pub fn ecrire_atomique(chemin: &Path, octets: &[u8]) -> std::io::Result<()> {
    let dossier = chemin
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    let nom = chemin
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_else(|| "etat.json".into());
    let provisoire = dossier.join(format!(".{nom}.{}.tmp", std::process::id()));
    let ecrire = || -> std::io::Result<()> {
        let mut options = OpenOptions::new();
        options.write(true).create(true).truncate(true);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.mode(0o640);
        }
        let mut f = options.open(&provisoire)?;
        f.write_all(octets)?;
        #[cfg(unix)]
        {
            // Le masque du processus peut retirer des droits : on les impose.
            use std::os::unix::fs::PermissionsExt;
            f.set_permissions(std::fs::Permissions::from_mode(0o640))?;
        }
        f.sync_all()?;
        drop(f);
        std::fs::rename(&provisoire, chemin)?;
        if let Ok(d) = File::open(dossier) {
            let _ = d.sync_all();
        }
        Ok(())
    };
    let fait = ecrire();
    if fait.is_err() {
        let _ = std::fs::remove_file(&provisoire);
    }
    fait
}

/// Écrit le fichier d'état : toutes les `cadence` secondes, et tout de suite quand la
/// signature des changements importants (bases mises de côté, zones retirées) change.
#[derive(Debug)]
pub struct Ecrivain {
    chemin: PathBuf,
    cadence: Duration,
    taille_max: usize,
    derniere: Option<Instant>,
    signature: Option<String>,
    /// Dernière erreur dite (on ne la répète pas à chaque essai).
    erreur: Option<String>,
    pub ecritures: u64,
}

impl Ecrivain {
    pub fn nouveau(chemin: impl Into<PathBuf>, cadence_s: u64) -> Self {
        Ecrivain {
            chemin: chemin.into(),
            cadence: Duration::from_secs(cadence_s.clamp(CADENCE_MIN_S, CADENCE_MAX_S)),
            taille_max: TAILLE_MAX_OCTETS,
            derniere: None,
            signature: None,
            erreur: None,
            ecritures: 0,
        }
    }

    /// `--etat-service FICHIER` et `--etat-cadence-s S` (2 à 60, 10 par défaut).
    pub fn lire(chemin: Option<&str>, cadence: Option<&str>) -> Result<Option<Self>, String> {
        let Some(chemin) = chemin.filter(|c| !c.is_empty()) else {
            return match cadence {
                Some(_) => Err("--etat-cadence-s sans --etat-service".into()),
                None => Ok(None),
            };
        };
        let cadence_s = match cadence {
            None => CADENCE_DEFAUT_S,
            Some(v) => match v.parse::<u64>() {
                Ok(s) if (CADENCE_MIN_S..=CADENCE_MAX_S).contains(&s) => s,
                _ => {
                    return Err(format!(
                        "--etat-cadence-s : secondes entières de {CADENCE_MIN_S} à {CADENCE_MAX_S}, lu « {v} »"
                    ))
                }
            },
        };
        Ok(Some(Ecrivain::nouveau(chemin, cadence_s)))
    }

    /// Lit `--etat-service FICHIER [--etat-cadence-s S]` dans une ligne de commande qui n'a que
    /// ces options (`gnss-vrs ecoute|simule ADRESSE …`).
    pub fn lire_ligne(args: &[String]) -> Result<Option<Self>, String> {
        let (mut chemin, mut cadence) = (None, None);
        let mut it = args.iter();
        while let Some(cle) = it.next() {
            let valeur = it.next().map(String::as_str);
            match (cle.as_str(), valeur) {
                ("--etat-service", Some(v)) => chemin = Some(v),
                ("--etat-cadence-s", Some(v)) => cadence = Some(v),
                (c, _) => return Err(format!("option inconnue ou sans valeur : {c}")),
            }
        }
        Self::lire(chemin, cadence)
    }

    /// Limite de taille (essais).
    pub fn avec_taille_max(mut self, octets: usize) -> Self {
        self.taille_max = octets;
        self
    }

    pub fn chemin(&self) -> &Path {
        &self.chemin
    }

    pub fn cadence(&self) -> Duration {
        self.cadence
    }

    /// Faut-il écrire maintenant ? Jamais écrit, cadence échue, ou changement important.
    pub fn du(&self, signature: &str) -> bool {
        match (self.derniere, self.signature.as_deref()) {
            (Some(d), Some(s)) => d.elapsed() >= self.cadence || s != signature,
            _ => true,
        }
    }

    /// Borne, sérialise et écrit. Une erreur est dite une fois sur la sortie d'erreur, et
    /// l'écriture est retentée au prochain passage. Rend vrai si le fichier est écrit.
    pub fn ecrire(&mut self, mut etat: EtatReseau, signature: &str) -> bool {
        let fait = borner(&mut etat, self.taille_max).and_then(|octets| {
            ecrire_atomique(&self.chemin, &octets)
                .map_err(|e| format!("{} : {e}", self.chemin.display()))
        });
        match fait {
            Ok(()) => {
                if self.erreur.take().is_some() {
                    eprintln!(
                        "état du moteur : {} de nouveau écrit",
                        self.chemin.display()
                    );
                }
                self.derniere = Some(Instant::now());
                self.signature = Some(signature.to_string());
                self.ecritures += 1;
                true
            }
            Err(e) => {
                if self.erreur.as_deref() != Some(e.as_str()) {
                    eprintln!("état du moteur : {e}");
                    self.erreur = Some(e);
                }
                // Pas de nouvelle tentative avant la cadence, sauf nouveau changement important.
                self.derniere = Some(Instant::now());
                self.signature = Some(signature.to_string());
                false
            }
        }
    }
}

#[cfg(test)]
pub(crate) mod essais;
