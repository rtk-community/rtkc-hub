//! Répétition du temps réel : outillage d'essai, pas un service de production.
//!
//! Trois rôles, un processus chacun, autour d'un caster NTRIP local :
//! - [`rejeu`] relit les fichiers RINEX d'un jour public et les publie comme des bases, une
//!   seconde de fichier par seconde d'horloge (RTCM 3 : 1005, 1033, éphémérides, MSM7) ;
//! - [`reseau`] lit ces bases sur le caster, fait tourner le cœur réseau époque par époque et
//!   sert la station virtuelle en continu, au contrat que le caster attend de vbsd ;
//! - [`mobile`] rejoue les mesures de la station retirée, s'abonne au caster avec une GGA et
//!   calcule sa position à chaque époque.
//!
//! L'horloge simulée est l'horloge du PC moins un décalage, le même pour les trois rôles :
//! le délai mesuré au mobile est donc celui de toute la chaîne.
//!
//! `--simule DOSSIER` remplace `--donnees`, `--jour` et `--reseau` : le dossier est celui d'un
//! réseau écrit par `gnss-sim network` (un `<NOM>.obs` par station, `brdc.nav`,
//! `coordonnees.csv`). Rien à télécharger, les mêmes fichiers à chaque fois : c'est ce que
//! rejoue l'essai de bout en bout du repli (`scripts/e2e-repli-vrs.sh`).

pub(crate) mod fabrique;
pub mod mobile;
pub mod rejeu;
pub(crate) mod reprise;
pub mod reseau;

use std::collections::BTreeMap;
use std::io::{Read, Write};
use std::net::TcpStream;
use std::path::Path;
use std::process::ExitCode;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use gnss_engine::eph::{EphSource, Ephemeris, NavStore};
use gnss_engine::models::{AntennaModel, V3};
use gnss_engine::obs::EpochObs;
use gnss_engine::products::{parse_rinex_nav, Antex, RinexObsHeader};
use gnss_engine::sat::Sys;
use gnss_engine::time::{Epoch, DAY_S};

use crate::preuve::{
    calibration_de, charger_atx, decalage_inscrit, lire_obs, lire_sinex, lire_texte, placer,
    Publie, RESEAUX,
};

pub(crate) const AGENT: &str = "NTRIP gnss-vrs-repetition/0.1";

/// `gnss-vrs repetition rejeu|reseau|mobile --cle valeur…`
pub fn lancer(args: &[String]) -> ExitCode {
    let resultat = match args.first().map(String::as_str) {
        Some("rejeu") => Options::lire(&args[1..]).and_then(|o| rejeu::lancer(&o)),
        Some("reseau") => Options::lire(&args[1..]).and_then(|o| reseau::lancer(&o)),
        Some("jumeau") => Options::lire(&args[1..]).and_then(|o| reseau::jumeau(&o)),
        Some("mobile") => Options::lire(&args[1..]).and_then(|o| mobile::lancer(&o)),
        Some("position") => Options::lire(&args[1..]).and_then(|o| position(&o)),
        Some("fusionner") => Options::lire(&args[1..]).and_then(|o| fusionner(&o)),
        Some("fabrique") => Options::lire(&args[1..]).and_then(|o| fabrique::lancer(&o)),
        _ => Err(
            "usage : gnss-vrs repetition rejeu|reseau|jumeau|mobile|position|fusionner|fabrique --cle valeur…"
                .into(),
        ),
    };
    match resultat {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("gnss-vrs repetition : {e}");
            ExitCode::from(1)
        }
    }
}

/// Écrit une ligne `NOM lat lon alt` par station du réseau (point de référence de l'antenne,
/// degrés et mètres). Sert à déclarer les bases au hub et à placer le rover.
fn position(o: &Options) -> Result<(), String> {
    let jeu = Jeu::ouvrir(o)?;
    for nom in &jeu.stations {
        let f = jeu.charger(nom)?;
        let g = gnss_engine::models::Geodetic::from_ecef(&f.arp);
        println!(
            "{} {:.8} {:.8} {:.4}",
            f.court(),
            g.lat.to_degrees(),
            g.lon.to_degrees(),
            g.h
        );
    }
    Ok(())
}

