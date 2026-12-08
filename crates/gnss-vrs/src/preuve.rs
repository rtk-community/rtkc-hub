//! Banc « une station retirée », hors ligne, sur les jeux publics du catalogue.
//!
//! Pour chaque station cible : on la retire, le cœur réseau tourne sur les autres, et l'on
//! fabrique sa station virtuelle à sa position. Une ligne de base entre ses vraies mesures et
//! cette station virtuelle est comparée à la ligne vers la vraie base la plus proche. Les deux
//! utilisent le même moteur et les mêmes seuils : 5 cm en plan, 10 cm en hauteur. Au-delà, une
//! fixation est fausse. Ces seuils ne se baissent pas.
//!
//! Le point calculé est le point de référence de l'antenne. Le repère publié (SINEX) est ramené
//! à celui du RINEX : l'écart de hauteur est refusé au-delà de 1 cm, sauf le décalage de SET1
//! (−0,50 m) les jours où le SINEX publie l'antenne et le RINEX 0,50 m. L'erreur affichée est
//! celle de ce point.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

use gnss_engine::baseline::{l2w_unreliable, Baseline, BaselineConfig};
use gnss_engine::bases::{ReglagesBases, SurveillanceBases};
use gnss_engine::crinex;
use gnss_engine::eph::NavStore;
use gnss_engine::models::{add, norm, scale, sub, AntennaModel, Geodetic, V3};
use gnss_engine::netrtk::{L2Code, L2Tracked, NetConfig, NetCore, NetEpoch, NetStation};
use gnss_engine::obs::EpochObs;
use gnss_engine::ppp::Solution;
use gnss_engine::products::{
    parse_antex, parse_rinex_nav, parse_rinex_obs, AntennaMatch, Antex, RinexObsHeader,
};
use gnss_engine::sat::Sys;
use gnss_engine::time::{Epoch, DAY_S};

use crate::geometrie::Plan;
use crate::{erreurs_triangle, interpoler, juger, Decision, Demande, Methode, Motif};

/// Fixation fausse au-delà de ces écarts. Ce sont les seuils du moteur.
pub(crate) const SEUIL_PLAN_M: f64 = 0.05;
pub(crate) const SEUIL_HAUT_M: f64 = 0.10;
/// Temps de corrélation des erreurs de mesure d'une ligne de base (s). Le banc de base nulle
/// du poste d’essai trouve une autocorrélation du code de 0,74 à 10 s et nulle à 60 s : deux mesures
/// indépendantes par minute.
pub(crate) const CORRELATION_MESURES_S: f64 = 30.0;
/// Écart toléré entre la hauteur d'antenne du RINEX et celle du SINEX.
const TOLERANCE_HAUTEUR_M: f64 = 0.01;

pub(crate) struct Reseau {
    pub(crate) nom: &'static str,
    /// Fichier SINEX prioritaire dans le dossier du jour (`epn` ou `rgp`).
    pub(crate) sinex: &'static str,
    pub(crate) stations: &'static [&'static str],
}

pub(crate) const RESEAUX: &[Reseau] = &[
    Reseau {
        nom: "toulouse",
        sinex: "epn",
        stations: &["TLSE00FRA", "TLSG00FRA", "TLMF00FRA"],
    },
    Reseau {
        nom: "marseille",
        sinex: "epn",
        stations: &["MARS00FRA", "AXPV00FRA", "GRAS00FRA"],
    },
    Reseau {
        nom: "rgp",
        sinex: "rgp",
        stations: &[
            "AGDE00FRA",
            "SET100FRA",
            "MTP200FRA",
            "STMR00FRA",
            "PALI00FRA",
            "MARS00FRA",
            "EXL200FRA",
            "AXPV00FRA",
            "MICH00FRA",
            "TLTG00FRA",
        ],
    },
    // Le réseau « rgp » plus PARD (Pardailhan, 54 km d'AGDE), station publique du RGP pour une
    // liaison de surveillance seulement vers AGDE, base du bord quand Sète est la cible
    // (`--stations-surveillance PARD --liaisons-surveillance AGDE-PARD`).
    Reseau {
        nom: "rgp-bord",
        sinex: "rgp",
        stations: &[
            "AGDE00FRA",
            "SET100FRA",
            "MTP200FRA",
            "STMR00FRA",
            "PALI00FRA",
            "MARS00FRA",
            "EXL200FRA",
            "AXPV00FRA",
            "MICH00FRA",
            "TLTG00FRA",
            "PARD00FRA",
        ],
    },
    // Les mêmes sans TLTG, que l'IGN ne publie pas à 1 Hz : pour la répétition du temps réel.
    Reseau {
        nom: "rgp9",
        sinex: "rgp",
        stations: &[
            "AGDE00FRA",
            "SET100FRA",
            "MTP200FRA",
            "STMR00FRA",
            "PALI00FRA",
            "MARS00FRA",
            "EXL200FRA",
            "AXPV00FRA",
            "MICH00FRA",
        ],
    },
];

/// SET1, certains jours : le SINEX quotidien de l'IGN publie l'antenne, le RINEX a 0,50 m.
/// D'autres jours les deux fichiers s'accordent déjà (écart nul) : on ne déplace rien.
const DECALAGE_SET1_M: f64 = -0.5;

pub(crate) struct Publie {
    pub(crate) xyz: V3,
    pub(crate) epoque: String,
    pub(crate) exc_haut_m: Option<f64>,
}

pub(crate) struct Points {
    /// Repère du RINEX, celui auquel on compare.
    pub(crate) marqueur: V3,
    /// Point de référence de l'antenne : c'est lui que le moteur et la synthèse utilisent.
    pub(crate) arp: V3,
    pub(crate) note: String,
}

pub(crate) struct Station {
    pub(crate) nom: String,
    marqueur: V3,
    pub(crate) arp: V3,
    antenne: Option<AntennaModel>,
    /// Type d'antenne du RINEX, pour le diagnostic (PCO, pas le calcul).
    antenne_nom: String,
    recepteur: String,
    /// Bandes et codes de phase de l'en-tête RINEX : le cœur en tire un seul code GPS L2.
    bandes: BTreeMap<Sys, BTreeSet<u8>>,
    codes_phase: BTreeMap<(Sys, u8), BTreeSet<char>>,
    note: String,
    epoque_sinex: String,
    pub(crate) epochs: Vec<EpochObs>,
    pub(crate) index: BTreeMap<i64, usize>,
}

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

struct Compte {
    epoques: u64,
    servies: u64,
    hors: u64,
    ouvert: u64,
    peu: u64,
    ancre: String,
    ancre_change: u64,
    antennes: bool,
    /// Triangle qui contient la cible, ses poids, son dénivelé et les signaux des côtés.
    maille: String,
    /// Incertitude troposphérique publiée (m), la plus grande vue.
    sigma_tropo_m: f64,
    /// Refus « codes L2 incompatibles… », une fois qu'on l'a vu.
    raison: String,
    /// Code GPS L2 retenu pour tout le réseau (`W`, `L2C`, ou `aucun`).
    code_l2: String,
    /// Époques dans un triangle fermé, selon le nombre de satellites corrigés : 0, 1, 2, 3, 4 et plus.
    n_corrige: [u64; 5],
    proche: Mesures,
    vrs: Mesures,
    premieres_proche: Vec<f64>,
    premieres_vrs: Vec<f64>,
    /// Surveillance des bases : événements (mise de côté, retour…), et époques refusées parce
    /// que la zone contenait une base mise de côté.
    alertes_bases: u64,
    ecartees: u64,
}

