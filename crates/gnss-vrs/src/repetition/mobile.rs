//! Rover simulé : les vraies mesures de la station retirée, rejouées au rythme de l'horloge.
//!
//! Il s'abonne au caster avec une GGA (voie « vrs ») et, si `--proche` est donné, à la base
//! réelle la plus proche (voie « proche »). À chaque époque de ses propres mesures, il attend
//! la correction de la même époque au plus `--attente-s`, puis calcule sa position avec le
//! moteur de ligne de base, comme le banc hors ligne : mêmes réglages, mêmes seuils de fausse
//! fixation (5 cm en plan, 10 cm en hauteur).
//!
//! Il ne connaît que ce qu'un rover connaît : ses mesures, les éphémérides déjà diffusées, et
//! ce que le flux lui donne (1005, 1033, MSM). Sur la voie « vrs », un 1005 de station physique
//! signale que le caster s'est replié sur la base la plus proche : ces époques sont comptées
//! à part et ne sont pas calculées.
//!
//! Après une coupure de la machine (`--reprise`, voir `reprise`), il rejoue les époques déjà
//! dans son journal pour retrouver son état : il les recalcule sans rien réécrire, garde les
//! délais d'origine, et compte les lignes recalculées identiques ou non aux lignes d'origine.
//! Une époque restée sans correction ou en repli la première fois le reste au rejeu.
//! Pendant ce rattrapage il prend la station virtuelle directement au service (`--service`),
//! avec la même demande que le caster : le caster, lui, garde ses délais réels (il ne réessaie
//! la station virtuelle qu'une fois par minute) et ne peut pas suivre une horloge accélérée.
//! Le rattrapage fini, il revient au caster.

use std::collections::BTreeMap;
use std::io::{Read, Write};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, Receiver, RecvTimeoutError, Sender};
use std::sync::Arc;
use std::time::{Duration, Instant};

use gnss_codec::frame::Framer;
use gnss_codec::nmea::{build_gga_full, GgaFields};
use gnss_codec::station::{decode_1005, decode_1033, ReceiverInfo};
use gnss_engine::baseline::{l2w_unreliable, Baseline, BaselineConfig};
use gnss_engine::eph::{Ephemeris, NavStore};
use gnss_engine::models::{norm, sub, AntennaModel, Geodetic, V3};
use gnss_engine::obs::EpochObs;
use gnss_engine::ppp::Solution;
use gnss_engine::products::Antex;
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;

use super::reprise::{memes_colonnes, Reprise};
use super::{centile, diffusee_a, fenetre, ouvrir_client, sod, Fichier, Horloge, Jeu, Options};
use crate::preuve::{SEUIL_HAUT_M, SEUIL_PLAN_M};

enum Evenement {
    Epoque {
        voie: usize,
        obs: Box<EpochObs>,
        recu: Epoch,
    },
    Position {
        voie: usize,
        id: u16,
        xyz: V3,
        non_physique: bool,
    },
    Materiel {
        voie: usize,
        info: Box<ReceiverInfo>,
    },
}

#[derive(Default)]
struct Mesures {
    fixes: u64,
    fausses: u64,
    justes: u64,
    somme_plan: f64,
    somme_haut: f64,
    pire_plan: f64,
    pire_haut: f64,
    premiere_s: Option<f64>,
}

struct Voie {
    nom: &'static str,
    epoques: BTreeMap<i64, (EpochObs, Epoch)>,
    position: Option<(u16, V3, bool)>,
    materiel: Option<ReceiverInfo>,
    ligne: Option<Baseline>,
    reference: Option<V3>,
    mesures: Mesures,
    delais: Vec<f64>,
    /// Époques calculées (correction de la même époque reçue à temps).
    calculees: u64,
    /// Époques sans correction à temps.
    sans: u64,
    /// Époques où le flux venait d'une station physique (repli du caster).
    repli: u64,
    /// Changements de point de référence (le filtre repart).
    reprises: u64,
    echecs: u64,
}

impl Voie {
    fn nouvelle(nom: &'static str) -> Self {
        Voie {
            nom,
            epoques: BTreeMap::new(),
            position: None,
            materiel: None,
            ligne: None,
            reference: None,
            mesures: Mesures::default(),
            delais: Vec::new(),
            calculees: 0,
            sans: 0,
            repli: 0,
            reprises: 0,
            echecs: 0,
        }
    }
}

const ENTETE: &str = "sod,voie,etat,delai_s,station,plan_mm,haut_mm,n_sat,ratio,ecart_reference_m";

