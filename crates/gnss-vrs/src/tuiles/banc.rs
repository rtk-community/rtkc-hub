//! Commandes hors ligne du mode tuiles, pour le banc `bench/vbs-alternative` (tuiles.py).
//!
//! - `gnss-vrs tuiles fabrique` : la station virtuelle de la tuile d'un rover fixe, placé à
//!   une distance choisie du centre de sa tuile, écrite en RINEX (et en RTCM, au choix) ;
//! - `gnss-vrs tuiles parcours` : un rover qui roule (trajectoire vraie d'un réseau simulé),
//!   ses changements de tuile avec la marge, et les stations virtuelles des tuiles traversées ;
//! - `gnss-vrs tuiles charge` : coût du service pour N rovers, une station virtuelle par rover
//!   (mode VRS) ou une par tuile occupée (mode tuiles).
//!
//! Le cœur réseau tourne sur les fichiers comme dans `gnss-vrs repetition fabrique` : mêmes
//! stations, mêmes réglages, époque par époque.

use std::collections::{BTreeMap, BTreeSet};
use std::fmt::Write as _;
use std::process::ExitCode;
use std::sync::Arc;
use std::time::{Duration, Instant};

use gnss_engine::models::{add, norm, sub, Geodetic, V3};
use gnss_engine::netrtk::{NetConfig, NetCore};
use gnss_engine::obs::{EpochObs, Msm7Encoder};
use gnss_engine::products::{write_rinex_obs, RinexObsHeader};
use gnss_engine::sat::Sys;
use gnss_engine::simnet::NetworkTruth;
use gnss_engine::time::Epoch;

use super::pavage::{Affectation, Pavage, Tuile};
use super::service::{Envoi, Gardes, Hauteur, Reglages, Reseau, ServiceTuiles};
use crate::etat_service::{etat_tuiles, unix_de, Ecrivain, EntreeReseau, Sessions, Suivi};
use crate::geometrie::Plan;
use crate::repetition::fabrique::station_du_coeur;
use crate::repetition::{gps_galileo, Fichier, Jeu, Options};
use crate::{servir, Decision, Demande, Methode};

/// `gnss-vrs tuiles fabrique|parcours|charge --cle valeur…`
pub fn lancer(args: &[String]) -> ExitCode {
    let resultat = match args.first().map(String::as_str) {
        Some("fabrique") => Options::lire(&args[1..]).and_then(|o| fabrique(&o)),
        Some("parcours") => Options::lire(&args[1..]).and_then(|o| parcours(&o)),
        Some("charge") => Options::lire(&args[1..]).and_then(|o| charge(&o)),
        _ => Err("usage : gnss-vrs tuiles fabrique|parcours|charge --cle valeur…".into()),
    };
    match resultat {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("gnss-vrs tuiles : {e}");
            ExitCode::from(1)
        }
    }
}

/// Le réseau d'un dossier, prêt à tourner époque par époque.
struct Banc {
    jeu: Jeu,
    fichiers: Vec<Fichier>,
    core: NetCore,
    index: Vec<BTreeMap<i64, usize>>,
    instants: Vec<i64>,
}

impl Banc {
    /// Toutes les stations du dossier sauf celles de `sauf` (noms complets ou courts).
    fn ouvrir(jeu: Jeu, sauf: &[String]) -> Result<Self, String> {
        let mut fichiers = Vec::new();
        for nom in jeu.stations.iter() {
            if sauf
                .iter()
                .any(|s| s == nom || nom.get(..4) == Some(s.as_str()))
            {
                continue;
            }
            fichiers.push(jeu.charger(nom)?);
        }
        if fichiers.len() < 3 {
            return Err("il faut au moins trois bases".into());
        }
        let core = NetCore::new(
            NetConfig::default(),
            fichiers.iter().map(station_du_coeur).collect(),
        );
        let index: Vec<BTreeMap<i64, usize>> = fichiers
            .iter()
            .map(|f| {
                f.epochs
                    .iter()
                    .enumerate()
                    .map(|(i, e)| (e.t.sec, i))
                    .collect()
            })
            .collect();
        let mut instants: BTreeSet<i64> = BTreeSet::new();
        for m in &index {
            instants.extend(m.keys().copied());
        }
        Ok(Banc {
            jeu,
            fichiers,
            core,
            index,
            instants: instants.into_iter().collect(),
        })
    }

    /// Mesures des bases à l'instant `k` (GPS et Galileo).
    fn lot(&self, k: i64) -> Vec<Option<EpochObs>> {
        self.fichiers
            .iter()
            .enumerate()
            .map(|(b, f)| self.index[b].get(&k).map(|i| gps_galileo(&f.epochs[*i])))
            .collect()
    }

