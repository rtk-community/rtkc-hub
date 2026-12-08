//! Cœur réseau et station virtuelle en continu, branchés sur un caster comme l'est vbsd.
//!
//! Entrée : un abonnement NTRIP par base. Tout vient du flux : position (1005/1006), antenne et
//! récepteur (1033), éphémérides (1019, 1046), mesures (MSM7). Seul le fichier de calibration
//! des antennes est local.
//!
//! Une époque est calculée dès que toutes les bases attendues l'ont livrée, ou après
//! `--attente-s`. Le cœur naît après `--amorce` époques : il lui faut les signaux réellement
//! suivis pour choisir ses fréquences et son code GPS L2.
//!
//! Reprise après une coupure : le cœur oublie les entiers d'un satellite resté muet plus de
//! 120 s. `--trou-max-s` allonge ce délai. Au retour de la base, si son récepteur n'a pas perdu
//! le satellite (temps de verrouillage qui a continué de croître, pas de saut sur les
//! combinaisons de contrôle), l'entier est repris tel quel au lieu de repartir de zéro.
//!
//! Sortie : `--ecoute` sert la station virtuelle à la position du rover, `--ecoute-tuile` à la
//! tuile de 0,05° (le contrat de `service`). La connexion reste ouverte : une époque servie est
//! écrite, une époque refusée ne l'est pas. Un refus à la connexion répond 404, et le caster
//! sert alors la base la plus proche.
//!
//! Station témoin (`--temoin NOM`, voir [`crate::temoin`]) : la base NOM est écoutée sans entrer
//! dans le cœur. Le service lui sert la station virtuelle à sa position, comme à un rover, et
//! juge sa ligne de base ; une zone (triangle) où elle fixe faux est retirée du service : les
//! rovers qui y sont servis sont renvoyés au caster (qui les sert alors de la base la plus
//! proche) et une demande nouvelle reçoit 404, règle `TEMOIN`. Chaque époque du témoin va dans
//! `--journal-temoin`, chaque retrait et chaque retour dans `--alertes` et sur la sortie
//! d'erreur.
//!
//! Bases mises de côté (`--bases-ecartees FICHIER`) : le service y écrit leurs noms, un par
//! ligne, à chaque changement. Le hub le lit et marque ces bases « no-near » dans la table du
//! caster : elles ne servent plus de base la plus proche tant qu'elles sont de côté.
//!
//! État du moteur pour le back-office du hub (`--etat-service FICHIER`, `--etat-cadence-s S`,
//! contrat 22, voir [`crate::etat_service`]) : bases, liaisons, triangles, témoin, tuiles et
//! rovers (sans rien de personnel), réécrit toutes les S secondes et à chaque base mise de côté
//! ou rendue, à chaque zone retirée ou rendue. Le fichier ne pilote rien.
//!
//! Après une coupure de la machine (`--reprise`, voir `reprise`), le service rejoue la fenêtre
//! depuis le début pour retrouver son état. Son journal est gardé : les lignes recalculées
//! sont comparées aux lignes d'origine (hors temps mesurés et rovers connectés), pas réécrites.

use std::collections::{BTreeMap, BTreeSet};
use std::fs::File;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::mpsc::{channel, RecvTimeoutError, Sender};
use std::time::{Duration, Instant};

use gnss_codec::frame::{encode_frame, Framer};
use gnss_codec::nmea::parse_gga;
use gnss_codec::station::{decode_1005, decode_1033, encode_1033, ReceiverInfo};
use gnss_engine::bases::{EvenementBase, ReglagesBases, SurveillanceBases};
use gnss_engine::eph::{Ephemeris, NavStore};
use gnss_engine::models::{Geodetic, V3};
use gnss_engine::netrtk::{L2Tracked, NetConfig, NetCore, NetEpoch, NetStation};
use gnss_engine::obs::{EpochObs, Msm7Encoder};
use gnss_engine::products::Antex;
use gnss_engine::sat::Sys;
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;

use super::reprise::{memes_colonnes, Reprise};
use super::{ouvrir_client, sod, Horloge, Options};
use crate::biais_site::{self, BiaisSite, Fermeture, Mesure, ReglagesSite};
use crate::etat_service as es;
use crate::geometrie::{coordonnees, Plan};
use crate::humide::{decalage, erreur_position, Reseaux};
use crate::preuve::charger_atx;
use crate::service::{identifiant_tuile, lire, sourcetable, tuile, Lecture, Reponse};
use crate::temoin::{Evenement, Garde, ReglagesTemoin, Temoin};
use crate::{juger, servir, Decision, Demande, Methode, Motif, Synthese};

enum Message {
    Epoque {
        base: usize,
        obs: Box<EpochObs>,
    },
    Ephemeride(Box<Ephemeris>),
    Position {
        base: usize,
        xyz: V3,
    },
    Materiel {
        base: usize,
        info: Box<ReceiverInfo>,
    },
    Abonne(Box<Abonne>),
}

struct Abonne {
    flux: TcpStream,
    lat_deg: f64,
    lon_deg: f64,
    alt_m: f64,
    ntrip1: bool,
    exact: bool,
    encodeur: Msm7Encoder,
    tampon: Vec<u8>,
    servies: u64,
    refusees: u64,
    /// Dernière époque valide servie (seconde GNSS) : le flux se ferme quand elle est trop
    /// ancienne.
    derniere_valide: Option<i64>,
    /// Ce que l'état du moteur en dit (contrat 22).
    suivi: SuiviRover,
}

/// Ce que l'état du moteur (contrat 22) dit d'un rover : une session tirée au hasard, rien de
/// personnel. Ne sert qu'au fichier d'état.
#[derive(Debug, Default)]
struct SuiviRover {
    session: String,
    /// Début de la session (s Unix UTC, heure des données).
    depuis: i64,
    regle: es::Regle,
    /// Une époque lui a été écrite à la dernière époque.
    servi: bool,
    triangle: Option<usize>,
    /// Qualité de sa dernière GGA : vrai si elle annonce « RTK fixe » (4).
    fixe_annonce: Option<bool>,
}

impl SuiviRover {
    /// Ce que le service a fait du rover à cette époque.
    fn noter(&mut self, decision: Option<&Decision>, suite: &Suite) {
        if let Some(t) = decision.and_then(triangle_de_decision) {
            self.triangle = Some(t);
        }
        match suite {
            Suite::Servir => {
                self.regle = es::Regle::Ok;
                self.servi = true;
            }
            Suite::Refusee(regle) => {
                self.regle = es::Regle::de_texte(regle).unwrap_or(es::Regle::Hors);
                self.servi = false;
            }
            Suite::Retiree(_) | Suite::Attendre => self.servi = false,
        }
    }
}

fn triangle_de_decision(d: &Decision) -> Option<usize> {
    match d {
        Decision::Sert(s) => s.triangle,
        Decision::Refuse { qualite, .. } => qualite.triangle,
    }
}

struct Lot {
    obs: Vec<Option<EpochObs>>,
    premier: Instant,
}

struct Reseau {
    core: NetCore,
    coords: Vec<(f64, f64)>,
    plan: Plan,
    /// Surveillance des bases par leurs voisines (`gnss_engine::bases`), sauf
    /// `--surveillance-bases non`.
    bases: Option<SurveillanceBases>,
}

impl Reseau {
    /// La zone (le triangle) contient une base mise de côté.
    fn zone_ecartee(&self, zone: Option<usize>) -> bool {
        match (
            self.bases.as_ref(),
            zone.and_then(|z| self.core.triangles.get(z)),
        ) {
            (Some(b), Some(t)) => b.zone_ecartee(&t.stations),
            _ => false,
        }
    }
}

struct Dernier {
    ep: NetEpoch,
    bases: Vec<Option<EpochObs>>,
}

struct Etat {
    noms: Vec<String>,
    positions: Vec<Option<V3>>,
    materiels: Vec<Option<ReceiverInfo>>,
    dernier_recu: Vec<Option<i64>>,
    nav: NavStore,
    lots: BTreeMap<i64, Lot>,
    dernier_traite: Option<i64>,
    intervalle_s: i64,
    reseau: Option<Reseau>,
    dernier: Option<Dernier>,
    abonnes: Vec<Abonne>,
    tardives: u64,
    /// Station témoin, s'il y en a une. Ses messages arrivent avec l'indice `noms.len()`.
    surveillance: Option<Surveillance>,
    /// Jumeau hors ligne seulement : bandes, codes et suivi L2 imposés à la naissance du cœur
    /// (ceux de l'en-tête et du fichier entier), à la place de ce que l'amorce a vu.
    declares: Option<Vec<Declare>>,
    /// Surveillance des bases (vrai par défaut), et ses réglages.
    bases_surveillees: bool,
    reglages_bases: ReglagesBases,
    /// Nouvelle position d'une base appliquée d'office (jumeau) ; sinon proposée à
    /// l'administrateur.
    position_auto: bool,
    /// Bases mises de côté, revenues, repositionnées (bilan).
    bases_ecartees: u64,
    /// Liste publiée des bases mises de côté (`--bases-ecartees FICHIER`).
    publication: Option<Publication>,
    /// Temps sans époque valide avant de fermer le flux d'un rover déjà servi (s,
    /// `--refus-avant-renvoi-s`, 3 par défaut).
    refus_avant_renvoi_s: f64,
    /// Liaisons et stations de surveillance seulement (`--liaisons-surveillance A-B,…`,
    /// `--stations-surveillance NOM,…`) : voir [`NetConfig::surveillance_links`].
    liaisons_surveillance: Vec<(String, String)>,
    stations_surveillance: Vec<String>,
    /// État du moteur pour le hub (`--etat-service`), s'il est demandé.
    etat_service: Option<EtatService>,
}

/// Le fichier d'état du moteur (contrat 22) : ce qu'il garde et qui l'écrit.
struct EtatService {
    suivi: es::Suivi,
    ecrivain: es::Ecrivain,
    mode: es::Mode,
    /// Dernière époque vue par le suivi : chaque époque est vue, même sans écriture, pour que
    /// les `depuis` soient à l'époque près.
    vue: Option<i64>,
}

impl EtatService {
    /// `--etat-service FICHIER`, `--etat-cadence-s S` ; le mode d'après les écoutes.
    fn lire(o: &Options) -> Result<Option<Self>, String> {
        let Some(ecrivain) =
            es::Ecrivain::lire(o.texte("etat-service"), o.texte("etat-cadence-s"))?
        else {
            return Ok(None);
        };
        let mode = match (
            o.texte("ecoute").is_some(),
            o.texte("ecoute-tuile").is_some(),
        ) {
            (true, true) => es::Mode::VrsTuiles,
            (false, true) => es::Mode::Tuiles,
            _ => es::Mode::Vrs,
        };
        eprintln!(
            "reseau : état du moteur dans {}, toutes les {} s et à chaque changement important",
            ecrivain.chemin().display(),
            ecrivain.cadence().as_secs()
        );
        Ok(Some(EtatService {
            suivi: es::Suivi::nouveau(),
            ecrivain,
            mode,
            vue: None,
        }))
    }
}

/// Liste des bases mises de côté, publiée dans un fichier pour le hub : un nom de base par
/// ligne. Le hub marque ces bases « no-near » dans la table du caster, qui ne les sert plus
/// comme base la plus proche. Le fichier n'est réécrit que si la liste change. À l'arrêt du
/// service il reste tel quel : une base déplacée l'est toujours.
struct Publication {
    chemin: String,
    ecrit: Option<Vec<String>>,
}

impl Publication {
    fn nouvelle(chemin: &str) -> Self {
        Publication {
            chemin: chemin.to_string(),
            ecrit: None,
        }
    }

    /// Écrit la liste si elle a changé (fichier provisoire, puis renommage : le lecteur ne voit
    /// jamais une liste à moitié écrite). Une écriture ratée est dite et retentée à l'époque
    /// suivante.
    fn publier(&mut self, noms: &[String], bases: Option<&SurveillanceBases>) {
        let liste = bases_de_cote(noms, bases);
        if self.ecrit.as_ref() == Some(&liste) {
            return;
        }
        let mut texte = String::from("# Bases mises de côté par le service VRS (une par ligne)\n");
        for nom in &liste {
            texte.push_str(nom);
            texte.push('\n');
        }
        let provisoire = format!("{}.tmp", self.chemin);
        let fait = std::fs::write(&provisoire, texte)
            .and_then(|()| std::fs::rename(&provisoire, &self.chemin));
        match fait {
            Ok(()) => self.ecrit = Some(liste),
            Err(e) => eprintln!(
                "reseau : liste des bases mises de côté, {} : {e}",
                self.chemin
            ),
        }
    }
}

/// Noms des bases hors service pour la surveillance des bases, dans l'ordre du réseau.
fn bases_de_cote(noms: &[String], bases: Option<&SurveillanceBases>) -> Vec<String> {
    let Some(bases) = bases else {
        return Vec::new();
    };
    noms.iter()
        .enumerate()
        .filter(|(i, _)| bases.ecartee(*i))
        .map(|(_, nom)| nom.clone())
        .collect()
}

/// Ce qu'une base déclare de ses signaux.
struct Declare {
    bandes: BTreeMap<Sys, BTreeSet<u8>>,
    codes: BTreeMap<(Sys, u8), BTreeSet<char>>,
    suivi: L2Tracked,
}

impl Etat {
    fn nouveau(noms: Vec<String>) -> Self {
        let n = noms.len();
        // Même préférence que le banc hors ligne pour Galileo.
        let mut nav = NavStore::default();
        nav.gal_prefer_inav = false;
        Etat {
            noms,
            positions: vec![None; n],
            materiels: vec![None; n],
            dernier_recu: vec![None; n],
            nav,
            lots: BTreeMap::new(),
            dernier_traite: None,
            intervalle_s: 30,
            reseau: None,
            dernier: None,
            abonnes: Vec::new(),
            tardives: 0,
            surveillance: None,
            bases_surveillees: true,
            reglages_bases: ReglagesBases::default(),
            position_auto: false,
            bases_ecartees: 0,
            publication: None,
            refus_avant_renvoi_s: REFUS_AVANT_RENVOI_S,
            liaisons_surveillance: Vec::new(),
            stations_surveillance: Vec::new(),
            declares: None,
            etat_service: None,
        }
    }
}

struct Reglages {
    horloge: Horloge,
    attente: Duration,
    amorce: usize,
    materiel_ancre: bool,
    sonde: Option<(f64, f64, f64)>,
    atx: Antex,
    /// Silence toléré avant d'oublier les entiers d'un satellite (s). `None` : le réglage du
    /// cœur (120 s).
    trou_max_s: Option<f64>,
}

const ENTETE: &str = "sod,bases,attente_ms,calcul_ms,delai_s,liaisons,sats_fermes,echecs,abonnes,servis,refuses,sonde,sonde_n_sat,sonde_fermes_min";

/// Colonnes du journal qui changent d'un passage à l'autre sans que l'état du réseau change :
/// les temps mesurés et les rovers connectés à cet instant.
const COLONNES_LIBRES: [usize; 6] = [2, 3, 4, 8, 9, 10];

/// Journal du service, avec ce qu'il faut pour reprendre après une coupure.
struct Carnet {
    fichier: File,
    reprise: Reprise,
    /// Lignes d'origine, par seconde du jour (reprise seulement).
    deja: BTreeMap<i64, String>,
    derniere_ancienne: Option<i64>,
    rejouees: u64,
    identiques: u64,
    differentes: u64,
}

impl Carnet {
    fn ouvrir(chemin: &str, reprise: Reprise) -> Result<Self, String> {
        let (fichier, anciennes) = reprise.journal(chemin, ENTETE)?;
        let mut deja = BTreeMap::new();
        for l in anciennes {
            if let Some(s) = l.split(',').next().and_then(|s| s.parse::<i64>().ok()) {
                deja.insert(s, l);
            }
        }
        Ok(Carnet {
            fichier,
            reprise,
            derniere_ancienne: deja.keys().next_back().copied(),
            deja,
            rejouees: 0,
            identiques: 0,
            differentes: 0,
        })
    }

    /// Écrit la ligne de l'époque `t`, ou la compare à la ligne d'origine si elle est rejouée.
    fn noter(&mut self, t: Epoch, ligne: &str) {
        let seconde = sod(t);
        if self.derniere_ancienne.is_some_and(|d| seconde <= d) {
            if let Some(origine) = self.deja.remove(&seconde) {
                self.rejouees += 1;
                if memes_colonnes(&origine, ligne, &COLONNES_LIBRES) {
                    self.identiques += 1;
                } else {
                    self.differentes += 1;
                    if self.differentes <= 20 {
                        eprintln!(
                            "reseau : rattrapage : {seconde} s : ligne différente de l'origine"
                        );
                    }
                }
            }
            if self.derniere_ancienne == Some(seconde) {
                self.reprise
                    .rattrape(self.rejouees, self.identiques, self.differentes);
            }
            return;
        }
        let _ = writeln!(self.fichier, "{ligne}");
        let _ = self.fichier.flush();
        self.reprise.point(t, Some(&mut self.fichier));
    }
}

