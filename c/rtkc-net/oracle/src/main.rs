//! Oracle du cœur réseau en C : NetCore de gnss-engine sur un dossier de `gnss-sim network`,
//! comme `gnss-vrs repetition fabrique --simule … --etat …` (même lecture, mêmes stations, même
//! fenêtre, même boucle), sans la station virtuelle (`servir` ne modifie pas le cœur).
//!
//! `mnet-oracle DOSSIER BASES DEBUT_H HEURES BITS [ETAT.csv MAITRE]`
//!
//! BITS : une ligne par époque, maîtresse, base et satellite, pour chaque base prise tour à
//! tour comme maîtresse (ce que rend `gnss_net_state`) :
//! `sec_gps maîtresse base sauts sat ferme wl n1 el iono nondisp tropo sigma_iono sigma_nondisp`,
//! les réels en bits IEEE 754 (16 chiffres hexadécimaux). ETAT : le CSV de fabrique, octet pour
//! octet (il valide la lecture de l'oracle contre `gnss-vrs`).
//!
//! Lecture recopiée de crates/gnss-vrs (`Jeu::simule`, `Jeu::charger`, `placer`, `bandes_de`,
//! `codes_de`, `station_du_coeur`, `gps_galileo`, `fenetre`, `sod`), privés au crate : le
//! crate n'est pas modifié.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::fmt::Write as _;

use gnss_engine::eph::NavStore;
use gnss_engine::models::{add, scale, Geodetic};
use gnss_engine::netrtk::{L2Tracked, NetConfig, NetCore, NetStation};
use gnss_engine::obs::EpochObs;
use gnss_engine::products::{parse_rinex_nav, parse_rinex_obs, RinexObsHeader};
use gnss_engine::sat::Sys;
use gnss_engine::time::Epoch;

const DAY_S: i64 = 86400;

fn lire_texte(chemin: &std::path::Path) -> Result<String, String> {
    let octets = std::fs::read(chemin).map_err(|e| format!("{} : {e}", chemin.display()))?;
    Ok(String::from_utf8_lossy(&octets).into_owned())
}

/// `lire_coordonnees` de gnss-vrs : noms dans l'ordre du fichier et repères.
fn lire_coordonnees(texte: &str) -> Result<(Vec<String>, BTreeMap<String, [f64; 3]>), String> {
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
                publies.insert(nom.to_string(), [x, y, z]);
            }
            _ => return Err(format!("coordonnees.csv : ligne illisible « {ligne} »")),
        }
    }
    Ok((noms, publies))
}

/// `bandes_de` de gnss-vrs.
fn bandes_de(types: &HashMap<Sys, Vec<String>>) -> BTreeMap<Sys, BTreeSet<u8>> {
    types
        .iter()
        .filter_map(|(sys, codes)| {
            let bandes: BTreeSet<u8> = codes
                .iter()
                .filter(|c| c.starts_with('L'))
                .filter_map(|c| c[1..].chars().next()?.to_digit(10))
                .filter_map(|d| u8::try_from(d).ok())
                .collect();
            if bandes.is_empty() {
                None
            } else {
                Some((*sys, bandes))
            }
        })
        .collect()
}

/// `codes_de` de gnss-vrs.
fn codes_de(types: &HashMap<Sys, Vec<String>>) -> BTreeMap<(Sys, u8), BTreeSet<char>> {
    let mut out: BTreeMap<(Sys, u8), BTreeSet<char>> = BTreeMap::new();
    for (sys, codes) in types {
        for c in codes.iter().filter(|c| c.starts_with('L')) {
            let mut lettres = c[1..].chars();
            let bande = lettres
                .next()
                .and_then(|d| d.to_digit(10))
                .and_then(|d| u8::try_from(d).ok());
            if let (Some(bande), Some(attr)) = (bande, lettres.next()) {
                out.entry((*sys, bande)).or_default().insert(attr);
            }
        }
    }
    out
}

struct Fichier {
    nom: String,
    arp: [f64; 3],
    entete: RinexObsHeader,
    epochs: Vec<EpochObs>,
}

impl Fichier {
    fn court(&self) -> &str {
        self.nom.get(..4).unwrap_or(&self.nom)
    }
}

/// `Jeu::charger` + `placer` sans décalage inscrit ni SINEX (réseau simulé, pas d'ANTEX).
fn charger(dossier: &std::path::Path, nom: &str, xyz: [f64; 3]) -> Result<Fichier, String> {
    let chemin = dossier.join(format!("{nom}.obs"));
    let obs = parse_rinex_obs(&lire_texte(&chemin)?).map_err(|e| format!("{nom} : {e}"))?;
    let [h, e, n] = obs.header.antenna_delta_hen;
    let g = Geodetic::from_ecef(&xyz);
    let (est, nord, haut) = g.enu_axes();
    let arp = add(
        &add(&add(&xyz, &scale(&est, e)), &scale(&nord, n)),
        &scale(&haut, h),
    );
    Ok(Fichier {
        nom: nom.to_string(),
        arp,
        entete: obs.header,
        epochs: obs.epochs,
    })
}