    /// Le plan du pavage d'après `--origine LAT,LON` (degrés), sinon le barycentre des bases.
    fn origine(&self, o: &Options) -> Result<Geodetic, String> {
        if let Some(t) = o.texte("origine") {
            let v: Vec<f64> = t.split(',').filter_map(|x| x.trim().parse().ok()).collect();
            if v.len() != 2 || !v.iter().all(|x| x.is_finite()) {
                return Err(format!("--origine LAT,LON attendu, lu « {t} »"));
            }
            return Ok(Geodetic {
                lat: v[0].to_radians(),
                lon: v[1].to_radians(),
                h: 0.0,
            });
        }
        let n = self.fichiers.len() as f64;
        let mut c = [0.0; 3];
        for f in &self.fichiers {
            c = add(&c, &[f.arp[0] / n, f.arp[1] / n, f.arp[2] / n]);
        }
        Ok(Geodetic::from_ecef(&c))
    }
}

fn reglages(o: &Options) -> Result<Reglages, String> {
    let hauteur = match o.texte("hauteur") {
        None | Some("bases") => Hauteur::Bases,
        Some(v) => Hauteur::Fixe(
            v.parse::<f64>()
                .ok()
                .filter(|h| h.is_finite())
                .ok_or_else(|| format!("--hauteur : « bases » ou un nombre, lu « {v} »"))?,
        ),
    };
    let methode = match o.texte("methode").unwrap_or("lineaire") {
        "lineaire" => Methode::Lineaire,
        "plan" => Methode::MoindresCarres,
        autre => return Err(format!("--methode : lineaire ou plan, lu « {autre} »")),
    };
    Ok(Reglages {
        marge_m: o.nombre("marge-km", 1.0)? * 1e3,
        periode_station_s: o.nombre("periode-station-s", 10.0)?,
        methode,
        hauteur,
        ecart_max_m: match o.texte("ecart-max-m") {
            Some("aucun") => None,
            _ => Some(o.nombre("ecart-max-m", super::service::ECART_MAX_M)?),
        },
        retour_s: o.nombre("retour-s", 600.0)?,
        suivi_perso_m: o.nombre("suivi-perso-km", 5.0)? * 1e3,
    })
}

fn rayon_m(o: &Options) -> Result<f64, String> {
    let r = o.nombre("taille-km", 10.0)? * 1e3;
    if r <= 0.0 {
        return Err("--taille-km doit être positif".into());
    }
    Ok(r)
}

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

fn ecrire_rinex(
    chemin: &str,
    marqueur: &str,
    position: V3,
    epoques: &[EpochObs],
) -> Result<(), String> {
    let entete = RinexObsHeader {
        version: 3.04,
        marker: marqueur.into(),
        receiver_type: "VIRTUELLE VBS TUILES".into(),
        antenna_type: super::service::ANTENNE_NULLE.into(),
        approx_xyz: Some(position),
        interval: Some(1.0),
        obs_types: types_vus(epoques),
        ..Default::default()
    };
    std::fs::write(chemin, write_rinex_obs(&entete, epoques)).map_err(|e| format!("{chemin} : {e}"))
}

/// Point à `distance_m` de `depart` dans la direction `azimut` (radians depuis le nord), sur
/// l'ellipsoïde.
fn deplace(depart: &V3, distance_m: f64, azimut: f64) -> Geodetic {
    let g = Geodetic::from_ecef(depart);
    let brut = add(
        depart,
        &g.from_enu(&[distance_m * azimut.sin(), distance_m * azimut.cos(), 0.0]),
    );
    let mut d = Geodetic::from_ecef(&brut);
    d.h = 0.0;
    d
}

