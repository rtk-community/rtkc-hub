//! Essais de l'état du moteur (contrat 22) : forme du fichier comparée à l'exemple du contrat,
//! valeurs fermées, remplacement atomique sous un lecteur concurrent, taille bornée, aucune
//! donnée personnelle.

use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use gnss_engine::bases::{ReglagesBases, Variation};
use gnss_engine::models::{Geodetic, V3};
use gnss_engine::time::Epoch;
use serde_json::Value;

use super::*;
use crate::service::{etat_de_la_memoire, reseau_triangle};
use crate::tuiles::{Gardes, Pavage, Reglages, Reseau, ServiceTuiles, Tuile};

/// L'exemple versionné du contrat.
pub(crate) fn exemple_du_contrat() -> Value {
    let chemin = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../../docs/contrat-api/exemples/etat-moteur-reseau.json");
    let texte = std::fs::read_to_string(&chemin).expect("exemple du contrat");
    serde_json::from_str(&texte).expect("exemple lisible")
}

/// Champs que le contrat permet à `null` (§ 2, « Valeurs nulles »), par leur nom ou par
/// `parent.nom` (voir [`NULLS_PERMIS_SOUS`]).
const NULLS_PERMIS: [&str; 17] = [
    "epoque",
    "cadence_s",
    "tuile_km",
    "pente_max_cm",
    "refus_avant_renvoi_s",
    "raison",
    "position_proposee",
    "ecart_max_cycles",
    "ecart_cm",
    "pente_cm",
    "tuile",
    "fixe_annonce",
    "cpu_ms_par_s",
    "memoire_mio",
    "raison_code",
    "taille_km",
    "taille_deg",
];

/// Champs à `null` permis sous un parent seulement (`lat` d'un témoin, pas d'une base).
const NULLS_PERMIS_SOUS: [&str; 3] = ["temoins.lat", "temoins.lon", "reglages.tuiles"];

/// Champs ajoutés depuis la première version du schéma, toujours `rtkc.reseau.etat/1`
/// (`parent.nom`) : un lecteur de la première version les ignore.
const CHAMPS_AJOUTES: [&str; 9] = [
    "reglages.tuiles",
    "bases.raison_code",
    "position_proposee.repere",
    "position_proposee.point",
    "position_proposee.ecart_plan_cm",
    "position_proposee.ecart_h_cm",
    "temoins.lat",
    "temoins.lon",
    "tuiles.sommets",
];

/// Forme d'un champ que l'exemple laisse à `null` partout.
fn forme_si_nul(champ: &str) -> Option<Value> {
    match champ {
        "position_proposee" => Some(serde_json::json!({
            "lat": 0.0, "lon": 0.0, "h": 0.0, "ecart_cm": 0.0,
            "repere": "declare", "point": "arp", "ecart_plan_cm": 0.0, "ecart_h_cm": 0.0
        })),
        "ecart_max_cycles" | "ecart_cm" | "pente_cm" | "taille_km" | "taille_deg" => {
            Some(serde_json::json!(0.0))
        }
        "raison_code" => Some(serde_json::json!("muette")),
        "fixe_annonce" => Some(serde_json::json!(true)),
        _ => None,
    }
}

/// Les éléments d'une liste de l'exemple fondus en un seul modèle : pour chaque clé, la première
/// valeur non nulle.
fn modele_de_liste(v: &[Value]) -> Option<Value> {
    let premier = v.first()?;
    let Value::Object(_) = premier else {
        return Some(premier.clone());
    };
    let mut m = serde_json::Map::new();
    for e in v {
        if let Value::Object(o) = e {
            for (k, x) in o {
                let entree = m.entry(k.clone()).or_insert(Value::Null);
                if entree.is_null() {
                    *entree = x.clone();
                }
            }
        }
    }
    Some(Value::Object(m))
}

/// `vu` a la forme de `modele` : mêmes clés, mêmes types ; `null` seulement où le contrat le
/// permet.
pub(crate) fn meme_forme(modele: &Value, vu: &Value, chemin: &str) -> Result<(), String> {
    let champ = chemin.rsplit('.').next().unwrap_or(chemin);
    let champ = champ.split('[').next().unwrap_or(champ);
    let parent = chemin.rsplit('.').nth(1).unwrap_or("");
    let parent = parent.split('[').next().unwrap_or(parent);
    let sous = format!("{parent}.{champ}");
    if vu.is_null() {
        return if modele.is_null()
            || NULLS_PERMIS.contains(&champ)
            || NULLS_PERMIS_SOUS.contains(&sous.as_str())
        {
            Ok(())
        } else {
            Err(format!("{chemin} : null non permis"))
        };
    }
    let modele = if modele.is_null() {
        match forme_si_nul(champ) {
            Some(f) => f,
            None => return Err(format!("{chemin} : forme inconnue")),
        }
    } else {
        modele.clone()
    };
    match (&modele, vu) {
        (Value::Object(m), Value::Object(o)) => {
            let km: Vec<&String> = m.keys().collect();
            let ko: Vec<&String> = o.keys().collect();
            if km != ko {
                return Err(format!("{chemin} : clés {ko:?}, attendu {km:?}"));
            }
            for (k, x) in o {
                meme_forme(&m[k], x, &format!("{chemin}.{k}"))?;
            }
            Ok(())
        }
        (Value::Array(m), Value::Array(o)) => {
            let Some(mod_elt) = modele_de_liste(m) else {
                return Ok(());
            };
            for (i, x) in o.iter().enumerate() {
                meme_forme(&mod_elt, x, &format!("{chemin}[{i}]"))?;
            }
            Ok(())
        }
        (Value::Number(_), Value::Number(_))
        | (Value::String(_), Value::String(_))
        | (Value::Bool(_), Value::Bool(_)) => Ok(()),
        _ => Err(format!("{chemin} : {vu} n'a pas le type de {modele}")),
    }
}

