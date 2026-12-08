//! Rejeu : les fichiers RINEX d'un jour, publiés comme des bases NTRIP au rythme de l'horloge.
//!
//! Chaque station a sa connexion `SOURCE` au caster et y pousse, époque par époque :
//! 1005 (point de référence de l'antenne) et 1033 (antenne, récepteur) toutes les 10 s,
//! les éphémérides GPS (1019) et Galileo I/NAV (1046) déjà diffusées toutes les 30 s,
//! puis les MSM7 GPS (1077) et Galileo (1097) de l'époque.
//!
//! Un fichier RINEX ne porte pas de temps de verrouillage, seulement un indicateur de saut.
//! Le rejeu le reconstitue, comme un récepteur : la durée depuis le début de l'arc de phase,
//! remise à zéro à un saut signalé ou après deux minutes de silence du signal. Sans cela la trame MSM
//! annonce « verrouillé depuis 0 s » à chaque époque, et tout récepteur en aval y lit un saut.
//!
//! `--coupures AGDE:3600:300` coupe la base AGDE 3 600 s après le début, pendant 300 s : son
//! lien au caster tombe, le récepteur continue de suivre ses satellites.
//!
//! `--silences AGDE:3600:1` : la base reste connectée mais n'envoie pas ses époques pendant 1 s
//! (un accroc : une époque perdue). Une coupure, elle, coûte aussi le temps de la reconnexion,
//! au caster comme au service.
//!
//! Essai de la station témoin : `--deplacer MTP2:3600:0.5` fait monter l'antenne de MTP2 de
//! 0,50 m, 3 600 s après le début, sans changer la position qu'elle déclare (une base qui a
//! bougé ; voir [`crate::temoin::deplacer_antenne`]).
//!
//! `--declarer W:3600:0.15` fait l'inverse : à partir de 3 600 s, la station W déclare (trame
//! 1005) une position 0,15 m plus haute, sans que son antenne bouge (des coordonnées fausses
//! saisies dans le récepteur). Sert à l'essai du repli (`scripts/e2e-repli-vrs.sh`) : une
//! station témoin se voit alors aussitôt à 15 cm de sa position déclarée.

use std::collections::{BTreeMap, HashMap};
use std::io::Write;
use std::net::TcpStream;
use std::sync::Arc;

use gnss_codec::frame::encode_frame;
use gnss_codec::station::{encode_1005, encode_1033, ReceiverInfo, StationPosition};
use gnss_engine::eph::{to_rtcm, EphSource, Ephemeris, NavStore};
use gnss_engine::models::{Geodetic, V3};
use gnss_engine::obs::{EpochObs, Msm7Encoder};
use gnss_engine::sat::{Sat, Signal};
use gnss_engine::time::Epoch;

use super::reprise::Reprise;
use super::{diffusees, fenetre, gps_galileo, ouvrir_source, sod, Fichier, Horloge, Jeu, Options};

struct Contexte {
    caster: String,
    horloge: Horloge,
    nav: NavStore,
    debut: i64,
    fin: i64,
    latence_s: f64,
    /// (station, début en secondes après le début de la fenêtre, durée).
    coupures: Vec<(String, f64, f64)>,
    /// (station, début, durée) : connectée, mais muette.
    silences: Vec<(String, f64, f64)>,
    /// (station, début en secondes après le début de la fenêtre, montée de l'antenne en m).
    deplacements: Vec<(String, f64, f64)>,
    /// (station, début en secondes après le début de la fenêtre, montée de la position
    /// déclarée en m).
    declarations: Vec<(String, f64, f64)>,
}

/// Lit `STATION:a:b` (deux nombres) pour l'option `cle`.
pub(super) fn triplets(
    o: &Options,
    cle: &str,
    forme: &str,
) -> Result<Vec<(String, f64, f64)>, String> {
    let mut v = Vec::new();
    for c in o.liste(cle) {
        let p: Vec<&str> = c.split(':').collect();
        let lu = |i: usize| p.get(i).and_then(|x| x.parse::<f64>().ok());
        match (p.first(), lu(1), lu(2), p.len()) {
            (Some(s), Some(a), Some(b), 3) => v.push((s.to_string(), a, b)),
            _ => return Err(format!("--{cle} : {forme} attendu, lu « {c} »")),
        }
    }
    Ok(v)
}