/// Compte des lignes rejouées pendant un rattrapage.
#[derive(Default)]
struct Rejoue {
    lignes: u64,
    identiques: u64,
    differentes: u64,
}

impl Rejoue {
    fn noter(&mut self, identique: bool, seconde: i64, voie: &str) {
        self.lignes += 1;
        if identique {
            self.identiques += 1;
        } else {
            self.differentes += 1;
            if self.differentes <= 20 {
                eprintln!(
                    "mobile : rattrapage : {seconde} s, voie {voie} : ligne différente de l'origine"
                );
            }
        }
    }
}

pub(crate) fn lancer(o: &Options) -> Result<(), String> {
    // Avant le chargement des fichiers : une relance après coupure doit être vue tout de suite.
    let (horloge, mut reprise) = Reprise::rejoindre(o)?;
    let jeu = Jeu::ouvrir(o)?;
    let cible = jeu.charger(jeu.nom_complet(o.requis("cible")?)?)?;
    let (debut, fin) = fenetre(o)?;
    let caster = o.requis("caster")?.to_string();
    let attente = Duration::from_secs_f64(o.nombre("attente-s", 10.0)?.max(0.0));
    let vrai = Geodetic::from_ecef(&cible.arp);
    eprintln!(
        "mobile : {} à {:.6} {:.6} {:.3} m, {} époques dans le fichier",
        cible.court(),
        vrai.lat.to_degrees(),
        vrai.lon.to_degrees(),
        vrai.h,
        cible.epochs.len()
    );

    let (tx, rx) = channel::<Evenement>();
    let mut voies = vec![Voie::nouvelle("vrs")];
    if let Some(proche) = o.texte("proche") {
        voies.push(Voie::nouvelle("proche"));
        let (tx, caster, proche) = (tx.clone(), caster.clone(), proche.to_string());
        std::thread::spawn(move || suivre(1, &caster, &proche, None, horloge, &tx, None));
    }

    // À une reprise, le journal est gardé : `deja` porte ses lignes, par époque et par voie.
    let mut deja: BTreeMap<(i64, String), String> = BTreeMap::new();
    let mut journal = match o.texte("journal") {
        Some(chemin) => {
            let (f, anciennes) = reprise.journal(chemin, ENTETE)?;
            for l in anciennes {
                let mut champs = l.splitn(3, ',');
                if let (Some(s), Some(voie), Some(reste)) =
                    (champs.next(), champs.next(), champs.next())
                {
                    if let Ok(s) = s.parse::<i64>() {
                        deja.insert((s, voie.to_string()), reste.to_string());
                    }
                }
            }
            Some(f)
        }
        None => None,
    };
    let derniere_ancienne = deja.keys().next_back().map(|(s, _)| *s);
    let mut rejoue = Rejoue::default();

    // La voie « vrs » : par le caster, sauf pendant un rattrapage où elle vient du service.
    let mountpoint = o.texte("mountpoint").unwrap_or("VBS").to_string();
    let par_le_caster = {
        let (tx, caster) = (tx.clone(), caster.clone());
        move || {
            std::thread::spawn(move || {
                suivre(0, &caster, &mountpoint, Some(vrai), horloge, &tx, None)
            });
        }
    };
    let fin_du_direct = Arc::new(AtomicBool::new(false));
    let mut retour_au_caster = match (derniere_ancienne, o.texte("service")) {
        (Some(_), Some(service)) => {
            // La demande du caster au service : `%.6f/%.6f/%.1f`.
            let chemin = format!(
                "{:.6}/{:.6}/{:.1}",
                vrai.lat.to_degrees(),
                vrai.lon.to_degrees(),
                vrai.h
            );
            let (tx, service, arret) = (tx.clone(), service.to_string(), fin_du_direct.clone());
            std::thread::spawn(move || {
                suivre(0, &service, &chemin, None, horloge, &tx, Some(arret))
            });
            Some(par_le_caster)
        }
        _ => {
            par_le_caster();
            None
        }
    };
    drop(tx);

    // Éphémérides du récepteur du rover : celles du fichier, livrées quand elles sont diffusées.
    let mut a_venir: Vec<(Epoch, Ephemeris)> = Vec::new();
    for sat in jeu.nav.sats() {
        for e in jeu.nav.all(sat) {
            a_venir.push((diffusee_a(e), e.clone()));
        }
    }
    a_venir.sort_by(|a, b| b.0.diff(a.0).total_cmp(&0.0));
    let mut nav = NavStore::default();
    nav.gal_prefer_inav = false;

    let mut depart: Option<Epoch> = None;
    let mut epoques = 0u64;
    for obs in &cible.epochs {
        let seconde = sod(obs.t);
        if seconde < debut || seconde >= fin {
            continue;
        }
        // Époque déjà au journal : elle est rejouée, même en retard. Époque plus ancienne que
        // la fin du journal et absente : elle avait été sautée, elle l'est encore.
        let ancienne = derniere_ancienne.is_some_and(|d| seconde <= d);
        let rejouee = ancienne
            && voies
                .iter()
                .any(|v| deja.contains_key(&(seconde, v.nom.to_string())));
        if ancienne && !rejouee {
            continue;
        }
        if !rejouee && horloge.retard_s(obs.t) > 5.0 {
            continue;
        }
        horloge.attendre(obs.t);
        while a_venir.last().is_some_and(|(d, _)| d.diff(obs.t) <= 0.0) {
            if let Some((_, e)) = a_venir.pop() {
                nav.insert(e);
            }
        }
        let depart = *depart.get_or_insert(obs.t);
        epoques += 1;
        let k = obs.t.sec;
        // Lignes d'origine de cette époque, par voie. Une voie restée sans correction la
        // première fois n'est pas attendue.
        let origines: Vec<Option<String>> = voies
            .iter()
            .map(|v| deja.remove(&(seconde, v.nom.to_string())))
            .collect();
        // Époque sans correction ou en repli la première fois : elle est reprise telle quelle.
        let telle_quelle = |o: &Option<String>| {
            o.as_deref().is_some_and(|l| {
                l.starts_with("sans,") || l.starts_with("sans_position,") || l.starts_with("repli,")
            })
        };
        let limite = Instant::now() + horloge.duree_mur(attente.as_secs_f64());
        loop {
            if voies
                .iter()
                .zip(&origines)
                .all(|(v, o)| telle_quelle(o) || v.epoques.contains_key(&k))
            {
                break;
            }
            let reste = limite.saturating_duration_since(Instant::now());
            if reste.is_zero() {
                break;
            }
            match rx.recv_timeout(reste) {
                Ok(e) => ranger(&mut voies, e),
                Err(RecvTimeoutError::Timeout) => break,
                Err(RecvTimeoutError::Disconnected) => break,
            }
        }
        vider(&rx, &mut voies);
        for (voie, origine) in voies.iter_mut().zip(&origines) {
            if let (true, Some(origine)) = (telle_quelle(origine), origine) {
                if origine.starts_with("repli,") {
                    voie.repli += 1;
                } else {
                    voie.sans += 1;
                }
                rejoue.noter(true, seconde, voie.nom);
                voie.epoques.retain(|cle, _| *cle > k);
                continue;
            }
            let n_delais = voie.delais.len();
            let ligne = calculer(voie, k, obs, &cible, &jeu.atx, &nav, depart);
            match origine {
                Some(origine) => {
                    // Le délai compté est celui du premier passage, pas celui du rattrapage.
                    let delai = origine
                        .split(',')
                        .nth(1)
                        .and_then(|d| d.parse::<f64>().ok());
                    if let (true, Some(d), Some(dernier)) =
                        (voie.delais.len() > n_delais, delai, voie.delais.last_mut())
                    {
                        *dernier = d;
                    }
                    rejoue.noter(memes_colonnes(origine, &ligne, &[1]), seconde, voie.nom);
                }
                None => {
                    if let Some(j) = journal.as_mut() {
                        let _ = writeln!(j, "{seconde},{},{ligne}", voie.nom);
                    }
                }
            }
            voie.epoques.retain(|cle, _| *cle > k);
        }
        if let Some(j) = journal.as_mut() {
            let _ = j.flush();
        }
        if rejouee {
            if derniere_ancienne == Some(seconde) {
                reprise.rattrape(rejoue.lignes, rejoue.identiques, rejoue.differentes);
                // Fin du rattrapage : la station virtuelle revient par le caster.
                fin_du_direct.store(true, Ordering::Relaxed);
                if let Some(lancer) = retour_au_caster.take() {
                    lancer();
                }
            }
        } else {
            reprise.point(obs.t, journal.as_mut());
        }
        if epoques.is_multiple_of(20) {
            for v in &voies {
                eprintln!(
                    "mobile : {} s, voie {} : {} calculées, {} fixées, {} fausses, {} sans correction, {} en repli",
                    seconde, v.nom, v.calculees, v.mesures.fixes, v.mesures.fausses, v.sans, v.repli
                );
            }
        }
    }
    let bilan = bilan(&cible, epoques, &voies);
    println!("{bilan}");
    if let Some(chemin) = o.texte("bilan") {
        std::fs::write(chemin, &bilan).map_err(|e| format!("{chemin} : {e}"))?;
    }
    Ok(())
}