/// Le fichier est conforme : forme de l'exemple, valeurs fermées (relu dans les types).
pub(crate) fn conforme(octets: &[u8]) -> EtatReseau {
    let vu: Value = serde_json::from_slice(octets).expect("JSON valide");
    if let Err(e) = meme_forme(&exemple_du_contrat(), &vu, "$") {
        panic!("forme : {e}\n{}", String::from_utf8_lossy(octets));
    }
    let etat: EtatReseau = serde_json::from_slice(octets).expect("valeurs fermées");
    assert_eq!(etat.schema, SCHEMA);
    for r in &etat.rovers {
        assert!(session_valide(&r.session), "{}", r.session);
    }
    etat
}

fn session_valide(s: &str) -> bool {
    s.len() == 10
        && s.starts_with("r-")
        && s[2..]
            .bytes()
            .all(|c| c.is_ascii_hexdigit() && !c.is_ascii_uppercase())
}

/// Aucune adresse IPv4 (quatre nombres séparés par des points) ni IPv6 de boucle dans le texte.
pub(crate) fn sans_adresse_ip(texte: &str) -> bool {
    if texte.contains("::1") || texte.contains("127.0.0.1") || texte.contains("localhost") {
        return false;
    }
    let mots = texte.split(|c: char| !(c.is_ascii_digit() || c == '.'));
    !mots.into_iter().any(|m| {
        let parties: Vec<&str> = m.split('.').collect();
        parties.len() == 4
            && parties
                .iter()
                .all(|p| !p.is_empty() && p.len() <= 3 && p.parse::<u16>().is_ok_and(|n| n < 256))
    })
}