pub(crate) fn lancer(o: &Options) -> Result<(), String> {
    let (horloge, reprise) = Reprise::rejoindre(o)?;
    let caster = o.requis("caster")?.to_string();
    let noms = o.liste("bases");
    if noms.len() < 3 {
        return Err("--bases : au moins trois bases".into());
    }
    let sonde = match o.liste("sonde").as_slice() {
        [] => None,
        [a, b, c] => match (a.parse(), b.parse(), c.parse()) {
            (Ok(a), Ok(b), Ok(c)) => Some((a, b, c)),
            _ => return Err("--sonde : lat,lon,alt attendus".into()),
        },
        _ => return Err("--sonde : lat,lon,alt attendus".into()),
    };
    let reglages = Reglages {
        horloge,
        attente: Duration::from_secs_f64(o.nombre("attente-s", 2.0)?.max(0.0)),
        amorce: o.nombre("amorce", 4.0)?.max(1.0) as usize,
        materiel_ancre: o.texte("materiel-ancre") != Some("non"),
        trou_max_s: match o.texte("trou-max-s") {
            Some(_) => Some(o.nombre("trou-max-s", 120.0)?.max(1.0)),
            None => None,
        },
        sonde,
        atx: charger_atx(std::path::Path::new(o.requis("atx")?))?,
    };
    let mut journal = match o.texte("journal") {
        Some(chemin) => Some(Carnet::ouvrir(chemin, reprise)?),
        None => None,
    };
    let temoin = o
        .texte("temoin")
        .filter(|n| !n.is_empty())
        .map(str::to_string);
    if temoin.as_ref().is_some_and(|t| noms.contains(t)) {
        return Err("--temoin : la base témoin ne doit pas être dans --bases".into());
    }
    let etat_service = EtatService::lire(o)?;
    let (tx, rx) = channel::<Message>();
    let mut ecoutees: Vec<String> = noms.clone();
    ecoutees.extend(temoin.iter().cloned());
    for (i, nom) in ecoutees.into_iter().enumerate() {
        let (tx, caster, horloge) = (tx.clone(), caster.clone(), reglages.horloge);
        std::thread::spawn(move || ecouter_base(i, &nom, &caster, horloge, &tx));
    }
    for (cle, exact) in [("ecoute", true), ("ecoute-tuile", false)] {
        if let Some(adresse) = o.texte(cle) {
            let prise = TcpListener::bind(adresse).map_err(|e| format!("{adresse} : {e}"))?;
            eprintln!(
                "reseau : écoute {adresse} ({})",
                if exact { "position du rover" } else { "tuile" }
            );
            let tx = tx.clone();
            std::thread::spawn(move || accueillir(&prise, exact, &tx));
        }
    }
    let mut etat = Etat::nouveau(noms);
    etat.bases_surveillees = o.texte("surveillance-bases") != Some("non");
    etat.reglages_bases = reglages_bases(o)?;
    etat.position_auto = o.texte("bases-position-auto") == Some("oui");
    etat.refus_avant_renvoi_s = refus_avant_renvoi_s(o)?;
    (etat.liaisons_surveillance, etat.stations_surveillance) = surveillance_seule(o)?;
    if let Some(chemin) = o.texte("bases-ecartees") {
        // Au départ le service ne tient aucune base de côté : la liste publiée le dit.
        let mut publication = Publication::nouvelle(chemin);
        publication.publier(&etat.noms, None);
        etat.publication = Some(publication);
    }
    if let Some(nom) = temoin.as_deref() {
        etat.surveillance = Some(Surveillance::nouvelle(o, nom)?);
        eprintln!("reseau : station témoin {nom}");
    }
    etat.etat_service = etat_service;
    loop {
        match rx.recv_timeout(Duration::from_millis(50)) {
            Ok(m) => recevoir(&mut etat, &reglages, m),
            Err(RecvTimeoutError::Timeout) => {}
            Err(RecvTimeoutError::Disconnected) => return Ok(()),
        }
        while let Ok(m) = rx.try_recv() {
            recevoir(&mut etat, &reglages, m);
        }
        avancer(&mut etat, &reglages, journal.as_mut());
        // Même sans époque (bases muettes), l'heure d'écriture avance : le hub voit que le
        // moteur tourne, et `epoque` qui ne bouge plus.
        publier_etat(&mut etat, false);
    }
}

/// Abonnement à une base, relancé tant que le service tourne.
fn ecouter_base(base: usize, nom: &str, caster: &str, horloge: Horloge, tx: &Sender<Message>) {
    let mut decodeur = Feeder::new();
    decodeur.keep_fresh = true;
    loop {
        let (mut flux, reste) = match ouvrir_client(caster, nom, None) {
            Ok(v) => v,
            Err(e) => {
                eprintln!("reseau : {nom} : {e}");
                std::thread::sleep(horloge.duree_mur(2.0));
                continue;
            }
        };
        eprintln!("reseau : {nom} connectée");
        decodeur.reset_framing();
        let mut trames = Framer::default();
        let _ = flux.set_read_timeout(Some(Duration::from_secs(90)));
        let mut tmp = [0u8; 8192];
        let mut premier = reste;
        loop {
            let octets: Vec<u8> = if premier.is_empty() {
                match flux.read(&mut tmp) {
                    Ok(0) | Err(_) => break,
                    Ok(n) => tmp[..n].to_vec(),
                }
            } else {
                std::mem::take(&mut premier)
            };
            trames.push(&octets);
            while let Some(trame) = trames.next_frame() {
                let charge = trame.payload();
                let envoi = match trame.msg_type() {
                    1005 | 1006 => decode_1005(charge).map(|p| Message::Position {
                        base,
                        xyz: [p.x, p.y, p.z],
                    }),
                    1033 => decode_1033(charge).map(|info| Message::Materiel {
                        base,
                        info: Box::new(info),
                    }),
                    _ => None,
                };
                if let Some(m) = envoi {
                    if tx.send(m).is_err() {
                        return;
                    }
                }
            }
            let epoques = decodeur.push(&octets, horloge.maintenant());
            for e in decodeur.take_new_ephemerides() {
                if tx.send(Message::Ephemeride(Box::new(e))).is_err() {
                    return;
                }
            }
            for obs in epoques {
                let m = Message::Epoque {
                    base,
                    obs: Box::new(obs),
                };
                if tx.send(m).is_err() {
                    return;
                }
            }
        }
        eprintln!("reseau : {nom} déconnectée");
        std::thread::sleep(horloge.duree_mur(2.0));
    }
}

/// Reçoit les requêtes du caster (`GET /lat/lon/alt`), une par rover.
fn accueillir(prise: &TcpListener, exact: bool, tx: &Sender<Message>) {
    for arrivee in prise.incoming() {
        let Ok(mut flux) = arrivee else {
            continue;
        };
        let tx = tx.clone();
        std::thread::spawn(move || {
            let _ = flux.set_read_timeout(Some(Duration::from_secs(2)));
            let _ = flux.set_nodelay(true);
            let mut buf = Vec::new();
            let mut tmp = [0u8; 1024];
            while !buf.windows(4).any(|w| w == b"\r\n\r\n") && buf.len() < 8192 {
                match flux.read(&mut tmp) {
                    Ok(n) if n > 0 => buf.extend_from_slice(&tmp[..n]),
                    _ => break,
                }
            }
            match lire(&String::from_utf8_lossy(&buf)) {
                Lecture::Table { .. } => {
                    let _ = flux.write_all(&sourcetable());
                }
                Lecture::Chemin { ntrip1 } => {
                    let _ = flux.write_all(
                        &refus_simple(ntrip1, "CHEMIN", "le chemin doit etre /LAT/LON/ALT")
                            .octets(),
                    );
                }
                Lecture::Point(p) => {
                    let _ = tx.send(Message::Abonne(Box::new(Abonne {
                        flux,
                        lat_deg: p.lat_deg,
                        lon_deg: p.lon_deg,
                        alt_m: p.alt_m,
                        ntrip1: p.ntrip1,
                        exact,
                        encodeur: Msm7Encoder::new(),
                        tampon: Vec::new(),
                        servies: 0,
                        refusees: 0,
                        derniere_valide: None,
                        suivi: SuiviRover::default(),
                    })));
                }
            }
        });
    }
}

fn refus_simple(ntrip1: bool, regle: &'static str, raison: &str) -> Reponse {
    Reponse {
        statut: 404,
        ntrip1,
        regle,
        raison: raison.to_string(),
        qualite: None,
        rtcm: Vec::new(),
        station_id: 0,
        tuile_lat_deg: 0.0,
        tuile_lon_deg: 0.0,
    }
}

fn cle(t: Epoch) -> i64 {
    t.sec + t.frac.round() as i64
}

fn recevoir(etat: &mut Etat, reglages: &Reglages, m: Message) {
    let temoin = etat.noms.len();
    let m = match (etat.surveillance.as_mut(), m) {
        (Some(s), Message::Position { base, xyz }) if base == temoin => {
            if s.temoin.arp.is_none() {
                eprintln!("reseau : témoin {} : position reçue", s.temoin.nom);
            }
            s.temoin.arp = Some(xyz);
            return;
        }
        (Some(s), Message::Materiel { base, info }) if base == temoin => {
            s.temoin.materiel = Some(*info);
            return;
        }
        (Some(s), Message::Epoque { base, obs }) if base == temoin => {
            s.temoin.mesure(*obs);
            return;
        }
        (_, m) => m,
    };
    match m {
        // Garde-fou : une base inconnue n'indexe pas hors des tableaux.
        Message::Position { base, .. }
        | Message::Materiel { base, .. }
        | Message::Epoque { base, .. }
            if base >= temoin => {}
        Message::Ephemeride(e) => {
            etat.nav.insert(*e);
        }
        Message::Position { base, xyz } => {
            if etat.positions[base].is_none() {
                eprintln!("reseau : {} : position reçue", etat.noms[base]);
            }
            etat.positions[base] = Some(xyz);
        }
        Message::Materiel { base, info } => {
            if etat.materiels[base].is_none() {
                eprintln!(
                    "reseau : {} : antenne « {} », récepteur « {} »",
                    etat.noms[base], info.antenna, info.receiver
                );
            }
            etat.materiels[base] = Some(*info);
        }
        Message::Epoque { base, obs } => {
            let k = cle(obs.t);
            if let Some(avant) = etat.dernier_recu[base] {
                let pas = k - avant;
                if pas > 0 && pas < etat.intervalle_s {
                    etat.intervalle_s = pas;
                }
            }
            etat.dernier_recu[base] = Some(k);
            if etat.dernier_traite.is_some_and(|d| k <= d) {
                etat.tardives += 1;
                return;
            }
            let n = etat.noms.len();
            let lot = etat.lots.entry(k).or_insert_with(|| Lot {
                obs: vec![None; n],
                premier: Instant::now(),
            });
            lot.obs[base] = Some(*obs);
        }
        Message::Abonne(a) => accueillir_abonne(etat, reglages, *a),
    }
}

/// Une base est attendue à l'époque `k` si elle a livré une époque récente.
fn attendue(etat: &Etat, base: usize, k: i64) -> bool {
    etat.dernier_recu[base].is_some_and(|d| (k - d) * 2 <= etat.intervalle_s * 5)
}

fn mur(etat: &Etat, reglages: &Reglages, k: i64, lot: &Lot) -> bool {
    if lot.premier.elapsed() >= reglages.horloge.duree_mur(reglages.attente.as_secs_f64()) {
        return true;
    }
    (0..etat.noms.len()).all(|b| lot.obs[b].is_some() || !attendue(etat, b, k))
}

fn avancer(etat: &mut Etat, reglages: &Reglages, mut journal: Option<&mut Carnet>) {
    if etat.reseau.is_none() {
        naitre(etat, reglages);
    }
    if etat.reseau.is_none() {
        return;
    }
    loop {
        let Some((&k, lot)) = etat.lots.iter().next() else {
            return;
        };
        if !mur(etat, reglages, k, lot) {
            return;
        }
        let Some(lot) = etat.lots.remove(&k) else {
            return;
        };
        traiter(etat, reglages, k, lot, journal.as_deref_mut());
    }
}

/// Construit le cœur quand toutes les bases sont décrites et que l'amorce est là.
fn naitre(etat: &mut Etat, reglages: &Reglages) {
    let decrites =
        etat.positions.iter().all(Option::is_some) && etat.materiels.iter().all(Option::is_some);
    let mures = etat
        .lots
        .iter()
        .filter(|(k, lot)| mur(etat, reglages, **k, lot))
        .count();
    if !decrites || mures < reglages.amorce {
        return;
    }
    let mut stations = Vec::new();
    let mut marqueurs = Vec::new();
    for b in 0..etat.noms.len() {
        let (Some(xyz), Some(info)) = (etat.positions[b], etat.materiels[b].as_ref()) else {
            return;
        };
        let mut st = NetStation::new(&etat.noms[b], xyz);
        st.antenna = reglages
            .atx
            .receiver_or_no_radome(&info.antenna, &info.antenna_serial)
            .map(|(m, _)| m.clone());
        if st.antenna.is_none() {
            eprintln!(
                "reseau : {} : antenne « {} » absente du fichier de calibration",
                etat.noms[b], info.antenna
            );
        }
        st.receiver = info.receiver.clone();
        let mut bandes: BTreeMap<Sys, BTreeSet<u8>> = BTreeMap::new();
        let mut codes: BTreeMap<(Sys, u8), BTreeSet<char>> = BTreeMap::new();
        let mut suivi = L2Tracked::default();
        for obs in etat.lots.values().filter_map(|l| l.obs[b].as_ref()) {
            suivi.add(obs);
            for s in &obs.sats {
                for x in s.signals.iter().filter(|x| x.phase.is_some()) {
                    bandes.entry(s.sat.sys).or_default().insert(x.sig.band);
                    codes
                        .entry((s.sat.sys, x.sig.band))
                        .or_default()
                        .insert(x.sig.attr);
                }
            }
        }
        st.bands = bandes;
        st.phase_codes = codes;
        st.l2_tracked = Some(suivi);
        if let Some(d) = etat.declares.as_ref().and_then(|d| d.get(b)) {
            st.bands = d.bandes.clone();
            st.phase_codes = d.codes.clone();
            st.l2_tracked = Some(d.suivi);
        }
        stations.push(st);
        marqueurs.push(xyz);
    }
    let Some(plan) = Plan::du_reseau(&marqueurs) else {
        eprintln!("reseau : géométrie du réseau illisible");
        return;
    };
    let coords = coordonnees(&plan, &marqueurs);
    let mut cfg = NetConfig::default();
    if let Some(trou) = reglages.trou_max_s {
        cfg.max_gap_s = trou;
    }
    cfg.surveillance_links = etat.liaisons_surveillance.clone();
    cfg.surveillance_only = etat.stations_surveillance.clone();
    let core = NetCore::new(cfg, stations);
    for l in core.links.iter().filter(|l| l.surveillance_only) {
        eprintln!(
            "reseau : liaison de surveillance {}-{} ({:.0} km), hors des triangles",
            core.stations[l.a].name,
            core.stations[l.b].name,
            l.len_m / 1000.0
        );
    }
    let codes: Vec<String> = core
        .l2_stations
        .iter()
        .zip(&etat.noms)
        .map(|(c, n)| format!("{n}:{c:?}"))
        .collect();
    eprintln!(
        "reseau : cœur créé, {} liaisons, {} triangles, code L2 du réseau {:?} ({})",
        core.links.len(),
        core.triangles.len(),
        core.l2_plan,
        codes.join(" ")
    );
    let bases = etat
        .bases_surveillees
        .then(|| SurveillanceBases::new(core.stations.len(), etat.reglages_bases));
    etat.reseau = Some(Reseau {
        core,
        coords,
        plan,
        bases,
    });
}