fn vider(rx: &Receiver<Evenement>, voies: &mut [Voie]) {
    while let Ok(e) = rx.try_recv() {
        ranger(voies, e);
    }
}

fn ranger(voies: &mut [Voie], e: Evenement) {
    match e {
        Evenement::Epoque { voie, obs, recu } => {
            if let Some(v) = voies.get_mut(voie) {
                v.epoques
                    .insert(obs.t.sec + obs.t.frac.round() as i64, (*obs, recu));
            }
        }
        Evenement::Position {
            voie,
            id,
            xyz,
            non_physique,
        } => {
            if let Some(v) = voies.get_mut(voie) {
                v.position = Some((id, xyz, non_physique));
            }
        }
        Evenement::Materiel { voie, info } => {
            if let Some(v) = voies.get_mut(voie) {
                v.materiel = Some(*info);
            }
        }
    }
}

/// Antennes calibrées de la ligne (référence, rover). Station calculée (1005 « non
/// physique ») : un point sans antenne, seul le rover est calibré, quel que soit le 1033. Vraie
/// base : les deux, seulement si les deux sont connues (en corriger une seule fausserait
/// davantage qu'aucune).
fn antennes_ligne(
    non_physique: bool,
    reference: Option<AntennaModel>,
    rover: Option<AntennaModel>,
) -> (Option<AntennaModel>, Option<AntennaModel>) {
    if non_physique {
        (None, rover)
    } else if reference.is_some() && rover.is_some() {
        (reference, rover)
    } else {
        (None, None)
    }
}