struct Ligne {
    cible: String,
    proche: String,
    km: f64,
    epoque_sinex: String,
    note: String,
    creneaux: usize,
    compte: Compte,
}

struct Options {
    reseau: String,
    jour: String,
    donnees: PathBuf,
    creneaux_h: Vec<f64>,
    heures: f64,
    json: Option<PathBuf>,
    /// Fichier des époques fixées : fermeture, gradient, erreur d'interpolation.
    sonde: Option<PathBuf>,
}

pub fn lancer(args: &[String]) -> ExitCode {
    match executer(args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("gnss-vrs : {e}");
            ExitCode::from(1)
        }
    }
}

fn executer(args: &[String]) -> Result<(), String> {
    let opt = lire_options(args)?;
    let reseau = RESEAUX
        .iter()
        .find(|r| r.nom == opt.reseau)
        .ok_or_else(|| {
            format!(
                "réseau inconnu : {} (toulouse, marseille, rgp, rgp9)",
                opt.reseau
            )
        })?;
    let jour = opt.donnees.join(&opt.jour);
    let atx = charger_atx(&opt.donnees.join("igs20.atx"))?;
    let mut nav = NavStore::default();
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
        return Err(format!(
            "{} : pas de rgp.snx (le jour 2026-299 n'a pas de solution quotidienne publiée)",
            opt.jour
        ));
    }
    let mut stations = Vec::new();
    for nom in reseau.stations {
        stations.push(charger_station(&jour, nom, &publies, &atx)?);
    }
    let mut lignes = Vec::new();
    let mut journal = Vec::new();
    for i in 0..stations.len() {
        eprintln!(
            "{} {} : {} retirée, {} stations restent",
            opt.reseau,
            opt.jour,
            stations[i].nom,
            stations.len() - 1
        );
        lignes.push(une_cible(&stations, i, &nav, &opt, &mut journal)?);
    }
    afficher(&opt, &lignes);
    if let Some(chemin) = &opt.sonde {
        let mut texte = String::from(
            "cible,sod,haut_mm,plan_mm,fausse,n_sat,ferm_max_mm,ferm_rms_mm,grad_mm_km,err_rms_mm,nd_max_mm,nd_err_mm,el_min,pire_sat,pire_el,pire_err_mm,echecs\n",
        );
        for ligne in &journal {
            texte.push_str(ligne);
            texte.push('\n');
        }
        fs::write(chemin, texte).map_err(|e| format!("{} : {e}", chemin.display()))?;
    }
    if let Some(chemin) = &opt.json {
        fs::write(chemin, json(&opt, &lignes))
            .map_err(|e| format!("{} : {e}", chemin.display()))?;
    }
    Ok(())
}

fn une_cible(
    stations: &[Station],
    cible_i: usize,
    nav: &NavStore,
    opt: &Options,
    journal: &mut Vec<String>,
) -> Result<Ligne, String> {
    let cible = &stations[cible_i];
    let mut autres: Vec<&Station> = Vec::new();
    let mut proche_i = 0usize;
    let mut proche_m = f64::MAX;
    for (k, s) in stations.iter().enumerate() {
        if k == cible_i {
            continue;
        }
        let d = norm(&sub(&s.marqueur, &cible.marqueur));
        if d < proche_m {
            proche_m = d;
            proche_i = autres.len();
        }
        autres.push(s);
    }
    let proche = autres[proche_i];
    let mut compte = Compte::nouveau();
    compte.antennes = cible.antenne.is_some() && autres.iter().all(|s| s.antenne.is_some());
    let mut notes = Notes {
        lignes: journal,
        actif: opt.sonde.is_some(),
    };
    for debut_h in &opt.creneaux_h {
        let part = un_creneau(
            &autres, proche_i, cible, nav, *debut_h, opt.heures, &mut notes,
        );
        if let Some(t) = part.proche.premiere_s {
            compte.premieres_proche.push(t);
        }
        if let Some(t) = part.vrs.premiere_s {
            compte.premieres_vrs.push(t);
        }
        compte.ajouter(&part);
    }
    let mut note = cible.note.clone();
    if !compte.antennes {
        note.push_str(" ; calibration d'antenne incomplète, aucune n'est appliquée");
    }
    if compte.ancre_change > 0 {
        note.push_str(&format!(
            " ; l'ancrage de la synthèse a changé {} fois",
            compte.ancre_change
        ));
    }
    Ok(Ligne {
        cible: cible.nom.clone(),
        proche: proche.nom.clone(),
        km: proche_m / 1000.0,
        epoque_sinex: cible.epoque_sinex.clone(),
        note,
        creneaux: opt.creneaux_h.len(),
        compte,
    })
}

struct Notes<'a> {
    lignes: &'a mut Vec<String>,
    actif: bool,
}