/// `gnss-vrs tuiles fabrique --simule DOSSIER --cible NOM --taille-km R --decalage-km D
///  [--azimut-deg AZ] [--marge-km M] [--hauteur bases|H] --sortie F.obs [--rtcm F.rtcm]`
///
/// La cible est le rover (fixe). Le pavage est posé pour que le centre de la tuile du rover
/// soit à `D` km de lui dans l'azimut `AZ` (vu du rover) : prendre un azimut multiple de 60°
/// (un sommet) pour aller jusqu'au rayon. Écrit la station virtuelle de cette tuile, telle que
/// le service la sert ; une époque refusée (repli du rover sur la base la plus proche) n'est pas
/// écrite et est comptée.
fn fabrique(o: &Options) -> Result<(), String> {
    let jeu = Jeu::ouvrir(o)?;
    let complet = jeu.nom_complet(o.requis("cible")?)?;
    let cible = jeu.charger(complet)?;
    let mut banc = Banc::ouvrir(jeu, &[complet.to_string()])?;
    let rayon = rayon_m(o)?;
    let d = o.nombre("decalage-km", 0.0)? * 1e3;
    let az = o.nombre("azimut-deg", 0.0)?.to_radians();
    let pavage = Pavage::nouveau(deplace(&cible.arp, d, az), rayon).ok_or("pavage illisible")?;
    let tuile = pavage.tuile(&cible.arp);
    if tuile != Tuile::new(0, 0) {
        return Err(format!(
            "à {:.1} km dans cet azimut, le rover sort de la tuile (rayon {:.1} km) : prenez un \
             azimut multiple de 60° ou un décalage plus petit",
            d / 1e3,
            rayon / 1e3
        ));
    }
    let mut service =
        ServiceTuiles::nouveau(pavage, reglages(o)?, &banc.core).ok_or("réseau vide")?;
    service.position(1, cible.arp);
    let centre = service.flux(tuile).ok_or("tuile non ouverte")?.centre;
    let mut virtuelles = Vec::new();
    let mut personnelles = Vec::new();
    let mut position_perso: Option<V3> = None;
    let mut etats = String::from("gps_s,etat,regle,ecart_mm\n");
    let mut rtcm = Vec::new();
    let mut refus: BTreeMap<&'static str, u64> = BTreeMap::new();
    let mut calcul = Duration::ZERO;
    let mut indicateur = String::from(
        "gps_s,pente_iono_ppm,pente_nondisp_ppm,ecart_prevu_mm,n,ecart_2e_mm,ecart_3e_mm,ecart_med_mm\n",
    );
    let d_rover = norm(&sub(&cible.arp, &centre));
    let instants = banc.instants.clone();
    for k in &instants {
        let lot = banc.lot(*k);
        let bases: Vec<Option<&EpochObs>> = lot.iter().map(|e| e.as_ref()).collect();
        let t = Epoch::new(*k, 0.0);
        let depart = Instant::now();
        let ep = banc.core.process(t, &bases, &banc.jeu.nav);
        let r = Reseau {
            core: &banc.core,
            epoch: &ep,
            nav: &banc.jeu.nav,
            bases: &bases,
            t,
        };
        let envois = service.epoque(&r, &Gardes::default());
        calcul += depart.elapsed();
        if o.texte("indicateur").is_some() {
            // Pire des deux triangles : celui du centre et celui du rover.
            let a = service.pentes_au(&r, &centre).unwrap_or_default();
            let b = service.pentes_au(&r, &cible.arp).unwrap_or_default();
            let pire = a.pire(&b);
            let triees = pire.triees();
            let rang = |k: usize| triees.get(k).copied().unwrap_or(0.0) * d_rover * 1e3;
            let mediane = rang(triees.len() / 2);
            let _ = writeln!(
                indicateur,
                "{k},{:.3},{:.3},{:.1},{},{:.1},{:.1},{:.1}",
                pire.iono * 1e6,
                pire.nondisp * 1e6,
                pire.ecart_m(d_rover) * 1e3,
                pire.n,
                rang(1),
                rang(2),
                mediane
            );
        }
        match envois.get(&1) {
            Some(Envoi::Tuile { entete, octets, .. }) => {
                if let Some(e) = entete {
                    rtcm.extend_from_slice(e);
                }
                rtcm.extend_from_slice(octets);
                if let Some(v) = service.flux(tuile).and_then(|f| f.derniere.clone()) {
                    virtuelles.push(v);
                }
            }
            Some(Envoi::Personnelle {
                entete,
                octets,
                ecart_m,
                ..
            }) => {
                if let Some(e) = entete {
                    rtcm.extend_from_slice(e);
                }
                rtcm.extend_from_slice(octets);
                if let Some(p) = service.abonne(1).and_then(|a| a.personnelle.as_ref()) {
                    position_perso = Some(p.position);
                    if let Some(v) = p.derniere.clone() {
                        personnelles.push(v);
                    }
                }
                let _ = writeln!(etats, "{k},perso,,{:.1}", ecart_m * 1e3);
                continue;
            }
            Some(Envoi::Repli { refus: r, .. }) => {
                *refus.entry(r.regle()).or_insert(0) += 1;
                let _ = writeln!(etats, "{k},repli,{},", r.regle());
                continue;
            }
            None => *refus.entry("ABSENT").or_insert(0) += 1,
        }
        let _ = writeln!(etats, "{k},tuile,,");
    }
    ecrire_rinex(o.requis("sortie")?, "VBS", centre, &virtuelles)?;
    if let (Some(chemin), Some(p)) = (o.texte("sortie-perso"), position_perso) {
        ecrire_rinex(chemin, "VRS", p, &personnelles)?;
        println!("personnelle : {:.4},{:.4},{:.4}", p[0], p[1], p[2]);
    }
    if let Some(chemin) = o.texte("etats") {
        std::fs::write(chemin, &etats).map_err(|e| format!("{chemin} : {e}"))?;
    }
    if let Some(chemin) = o.texte("rtcm") {
        std::fs::write(chemin, &rtcm).map_err(|e| format!("{chemin} : {e}"))?;
    }
    if let Some(chemin) = o.texte("indicateur") {
        std::fs::write(chemin, &indicateur).map_err(|e| format!("{chemin} : {e}"))?;
    }
    let n = instants.len().max(1);
    let g = Geodetic::from_ecef(&centre);
    println!(
        "tuiles fabrique : tuile {} (identifiant {}), rayon {:.1} km, rover à {:.0} m du centre",
        tuile.nom(),
        tuile.identifiant(),
        rayon / 1e3,
        norm(&sub(&cible.arp, &centre))
    );
    println!(
        "centre : {:.4},{:.4},{:.4}",
        centre[0], centre[1], centre[2]
    );
    println!(
        "centre géodésique : {:.8} {:.8} {:.3}",
        g.lat.to_degrees(),
        g.lon.to_degrees(),
        g.h
    );
    println!(
        "tuiles fabrique : {} époques, {} servies ({:.1} %), calcul {:.2} ms par époque",
        instants.len(),
        virtuelles.len(),
        100.0 * virtuelles.len() as f64 / n as f64,
        calcul.as_secs_f64() * 1e3 / n as f64
    );
    for (regle, c) in &refus {
        println!("tuiles fabrique : {c} époques en repli, règle {regle}");
    }
    println!(
        "tuiles fabrique : {} époques en station personnelle",
        personnelles.len()
    );
    Ok(())
}