/// Calcule une époque sur une voie. Rend la fin de la ligne du journal.
fn calculer(
    voie: &mut Voie,
    k: i64,
    obs: &EpochObs,
    cible: &Fichier,
    atx: &Antex,
    nav: &NavStore,
    depart: Epoch,
) -> String {
    let Some((correction, recu)) = voie.epoques.remove(&k) else {
        voie.sans += 1;
        return "sans,,,,,,,".into();
    };
    let delai = recu.diff(obs.t);
    let Some((id, xyz, non_physique)) = voie.position else {
        voie.sans += 1;
        return format!("sans_position,{delai:.3},,,,,,");
    };
    if voie.nom == "vrs" && !non_physique {
        voie.repli += 1;
        return format!("repli,{delai:.3},{id},,,,,");
    }
    voie.delais.push(delai);
    let deplace = voie.reference.is_none_or(|r| norm(&sub(&r, &xyz)) > 0.01);
    if deplace {
        if voie.ligne.is_some() {
            voie.reprises += 1;
        }
        let mut cfg = BaselineConfig::default();
        let materiel = voie.materiel.as_ref();
        let antenne_ref = materiel
            .and_then(|m| atx.receiver_or_no_radome(&m.antenna, &m.antenna_serial))
            .map(|(m, _)| m.clone());
        (cfg.ref_antenna, cfg.ppp.rcv_antenna) =
            antennes_ligne(non_physique, antenne_ref, cible.antenne.clone());
        cfg.avoid_gps_l2w_a = materiel.is_some_and(|m| l2w_unreliable(&m.receiver));
        cfg.avoid_gps_l2w_b = l2w_unreliable(&cible.entete.receiver_type);
        // Les deux réglages du banc hors ligne (`preuve::reglage`), pour toute cadence : deux
        // minutes d'arc avant de fixer, erreurs de mesure corrélées sur 30 s.
        if let Some(ar) = cfg.ppp.ar.as_mut() {
            ar.min_arc_step_s = 30.0;
        }
        cfg.ppp.noise_correlation_s = crate::preuve::CORRELATION_MESURES_S;
        voie.ligne = Some(Baseline::new(cfg, xyz));
        voie.reference = Some(xyz);
    }
    voie.calculees += 1;
    let ecart = norm(&sub(&xyz, &cible.arp));
    let Some(ligne) = voie.ligne.as_mut() else {
        return format!("erreur,{delai:.3},{id},,,,,{ecart:.3}");
    };
    match ligne.process_pair(&correction, obs, nav) {
        Ok(sol) => {
            let (plan, haut) = noter(&sol, cible.arp, &mut voie.mesures, depart);
            format!(
                "{},{delai:.3},{id},{:.1},{:.1},{},{:.2},{ecart:.3}",
                if sol.fixed { "fixe" } else { "flottant" },
                plan * 1000.0,
                haut * 1000.0,
                sol.n_sat,
                sol.ratio
            )
        }
        Err(_) => {
            voie.echecs += 1;
            format!("echec,{delai:.3},{id},,,,,{ecart:.3}")
        }
    }
}

