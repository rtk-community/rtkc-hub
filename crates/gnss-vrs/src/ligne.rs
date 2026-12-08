//! Diagnostic d'une ligne de base : pourquoi l'entier n'est pas fixé, époque par époque.
//!
//! `gnss-vrs ligne --donnees DOSSIER --jour AAAA-JJJ --reseau NOM --base AGDE --mobile SET1`
//! rejoue une seule ligne de base avec le réglage du banc (`preuve::reglage`) et compte chaque
//! époque dans une case : fixée juste, fixée fausse, ou la cause du refus donnée par le moteur.
//!
//! Options d'essai, pour comparer les cadences sur les mêmes mesures :
//! - `--pas S` ne garde qu'une époque toutes les S secondes ;
//! - `--correlation-s S` remplace le temps de corrélation des erreurs de mesure du filtre ;
//! - `--arc-s S` remplace la durée d'arc exigée avant de fixer (par époque comptée) ;
//! - `--fixer-pas S` ne note comme fixées que les tentatives des secondes multiples de S
//!   (les autres époques gardent le dernier état : flottant mis à jour à chaque époque) ;
//! - `--csv FICHIER` écrit une ligne par époque.

use std::collections::BTreeMap;
use std::io::Write;
use std::path::PathBuf;
use std::process::ExitCode;

use gnss_engine::ar::ArRefusal;
use gnss_engine::baseline::Baseline;
use gnss_engine::eph::NavStore;
use gnss_engine::models::{sub, Geodetic};
use gnss_engine::products::parse_rinex_nav;
use gnss_engine::time::DAY_S;

use crate::preuve::{
    charger_atx, charger_station, lire_sinex, lire_texte, reglage, RESEAUX, SEUIL_HAUT_M,
    SEUIL_PLAN_M,
};

pub fn lancer(args: &[String]) -> ExitCode {
    match executer(args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("gnss-vrs ligne : {e}");
            ExitCode::from(1)
        }
    }
}

fn options(args: &[String]) -> Result<BTreeMap<String, String>, String> {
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
    Ok(m)
}

fn nombre(o: &BTreeMap<String, String>, cle: &str) -> Result<Option<f64>, String> {
    match o.get(cle) {
        None => Ok(None),
        Some(v) => v
            .parse::<f64>()
            .map(Some)
            .map_err(|_| format!("--{cle} : nombre attendu, lu « {v} »")),
    }
}

/// Nom court de la cause, stable pour les tableaux.
fn cause(r: &ArRefusal) -> &'static str {
    match r {
        ArRefusal::NoPhaseBias => "pas de biais de phase",
        ArRefusal::TooFewCandidates { .. } => {
            "trop peu de candidats (arc court, élévation, variance)"
        }
        ArRefusal::Numerical => "covariance non définie",
        ArRefusal::SearchIncomplete => "recherche interrompue",
        ArRefusal::SingleCandidate => "un seul candidat",
        ArRefusal::SuccessRate { .. } => "taux de réussite insuffisant",
        ArRefusal::Ratio { .. } => "test du ratio refusé",
        ArRefusal::Inconsistent { .. } => "flottant incohérent avec l'entier",
        ArRefusal::Residual { .. } => "résidu de phase après fixation",
        ArRefusal::PositionNotFixed { .. } => "fixation partielle, position non déterminée",
        ArRefusal::PositionImprecise { .. } => "entiers validés, géométrie trop faible",
        ArRefusal::HoldReleased { .. } => "maintien contredit, retour arrière",
    }
}