fn un_creneau(
    autres: &[&Station],
    proche_i: usize,
    cible: &Station,
    nav: &NavStore,
    debut_h: f64,
    heures: f64,
    notes: &mut Notes<'_>,
) -> Compte {
    let debut = (debut_h * 3600.0).round() as i64;
    let fin = ((debut_h + heures) * 3600.0).round() as i64;
    let mut compte = Compte::nouveau();
    let mut coeur = coeur_de(autres);
    if compte.code_l2.is_empty() {
        compte.code_l2 = decrire_l2(&coeur, autres);
    }
    let marqueurs: Vec<V3> = autres.iter().map(|s| s.arp).collect();
    let Some(plan) = Plan::du_reseau(&marqueurs) else {
        return compte;
    };
    let coords: Vec<(f64, f64)> = marqueurs.iter().map(|m| plan.projeter(m)).collect();
    let (est, nord) = plan.projeter(&cible.arp);
    let (cfg_proche, _) = reglage(autres[proche_i], cible);
    let mut ligne_proche = Baseline::new(cfg_proche, autres[proche_i].arp);
    let mut ligne_vrs: Option<Baseline> = None;
    let mut verite = if notes.actif {
        let mut tous = autres.to_vec();
        tous.push(cible);
        Some(coeur_de(&tous))
    } else {
        None
    };
    let mut surveillance = SurveillanceBases::new(autres.len(), ReglagesBases::default());
    let mut ancre: Option<usize> = None;
    let mut t0: Option<Epoch> = None;
    let mut triangle_i: Option<usize> = None;
    let mut poids = [0.0; 3];
    let mut n_corrige = [0_u64; 5];
    let mut sommes_mes = [0_u64; 3];
    let mut sommes_fer = [0_u64; 3];
    let mut n_vu = 0_u64;
    for (cle, i_cible) in &cible.index {
        let sod = cle.rem_euclid(DAY_S);
        if sod < debut || sod >= fin {
            continue;
        }
        let obs_cible = &cible.epochs[*i_cible];
        let depart = *t0.get_or_insert(obs_cible.t);
        compte.epoques += 1;
        let bases: Vec<Option<&EpochObs>> = autres.iter().map(|s| s.a(*cle)).collect();
        if let Some(obs_p) = bases[proche_i] {
            if let Ok(sol) = ligne_proche.process_pair(obs_p, obs_cible, nav) {
                noter(&sol, cible.arp, &mut compte.proche, depart);
            }
        }
        let ep = coeur.process(obs_cible.t, &bases, nav);
        for e in surveillance.noter(&coeur, &ep, nav, obs_cible.t) {
            compte.alertes_bases += 1;
            eprintln!(
                "{} : surveillance des bases, {sod} s du jour : {e:?}",
                cible.nom
            );
        }
        let ep_v = verite.as_mut().map(|v| {
            let mut bases_v = bases.clone();
            bases_v.push(Some(obs_cible));
            v.process(obs_cible.t, &bases_v, nav)
        });
        let demande = Demande {
            nav,
            coords: &coords,
            est_m: est,
            nord_m: nord,
            position: cible.arp,
            bases: &bases,
            station_id: 1,
            hauteur_antenne_m: None,
            methode: Methode::Lineaire,
        };
        match juger(&coeur, &ep, &demande) {
            Some(decision) => {
                let q = decision.qualite();
                if q.sigma_tropo_m > compte.sigma_tropo_m {
                    compte.sigma_tropo_m = q.sigma_tropo_m;
                }
                if compte.raison.is_empty() && !q.raison.is_empty() {
                    compte.raison = q.raison.clone();
                }
                if q.interieur {
                    if triangle_i.is_none() {
                        triangle_i = q.triangle;
                        poids =
                            interpoler(&coeur, &ep, est, nord, &coords, Methode::Lineaire).poids;
                    }
                    if q.ferme {
                        n_corrige[q.n_sat.min(4)] += 1;
                    }
                    if q.triangle == triangle_i {
                        if let Some(t) = q.triangle {
                            for (i, (idx, _)) in coeur.triangles[t].links.iter().enumerate() {
                                if let Some(lien) = ep.links.iter().find(|l| l.link == *idx) {
                                    sommes_mes[i] += lien.n_sats as u64;
                                    sommes_fer[i] +=
                                        lien.sats.iter().filter(|s| s.closed).count() as u64;
                                }
                            }
                            n_vu += 1;
                        }
                    }
                }
                let ecartee = q
                    .triangle
                    .and_then(|t| coeur.triangles.get(t))
                    .is_some_and(|t| surveillance.zone_ecartee(&t.stations));
                match decision {
                    Decision::Sert(_) if ecartee => compte.ecartees += 1,
                    Decision::Sert(faite) => {
                        compte.servies += 1;
                        if ancre.is_some_and(|a| a != faite.ancrage) {
                            compte.ancre_change += 1;
                        }
                        if ancre.is_none() {
                            ancre = Some(faite.ancrage);
                            compte.ancre = autres
                                .get(faite.ancrage)
                                .map(|s| s.nom.clone())
                                .unwrap_or_default();
                            let cfg = reglage_virtuelle(
                                autres.get(faite.ancrage).copied().unwrap_or(cible),
                                cible,
                            );
                            // La virtuelle est posée sur la cible : la ligne fait 0 km, et le filtre
                            // part de 1 mm. L'indicateur publie l'incertitude de la loi du moteur
                            // (plafond 5 cm dès 25 km). On ne la recopie pas : au plafond, le 12 octobre,
                            // Aix gagne 38 fausses fixations ; à 15 mm, la hauteur part dans l'autre sens
                            // sans que les fixations au-delà de 10 cm disparaissent. Le modèle d'altitude
                            // a déjà retiré le biais que ce millimètre empêchait d'absorber.
                            ligne_vrs = Some(Baseline::new(cfg, cible.arp));
                        }
                        if let Some(ligne) = ligne_vrs.as_mut() {
                            if let Ok(sol) = ligne.process_pair(&faite.epoch, obs_cible, nav) {
                                if notes.actif && sol.fixed {
                                    if let Some(texte) = decrire_fixation(FixeVu {
                                        cible: &cible.nom,
                                        sod,
                                        sol: &sol,
                                        arp: cible.arp,
                                        coeur: &coeur,
                                        ep: &ep,
                                        verite: verite.as_ref(),
                                        ep_v: ep_v.as_ref(),
                                        coords: &coords,
                                        est,
                                        nord,
                                        n_autres: autres.len(),
                                    }) {
                                        notes.lignes.push(texte);
                                    }
                                }
                                noter(&sol, cible.arp, &mut compte.vrs, depart);
                            }
                        }
                    }
                    Decision::Refuse { motif, .. } => match motif {
                        Motif::HorsDuReseau => compte.hors += 1,
                        Motif::TriangleOuvert => compte.ouvert += 1,
                        Motif::TropPeuDeSatellites => compte.peu += 1,
                    },
                }
            }
            None => compte.hors += 1,
        }
    }
    compte.n_corrige = n_corrige;
    if let Some(t) = triangle_i {
        compte.maille = decrire_maille(
            autres,
            &coeur,
            cible,
            MailleVue {
                triangle: t,
                poids,
                mes: sommes_mes,
                fer: sommes_fer,
                n: n_vu,
            },
        );
    }
    compte
}

struct MailleVue {
    triangle: usize,
    poids: [f64; 3],
    mes: [u64; 3],
    fer: [u64; 3],
    n: u64,
}

/// Triangle, poids, dénivelé interpolé et signaux des trois côtés. Sert à lire Sète et Marseille.
fn decrire_maille(autres: &[&Station], coeur: &NetCore, cible: &Station, vue: MailleVue) -> String {
    let Some(tri) = coeur.triangles.get(vue.triangle) else {
        return String::new();
    };
    let mut sommets = Vec::new();
    let mut h_bary = 0.0;
    for (i, idx) in tri.stations.iter().enumerate() {
        let Some(s) = autres.get(*idx) else {
            continue;
        };
        let h = Geodetic::from_ecef(&s.arp).h;
        h_bary += vue.poids[i] * h;
        sommets.push(format!(
            "{} {} {:.0} m ×{:.2}",
            court(&s.nom),
            s.antenne_nom,
            h,
            vue.poids[i]
        ));
    }
    let h_cible = Geodetic::from_ecef(&cible.arp).h;
    let mut cotes = Vec::new();
    for (i, (idx, _)) in tri.links.iter().enumerate() {
        let Some(lien) = coeur.links.get(*idx) else {
            continue;
        };
        let nom = |k: usize| autres.get(k).map(|s| court(&s.nom)).unwrap_or("?");
        let (mes, fer) = if vue.n > 0 {
            (
                vue.mes[i] as f64 / vue.n as f64,
                vue.fer[i] as f64 / vue.n as f64,
            )
        } else {
            (0.0, 0.0)
        };
        let sig = lien.signals();
        let sig = if sig.is_empty() { "—".into() } else { sig };
        cotes.push(format!(
            "{}–{} {:.0} km {sig} ({mes:.0} mesurés, {fer:.0} fermés)",
            nom(lien.a),
            nom(lien.b),
            lien.len_m / 1000.0
        ));
    }
    format!(
        "triangle {} ; dénivelé interpolé {:+.0} m ; {}",
        sommets.join(", "),
        h_bary - h_cible,
        cotes.join(" | ")
    )
}

fn court(nom: &str) -> &str {
    let n = nom.len().min(4);
    &nom[..n]
}

struct FixeVu<'a> {
    cible: &'a str,
    sod: i64,
    sol: &'a Solution,
    arp: V3,
    coeur: &'a NetCore,
    ep: &'a NetEpoch,
    verite: Option<&'a NetCore>,
    ep_v: Option<&'a NetEpoch>,
    coords: &'a [(f64, f64)],
    est: f64,
    nord: f64,
    n_autres: usize,
}