/// Trajectoire vraie d'un rover simulé : position du repère par seconde GPS.
fn trajectoire(o: &Options, nom: &str) -> Result<BTreeMap<i64, V3>, String> {
    let dossier = std::path::Path::new(o.requis("simule")?);
    let octets = std::fs::read(dossier.join("truth.json"))
        .map_err(|e| format!("{} : {e}", dossier.join("truth.json").display()))?;
    let verite = NetworkTruth::from_json(&octets).map_err(|e| format!("truth.json : {e}"))?;
    let r = verite
        .receiver(nom)
        .ok_or_else(|| format!("{nom} : absent de truth.json"))?;
    let debut = Epoch::from_gps(verite.start_gps_week, verite.start_gps_tow);
    Ok(r.epochs
        .iter()
        .map(|e| ((debut + e.t_s).sec, e.ecef))
        .collect())
}

/// `gnss-vrs tuiles parcours --simule DOSSIER --rover NOM --taille-km R [--marge-km M]
///  [--origine LAT,LON] [--pas-gga S] --sortie DOSSIER_SORTIE`
///
/// Le rover envoie sa position vraie toutes les `S` secondes (GGA). Écrit dans le dossier de
/// sortie : `<tuile>.obs` (la station virtuelle de chaque tuile traversée, sur toute la durée),
/// `tuiles.csv` (tuile, identifiant, centre ECEF, époques servies) et `etats.csv`, une ligne
/// par seconde : tuile du rover, servi ou repli (règle, base), et la base la plus proche avec
/// la même marge (voie A).
fn parcours(o: &Options) -> Result<(), String> {
    if o.texte("vrs-suivi-km").is_some() {
        return parcours_vrs(o);
    }
    let nom = o.requis("rover")?;
    let traj = trajectoire(o, nom)?;
    let mut banc = Banc::ouvrir(Jeu::ouvrir(o)?, &[nom.to_string()])?;
    let pavage = Pavage::nouveau(banc.origine(o)?, rayon_m(o)?).ok_or("pavage illisible")?;
    let regl = reglages(o)?;
    let pas = o.nombre("pas-gga", 1.0)?.max(1.0) as i64;
    let sortie = std::path::PathBuf::from(o.requis("sortie")?);
    std::fs::create_dir_all(&sortie).map_err(|e| format!("{} : {e}", sortie.display()))?;

    // Tuiles traversées : la même règle que le service, sur la trajectoire.
    let mut aff = Affectation::default();
    let mut traversees = BTreeSet::new();
    for (k, p) in &traj {
        if k % pas == 0 {
            let (e, n) = pavage.plan(p);
            aff.suivre(&pavage, e, n, regl.marge_m);
            if let Some(t) = aff.tuile {
                traversees.insert(t);
            }
        }
    }
    let mut service = ServiceTuiles::nouveau(pavage, regl, &banc.core).ok_or("réseau vide")?;
    for t in &traversees {
        service.epingler(*t);
    }
    let noms: Vec<String> = banc
        .fichiers
        .iter()
        .map(|f| f.court().to_string())
        .collect();
    let reperes: Vec<V3> = banc.fichiers.iter().map(|f| f.arp).collect();
    let mut proche: Option<usize> = None;
    let mut par_tuile: BTreeMap<Tuile, Vec<EpochObs>> = BTreeMap::new();
    let mut persos: Vec<(V3, Vec<EpochObs>)> = Vec::new();
    let mut etats =
        String::from("gps_s,tuile,identifiant,etat,regle,base,proche,distance_centre_m\n");
    let mut derniere_pos = None;
    let instants = banc.instants.clone();
    for k in &instants {
        let lot = banc.lot(*k);
        let bases: Vec<Option<&EpochObs>> = lot.iter().map(|e| e.as_ref()).collect();
        let t = Epoch::new(*k, 0.0);
        let ep = banc.core.process(t, &bases, &banc.jeu.nav);
        if let Some(p) = traj.get(k) {
            derniere_pos = Some(*p);
            if k % pas == 0 {
                service.position(1, *p);
            }
            // Base la plus proche, avec la même marge que les tuiles.
            let d = |i: usize| norm(&sub(&reperes[i], p));
            let meilleure = (0..reperes.len()).min_by(|a, b| d(*a).total_cmp(&d(*b)));
            proche = match (proche, meilleure) {
                (Some(c), Some(m)) if d(c) <= d(m) + regl.marge_m => Some(c),
                (_, m) => m,
            };
        }
        let r = Reseau {
            core: &banc.core,
            epoch: &ep,
            nav: &banc.jeu.nav,
            bases: &bases,
            t,
        };
        let envois = service.epoque(&r, &Gardes::default());
        for f in service.tuiles() {
            if let Some(v) = &f.derniere {
                par_tuile.entry(f.tuile).or_default().push(v.clone());
            }
        }
        let Some(p) = derniere_pos else {
            continue;
        };
        let nom_proche = proche.map(|i| noms[i].as_str()).unwrap_or("-");
        if let Some(Envoi::Personnelle { .. }) = envois.get(&1) {
            if let Some(perso) = service.abonne(1).and_then(|a| a.personnelle.as_ref()) {
                // Une position de station personnelle = une référence (`P1`, `P2`…).
                let rang = match persos
                    .iter()
                    .position(|(q, _)| norm(&sub(q, &perso.position)) < 1e-3)
                {
                    Some(i) => i,
                    None => {
                        persos.push((perso.position, Vec::new()));
                        persos.len() - 1
                    }
                };
                if let Some(v) = perso.derniere.clone() {
                    persos[rang].1.push(v);
                }
                let _ = writeln!(
                    etats,
                    "{k},P{},0,tuile,,,{nom_proche},{:.0}",
                    rang + 1,
                    norm(&sub(&perso.position, &p))
                );
            }
            continue;
        }
        match envois.get(&1) {
            Some(Envoi::Tuile {
                tuile, station_id, ..
            }) => {
                let _ = writeln!(
                    etats,
                    "{k},{},{station_id},tuile,,,{nom_proche},{:.0}",
                    tuile.nom(),
                    pavage.distance_centre_m(*tuile, &p)
                );
            }
            Some(Envoi::Repli { base, refus }) => {
                let tuile = service.abonne(1).and_then(|a| a.affectation.tuile);
                let _ = writeln!(
                    etats,
                    "{k},{},{},repli,{},{},{nom_proche},{:.0}",
                    tuile.map(|t| t.nom()).unwrap_or_default(),
                    tuile.map(|t| t.identifiant()).unwrap_or(0),
                    refus.regle(),
                    base.map(|i| noms[i].as_str()).unwrap_or("-"),
                    tuile
                        .map(|t| pavage.distance_centre_m(t, &p))
                        .unwrap_or(f64::NAN)
                );
            }
            _ => {}
        }
    }
    let mut liste = String::from("tuile,identifiant,x,y,z,servies\n");
    for (i, (q, epoques)) in persos.iter().enumerate() {
        let nom_p = format!("P{}", i + 1);
        ecrire_rinex(
            &sortie.join(format!("{nom_p}.obs")).to_string_lossy(),
            &nom_p,
            *q,
            epoques,
        )?;
        let _ = writeln!(
            liste,
            "{nom_p},0,{:.4},{:.4},{:.4},{}",
            q[0],
            q[1],
            q[2],
            epoques.len()
        );
    }
    for f in service.tuiles() {
        let fichier = sortie.join(format!("{}.obs", f.tuile.nom()));
        let vide = Vec::new();
        let epoques = par_tuile.get(&f.tuile).unwrap_or(&vide);
        ecrire_rinex(
            &fichier.to_string_lossy(),
            &f.tuile.nom(),
            f.centre,
            epoques,
        )?;
        let _ = writeln!(
            liste,
            "{},{},{:.4},{:.4},{:.4},{}",
            f.tuile.nom(),
            f.station_id,
            f.centre[0],
            f.centre[1],
            f.centre[2],
            epoques.len()
        );
    }
    let mut bases = String::from("base,x,y,z\n");
    for (n, p) in noms.iter().zip(&reperes) {
        let _ = writeln!(bases, "{n},{:.4},{:.4},{:.4}", p[0], p[1], p[2]);
    }
    for (fichier, texte) in [
        ("tuiles.csv", &liste),
        ("etats.csv", &etats),
        ("bases.csv", &bases),
    ] {
        let chemin = sortie.join(fichier);
        std::fs::write(&chemin, texte).map_err(|e| format!("{} : {e}", chemin.display()))?;
    }
    let changements = service
        .abonne(1)
        .map(|a| a.affectation.changements)
        .unwrap_or(0);
    println!(
        "tuiles parcours : {} tuiles traversées, {} changements, rayon {:.1} km, marge {:.1} km",
        traversees.len(),
        changements,
        pavage.rayon_m() / 1e3,
        regl.marge_m / 1e3
    );
    Ok(())
}