/// Même compte que le banc hors ligne. Rend l'écart en plan et en hauteur (m).
fn noter(sol: &Solution, vrai: V3, mesures: &mut Mesures, depart: Epoch) -> (f64, f64) {
    let enu = Geodetic::from_ecef(&vrai).to_enu(&sub(&sol.pos, &vrai));
    let plan = (enu[0] * enu[0] + enu[1] * enu[1]).sqrt();
    let haut = enu[2];
    if !sol.fixed {
        return (plan, haut);
    }
    mesures.fixes += 1;
    if plan > SEUIL_PLAN_M || haut.abs() > SEUIL_HAUT_M {
        mesures.fausses += 1;
    } else {
        mesures.justes += 1;
        mesures.somme_plan += plan;
        mesures.somme_haut += haut;
    }
    if plan > mesures.pire_plan {
        mesures.pire_plan = plan;
    }
    if haut.abs() > mesures.pire_haut.abs() {
        mesures.pire_haut = haut;
    }
    if mesures.premiere_s.is_none() {
        mesures.premiere_s = Some(sol.t.diff(depart));
    }
    (plan, haut)
}

fn gga(vrai: &Geodetic, t: Epoch) -> String {
    let (_, _, _, h, m, s) = t.to_utc();
    build_gga_full(&GgaFields {
        lat: vrai.lat.to_degrees(),
        lon: vrai.lon.to_degrees(),
        alt_m: vrai.h,
        utc_hms: (h, m, s),
        quality: 1,
        nsats: 12,
        hdop: 0.8,
        diff_age_s: None,
    })
}

/// Abonnement à un mountpoint, relancé tant que le rover tourne. Avec `vrai`, une GGA part à
/// la connexion puis toutes les 10 s.
fn suivre(
    voie: usize,
    caster: &str,
    mountpoint: &str,
    vrai: Option<Geodetic>,
    horloge: Horloge,
    tx: &Sender<Evenement>,
    arret: Option<Arc<AtomicBool>>,
) {
    let fini = || arret.as_ref().is_some_and(|a| a.load(Ordering::Relaxed));
    let mut decodeur = Feeder::new();
    let mut dernier_refus = String::new();
    loop {
        if fini() {
            return;
        }
        let phrase = vrai.as_ref().map(|g| gga(g, horloge.maintenant()));
        let (mut flux, reste) = match ouvrir_client(caster, mountpoint, phrase.as_deref()) {
            Ok(v) => v,
            Err(e) => {
                let refus = e.to_string();
                if refus != dernier_refus {
                    eprintln!("mobile : {mountpoint} : {refus}");
                    dernier_refus = refus;
                }
                std::thread::sleep(horloge.duree_mur(5.0));
                continue;
            }
        };
        dernier_refus.clear();
        eprintln!("mobile : abonné à {mountpoint}");
        decodeur.reset_framing();
        let mut trames = Framer::default();
        let _ = flux.set_read_timeout(Some(Duration::from_secs(1)));
        let mut derniere_gga = Instant::now();
        let mut dernier_octet = Instant::now();
        let mut tmp = [0u8; 8192];
        let mut premier = reste;
        loop {
            if fini() {
                return;
            }
            if let Some(g) = vrai.as_ref() {
                if derniere_gga.elapsed() >= Duration::from_secs(10) {
                    if flux
                        .write_all(gga(g, horloge.maintenant()).as_bytes())
                        .is_err()
                    {
                        break;
                    }
                    derniere_gga = Instant::now();
                }
            }
            let octets: Vec<u8> = if premier.is_empty() {
                match flux.read(&mut tmp) {
                    Ok(0) => break,
                    Ok(n) => tmp[..n].to_vec(),
                    Err(e)
                        if e.kind() == std::io::ErrorKind::WouldBlock
                            || e.kind() == std::io::ErrorKind::TimedOut =>
                    {
                        if dernier_octet.elapsed() >= Duration::from_secs(180) {
                            eprintln!("mobile : {mountpoint} muet depuis 180 s, reconnexion");
                            break;
                        }
                        continue;
                    }
                    Err(_) => break,
                }
            } else {
                std::mem::take(&mut premier)
            };
            dernier_octet = Instant::now();
            let recu = horloge.maintenant();
            trames.push(&octets);
            while let Some(trame) = trames.next_frame() {
                let charge = trame.payload();
                let envoi = match trame.msg_type() {
                    1005 | 1006 => decode_1005(charge).map(|p| Evenement::Position {
                        voie,
                        id: p.station_id,
                        xyz: [p.x, p.y, p.z],
                        non_physique: p.non_physical,
                    }),
                    1033 => decode_1033(charge).map(|info| Evenement::Materiel {
                        voie,
                        info: Box::new(info),
                    }),
                    _ => None,
                };
                if let Some(e) = envoi {
                    if tx.send(e).is_err() {
                        return;
                    }
                }
            }
            for obs in decodeur.push(&octets, recu) {
                let e = Evenement::Epoque {
                    voie,
                    obs: Box::new(obs),
                    recu,
                };
                if tx.send(e).is_err() {
                    return;
                }
            }
        }
        eprintln!("mobile : {mountpoint} déconnecté");
        std::thread::sleep(horloge.duree_mur(5.0));
    }
}