fn executer(args: &[String]) -> Result<(), String> {
    let o = options(args)?;
    let requis = |cle: &str| o.get(cle).ok_or_else(|| format!("--{cle} manquant"));
    let donnees = PathBuf::from(requis("donnees")?);
    let jour = donnees.join(requis("jour")?);
    let reseau_nom = o.get("reseau").map(String::as_str).unwrap_or("rgp9");
    let reseau = RESEAUX
        .iter()
        .find(|r| r.nom == reseau_nom)
        .ok_or_else(|| format!("réseau inconnu : {reseau_nom}"))?;
    let complet = |court: &str| {
        reseau
            .stations
            .iter()
            .copied()
            .find(|s| *s == court || s.get(..4) == Some(court))
            .ok_or_else(|| format!("{court} : station absente du réseau"))
    };
    let debut = (nombre(&o, "debut-h")?.unwrap_or(8.0) * 3600.0).round() as i64;
    let fin = debut + (nombre(&o, "heures")?.unwrap_or(2.0) * 3600.0).round() as i64;
    let pas = nombre(&o, "pas")?
        .map(|p| p.round() as i64)
        .filter(|p| *p > 1);
    let fixer_pas = nombre(&o, "fixer-pas")?
        .map(|p| p.round() as i64)
        .filter(|p| *p > 1);

    let atx = charger_atx(&donnees.join("igs20.atx"))?;
    let mut nav = NavStore::default();
    parse_rinex_nav(&lire_texte(&jour.join("nav.rnx"))?, &mut nav)
        .map_err(|e| format!("navigation : {e}"))?;
    let publies = lire_sinex(&lire_texte(&jour.join("rgp.snx"))?)?;
    let base = charger_station(&jour, complet(requis("base")?)?, &publies, &atx)?;
    let mobile = charger_station(&jour, complet(requis("mobile")?)?, &publies, &atx)?;

    let (mut cfg, _) = reglage(&base, &mobile);
    if let Some(c) = nombre(&o, "correlation-s")? {
        cfg.ppp.noise_correlation_s = c;
    }
    if let (Some(a), Some(ar)) = (nombre(&o, "arc-s")?, cfg.ppp.ar.as_mut()) {
        ar.min_arc_step_s = a;
    }
    let correlation = cfg.ppp.noise_correlation_s;
    let mut ligne = Baseline::new(cfg, base.arp);
    let mut csv = match o.get("csv") {
        Some(chemin) => {
            let mut f = std::fs::File::create(chemin).map_err(|e| format!("{chemin} : {e}"))?;
            let _ = writeln!(
                f,
                "sod,etat,plan_mm,haut_mm,n_sat,n_rejetes,ratio,candidats,fixes,taux_reussite"
            );
            Some(f)
        }
        None => None,
    };

    let mut cases: BTreeMap<&'static str, u64> = BTreeMap::new();
    let (mut epoques, mut sans_base, mut fausses) = (0u64, 0u64, 0u64);
    let (mut somme_plan, mut somme_haut, mut justes) = (0.0, 0.0, 0u64);
    let mut premiere: Option<i64> = None;
    let mut ratios_refuses: Vec<f64> = Vec::new();
    let mut candidats: Vec<f64> = Vec::new();
    let mut rejets = 0u64;
    let vrai = Geodetic::from_ecef(&mobile.arp);
    for (cle, i) in &mobile.index {
        let sod = cle.rem_euclid(DAY_S);
        if sod < debut || sod >= fin || pas.is_some_and(|p| sod % p != 0) {
            continue;
        }
        epoques += 1;
        let Some(obs_base) = base.a(*cle) else {
            sans_base += 1;
            continue;
        };
        let obs = &mobile.epochs[*i];
        let etat: &'static str;
        let mut ligne_csv = String::new();
        match ligne.process_pair(obs_base, obs, &nav) {
            Ok(sol) => {
                rejets += sol.n_rejected as u64;
                let enu = vrai.to_enu(&sub(&sol.pos, &mobile.arp));
                let plan = (enu[0] * enu[0] + enu[1] * enu[1]).sqrt();
                let haut = enu[2];
                let compte = fixer_pas.is_none_or(|p| sod % p == 0);
                if let Some(ar) = &sol.ar {
                    candidats.push(ar.n_candidates as f64);
                }
                if sol.fixed && compte {
                    if plan > SEUIL_PLAN_M || haut.abs() > SEUIL_HAUT_M {
                        fausses += 1;
                        etat = "fixée fausse";
                    } else {
                        justes += 1;
                        somme_plan += plan;
                        somme_haut += haut;
                        etat = "fixée juste";
                    }
                    premiere.get_or_insert(sod - debut);
                } else if sol.fixed {
                    etat = "fixée hors du pas de fixation";
                } else {
                    etat = match sol.ar.as_ref().and_then(|a| a.refusal.as_ref()) {
                        Some(r) => {
                            if let ArRefusal::Ratio { ratio, .. } = r {
                                ratios_refuses.push(*ratio);
                            }
                            cause(r)
                        }
                        None => "aucune tentative",
                    };
                }
                let ar = sol.ar.as_ref();
                ligne_csv = format!(
                    "{:.1},{:.1},{},{},{:.2},{},{},{:.4}",
                    plan * 1000.0,
                    haut * 1000.0,
                    sol.n_sat,
                    sol.n_rejected,
                    sol.ratio,
                    ar.map(|a| a.n_candidates).unwrap_or(0),
                    ar.map(|a| a.n_fixed).unwrap_or(0),
                    ar.map(|a| a.success_rate).unwrap_or(0.0),
                );
            }
            Err(_) => etat = "calcul impossible",
        }
        *cases.entry(etat).or_default() += 1;
        if let Some(f) = csv.as_mut() {
            let _ = writeln!(f, "{sod},{etat},{ligne_csv}");
        }
    }

    let moyenne = |v: &[f64]| {
        if v.is_empty() {
            f64::NAN
        } else {
            v.iter().sum::<f64>() / v.len() as f64
        }
    };
    ratios_refuses.sort_by(|a, b| a.total_cmp(b));
    let mediane = ratios_refuses
        .get(ratios_refuses.len() / 2)
        .copied()
        .unwrap_or(f64::NAN);
    println!(
        "# {} → {}, {} époques{}, corrélation {} s",
        base.nom,
        mobile.nom,
        epoques,
        pas.map(|p| format!(" (une toutes les {p} s)"))
            .unwrap_or_default(),
        correlation
    );
    let mut liste: Vec<(&&str, &u64)> = cases.iter().collect();
    liste.sort_by(|a, b| b.1.cmp(a.1));
    for (etat, n) in liste {
        println!(
            "{:>7} ({:>5.1} %)  {}",
            n,
            100.0 * *n as f64 / epoques.max(1) as f64,
            etat
        );
    }
    if sans_base > 0 {
        println!("{sans_base:>7}            sans mesure de la base");
    }
    println!(
        "fixées justes {justes} ({:.1} %), fausses {fausses}, 1re fixation {}, plan/haut {:.0}/{:.0} mm",
        100.0 * justes as f64 / epoques.max(1) as f64,
        premiere.map(|s| format!("{s} s")).unwrap_or_else(|| "jamais".into()),
        somme_plan / justes.max(1) as f64 * 1000.0,
        somme_haut / justes.max(1) as f64 * 1000.0,
    );
    println!(
        "candidats par époque {:.1} ; ratio médian des refus {:.2} ; mesures rejetées par époque {:.2}",
        moyenne(&candidats),
        mediane,
        rejets as f64 / epoques.max(1) as f64
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn causes_et_options() {
        let args: Vec<String> = ["--base", "AGDE", "--pas", "30"]
            .iter()
            .map(|s| s.to_string())
            .collect();
        let o = options(&args).expect("options");
        assert_eq!(nombre(&o, "pas"), Ok(Some(30.0)));
        assert_eq!(nombre(&o, "correlation-s"), Ok(None));
        assert!(options(&["base".to_string()]).is_err());
        assert!(nombre(
            &options(&["--pas".into(), "x".into()]).expect("options"),
            "pas"
        )
        .is_err());
        // Les deux causes qui séparent le 1 Hz du 30 s ont chacune leur case.
        let incoherent = ArRefusal::Inconsistent {
            distance: 9.0,
            threshold: 3.0,
            n: 12,
            sat: None,
        };
        let ratio = ArRefusal::Ratio {
            ratio: 1.7,
            threshold: 3.0,
        };
        assert_ne!(cause(&incoherent), cause(&ratio));
    }
}