/// Assemble les fichiers RINEX d'une station (tranches de 15 min à 1 Hz du RGP, compressées
/// Hatanaka ou non) en un seul fichier RINEX : l'en-tête du premier, puis toutes les époques.
/// `--dossier` contient les tranches, `--station` leur préfixe, `--sortie` le fichier écrit.
fn fusionner(o: &Options) -> Result<(), String> {
    let dossier = Path::new(o.requis("dossier")?);
    let station = o.requis("station")?;
    let mut tranches: Vec<std::path::PathBuf> = std::fs::read_dir(dossier)
        .map_err(|e| format!("{} : {e}", dossier.display()))?
        .filter_map(|e| e.ok().map(|e| e.path()))
        .filter(|p| {
            let nom = p.file_name().and_then(|n| n.to_str()).unwrap_or("");
            nom.starts_with(station) && (nom.ends_with(".crx") || nom.ends_with(".rnx"))
        })
        .collect();
    tranches.sort();
    if tranches.is_empty() {
        return Err(format!(
            "{} : aucune tranche pour {station}",
            dossier.display()
        ));
    }
    let mut sortie = String::new();
    for (i, chemin) in tranches.iter().enumerate() {
        let texte = lire_texte(chemin)?;
        let rinex = if texte.contains("CRINEX VERS") {
            gnss_engine::crinex::decompress(&texte)
                .map_err(|e| format!("{} : {e}", chemin.display()))?
        } else {
            texte
        };
        if i == 0 {
            sortie.push_str(&rinex);
        } else {
            let fin = rinex
                .find("END OF HEADER")
                .and_then(|k| rinex[k..].find('\n').map(|n| k + n + 1))
                .ok_or_else(|| format!("{} : en-tête sans fin", chemin.display()))?;
            sortie.push_str(&rinex[fin..]);
        }
        if !sortie.ends_with('\n') {
            sortie.push('\n');
        }
    }
    let cible = o.requis("sortie")?;
    std::fs::write(cible, sortie).map_err(|e| format!("{cible} : {e}"))?;
    println!(
        "{station} : {} tranches assemblées dans {cible}",
        tranches.len()
    );
    Ok(())
}

/// Options `--cle valeur`.
pub(crate) struct Options(BTreeMap<String, String>);

impl Options {
    pub(crate) fn lire(args: &[String]) -> Result<Self, String> {
        let mut m = BTreeMap::new();
        let mut it = args.iter();
        while let Some(cle) = it.next() {
            let nom = cle
                .strip_prefix("--")
                .ok_or_else(|| format!("option attendue : {cle}"))?;
            let valeur = it
                .next()
                .ok_or_else(|| format!("--{nom} : valeur manquante"))?;
            m.insert(nom.to_string(), valeur.clone());
        }
        Ok(Options(m))
    }

    pub(crate) fn texte(&self, cle: &str) -> Option<&str> {
        self.0.get(cle).map(String::as_str)
    }

    pub(crate) fn requis(&self, cle: &str) -> Result<&str, String> {
        self.texte(cle).ok_or_else(|| format!("--{cle} manquant"))
    }

    pub(crate) fn nombre(&self, cle: &str, defaut: f64) -> Result<f64, String> {
        match self.texte(cle) {
            None => Ok(defaut),
            Some(v) => v
                .parse::<f64>()
                .ok()
                .filter(|x| x.is_finite())
                .ok_or_else(|| format!("--{cle} : nombre attendu, lu « {v} »")),
        }
    }

    pub(crate) fn liste(&self, cle: &str) -> Vec<String> {
        self.texte(cle)
            .map(|v| {
                v.split(',')
                    .map(|s| s.trim().to_string())
                    .filter(|s| !s.is_empty())
                    .collect()
            })
            .unwrap_or_default()
    }
}