fn dossier_essai(nom: &str) -> PathBuf {
    let d = std::env::temp_dir().join(format!("gnss-vrs-etat-{nom}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).expect("dossier d'essai");
    d
}

/// L'exemple du contrat se lit dans les types du moteur : mêmes noms, mêmes valeurs fermées.
#[test]
fn l_exemple_du_contrat_se_lit_dans_les_types_du_moteur() {
    let texte = serde_json::to_vec(&exemple_du_contrat()).expect("JSON");
    let e: EtatReseau = serde_json::from_slice(&texte).expect("exemple dans les types");
    assert_eq!(e.schema, SCHEMA);
    let relu: Value = serde_json::to_value(&e).expect("JSON");
    meme_forme(&exemple_du_contrat(), &relu, "$").expect("même forme");
}

/// L'exemple produit par le rejeu simulé (`docs/contrat-api/exemples/etat-moteur-reseau-rejeu.json`,
/// essai `le_service_ecrit_l_etat_du_moteur_pour_le_hub` avec `ETAT_REJEU_SORTIE`) reste conforme.
#[test]
fn l_exemple_du_rejeu_est_conforme() {
    let chemin = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../../docs/contrat-api/exemples/etat-moteur-reseau-rejeu.json");
    let octets = std::fs::read(&chemin).expect("exemple du rejeu");
    let lu = conforme(&octets);
    assert!(sans_adresse_ip(&String::from_utf8_lossy(&octets)));
    assert!(!lu.bases.is_empty() && !lu.rovers.is_empty());
}

/// Le service par tuiles sur le triangle simulé : rovers servis par leur tuile, par leur station
/// personnelle et renvoyés à la base la plus proche ; le fichier a la forme du contrat.
#[test]
fn le_service_par_tuiles_ecrit_un_etat_conforme() {
    let ex = reseau_triangle().expect("triangle servable");
    let core = &ex.memoire.core;
    let m: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let c = [
        (m[0][0] + m[1][0] + m[2][0]) / 3.0,
        (m[0][1] + m[1][1] + m[2][1]) / 3.0,
        (m[0][2] + m[1][2] + m[2][2]) / 3.0,
    ];
    let pavage = Pavage::nouveau(Geodetic::from_ecef(&c), 10_000.0).expect("pavage");
    // Seuil de pente minuscule : le rover loin du centre de sa tuile a sa station personnelle.
    let reglages = Reglages {
        ecart_max_m: Some(1e-9),
        ..Reglages::default()
    };
    let mut service = ServiceTuiles::nouveau(pavage, reglages, core).expect("service");
    let centre = service.pavage.centre(Tuile::new(0, 0), 150.0);
    let g = Geodetic::from_ecef(&centre);
    let loin = Geodetic {
        lat: g.lat + 1.0_f64.to_radians(),
        ..g
    };
    let decale = Geodetic {
        lat: g.lat + 0.03_f64.to_radians(),
        ..g
    };
    service.position(1, centre);
    service.position(2, centre);
    service.position(3, decale.to_ecef());
    service.position(4, loin.to_ecef());
    let bases: Vec<Option<&gnss_engine::obs::EpochObs>> =
        ex.memoire.bases.iter().map(|b| b.as_ref()).collect();
    let t = bases.iter().flatten().next().expect("une base").t;
    let r = Reseau {
        core,
        epoch: &ex.memoire.epoch,
        nav: &ex.memoire.nav,
        bases: &bases,
        t,
    };
    let envois = service.epoque(&r, &Gardes::default());
    let mut suivi = Suivi::nouveau();
    let mut sessions = Sessions::default();
    let mut e = etat_tuiles(&mut suivi, &mut sessions, &service, &r, &envois, None);
    e.cadence_s = Some(30);
    let octets = borner(&mut e, TAILLE_MAX_OCTETS).expect("taille");
    let lu = conforme(&octets);
    println!("{}", serde_json::to_string_pretty(&lu).unwrap_or_default());
    assert_eq!(lu.bases.len(), 3);
    assert!(lu
        .bases
        .iter()
        .all(|b| b.dans_le_reseau && b.etat == EtatBase::EnService));
    assert_eq!(lu.liaisons.len(), 3);
    assert!(lu
        .liaisons
        .iter()
        .all(|l| l.fixee && l.satellites_fixes >= 4));
    assert_eq!(lu.triangles.len(), 1);
    assert!(lu.triangles[0].ferme);
    assert_eq!(lu.rovers.len(), 4);
    assert_eq!(lu.charge.rovers, 4);
    let par: Vec<ServiPar> = lu.rovers.iter().map(|r| r.servi_par).collect();
    assert!(par.contains(&ServiPar::BaseProche), "{par:?}");
    assert!(par.contains(&ServiPar::Personnelle), "{par:?}");
    let hors = lu
        .rovers
        .iter()
        .find(|r| r.servi_par == ServiPar::BaseProche)
        .expect("rover hors du réseau");
    assert_eq!(hors.regle, Regle::Hors);
    let tuile_hors = lu
        .tuiles
        .iter()
        .find(|t| Some(t.id) == hors.tuile)
        .expect("tuile du rover hors du réseau");
    assert!(!tuile_hors.servie);
    assert_eq!(tuile_hors.regle, Regle::Hors);
    assert_eq!(lu.reglages.mode, Mode::Tuiles);
    assert_eq!(lu.reglages.tuile_km, Some(10.0));
    assert!(lu.tuiles.iter().any(|t| t.pente_cm.is_some()));
    // Sessions distinctes, stables d'une époque à l'autre.
    let mut s: Vec<&str> = lu.rovers.iter().map(|r| r.session.as_str()).collect();
    s.sort_unstable();
    s.dedup();
    assert_eq!(s.len(), 4);
    let e2 = etat_tuiles(&mut suivi, &mut sessions, &service, &r, &envois, None);
    let mut s2: Vec<&str> = e2.rovers.iter().map(|r| r.session.as_str()).collect();
    s2.sort_unstable();
    assert_eq!(s, s2);
    assert!(sans_adresse_ip(&String::from_utf8_lossy(&octets)));
}

/// `gnss-vrs ecoute|simule` : l'époque en mémoire et un rover servi.
#[test]
fn le_service_en_memoire_ecrit_un_etat_conforme() {
    let ex = reseau_triangle().expect("triangle servable");
    let rover = RoverVu {
        session: session_au_hasard(),
        mode: ModeRover::Vbs,
        tuile: Some((
            crate::service::identifiant_tuile(ex.lat_deg, ex.lon_deg),
            crate::service::tuile(ex.lat_deg, ex.lon_deg).0,
            crate::service::tuile(ex.lat_deg, ex.lon_deg).1,
        )),
        regle: Regle::Ok,
        servi_par: ServiPar::Tuile,
        servi: true,
        depuis: 0,
        fixe_annonce: None,
        triangle: Some(0),
    };
    let mut suivi = Suivi::nouveau();
    let mut e = etat_de_la_memoire(Some(&ex.memoire), &[rover], &mut suivi);
    let octets = borner(&mut e, TAILLE_MAX_OCTETS).expect("taille");
    let lu = conforme(&octets);
    assert_eq!(lu.tuiles.len(), 1);
    assert!(lu.tuiles[0].servie);
    assert_eq!(lu.tuiles[0].bases.len(), 3);
    assert_eq!(lu.tuiles[0].pente_cm, None);
    assert!(lu.epoque.is_some());
    // Sans mémoire : rien du réseau, pas d'époque.
    let mut vide = etat_de_la_memoire(None, &[], &mut suivi);
    let lu = conforme(&borner(&mut vide, TAILLE_MAX_OCTETS).expect("taille"));
    assert!(lu.bases.is_empty() && lu.epoque.is_none());
}

/// Les événements de la surveillance des bases : raison, depuis, position proposée, suivi
/// perdu ; le cœur garde le dernier mot (une base qu'il ne tient pas de côté est en service).
#[test]
fn une_base_mise_de_cote_puis_rendue() {
    let ex = reseau_triangle().expect("triangle servable");
    let core = &ex.memoire.core;
    let noms: Vec<String> = core.stations.iter().map(|s| s.name.clone()).collect();
    let reperes: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let liens: Vec<(usize, usize, usize)> = core
        .links
        .iter()
        .enumerate()
        .map(|(i, l)| (i, l.a, l.b))
        .collect();
    let mut s = SurveillanceBases::new(
        3,
        ReglagesBases {
            liaisons_min: 2,
            calme_s: 60.0,
            ..ReglagesBases::default()
        },
    );
    let mut suivi = Suivi::nouveau();
    let muettes = [false; 3];
    let etat_base0 = |s: &SurveillanceBases, suivi: &mut Suivi, k: i64| {
        let t = unix_de(Epoch::new(k * 30, 0.0));
        let m = suivi.maillage(&EntreeReseau {
            core,
            epoch: Some(&ex.memoire.epoch),
            surveillance: Some(s),
            muettes: &muettes,
            t,
        });
        m.bases[0].clone()
    };
    let mut quand = None;
    for k in 0..40 {
        let saut = match k {
            5 => 0.20,
            14 => -0.20,
            _ => 0.0,
        };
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
        for e in s.avancer(Epoch::new(k * 30, 0.0), &v, &reperes) {
            if matches!(e, EvenementBase::Ecartee { .. }) {
                quand = Some(k);
            }
            suivi.noter_base(&e, &noms, false);
        }
        let b = etat_base0(&s, &mut suivi, k);
        if s.ecartee(0) {
            assert_eq!(b.etat, EtatBase::MiseDeCote, "{k}");
            assert!(b.raison.is_some());
        } else {
            assert_eq!(b.etat, EtatBase::EnService, "{k} {b:?}");
        }
        if k == 10 {
            let q = quand.expect("mise de côté vue");
            assert_eq!(b.depuis, iso_utc(unix_de(Epoch::new(q * 30, 0.0))));
            assert!(
                b.raison.as_deref().is_some_and(|r| r.contains("20 cm")),
                "{b:?}"
            );
        }
    }
    assert!(quand.is_some());
    assert!(!s.ecartee(0));
    // Position proposée, puis suivi perdu, puis réintégrée (événements seuls, base tenue de côté
    // par une surveillance où elle l'est encore).
    let mut tenue = SurveillanceBases::new(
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
        tenue.avancer(Epoch::new(k * 30, 0.0), &v, &reperes);
    }
    assert!(tenue.ecartee(0));
    let t = Epoch::new(10_000, 0.0);
    suivi.noter_base(
        &EvenementBase::NouvellePosition {
            t,
            base: 0,
            saut_m: [0.0, 0.0, 0.2],
            repere: reperes[0],
        },
        &noms,
        false,
    );
    let b = etat_base0(&tenue, &mut suivi, 400);
    let p = b.position_proposee.expect("position proposée");
    assert!((p.ecart_cm - 20.0).abs() < 1e-9);
    assert_eq!(b.etat, EtatBase::MiseDeCote);
    suivi.noter_base(&EvenementBase::SuiviPerdu { t, base: 0 }, &noms, false);
    let b = etat_base0(&tenue, &mut suivi, 401);
    assert_eq!(b.etat, EtatBase::SuiviPerdu);
    assert_eq!(b.depuis, iso_utc(unix_de(t)));
    assert!(b.position_proposee.is_none());
}

/// Une base sans mesure récente est muette ; une base hors de tout triangle est hors réseau.
#[test]
fn base_muette() {
    let ex = reseau_triangle().expect("triangle servable");
    let mut suivi = Suivi::nouveau();
    let m = suivi.maillage(&EntreeReseau {
        core: &ex.memoire.core,
        epoch: Some(&ex.memoire.epoch),
        surveillance: None,
        muettes: &[false, true, false],
        t: 1_000,
    });
    assert_eq!(m.bases[1].etat, EtatBase::Muette);
    assert_eq!(m.bases[0].etat, EtatBase::EnService);
    // Sans époque : liaisons non fixées, triangle « on ne sait pas ».
    let m = suivi.maillage(&EntreeReseau {
        core: &ex.memoire.core,
        epoch: None,
        surveillance: None,
        muettes: &[false; 3],
        t: 1_030,
    });
    assert!(m
        .liaisons
        .iter()
        .all(|l| !l.fixee && l.depuis == iso_utc(1_030)));
    assert!(!m.triangles[0].ferme);
    assert_eq!(m.triangles[0].ecart_max_cycles, None);
    assert_eq!(m.bases[1].depuis, iso_utc(1_030), "muette → en service");
}

fn etat_avec_rovers(n: usize) -> EtatReseau {
    let mut e: EtatReseau =
        serde_json::from_value(exemple_du_contrat()).expect("exemple dans les types");
    let modele = e.rovers[0].clone();
    e.rovers = (0..n)
        .map(|i| RoverEtat {
            session: format!("r-{i:08x}"),
            ..modele.clone()
        })
        .collect();
    e.charge.rovers = n;
    e
}

/// Au-delà de la taille maximale, la fin de la liste des rovers est retirée et comptée.
#[test]
fn taille_bornee_avec_rovers_tronques() {
    let mut e = etat_avec_rovers(5_000);
    let octets = borner(&mut e, 64 * 1024).expect("bornée");
    assert!(octets.len() <= 64 * 1024, "{}", octets.len());
    let lu: EtatReseau = serde_json::from_slice(&octets).expect("valide");
    assert!(!lu.rovers.is_empty());
    assert_eq!(lu.rovers.len() as u64 + lu.rovers_tronques, 5_000);
    assert_eq!(lu.charge.rovers, 5_000, "la charge compte tous les rovers");
    // La vraie limite, 4 Mio : 40 000 rovers n'y tiennent pas.
    let mut e = etat_avec_rovers(40_000);
    let octets = borner(&mut e, TAILLE_MAX_OCTETS).expect("bornée");
    assert!(octets.len() <= TAILLE_MAX_OCTETS);
    let lu: EtatReseau = serde_json::from_slice(&octets).expect("valide");
    assert!(lu.rovers_tronques > 0);
    assert_eq!(lu.rovers.len() as u64 + lu.rovers_tronques, 40_000);
    // Petit état : rien de retiré.
    let mut e = etat_avec_rovers(3);
    let octets = borner(&mut e, TAILLE_MAX_OCTETS).expect("bornée");
    let lu: EtatReseau = serde_json::from_slice(&octets).expect("valide");
    assert_eq!((lu.rovers.len(), lu.rovers_tronques), (3, 0));
    // Trop gros même sans rover : pas d'écriture.
    let mut e = etat_avec_rovers(0);
    assert!(borner(&mut e, 100).is_err());
}

/// Un lecteur qui relit le fichier sans arrêt pendant 1 000 réécritures (de tailles différentes)
/// ne voit jamais un JSON invalide ni un fichier absent ; aucun fichier provisoire ne reste ;
/// droits 0640.
#[test]
fn un_lecteur_concurrent_ne_voit_jamais_de_json_invalide() {
    let dossier = dossier_essai("concurrent");
    let chemin = dossier.join("etat.json");
    let mut ecrivain = Ecrivain::nouveau(&chemin, CADENCE_DEFAUT_S);
    assert!(ecrivain.ecrire(etat_avec_rovers(1), ""));
    let fini = Arc::new(AtomicBool::new(false));
    let lecteur = {
        let (chemin, fini) = (chemin.clone(), Arc::clone(&fini));
        std::thread::spawn(move || {
            let (mut lus, mut mauvais) = (0u64, Vec::new());
            while !fini.load(Ordering::Relaxed) {
                match std::fs::read(&chemin) {
                    Ok(o) => match serde_json::from_slice::<EtatReseau>(&o) {
                        Ok(_) => lus += 1,
                        Err(e) => mauvais.push(format!("{e} ({} octets)", o.len())),
                    },
                    Err(e) => mauvais.push(format!("lecture : {e}")),
                }
            }
            (lus, mauvais)
        })
    };
    for i in 0..1_000 {
        // De 0 à 400 rovers : la taille varie de quelques centaines d'octets à ~60 kio.
        assert!(ecrivain.ecrire(etat_avec_rovers((i * 37) % 401), ""), "{i}");
    }
    fini.store(true, Ordering::Relaxed);
    let (lus, mauvais) = lecteur.join().expect("lecteur");
    println!(
        "{lus} lectures valides pendant 1 000 réécritures, {} mauvaises",
        mauvais.len()
    );
    assert!(mauvais.is_empty(), "{:?}", &mauvais[..mauvais.len().min(5)]);
    assert!(lus > 100, "{lus}");
    assert_eq!(ecrivain.ecritures, 1_001);
    let restes: Vec<String> = std::fs::read_dir(&dossier)
        .expect("dossier")
        .filter_map(|e| e.ok())
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .collect();
    assert_eq!(
        restes,
        vec!["etat.json".to_string()],
        "fichiers provisoires restés"
    );
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let mode = std::fs::metadata(&chemin)
            .expect("méta")
            .permissions()
            .mode();
        assert_eq!(mode & 0o777, 0o640, "{mode:o}");
    }
    let _ = std::fs::remove_dir_all(&dossier);
}

/// Une écriture impossible laisse l'ancien fichier tel quel et ne laisse aucun provisoire.
#[test]
fn une_ecriture_ratee_laisse_l_ancien_fichier() {
    let dossier = dossier_essai("ratee");
    let chemin = dossier.join("etat.json");
    ecrire_atomique(&chemin, b"{\"ancien\":1}").expect("écrit");
    // Le chemin cible est un dossier : le renommage échoue.
    let cible_dossier = dossier.join("sous");
    std::fs::create_dir_all(cible_dossier.join("x")).expect("dossier");
    assert!(ecrire_atomique(&cible_dossier, b"{}").is_err());
    assert_eq!(
        std::fs::read(&chemin).expect("ancien"),
        b"{\"ancien\":1}".to_vec()
    );
    let restes = std::fs::read_dir(&dossier)
        .expect("dossier")
        .filter_map(|e| e.ok())
        .filter(|e| e.file_name().to_string_lossy().ends_with(".tmp"))
        .count();
    assert_eq!(restes, 0);
    // Dossier absent : erreur dite, pas de panique.
    let mut e = Ecrivain::nouveau(dossier.join("absent/etat.json"), 10);
    assert!(!e.ecrire(etat_avec_rovers(1), ""));
    let _ = std::fs::remove_dir_all(&dossier);
}

/// `--etat-service` et `--etat-cadence-s` (2 à 60 s, 10 par défaut) ; écriture due à la cadence
/// ou à un changement important.
#[test]
fn options_et_cadence() {
    assert!(Ecrivain::lire(None, None).expect("rien").is_none());
    assert!(Ecrivain::lire(None, Some("10")).is_err());
    for mauvais in ["1", "61", "0", "dix", "2.5", "-3"] {
        assert!(
            Ecrivain::lire(Some("/x/etat.json"), Some(mauvais)).is_err(),
            "{mauvais}"
        );
    }
    let e = Ecrivain::lire(Some("/x/etat.json"), None)
        .expect("ok")
        .expect("écrivain");
    assert_eq!(e.cadence(), Duration::from_secs(10));
    for bon in ["2", "60", "30"] {
        let e = Ecrivain::lire(Some("/x/etat.json"), Some(bon))
            .expect("ok")
            .expect("écrivain");
        assert_eq!(e.cadence().as_secs(), bon.parse::<u64>().unwrap_or(0));
    }
    let args: Vec<String> = ["--etat-service", "/x/e.json", "--etat-cadence-s", "5"]
        .iter()
        .map(|s| s.to_string())
        .collect();
    let e = Ecrivain::lire_ligne(&args).expect("ok").expect("écrivain");
    assert_eq!(e.cadence().as_secs(), 5);
    assert!(Ecrivain::lire_ligne(&["--autre".into(), "x".into()]).is_err());

    let dossier = dossier_essai("cadence");
    let mut e = Ecrivain::nouveau(dossier.join("etat.json"), 60);
    assert!(e.du(""), "jamais écrit");
    assert!(e.ecrire(etat_avec_rovers(1), "A"));
    assert!(!e.du("A"), "cadence non échue, rien de changé");
    assert!(e.du("A,B"), "changement important : tout de suite");
    let _ = std::fs::remove_dir_all(&dossier);
}

/// Sessions tirées au hasard, de la forme `r-` et 8 chiffres hexadécimaux, toutes différentes.
#[test]
fn sessions_au_hasard() {
    let mut vues = std::collections::BTreeSet::new();
    for _ in 0..1_000 {
        let s = session_au_hasard();
        assert!(session_valide(&s), "{s}");
        vues.insert(s);
    }
    assert!(vues.len() >= 999, "{}", vues.len());
    let mut sessions = Sessions::default();
    let (a, ta) = sessions.session(7, 100);
    let (b, tb) = sessions.session(7, 200);
    assert_eq!((a.as_str(), ta), (b.as_str(), tb));
    sessions.garder(&std::collections::BTreeSet::new());
    let (c, tc) = sessions.session(7, 300);
    assert_eq!(tc, 300);
    assert!(session_valide(&c));
}

#[test]
fn heures_iso_et_adresses() {
    assert_eq!(iso_utc(0), "1970-01-01T00:00:00Z");
    assert_eq!(iso_utc(1_795_163_550), "2026-11-20T08:32:30Z");
    let t = Epoch::from_utc(2026, 11, 20, 8, 12, 30.0);
    assert_eq!(iso_utc(unix_de(t)), "2026-11-20T08:12:30Z");
    assert!(sans_adresse_ip(
        "{\"lat\":43.31,\"version\":\"0.1.0\",\"t\":\"2026-11-20T08:12:30Z\"}"
    ));
    assert!(!sans_adresse_ip("{\"x\":\"192.168.1.20\"}"));
    assert!(!sans_adresse_ip("{\"x\":\"127.0.0.1:2101\"}"));
}

// ---------------------------------------------------------------------------------------------
// Champs ajoutés (additifs, schéma inchangé)
// ---------------------------------------------------------------------------------------------

/// Un lecteur de la première version du schéma : les seuls champs d'origine, et serde ignore
/// les champs qu'il ne connaît pas (comme le hub doit le faire).
mod premiere_version {
    use serde::Deserialize;

    #[derive(Debug, Deserialize)]
    pub struct Etat {
        pub schema: String,
        pub reglages: Reglages,
        pub bases: Vec<Base>,
        pub temoins: Vec<Temoin>,
        pub tuiles: Vec<Tuile>,
        pub rovers: Vec<serde_json::Value>,
    }

    #[derive(Debug, Deserialize)]
    pub struct Reglages {
        pub mode: String,
        pub tuile_km: Option<f64>,
    }

    #[derive(Debug, Deserialize)]
    pub struct Base {
        pub nom: String,
        pub etat: String,
        pub raison: Option<String>,
        pub position_proposee: Option<Position>,
    }

    #[derive(Debug, Deserialize)]
    pub struct Position {
        pub lat: f64,
        pub lon: f64,
        pub h: f64,
        pub ecart_cm: f64,
    }

    #[derive(Debug, Deserialize)]
    pub struct Temoin {
        pub nom: String,
        pub zone_retiree: bool,
        pub ecart_cm: Option<f64>,
    }

    #[derive(Debug, Deserialize)]
    pub struct Tuile {
        pub id: u16,
        pub lat: f64,
        pub lon: f64,
    }
}

/// Retire les champs ajoutés (`parent.nom`) : le fichier d'un moteur qui ne les écrit pas.
fn sans_champs_ajoutes(v: &mut Value, parent: &str) {
    match v {
        Value::Object(o) => {
            o.retain(|k, _| !CHAMPS_AJOUTES.contains(&format!("{parent}.{k}").as_str()));
            for (k, x) in o.iter_mut() {
                sans_champs_ajoutes(x, k);
            }
        }
        Value::Array(a) => a.iter_mut().for_each(|x| sans_champs_ajoutes(x, parent)),
        _ => {}
    }
}

/// Vrai si un champ ajouté est présent quelque part.
fn a_un_champ_ajoute(v: &Value, parent: &str) -> bool {
    match v {
        Value::Object(o) => o.iter().any(|(k, x)| {
            CHAMPS_AJOUTES.contains(&format!("{parent}.{k}").as_str()) || a_un_champ_ajoute(x, k)
        }),
        Value::Array(a) => a.iter().any(|x| a_un_champ_ajoute(x, parent)),
        _ => false,
    }
}

/// Compatibilité dans les deux sens : un lecteur de la première version lit les deux exemples
/// et un fichier écrit par le moteur ; les types du moteur lisent un fichier sans les champs
/// ajoutés (le schéma reste `rtkc.reseau.etat/1`).
#[test]
fn les_champs_ajoutes_ne_genent_pas_un_lecteur_de_la_premiere_version() {
    let ex = reseau_triangle().expect("triangle servable");
    let rover = RoverVu {
        session: session_au_hasard(),
        mode: ModeRover::Vbs,
        tuile: Some((
            crate::service::identifiant_tuile(ex.lat_deg, ex.lon_deg),
            crate::service::tuile(ex.lat_deg, ex.lon_deg).0,
            crate::service::tuile(ex.lat_deg, ex.lon_deg).1,
        )),
        regle: Regle::Ok,
        servi_par: ServiPar::Tuile,
        servi: true,
        depuis: 0,
        fixe_annonce: None,
        triangle: Some(0),
    };
    let mut suivi = Suivi::nouveau();
    let mut e = etat_de_la_memoire(Some(&ex.memoire), &[rover], &mut suivi);
    e.temoins.push(suivi.temoin(
        "SETX",
        Some(&ex.memoire.core.stations[0].marker),
        false,
        None,
        0,
    ));
    let ecrit = borner(&mut e, TAILLE_MAX_OCTETS).expect("taille");
    let rejeu = std::fs::read(
        PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../docs/contrat-api/exemples/etat-moteur-reseau-rejeu.json"),
    )
    .expect("exemple du rejeu");
    let exemple = serde_json::to_vec(&exemple_du_contrat()).expect("JSON");
    for (nom, octets) in [("moteur", &ecrit), ("rejeu", &rejeu), ("exemple", &exemple)] {
        let v: Value = serde_json::from_slice(octets).expect("JSON");
        assert!(a_un_champ_ajoute(&v, "$"), "{nom} : aucun champ ajouté");
        let lu: premiere_version::Etat =
            serde_json::from_slice(octets).unwrap_or_else(|e| panic!("{nom} : {e}"));
        assert_eq!(lu.schema, SCHEMA, "{nom}");
        assert!(!lu.bases.is_empty() && !lu.tuiles.is_empty(), "{nom}");
        assert!(!lu.reglages.mode.is_empty(), "{nom}");
        // Un fichier sans les champs ajoutés se lit dans les types du moteur.
        let mut ancien = v.clone();
        sans_champs_ajoutes(&mut ancien, "$");
        assert!(!a_un_champ_ajoute(&ancien, "$"), "{nom}");
        let relu: EtatReseau = serde_json::from_value(ancien).expect("fichier sans ajout");
        assert!(relu.reglages.tuiles.is_none(), "{nom}");
        assert!(relu.bases.iter().all(|b| b.raison_code.is_none()), "{nom}");
        assert!(relu.tuiles.iter().all(|t| t.sommets.is_empty()), "{nom}");
        assert!(relu.temoins.iter().all(|t| t.lat.is_none()), "{nom}");
    }
    // Le lecteur de la première version voit ce qu'il voyait.
    let lu: premiere_version::Etat = serde_json::from_slice(&exemple).expect("exemple");
    let agde = &lu.bases[0];
    assert_eq!(
        (agde.nom.as_str(), agde.etat.as_str()),
        ("AGDE", "mise_de_cote")
    );
    let p = agde.position_proposee.as_ref().expect("position proposée");
    assert!(p.lat > 43.0 && p.lon > 3.0 && p.h > 0.0 && p.ecart_cm > 0.0);
    assert!(agde.raison.is_some());
    assert_eq!(lu.temoins[0].nom, "SETX");
    assert!(!lu.temoins[0].zone_retiree && lu.temoins[0].ecart_cm.is_some());
    assert!(lu.tuiles[0].id > 0 && lu.tuiles[0].lat > 0.0 && lu.tuiles[0].lon > 0.0);
    assert_eq!(lu.reglages.tuile_km, Some(10.0));
    assert!(!lu.rovers.is_empty());
}

/// La géométrie des tuiles : hexagones du service par tuiles (6 sommets à un rayon du centre,
/// l'un au nord), cases de 0,05° de la grille (4 coins à 0,025° du centre).
#[test]
fn la_geometrie_des_tuiles_est_celle_du_moteur() {
    let ex = reseau_triangle().expect("triangle servable");
    let core = &ex.memoire.core;
    let m: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let c = [
        (m[0][0] + m[1][0] + m[2][0]) / 3.0,
        (m[0][1] + m[1][1] + m[2][1]) / 3.0,
        (m[0][2] + m[1][2] + m[2][2]) / 3.0,
    ];
    let pavage = Pavage::nouveau(Geodetic::from_ecef(&c), 10_000.0).expect("pavage");
    let mut service = ServiceTuiles::nouveau(pavage, Reglages::default(), core).expect("service");
    let centre = service.pavage.centre(Tuile::new(0, 0), 150.0);
    let voisine = service.pavage.centre(Tuile::new(1, 0), 150.0);
    service.position(1, centre);
    service.position(2, voisine);
    let bases: Vec<Option<&gnss_engine::obs::EpochObs>> =
        ex.memoire.bases.iter().map(|b| b.as_ref()).collect();
    let t = bases.iter().flatten().next().expect("une base").t;
    let r = Reseau {
        core,
        epoch: &ex.memoire.epoch,
        nav: &ex.memoire.nav,
        bases: &bases,
        t,
    };
    let envois = service.epoque(&r, &Gardes::default());
    let mut e = etat_tuiles(
        &mut Suivi::nouveau(),
        &mut Sessions::default(),
        &service,
        &r,
        &envois,
        None,
    );
    let lu = conforme(&borner(&mut e, TAILLE_MAX_OCTETS).expect("taille"));
    let g = lu.reglages.tuiles.clone().expect("géométrie");
    assert_eq!(g.forme, FormeTuile::Hexagone);
    assert_eq!(g.taille_km, lu.reglages.tuile_km);
    assert_eq!((g.taille_deg, g.orientation_deg), (None, 0.0));
    assert_eq!(lu.tuiles.len(), 2);
    let a_metres = |p: [f64; 2], lat: f64, lon: f64| {
        let o = Geodetic {
            lat: lat.to_radians(),
            lon: lon.to_radians(),
            h: 0.0,
        };
        let q = Geodetic {
            lat: p[0].to_radians(),
            lon: p[1].to_radians(),
            h: 0.0,
        }
        .to_ecef();
        let d = o.to_ecef();
        let enu = o.to_enu(&[q[0] - d[0], q[1] - d[1], q[2] - d[2]]);
        (enu[0], enu[1])
    };
    for tu in &lu.tuiles {
        assert_eq!(tu.sommets.len(), 6, "{tu:?}");
        for (k, s) in tu.sommets.iter().enumerate() {
            // Arrondi à 1e-5 degré.
            for x in s {
                assert!((x * 1e5 - (x * 1e5).round()).abs() < 1e-6, "{x}");
            }
            // À un rayon du centre (centre arrondi à 1e-4°, sommets à 1e-5° : ± 15 m).
            let (est, nord) = a_metres(*s, tu.lat, tu.lon);
            assert!(
                (est.hypot(nord) - 10_000.0).abs() < 15.0,
                "{k} {est} {nord}"
            );
            // Le premier au nord du plan tangent à l'origine du pavage : au nord local à 15 m
            // près sur la tuile de l'origine ; sur la voisine, à 17 km à l'est, la convergence
            // des méridiens (Δlon·sin lat ≈ 0,15°) le décale de 27 m vers l'est.
            if k == 0 {
                let tolere = if tu.id == Tuile::new(0, 0).identifiant() {
                    15.0
                } else {
                    40.0
                };
                assert!(
                    est.abs() < tolere && nord > 9_985.0,
                    "sommet nord : {est} {nord}"
                );
            }
        }
    }
    // Les deux tuiles voisines ont un côté en commun : deux sommets identiques.
    let communs = lu.tuiles[0]
        .sommets
        .iter()
        .filter(|s| lu.tuiles[1].sommets.contains(s))
        .count();
    assert_eq!(communs, 2);

    // La grille de 0,05° (`gnss-vrs ecoute|simule`, service en continu).
    let (tlat, tlon) = crate::service::tuile(ex.lat_deg, ex.lon_deg);
    let rover = RoverVu {
        session: session_au_hasard(),
        mode: ModeRover::Vbs,
        tuile: Some((
            crate::service::identifiant_tuile(ex.lat_deg, ex.lon_deg),
            tlat,
            tlon,
        )),
        regle: Regle::Ok,
        servi_par: ServiPar::Tuile,
        servi: true,
        depuis: 0,
        fixe_annonce: None,
        triangle: Some(0),
    };
    let mut e = etat_de_la_memoire(Some(&ex.memoire), &[rover], &mut Suivi::nouveau());
    let lu = conforme(&borner(&mut e, TAILLE_MAX_OCTETS).expect("taille"));
    let g = lu.reglages.tuiles.clone().expect("géométrie");
    assert_eq!(g.forme, FormeTuile::Carre);
    assert_eq!((g.taille_km, g.taille_deg), (None, Some(0.05)));
    assert_eq!(lu.reglages.tuile_km, None);
    let s = &lu.tuiles[0].sommets;
    assert_eq!(s.len(), 4);
    let r5 = |x: f64| (x * 1e5).round() / 1e5;
    assert_eq!(
        s,
        &vec![
            [r5(tlat + 0.025), r5(tlon - 0.025)],
            [r5(tlat + 0.025), r5(tlon + 0.025)],
            [r5(tlat - 0.025), r5(tlon + 0.025)],
            [r5(tlat - 0.025), r5(tlon - 0.025)],
        ]
    );
    // La case contient bien les points que `tuile` y range.
    for (dlat, dlon) in [(0.024, 0.024), (-0.024, 0.024), (0.0, -0.024)] {
        assert_eq!(
            crate::service::tuile(tlat + dlat, tlon + dlon),
            (tlat, tlon)
        );
    }
}

/// Codes de raison des bases (un par texte), position du témoin.
#[test]
fn codes_de_raison_et_position_du_temoin() {
    let ex = reseau_triangle().expect("triangle servable");
    let core = &ex.memoire.core;
    let noms: Vec<String> = core.stations.iter().map(|s| s.name.clone()).collect();
    let mut suivi = Suivi::nouveau();
    let m = suivi.maillage(&EntreeReseau {
        core,
        epoch: Some(&ex.memoire.epoch),
        surveillance: None,
        muettes: &[false, true, false],
        t: 1_000,
    });
    assert_eq!(m.bases[0].raison_code, None);
    assert_eq!(m.bases[0].raison, None);
    assert_eq!(m.bases[1].raison_code, Some(RaisonBase::Muette));
    let texte = serde_json::to_string(&m.bases[1]).expect("JSON");
    assert!(texte.contains("\"raison_code\":\"muette\""), "{texte}");

    // Les événements de la surveillance, chacun son code.
    let t = Epoch::new(10_000, 0.0);
    let cas = [
        (
            EvenementBase::Ecartee {
                t,
                base: 0,
                saut_m: [0.0, 0.0, 0.2],
            },
            false,
            RaisonBase::DeplacementVu,
        ),
        (
            EvenementBase::NouvellePosition {
                t,
                base: 0,
                saut_m: [0.03, 0.04, -0.12],
                repere: core.stations[0].marker,
            },
            false,
            RaisonBase::PositionProposee,
        ),
        (
            EvenementBase::NouvellePosition {
                t,
                base: 0,
                saut_m: [0.03, 0.04, -0.12],
                repere: core.stations[0].marker,
            },
            true,
            RaisonBase::PositionAppliquee,
        ),
        (
            EvenementBase::Revenue { t, base: 0 },
            false,
            RaisonBase::Revenue,
        ),
        (
            EvenementBase::SuiviPerdu { t, base: 0 },
            false,
            RaisonBase::SuiviPerdu,
        ),
    ];
    for (e, auto, code) in cas {
        suivi.noter_base(&e, &noms, auto);
        let c = suivi.bases[&noms[0]].cote.clone().expect("de côté");
        assert_eq!(c.code, code, "{e:?}");
        if code == RaisonBase::PositionProposee {
            let p = c.proposee.expect("position proposée");
            assert_eq!(p.repere, Some(RepereCoordonnees::Declare));
            assert_eq!(p.point, Some(PointAntenne::Arp));
            assert_eq!(p.ecart_plan_cm, Some(5.0));
            assert_eq!(p.ecart_h_cm, Some(-12.0));
            assert_eq!(p.ecart_cm, 13.0);
            let texte = serde_json::to_string(&p).expect("JSON");
            assert!(
                texte.contains("\"repere\":\"declare\"") && texte.contains("\"point\":\"arp\""),
                "{texte}"
            );
        }
    }
    suivi.noter_base(&EvenementBase::Reintegree { t, base: 0 }, &noms, false);
    assert!(suivi.bases[&noms[0]].cote.is_none());

    // Le témoin : sa position (1005) en degrés, `null` tant qu'elle n'est pas reçue.
    let p = core.stations[2].marker;
    let g = Geodetic::from_ecef(&p);
    let tm = suivi.temoin("SETX", Some(&p), false, Some(0.012), 1_000);
    assert_eq!(tm.lat, Some((g.lat.to_degrees() * 1e6).round() / 1e6));
    assert_eq!(tm.lon, Some((g.lon.to_degrees() * 1e6).round() / 1e6));
    assert_eq!(tm.ecart_cm, Some(1.2));
    let sans = suivi.temoin("SETX", None, false, None, 1_030);
    assert_eq!((sans.lat, sans.lon), (None, None));
    let mut e: EtatReseau =
        serde_json::from_value(exemple_du_contrat()).expect("exemple dans les types");
    e.temoins = vec![sans];
    e.rovers.clear();
    conforme(&serde_json::to_vec(&e).expect("JSON"));
}