/// `gnss-vrs tuiles parcours --vrs-suivi-km D --simule DOSSIER --rover NOM --sortie DOSSIER`
///
/// Voie E pour un rover qui roule : le mode VRS place la station virtuelle à la position du
/// rover (première GGA), et la replace à sa position courante quand il s'en est éloigné de plus
/// de `D` km (le rover repart alors, comme à un changement de tuile). Mêmes fichiers de sortie
/// que le mode tuiles ; une « tuile » y est une position de la station virtuelle (`V1`, `V2`…).
fn parcours_vrs(o: &Options) -> Result<(), String> {
    let nom = o.requis("rover")?;
    let traj = trajectoire(o, nom)?;
    let mut banc = Banc::ouvrir(Jeu::ouvrir(o)?, &[nom.to_string()])?;
    let suivi_m = o.nombre("vrs-suivi-km", 5.0)? * 1e3;
    let sortie = std::path::PathBuf::from(o.requis("sortie")?);
    std::fs::create_dir_all(&sortie).map_err(|e| format!("{} : {e}", sortie.display()))?;
    let marqueurs: Vec<V3> = banc.fichiers.iter().map(|f| f.arp).collect();
    let plan = Plan::du_reseau(&marqueurs).ok_or("réseau vide")?;
    let coords: Vec<(f64, f64)> = marqueurs.iter().map(|m| plan.projeter(m)).collect();
    let noms: Vec<String> = banc
        .fichiers
        .iter()
        .map(|f| f.court().to_string())
        .collect();
    // (nom, point, encodeur, époques)
    let mut poses: Vec<(String, V3, Msm7Encoder, Vec<EpochObs>)> = Vec::new();
    let mut etats =
        String::from("gps_s,tuile,identifiant,etat,regle,base,proche,distance_centre_m\n");
    let instants = banc.instants.clone();
    for k in &instants {
        let lot = banc.lot(*k);
        let bases: Vec<Option<&EpochObs>> = lot.iter().map(|e| e.as_ref()).collect();
        let t = Epoch::new(*k, 0.0);
        let ep = banc.core.process(t, &bases, &banc.jeu.nav);
        let Some(p) = traj.get(k) else {
            continue;
        };
        let loin = poses
            .last()
            .is_none_or(|(_, q, _, _)| norm(&sub(p, q)) > suivi_m);
        if loin {
            poses.push((
                format!("V{}", poses.len() + 1),
                *p,
                Msm7Encoder::new(),
                Vec::new(),
            ));
        }
        let Some((nom_v, q, encodeur, epoques)) = poses.last_mut() else {
            continue;
        };
        let (est, nord) = plan.projeter(q);
        let demande = Demande {
            nav: &banc.jeu.nav,
            coords: &coords,
            est_m: est,
            nord_m: nord,
            position: *q,
            bases: &bases,
            station_id: 1,
            hauteur_antenne_m: None,
            methode: Methode::Lineaire,
        };
        let d = norm(&sub(p, q));
        let proche = (0..marqueurs.len())
            .min_by(|a, b| norm(&sub(&marqueurs[*a], p)).total_cmp(&norm(&sub(&marqueurs[*b], p))))
            .map(|i| noms[i].as_str())
            .unwrap_or("-");
        match servir(&banc.core, &ep, &demande, encodeur) {
            Some(Decision::Sert(faite)) => {
                epoques.push(faite.epoch);
                let _ = writeln!(etats, "{k},{nom_v},1,tuile,,,{proche},{d:.0}");
            }
            Some(Decision::Refuse { motif, .. }) => {
                let _ = writeln!(
                    etats,
                    "{k},{nom_v},1,repli,{motif:?},{proche},{proche},{d:.0}"
                );
            }
            None => {}
        }
    }
    let mut liste = String::from("tuile,identifiant,x,y,z,servies\n");
    for (nom_v, q, _, epoques) in &poses {
        let fichier = sortie.join(format!("{nom_v}.obs"));
        ecrire_rinex(&fichier.to_string_lossy(), nom_v, *q, epoques)?;
        let _ = writeln!(
            liste,
            "{nom_v},1,{:.4},{:.4},{:.4},{}",
            q[0],
            q[1],
            q[2],
            epoques.len()
        );
    }
    let mut lb = String::from("base,x,y,z\n");
    for (n, p) in noms.iter().zip(&marqueurs) {
        let _ = writeln!(lb, "{n},{:.4},{:.4},{:.4}", p[0], p[1], p[2]);
    }
    for (fichier, texte) in [
        ("tuiles.csv", &liste),
        ("etats.csv", &etats),
        ("bases.csv", &lb),
    ] {
        let chemin = sortie.join(fichier);
        std::fs::write(&chemin, texte).map_err(|e| format!("{} : {e}", chemin.display()))?;
    }
    println!(
        "tuiles parcours (vrs) : {} positions de la station virtuelle, replacée au-delà de {:.1} km",
        poses.len(),
        suivi_m / 1e3
    );
    Ok(())
}