/// `station_du_coeur` de fabrique (sans antenne : pas d'ANTEX pour un réseau simulé).
fn station_du_coeur(f: &Fichier) -> NetStation {
    let mut st = NetStation::new(f.court(), f.arp);
    st.antenna = None;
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

fn gps_galileo(e: &EpochObs) -> EpochObs {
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

fn sod(t: Epoch) -> i64 {
    t.sec.rem_euclid(DAY_S)
}

fn bits(x: f64) -> String {
    format!("{:016x}", x.to_bits())
}

fn lancer(a: &[String]) -> Result<(), String> {
    if a.len() != 5 && a.len() != 7 {
        return Err("usage : mnet-oracle DOSSIER BASES DEBUT_H HEURES BITS [ETAT.csv MAITRE]".into());
    }
    let dossier = std::path::Path::new(&a[0]);
    let gardees: Vec<&str> = a[1].split(',').filter(|s| !s.is_empty()).collect();
    let debut_h: f64 = a[2].parse().map_err(|_| "DEBUT_H")?;
    let heures: f64 = a[3].parse().map_err(|_| "HEURES")?;
    let (debut, fin) = (
        (debut_h * 3600.0).round() as i64,
        ((debut_h + heures) * 3600.0).round() as i64,
    );
    let (noms, publies) = lire_coordonnees(&lire_texte(&dossier.join("coordonnees.csv"))?)?;
    let mut nav = NavStore::unbounded();
    nav.gal_prefer_inav = false;
    parse_rinex_nav(&lire_texte(&dossier.join("brdc.nav"))?, &mut nav)
        .map_err(|e| format!("navigation : {e}"))?;
    // Ordre de coordonnees.csv, filtré par BASES (comme fabrique).
    let mut fichiers = Vec::new();
    for nom in &noms {
        if gardees.iter().any(|g| g == nom) {
            fichiers.push(charger(dossier, nom, publies[nom])?);
        }
    }
    if fichiers.len() < 3 {
        return Err("il faut au moins trois bases".into());
    }
    let maitre = if a.len() == 7 {
        Some(
            fichiers
                .iter()
                .position(|f| f.court() == a[6] || f.nom == a[6])
                .ok_or("maîtresse absente")?,
        )
    } else {
        None
    };
    let mut coeur = NetCore::new(
        NetConfig::default(),
        fichiers.iter().map(station_du_coeur).collect(),
    );
    let index: Vec<BTreeMap<i64, usize>> = fichiers
        .iter()
        .map(|f| {
            f.epochs
                .iter()
                .enumerate()
                .filter(|(_, e)| (debut..fin).contains(&sod(e.t)))
                .map(|(i, e)| (e.t.sec, i))
                .collect()
        })
        .collect();
    let mut instants: BTreeSet<i64> = BTreeSet::new();
    for m in &index {
        instants.extend(m.keys().copied());
    }
    let mut sortie = String::new();
    let mut etat = String::new();
    for k in &instants {
        let t = Epoch::new(*k, 0.0);
        let lot: Vec<Option<EpochObs>> = fichiers
            .iter()
            .enumerate()
            .map(|(b, f)| index[b].get(k).map(|i| gps_galileo(&f.epochs[*i])))
            .collect();
        let bases: Vec<Option<&EpochObs>> = lot.iter().map(|e| e.as_ref()).collect();
        let ep = coeur.process(t, &bases, &nav);
        for m in 0..fichiers.len() {
            for base in coeur.corrections_from(m, &ep, false) {
                for c in &base.sats {
                    let _ = writeln!(
                        sortie,
                        "{} {} {} {} {} {} {} {} {} {} {} {} {} {}",
                        k,
                        fichiers[m].court(),
                        fichiers[base.station].court(),
                        base.hops,
                        c.sat,
                        u8::from(c.closed),
                        c.wl,
                        c.n1,
                        bits(c.el_deg),
                        bits(c.iono_m),
                        bits(c.nondisp_m),
                        bits(c.tropo_model_m),
                        bits(c.sigma_iono_m),
                        bits(c.sigma_nondisp_m)
                    );
                }
            }
        }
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
                }
            }
        }
    }
    std::fs::write(&a[4], sortie).map_err(|e| format!("{} : {e}", a[4]))?;
    if a.len() == 7 {
        std::fs::write(&a[5], etat).map_err(|e| format!("{} : {e}", a[5]))?;
    }
    eprintln!(
        "mnet-oracle : {} bases, {} liaisons, {} triangles, {} époques",
        fichiers.len(),
        coeur.links.len(),
        coeur.triangles.len(),
        instants.len()
    );
    Ok(())
}

fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    if let Err(e) = lancer(&a) {
        eprintln!("mnet-oracle : {e}");
        std::process::exit(2);
    }
}