/// Horloge simulée : l'heure du PC moins un décalage fixe. Avec `--vitesse N` (essais
/// seulement), elle avance N fois plus vite à partir de `--depart-mur` (heure Unix du PC) :
/// une fenêtre de 2 h passe en quelques minutes, et les délais mesurés ne veulent plus rien dire.
///
/// Après une coupure de la machine (voir `reprise`), elle repart du début de la fenêtre et
/// avance `rattrapage` fois plus vite jusqu'au point de reprise, puis reprend son rythme.
#[derive(Clone, Copy)]
pub(crate) struct Horloge {
    decalage_s: f64,
    vitesse: f64,
    depart_mur: f64,
    /// Vitesse du rattrapage (au moins 1).
    rattrapage: f64,
    /// Heure simulée (Unix) où le rattrapage s'arrête. Moins l'infini : pas de rattrapage.
    fin_rattrapage: f64,
}

/// Heure du PC (Unix, s).
pub(crate) fn heure_du_pc() -> f64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs_f64())
        .unwrap_or(0.0)
}

impl Horloge {
    pub(crate) fn nouvelle(o: &Options) -> Result<Self, String> {
        let vitesse = o.nombre("vitesse", 1.0)?;
        if vitesse < 1.0 {
            return Err("--vitesse : au moins 1".into());
        }
        Ok(Horloge {
            decalage_s: o.nombre("decalage", 0.0)?,
            vitesse,
            depart_mur: o.nombre("depart-mur", 0.0)?,
            rattrapage: 1.0,
            fin_rattrapage: f64::NEG_INFINITY,
        })
    }

    /// Horloge au temps du PC, sans décalage (essais).
    #[cfg(test)]
    pub(crate) fn du_pc() -> Self {
        Horloge {
            decalage_s: 0.0,
            vitesse: 1.0,
            depart_mur: 0.0,
            rattrapage: 1.0,
            fin_rattrapage: f64::NEG_INFINITY,
        }
    }

    /// Heure simulée (Unix) au départ de l'horloge : le début de la fenêtre rejouée.
    pub(crate) fn debut_simule(&self) -> f64 {
        self.depart_mur - self.decalage_s
    }

    /// La même fenêtre, relancée à l'heure `depart_mur` du PC : `rattrapage` fois plus vite
    /// jusqu'à l'heure simulée `fin_rattrapage`, puis au rythme d'origine.
    pub(crate) fn relancee(&self, depart_mur: f64, rattrapage: f64, fin_rattrapage: f64) -> Self {
        Horloge {
            decalage_s: depart_mur - self.debut_simule(),
            vitesse: self.vitesse,
            depart_mur,
            rattrapage: rattrapage.max(1.0),
            fin_rattrapage,
        }
    }

    fn simule(&self, unix: f64) -> f64 {
        let debut = self.debut_simule();
        let a_rattraper = (self.fin_rattrapage - debut).max(0.0);
        let ecoule = unix - self.depart_mur;
        if a_rattraper > 0.0 && ecoule * self.rattrapage < a_rattraper {
            debut + ecoule * self.rattrapage
        } else {
            debut + a_rattraper + (ecoule - a_rattraper / self.rattrapage) * self.vitesse
        }
    }

    pub(crate) fn maintenant(&self) -> Epoch {
        Epoch::from_unix_utc(self.simule(heure_du_pc()))
    }

    /// Secondes simulées qui passent pendant une seconde du PC, à cet instant.
    fn cadence(&self) -> f64 {
        if self.simule(heure_du_pc()) < self.fin_rattrapage {
            self.rattrapage
        } else {
            self.vitesse
        }
    }

    /// Retard sur l'instant simulé `t`, en secondes du PC (négatif : `t` est à venir).
    pub(crate) fn retard_s(&self, t: Epoch) -> f64 {
        self.maintenant().diff(t) / self.cadence()
    }

    /// Durée au PC de `secondes` simulées, à cet instant. Les attentes et les délais de
    /// reconnexion suivent ainsi l'horloge pendant un rattrapage.
    pub(crate) fn duree_mur(&self, secondes: f64) -> Duration {
        Duration::from_secs_f64((secondes / self.cadence()).max(0.0))
    }