fn traiter(etat: &mut Etat, reglages: &Reglages, k: i64, lot: Lot, journal: Option<&mut Carnet>) {
    let Some(reseau) = etat.reseau.as_mut() else {
        return;
    };
    let attente_ms = lot.premier.elapsed().as_secs_f64() * 1000.0;
    let depart = Instant::now();
    let t = Epoch::new(k, 0.0);
    let presentes = lot.obs.iter().filter(|o| o.is_some()).count();
    let refs: Vec<Option<&EpochObs>> = lot.obs.iter().map(|o| o.as_ref()).collect();
    let ep = reseau.core.process(t, &refs, &etat.nav);
    let (ecartees, evenements) = surveiller_bases(
        reseau,
        &ep,
        &etat.nav,
        t,
        &etat.noms,
        etat.position_auto,
        etat.surveillance.as_mut(),
    );
    etat.bases_ecartees += ecartees;
    noter_bases(etat, &evenements);
    let Some(reseau) = etat.reseau.as_mut() else {
        return;
    };
    if let Some(p) = etat.publication.as_mut() {
        p.publier(&etat.noms, reseau.bases.as_ref());
    }
    let calcul_ms = depart.elapsed().as_secs_f64() * 1000.0;
    etat.dernier_traite = Some(k);
    let fermes: usize = ep
        .links
        .iter()
        .map(|l| l.sats.iter().filter(|s| s.closed).count())
        .sum();

    let vue = Vue {
        reseau,
        ep: &ep,
        bases: &lot.obs,
        nav: &etat.nav,
    };
    if let Some(s) = etat.surveillance.as_mut() {
        s.epoque(&vue, &etat.materiels, reglages, &etat.noms, t);
    }
    let mut servis = 0u64;
    let mut refuses = 0u64;
    let mut gardes = Vec::new();
    for mut a in std::mem::take(&mut etat.abonnes) {
        if !lire_gga(&mut a) {
            eprintln!(
                "reseau : rover parti ({} époques servies, {} refusées)",
                a.servies, a.refusees
            );
            continue;
        }
        let decision = decider(&vue, &etat.materiels, reglages, &mut a);
        let retiree_ici =
            |z: Option<usize>| retiree(etat.surveillance.as_ref(), z) || vue.reseau.zone_ecartee(z);
        let suite = suite_abonne(decision.as_ref(), retiree_ici);
        a.suivi.noter(decision.as_ref(), &suite);
        let seuil_s = etat.refus_avant_renvoi_s;
        if let Some(raison) = renvoyer(&mut a.derniere_valide, k, &suite, seuil_s) {
            // Connexion fermée : le caster sert la base la plus proche dans la seconde, et
            // réessaiera la station virtuelle plus tard.
            eprintln!(
                "reseau : rover renvoyé après {} époque(s) servie(s), {raison}",
                a.servies
            );
            refuses += 1;
            continue;
        }
        match suite {
            Suite::Retiree(_) => {}
            Suite::Refusee(_) => {
                a.refusees += 1;
                refuses += 1;
            }
            Suite::Servir => {
                let Some(Decision::Sert(faite)) = decision else {
                    continue;
                };
                if a.flux.write_all(&faite.rtcm).is_err() {
                    eprintln!("reseau : rover parti (écriture)");
                    continue;
                }
                a.servies += 1;
                servis += 1;
            }
            Suite::Attendre => {
                a.refusees += 1;
                refuses += 1;
            }
        }
        gardes.push(a);
    }
    etat.abonnes = gardes;

    let sonde = reglages.sonde.map(|(lat, lon, alt)| {
        let d = juger_point(
            &vue,
            Point {
                lat_deg: lat,
                lon_deg: lon,
                alt_m: alt,
                station_id: 1,
            },
        );
        match d {
            Some(d) => {
                let q = d.qualite();
                let motif = match d {
                    Decision::Sert(_) if retiree(etat.surveillance.as_ref(), q.triangle) => {
                        "TEMOIN"
                    }
                    Decision::Sert(_) if vue.reseau.zone_ecartee(q.triangle) => "BASE",
                    Decision::Sert(_) => "SERT",
                    Decision::Refuse { motif, .. } => regle(motif),
                };
                (motif, q.n_sat, q.fermes_min)
            }
            None => ("VIDE", 0, 0),
        }
    });
    let delai_s = reglages.horloge.maintenant().diff(t);
    if let Some(j) = journal {
        let (sm, sn, sf) = sonde.unwrap_or(("-", 0, 0));
        let ligne = format!(
            "{},{},{:.0},{:.1},{:.3},{},{},{},{},{},{},{},{},{}",
            sod(t),
            presentes,
            attente_ms,
            calcul_ms,
            delai_s,
            ep.links.len(),
            fermes,
            ep.failures.len(),
            etat.abonnes.len(),
            servis,
            refuses,
            sm,
            sn,
            sf
        );
        j.noter(t, &ligne);
    }
    etat.dernier = Some(Dernier { ep, bases: lot.obs });
    publier_etat(etat, false);
}

/// Ce qui, en changeant, fait écrire l'état du moteur tout de suite : les bases mises de côté
/// et les zones retirées par le témoin.
fn signature_importante(etat: &Etat) -> String {
    let Some(r) = etat.reseau.as_ref() else {
        return String::new();
    };
    let mut s = bases_de_cote(&etat.noms, r.bases.as_ref()).join(",");
    if let Some(sv) = etat.surveillance.as_ref() {
        let zones: Vec<String> = (0..r.core.triangles.len())
            .filter(|z| sv.garde.retiree(*z))
            .map(|z| z.to_string())
            .collect();
        s.push('|');
        s.push_str(&zones.join(","));
    }
    s
}

/// Écrit l'état du moteur s'il est demandé et dû (cadence, changement important, ou `forcer`).
fn publier_etat(etat: &mut Etat, forcer: bool) {
    let Some(mut service) = etat.etat_service.take() else {
        return;
    };
    let signature = signature_importante(etat);
    if forcer || service.ecrivain.du(&signature) {
        let e = etat_du_service(etat, &mut service.suivi, service.mode);
        service.ecrivain.ecrire(e, &signature);
    } else if service.vue != etat.dernier_traite {
        maillage_et_temoins(etat, &mut service.suivi);
    }
    service.vue = etat.dernier_traite;
    etat.etat_service = Some(service);
}

/// Bases, liaisons, triangles et témoin à la dernière époque, vus par le suivi.
fn maillage_et_temoins(
    etat: &Etat,
    suivi: &mut es::Suivi,
) -> (es::EtatMaillage, Vec<es::TemoinEtat>) {
    let k = etat.dernier_traite;
    let t = k
        .map(|k| es::unix_de(Epoch::new(k, 0.0)))
        .unwrap_or_else(es::maintenant_unix);
    let maillage = match etat.reseau.as_ref() {
        Some(r) => {
            let muettes: Vec<bool> = (0..etat.noms.len())
                .map(|b| k.is_some_and(|k| !attendue(etat, b, k)))
                .collect();
            suivi.maillage(&es::EntreeReseau {
                core: &r.core,
                epoch: etat.dernier.as_ref().map(|d| &d.ep),
                surveillance: r.bases.as_ref(),
                muettes: &muettes,
                t,
            })
        }
        None => es::EtatMaillage::vide(),
    };
    let mut temoins = Vec::new();
    if let Some(s) = etat.surveillance.as_ref() {
        let n = etat.reseau.as_ref().map_or(0, |r| r.core.triangles.len());
        let retiree = (0..n).any(|z| s.garde.retiree(z));
        temoins.push(suivi.temoin(
            &s.temoin.nom,
            s.temoin.arp.as_ref(),
            retiree,
            s.ecart_fixe_m,
            t,
        ));
    }
    (maillage, temoins)
}

/// Un rover pour l'état du moteur : sa session, sa tuile de 0,05°, ce qu'il a reçu.
fn rover_vu(a: &Abonne) -> es::RoverVu {
    let (tlat, tlon) = tuile(a.lat_deg, a.lon_deg);
    es::RoverVu {
        session: a.suivi.session.clone(),
        mode: if a.exact {
            es::ModeRover::Vrs
        } else {
            es::ModeRover::Vbs
        },
        tuile: Some((identifiant_tuile(a.lat_deg, a.lon_deg), tlat, tlon)),
        regle: a.suivi.regle,
        servi_par: if a.exact {
            es::ServiPar::Personnelle
        } else {
            es::ServiPar::Tuile
        },
        servi: a.suivi.servi,
        depuis: a.suivi.depuis,
        fixe_annonce: a.suivi.fixe_annonce,
        triangle: a.suivi.triangle,
    }
}

/// L'état du moteur (contrat 22) tel que le service le voit à sa dernière époque.
fn etat_du_service(etat: &Etat, suivi: &mut es::Suivi, mode: es::Mode) -> es::EtatReseau {
    let k = etat.dernier_traite;
    let epoque = k.map(|k| es::unix_de(Epoch::new(k, 0.0)));
    let (maillage, temoins) = maillage_et_temoins(etat, suivi);
    let reglages = es::ReglagesEtat {
        mode,
        tuile_km: None,
        pente_max_cm: None,
        refus_avant_renvoi_s: Some(etat.refus_avant_renvoi_s),
        // Les rovers sont rangés dans la grille de 0,05° (`tuile`, `identifiant_tuile`), quel
        // que soit le mode : c'est la seule position qu'en garde l'état.
        tuiles: Some(es::geometrie_grille_degres()),
    };
    let mut e = suivi.etat(epoque, reglages, maillage);
    e.cadence_s = k.map(|_| etat.intervalle_s.max(1) as u64);
    e.temoins = temoins;
    let rovers: Vec<es::RoverVu> = etat.abonnes.iter().map(rover_vu).collect();
    e.tuiles = es::tuiles_des_rovers(&rovers, etat.reseau.as_ref().map(|r| &r.core));
    let flux_tuiles = e.tuiles.iter().filter(|t| t.servie).count();
    let flux_personnels = rovers
        .iter()
        .filter(|r| r.mode == es::ModeRover::Vrs && r.servi)
        .count();
    e.charge = suivi.charge(rovers.len(), flux_tuiles, flux_personnels);
    e.rovers = es::rovers_etat(&rovers);
    e
}

fn regle(motif: Motif) -> &'static str {
    match motif {
        Motif::HorsDuReseau => "HORS",
        Motif::TriangleOuvert => "OUVERT",
        Motif::TropPeuDeSatellites => "PEU",
    }
}

/// Temps sans époque valide (s) avant de fermer le flux d'un rover déjà servi, par défaut. À
/// 1 Hz, trois époques refusées de suite ; à 30 s, la première. Un accroc d'une ou deux
/// secondes ne renvoie pas le rover sur la base la plus proche, où il resterait au moins une
/// minute (le temps que le caster redemande la station virtuelle).
const REFUS_AVANT_RENVOI_S: f64 = 3.0;

/// `--refus-avant-renvoi-s S` (secondes, positif ou nul ; 0 : dès le premier refus).
fn refus_avant_renvoi_s(o: &Options) -> Result<f64, String> {
    let s = o.nombre("refus-avant-renvoi-s", REFUS_AVANT_RENVOI_S)?;
    if s < 0.0 {
        return Err("--refus-avant-renvoi-s : secondes positives attendues".into());
    }
    Ok(s)
}

