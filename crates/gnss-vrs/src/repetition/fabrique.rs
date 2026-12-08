//! Fabrique hors ligne : la station virtuelle et l'état du réseau, écrits dans des fichiers.
//!
//! Outil du banc `bench/vbs-alternative` (comparaison de vbsd, de ses variantes et de ce
//! service sur les mêmes fichiers, avec le même rover). Il ne sert personne : il relit un
//! dossier de réseau (`--simule`, ou les jeux publics comme `preuve`), fait tourner le cœur
//! réseau sur toutes les stations sauf la cible, et écrit :
//!
//! - `--sortie FICHIER.obs` : la station virtuelle demandée à la position de la cible, époque
//!   par époque, en RINEX 3 (les mêmes observations que les trames MSM7 du service) ;
//! - `--etat FICHIER.csv` (avec `--maitre NOM`) : l'état du réseau rapporté à une base
//!   maîtresse, c'est-à-dire, pour chaque autre base et chaque satellite, la correction
//!   dispersive (ionosphère sur la première fréquence) et la correction non dispersive entière
//!   (troposphère et orbite, modèle compris), entiers fixés. C'est ce qu'un moteur à base
//!   maîtresse et auxiliaires (vbsd) interpole ; voir `patches/vbsd-alternative`.
//!
//! Format de l'état, une ligne par base auxiliaire et par satellite :
//! `AAAA MM JJ hh mm ss.sss,BASE,SAT,iono_m,nondisp_m,sigma_iono_m,sigma_nondisp_m,ferme,wl,n1`
//! (temps GPS ; valeurs « base moins maîtresse » ; un terme commun à tous les satellites d'une
//! constellation reste dedans, il disparaît en double différence).

use std::collections::{BTreeMap, BTreeSet};
use std::fmt::Write as _;
use std::time::Instant;

use gnss_engine::netrtk::{L2Tracked, NetConfig, NetCore, NetStation};
use gnss_engine::obs::{EpochObs, Msm7Encoder};
use gnss_engine::products::{write_rinex_obs, RinexObsHeader};
use gnss_engine::sat::Sys;
use gnss_engine::time::Epoch;

use super::{fenetre, gps_galileo, sod, Fichier, Jeu, Options};
use crate::geometrie::Plan;
use crate::preuve::{bandes_de, codes_de};
use crate::{servir, Decision, Demande, Methode, Motif};

/// Une base du cœur, décrite par son fichier entier (bandes, codes, suivi de L2), comme le
/// banc hors ligne.
pub(crate) fn station_du_coeur(f: &Fichier) -> NetStation {
    let mut st = NetStation::new(f.court(), f.arp);
    st.antenna = f.antenne.clone();
    st.receiver = f.entete.receiver_type.trim().to_string();
    st.bands = bandes_de(&f.entete.obs_types);
    st.phase_codes = codes_de(&f.entete.obs_types);
    let mut suivi = L2Tracked::default();
    for e in &f.epochs {
        suivi.add(e);
    }
    st.l2_tracked = Some(suivi);
    st
}

fn motif_court(m: Motif) -> &'static str {
    match m {
        Motif::HorsDuReseau => "hors du réseau",
        Motif::TriangleOuvert => "triangle ouvert",
        Motif::TropPeuDeSatellites => "trop peu de satellites",
    }
}

/// Types d'observation du fichier écrit : ceux que la synthèse a réellement produits.
fn types_vus(epoques: &[EpochObs]) -> std::collections::HashMap<Sys, Vec<String>> {
    let mut vus: BTreeMap<Sys, BTreeSet<(u8, char)>> = BTreeMap::new();
    for e in epoques {
        for s in &e.sats {
            for x in &s.signals {
                vus.entry(s.sat.sys)
                    .or_default()
                    .insert((x.sig.band, x.sig.attr));
            }
        }
    }
    vus.into_iter()
        .map(|(sys, signaux)| {
            let mut types = Vec::new();
            for (bande, attribut) in signaux {
                types.push(format!("C{bande}{attribut}"));
                types.push(format!("L{bande}{attribut}"));
            }
            (sys, types)
        })
        .collect()
}