pub(crate) fn lancer(o: &Options) -> Result<(), String> {
    // Avant le chargement des fichiers : une relance après coupure doit être vue tout de suite.
    let (horloge, reprise) = Reprise::rejoindre(o)?;
    let jeu = Jeu::ouvrir(o)?;
    let (debut, fin) = fenetre(o)?;
    let mut mdp: BTreeMap<String, String> = BTreeMap::new();
    for paire in o.liste("mdp") {
        let (station, secret) = paire
            .split_once('=')
            .ok_or_else(|| format!("--mdp : STATION=secret attendu, lu « {paire} »"))?;
        mdp.insert(station.to_string(), secret.to_string());
    }
    let coupures = triplets(o, "coupures", "STATION:début:durée")?;
    let silences = triplets(o, "silences", "STATION:début:durée")?;
    let deplacements = triplets(o, "deplacer", "STATION:début:montée_m")?;
    let declarations = triplets(o, "declarer", "STATION:début:montée_m")?;
    let voulues = o.liste("stations");
    let noms: Vec<&str> = if voulues.is_empty() {
        jeu.stations.clone()
    } else {
        let mut v = Vec::new();
        for n in &voulues {
            v.push(jeu.nom_complet(n)?);
        }
        v
    };
    let mut fichiers = Vec::new();
    for nom in noms {
        let f = jeu.charger(nom)?;
        eprintln!(
            "rejeu : {} chargée, {} époques, antenne {}",
            f.court(),
            f.epochs.len(),
            f.entete.antenna_type.trim()
        );
        fichiers.push(f);
    }
    let ctx = Arc::new(Contexte {
        caster: o.requis("caster")?.to_string(),
        horloge,
        nav: jeu.nav,
        debut,
        fin,
        latence_s: o.nombre("latence-s", 0.1)?,
        coupures,
        silences,
        deplacements,
        declarations,
    });
    let mut fils = Vec::new();
    for (i, f) in fichiers.into_iter().enumerate() {
        let secret = mdp
            .get(f.court())
            .cloned()
            .ok_or_else(|| format!("--mdp : rien pour {}", f.court()))?;
        let ctx = Arc::clone(&ctx);
        let id = u16::try_from(i + 1).unwrap_or(1);
        fils.push(std::thread::spawn(move || publier(&f, id, &secret, &ctx)));
    }
    for f in fils {
        let _ = f.join();
    }
    // Avec la reprise, le rejeu reste en vie après sa dernière époque : s'il s'arrêtait, Docker
    // ne le relancerait pas après une coupure et les rovers ne pourraient plus rien rattraper.
    if o.texte("reprise").is_some() {
        eprintln!(
            "rejeu : fini (génération {}), en attente",
            reprise.generation
        );
        loop {
            std::thread::sleep(std::time::Duration::from_secs(3600));
        }
    }
    Ok(())
}

/// Silence d'un signal au-delà duquel son arc de phase est tenu pour rompu (s). En deçà, une
/// époque absente du fichier n'est pas une perte de verrouillage : le récepteur la signalerait
/// par son indicateur. C'est aussi le délai après lequel le cœur réseau oublie un satellite.
const TROU_ARC_S: f64 = 120.0;

/// Arcs de phase d'une station : début et dernière époque vue, par satellite et par signal.
#[derive(Default)]
pub(super) struct Verrous {
    arcs: HashMap<(Sat, Signal), (Epoch, Epoch)>,
}

impl Verrous {
    /// Écrit le temps de verrouillage de chaque phase de l'époque. `pas_s` est la cadence du
    /// fichier. Un saut signalé ferme l'arc ; un silence de plus de [`TROU_ARC_S`] aussi.
    pub(super) fn dater(&mut self, e: &mut EpochObs, pas_s: f64) {
        for s in &mut e.sats {
            for x in &mut s.signals {
                if x.phase.is_none() {
                    continue;
                }
                let cle = (s.sat, x.sig);
                let suite = self
                    .arcs
                    .get(&cle)
                    .filter(|(_, dernier)| !x.slip && e.t.diff(*dernier) <= pas_s.max(TROU_ARC_S))
                    .map(|(debut, _)| *debut);
                let debut = suite.unwrap_or(e.t);
                self.arcs.insert(cle, (debut, e.t));
                x.lock_ms = Some((e.t.diff(debut).max(0.0) * 1e3).round() as u64);
            }
        }
    }
}