    /// Dort jusqu'à l'instant simulé `t`.
    pub(crate) fn attendre(&self, t: Epoch) {
        loop {
            let reste = -self.retard_s(t);
            if reste <= 0.0 {
                return;
            }
            std::thread::sleep(Duration::from_secs_f64(reste.min(0.5)));
        }
    }
}

/// Une station lue dans les fichiers du jour, placée comme le fait le banc hors ligne.
pub(crate) struct Fichier {
    pub(crate) nom: String,
    /// Point de référence de l'antenne (ECEF, m).
    pub(crate) arp: V3,
    pub(crate) entete: RinexObsHeader,
    pub(crate) antenne: Option<AntennaModel>,
    pub(crate) epochs: Vec<EpochObs>,
}

impl Fichier {
    /// Nom court (quatre lettres), celui du mountpoint.
    pub(crate) fn court(&self) -> &str {
        self.nom.get(..4).unwrap_or(&self.nom)
    }
}

/// Le dossier d'un jour : coordonnées publiées, antennes, éphémérides.
pub(crate) struct Jeu {
    pub(crate) jour: std::path::PathBuf,
    pub(crate) stations: Vec<&'static str>,
    pub(crate) publies: BTreeMap<String, Publie>,
    pub(crate) atx: Antex,
    /// Toutes les éphémérides du fichier de navigation du jour.
    pub(crate) nav: NavStore,
}

impl Jeu {
    /// Le dossier d'un réseau simulé (`gnss-sim network`) : les stations et leurs repères sont
    /// ceux de `coordonnees.csv` (`station,x,y,z`), la navigation est `brdc.nav`, aucune antenne
    /// n'est calibrée, sauf avec `--atx` (le dossier vient alors de vraies bases : RINEX
    /// exportés du hub, voir `bench/vrs/repetition/bases-1hz-journees.sh`).
    fn simule(dossier: &Path, atx: Option<&str>) -> Result<Self, String> {
        let (noms, publies) = lire_coordonnees(&lire_texte(&dossier.join("coordonnees.csv"))?)?;
        let mut nav = NavStore::unbounded();
        nav.gal_prefer_inav = false;
        let n = parse_rinex_nav(&lire_texte(&dossier.join("brdc.nav"))?, &mut nav)
            .map_err(|e| format!("navigation : {e}"))?;
        if n == 0 {
            return Err("aucune éphéméride dans brdc.nav".into());
        }
        // Les noms vivent autant que le programme, comme ceux de la table des réseaux : une
        // poignée de chaînes, gardées une fois au démarrage.
        let stations = noms
            .into_iter()
            .map(|nom| &*Box::leak(nom.into_boxed_str()))
            .collect();
        Ok(Jeu {
            jour: dossier.to_path_buf(),
            stations,
            publies,
            atx: match atx {
                Some(chemin) => charger_atx(Path::new(chemin))?,
                None => Antex::default(),
            },
            nav,
        })
    }

    /// Même lecture que `gnss-vrs preuve` : `--donnees`, `--jour`, `--reseau` ; ou `--simule`.
    pub(crate) fn ouvrir(o: &Options) -> Result<Self, String> {
        if let Some(dossier) = o.texte("simule") {
            return Self::simule(Path::new(dossier), o.texte("atx"));
        }
        let donnees = Path::new(o.requis("donnees")?);
        let nom = o.texte("reseau").unwrap_or("rgp");
        let reseau = RESEAUX
            .iter()
            .find(|r| r.nom == nom)
            .ok_or_else(|| format!("réseau inconnu : {nom}"))?;
        let jour = donnees.join(o.requis("jour")?);
        let atx = charger_atx(&donnees.join("igs20.atx"))?;
        let mut nav = NavStore::unbounded();
        nav.gal_prefer_inav = false;
        let n = parse_rinex_nav(&lire_texte(&jour.join("nav.rnx"))?, &mut nav)
            .map_err(|e| format!("navigation : {e}"))?;
        if n == 0 {
            return Err("aucune éphéméride dans nav.rnx".into());
        }
        let mut publies = if jour.join("epn.snx").is_file() {
            lire_sinex(&lire_texte(&jour.join("epn.snx"))?)?
        } else {
            BTreeMap::new()
        };
        if jour.join("rgp.snx").is_file() {
            for (k, v) in lire_sinex(&lire_texte(&jour.join("rgp.snx"))?)? {
                if reseau.sinex == "rgp" || !publies.contains_key(&k) {
                    publies.insert(k, v);
                }
            }
        } else if reseau.sinex == "rgp" {
            return Err(format!("{} : pas de rgp.snx", jour.display()));
        }
        Ok(Jeu {
            jour,
            stations: reseau.stations.to_vec(),
            publies,
            atx,
            nav,
        })
    }