fn nombre(v: Option<f64>, decimales: usize) -> String {
    match v {
        Some(x) if x.is_finite() => format!("{x:.decimales$}"),
        _ => "null".into(),
    }
}

fn bilan(cible: &Fichier, epoques: u64, voies: &[Voie]) -> String {
    let mut parts = Vec::new();
    for v in voies {
        let m = &v.mesures;
        let moyenne = |somme: f64| (m.justes > 0).then_some(somme / m.justes as f64 * 1000.0);
        parts.push(format!(
            "    \"{}\": {{\"calculees\": {}, \"sans_correction\": {}, \"repli_base_proche\": {}, \"echecs\": {}, \"reprises\": {}, \"fixees\": {}, \"justes\": {}, \"fausses\": {}, \"plan_mm\": {}, \"haut_mm\": {}, \"pire_plan_mm\": {}, \"pire_haut_mm\": {}, \"premiere_fixation_s\": {}, \"delai_median_s\": {}, \"delai_p95_s\": {}, \"delai_max_s\": {}}}",
            v.nom,
            v.calculees,
            v.sans,
            v.repli,
            v.echecs,
            v.reprises,
            m.fixes,
            m.justes,
            m.fausses,
            nombre(moyenne(m.somme_plan), 1),
            nombre(moyenne(m.somme_haut), 1),
            nombre(Some(m.pire_plan * 1000.0), 1),
            nombre(Some(m.pire_haut * 1000.0), 1),
            nombre(m.premiere_s, 0),
            nombre(centile(&v.delais, 50.0), 3),
            nombre(centile(&v.delais, 95.0), 3),
            nombre(centile(&v.delais, 100.0), 3),
        ));
    }
    format!(
        "{{\n  \"cible\": \"{}\",\n  \"epoques\": {},\n  \"voies\": {{\n{}\n  }}\n}}",
        cible.court(),
        epoques,
        parts.join(",\n")
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Station calculée : seul le rover est calibré. Vraie base : les deux, ou aucune si l'une
    /// manque.
    #[test]
    fn une_station_calculee_est_un_point_sans_antenne() {
        let a = |nom: &str| {
            Some(AntennaModel {
                name: nom.into(),
                ..Default::default()
            })
        };
        let noms = |(r, m): (Option<AntennaModel>, Option<AntennaModel>)| {
            (r.map(|x| x.name), m.map(|x| x.name))
        };
        assert_eq!(
            noms(antennes_ligne(true, a("ANCRE"), a("ROVER"))),
            (None, Some("ROVER".into()))
        );
        assert_eq!(
            noms(antennes_ligne(true, None, a("ROVER"))),
            (None, Some("ROVER".into()))
        );
        assert_eq!(
            noms(antennes_ligne(false, a("BASE"), a("ROVER"))),
            (Some("BASE".into()), Some("ROVER".into()))
        );
        assert_eq!(noms(antennes_ligne(false, None, a("ROVER"))), (None, None));
    }
}