/// Montée de l'antenne de la station à cette seconde (essai), ou 0.
pub(super) fn montee(
    deplacements: &[(String, f64, f64)],
    debut: i64,
    station: &str,
    seconde: i64,
) -> f64 {
    let depuis = (seconde - debut) as f64;
    deplacements
        .iter()
        .filter(|(s, a, _)| s == station && depuis >= *a)
        .map(|(_, _, h)| *h)
        .sum()
}

fn coupee(ctx: &Contexte, station: &str, seconde: i64) -> bool {
    dans(&ctx.coupures, ctx.debut, station, seconde)
}

/// La station est dans une des périodes (station, début après `debut`, durée) à cette seconde.
fn dans(periodes: &[(String, f64, f64)], debut: i64, station: &str, seconde: i64) -> bool {
    let depuis = (seconde - debut) as f64;
    periodes
        .iter()
        .any(|(s, a, d)| s == station && depuis >= *a && depuis < *a + *d)
}

/// Trames 1019 et 1046 : pour chaque satellite, la dernière éphéméride déjà diffusée à `t`.
pub(super) fn trames_ephemerides(nav: &NavStore, t: Epoch) -> Vec<u8> {
    let mut dernieres: BTreeMap<Sat, Ephemeris> = BTreeMap::new();
    for e in diffusees(nav, t) {
        if !matches!(e.source(), EphSource::GpsLnav | EphSource::GalInav) {
            continue;
        }
        let garde = dernieres
            .get(&e.sat())
            .is_none_or(|d| e.toe().diff(d.toe()) > 0.0);
        if garde {
            dernieres.insert(e.sat(), e);
        }
    }
    let mut out = Vec::new();
    for e in dernieres.values() {
        if let Ephemeris::Kepler(k) = e {
            if let Some(charge) = to_rtcm(k) {
                out.extend(encode_frame(&charge));
            }
        }
    }
    out
}

/// Position déclarée : le point de référence de l'antenne, monté de `haut_m` selon la verticale
/// du lieu (essai `--declarer`).
fn position_declaree(arp: &V3, haut_m: f64) -> V3 {
    if haut_m == 0.0 {
        return *arp;
    }
    let lieu = Geodetic::from_ecef(arp);
    gnss_engine::models::add(arp, &lieu.from_enu(&[0.0, 0.0, haut_m]))
}

fn description(f: &Fichier, id: u16, haut_declare_m: f64) -> Vec<u8> {
    let declaree = position_declaree(&f.arp, haut_declare_m);
    let position = StationPosition {
        msg_type: 1005,
        station_id: id,
        itrf_year: 0,
        gps: true,
        glonass: false,
        galileo: true,
        non_physical: false,
        single_oscillator: true,
        quarter_cycle: 0,
        x: declaree[0],
        y: declaree[1],
        z: declaree[2],
        antenna_height: None,
    };
    let materiel = ReceiverInfo {
        station_id: id,
        antenna: f.entete.antenna_type.trim_end().to_string(),
        antenna_setup_id: 0,
        antenna_serial: f.entete.antenna_serial.trim().to_string(),
        receiver: f.entete.receiver_type.trim().to_string(),
        firmware: String::new(),
        receiver_serial: String::new(),
    };
    let mut out = encode_frame(&encode_1005(&position));
    out.extend(encode_frame(&encode_1033(&materiel)));
    out
}