/// Une ligne par fixation : fermeture ionosphérique du triangle, gradient sur ses côtés,
/// et écart (double différence) entre l'ionosphère interpolée et celle de la liaison réelle
/// vers la cible, quand la cible est remise dans le réseau.
fn decrire_fixation(v: FixeVu<'_>) -> Option<String> {
    let enu = Geodetic::from_ecef(&v.arp).to_enu(&sub(&v.sol.pos, &v.arp));
    let plan = (enu[0] * enu[0] + enu[1] * enu[1]).sqrt();
    let haut = enu[2];
    let fausse = u8::from(plan > SEUIL_PLAN_M || haut.abs() > SEUIL_HAUT_M);
    let champ = interpoler(v.coeur, v.ep, v.est, v.nord, v.coords, Methode::Lineaire);
    let (ferm_max, ferm_rms, grad, nd_max) = champ
        .triangle
        .map(|t| resume_iono(v.coeur, v.ep, t, v.coords))
        .unwrap_or((0.0, 0.0, 0.0, 0.0));
    let (err_rms, nd_err, el_min, pire_sat, pire_el, pire_err, n_sat) = erreur_dd(&v, &champ);
    let echecs = champ
        .triangle
        .map(|t| v.ep.failures.iter().filter(|f| f.triangle == t).count())
        .unwrap_or(0);
    Some(format!(
        "{c},{sod},{haut:.1},{plan:.1},{fausse},{n},{ferm:.1},{frms:.1},{grad:.2},{err},{nd},{nderr},{el},{sat},{pel},{perr},{echecs}",
        c = v.cible,
        sod = v.sod,
        haut = haut * 1e3,
        plan = plan * 1e3,
        n = n_sat,
        ferm = ferm_max * 1e3,
        frms = ferm_rms * 1e3,
        grad = grad * 1e6,
        err = nombre(err_rms * 1e3),
        nd = nombre(nd_max * 1e3),
        nderr = nombre(nd_err * 1e3),
        el = nombre(el_min),
        sat = pire_sat,
        pel = nombre(pire_el),
        perr = nombre(pire_err * 1e3),
    ))
}

fn nombre(v: f64) -> String {
    if v.is_finite() {
        format!("{v:.1}")
    } else {
        String::new()
    }
}

fn resume_iono(
    coeur: &NetCore,
    ep: &NetEpoch,
    triangle: usize,
    coords: &[(f64, f64)],
) -> (f64, f64, f64, f64) {
    let erreurs = erreurs_triangle(coeur, ep, triangle);
    if erreurs.is_empty() {
        return (0.0, 0.0, 0.0, 0.0);
    }
    let mut max_f = 0.0_f64;
    let mut somme = 0.0_f64;
    let mut max_g = 0.0_f64;
    let mut max_nd = 0.0_f64;
    for e in &erreurs {
        let f = e.fermeture_iono_m.abs();
        max_f = max_f.max(f);
        max_nd = max_nd.max(e.fermeture_nondisp_m.abs());
        somme += f * f;
        let mut pos = [(0.0, 0.0, 0.0); 3];
        for (i, s) in e.sommets.iter().enumerate() {
            let c = coords.get(s.station).copied().unwrap_or((0.0, 0.0));
            pos[i] = (c.0, c.1, s.iono_m);
        }
        for i in 0..3 {
            for j in (i + 1)..3 {
                let de = pos[i].0 - pos[j].0;
                let dn = pos[i].1 - pos[j].1;
                let d = (de * de + dn * dn).sqrt();
                if d > 1000.0 {
                    max_g = max_g.max((pos[i].2 - pos[j].2).abs() / d);
                }
            }
        }
    }
    (max_f, (somme / erreurs.len() as f64).sqrt(), max_g, max_nd)
}

fn erreur_dd(v: &FixeVu<'_>, champ: &crate::Resultat) -> (f64, f64, f64, String, f64, f64, usize) {
    let vide = (
        f64::NAN,
        f64::NAN,
        f64::NAN,
        String::new(),
        f64::NAN,
        f64::NAN,
        0,
    );
    let (Some(ancre), Some(verite), Some(ep_v)) = (champ.ancrage, v.verite, v.ep_v) else {
        return vide;
    };
    let Some((lien, signe)) = verite.link_between(ancre, v.n_autres) else {
        return vide;
    };
    let Some(liaison) = ep_v.links.iter().find(|l| l.link == lien) else {
        return vide;
    };
    let mut paires = Vec::new();
    for point in &champ.satellites {
        let Some(corr) = liaison.sats.iter().find(|s| s.sat == point.sat && s.closed) else {
            continue;
        };
        let el =
            v.ep.links
                .iter()
                .find_map(|l| l.sats.iter().find(|s| s.sat == point.sat).map(|s| s.el_deg))
                .unwrap_or(corr.el_deg);
        let nd_t = signe as f64 * (corr.nondisp_m + corr.tropo_model_m);
        paires.push((
            point.iono_m,
            signe as f64 * corr.iono_m,
            point.nondisp_m,
            nd_t,
            el,
            point.sat,
        ));
    }
    if paires.len() < 2 {
        return vide;
    }
    let reference = paires
        .iter()
        .max_by(|a, b| a.4.total_cmp(&b.4))
        .copied()
        .unwrap_or(paires[0]);
    let mut somme = 0.0;
    let mut somme_nd = 0.0;
    let mut n = 0.0;
    let mut el_min = f64::MAX;
    let mut pire = 0.0_f64;
    let mut pire_sat = reference.5;
    let mut pire_el = reference.4;
    for (iono_v, iono_t, nd_v, nd_t, el, sat) in paires {
        el_min = el_min.min(el);
        if sat == reference.5 {
            continue;
        }
        let ecart = (iono_v - reference.0) - (iono_t - reference.1);
        let ecart_nd = (nd_v - reference.2) - (nd_t - reference.3);
        somme += ecart * ecart;
        somme_nd += ecart_nd * ecart_nd;
        n += 1.0;
        if ecart.abs() > pire.abs() {
            pire = ecart;
            pire_sat = sat;
            pire_el = el;
        }
    }
    if n < 1.0 {
        return vide;
    }
    (
        (somme / n).sqrt(),
        (somme_nd / n).sqrt(),
        el_min,
        format!("{pire_sat}"),
        pire_el,
        pire,
        n as usize + 1,
    )
}

fn noter(sol: &Solution, vrai: V3, mesures: &mut Mesures, depart: Epoch) {
    if !sol.fixed {
        return;
    }
    mesures.fixes += 1;
    let enu = Geodetic::from_ecef(&vrai).to_enu(&sub(&sol.pos, &vrai));
    let plan = (enu[0] * enu[0] + enu[1] * enu[1]).sqrt();
    let haut = enu[2];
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
}