/// Générateur pseudo-aléatoire reproductible (LCG 64 bits), sans dépendance.
struct Tirage(u64);

impl Tirage {
    fn uniforme(&mut self) -> f64 {
        self.0 = self
            .0
            .wrapping_mul(6_364_136_223_846_793_005)
            .wrapping_add(1_442_695_040_888_963_407);
        (self.0 >> 11) as f64 / (1u64 << 53) as f64
    }
}

/// Mémoire résidente maximale du processus (Mo), d'après `/proc/self/status`.
fn memoire_max_mo() -> Option<f64> {
    let s = std::fs::read_to_string("/proc/self/status").ok()?;
    let ligne = s.lines().find(|l| l.starts_with("VmHWM:"))?;
    let ko: f64 = ligne.split_whitespace().nth(1)?.parse().ok()?;
    Some(ko / 1024.0)
}

/// `gnss-vrs tuiles charge --simule DOSSIER --rovers N --mode vrs|tuiles [--taille-km R]
///  [--chauffe-s S] [--epoques K] [--graine G] [--sans ROVER,…]
///  [--etat-service FICHIER [--etat-cadence-s S]]`
///
/// N rovers fixes, tirés au hasard dans le maillage. Le cœur tourne `S` secondes sans rover
/// (le réseau fixe ses entiers), puis `K` époques sont mesurées : temps du cœur (le même dans
/// les deux modes), temps de fabrication (une station virtuelle par rover, ou une par tuile
/// occupée), octets remis aux rovers, et mémoire maximale du processus.
///
/// `--etat-service` (mode tuiles) : l'état du moteur (contrat 22) pendant les époques mesurées,
/// à la cadence, puis à la dernière ; écrit hors du temps mesuré.
fn charge(o: &Options) -> Result<(), String> {
    let mut banc = Banc::ouvrir(Jeu::ouvrir(o)?, &o.liste("sans"))?;
    let n_rovers = o.nombre("rovers", 10.0)?.max(1.0) as usize;
    let mode = o.texte("mode").unwrap_or("tuiles");
    if mode != "tuiles" && mode != "vrs" {
        return Err(format!("--mode : tuiles ou vrs, lu « {mode} »"));
    }
    let chauffe = o.nombre("chauffe-s", 900.0)?.max(0.0) as usize;
    let k_mesure = o.nombre("epoques", 300.0)?.max(1.0) as usize;
    let mut etat = Ecrivain::lire(o.texte("etat-service"), o.texte("etat-cadence-s"))?;
    if etat.is_some() && mode != "tuiles" {
        return Err("--etat-service : avec --mode tuiles seulement".into());
    }
    let (mut suivi, mut sessions) = (Suivi::nouveau(), Sessions::default());
    let regl = reglages(o)?;
    let pavage = Pavage::nouveau(banc.origine(o)?, rayon_m(o)?).ok_or("pavage illisible")?;
    let marqueurs: Vec<V3> = banc.fichiers.iter().map(|f| f.arp).collect();
    let plan = Plan::du_reseau(&marqueurs).ok_or("réseau vide")?;
    let coords: Vec<(f64, f64)> = marqueurs.iter().map(|m| plan.projeter(m)).collect();
    let mut service = ServiceTuiles::nouveau(pavage, regl, &banc.core).ok_or("réseau vide")?;

    // Rovers tirés dans la boîte des bases, gardés s'ils sont dans le maillage.
    let (mut emin, mut emax, mut nmin, mut nmax) = (f64::MAX, f64::MIN, f64::MAX, f64::MIN);
    for (e, n) in &coords {
        emin = emin.min(*e);
        emax = emax.max(*e);
        nmin = nmin.min(*n);
        nmax = nmax.max(*n);
    }
    let mut tirage = Tirage(o.nombre("graine", 1.0)? as u64 ^ 0x0005_DEEC_E66D);
    let centre = Geodetic::from_ecef(&{
        let n = marqueurs.len() as f64;
        marqueurs
            .iter()
            .fold([0.0; 3], |a, m| add(&a, &[m[0] / n, m[1] / n, m[2] / n]))
    });
    let h_moy = marqueurs
        .iter()
        .map(|m| Geodetic::from_ecef(m).h)
        .sum::<f64>()
        / marqueurs.len() as f64;
    let mut rovers: Vec<(V3, (f64, f64))> = Vec::new();
    let mut essais = 0;
    while rovers.len() < n_rovers && essais < 1_000_000 {
        essais += 1;
        let e = emin + (emax - emin) * tirage.uniforme();
        let n = nmin + (nmax - nmin) * tirage.uniforme();
        // Point du plan du réseau → ECEF (plan tangent au barycentre), à la hauteur moyenne.
        let mut g = Geodetic::from_ecef(&plan_vers_ecef(&plan, &centre, e, n));
        g.h = h_moy;
        let p = g.to_ecef();
        let id = rovers.len() as u64 + 1;
        service.position(id, p);
        if service.abonne(id).and_then(|a| a.triangle).is_some() {
            rovers.push((p, plan.projeter(&p)));
        } else {
            service.retirer(id);
        }
    }
    let ids: Vec<u64> = (1..=rovers.len() as u64).collect();
    if mode == "vrs" {
        for id in &ids {
            service.retirer(*id);
        }
    }
    let tuiles_occupees = service.tuiles().count();
    let mut encodeurs: Vec<Msm7Encoder> = (0..rovers.len()).map(|_| Msm7Encoder::new()).collect();
    let mut t_coeur = Duration::ZERO;
    let mut t_fab = Duration::ZERO;
    let mut octets = 0usize;
    let mut syntheses = 0u64;
    let mut personnelles = 0u64;
    let mut servis = 0u64;
    let mut mesurees = 0usize;
    let mut derniers_envois = None;
    let instants = banc.instants.clone();
    for (i, k) in instants.iter().enumerate() {
        if mesurees >= k_mesure {
            break;
        }
        let lot = banc.lot(*k);
        let bases: Vec<Option<&EpochObs>> = lot.iter().map(|e| e.as_ref()).collect();
        let t = Epoch::new(*k, 0.0);
        let d0 = Instant::now();
        let ep = banc.core.process(t, &bases, &banc.jeu.nav);
        let d_coeur = d0.elapsed();
        if i < chauffe {
            continue;
        }
        t_coeur += d_coeur;
        let d1 = Instant::now();
        let mut remis: Vec<Arc<[u8]>> = Vec::with_capacity(rovers.len());
        if mode == "vrs" {
            for (j, (p, (e, n))) in rovers.iter().enumerate() {
                let demande = Demande {
                    nav: &banc.jeu.nav,
                    coords: &coords,
                    est_m: *e,
                    nord_m: *n,
                    position: *p,
                    bases: &bases,
                    station_id: 1,
                    hauteur_antenne_m: None,
                    methode: regl.methode,
                };
                if let Some(Decision::Sert(faite)) =
                    servir(&banc.core, &ep, &demande, &mut encodeurs[j])
                {
                    syntheses += 1;
                    servis += 1;
                    remis.push(faite.rtcm.into());
                }
            }
        } else {
            let avant = service.syntheses;
            let avant_p = service.personnelles;
            let r = Reseau {
                core: &banc.core,
                epoch: &ep,
                nav: &banc.jeu.nav,
                bases: &bases,
                t,
            };
            let envois = service.epoque(&r, &Gardes::default());
            for envoi in envois.values() {
                match envoi {
                    Envoi::Tuile { octets, .. } | Envoi::Personnelle { octets, .. } => {
                        servis += 1;
                        remis.push(Arc::clone(octets));
                    }
                    Envoi::Repli { .. } => {}
                }
            }
            syntheses += service.syntheses - avant;
            personnelles += service.personnelles - avant_p;
            derniers_envois = Some(envois);
        }
        octets += remis.iter().map(|r| r.len()).sum::<usize>();
        t_fab += d1.elapsed();
        mesurees += 1;
        if let (Some(ecrivain), Some(envois)) = (etat.as_mut(), derniers_envois.as_ref()) {
            if !ecrivain.du("") && mesurees < k_mesure {
                let muettes: Vec<bool> = bases.iter().map(Option::is_none).collect();
                suivi.observer(&EntreeReseau {
                    core: &banc.core,
                    epoch: Some(&ep),
                    surveillance: None,
                    muettes: &muettes,
                    t: unix_de(t),
                });
            } else {
                let r = Reseau {
                    core: &banc.core,
                    epoch: &ep,
                    nav: &banc.jeu.nav,
                    bases: &bases,
                    t,
                };
                let mut e = etat_tuiles(&mut suivi, &mut sessions, &service, &r, envois, None);
                e.cadence_s = i
                    .checked_sub(1)
                    .and_then(|j| instants.get(j))
                    .map(|avant| (k - avant).max(1) as u64);
                ecrivain.ecrire(e, "");
            }
        }
    }
    let m = mesurees.max(1) as f64;
    println!(
        "charge : mode {mode}, {} rovers, rayon {:.1} km, {} tuiles occupées, {} bases, {} époques mesurées",
        rovers.len(),
        pavage.rayon_m() / 1e3,
        if mode == "tuiles" { tuiles_occupees } else { 0 },
        banc.fichiers.len(),
        mesurees
    );
    println!(
        "charge : cœur {:.3} ms par époque ; fabrication {:.3} ms par époque ; {:.1} synthèses par époque ; {:.1} rovers servis par époque ; {:.0} octets remis par époque",
        t_coeur.as_secs_f64() * 1e3 / m,
        t_fab.as_secs_f64() * 1e3 / m,
        syntheses as f64 / m,
        servis as f64 / m,
        octets as f64 / m
    );
    println!(
        "charge : {:.1} personnelles par époque",
        personnelles as f64 / m
    );
    if let Some(mo) = memoire_max_mo() {
        println!("charge : mémoire maximale {mo:.1} Mo");
    }
    Ok(())
}

/// Point du plan du réseau (est, nord) → ECEF, sur le plan tangent au barycentre.
fn plan_vers_ecef(plan: &Plan, centre: &Geodetic, est: f64, nord: f64) -> V3 {
    // Le plan du réseau est tangent au barycentre ECEF : on part du barycentre projeté.
    let c = centre.to_ecef();
    let (ce, cn) = plan.projeter(&c);
    add(&c, &centre.from_enu(&[est - ce, nord - cn, 0.0]))
}