/// `gnss-vrs repetition fabrique --simule DOSSIER --cible NOM --sortie F.obs
///  [--etat F.csv --maitre NOM] [--bases A,B,C] [--methode lineaire|plan] [--debut-h H --heures N]`
pub(crate) fn lancer(o: &Options) -> Result<(), String> {
    let jeu = Jeu::ouvrir(o)?;
    let (debut, fin) = if o.texte("debut-h").is_some() || o.texte("heures").is_some() {
        fenetre(o)?
    } else {
        (0, i64::MAX)
    };
    let cible_nom = jeu.nom_complet(o.requis("cible")?)?;
    let cible = jeu.charger(cible_nom)?;
    let gardees = o.liste("bases");
    let mut fichiers = Vec::new();
    for nom in jeu.stations.iter().filter(|n| **n != cible_nom) {
        if !gardees.is_empty() && !gardees.iter().any(|g| g == nom) {
            continue;
        }
        fichiers.push(jeu.charger(nom)?);
    }
    if fichiers.len() < 3 {
        return Err("il faut au moins trois bases autour de la cible".into());
    }
    let methode = match o.texte("methode").unwrap_or("lineaire") {
        "lineaire" => Methode::Lineaire,
        "plan" => Methode::MoindresCarres,
        autre => return Err(format!("--methode : lineaire ou plan, lu « {autre} »")),
    };
    let mut coeur = NetCore::new(
        NetConfig::default(),
        fichiers.iter().map(station_du_coeur).collect(),
    );
    let marqueurs: Vec<_> = fichiers.iter().map(|f| f.arp).collect();
    let plan = Plan::du_reseau(&marqueurs).ok_or("géométrie du réseau illisible")?;
    let coords: Vec<(f64, f64)> = marqueurs.iter().map(|m| plan.projeter(m)).collect();
    let (est, nord) = plan.projeter(&cible.arp);
    let maitre = match o.texte("maitre") {
        Some(nom) => Some(
            fichiers
                .iter()
                .position(|f| f.court() == nom || f.nom == nom)
                .ok_or_else(|| format!("--maitre {nom} : base absente"))?,
        ),
        None => None,
    };
    if o.texte("etat").is_some() && maitre.is_none() {
        return Err("--etat demande --maitre NOM".into());
    }

    // Époques de la fenêtre, toutes bases confondues, dans l'ordre.
    let index: Vec<BTreeMap<i64, usize>> = fichiers
        .iter()
        .map(|f| {
            f.epochs
                .iter()
                .enumerate()
                .filter(|(_, e)| fin == i64::MAX || (debut..fin).contains(&sod(e.t)))
                .map(|(i, e)| (e.t.sec, i))
                .collect()
        })
        .collect();
    let mut instants: BTreeSet<i64> = BTreeSet::new();
    for m in &index {
        instants.extend(m.keys().copied());
    }

    let mut encodeur = Msm7Encoder::new();
    let mut virtuelles: Vec<EpochObs> = Vec::new();
    let mut refus: BTreeMap<&'static str, u64> = BTreeMap::new();
    let mut etat = String::new();
    let mut lignes_etat = 0u64;
    let mut calcul = std::time::Duration::ZERO;
    for k in &instants {
        let t = Epoch::new(*k, 0.0);
        let lot: Vec<Option<EpochObs>> = fichiers
            .iter()
            .enumerate()
            .map(|(b, f)| index[b].get(k).map(|i| gps_galileo(&f.epochs[*i])))
            .collect();
        let bases: Vec<Option<&EpochObs>> = lot.iter().map(|e| e.as_ref()).collect();
        let depart = Instant::now();
        let ep = coeur.process(t, &bases, &jeu.nav);
        let demande = Demande {
            nav: &jeu.nav,
            coords: &coords,
            est_m: est,
            nord_m: nord,
            position: cible.arp,
            bases: &bases,
            station_id: 1,
            hauteur_antenne_m: None,
            methode,
        };
        match servir(&coeur, &ep, &demande, &mut encodeur) {
            Some(Decision::Sert(faite)) => virtuelles.push(faite.epoch),
            Some(Decision::Refuse { motif, .. }) => {
                *refus.entry(motif_court(motif)).or_insert(0) += 1
            }
            None => *refus.entry("demande illisible").or_insert(0) += 1,
        }
        calcul += depart.elapsed();
        if let Some(m) = maitre {
            let (y, mo, d, h, mi, s) = t.to_gps_civil();
            for base in coeur.corrections_from(m, &ep, false) {
                let nom = fichiers[base.station].court();
                for c in &base.sats {
                    let _ = writeln!(
                        etat,
                        "{y:04} {mo:02} {d:02} {h:02} {mi:02} {s:06.3},{nom},{},{:.4},{:.4},{:.4},{:.4},{},{},{}",
                        c.sat,
                        c.iono_m,
                        c.nondisp_m + c.tropo_model_m,
                        c.sigma_iono_m,
                        c.sigma_nondisp_m,
                        u8::from(c.closed),
                        c.wl,
                        c.n1
                    );
                    lignes_etat += 1;
                }
            }
        }
    }

    if let Some(chemin) = o.texte("sortie") {
        let entete = RinexObsHeader {
            version: 3.04,
            marker: "VRS".into(),
            receiver_type: "VIRTUELLE GNSS-VRS".into(),
            approx_xyz: Some(cible.arp),
            interval: cible.entete.interval,
            obs_types: types_vus(&virtuelles),
            ..Default::default()
        };
        std::fs::write(chemin, write_rinex_obs(&entete, &virtuelles))
            .map_err(|e| format!("{chemin} : {e}"))?;
    }
    if let Some(chemin) = o.texte("etat") {
        std::fs::write(chemin, etat).map_err(|e| format!("{chemin} : {e}"))?;
    }
    let n = instants.len().max(1);
    println!(
        "fabrique : {} bases, {} liaisons, {} triangles, {} époques, {} servies ({:.1} %), calcul {:.2} ms par époque",
        fichiers.len(),
        coeur.links.len(),
        coeur.triangles.len(),
        instants.len(),
        virtuelles.len(),
        100.0 * virtuelles.len() as f64 / n as f64,
        calcul.as_secs_f64() * 1000.0 / n as f64
    );
    for (motif, compte) in &refus {
        println!("fabrique : {compte} époques refusées, {motif}");
    }
    if maitre.is_some() {
        println!("fabrique : état du réseau, {lignes_etat} lignes");
    }
    Ok(())
}