    /// Nom complet d'une station donnée par son nom court ou complet.
    pub(crate) fn nom_complet(&self, nom: &str) -> Result<&'static str, String> {
        self.stations
            .iter()
            .copied()
            .find(|s| *s == nom || s.get(..4) == Some(nom))
            .ok_or_else(|| format!("{nom} : station absente du réseau"))
    }

    pub(crate) fn charger(&self, nom: &str) -> Result<Fichier, String> {
        let publi = self
            .publies
            .get(&nom[..nom.len().min(4)])
            .or_else(|| self.publies.get(nom))
            .ok_or_else(|| format!("{nom} : absente du SINEX"))?;
        let chemin = if self.jour.join(format!("{nom}.crx")).is_file() {
            self.jour.join(format!("{nom}.crx"))
        } else if self.jour.join(format!("{nom}.obs")).is_file() {
            // Réseau simulé (`gnss-sim network`).
            self.jour.join(format!("{nom}.obs"))
        } else {
            self.jour.join(format!("{nom}.rnx"))
        };
        let obs = lire_obs(&chemin)?;
        let decalage = decalage_inscrit(nom, publi.exc_haut_m, obs.header.antenna_delta_hen[0]);
        let points = placer(publi, obs.header.antenna_delta_hen, decalage)?;
        let (antenne, _) = calibration_de(&self.atx, &obs.header);
        Ok(Fichier {
            nom: nom.to_string(),
            arp: points.arp,
            entete: obs.header,
            antenne,
            epochs: obs.epochs,
        })
    }
}

/// `coordonnees.csv` d'un réseau simulé : une ligne `station,x,y,z` (repère, ECEF, m) par
/// récepteur fixe, après une ligne d'en-tête. Rend les noms dans l'ordre du fichier et leurs
/// repères.
fn lire_coordonnees(texte: &str) -> Result<(Vec<String>, BTreeMap<String, Publie>), String> {
    let mut noms = Vec::new();
    let mut publies = BTreeMap::new();
    for ligne in texte.lines().skip(1).filter(|l| !l.trim().is_empty()) {
        let p: Vec<&str> = ligne.split(',').map(str::trim).collect();
        let lu = |i: usize| {
            p.get(i)
                .and_then(|x| x.parse::<f64>().ok())
                .filter(|x| x.is_finite())
        };
        match (p.first(), lu(1), lu(2), lu(3), p.len()) {
            (Some(nom), Some(x), Some(y), Some(z), 4) if !nom.is_empty() => {
                if publies.contains_key(*nom) {
                    return Err(format!("coordonnees.csv : {nom} en double"));
                }
                noms.push(nom.to_string());
                publies.insert(
                    nom.to_string(),
                    Publie {
                        xyz: [x, y, z],
                        epoque: String::new(),
                        exc_haut_m: None,
                    },
                );
            }
            _ => {
                return Err(format!(
                    "coordonnees.csv : station,x,y,z attendu, lu « {ligne} »"
                ))
            }
        }
    }
    if noms.is_empty() {
        return Err("coordonnees.csv : aucune station".into());
    }
    Ok((noms, publies))
}

/// Fenêtre rejouée : début et fin en secondes du jour GPS.
pub(crate) fn fenetre(o: &Options) -> Result<(i64, i64), String> {
    let debut_h = o.nombre("debut-h", 0.0)?;
    let heures = o.nombre("heures", 24.0)?;
    Ok((
        (debut_h * 3600.0).round() as i64,
        ((debut_h + heures) * 3600.0).round() as i64,
    ))
}