/// Ce que devient un rover déjà servi, à une époque.
#[derive(Debug, PartialEq)]
enum Suite {
    /// L'époque lui est envoyée.
    Servir,
    /// Sa zone est retirée (`TEMOIN`, `BASE`) : la station virtuelle y est peut-être fausse.
    Retiree(&'static str),
    /// L'époque est refusée (règles `HORS`, `OUVERT`, `PEU`) : rien ne lui est envoyé.
    Refusee(&'static str),
    /// Rien à décider cette époque (pas de calcul à sa position) : il attend la suivante.
    Attendre,
}

fn suite_abonne(decision: Option<&Decision>, retiree: impl Fn(Option<usize>) -> bool) -> Suite {
    match decision {
        Some(Decision::Sert(faite)) if retiree(faite.triangle) => {
            Suite::Retiree("zone retirée (station témoin ou base mise de côté)")
        }
        Some(Decision::Sert(_)) => Suite::Servir,
        Some(Decision::Refuse { motif, .. }) => Suite::Refusee(regle(*motif)),
        None => Suite::Attendre,
    }
}

/// Liaisons (paires de bases) et stations de surveillance seulement.
type SurveillanceSeule = (Vec<(String, String)>, Vec<String>);

/// `--liaisons-surveillance A-B,C-D` et `--stations-surveillance NOM,…` (noms courts des bases,
/// quatre lettres : les noms plus longs sont coupés à la lecture des fichiers).
fn surveillance_seule(o: &Options) -> Result<SurveillanceSeule, String> {
    let mut liaisons = Vec::new();
    for paire in o.liste("liaisons-surveillance") {
        match paire.split_once('-') {
            Some((a, b)) if !a.is_empty() && !b.is_empty() && a != b => {
                liaisons.push((a.to_string(), b.to_string()));
            }
            _ => {
                return Err(format!(
                    "--liaisons-surveillance : BASE-BASE attendu, lu « {paire} »"
                ))
            }
        }
    }
    Ok((liaisons, o.liste("stations-surveillance")))
}

/// Faut-il fermer le flux du rover maintenant (époque `t`, seconde GNSS) ? Oui tout de suite si
/// sa zone est retirée ; oui à une époque refusée si sa dernière époque valide date d'au moins
/// `seuil_s` secondes (ou s'il n'en a jamais eu). Une époque servie devient la dernière valide ;
/// une époque sans décision ne change rien. Rend la raison écrite au journal.
///
/// Avant le 19/11, un refus gardait la connexion ouverte sans rien envoyer : le caster ne
/// repliait le rover qu'après 60 s sans données (`source_read_timeout`).
fn renvoyer(
    derniere_valide: &mut Option<i64>,
    t: i64,
    suite: &Suite,
    seuil_s: f64,
) -> Option<String> {
    match suite {
        Suite::Retiree(raison) => Some((*raison).to_string()),
        Suite::Refusee(regle) => match *derniere_valide {
            Some(d) if ((t - d) as f64) < seuil_s => None,
            Some(d) => Some(format!("{} s sans époque valide, règle {regle}", t - d)),
            None => Some(format!("aucune époque valide, règle {regle}")),
        },
        Suite::Servir => {
            *derniere_valide = Some(t);
            None
        }
        Suite::Attendre => None,
    }
}

/// Lit ce que le caster a renvoyé (GGA du rover). Faux si la connexion est fermée.
fn lire_gga(a: &mut Abonne) -> bool {
    let mut tmp = [0u8; 1024];
    loop {
        match a.flux.read(&mut tmp) {
            Ok(0) => return false,
            Ok(n) => a.tampon.extend_from_slice(&tmp[..n]),
            Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => break,
            Err(e) if e.kind() == std::io::ErrorKind::TimedOut => break,
            Err(_) => return false,
        }
    }
    while let Some(i) = a.tampon.iter().position(|&c| c == b'\n') {
        let ligne: Vec<u8> = a.tampon.drain(..=i).collect();
        if let Some(g) = parse_gga(String::from_utf8_lossy(&ligne).trim()) {
            a.suivi.fixe_annonce = Some(g.quality == 4);
            let alt = g.alt_m.unwrap_or(a.alt_m);
            if !a.exact || deplace((a.lat_deg, a.lon_deg, a.alt_m), (g.lat, g.lon, alt)) {
                a.lat_deg = g.lat;
                a.lon_deg = g.lon;
                a.alt_m = alt;
            }
        }
    }
    if a.tampon.len() > 4096 {
        a.tampon.clear();
    }
    true
}

/// Déplacement du rover (m) en deçà duquel la station virtuelle servie à sa position ne bouge
/// pas. Le caster donne d'abord la position dans l'adresse de la demande, arrondie au millionième
/// de degré (une dizaine de centimètres), puis relaie les GGA du rover, plus fines : suivre cet
/// écart déplaçait la station virtuelle de 9 cm dix secondes après chaque connexion, et le rover
/// repartait de zéro. À 30 s la première époque arrivait après la première GGA : rien ne se voyait.
const DEPLACEMENT_MIN_M: f64 = 1.0;

/// Vrai si le point `b` (latitude et longitude en degrés, altitude en mètres) est à plus de
/// [`DEPLACEMENT_MIN_M`] du point `a`.
fn deplace(a: (f64, f64, f64), b: (f64, f64, f64)) -> bool {
    const M_PAR_DEGRE: f64 = 111_320.0;
    let nord = (b.0 - a.0) * M_PAR_DEGRE;
    let est = (b.1 - a.1) * M_PAR_DEGRE * a.0.to_radians().cos();
    let haut = b.2 - a.2;
    (nord * nord + est * est + haut * haut).sqrt() > DEPLACEMENT_MIN_M
}

/// Où l'on demande la station virtuelle.
#[derive(Clone, Copy)]
struct Point {
    lat_deg: f64,
    lon_deg: f64,
    alt_m: f64,
    station_id: u16,
}

/// Ce que le réseau sait à une époque.
struct Vue<'a> {
    reseau: &'a Reseau,
    ep: &'a NetEpoch,
    bases: &'a [Option<EpochObs>],
    nav: &'a NavStore,
}

fn demande_en<'a>(vue: &'a Vue<'a>, refs: &'a [Option<&'a EpochObs>], p: Point) -> Demande<'a> {
    let g = Geodetic {
        lat: p.lat_deg.to_radians(),
        lon: p.lon_deg.to_radians(),
        h: p.alt_m,
    };
    let (est, nord) = vue.reseau.plan.projeter_geo(&g);
    Demande {
        nav: vue.nav,
        coords: &vue.reseau.coords,
        est_m: est,
        nord_m: nord,
        position: g.to_ecef(),
        bases: refs,
        station_id: p.station_id,
        hauteur_antenne_m: None,
        methode: Methode::Lineaire,
    }
}

fn juger_point(vue: &Vue<'_>, p: Point) -> Option<Decision> {
    let refs: Vec<Option<&EpochObs>> = vue.bases.iter().map(|b| b.as_ref()).collect();
    juger(&vue.reseau.core, vue.ep, &demande_en(vue, &refs, p))
}

/// Décide pour un rover et encode. Tuile : d'abord la position exacte, comme `service`.
fn decider(
    vue: &Vue<'_>,
    materiels: &[Option<ReceiverInfo>],
    reglages: &Reglages,
    a: &mut Abonne,
) -> Option<Decision> {
    let id = identifiant_tuile(a.lat_deg, a.lon_deg);
    let mut point = Point {
        lat_deg: a.lat_deg,
        lon_deg: a.lon_deg,
        alt_m: a.alt_m,
        station_id: id,
    };
    if !a.exact {
        let exacte = juger_point(vue, point)?;
        if matches!(exacte, Decision::Refuse { .. }) {
            return Some(exacte);
        }
        (point.lat_deg, point.lon_deg) = tuile(a.lat_deg, a.lon_deg);
    }
    let refs: Vec<Option<&EpochObs>> = vue.bases.iter().map(|b| b.as_ref()).collect();
    let demande = demande_en(vue, &refs, point);
    let mut decision = servir(&vue.reseau.core, vue.ep, &demande, &mut a.encodeur)?;
    if let Decision::Sert(faite) = &mut decision {
        ajouter_materiel(faite, materiels, reglages, id);
    }
    Some(decision)
}

/// Ajoute la 1033 de la base d'ancrage (antenne, récepteur), comme vbsd.
fn ajouter_materiel(
    faite: &mut Synthese,
    materiels: &[Option<ReceiverInfo>],
    reglages: &Reglages,
    id: u16,
) {
    if reglages.materiel_ancre {
        if let Some(info) = materiels.get(faite.ancrage).and_then(|m| m.as_ref()) {
            let mut info = info.clone();
            info.station_id = id;
            faite.rtcm.extend(encode_frame(&encode_1033(&info)));
        }
    }
}

/// La zone est retirée par la station témoin.
fn retiree(s: Option<&Surveillance>, zone: Option<usize>) -> bool {
    match (s, zone) {
        (Some(s), Some(z)) => s.garde.retiree(z),
        _ => false,
    }
}

/// Station témoin du service : la base, son jugement, ses journaux.
struct Surveillance {
    temoin: Temoin,
    garde: Garde,
    encodeur: Msm7Encoder,
    journal: Option<File>,
    alertes: Option<File>,
    retraits: u64,
    retours: u64,
    /// Remises à zéro du filtre du témoin (retrait, puis pendant le retrait).
    relances: u64,
    /// Biais connu du site (`--temoin-biais-site FICHIER`), s'il est demandé.
    site: Option<Site>,
    /// Écart à sa position connue (m, en trois dimensions) de la dernière époque fixée du
    /// témoin : pour l'état du moteur.
    ecart_fixe_m: Option<f64>,
}

/// Biais connu du site du témoin : son calage, son historique et le cœur qui contient le témoin
/// (la « vérité » de la sonde `gnss-vrs humide`), qui donne la mesure sans filtre.
struct Site {
    biais: BiaisSite,
    chemin: String,
    verite: Option<NetCore>,
    /// Mesure sans filtre par époque : brute, puis biais connu retiré (est, nord, haut ; m).
    mesures: BTreeMap<i64, ([f64; 3], [f64; 3])>,
}

/// Ouvre un journal en ajout ; écrit l'en-tête s'il est neuf.
fn journal_en_ajout(chemin: &str, entete: &str) -> Result<File, String> {
    let neuf = !std::path::Path::new(chemin).is_file();
    let mut f = std::fs::OpenOptions::new()
        .create(true)
        .append(true)
        .open(chemin)
        .map_err(|e| format!("{chemin} : {e}"))?;
    if neuf {
        writeln!(f, "{entete}").map_err(|e| format!("{chemin} : {e}"))?;
    }
    Ok(f)
}

impl Surveillance {
    fn nouvelle(o: &Options, nom: &str) -> Result<Self, String> {
        let mut reglages = ReglagesTemoin::default();
        for (cle, valeur) in [
            ("temoin-retour-s", &mut reglages.retour_s),
            ("temoin-biais-plan-m", &mut reglages.biais_plan_m),
            ("temoin-biais-haut-m", &mut reglages.biais_haut_m),
            ("temoin-relance-s", &mut reglages.relance_s),
        ] {
            if o.texte(cle).is_some() {
                *valeur = o.nombre(cle, *valeur)?.max(0.0);
            }
        }
        let journal = match o.texte("journal-temoin") {
            Some(c) => Some(journal_en_ajout(
                c,
                "sod,zone,fixe,est_mm,nord_mm,haut_mm,fausse,retiree,sf_haut_mm,sf_corrige_haut_mm",
            )?),
            None => None,
        };
        let alertes = match o.texte("alertes") {
            Some(c) => Some(journal_en_ajout(c, "sod,evenement,temoin,zone,raison")?),
            None => None,
        };
        let site = match o.texte("temoin-biais-site") {
            Some(chemin) => {
                let historique = match std::fs::read_to_string(chemin) {
                    Ok(t) => biais_site::lire_historique(&t),
                    Err(e) if e.kind() == std::io::ErrorKind::NotFound => Vec::new(),
                    Err(e) => return Err(format!("{chemin} : {e}")),
                };
                let biais = BiaisSite::new(ReglagesSite::default(), historique);
                eprintln!(
                    "reseau : station témoin {nom} : {} ({} jour(s) dans {chemin})",
                    biais.etat().texte(),
                    biais.historique().len()
                );
                Some(Site {
                    biais,
                    chemin: chemin.to_string(),
                    verite: None,
                    mesures: BTreeMap::new(),
                })
            }
            None => None,
        };
        Ok(Surveillance {
            temoin: Temoin::new(nom),
            garde: Garde::new(reglages),
            encodeur: Msm7Encoder::new(),
            journal,
            alertes,
            retraits: 0,
            retours: 0,
            relances: 0,
            site,
            ecart_fixe_m: None,
        })
    }

    /// Une époque du réseau : la station virtuelle au témoin, puis ce que le témoin a pu
    /// calculer (ses mesures arrivent à leur rythme), jugé et noté.
    fn epoque(
        &mut self,
        vue: &Vue<'_>,
        materiels: &[Option<ReceiverInfo>],
        reglages: &Reglages,
        noms: &[String],
        t: Epoch,
    ) {
        if let Some(arp) = self.temoin.arp {
            let g = Geodetic::from_ecef(&arp);
            let (lat, lon) = (g.lat.to_degrees(), g.lon.to_degrees());
            let id = identifiant_tuile(lat, lon);
            let point = Point {
                lat_deg: lat,
                lon_deg: lon,
                alt_m: g.h,
                station_id: id,
            };
            let refs: Vec<Option<&EpochObs>> = vue.bases.iter().map(|b| b.as_ref()).collect();
            let demande = demande_en(vue, &refs, point);
            if let Some(Decision::Sert(mut faite)) =
                servir(&vue.reseau.core, vue.ep, &demande, &mut self.encodeur)
            {
                ajouter_materiel(&mut faite, materiels, reglages, id);
                self.temoin.virtuelle(t, &faite.rtcm, faite.triangle);
            }
        }
        self.mesurer_site(vue, reglages, t);
        for (zone, c) in self.temoin.calculer(vue.nav, &reglages.atx) {
            if c.fixe {
                self.ecart_fixe_m = Some(c.plan_m().hypot(c.haut_m));
            }
            let sans_filtre = self
                .site
                .as_ref()
                .and_then(|s| s.mesures.get(&cle(c.t)).copied());
            let calage = self.site.as_ref().filter(|s| s.biais.etat().connu());
            let evenement = zone.and_then(|z| match calage {
                Some(_) => self
                    .garde
                    .noter_sans_filtre(z, &c, sans_filtre.map(|m| m.1)),
                None => self.garde.noter(z, &c),
            });
            if zone.is_some_and(|z| self.garde.prendre_relance(z)) {
                self.temoin.relancer();
                self.relances += 1;
                eprintln!(
                    "reseau : station témoin {} : filtre remis à zéro à {} s du jour",
                    self.temoin.nom,
                    sod(c.t)
                );
            }
            if let Some(j) = self.journal.as_mut() {
                let mm =
                    |v: Option<f64>| v.map(|x| format!("{:.1}", x * 1000.0)).unwrap_or_default();
                let _ = writeln!(
                    j,
                    "{},{},{},{:.1},{:.1},{:.1},{},{},{},{}",
                    sod(c.t),
                    zone.map(|z| nom_zone(vue, noms, z)).unwrap_or_default(),
                    u8::from(c.fixe),
                    c.est_m * 1000.0,
                    c.nord_m * 1000.0,
                    c.haut_m * 1000.0,
                    u8::from(c.fausse(self.garde.reglages())),
                    u8::from(zone.is_some_and(|z| self.garde.retiree(z))),
                    mm(sans_filtre.map(|m| m.0[2])),
                    mm(sans_filtre.map(|m| m.1[2]))
                );
            }
            let Some(e) = evenement else {
                continue;
            };
            let (quand, quoi, z, raison) = match e {
                Evenement::Retrait { t, zone, raison } => {
                    self.retraits += 1;
                    let raison = match self.site.as_ref() {
                        Some(s) => format!("{raison} ; {}", s.biais.etat().texte()),
                        None => raison,
                    };
                    (t, "retrait", zone, raison)
                }
                Evenement::Retour { t, zone } => {
                    self.retours += 1;
                    (
                        t,
                        "retour",
                        zone,
                        "le témoin fixe de nouveau juste".to_string(),
                    )
                }
            };
            let zone = nom_zone(vue, noms, z);
            eprintln!(
                "reseau : ALERTE station témoin {} : {quoi} de la zone {zone} à {} s du jour : {raison}",
                self.temoin.nom,
                sod(quand)
            );
            if let Some(a) = self.alertes.as_mut() {
                let _ = writeln!(
                    a,
                    "{},{quoi},{},{zone},\"{}\"",
                    sod(quand),
                    self.temoin.nom,
                    raison.replace('"', "'")
                );
                let _ = a.flush();
            }
        }
    }
}

impl Surveillance {
    /// Une alerte qui ne vient pas du témoin (surveillance des bases), dans `alertes.csv`.
    fn alerte(&mut self, sod: i64, quoi: &str, texte: &str) {
        if let Some(a) = self.alertes.as_mut() {
            let _ = writeln!(a, "{sod},{quoi},,,\"{}\"", texte.replace('"', "'"));
            let _ = a.flush();
        }
    }

    /// Une base a reçu une nouvelle position : le cœur de vérité du témoin la prend aussi.
    fn base_deplacee(&mut self, base: usize, repere: V3) {
        if let Some(v) = self.site.as_mut().and_then(|s| s.verite.as_mut()) {
            v.deplacer_station(base, repere);
        }
    }

    /// Biais connu du site : la mesure sans filtre du témoin à l'époque `t` (celle de la sonde
    /// `gnss-vrs humide`), brute et carte connue retirée ; elle nourrit aussi l'apprentissage.
    fn mesurer_site(&mut self, vue: &Vue<'_>, reglages: &Reglages, t: Epoch) {
        let Some(site) = self.site.as_mut() else {
            return;
        };
        let (Some(arp), Some(info)) = (self.temoin.arp, self.temoin.materiel.as_ref()) else {
            return;
        };
        let core = &vue.reseau.core;
        if site.verite.is_none() {
            // Le témoin entre dans un second cœur, décrit comme une base à sa naissance.
            let attente: Vec<&EpochObs> = self.temoin.mesures_en_attente().collect();
            if attente.len() < reglages.amorce.max(1) {
                return;
            }
            let mut st = NetStation::new(&self.temoin.nom, arp);
            st.antenna = reglages
                .atx
                .receiver_or_no_radome(&info.antenna, &info.antenna_serial)
                .map(|(m, _)| m.clone());
            st.receiver = info.receiver.clone();
            let mut suivi = L2Tracked::default();
            for obs in &attente {
                suivi.add(obs);
                for s in &obs.sats {
                    for x in s.signals.iter().filter(|x| x.phase.is_some()) {
                        st.bands.entry(s.sat.sys).or_default().insert(x.sig.band);
                        st.phase_codes
                            .entry((s.sat.sys, x.sig.band))
                            .or_default()
                            .insert(x.sig.attr);
                    }
                }
            }
            st.l2_tracked = Some(suivi);
            let mut stations = core.stations.clone();
            stations.push(st);
            site.verite = Some(NetCore::new(core.cfg.clone(), stations));
            eprintln!(
                "reseau : station témoin {} : cœur de vérité créé pour la mesure sans filtre",
                self.temoin.nom
            );
        }
        let Some(verite) = site.verite.as_mut() else {
            return;
        };
        let mut bases: Vec<Option<&EpochObs>> = vue.bases.iter().map(|b| b.as_ref()).collect();
        bases.push(self.temoin.mesure_a(t));
        let ep_v = verite.process(t, &bases, vue.nav);
        let (est, nord) = vue.reseau.plan.projeter(&arp);
        let champ = crate::interpoler(
            core,
            vue.ep,
            est,
            nord,
            &vue.reseau.coords,
            Methode::Lineaire,
        );
        if !champ.interieur {
            return;
        }
        let r = Reseaux {
            coeur: core,
            verite,
            ep_v: &ep_v,
            nav: vue.nav,
        };
        let mut vues = Vec::new();
        let Some(brut) = erreur_position(&r, &champ, arp, core.stations.len(), t, &mut vues) else {
            return;
        };
        let mesures: Vec<Mesure> = vues
            .iter()
            .map(|v| Mesure {
                systeme: v.sat.chars().next().unwrap_or('?'),
                az_deg: v.az_deg,
                el_deg: v.el_deg,
                e_m: v.e_m,
            })
            .collect();
        let corrigees: Vec<_> = vues
            .iter()
            .zip(&mesures)
            .map(|(v, m)| (v.visee.0, site.biais.corriger(m), v.visee.2, v.visee.3))
            .collect();
        let Some(reste) = decalage(&corrigees) else {
            return;
        };
        let brut = [brut.0, brut.1, brut.2];
        let reste = [reste.0, reste.1, reste.2];
        site.mesures.insert(cle(t), (brut, reste));
        site.mesures.retain(|k, _| *k > cle(t) - 600);
        if let Some(f) = site.biais.noter(t, &mesures, brut, reste) {
            self.annoncer(f);
        }
    }

    /// Fin du jumeau : le jour en cours se ferme et s'écrit dans l'historique.
    fn terminer(&mut self) {
        if let Some(f) = self.site.as_mut().and_then(|s| s.biais.fermer()) {
            self.annoncer(f);
        }
    }

    /// Un jour fermé : historique écrit, état affiché, alerte si le site a changé.
    fn annoncer(&mut self, f: Fermeture) {
        let Some(site) = self.site.as_ref() else {
            return;
        };
        if let Err(e) = std::fs::write(
            &site.chemin,
            biais_site::ecrire_historique(site.biais.historique()),
        ) {
            eprintln!("reseau : {} : {e}", site.chemin);
        }
        eprintln!(
            "reseau : station témoin {} : jour {} fermé ({} époques) : mesure sans filtre {:+.0} mm en hauteur{} ; {}",
            self.temoin.nom,
            biais_site::aaaa_jjj(f.jour.jour),
            f.jour.epoques,
            f.jour.enu_m[2] * 1000.0,
            f.reste_m
                .map(|r| format!(", reste {:+.0} mm une fois le biais connu retiré", r[2] * 1000.0))
                .unwrap_or_default(),
            f.etat.texte()
        );
        if let Some(c) = f.changement {
            eprintln!("reseau : ALERTE station témoin {} : {c}", self.temoin.nom);
            if let Some(a) = self.alertes.as_mut() {
                let _ = writeln!(
                    a,
                    "{},changement,{},,\"{}\"",
                    biais_site::aaaa_jjj(f.jour.jour),
                    self.temoin.nom,
                    c.replace('"', "'")
                );
                let _ = a.flush();
            }
        }
    }
}

/// Réglages de la surveillance des bases : ceux du service, sauf `--bases-stable-s` (durée sans
/// retour avant la nouvelle position) et `--bases-calme-s` (calme avant la réintégration),
/// raccourcis pour les essais (`scripts/e2e-repli-vrs.sh`).
fn reglages_bases(o: &Options) -> Result<ReglagesBases, String> {
    let mut r = ReglagesBases::default();
    for (cle, valeur) in [
        ("bases-stable-s", &mut r.stable_s),
        ("bases-calme-s", &mut r.calme_s),
    ] {
        *valeur = o.nombre(cle, *valeur)?.max(0.0);
    }
    Ok(r)
}

/// Surveillance des bases à une époque : journal, alerte, et nouvelle position appliquée d'office
/// (jumeau) ou proposée. Rend le nombre de bases mises de côté à cette époque, et les
/// événements (pour l'état du moteur).
fn surveiller_bases(
    reseau: &mut Reseau,
    ep: &NetEpoch,
    nav: &NavStore,
    t: Epoch,
    noms: &[String],
    auto: bool,
    mut surveillance: Option<&mut Surveillance>,
) -> (u64, Vec<EvenementBase>) {
    let Some(bases) = reseau.bases.as_mut() else {
        return (0, Vec::new());
    };
    let mut ecartees = 0;
    let mut vus = Vec::new();
    let nom = |i: usize| noms.get(i).map_or("?", |n| n.as_str()).to_string();
    for e in bases.noter(&reseau.core, ep, nav, t) {
        vus.push(e.clone());
        let (quoi, texte) = match &e {
            EvenementBase::Ecartee { base, saut_m, .. } => {
                ecartees += 1;
                (
                    "base_ecartee",
                    format!(
                        "base {} : antenne déplacée de {:+.0} mm est, {:+.0} mm nord, {:+.0} mm en hauteur (vu par ses voisines) ; mise de côté, ses zones sont retirées",
                        nom(*base),
                        saut_m[0] * 1000.0,
                        saut_m[1] * 1000.0,
                        saut_m[2] * 1000.0
                    ),
                )
            }
            EvenementBase::Revenue { base, .. } => (
                "base_revenue",
                format!(
                    "base {} : revenue à sa position déclarée ; réintégrée après 30 minutes de calme",
                    nom(*base)
                ),
            ),
            EvenementBase::Reintegree { base, .. } => (
                "base_reintegree",
                format!("base {} : réintégrée dans le service", nom(*base)),
            ),
            EvenementBase::SuiviPerdu { base, .. } => (
                "base_suivi_perdu",
                format!(
                    "base {} : mise de côté et plus suivie (liaisons défixées ou muettes) ; on ne sait plus où elle est : elle reste de côté jusqu'à la décision de l'administrateur",
                    nom(*base)
                ),
            ),
            EvenementBase::NouvellePosition {
                base,
                saut_m,
                repere,
                ..
            } => {
                let quoi = if auto {
                    reseau.core.deplacer_station(*base, *repere);
                    bases.position_appliquee(*base, t);
                    if let Some(s) = surveillance.as_deref_mut() {
                        s.base_deplacee(*base, *repere);
                    }
                    "appliquée (jumeau) ; réintégrée après 30 minutes de calme"
                } else {
                    "proposée à l'administrateur ; la base reste de côté jusqu'à son accord"
                };
                (
                    "base_position",
                    format!(
                        "base {} : nouvelle position stable depuis une heure ({:+.0} mm est, {:+.0} mm nord, {:+.0} mm en hauteur ; X {:.3} Y {:.3} Z {:.3}), {quoi}",
                        nom(*base),
                        saut_m[0] * 1000.0,
                        saut_m[1] * 1000.0,
                        saut_m[2] * 1000.0,
                        repere[0],
                        repere[1],
                        repere[2]
                    ),
                )
            }
        };
        eprintln!("reseau : ALERTE {texte} ({} s du jour)", sod(t));
        if let Some(s) = surveillance.as_deref_mut() {
            s.alerte(sod(t), quoi, &texte);
        }
    }
    (ecartees, vus)
}

/// Note les événements de la surveillance des bases dans l'état du moteur, s'il est demandé.
fn noter_bases(etat: &mut Etat, evenements: &[EvenementBase]) {
    if let Some(s) = etat.etat_service.as_mut() {
        for e in evenements {
            s.suivi.noter_base(e, &etat.noms, etat.position_auto);
        }
    }
}

/// Nom d'une zone : les trois bases du triangle.
fn nom_zone(vue: &Vue<'_>, noms: &[String], z: usize) -> String {
    vue.reseau
        .core
        .triangles
        .get(z)
        .map(|t| {
            t.stations
                .iter()
                .map(|i| noms.get(*i).map_or("?", |n| n.as_str()))
                .collect::<Vec<_>>()
                .join("-")
        })
        .unwrap_or_else(|| format!("triangle {z}"))
}

/// Première réponse à un rover : en-tête et première époque, ou 404.
fn accueillir_abonne(etat: &mut Etat, reglages: &Reglages, mut a: Abonne) {
    let (Some(reseau), Some(dernier)) = (etat.reseau.as_ref(), etat.dernier.as_ref()) else {
        let _ = a
            .flux
            .write_all(&refus_simple(a.ntrip1, "VIDE", "pas de reseau").octets());
        eprintln!("reseau : rover refusé, règle VIDE");
        return;
    };
    let vue = Vue {
        reseau,
        ep: &dernier.ep,
        bases: &dernier.bases,
        nav: &etat.nav,
    };
    let decision = decider(&vue, &etat.materiels, reglages, &mut a);
    let (tlat, tlon) = tuile(a.lat_deg, a.lon_deg);
    let mut rep = refus_simple(a.ntrip1, "VIDE", "demande illisible");
    rep.station_id = identifiant_tuile(a.lat_deg, a.lon_deg);
    rep.tuile_lat_deg = tlat;
    rep.tuile_lon_deg = tlon;
    match decision {
        Some(Decision::Sert(faite)) if retiree(etat.surveillance.as_ref(), faite.triangle) => {
            rep.regle = "TEMOIN";
            rep.raison = "zone retiree par la station temoin".into();
            rep.qualite = Some(Decision::Sert(faite).qualite());
            let _ = a.flux.write_all(&rep.octets());
            eprintln!("reseau : rover refusé, règle TEMOIN");
        }
        Some(Decision::Sert(faite)) if vue.reseau.zone_ecartee(faite.triangle) => {
            rep.regle = "BASE";
            rep.raison = "zone retiree : une de ses bases est mise de cote".into();
            rep.qualite = Some(Decision::Sert(faite).qualite());
            let _ = a.flux.write_all(&rep.octets());
            eprintln!("reseau : rover refusé, règle BASE");
        }
        Some(Decision::Sert(faite)) => {
            rep.statut = 200;
            rep.regle = "VRS";
            rep.raison = "station virtuelle".into();
            rep.qualite = Some(Decision::Sert(faite.clone()).qualite());
            let triangle = faite.triangle;
            rep.rtcm = faite.rtcm;
            if a.flux.write_all(&rep.octets()).is_err() || a.flux.set_nonblocking(true).is_err() {
                return;
            }
            a.servies = 1;
            a.derniere_valide = etat.dernier_traite;
            a.suivi = SuiviRover {
                session: es::session_nouvelle(
                    etat.abonnes.iter().map(|x| x.suivi.session.as_str()),
                ),
                depuis: etat
                    .dernier_traite
                    .map(|k| es::unix_de(Epoch::new(k, 0.0)))
                    .unwrap_or_else(es::maintenant_unix),
                regle: es::Regle::Ok,
                servi: true,
                triangle,
                fixe_annonce: None,
            };
            eprintln!(
                "reseau : rover servi à {:.5} {:.5} ({})",
                a.lat_deg,
                a.lon_deg,
                if a.exact { "position" } else { "tuile" }
            );
            etat.abonnes.push(a);
        }
        Some(Decision::Refuse { motif, qualite }) => {
            rep.regle = regle(motif);
            rep.raison = if qualite.raison.is_empty() {
                rep.regle.to_string()
            } else {
                qualite.raison.clone()
            };
            rep.qualite = Some(qualite);
            let _ = a.flux.write_all(&rep.octets());
            eprintln!("reseau : rover refusé, règle {}", rep.regle);
        }
        None => {
            let _ = a.flux.write_all(&rep.octets());
        }
    }
}

/// Jumeau hors ligne du service : les fichiers du jour passent par le même chemin que le
/// direct (trames RTCM, époque par époque, même état), sans caster ni horloge, en quelques
/// secondes. Sert à expliquer un écart entre le direct et `gnss-vrs preuve`, une cause à la fois :
///
/// - `--mesures flux|fichier` : les mesures passent par une trame MSM7, ou telles quelles ;
/// - `--ephemerides flux|fichier` : seulement les éphémérides déjà diffusées (GPS et Galileo
///   I/NAV), ou tout le fichier du jour comme le banc hors ligne ;
/// - `--entete flux|fichier` : bandes, codes et suivi L2 vus pendant l'amorce, ou ceux de
///   l'en-tête RINEX et du fichier entier comme le banc hors ligne ;
/// - `--verrou flux|fichier` (avec les mesures en flux) : le temps de verrouillage et
///   l'indicateur de saut sont ceux que la trame transporte, ou ceux du fichier ;
/// - `--amorce N` : époques avant la naissance du cœur ;
/// - `--temoin oui` : la cible est aussi station témoin (voir [`crate::temoin`]), avec
///   `--journal-temoin` et `--alertes` comme le service ;
/// - `--etat-service FICHIER` : l'état du moteur (contrat 22) comme le service, écrit à la
///   cadence et aux changements importants, puis une dernière fois à la fin de la fenêtre ;
/// - `--deplacer STATION:début:montée_m` : comme le rejeu, l'antenne d'une base monte en cours
///   de fenêtre sans que sa position déclarée change.
///
/// Écrit le compte des décisions à la position de la cible, et `--journal` une ligne par époque.
pub(crate) fn jumeau(o: &Options) -> Result<(), String> {
    use super::rejeu::{montee, trames_ephemerides, triplets, Verrous};
    use super::{fenetre, gps_galileo, Jeu};
    use crate::preuve::{bandes_de, codes_de};

    let choix = |cle: &str| -> Result<bool, String> {
        match o.texte(cle).unwrap_or("flux") {
            "flux" => Ok(true),
            "fichier" => Ok(false),
            autre => Err(format!("--{cle} : flux ou fichier, lu « {autre} »")),
        }
    };
    let (mesures_flux, eph_flux, entete_flux) =
        (choix("mesures")?, choix("ephemerides")?, choix("entete")?);
    let verrou_flux = choix("verrou")?;
    let (mut signaux_fichier, mut signaux_flux) = (0u64, 0u64);
    // Par constellation et signal : [codes, phases, satellites] du fichier puis des trames.
    let mut detail: BTreeMap<(char, u8, char), [u64; 4]> = BTreeMap::new();
    let (mut sats_fichier, mut sats_flux) = (0u64, 0u64);
    let jeu = Jeu::ouvrir(o)?;
    let (debut, fin) = fenetre(o)?;
    let cible_nom = jeu.nom_complet(o.requis("cible")?)?;
    let cible = jeu.charger(cible_nom)?;
    let mut fichiers = Vec::new();
    for nom in jeu.stations.iter().filter(|n| **n != cible_nom) {
        fichiers.push(jeu.charger(nom)?);
    }
    let g = Geodetic::from_ecef(&cible.arp);
    let reglages = Reglages {
        horloge: Horloge::nouvelle(o)?,
        attente: Duration::from_secs(86_400),
        amorce: o.nombre("amorce", 4.0)?.max(1.0) as usize,
        materiel_ancre: true,
        sonde: Some((g.lat.to_degrees(), g.lon.to_degrees(), g.h)),
        atx: jeu.atx.clone(),
        trou_max_s: None,
    };
    let mut journal = match o.texte("journal") {
        Some(chemin) => Some(File::create(chemin).map_err(|e| format!("{chemin} : {e}"))?),
        None => None,
    };
    let mut etat = Etat::nouveau(fichiers.iter().map(|f| f.court().to_string()).collect());
    let deplacements = triplets(o, "deplacer", "STATION:début:montée_m")?;
    let a_plat = quadruplets(o, "deplacer-plan", "STATION:début:est_m:nord_m")?;
    etat.bases_surveillees = o.texte("surveillance-bases") != Some("non");
    etat.reglages_bases = reglages_bases(o)?;
    etat.position_auto = o.texte("bases-position-auto") != Some("non");
    (etat.liaisons_surveillance, etat.stations_surveillance) = surveillance_seule(o)?;
    if o.texte("temoin") == Some("oui") {
        let mut s = Surveillance::nouvelle(o, cible.court())?;
        s.temoin.arp = Some(cible.arp);
        s.temoin.materiel = Some(ReceiverInfo {
            station_id: 0,
            antenna: cible.entete.antenna_type.trim_end().to_string(),
            antenna_serial: cible.entete.antenna_serial.trim().to_string(),
            receiver: cible.entete.receiver_type.trim().to_string(),
            ..Default::default()
        });
        etat.surveillance = Some(s);
    }
    etat.etat_service = EtatService::lire(o)?;
    let index_cible: BTreeMap<i64, usize> = cible
        .epochs
        .iter()
        .enumerate()
        .filter(|(_, e)| (debut..fin).contains(&sod(e.t)))
        .map(|(i, e)| (cle(e.t), i))
        .collect();
    let mut temoin_flux = (Msm7Encoder::new(), Feeder::new(), Verrous::default());
    if !entete_flux {
        etat.declares = Some(
            fichiers
                .iter()
                .map(|f| {
                    let mut suivi = L2Tracked::default();
                    for e in &f.epochs {
                        suivi.add(e);
                    }
                    Declare {
                        bandes: bandes_de(&f.entete.obs_types),
                        codes: codes_de(&f.entete.obs_types),
                        suivi,
                    }
                })
                .collect(),
        );
    }
    if !eph_flux {
        etat.nav = jeu.nav.clone();
    }
    for (b, f) in fichiers.iter().enumerate() {
        recevoir(
            &mut etat,
            &reglages,
            Message::Position {
                base: b,
                xyz: f.arp,
            },
        );
        let info = ReceiverInfo {
            station_id: b as u16 + 1,
            antenna: f.entete.antenna_type.trim_end().to_string(),
            antenna_serial: f.entete.antenna_serial.trim().to_string(),
            receiver: f.entete.receiver_type.trim().to_string(),
            ..Default::default()
        };
        recevoir(
            &mut etat,
            &reglages,
            Message::Materiel {
                base: b,
                info: Box::new(info),
            },
        );
    }
    // Époques de la fenêtre, toutes bases confondues, dans l'ordre.
    let mut instants: BTreeSet<i64> = BTreeSet::new();
    let index: Vec<BTreeMap<i64, usize>> = fichiers
        .iter()
        .map(|f| {
            f.epochs
                .iter()
                .enumerate()
                .filter(|(_, e)| (debut..fin).contains(&sod(e.t)))
                .map(|(i, e)| (cle(e.t), i))
                .collect::<BTreeMap<i64, usize>>()
        })
        .collect();
    for m in &index {
        instants.extend(m.keys().copied());
    }
    let mut encodeurs: Vec<Msm7Encoder> = fichiers.iter().map(|_| Msm7Encoder::new()).collect();
    let mut decodeurs: Vec<Feeder> = fichiers.iter().map(|_| Feeder::new()).collect();
    let mut verrous: Vec<Verrous> = fichiers.iter().map(|_| Verrous::default()).collect();
    let mut passe = Feeder::new();
    passe.keep_fresh = true;
    let mut dernieres_eph = i64::MIN / 2;
    let mut decisions: BTreeMap<&'static str, u64> = BTreeMap::new();
    let mut premiere: Option<i64> = None;
    let mut lignes = 0u64;
    if let Some(j) = journal.as_mut() {
        let _ = writeln!(j, "sod,decision,n_sat,fermes_min,bases,sats_fermes,echecs");
    }
    for k in instants {
        let t = Epoch::new(k, 0.0);
        if eph_flux && k - dernieres_eph >= 30 {
            passe.push(&trames_ephemerides(&jeu.nav, t), t);
            for e in passe.take_new_ephemerides() {
                recevoir(&mut etat, &reglages, Message::Ephemeride(Box::new(e)));
            }
            dernieres_eph = k;
        }
        for (b, f) in fichiers.iter().enumerate() {
            let Some(i) = index[b].get(&k) else {
                continue;
            };
            let mut e = gps_galileo(&f.epochs[*i]);
            verrous[b].dater(&mut e, 30.0);
            let h = montee(&deplacements, debut, f.court(), sod(e.t));
            let (de, dn) = a_plat_de(&a_plat, debut, f.court(), sod(e.t));
            if h != 0.0 || de != 0.0 || dn != 0.0 {
                crate::temoin::deplacer_antenne_enu(&mut e, &f.arp, [de, dn, h], &jeu.nav);
            }
            if mesures_flux {
                let mut octets = Vec::new();
                for charge in encodeurs[b].encode(&e, b as u16 + 1) {
                    octets.extend(encode_frame(&charge));
                }
                for mut recue in decodeurs[b].push(&octets, t) {
                    signaux_fichier += phases(&e);
                    signaux_flux += phases(&recue);
                    sats_fichier += e.sats.len() as u64;
                    sats_flux += recue.sats.len() as u64;
                    for (k, epoque) in [(0usize, &e), (2usize, &recue)] {
                        for sat in &epoque.sats {
                            let lettre = if sat.sat.sys == Sys::Gps { 'G' } else { 'E' };
                            for x in &sat.signals {
                                let c = detail.entry((lettre, x.sig.band, x.sig.attr)).or_default();
                                c[k] += u64::from(x.code.is_some());
                                c[k + 1] += u64::from(x.phase.is_some());
                            }
                        }
                    }
                    if !verrou_flux {
                        comme_le_fichier(&mut recue, &e);
                    }
                    recevoir(
                        &mut etat,
                        &reglages,
                        Message::Epoque {
                            base: b,
                            obs: Box::new(recue),
                        },
                    );
                }
            } else {
                recevoir(
                    &mut etat,
                    &reglages,
                    Message::Epoque {
                        base: b,
                        obs: Box::new(e),
                    },
                );
            }
        }
        // Le témoin mesure à la même époque, et passe par une trame comme les bases.
        if let (Some(s), Some(i)) = (etat.surveillance.as_mut(), index_cible.get(&k)) {
            let (encodeur, decodeur, verrou) = &mut temoin_flux;
            let mut e = gps_galileo(&cible.epochs[*i]);
            verrou.dater(&mut e, 30.0);
            let mut octets = Vec::new();
            for charge in encodeur.encode(&e, 999) {
                octets.extend(encode_frame(&charge));
            }
            for recue in decodeur.push(&octets, t) {
                s.temoin.mesure(recue);
            }
        }
        // Toutes les bases ont livré : le lot est mûr dès que le cœur existe.
        loop {
            if etat.reseau.is_none() {
                naitre(
                    &mut etat,
                    &Reglages {
                        attente: Duration::ZERO,
                        ..copie(&reglages)
                    },
                );
            }
            let Some((&premier, _)) = etat.lots.iter().next() else {
                break;
            };
            if etat.reseau.is_none() {
                break;
            }
            let Some(lot) = etat.lots.remove(&premier) else {
                break;
            };
            let instant = Epoch::new(premier, 0.0);
            let Some(reseau) = etat.reseau.as_mut() else {
                break;
            };
            let refs: Vec<Option<&EpochObs>> = lot.obs.iter().map(|x| x.as_ref()).collect();
            let ep = reseau.core.process(instant, &refs, &etat.nav);
            let (ecartees, evenements) = surveiller_bases(
                reseau,
                &ep,
                &etat.nav,
                instant,
                &etat.noms,
                etat.position_auto,
                etat.surveillance.as_mut(),
            );
            etat.bases_ecartees += ecartees;
            noter_bases(&mut etat, &evenements);
            let Some(reseau) = etat.reseau.as_mut() else {
                break;
            };
            etat.dernier_traite = Some(premier);
            let fermes: usize = ep
                .links
                .iter()
                .map(|l| l.sats.iter().filter(|x| x.closed).count())
                .sum();
            let vue = Vue {
                reseau,
                ep: &ep,
                bases: &lot.obs,
                nav: &etat.nav,
            };
            if let Some(s) = etat.surveillance.as_mut() {
                s.epoque(&vue, &etat.materiels, &reglages, &etat.noms, instant);
            }
            let d = juger_point(
                &vue,
                Point {
                    lat_deg: g.lat.to_degrees(),
                    lon_deg: g.lon.to_degrees(),
                    alt_m: g.h,
                    station_id: 1,
                },
            );
            let (nom, n_sat, fermes_min) = match &d {
                Some(Decision::Sert(s)) if retiree(etat.surveillance.as_ref(), s.triangle) => {
                    ("TEMOIN", s.n_sat, s.fermes_min)
                }
                Some(Decision::Sert(s)) if vue.reseau.zone_ecartee(s.triangle) => {
                    ("BASE", s.n_sat, s.fermes_min)
                }
                Some(Decision::Sert(s)) => ("SERT", s.n_sat, s.fermes_min),
                Some(Decision::Refuse { motif, qualite }) => {
                    (regle(*motif), qualite.n_sat, qualite.fermes_min)
                }
                None => ("VIDE", 0, 0),
            };
            *decisions.entry(nom).or_default() += 1;
            lignes += 1;
            if nom == "SERT" {
                premiere.get_or_insert(sod(instant) - debut);
            }
            if let Some(j) = journal.as_mut() {
                let _ = writeln!(
                    j,
                    "{},{nom},{n_sat},{fermes_min},{},{fermes},{}",
                    sod(instant),
                    lot.obs.iter().filter(|x| x.is_some()).count(),
                    ep.failures.len()
                );
            }
            etat.dernier = Some(Dernier { ep, bases: lot.obs });
            publier_etat(&mut etat, false);
        }
    }
    // L'état de la fin de la fenêtre, quelle que soit la cadence.
    publier_etat(&mut etat, true);
    let l2: Vec<String> = etat
        .reseau
        .as_ref()
        .map(|r| {
            r.core
                .l2_stations
                .iter()
                .zip(&etat.noms)
                .map(|(c, n)| format!("{n}:{c:?}"))
                .collect()
        })
        .unwrap_or_default();
    println!(
        "# {} : mesures {}, éphémérides {}, en-tête {}, amorce {} ; {} époques jugées, première servie à {}",
        cible.court(),
        if mesures_flux { "flux" } else { "fichier" },
        if eph_flux { "flux" } else { "fichier" },
        if entete_flux { "flux" } else { "fichier" },
        reglages.amorce,
        lignes,
        premiere.map(|s| format!("{s} s")).unwrap_or_else(|| "jamais".into())
    );
    for (nom, n) in &decisions {
        println!("{n:>6}  {nom}");
    }
    println!("codes L2 : {}", l2.join(" "));
    if etat.bases_surveillees {
        println!(
            "surveillance des bases : {} mise(s) de côté",
            etat.bases_ecartees
        );
    }
    if let Some(s) = etat.surveillance.as_mut() {
        s.terminer();
        println!(
            "station témoin {} : {} retrait(s), {} retour(s)",
            s.temoin.nom, s.retraits, s.retours
        );
        if let Some(site) = s.site.as_ref() {
            println!(
                "station témoin {} : {}",
                s.temoin.nom,
                site.biais.etat().texte()
            );
        }
    }
    if let Some(r) = etat.reseau.as_ref() {
        let somme = |f: &dyn Fn(&gnss_engine::netrtk::LinkStats) -> u64| -> u64 {
            r.core.links.iter().map(|l| f(&l.stats)).sum()
        };
        println!(
            "cœur : {} sat×époques, voie large {}, voie étroite {}, fermés {} ; sauts {}, voie large fixée {} relâchée {}, voie étroite fixée {} relâchée {}, reprises après fermeture {}",
            somme(&|x| x.sat_epochs),
            somme(&|x| x.wl_sat_epochs),
            somme(&|x| x.nl_sat_epochs),
            somme(&|x| x.closed_sat_epochs),
            somme(&|x| x.slips),
            somme(&|x| x.wl_fixed),
            somme(&|x| x.wl_released),
            somme(&|x| x.nl_fixed),
            somme(&|x| x.nl_released),
            somme(&|x| x.closure_resets),
        );
        let mut refus: BTreeMap<String, u64> = BTreeMap::new();
        for l in &r.core.links {
            for (m, n) in &l.stats.nl_refusals {
                *refus.entry(m.clone()).or_default() += n;
            }
        }
        println!("refus de validation de la voie étroite : {refus:?}");
    }
    if mesures_flux {
        println!("phases du fichier {signaux_fichier}, phases sorties des trames {signaux_flux}");
        println!("satellites × époques du fichier {sats_fichier}, sortis des trames {sats_flux}");
        for ((sys, bande, attr), c) in &detail {
            if c[0] != c[2] || c[1] != c[3] {
                println!(
                    "  {sys} {bande}{attr} : codes {} → {}, phases {} → {}",
                    c[0], c[2], c[1], c[3]
                );
            }
        }
    }
    Ok(())
}

/// Nombre de phases mesurées d'une époque.
fn phases(e: &EpochObs) -> u64 {
    e.sats
        .iter()
        .map(|s| s.signals.iter().filter(|x| x.phase.is_some()).count() as u64)
        .sum()
}

/// Rend à une époque décodée le verrouillage et l'indicateur de saut du fichier d'origine.
fn comme_le_fichier(recue: &mut EpochObs, origine: &EpochObs) {
    for s in &mut recue.sats {
        let Some(o) = origine.sat(s.sat) else {
            continue;
        };
        for x in &mut s.signals {
            if let Some(y) = o.signal(x.sig) {
                x.lock_ms = None;
                x.slip = y.slip;
            }
        }
    }
}

/// Copie des réglages (le fichier d'antennes compris), pour en changer un champ.
/// `--deplacer-plan STATION:début:est_m:nord_m` (début en secondes après le début du passage).
fn quadruplets(
    o: &Options,
    cle: &str,
    forme: &str,
) -> Result<Vec<(String, f64, f64, f64)>, String> {
    let mut v = Vec::new();
    for c in o.liste(cle) {
        let p: Vec<&str> = c.split(':').collect();
        let lu = |i: usize| p.get(i).and_then(|x| x.parse::<f64>().ok());
        match (p.first(), lu(1), lu(2), lu(3), p.len()) {
            (Some(s), Some(a), Some(e), Some(n), 4) => v.push((s.to_string(), a, e, n)),
            _ => return Err(format!("--{cle} : {forme} attendu, lu « {c} »")),
        }
    }
    Ok(v)
}

/// Déplacement à plat (est, nord ; m) d'une station à la seconde `seconde` du jour.
fn a_plat_de(d: &[(String, f64, f64, f64)], debut: i64, station: &str, seconde: i64) -> (f64, f64) {
    let depuis = (seconde - debut) as f64;
    d.iter()
        .filter(|(s, a, _, _)| s == station && depuis >= *a)
        .fold((0.0, 0.0), |(e, n), (_, _, de, dn)| (e + de, n + dn))
}

fn copie(r: &Reglages) -> Reglages {
    Reglages {
        horloge: r.horloge,
        attente: r.attente,
        amorce: r.amorce,
        materiel_ancre: r.materiel_ancre,
        sonde: r.sonde,
        atx: r.atx.clone(),
        trou_max_s: r.trou_max_s,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_engine::bases::Variation;
    use gnss_engine::eph::to_rtcm;
    use gnss_engine::sim::SimConfig;
    use gnss_engine::simatmo::IonoRays;
    use gnss_engine::simnet::{self, NetReceiver, NetworkConfig, NetworkRun};

    /// Le triangle simulé de `service::reseau_triangle`, et un point à l'intérieur.
    fn simuler(duree_s: f64) -> (NetworkRun, Geodetic) {
        let centre = Geodetic {
            lat: 43.6_f64.to_radians(),
            lon: 1.4_f64.to_radians(),
            h: 150.0,
        };
        let monde = SimConfig {
            duration_s: duree_s,
            interval_s: 30.0,
            seed: 42,
            noise_code: 0.0,
            noise_phase: 0.0,
            tides: false,
            windup: true,
            clk_rcv_s: 0.0,
            clk_rcv_drift: 0.0,
            ..Default::default()
        };
        let mut cfg = NetworkConfig::new(centre, monde);
        cfg.atmosphere.iono.rays = IonoRays::Parallel;
        cfg.atmosphere.iono.bump = None;
        cfg.atmosphere.iono.wave = None;
        let atmo = cfg.atmosphere;
        for (k, (e, n)) in simnet::triangle(30.0 * 3f64.sqrt()).iter().enumerate() {
            cfg.receivers.push(NetReceiver::base(
                &format!("B{:03}", k + 1),
                atmo.geodetic_at(*e, *n, 150.0),
            ));
        }
        for r in &mut cfg.receivers {
            r.clock_s = Some(0.0);
        }
        let point = atmo.geodetic_at(3.0, -2.0, 150.0);
        (simnet::simulate(&cfg), point)
    }

    /// Les mêmes mesures, passées par le flux RTCM et le service époque par époque, donnent la
    /// même décision et la même station virtuelle que le calcul direct sur les mesures.
    #[test]
    fn en_direct_comme_hors_ligne() {
        let (run, point) = simuler(1_200.0);
        let noms: Vec<String> = run
            .receivers
            .iter()
            .map(|r| r.receiver.name.clone())
            .collect();
        let marqueurs: Vec<V3> = run
            .receivers
            .iter()
            .map(|r| r.receiver.marker.to_ecef())
            .collect();
        let n = run
            .receivers
            .iter()
            .map(|r| r.truth.len())
            .min()
            .expect("époques");
        let t0 = run.receivers[0].truth[0].t;

        // Hors ligne : le cœur reçoit les mesures telles quelles.
        let stations: Vec<NetStation> = noms
            .iter()
            .zip(&marqueurs)
            .map(|(nom, m)| NetStation::new(nom, *m))
            .collect();
        let mut hors = NetCore::new(NetConfig::default(), stations);
        let plan = Plan::du_reseau(&marqueurs).expect("plan");
        let coords = coordonnees(&plan, &marqueurs);

        // En direct : tout passe par des trames RTCM.
        let reglages = Reglages {
            horloge: Horloge::du_pc(),
            attente: Duration::from_secs(3600),
            amorce: 2,
            materiel_ancre: true,
            sonde: None,
            atx: Antex::default(),
            trou_max_s: None,
        };
        let mut etat = Etat::nouveau(noms.clone());
        let mut passe = Feeder::replay();
        passe.keep_fresh = true;
        for sat in run.nav.sats() {
            for e in run.nav.all(sat) {
                if let Ephemeris::Kepler(k) = e {
                    if let Some(charge) = to_rtcm(k) {
                        passe.push(&encode_frame(&charge), t0);
                    }
                }
            }
        }
        let ephemerides = passe.take_new_ephemerides();
        assert!(
            !ephemerides.is_empty(),
            "aucune éphéméride n'a passé le flux"
        );
        for e in ephemerides {
            recevoir(&mut etat, &reglages, Message::Ephemeride(Box::new(e)));
        }
        for (b, m) in marqueurs.iter().enumerate() {
            recevoir(&mut etat, &reglages, Message::Position { base: b, xyz: *m });
            let info = ReceiverInfo {
                station_id: b as u16 + 1,
                antenna: "INCONNUE        NONE".into(),
                receiver: "SIMULATEUR".into(),
                ..Default::default()
            };
            recevoir(
                &mut etat,
                &reglages,
                Message::Materiel {
                    base: b,
                    info: Box::new(info),
                },
            );
        }
        let mut encodeurs: Vec<Msm7Encoder> = noms.iter().map(|_| Msm7Encoder::new()).collect();
        let mut decodeurs: Vec<Feeder> = noms.iter().map(|_| Feeder::new()).collect();
        let mut dernier_hors = None;
        for k in 0..n {
            let t = run.receivers[0].truth[k].t;
            let obs: Vec<Option<&EpochObs>> = run
                .receivers
                .iter()
                .map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3))
                .collect();
            for (b, o) in obs.iter().enumerate() {
                let o = o.expect("mesures simulées");
                let mut octets = Vec::new();
                for charge in encodeurs[b].encode(o, b as u16 + 1) {
                    octets.extend(encode_frame(&charge));
                }
                let recues = decodeurs[b].push(&octets, t);
                assert_eq!(
                    recues.len(),
                    1,
                    "l'époque doit sortir dès sa dernière trame"
                );
                for e in recues {
                    recevoir(
                        &mut etat,
                        &reglages,
                        Message::Epoque {
                            base: b,
                            obs: Box::new(e),
                        },
                    );
                }
            }
            avancer(&mut etat, &reglages, None);
            let ep = hors.process(t, &obs, &run.nav);
            dernier_hors = Some((ep, obs));
        }
        assert_eq!(
            etat.dernier_traite,
            Some(cle(run.receivers[0].truth[n - 1].t))
        );
        assert!(
            etat.lots.is_empty(),
            "aucune époque ne doit rester en attente"
        );

        let (ep_hors, obs_hors) = dernier_hors.expect("époques");
        let (est, nord) = plan.projeter_geo(&point);
        let demande = Demande {
            nav: &run.nav,
            coords: &coords,
            est_m: est,
            nord_m: nord,
            position: point.to_ecef(),
            bases: &obs_hors,
            station_id: 7,
            hauteur_antenne_m: None,
            methode: Methode::Lineaire,
        };
        let Some(Decision::Sert(reference)) = juger(&hors, &ep_hors, &demande) else {
            panic!("hors ligne : la station virtuelle n'est pas servie");
        };

        let reseau = etat.reseau.as_ref().expect("cœur créé en direct");
        let dernier = etat.dernier.as_ref().expect("époque en mémoire");
        let vue = Vue {
            reseau,
            ep: &dernier.ep,
            bases: &dernier.bases,
            nav: &etat.nav,
        };
        let ici = Point {
            lat_deg: point.lat.to_degrees(),
            lon_deg: point.lon.to_degrees(),
            alt_m: point.h,
            station_id: 7,
        };
        let Some(Decision::Sert(directe)) = juger_point(&vue, ici) else {
            panic!("en direct : la station virtuelle n'est pas servie");
        };
        assert_eq!(directe.n_sat, reference.n_sat);
        assert_eq!(directe.fermes_min, reference.fermes_min);
        assert_eq!(directe.ancrage, reference.ancrage);
        assert_eq!(directe.epoch.sats.len(), reference.epoch.sats.len());
        let mut compares = 0;
        for (a, b) in directe.epoch.sats.iter().zip(&reference.epoch.sats) {
            assert_eq!(a.sat, b.sat);
            for x in &a.signals {
                let y = b.signal(x.sig).expect("même signal des deux côtés");
                if let (Some(ca), Some(cb)) = (x.code, y.code) {
                    assert!(
                        (ca - cb).abs() < 0.002,
                        "{} {:?} code {ca} {cb}",
                        a.sat,
                        x.sig
                    );
                }
                if let (Some(pa), Some(pb)) = (x.phase, y.phase) {
                    // Le flux RTCM ne garde la phase qu'à un nombre entier de cycles près.
                    let d = pa - pb;
                    assert!(
                        (d - d.round()).abs() < 0.02,
                        "{} {:?} phase {pa} {pb}",
                        a.sat,
                        x.sig
                    );
                    compares += 1;
                }
            }
        }
        assert!(compares >= 14, "{compares} phases comparées");
    }

    /// Le triangle simulé passé au service par le flux RTCM, époque par époque. Rend l'état,
    /// ses réglages et un point servi à l'intérieur.
    fn service_du_triangle() -> (Etat, Reglages, Geodetic) {
        service_du_triangle_avec(|_, _, _, _| {})
    }

    /// [`service_du_triangle`], et `chaque_epoque(état, réglages, point, rang)` après chaque
    /// époque passée au service.
    fn service_du_triangle_avec(
        mut chaque_epoque: impl FnMut(&mut Etat, &Reglages, &Geodetic, usize),
    ) -> (Etat, Reglages, Geodetic) {
        let (run, point) = simuler(1_200.0);
        let noms: Vec<String> = run
            .receivers
            .iter()
            .map(|r| r.receiver.name.clone())
            .collect();
        let t0 = run.receivers[0].truth[0].t;
        let reglages = Reglages {
            horloge: Horloge::du_pc(),
            attente: Duration::from_secs(3600),
            amorce: 2,
            materiel_ancre: true,
            sonde: None,
            atx: Antex::default(),
            trou_max_s: None,
        };
        let mut etat = Etat::nouveau(noms.clone());
        let mut passe = Feeder::replay();
        passe.keep_fresh = true;
        for sat in run.nav.sats() {
            for e in run.nav.all(sat) {
                if let Ephemeris::Kepler(k) = e {
                    if let Some(charge) = to_rtcm(k) {
                        passe.push(&encode_frame(&charge), t0);
                    }
                }
            }
        }
        for e in passe.take_new_ephemerides() {
            recevoir(&mut etat, &reglages, Message::Ephemeride(Box::new(e)));
        }
        for (b, r) in run.receivers.iter().enumerate() {
            let xyz = r.receiver.marker.to_ecef();
            recevoir(&mut etat, &reglages, Message::Position { base: b, xyz });
            let info = ReceiverInfo {
                station_id: b as u16 + 1,
                antenna: "INCONNUE        NONE".into(),
                receiver: "SIMULATEUR".into(),
                ..Default::default()
            };
            let info = Box::new(info);
            recevoir(&mut etat, &reglages, Message::Materiel { base: b, info });
        }
        let mut encodeurs: Vec<Msm7Encoder> = noms.iter().map(|_| Msm7Encoder::new()).collect();
        let mut decodeurs: Vec<Feeder> = noms.iter().map(|_| Feeder::new()).collect();
        let n = run
            .receivers
            .iter()
            .map(|r| r.truth.len())
            .min()
            .unwrap_or(0);
        for k in 0..n {
            let t = run.receivers[0].truth[k].t;
            for (b, r) in run.receivers.iter().enumerate() {
                let Some(o) = r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3) else {
                    continue;
                };
                let mut octets = Vec::new();
                for charge in encodeurs[b].encode(o, b as u16 + 1) {
                    octets.extend(encode_frame(&charge));
                }
                for e in decodeurs[b].push(&octets, t) {
                    let obs = Box::new(e);
                    recevoir(&mut etat, &reglages, Message::Epoque { base: b, obs });
                }
            }
            avancer(&mut etat, &reglages, None);
            chaque_epoque(&mut etat, &reglages, &point, k);
        }
        (etat, reglages, point)
    }