#[cfg(test)]
mod essais {
    use super::*;
    use gnss_engine::obs::{ObsSignal, SatObs};
    use gnss_engine::sat::{Sat, Signal};

    #[test]
    fn les_types_ecrits_sont_ceux_des_mesures() {
        let signal = |texte: &str| ObsSignal {
            sig: Signal::parse(texte).expect("signal"),
            code: Some(2.0e7),
            phase: Some(1.0e8),
            doppler: None,
            cnr: None,
            lock_ms: None,
            slip: false,
            half_cycle: false,
        };
        let e = EpochObs {
            t: Epoch::new(1_000_000, 0.0),
            station_id: 1,
            sats: vec![
                SatObs {
                    sat: Sat::new(Sys::Gps, 2),
                    glo_channel: None,
                    signals: vec![signal("1C"), signal("2L")],
                },
                SatObs {
                    sat: Sat::new(Sys::Galileo, 4),
                    glo_channel: None,
                    signals: vec![signal("7Q")],
                },
            ],
        };
        let types = types_vus(&[e]);
        assert_eq!(types[&Sys::Gps], ["C1C", "L1C", "C2L", "L2L"]);
        assert_eq!(types[&Sys::Galileo], ["C7Q", "L7Q"]);
    }

    #[test]
    fn chaque_refus_a_son_libelle() {
        assert_eq!(motif_court(Motif::HorsDuReseau), "hors du réseau");
        assert_eq!(motif_court(Motif::TriangleOuvert), "triangle ouvert");
        assert_eq!(
            motif_court(Motif::TropPeuDeSatellites),
            "trop peu de satellites"
        );
    }
}