/// Seconde du jour d'une époque.
pub(crate) fn sod(t: Epoch) -> i64 {
    t.sec.rem_euclid(DAY_S)
}

/// Instant à partir duquel une éphéméride est réputée diffusée. GPS : deux heures avant son
/// temps de référence (elle est émise pendant les deux heures qui le précèdent). Les autres :
/// à leur temps de référence. Un récepteur réel ne connaît pas une éphéméride à venir ; le
/// banc hors ligne, qui a tout le fichier du jour, prend la plus proche, même future.
pub(crate) fn diffusee_a(e: &Ephemeris) -> Epoch {
    match e.source() {
        EphSource::GpsLnav | EphSource::QzssLnav => e.toe().add_secs(-7200.0),
        _ => e.toe(),
    }
}

/// Éphémérides GPS et Galileo du fichier déjà diffusées à l'instant `t` et encore valables.
pub(crate) fn diffusees(nav: &NavStore, t: Epoch) -> Vec<Ephemeris> {
    let mut out = Vec::new();
    for sat in nav.sats() {
        if !matches!(sat.sys, Sys::Gps | Sys::Galileo) {
            continue;
        }
        for e in nav.all(sat) {
            if diffusee_a(e).diff(t) <= 0.0 && t.diff(e.toe()) <= e.max_age() {
                out.push(e.clone());
            }
        }
    }
    out
}

/// Garde GPS et Galileo, comme le cœur réseau.
pub(crate) fn gps_galileo(e: &EpochObs) -> EpochObs {
    EpochObs {
        t: e.t,
        station_id: e.station_id,
        sats: e
            .sats
            .iter()
            .filter(|s| matches!(s.sat.sys, Sys::Gps | Sys::Galileo))
            .cloned()
            .collect(),
    }
}

fn adresse(caster: &str) -> std::io::Result<TcpStream> {
    let flux = TcpStream::connect(caster)?;
    flux.set_nodelay(true)?;
    Ok(flux)
}

fn refus(texte: &str) -> std::io::Error {
    std::io::Error::other(texte.to_string())
}

/// Lit jusqu'à la fin de l'en-tête de réponse. Rend la première ligne et les octets déjà
/// arrivés après l'en-tête.
fn lire_entete(flux: &mut TcpStream) -> std::io::Result<(String, Vec<u8>)> {
    flux.set_read_timeout(Some(Duration::from_secs(10)))?;
    let mut buf = Vec::new();
    let mut tmp = [0u8; 2048];
    loop {
        let fin_ligne = buf.windows(2).position(|w| w == b"\r\n");
        if let Some(i) = fin_ligne {
            let ligne = String::from_utf8_lossy(&buf[..i]).into_owned();
            if ligne.starts_with("ICY") || ligne.starts_with("SOURCETABLE") {
                return Ok((ligne, buf[i + 2..].to_vec()));
            }
            if let Some(j) = buf.windows(4).position(|w| w == b"\r\n\r\n") {
                return Ok((ligne, buf[j + 4..].to_vec()));
            }
        }
        if buf.len() > 16384 {
            return Err(refus("en-tête trop long"));
        }
        let n = flux.read(&mut tmp)?;
        if n == 0 {
            return Err(refus("connexion fermée pendant l'en-tête"));
        }
        buf.extend_from_slice(&tmp[..n]);
    }
}

/// Abonnement NTRIP 1 à un mountpoint, avec une GGA facultative. Rend le flux et les octets
/// de données déjà lus.
pub(crate) fn ouvrir_client(
    caster: &str,
    mountpoint: &str,
    gga: Option<&str>,
) -> std::io::Result<(TcpStream, Vec<u8>)> {
    let mut flux = adresse(caster)?;
    let mut requete = format!("GET /{mountpoint} HTTP/1.0\r\nUser-Agent: {AGENT}\r\n\r\n");
    if let Some(g) = gga {
        requete.push_str(g.trim_end());
        requete.push_str("\r\n");
    }
    flux.write_all(requete.as_bytes())?;
    let (ligne, reste) = lire_entete(&mut flux)?;
    if ligne.starts_with("SOURCETABLE") || !ligne.contains(" 200") {
        return Err(refus(&format!("{mountpoint} : {ligne}")));
    }
    Ok((flux, reste))
}