fn publier(f: &Fichier, id: u16, mdp: &str, ctx: &Contexte) {
    let nom = f.court().to_string();
    let mut encodeur = Msm7Encoder::new();
    let mut verrous = Verrous::default();
    let pas_s = f
        .epochs
        .windows(2)
        .map(|w| w[1].t.diff(w[0].t))
        .filter(|d| *d > 0.0)
        .fold(f64::INFINITY, f64::min);
    let pas_s = if pas_s.is_finite() { pas_s } else { 30.0 };
    let mut flux: Option<TcpStream> = None;
    let mut derniere_description = i64::MIN / 2;
    let mut dernieres_ephemerides = i64::MIN / 2;
    let mut envoyees = 0u64;
    let mut etait_coupee = false;
    let mut deplacee = false;
    for e in &f.epochs {
        let seconde = sod(e.t);
        if seconde < ctx.debut || seconde >= ctx.fin {
            continue;
        }
        // Départ en retard : on ne rattrape pas le passé en rafale.
        if ctx.horloge.retard_s(e.t) > 5.0 {
            continue;
        }
        ctx.horloge.attendre(e.t.add_secs(ctx.latence_s));
        // Le récepteur mesure pendant la coupure : c'est son lien au caster qui tombe, pas son
        // suivi. Les arcs de phase et les temps de verrouillage continuent donc de courir.
        let mut datee = gps_galileo(e);
        verrous.dater(&mut datee, pas_s);
        let h = montee(&ctx.deplacements, ctx.debut, &nom, seconde);
        if h != 0.0 {
            if !deplacee {
                eprintln!(
                    "rejeu : {nom} : antenne montée de {h:.3} m à {seconde} s du jour (essai)"
                );
                deplacee = true;
            }
            crate::temoin::deplacer_antenne(&mut datee, &f.arp, h, &ctx.nav);
        }
        let mesures = encodeur.encode(&datee, id);
        if dans(&ctx.silences, ctx.debut, &nom, seconde) {
            // Accroc : la connexion reste ouverte, l'époque n'est pas envoyée.
            eprintln!("rejeu : {nom} muette à {seconde} s du jour");
            continue;
        }
        if coupee(ctx, &nom, seconde) {
            if !etait_coupee {
                eprintln!("rejeu : {nom} coupée à {seconde} s du jour");
            }
            etait_coupee = true;
            flux = None;
            continue;
        }
        if etait_coupee {
            eprintln!("rejeu : {nom} relancée à {seconde} s du jour");
            etait_coupee = false;
        }
        let mut neuve = false;
        if flux.is_none() {
            match ouvrir_source(&ctx.caster, &nom, mdp) {
                Ok(s) => {
                    flux = Some(s);
                    neuve = true;
                }
                Err(err) => {
                    eprintln!("rejeu : {nom} : {err}");
                    continue;
                }
            }
        }
        let mut octets = Vec::new();
        if neuve || seconde - derniere_description >= 10 {
            let declare = montee(&ctx.declarations, ctx.debut, &nom, seconde);
            octets.extend(description(f, id, declare));
            derniere_description = seconde;
        }
        if neuve || seconde - dernieres_ephemerides >= 30 {
            octets.extend(trames_ephemerides(&ctx.nav, e.t));
            dernieres_ephemerides = seconde;
        }
        for charge in mesures {
            octets.extend(encode_frame(&charge));
        }
        let ecrit = flux.as_mut().map(|s| s.write_all(&octets));
        match ecrit {
            Some(Ok(())) => envoyees += 1,
            Some(Err(err)) => {
                eprintln!("rejeu : {nom} : écriture : {err}");
                flux = None;
            }
            None => {}
        }
    }
    eprintln!("rejeu : {nom} terminé, {envoyees} époques envoyées");
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Coupures et silences : une période couvre [début, début + durée[, en secondes après le
    /// début de la fenêtre, pour sa station seulement.
    #[test]
    fn une_periode_de_silence_couvre_sa_seule_station() {
        let p = vec![
            ("V1".to_string(), 100.0, 1.0),
            ("V2".to_string(), 0.0, 30.0),
        ];
        assert!(!dans(&p, 1000, "V1", 1099));
        assert!(dans(&p, 1000, "V1", 1100));
        assert!(!dans(&p, 1000, "V1", 1101));
        assert!(dans(&p, 1000, "V2", 1029));
        assert!(!dans(&p, 1000, "V3", 1100));
    }

    /// `--declarer` : la position déclarée monte selon la verticale du lieu, de la hauteur
    /// demandée, et seulement à partir de l'instant demandé ; sans lui, c'est le point de
    /// référence de l'antenne.
    #[test]
    fn la_position_declaree_monte_a_l_instant_demande() {
        let arp = Geodetic {
            lat: 46.035_f64.to_radians(),
            lon: 3.99_f64.to_radians(),
            h: 320.0,
        }
        .to_ecef();
        assert_eq!(position_declaree(&arp, 0.0), arp);
        let haute = position_declaree(&arp, 0.15);
        let lieu = Geodetic::from_ecef(&haute);
        assert!((lieu.h - 320.15).abs() < 1e-4, "{}", lieu.h);
        assert!((lieu.lat.to_degrees() - 46.035).abs() < 1e-8);
        assert!((lieu.lon.to_degrees() - 3.99).abs() < 1e-8);
        let plan = vec![
            ("W".to_string(), 600.0, 0.15),
            ("W".to_string(), 900.0, -0.15),
        ];
        assert_eq!(montee(&plan, 36_000, "W", 36_500), 0.0);
        assert_eq!(montee(&plan, 36_000, "W", 36_600), 0.15);
        assert_eq!(montee(&plan, 36_000, "W", 36_900), 0.0);
        assert_eq!(montee(&plan, 36_000, "V1", 36_700), 0.0);
    }
    use gnss_engine::obs::{ObsSignal, SatObs};
    use gnss_engine::sat::Sys;
    use gnss_engine::stream::Feeder;

    fn epoque(t: i64, slip: bool) -> EpochObs {
        let signal = |bande: u8, attr: char, cycles: f64| ObsSignal {
            sig: Signal::new(bande, attr),
            code: Some(22_000_000.0 + t as f64),
            phase: Some(cycles + t as f64),
            doppler: None,
            cnr: Some(45.0),
            lock_ms: None,
            slip,
            half_cycle: false,
        };
        EpochObs {
            t: Epoch::new(1_400_000_000 + t, 0.0),
            station_id: 1,
            sats: vec![SatObs {
                sat: Sat::new(Sys::Gps, 5),
                glo_channel: None,
                signals: vec![signal(1, 'C', 115_000_000.0), signal(2, 'W', 90_000_000.0)],
            }],
        }
    }

    /// Le temps de verrouillage croît d'époque en époque, repart de zéro à un saut signalé et
    /// après un long silence, pas pour une époque manquante, et survit à une trame MSM7.
    #[test]
    fn verrouillage_reconstitue() {
        let mut verrous = Verrous::default();
        let mut encodeur = Msm7Encoder::new();
        let mut decodeur = Feeder::new();
        let mut lus = Vec::new();
        // 0, 30, 60 : arc continu ; 90 : saut signalé ; 120 ; 180 : l'époque 150 manque, l'arc
        // tient ; 420 : quatre minutes de silence, l'arc repart.
        for (t, slip) in [
            (0, false),
            (30, false),
            (60, false),
            (90, true),
            (120, false),
            (180, false),
            (420, false),
        ] {
            let mut e = epoque(t, slip);
            verrous.dater(&mut e, 30.0);
            let attendu = e.sats[0].signals[0].lock_ms;
            let mut octets = Vec::new();
            for charge in encodeur.encode(&e, 1) {
                octets.extend(encode_frame(&charge));
            }
            let recues = decodeur.push(&octets, e.t);
            assert_eq!(recues.len(), 1);
            let recu = recues[0].sats[0].signals[0].lock_ms;
            lus.push((attendu, recu));
        }
        let ecrits: Vec<Option<u64>> = lus.iter().map(|(a, _)| *a).collect();
        assert_eq!(
            ecrits,
            vec![
                Some(0),
                Some(30_000),
                Some(60_000),
                Some(0),
                Some(30_000),
                Some(90_000),
                Some(0),
            ]
        );
        // L'indicateur MSM arrondit vers le bas : jamais plus que le vrai, et au moins 90 % de
        // l'intervalle, la marge que le moteur exige pour ne pas déclarer un saut.
        for (ecrit, recu) in &lus {
            let (ecrit, recu) = (ecrit.expect("écrit"), recu.expect("reçu"));
            assert!(recu <= ecrit, "{recu} > {ecrit}");
            assert!(
                recu as f64 >= 0.9 * ecrit as f64,
                "{recu} trop loin de {ecrit}"
            );
        }
    }
}