/// Bandes de phase de l'en-tête (`L1C`, `L5Q` → 1, 5).
pub(crate) fn bandes_de(types: &HashMap<Sys, Vec<String>>) -> BTreeMap<Sys, BTreeSet<u8>> {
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

/// Codes de phase de l'en-tête (`L2W`, `L2X` → (GPS, 2) : W, X).
pub(crate) fn codes_de(types: &HashMap<Sys, Vec<String>>) -> BTreeMap<(Sys, u8), BTreeSet<char>> {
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

fn texte_l2(code: Option<L2Code>) -> &'static str {
    match code {
        Some(L2Code::Py) => "W",
        Some(L2Code::Civil) => "L2C",
        None => "aucun",
    }
}

/// Code du réseau, et les bases qui en prennent un autre parce qu'elles le suivent vraiment.
fn decrire_l2(coeur: &NetCore, stations: &[&Station]) -> String {
    let reseau = texte_l2(coeur.l2_plan);
    let mut ecarts = Vec::new();
    for (s, code) in stations.iter().zip(coeur.l2_stations.iter()) {
        let nom = texte_l2(*code);
        if nom != reseau {
            let court = s.nom.get(..4).unwrap_or(s.nom.as_str());
            ecarts.push(format!("{court} en {nom}"));
        }
    }
    if ecarts.is_empty() {
        reseau.to_string()
    } else {
        format!("{reseau}, sauf {}", ecarts.join(", "))
    }
}

pub(crate) fn coeur_de(stations: &[&Station]) -> NetCore {
    let mut liste = Vec::new();
    for s in stations {
        let mut st = NetStation::new(&s.nom, s.arp);
        st.antenna = s.antenne.clone();
        st.receiver = s.recepteur.clone();
        st.bands = s.bandes.clone();
        st.phase_codes = s.codes_phase.clone();
        let mut suivi = L2Tracked::default();
        for e in &s.epochs {
            suivi.add(e);
        }
        st.l2_tracked = Some(suivi);
        liste.push(st);
    }
    NetCore::new(NetConfig::default(), liste)
}

/// Réglages de la ligne de base d'un rover sur une station virtuelle ancrée sur `ancre` : la
/// station virtuelle est un point sans antenne (`synthese`, depuis le 20/11) ; seule l'antenne du
/// rover est calibrée. Le reste (code GPS L2 de l'ancrage, arc, corrélation) comme [`reglage`].
pub(crate) fn reglage_virtuelle(ancre: &Station, mobile: &Station) -> BaselineConfig {
    let (mut cfg, _) = reglage(ancre, mobile);
    cfg.ref_antenna = None;
    cfg.ppp.rcv_antenna = mobile.antenne.clone();
    cfg
}

pub(crate) fn reglage(reference: &Station, mobile: &Station) -> (BaselineConfig, bool) {
    let mut cfg = BaselineConfig::default();
    let applique = reference.antenne.is_some() && mobile.antenne.is_some();
    if applique {
        cfg.ref_antenna = reference.antenne.clone();
        cfg.ppp.rcv_antenna = mobile.antenne.clone();
    }
    cfg.avoid_gps_l2w_a = l2w_unreliable(&reference.recepteur);
    cfg.avoid_gps_l2w_b = l2w_unreliable(&mobile.recepteur);
    // Même règle que `gnss-ppp` : deux minutes d'arc avant de fixer, à toute cadence.
    // À 30 s, cinq époques durent déjà deux minutes. À 1 Hz, cinq époques n'en font que cinq.
    if let Some(ar) = cfg.ppp.ar.as_mut() {
        ar.min_arc_step_s = 30.0;
    }
    // Erreurs de mesure corrélées sur 30 s, comme dans le cœur réseau (`corr_time_s`). Avec les
    // 5 s par défaut, le filtre compte à 1 Hz six fois trop de mesures indépendantes : il devient
    // trop sûr de son flottant et l'entier le plus proche est refusé comme incohérent (93 % des
    // époques sur Sète–Agde le 12 octobre). À 30 s et au-delà, ce réglage ne change rien.
    cfg.ppp.noise_correlation_s = CORRELATION_MESURES_S;
    (cfg, applique)
}

pub(crate) fn charger_station(
    jour: &Path,
    nom: &str,
    publies: &BTreeMap<String, Publie>,
    atx: &Antex,
) -> Result<Station, String> {
    let publi = publies
        .get(&nom[..4])
        .or_else(|| publies.get(nom))
        .ok_or_else(|| format!("{nom} : absente du SINEX"))?;
    let chemin = if jour.join(format!("{nom}.crx")).is_file() {
        jour.join(format!("{nom}.crx"))
    } else {
        jour.join(format!("{nom}.rnx"))
    };
    let obs = lire_obs(&chemin)?;
    let decalage = decalage_inscrit(nom, publi.exc_haut_m, obs.header.antenna_delta_hen[0]);
    let points = placer(publi, obs.header.antenna_delta_hen, decalage)?;
    let (antenne, calibration) = calibration_de(atx, &obs.header);
    let mut index = BTreeMap::new();
    for (i, e) in obs.epochs.iter().enumerate() {
        index.insert(e.t.sec, i);
    }
    let mut note = points.note;
    if calibration != "exacte" {
        if !note.is_empty() {
            note.push_str(" ; ");
        }
        note.push_str(&format!("calibration {calibration}"));
    }
    Ok(Station {
        nom: nom.to_string(),
        marqueur: points.marqueur,
        arp: points.arp,
        antenne,
        antenne_nom: obs
            .header
            .antenna_type
            .split_whitespace()
            .collect::<Vec<_>>()
            .join(" "),
        recepteur: obs.header.receiver_type,
        bandes: bandes_de(&obs.header.obs_types),
        codes_phase: codes_de(&obs.header.obs_types),
        note,
        epoque_sinex: publi.epoque.clone(),
        epochs: obs.epochs,
        index,
    })
}

pub(crate) fn calibration_de(
    atx: &Antex,
    header: &RinexObsHeader,
) -> (Option<AntennaModel>, String) {
    match atx.receiver_or_no_radome(&header.antenna_type, &header.antenna_serial) {
        Some((modele, AntennaMatch::Exact)) => (Some(modele.clone()), "exacte".into()),
        Some((modele, AntennaMatch::NoRadome)) => (
            Some(modele.clone()),
            format!("sans radôme ({})", modele.name),
        ),
        None => (None, format!("absente ({})", header.antenna_type.trim())),
    }
}

/// Décalage vertical à appliquer au point publié. `None` si les deux fichiers s'accordent,
/// ou s'ils divergent d'une façon qui n'est pas le cas inscrit : `placer` refuse alors.
pub(crate) fn decalage_inscrit(nom: &str, exc_m: Option<f64>, h_rinex_m: f64) -> Option<f64> {
    let exc = exc_m?;
    if (exc - h_rinex_m).abs() <= TOLERANCE_HAUTEUR_M {
        return None;
    }
    if nom == "SET100FRA" && ((exc - h_rinex_m) - DECALAGE_SET1_M).abs() <= TOLERANCE_HAUTEUR_M {
        return Some(DECALAGE_SET1_M);
    }
    None
}

pub(crate) fn placer(
    publi: &Publie,
    hen: [f64; 3],
    decalage_m: Option<f64>,
) -> Result<Points, String> {
    let h = hen[0];
    let e = hen[1];
    let n = hen[2];
    let (marqueur, note) = match decalage_m {
        Some(attendu) => {
            if let Some(exc) = publi.exc_haut_m {
                let constate = exc - h;
                if (constate - attendu).abs() > TOLERANCE_HAUTEUR_M {
                    return Err(format!(
                        "décalage inscrit {attendu:+.4} m, constaté {constate:+.4} m (antenne à {exc:.4} m dans le SINEX, {h:.4} m dans le RINEX)"
                    ));
                }
            }
            (
                decaler(&publi.xyz, attendu),
                format!("repère ramené de {attendu:+.2} m (SET1, catalogue)"),
            )
        }
        None => {
            if let Some(exc) = publi.exc_haut_m {
                if (exc - h).abs() > TOLERANCE_HAUTEUR_M {
                    return Err(format!(
                        "hauteur d'antenne : {h:.4} m dans le RINEX, {exc:.4} m dans le SINEX"
                    ));
                }
            }
            (publi.xyz, String::new())
        }
    };
    let g = Geodetic::from_ecef(&marqueur);
    let (est, nord, haut) = g.enu_axes();
    let arp = add(
        &add(&add(&marqueur, &scale(&est, e)), &scale(&nord, n)),
        &scale(&haut, h),
    );
    Ok(Points {
        marqueur,
        arp,
        note,
    })
}

fn decaler(xyz: &V3, haut_m: f64) -> V3 {
    let (_, _, haut) = Geodetic::from_ecef(xyz).enu_axes();
    add(xyz, &scale(&haut, haut_m))
}

pub(crate) fn lire_obs(chemin: &Path) -> Result<gnss_engine::products::RinexObs, String> {
    let texte = lire_texte(chemin)?;
    let rnx = if texte.contains("CRINEX VERS") {
        crinex::decompress(&texte).map_err(|e| format!("{} : {e}", chemin.display()))?
    } else {
        texte
    };
    parse_rinex_obs(&rnx).map_err(|e| format!("{} : {e}", chemin.display()))
}

pub(crate) fn charger_atx(chemin: &Path) -> Result<Antex, String> {
    parse_antex(&lire_texte(chemin)?).map_err(|e| format!("{} : {e}", chemin.display()))
}

pub(crate) fn lire_texte(chemin: &Path) -> Result<String, String> {
    let octets = fs::read(chemin).map_err(|e| format!("{} : {e}", chemin.display()))?;
    Ok(String::from_utf8_lossy(&octets).into_owned())
}

pub(crate) fn lire_sinex(texte: &str) -> Result<BTreeMap<String, Publie>, String> {
    let mut publies: BTreeMap<String, Brouillon> = BTreeMap::new();
    let mut exc = BTreeMap::new();
    let mut dans = false;
    let mut bloc_exc = false;
    for ligne in texte.lines() {
        if ligne.starts_with("+SITE/ECCENTRICITY") {
            bloc_exc = true;
        } else if ligne.starts_with("-SITE/ECCENTRICITY") {
            bloc_exc = false;
        } else if bloc_exc && !ligne.starts_with('*') {
            let p: Vec<&str> = ligne.split_whitespace().collect();
            if p.len() >= 8 && p[6] == "UNE" {
                if let Ok(v) = p[7].parse::<f64>() {
                    exc.insert(p[0].to_ascii_uppercase(), v);
                }
            }
        } else if ligne.starts_with("+SOLUTION/ESTIMATE") {
            dans = true;
        } else if ligne.starts_with("-SOLUTION/ESTIMATE") {
            break;
        } else if dans && !ligne.starts_with('*') {
            let p: Vec<&str> = ligne.split_whitespace().collect();
            if p.len() >= 9 && matches!(p[1], "STAX" | "STAY" | "STAZ") {
                let Ok(valeur) = p[8].parse::<f64>() else {
                    continue;
                };
                let code = p[2].to_ascii_uppercase();
                let s = publies.entry(code).or_default();
                match p[1] {
                    "STAX" => s.xyz[0] = Some(valeur),
                    "STAY" => s.xyz[1] = Some(valeur),
                    "STAZ" => s.xyz[2] = Some(valeur),
                    _ => {}
                }
                s.epoque = p[5].to_string();
            }
        }
    }
    let mut out = BTreeMap::new();
    for (code, s) in publies {
        let (Some(x), Some(y), Some(z)) = (s.xyz[0], s.xyz[1], s.xyz[2]) else {
            continue;
        };
        out.insert(
            code.clone(),
            Publie {
                xyz: [x, y, z],
                epoque: s.epoque,
                exc_haut_m: exc.get(&code).copied(),
            },
        );
    }
    if out.is_empty() {
        return Err("SINEX sans coordonnées STAX/STAY/STAZ".into());
    }
    Ok(out)
}

#[derive(Default)]
struct Brouillon {
    xyz: [Option<f64>; 3],
    epoque: String,
}

impl Station {
    pub(crate) fn a(&self, cle: i64) -> Option<&EpochObs> {
        self.index.get(&cle).map(|i| &self.epochs[*i])
    }
}

impl Mesures {
    fn nouvelle() -> Self {
        Mesures {
            fixes: 0,
            fausses: 0,
            justes: 0,
            somme_plan: 0.0,
            somme_haut: 0.0,
            pire_plan: 0.0,
            pire_haut: 0.0,
            premiere_s: None,
        }
    }

    fn ajouter(&mut self, autre: &Mesures) {
        self.fixes += autre.fixes;
        self.fausses += autre.fausses;
        self.justes += autre.justes;
        self.somme_plan += autre.somme_plan;
        self.somme_haut += autre.somme_haut;
        if autre.pire_plan > self.pire_plan {
            self.pire_plan = autre.pire_plan;
        }
        if autre.pire_haut.abs() > self.pire_haut.abs() {
            self.pire_haut = autre.pire_haut;
        }
    }
}

impl Compte {
    fn nouveau() -> Self {
        Compte {
            epoques: 0,
            servies: 0,
            hors: 0,
            ouvert: 0,
            peu: 0,
            ancre: String::new(),
            ancre_change: 0,
            antennes: true,
            alertes_bases: 0,
            ecartees: 0,
            maille: String::new(),
            sigma_tropo_m: 0.0,
            raison: String::new(),
            code_l2: String::new(),
            n_corrige: [0; 5],
            proche: Mesures::nouvelle(),
            vrs: Mesures::nouvelle(),
            premieres_proche: Vec::new(),
            premieres_vrs: Vec::new(),
        }
    }

    fn ajouter(&mut self, autre: &Compte) {
        self.alertes_bases += autre.alertes_bases;
        self.ecartees += autre.ecartees;
        self.epoques += autre.epoques;
        self.servies += autre.servies;
        self.hors += autre.hors;
        self.ouvert += autre.ouvert;
        self.peu += autre.peu;
        self.ancre_change += autre.ancre_change;
        if self.ancre.is_empty() {
            self.ancre = autre.ancre.clone();
        }
        if self.maille.is_empty() {
            self.maille = autre.maille.clone();
        }
        if autre.sigma_tropo_m > self.sigma_tropo_m {
            self.sigma_tropo_m = autre.sigma_tropo_m;
        }
        if self.raison.is_empty() {
            self.raison = autre.raison.clone();
        }
        if self.code_l2.is_empty() {
            self.code_l2 = autre.code_l2.clone();
        }
        for (i, n) in autre.n_corrige.iter().enumerate() {
            self.n_corrige[i] += n;
        }
        self.proche.ajouter(&autre.proche);
        self.vrs.ajouter(&autre.vrs);
    }
}

fn lire_options(args: &[String]) -> Result<Options, String> {
    let mut reseau = None;
    let mut jour = None;
    let mut donnees = None;
    let mut creneaux = "8,12,16".to_string();
    let mut heures = 2.0_f64;
    let mut json = None;
    let mut sonde = None;
    let mut i = 0;
    while i < args.len() {
        let nom = args[i].as_str();
        let valeur = args
            .get(i + 1)
            .ok_or_else(|| format!("{nom} : valeur manquante"))?;
        match nom {
            "--reseau" => reseau = Some(valeur.clone()),
            "--jour" => jour = Some(valeur.clone()),
            "--donnees" => donnees = Some(PathBuf::from(valeur)),
            "--creneaux" => creneaux = valeur.clone(),
            "--heures" => {
                heures = valeur
                    .parse()
                    .map_err(|_| format!("--heures : nombre attendu, lu « {valeur} »"))?;
            }
            "--json" => json = Some(PathBuf::from(valeur)),
            "--sonde" => sonde = Some(PathBuf::from(valeur)),
            _ => return Err(format!("option inconnue : {nom}")),
        }
        i += 2;
    }
    let creneaux_h = creneaux
        .split(',')
        .filter(|s| !s.is_empty())
        .map(|s| {
            s.trim()
                .parse::<f64>()
                .map_err(|_| format!("créneau illisible : {s}"))
        })
        .collect::<Result<Vec<_>, _>>()?;
    if creneaux_h.is_empty() || creneaux_h.iter().any(|h| !(0.0..24.0).contains(h)) {
        return Err("créneaux : des heures entre 0 et 24, séparées par des virgules".into());
    }
    if !(0.0 < heures && heures <= 24.0) {
        return Err("--heures : entre 0 et 24, exclu".into());
    }
    if creneaux_h.iter().any(|h| *h + heures > 24.0) {
        return Err("un créneau dépasse minuit".into());
    }
    Ok(Options {
        reseau: reseau.ok_or("il manque --reseau")?,
        jour: jour.ok_or("il manque --jour")?,
        donnees: donnees.ok_or("il manque --donnees")?,
        creneaux_h,
        heures,
        json,
        sonde,
    })
}

fn afficher(opt: &Options, lignes: &[Ligne]) {
    let n = lignes.first().map(|l| l.creneaux).unwrap_or(0);
    let mot = if n > 1 { "créneaux" } else { "créneau" };
    println!(
        "# {} {} — {n} {mot} de {} h, statique, GPS et Galileo, masque 10°, seuil 5 cm / 10 cm",
        opt.reseau, opt.jour, opt.heures
    );
    for l in lignes {
        println!(
            "{} → {} à {:.1} km | base {} | VRS {}",
            l.cible,
            l.proche,
            l.km,
            texte_mesures(
                &l.compte.proche,
                l.compte.epoques,
                &l.compte.premieres_proche
            ),
            texte_vrs(l)
        );
        if !l.note.is_empty() {
            println!("  {}", l.note);
        }
        if !l.compte.maille.is_empty() {
            let n = l.compte.n_corrige;
            println!("  {}", l.compte.maille);
            println!("  code GPS L2 du réseau : {}", l.compte.code_l2);
            println!(
                "  troposphère annoncée {:.0} mm",
                l.compte.sigma_tropo_m * 1e3
            );
            if !l.compte.raison.is_empty() {
                println!("  {}", l.compte.raison);
            }
            println!(
                "  satellites corrigés, triangle fermé : 0 {} | 1 {} | 2 {} | 3 {} | 4 et plus {}",
                n[0], n[1], n[2], n[3], n[4]
            );
        }
    }
}

fn texte_mesures(m: &Mesures, epoques: u64, premieres: &[f64]) -> String {
    if epoques == 0 {
        return "aucune époque".into();
    }
    let taux = 100.0 * m.fixes as f64 / epoques as f64;
    let moy = if m.justes > 0 {
        format!(
            "{:.0}/{:.0} mm",
            m.somme_plan / m.justes as f64 * 1e3,
            m.somme_haut / m.justes as f64 * 1e3
        )
    } else {
        "—".into()
    };
    format!(
        "{taux:.0} % fixé, 1re {}, {} fausses, plan/haut {moy}, pire {:.0}/{:.0} mm",
        texte_premiere(premieres),
        m.fausses,
        m.pire_plan * 1e3,
        m.pire_haut * 1e3
    )
}

fn texte_vrs(l: &Ligne) -> String {
    let c = &l.compte;
    if c.epoques == 0 {
        return "aucune époque".into();
    }
    if c.servies == 0 {
        return format!(
            "non servie (hors {}, ouvert {}, peu {})",
            c.hors, c.ouvert, c.peu
        );
    }
    format!(
        "servie {}/{} (ancre {}), {} ; refus hors {} ouvert {} peu {} ; bases : {} alerte(s), {} époque(s) d'une zone mise de côté",
        c.servies,
        c.epoques,
        if c.ancre.is_empty() { "—" } else { &c.ancre },
        texte_mesures(&c.vrs, c.epoques, &c.premieres_vrs),
        c.hors,
        c.ouvert,
        c.peu,
        c.alertes_bases,
        c.ecartees
    )
}

fn texte_premiere(vals: &[f64]) -> String {
    if vals.is_empty() {
        return "jamais".into();
    }
    let mut v = vals.to_vec();
    v.sort_by(|a, b| a.total_cmp(b));
    let med = v[v.len() / 2];
    format!("{:.0} s", med)
}

fn json(opt: &Options, lignes: &[Ligne]) -> String {
    let mut s = String::from("{\n");
    s.push_str(&format!(
        "  \"reseau\": \"{}\",\n  \"jour\": \"{}\",\n  \"heures\": {},\n  \"creneaux\": [{}],\n  \"cibles\": [\n",
        opt.reseau,
        opt.jour,
        opt.heures,
        opt.creneaux_h
            .iter()
            .map(|h| format!("{h}"))
            .collect::<Vec<_>>()
            .join(", ")
    ));
    for (i, l) in lignes.iter().enumerate() {
        let virgule = if i + 1 == lignes.len() { "" } else { "," };
        s.push_str(&format!(
            "    {{\"cible\": \"{}\", \"proche\": \"{}\", \"km\": {:.3}, \"epoque_sinex\": \"{}\", \"note\": \"{}\", \"epoques\": {}, \"servies\": {}, \"hors\": {}, \"ouvert\": {}, \"peu\": {}, \"ancre\": \"{}\", \"ancre_change\": {}, \"alertes_bases\": {}, \"ecartees\": {}, {}}}{virgule}\n",
            l.cible,
            l.proche,
            l.km,
            l.epoque_sinex,
            echapper(&l.note),
            l.compte.epoques,
            l.compte.servies,
            l.compte.hors,
            l.compte.ouvert,
            l.compte.peu,
            l.compte.ancre,
            l.compte.ancre_change,
            l.compte.alertes_bases,
            l.compte.ecartees,
            json_mesures("base", &l.compte.proche, &l.compte.premieres_proche)
                + ", "
                + &json_mesures("vrs", &l.compte.vrs, &l.compte.premieres_vrs)
                + &format!(
                    ", \"n_corrige\": [{}, {}, {}, {}, {}], \"sigma_tropo_mm\": {:.1}, \"raison\": \"{}\", \"maille\": \"{}\"",
                    l.compte.n_corrige[0],
                    l.compte.n_corrige[1],
                    l.compte.n_corrige[2],
                    l.compte.n_corrige[3],
                    l.compte.n_corrige[4],
                    l.compte.sigma_tropo_m * 1e3,
                    echapper(&l.compte.raison),
                    echapper(&l.compte.maille)
                )
        ));
    }
    s.push_str("  ]\n}\n");
    s
}

fn json_mesures(prefixe: &str, m: &Mesures, premieres: &[f64]) -> String {
    let (plan, haut) = if m.justes > 0 {
        (
            format!("{:.4}", m.somme_plan / m.justes as f64 * 1e3),
            format!("{:.4}", m.somme_haut / m.justes as f64 * 1e3),
        )
    } else {
        ("null".into(), "null".into())
    };
    let prem = if premieres.is_empty() {
        "null".into()
    } else {
        let mut v = premieres.to_vec();
        v.sort_by(|a, b| a.total_cmp(b));
        format!("{:.1}", v[v.len() / 2])
    };
    format!(
        "\"{prefixe}_fixes\": {}, \"{prefixe}_fausses\": {}, \"{prefixe}_premiere_s\": {prem}, \"{prefixe}_plan_mm\": {plan}, \"{prefixe}_haut_mm\": {haut}, \"{prefixe}_pire_plan_mm\": {:.1}, \"{prefixe}_pire_haut_mm\": {:.1}",
        m.fixes,
        m.fausses,
        m.pire_plan * 1e3,
        m.pire_haut * 1e3
    )
}

fn echapper(s: &str) -> String {
    s.replace('\\', "\\\\").replace('"', "\\\"")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sinex(code: &str, xyz: V3, exc: f64) -> String {
        format!(
            "+SITE/ECCENTRICITY\n\
             *SITE PT SOLN T DATA START DATA END AXE UP NORTH EAST\n\
             {code} A 1 P 26:285:00000 26:285:86370 UNE {exc:.4} 0.0000 0.0000\n\
             -SITE/ECCENTRICITY\n\
             +SOLUTION/ESTIMATE\n\
             *INDEX TYPE CODE PT SOLN EPOCH UNIT S ESTIMATED STD\n\
             1 STAX {code} A 1 26:285:43200 m 2 {:.4} 0.001\n\
             2 STAY {code} A 1 26:285:43200 m 2 {:.4} 0.001\n\
             3 STAZ {code} A 1 26:285:43200 m 2 {:.4} 0.001\n\
             -SOLUTION/ESTIMATE\n",
            xyz[0], xyz[1], xyz[2]
        )
    }

    fn station(recepteur: &str) -> Station {
        Station {
            nom: "ESSAI0FRA".into(),
            marqueur: [4_600_000.0, 300_000.0, 4_400_000.0],
            arp: [4_600_000.0, 300_000.0, 4_400_000.0],
            antenne: None,
            antenne_nom: String::new(),
            recepteur: recepteur.into(),
            bandes: BTreeMap::new(),
            codes_phase: BTreeMap::new(),
            note: String::new(),
            epoque_sinex: String::new(),
            epochs: Vec::new(),
            index: BTreeMap::new(),
        }
    }

    /// Sur une station virtuelle (un point sans antenne), seule l'antenne du rover est calibrée ;
    /// le code GPS L2 suit toujours la base d'ancrage, dont la station reprend les mesures.
    #[test]
    fn sur_une_station_virtuelle_seul_le_rover_est_calibre() {
        let antenne = |nom: &str| gnss_engine::models::AntennaModel {
            name: nom.into(),
            ..Default::default()
        };
        let mut ancre = station("TRIMBLE NETR9");
        ancre.antenne = Some(antenne("ANCRE"));
        let mut mobile = station("SEPT POLARX5");
        mobile.antenne = Some(antenne("ROVER"));
        let cfg = reglage_virtuelle(&ancre, &mobile);
        assert!(cfg.ref_antenna.is_none());
        assert_eq!(
            cfg.ppp.rcv_antenna.as_ref().map(|a| a.name.as_str()),
            Some("ROVER")
        );
        let (base, _) = reglage(&ancre, &mobile);
        assert_eq!(cfg.avoid_gps_l2w_a, base.avoid_gps_l2w_a);
        assert_eq!(
            base.ref_antenna.as_ref().map(|a| a.name.as_str()),
            Some("ANCRE")
        );
    }

    /// Le réglage du banc compte en secondes : erreurs de mesure corrélées sur 30 s (le filtre
    /// ne se croit pas trente fois mieux renseigné à 1 Hz), et deux minutes d'arc avant de fixer.
    #[test]
    fn le_reglage_compte_en_secondes() {
        let (cfg, applique) = reglage(&station("TRIMBLE NETR9"), &station("TRIMBLE NETR9"));
        assert!(
            !applique,
            "sans calibration, aucune antenne n'est appliquée"
        );
        assert_eq!(cfg.ppp.noise_correlation_s, CORRELATION_MESURES_S);
        assert_eq!(CORRELATION_MESURES_S, 30.0);
        let ar = cfg.ppp.ar.expect("résolution des entiers active");
        assert_eq!(ar.min_arc_step_s, 30.0);
        // À 30 s d'intervalle, le gonflement vaut 1 : le banc à 30 s ne change pas.
        let gonflement = |dt: f64| (cfg.ppp.noise_correlation_s / dt).max(1.0);
        assert_eq!(gonflement(30.0), 1.0);
        assert_eq!(gonflement(60.0), 1.0);
        assert_eq!(gonflement(1.0), 30.0);
    }

    #[test]
    fn le_sinex_lit_la_notation_des_centres() {
        let texte = "\
+SOLUTION/ESTIMATE
  1021 STAX   TLSE  A    1 26:259:43185 m    1 0.462785156893007E+07 .879003E-04
  1022 STAY   TLSE  A    1 26:259:43185 m    1 0.119640071000000E+06 .100000E-03
  1023 STAZ   TLSE  A    1 26:259:43185 m    1 0.437299352600000E+07 .100000E-03
-SOLUTION/ESTIMATE
";
        let table = lire_sinex(texte).expect("sinex");
        let x = table.get("TLSE").expect("TLSE").xyz[0];
        assert!((x - 4_627_851.56893007).abs() < 1e-4, "{x}");
    }

    #[test]
    fn set1_sans_ecart_ne_deplace_pas() {
        assert!(decalage_inscrit("SET100FRA", Some(0.0), 0.0).is_none());
        assert_eq!(
            decalage_inscrit("SET100FRA", Some(0.0), 0.5),
            Some(DECALAGE_SET1_M)
        );
        assert!(decalage_inscrit("AGDE00FRA", Some(0.0), 0.5).is_none());
    }

    #[test]
    fn set1_retombe_sur_l_antenne_publiee() {
        let publie = Geodetic {
            lat: 43.4_f64.to_radians(),
            lon: 3.7_f64.to_radians(),
            h: 40.0,
        }
        .to_ecef();
        let table = lire_sinex(&sinex("SET1", publie, 0.0)).expect("sinex");
        let p = table.get("SET1").expect("SET1");
        let points = placer(p, [0.5, 0.0, 0.0], Some(DECALAGE_SET1_M)).expect("décalage");
        let h_arp = Geodetic::from_ecef(&points.arp).h;
        let h_marqueur = Geodetic::from_ecef(&points.marqueur).h;
        assert!((h_arp - 40.0).abs() < 1e-3, "arp {h_arp}");
        assert!((h_marqueur - 39.5).abs() < 1e-3, "marqueur {h_marqueur}");
        assert!(points.note.contains("SET1"));
    }

    #[test]
    fn une_hauteur_non_inscrite_bloque() {
        let publie = Geodetic {
            lat: 43.4_f64.to_radians(),
            lon: 3.7_f64.to_radians(),
            h: 40.0,
        }
        .to_ecef();
        let table = lire_sinex(&sinex("SET1", publie, 0.0)).expect("sinex");
        let p = table.get("SET1").expect("SET1");
        assert!(placer(p, [0.5, 0.0, 0.0], None).is_err());
    }

    #[test]
    fn des_hauteurs_egales_gardent_le_point_publie() {
        let publie = Geodetic {
            lat: 43.6_f64.to_radians(),
            lon: 1.5_f64.to_radians(),
            h: 200.0,
        }
        .to_ecef();
        let table = lire_sinex(&sinex("TLSE", publie, 1.053)).expect("sinex");
        let p = table.get("TLSE").expect("TLSE");
        let points = placer(p, [1.053, 0.0, 0.0], None).expect("cohérent");
        let ecart = norm(&sub(&points.marqueur, &publie));
        assert!(ecart < 1e-3, "{ecart}");
    }
}