/// Connexion d'une base (NTRIP 1, `SOURCE`).
pub(crate) fn ouvrir_source(
    caster: &str,
    mountpoint: &str,
    mdp: &str,
) -> std::io::Result<TcpStream> {
    let mut flux = adresse(caster)?;
    let requete = format!("SOURCE {mdp} /{mountpoint}\r\nSource-Agent: {AGENT}\r\n\r\n");
    flux.write_all(requete.as_bytes())?;
    let (ligne, _) = lire_entete(&mut flux)?;
    if !ligne.contains(" 200") {
        return Err(refus(&format!("{mountpoint} : {ligne}")));
    }
    Ok(flux)
}

/// Centile d'une liste (0 à 100), `None` si elle est vide.
pub(crate) fn centile(valeurs: &[f64], p: f64) -> Option<f64> {
    let mut v: Vec<f64> = valeurs.iter().copied().filter(|x| x.is_finite()).collect();
    if v.is_empty() {
        return None;
    }
    v.sort_by(|a, b| a.total_cmp(b));
    let i = ((p / 100.0) * (v.len() - 1) as f64).round() as usize;
    v.get(i.min(v.len() - 1)).copied()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn centile_et_options() {
        assert_eq!(centile(&[], 50.0), None);
        assert_eq!(centile(&[3.0, 1.0, 2.0], 50.0), Some(2.0));
        assert_eq!(centile(&[3.0, 1.0, 2.0], 100.0), Some(3.0));
        let args: Vec<String> = ["--bases", "AGDE, MTP2", "--heures", "2"]
            .iter()
            .map(|s| s.to_string())
            .collect();
        let o = Options::lire(&args).expect("options");
        assert_eq!(o.liste("bases"), vec!["AGDE", "MTP2"]);
        assert_eq!(o.nombre("heures", 24.0), Ok(2.0));
        assert_eq!(o.nombre("debut-h", 8.0), Ok(8.0));
        assert!(o.requis("caster").is_err());
        assert!(Options::lire(&["bases".to_string()]).is_err());
    }

    /// Le dossier d'un réseau simulé se lit sans SINEX ni catalogue d'antennes : stations et
    /// repères de `coordonnees.csv`, mesures de `<NOM>.obs`, navigation de `brdc.nav`.
    #[test]
    fn un_reseau_simule_se_lit_dans_son_dossier() {
        use gnss_engine::products::{write_rinex_nav_dated, write_rinex_obs_dated, RinexVersion};
        use gnss_engine::sim::SimConfig;
        use gnss_engine::simnet::{self, NetReceiver, NetworkConfig};
        let monde = SimConfig {
            duration_s: 60.0,
            interval_s: 30.0,
            seed: 7,
            ..Default::default()
        };
        let mut cfg = NetworkConfig::new(monde.marker, monde);
        let atmo = cfg.atmosphere;
        for (k, (e, n)) in simnet::triangle(10.0).iter().enumerate() {
            cfg.receivers.push(NetReceiver::base(
                &format!("V{}", k + 1),
                atmo.geodetic_at(*e, *n, 100.0),
            ));
        }
        let run = simnet::simulate(&cfg);
        let dossier = std::env::temp_dir().join(format!("gnss-vrs-simule-{}", std::process::id()));
        std::fs::create_dir_all(&dossier).expect("dossier");
        let date = cfg.world.start.to_unix_utc();
        let mut csv = String::from(
            "station,x,y,z
",
        );
        for (k, r) in run.receivers.iter().enumerate() {
            let repere = r.receiver.marker.to_ecef();
            csv.push_str(&format!(
                "{},{:.4},{:.4},{:.4}
",
                r.receiver.name, repere[0], repere[1], repere[2]
            ));
            let mut entete = RinexObsHeader {
                marker: r.receiver.name.clone(),
                ..Default::default()
            };
            let signaux = cfg.receiver_config(k).expect("récepteur").signals;
            for (sys, sigs) in &signaux {
                let types = sigs
                    .iter()
                    .flat_map(|g| {
                        [
                            format!("C{}{}", g.band, g.attr),
                            format!("L{}{}", g.band, g.attr),
                        ]
                    })
                    .collect();
                entete.obs_types.insert(*sys, types);
            }
            std::fs::write(
                dossier.join(format!("{}.obs", r.receiver.name)),
                write_rinex_obs_dated(&entete, &r.obs, date),
            )
            .expect("obs");
        }
        std::fs::write(dossier.join("coordonnees.csv"), &csv).expect("csv");
        std::fs::write(
            dossier.join("brdc.nav"),
            write_rinex_nav_dated(&run.nav, RinexVersion::V304, date),
        )
        .expect("nav");

        let args = vec![
            "--simule".to_string(),
            dossier.to_string_lossy().into_owned(),
        ];
        let jeu = Jeu::ouvrir(&Options::lire(&args).expect("options")).expect("jeu simulé");
        assert_eq!(jeu.stations.len(), run.receivers.len());
        let premiere = jeu.stations[0];
        assert_eq!(jeu.nom_complet(premiere), Ok(premiere));
        let f = jeu.charger(premiere).expect("station");
        let repere = run.receivers[0].receiver.marker.to_ecef();
        for (a, b) in f.arp.iter().zip(repere) {
            assert!((a - b).abs() < 1e-3, "{:?}", f.arp);
        }
        assert_eq!(f.epochs.len(), run.receivers[0].obs.len());
        assert!(f.antenne.is_none());
        let _ = std::fs::remove_dir_all(&dossier);

        assert!(lire_coordonnees("station,x,y,z\n").is_err());
        assert!(lire_coordonnees("station,x,y,z\nA,1,2\n").is_err());
        assert!(lire_coordonnees("station,x,y,z\nA,1,2,3\nA,1,2,3\n").is_err());
    }

    #[test]
    fn horloge_acceleree() {
        let h = Horloge {
            decalage_s: 1000.0,
            vitesse: 1.0,
            depart_mur: 5000.0,
            rattrapage: 1.0,
            fin_rattrapage: f64::NEG_INFINITY,
        };
        assert!((h.simule(5000.0) - 4000.0).abs() < 1e-9);
        assert!((h.simule(5060.0) - 4060.0).abs() < 1e-9);
        let vite = Horloge { vitesse: 30.0, ..h };
        assert!((vite.simule(5000.0) - 4000.0).abs() < 1e-9);
        assert!((vite.simule(5060.0) - 5800.0).abs() < 1e-9);
    }

    #[test]
    fn horloge_relancee_rattrape_puis_reprend_son_rythme() {
        let h = Horloge {
            decalage_s: 1000.0,
            vitesse: 1.0,
            depart_mur: 5000.0,
            rattrapage: 1.0,
            fin_rattrapage: f64::NEG_INFINITY,
        };
        // Coupure : la fenêtre (début simulé 4000) repart à 9000 au PC, 20 fois plus vite
        // jusqu'à l'heure simulée 5200 (20 minutes de données en 60 s), puis au rythme normal.
        let r = h.relancee(9000.0, 20.0, 5200.0);
        assert!((r.debut_simule() - 4000.0).abs() < 1e-9);
        assert!((r.simule(9000.0) - 4000.0).abs() < 1e-9);
        assert!((r.simule(9030.0) - 4600.0).abs() < 1e-9);
        assert!((r.simule(9060.0) - 5200.0).abs() < 1e-9);
        assert!((r.simule(9090.0) - 5230.0).abs() < 1e-9);
        // Sans point de reprise : la fenêtre repart du début, au rythme normal.
        let froid = h.relancee(9000.0, 20.0, f64::NEG_INFINITY);
        assert!((froid.simule(9030.0) - 4030.0).abs() < 1e-9);
    }
}