    /// Un rover abonné au point (à sa position, ou par tuile) ; rend le côté du rover de la
    /// connexion, à garder ouvert.
    fn abonner(etat: &mut Etat, reglages: &Reglages, point: &Geodetic, exact: bool) -> TcpStream {
        let prise = TcpListener::bind("127.0.0.1:0").expect("écoute locale");
        let adresse = prise.local_addr().expect("adresse");
        let client = TcpStream::connect(adresse).expect("connexion");
        let (flux, _) = prise.accept().expect("accueil");
        let a = Abonne {
            flux,
            lat_deg: point.lat.to_degrees(),
            lon_deg: point.lon.to_degrees(),
            alt_m: point.h,
            ntrip1: false,
            exact,
            encodeur: Msm7Encoder::new(),
            tampon: Vec::new(),
            servies: 0,
            refusees: 0,
            derniere_valide: None,
            suivi: SuiviRover::default(),
        };
        accueillir_abonne(etat, reglages, a);
        client
    }

    /// L'état du moteur pour le hub (contrat 22) sur le rejeu du triangle simulé par le flux
    /// RTCM : deux rovers abonnés en cours de route (un à sa position, un par tuile qui annonce
    /// « RTK fixe »). Le fichier a la forme du contrat, aucune adresse IP ni position de rover ;
    /// une base mise de côté le fait réécrire tout de suite, sans attendre la cadence.
    ///
    /// `ETAT_REJEU_SORTIE=FICHIER` garde une copie du fichier écrit (exemple du contrat,
    /// `docs/contrat-api/exemples/etat-moteur-reseau-rejeu.json`).
    #[test]
    fn le_service_ecrit_l_etat_du_moteur_pour_le_hub() {
        use crate::etat_service::essais::{conforme, sans_adresse_ip};
        use gnss_codec::nmea::{build_gga_full, GgaFields};

        let dossier =
            std::env::temp_dir().join(format!("gnss-vrs-etat-reseau-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dossier);
        std::fs::create_dir_all(&dossier).expect("dossier");
        let chemin = dossier.join("etat.json");
        let mut clients = Vec::new();
        let (mut etat, _reglages, point) = service_du_triangle_avec(|etat, reglages, point, k| {
            if k == 0 {
                etat.etat_service = Some(EtatService {
                    suivi: es::Suivi::nouveau(),
                    ecrivain: es::Ecrivain::nouveau(&chemin, 60),
                    mode: es::Mode::VrsTuiles,
                    vue: None,
                });
            }
            if k == 30 {
                clients.push(abonner(etat, reglages, point, true));
                let mut tuile = abonner(etat, reglages, point, false);
                let gga = build_gga_full(&GgaFields {
                    lat: point.lat.to_degrees(),
                    lon: point.lon.to_degrees(),
                    alt_m: point.h,
                    utc_hms: (12, 0, 0.0),
                    quality: 4,
                    nsats: 14,
                    hdop: 0.7,
                    diff_age_s: Some(1.0),
                });
                tuile
                    .write_all(format!("{gga}\r\n").as_bytes())
                    .expect("GGA");
                clients.push(tuile);
            }
        });
        assert_eq!(etat.abonnes.len(), 2, "deux rovers servis jusqu'au bout");
        publier_etat(&mut etat, true);
        let octets = std::fs::read(&chemin).expect("fichier d'état");
        let lu = conforme(&octets);
        let texte = String::from_utf8_lossy(&octets).into_owned();
        println!("{texte}");
        assert!(sans_adresse_ip(&texte), "{texte}");
        // Aucune position de rover : aucun nombre du fichier près de sa latitude ou longitude.
        let (lat, lon) = (point.lat.to_degrees(), point.lon.to_degrees());
        let v: serde_json::Value = serde_json::from_slice(&octets).expect("JSON");
        let mut nombres = Vec::new();
        fn tous(v: &serde_json::Value, out: &mut Vec<f64>) {
            match v {
                serde_json::Value::Number(n) => out.extend(n.as_f64()),
                serde_json::Value::Array(a) => a.iter().for_each(|x| tous(x, out)),
                serde_json::Value::Object(o) => o.values().for_each(|x| tous(x, out)),
                _ => {}
            }
        }
        tous(&v, &mut nombres);
        assert!(
            nombres
                .iter()
                .all(|x| (x - lat).abs() > 5e-3 && (x - lon).abs() > 5e-3),
            "position du rover dans le fichier"
        );
        assert_eq!(lu.reglages.mode, es::Mode::VrsTuiles);
        assert_eq!(lu.reglages.refus_avant_renvoi_s, Some(3.0));
        assert_eq!(lu.cadence_s, Some(30));
        assert!(lu.epoque.is_some());
        assert_eq!(lu.bases.len(), 3);
        assert!(lu
            .bases
            .iter()
            .all(|b| b.etat == es::EtatBase::EnService && b.liaisons_fixees == 2));
        assert!(lu.triangles.iter().all(|t| t.ferme));
        // Chaque époque est vue même sans écriture : les liaisons sont fixées depuis bien avant
        // la dernière époque.
        let epoque = lu.epoque.clone().unwrap_or_default();
        assert!(
            lu.liaisons.iter().all(|l| l.fixee && l.depuis < epoque),
            "{:?}",
            lu.liaisons
        );
        assert_eq!(lu.rovers.len(), 2);
        let vrs = lu
            .rovers
            .iter()
            .find(|r| r.mode == es::ModeRover::Vrs)
            .expect("VRS");
        let vbs = lu
            .rovers
            .iter()
            .find(|r| r.mode == es::ModeRover::Vbs)
            .expect("VBS");
        assert_eq!(vrs.servi_par, es::ServiPar::Personnelle);
        assert_eq!(vbs.servi_par, es::ServiPar::Tuile);
        assert!(lu.rovers.iter().all(|r| r.regle == es::Regle::Ok));
        assert_eq!(vbs.fixe_annonce, Some(true));
        assert_eq!(vrs.fixe_annonce, None);
        assert_eq!(lu.tuiles.len(), 1);
        assert!(lu.tuiles[0].servie && lu.tuiles[0].bases.len() == 3);
        assert_eq!(lu.tuiles[0].id, vbs.tuile.expect("tuile"));
        assert_eq!(
            (
                lu.charge.rovers,
                lu.charge.flux_tuiles,
                lu.charge.flux_personnels
            ),
            (2, 1, 1)
        );
        if let Ok(sortie) = std::env::var("ETAT_REJEU_SORTIE") {
            std::fs::write(&sortie, &octets).expect("copie");
        }

        // Une base mise de côté : écrit tout de suite (la cadence de 60 s n'est pas échue).
        let ecrites = etat
            .etat_service
            .as_ref()
            .map_or(0, |s| s.ecrivain.ecritures);
        publier_etat(&mut etat, false);
        assert_eq!(
            etat.etat_service
                .as_ref()
                .map_or(0, |s| s.ecrivain.ecritures),
            ecrites,
            "rien de changé : pas d'écriture avant la cadence"
        );
        let reseau = etat.reseau.as_mut().expect("cœur");
        let reperes: Vec<V3> = reseau.core.stations.iter().map(|s| s.marker).collect();
        let liens: Vec<(usize, usize, usize)> = reseau
            .core
            .links
            .iter()
            .enumerate()
            .map(|(i, l)| (i, l.a, l.b))
            .collect();
        let mut s = SurveillanceBases::new(
            3,
            ReglagesBases {
                liaisons_min: 2,
                ..ReglagesBases::default()
            },
        );
        for k in 0..12 {
            let saut = if k == 5 { 0.20 } else { 0.0 };
            let v: Vec<Variation> = liens
                .iter()
                .map(|&(lien, a, b)| Variation {
                    lien,
                    a,
                    b,
                    d_m: Some([
                        0.0,
                        0.0,
                        if b == 0 {
                            saut
                        } else if a == 0 {
                            -saut
                        } else {
                            0.0
                        },
                    ]),
                })
                .collect();
            s.avancer(Epoch::new(k * 30, 0.0), &v, &reperes);
        }
        assert!(s.ecartee(0));
        reseau.bases = Some(s);
        publier_etat(&mut etat, false);
        assert_eq!(
            etat.etat_service
                .as_ref()
                .map_or(0, |s| s.ecrivain.ecritures),
            ecrites + 1,
            "base mise de côté : écrit tout de suite"
        );
        let lu = conforme(&std::fs::read(&chemin).expect("fichier d'état"));
        assert_eq!(lu.bases[0].etat, es::EtatBase::MiseDeCote);
        assert!(lu.bases[0].raison.is_some());
        drop(clients);
        let _ = std::fs::remove_dir_all(&dossier);
    }

    /// Réponse du service à une demande nouvelle au point (en-tête HTTP).
    fn demander(etat: &mut Etat, reglages: &Reglages, point: &Geodetic) -> String {
        let prise = TcpListener::bind("127.0.0.1:0").expect("écoute locale");
        let adresse = prise.local_addr().expect("adresse");
        let mut client = TcpStream::connect(adresse).expect("connexion");
        let (flux, _) = prise.accept().expect("accueil");
        let a = Abonne {
            flux,
            lat_deg: point.lat.to_degrees(),
            lon_deg: point.lon.to_degrees(),
            alt_m: point.h,
            ntrip1: false,
            exact: true,
            encodeur: Msm7Encoder::new(),
            tampon: Vec::new(),
            servies: 0,
            refusees: 0,
            derniere_valide: None,
            suivi: SuiviRover::default(),
        };
        accueillir_abonne(etat, reglages, a);
        let _ = client.set_read_timeout(Some(Duration::from_secs(5)));
        let mut lu = vec![0u8; 512];
        let n = client.read(&mut lu).unwrap_or(0);
        String::from_utf8_lossy(&lu[..n]).into_owned()
    }

    /// Une base mise de côté par la surveillance des bases : une demande nouvelle dans une de ses
    /// zones reçoit 404, règle `BASE` (le caster sert alors la base la plus proche), au lieu
    /// d'être servie puis renvoyée à l'époque suivante.
    #[test]
    fn une_demande_dans_la_zone_d_une_base_mise_de_cote_recoit_la_regle_base() {
        let (mut etat, reglages, point) = service_du_triangle();
        let servie = demander(&mut etat, &reglages, &point);
        assert!(servie.starts_with("HTTP/1.1 200"), "{servie}");
        let reseau = etat.reseau.as_mut().expect("cœur créé");
        let reperes: Vec<V3> = reseau.core.stations.iter().map(|s| s.marker).collect();
        let liens: Vec<(usize, usize, usize)> = reseau
            .core
            .links
            .iter()
            .enumerate()
            .map(|(i, l)| (i, l.a, l.b))
            .collect();
        // Trois bases : deux liaisons chacune (le service en exige trois ; l'essai en prend deux).
        let mut s = SurveillanceBases::new(
            3,
            ReglagesBases {
                liaisons_min: 2,
                ..ReglagesBases::default()
            },
        );
        let mut ecartee = false;
        for k in 0..12 {
            let saut = if k == 5 { 0.20 } else { 0.0 };
            let v: Vec<Variation> = liens
                .iter()
                .map(|&(lien, a, b)| {
                    let d = if b == 0 {
                        saut
                    } else if a == 0 {
                        -saut
                    } else {
                        0.0
                    };
                    Variation {
                        lien,
                        a,
                        b,
                        d_m: Some([0.0, 0.0, d]),
                    }
                })
                .collect();
            let ev = s.avancer(Epoch::new(k * 30, 0.0), &v, &reperes);
            ecartee |= ev
                .iter()
                .any(|e| matches!(e, EvenementBase::Ecartee { base: 0, .. }));
        }
        assert!(ecartee && s.ecartee(0));
        reseau.bases = Some(s);
        let refusee = demander(&mut etat, &reglages, &point);
        assert!(refusee.starts_with("HTTP/1.1 404"), "{refusee}");
        assert!(refusee.contains("X-VBS-Rule: BASE"), "{refusee}");
    }

    /// La liste publiée pour le hub : vide au départ, le nom de la base dès qu'elle est mise de
    /// côté, vide de nouveau quand elle est réintégrée.
    #[test]
    fn les_bases_mises_de_cote_sont_publiees_pour_le_hub() {
        let noms: Vec<String> = ["A", "B", "C", "D"].iter().map(|x| x.to_string()).collect();
        let dossier =
            std::env::temp_dir().join(format!("gnss-vrs-bases-ecartees-{}", std::process::id()));
        std::fs::create_dir_all(&dossier).expect("dossier");
        let chemin = dossier.join("bases-ecartees.txt");
        let lues = || -> Vec<String> {
            std::fs::read_to_string(&chemin)
                .expect("liste publiée")
                .lines()
                .filter(|l| !l.starts_with('#') && !l.is_empty())
                .map(String::from)
                .collect()
        };
        let mut publication = Publication::nouvelle(&chemin.to_string_lossy());
        publication.publier(&noms, None);
        assert!(lues().is_empty());

        // La base B (indice 1) monte de 20 cm : ses trois liaisons le voient.
        let reperes: Vec<V3> = (0..4)
            .map(|i| [4.2e6 + 1e4 * i as f64, 3.0e5, 4.7e6])
            .collect();
        let mut s = SurveillanceBases::new(
            4,
            ReglagesBases {
                calme_s: 60.0,
                ..ReglagesBases::default()
            },
        );
        let liens = [
            (0usize, 0usize, 1usize),
            (1, 1, 2),
            (2, 1, 3),
            (3, 0, 2),
            (4, 2, 3),
        ];
        let epoque = |s: &mut SurveillanceBases, k: i64, saut: f64| {
            let v: Vec<Variation> = liens
                .iter()
                .map(|&(lien, a, b)| {
                    let d = if b == 1 {
                        saut
                    } else if a == 1 {
                        -saut
                    } else {
                        0.0
                    };
                    Variation {
                        lien,
                        a,
                        b,
                        d_m: Some([0.0, 0.0, d]),
                    }
                })
                .collect();
            s.avancer(Epoch::new(k * 30, 0.0), &v, &reperes)
        };
        for k in 0..12 {
            epoque(&mut s, k, if k == 5 { 0.20 } else { 0.0 });
        }
        assert!(s.ecartee(1));
        publication.publier(&noms, Some(&s));
        assert_eq!(lues(), vec!["B".to_string()]);

        // Elle redescend : revenue, puis réintégrée après le calme.
        for k in 12..40 {
            epoque(&mut s, k, if k == 14 { -0.20 } else { 0.0 });
        }
        assert!(!s.ecartee(1));
        publication.publier(&noms, Some(&s));
        assert!(lues().is_empty());
        let _ = std::fs::remove_dir_all(&dossier);
    }

    /// Un rover déjà servi : servi tant que la décision sert hors d'une zone retirée ; renvoyé
    /// dès qu'une époque est refusée, quelle que soit la règle, ou que sa zone est retirée ;
    /// gardé s'il n'y a rien à décider.
    #[test]
    fn une_epoque_refusee_renvoie_le_rover_aussitot() {
        let (etat, _reglages, point) = service_du_triangle();
        let reseau = etat.reseau.as_ref().expect("cœur créé");
        let dernier = etat.dernier.as_ref().expect("une époque calculée");
        let vue = Vue {
            reseau,
            ep: &dernier.ep,
            bases: &dernier.bases,
            nav: &etat.nav,
        };
        let sert = juger_point(
            &vue,
            Point {
                lat_deg: point.lat.to_degrees(),
                lon_deg: point.lon.to_degrees(),
                alt_m: point.h,
                station_id: 1,
            },
        )
        .expect("décision");
        assert!(
            matches!(sert, Decision::Sert(_)),
            "le point doit être servi"
        );
        assert_eq!(suite_abonne(Some(&sert), |_| false), Suite::Servir);
        assert!(matches!(
            suite_abonne(Some(&sert), |_| true),
            Suite::Retiree(r) if r.contains("zone retirée")
        ));
        for (motif, nom) in [
            (Motif::HorsDuReseau, "HORS"),
            (Motif::TriangleOuvert, "OUVERT"),
            (Motif::TropPeuDeSatellites, "PEU"),
        ] {
            let refus = Decision::Refuse {
                motif,
                qualite: sert.qualite(),
            };
            assert_eq!(suite_abonne(Some(&refus), |_| false), Suite::Refusee(nom));
            // Avec un seuil nul, le rover part au premier refus.
            let mut d = Some(100);
            assert!(renvoyer(&mut d, 101, &Suite::Refusee(nom), 0.0).is_some());
        }
        assert_eq!(suite_abonne(None, |_| true), Suite::Attendre);
    }

    #[test]
    fn les_liaisons_de_surveillance_se_lisent() {
        let lire = |v: &[&str]| -> Result<SurveillanceSeule, String> {
            let args: Vec<String> = v.iter().map(|x| x.to_string()).collect();
            surveillance_seule(&Options::lire(&args)?)
        };
        assert_eq!(lire(&[]), Ok((Vec::new(), Vec::new())));
        assert_eq!(
            lire(&[
                "--liaisons-surveillance",
                "AGDE-PALI, V4-LOIN",
                "--stations-surveillance",
                "LOIN"
            ]),
            Ok((
                vec![
                    ("AGDE".to_string(), "PALI".to_string()),
                    ("V4".to_string(), "LOIN".to_string())
                ],
                vec!["LOIN".to_string()]
            ))
        );
        assert!(lire(&["--liaisons-surveillance", "AGDE"]).is_err());
        assert!(lire(&["--liaisons-surveillance", "AGDE-AGDE"]).is_err());
    }

    /// Le seuil est en secondes sans époque valide (3 s) : à 1 Hz, le flux se ferme à la troisième
    /// époque refusée de suite, et un accroc d'une ou deux époques ne le ferme pas ; à 30 s, il se
    /// ferme dès la première. Une époque servie repart de zéro, une époque sans décision ne
    /// change rien, une zone retirée ferme tout de suite. Le seuil se règle.
    #[test]
    fn trois_secondes_sans_epoque_valide_ferment_le_flux() {
        let refus = Suite::Refusee("PEU");
        // 1 Hz : servi à 100, refusé à 101 et 102 (accroc), servi à 103, puis refusé 104 à 106.
        let mut d = None;
        assert_eq!(
            renvoyer(&mut d, 100, &Suite::Servir, REFUS_AVANT_RENVOI_S),
            None
        );
        assert_eq!(renvoyer(&mut d, 101, &refus, REFUS_AVANT_RENVOI_S), None);
        assert_eq!(renvoyer(&mut d, 102, &refus, REFUS_AVANT_RENVOI_S), None);
        assert_eq!(
            renvoyer(&mut d, 103, &Suite::Servir, REFUS_AVANT_RENVOI_S),
            None
        );
        assert_eq!(d, Some(103));
        assert_eq!(renvoyer(&mut d, 104, &refus, REFUS_AVANT_RENVOI_S), None);
        assert_eq!(
            renvoyer(&mut d, 105, &Suite::Attendre, REFUS_AVANT_RENVOI_S),
            None
        );
        assert_eq!(
            renvoyer(&mut d, 106, &refus, REFUS_AVANT_RENVOI_S).as_deref(),
            Some("3 s sans époque valide, règle PEU")
        );
        // 30 s : servi à 0, refusé à 30 : fermé dès le premier refus.
        let mut d = None;
        assert_eq!(
            renvoyer(&mut d, 0, &Suite::Servir, REFUS_AVANT_RENVOI_S),
            None
        );
        assert_eq!(
            renvoyer(&mut d, 30, &refus, REFUS_AVANT_RENVOI_S).as_deref(),
            Some("30 s sans époque valide, règle PEU")
        );
        // Jamais servi : fermé au premier refus ; zone retirée : fermé tout de suite.
        assert!(renvoyer(&mut None, 5, &refus, REFUS_AVANT_RENVOI_S).is_some());
        let mut d = Some(10);
        assert!(renvoyer(
            &mut d,
            10,
            &Suite::Retiree("zone retirée"),
            REFUS_AVANT_RENVOI_S
        )
        .is_some());
        let lire = |v: &[&str]| -> Result<f64, String> {
            let args: Vec<String> = v.iter().map(|x| x.to_string()).collect();
            refus_avant_renvoi_s(&Options::lire(&args)?)
        };
        assert_eq!(lire(&[]), Ok(3.0));
        assert_eq!(lire(&["--refus-avant-renvoi-s", "10"]), Ok(10.0));
        assert!(lire(&["--refus-avant-renvoi-s", "-1"]).is_err());
    }

    #[test]
    fn les_durees_de_la_surveillance_des_bases_se_reglent() {
        let defaut = reglages_bases(&Options::lire(&[]).expect("options")).expect("réglages");
        assert_eq!(defaut, ReglagesBases::default());
        let args: Vec<String> = ["--bases-stable-s", "120", "--bases-calme-s", "60"]
            .iter()
            .map(|x| x.to_string())
            .collect();
        let r = reglages_bases(&Options::lire(&args).expect("options")).expect("réglages");
        assert_eq!((r.stable_s, r.calme_s), (120.0, 60.0));
        assert_eq!(r.saut_m, ReglagesBases::default().saut_m);
        let faux: Vec<String> = ["--bases-calme-s", "bientôt"]
            .iter()
            .map(|x| x.to_string())
            .collect();
        assert!(reglages_bases(&Options::lire(&faux).expect("options")).is_err());
    }

    /// Une base muette n'est plus attendue après deux époques manquées, et une époque ancienne
    /// qui arrive après coup est comptée à part, jamais recalculée.
    #[test]
    fn base_muette_et_epoque_tardive() {
        let mut etat = Etat::nouveau(vec!["A".into(), "B".into(), "C".into()]);
        etat.dernier_recu = vec![Some(1000), Some(1000), Some(940)];
        assert!(attendue(&etat, 0, 1030));
        assert!(attendue(&etat, 2, 1000));
        assert!(!attendue(&etat, 2, 1030));
        let reglages = Reglages {
            horloge: Horloge::du_pc(),
            attente: Duration::from_secs(3600),
            amorce: 2,
            materiel_ancre: true,
            sonde: None,
            atx: Antex::default(),
            trou_max_s: None,
        };
        etat.dernier_traite = Some(1000);
        let vieille = EpochObs {
            t: Epoch::new(970, 0.0),
            station_id: 3,
            sats: Vec::new(),
        };
        recevoir(
            &mut etat,
            &reglages,
            Message::Epoque {
                base: 2,
                obs: Box::new(vieille),
            },
        );
        assert_eq!(etat.tardives, 1);
        assert!(etat.lots.is_empty());
    }

    /// Rejoue le triangle simulé par le flux RTCM, la base `coupure.0` muette des époques
    /// `coupure.1` à `coupure.2` exclue (son récepteur continue de mesurer). Rend, par époque,
    /// si le service sert le point.
    fn servies(
        run: &NetworkRun,
        point: &Geodetic,
        trou_max_s: Option<f64>,
        coupure: (usize, usize, usize),
    ) -> Vec<bool> {
        let noms: Vec<String> = run
            .receivers
            .iter()
            .map(|r| r.receiver.name.clone())
            .collect();
        let n = run
            .receivers
            .iter()
            .map(|r| r.truth.len())
            .min()
            .expect("époques");
        let t0 = run.receivers[0].truth[0].t;
        let reglages = Reglages {
            horloge: Horloge::du_pc(),
            attente: Duration::ZERO,
            amorce: 2,
            materiel_ancre: true,
            sonde: None,
            atx: Antex::default(),
            trou_max_s,
        };
        let mut etat = Etat::nouveau(noms.clone());
        let mut passe = Feeder::replay();
        passe.keep_fresh = true;
        for sat in run.nav.sats() {
            for e in run.nav.all(sat) {
                if let Ephemeris::Kepler(k) = e {
                    if let Some(charge) = to_rtcm(k) {
                        passe.push(&encode_frame(&charge), t0);
                    }
                }
            }
        }
        for e in passe.take_new_ephemerides() {
            recevoir(&mut etat, &reglages, Message::Ephemeride(Box::new(e)));
        }
        for (b, r) in run.receivers.iter().enumerate() {
            let xyz = r.receiver.marker.to_ecef();
            recevoir(&mut etat, &reglages, Message::Position { base: b, xyz });
            let info = ReceiverInfo {
                station_id: b as u16 + 1,
                antenna: "INCONNUE        NONE".into(),
                receiver: "SIMULATEUR".into(),
                ..Default::default()
            };
            recevoir(
                &mut etat,
                &reglages,
                Message::Materiel {
                    base: b,
                    info: Box::new(info),
                },
            );
        }
        let mut encodeurs: Vec<Msm7Encoder> = noms.iter().map(|_| Msm7Encoder::new()).collect();
        let mut decodeurs: Vec<Feeder> = noms.iter().map(|_| Feeder::new()).collect();
        let ici = Point {
            lat_deg: point.lat.to_degrees(),
            lon_deg: point.lon.to_degrees(),
            alt_m: point.h,
            station_id: 7,
        };
        let mut out = Vec::new();
        for k in 0..n {
            let t = run.receivers[0].truth[k].t;
            // Toutes les bases présentes livrent l'époque avant que le service avance.
            let mut messages = Vec::new();
            for (b, r) in run.receivers.iter().enumerate() {
                let o = r
                    .obs
                    .iter()
                    .find(|o| o.t.diff(t).abs() < 1e-3)
                    .expect("mesures simulées");
                let mut octets = Vec::new();
                for charge in encodeurs[b].encode(o, b as u16 + 1) {
                    octets.extend(encode_frame(&charge));
                }
                if b == coupure.0 && k >= coupure.1 && k < coupure.2 {
                    continue;
                }
                for e in decodeurs[b].push(&octets, t) {
                    messages.push(Message::Epoque {
                        base: b,
                        obs: Box::new(e),
                    });
                }
            }
            for m in messages {
                recevoir(&mut etat, &reglages, m);
            }
            avancer(&mut etat, &reglages, None);
            let sert = match (etat.reseau.as_ref(), etat.dernier.as_ref()) {
                (Some(reseau), Some(dernier)) if etat.dernier_traite == Some(cle(t)) => {
                    let vue = Vue {
                        reseau,
                        ep: &dernier.ep,
                        bases: &dernier.bases,
                        nav: &etat.nav,
                    };
                    matches!(juger_point(&vue, ici), Some(Decision::Sert(_)))
                }
                _ => false,
            };
            out.push(sert);
        }
        out
    }

    /// Une base muette cinq minutes, dont le récepteur n'a perdu aucun satellite : avec un
    /// silence toléré plus long que la coupure, le service ressert dès son retour ; avec le
    /// réglage du cœur (120 s), il repart de zéro.
    #[test]
    fn reprise_a_chaud_apres_une_coupure() {
        let (run, point) = simuler(3_000.0);
        let coupure = (0, 60, 70); // époques de 30 s : cinq minutes
        let froid = servies(&run, &point, None, coupure);
        let chaud = servies(&run, &point, Some(900.0), coupure);
        let texte =
            |v: &[bool]| -> String { v.iter().map(|b| if *b { '#' } else { '.' }).collect() };
        println!("froid {}\nchaud {}", texte(&froid), texte(&chaud));
        // Avant la coupure, les deux services sont identiques et servent.
        assert_eq!(froid[..60], chaud[..60]);
        assert!(froid[59], "le réseau simulé devait servir avant la coupure");
        // Pendant la coupure, un sommet du triangle manque : personne ne sert.
        assert!(froid[60..70].iter().all(|s| !s));
        assert!(chaud[60..70].iter().all(|s| !s));
        // Au retour : à chaud, servi dès la première époque ; à froid, pas encore.
        assert!(
            chaud[70],
            "à chaud, le service devait reprendre au retour de la base"
        );
        assert!(chaud[70..].iter().all(|s| *s));
        assert!(
            !froid[70],
            "à froid, le service ne reprend pas tout de suite"
        );
        let retour_froid = froid[70..].iter().position(|s| *s);
        assert!(retour_froid.is_none_or(|k| k >= 4), "{retour_froid:?}");
    }

    /// L'arrondi de l'adresse de la demande (un millionième de degré) ne déplace pas la station
    /// virtuelle ; un rover qui a vraiment bougé, si.
    #[test]
    fn un_ecart_d_arrondi_ne_deplace_pas_la_station_virtuelle() {
        let adresse = (43.399_781, 3.701_827, 58.39);
        let gga = (43.399_780_83, 3.701_827_22, 58.392);
        assert!(!deplace(adresse, gga));
        assert!(deplace(adresse, (43.399_781, 3.701_847, 58.39)));
        assert!(deplace(adresse, (43.399_781, 3.701_827, 60.0)));
    }
}
