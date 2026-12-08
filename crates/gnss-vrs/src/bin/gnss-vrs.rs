//! Service VRS au contrat du caster, le même que vbsd. Il ne remplace pas vbsd : rien n'est
//! branché au caster, et l'écoute reste celle qu'on lui donne (en pratique, la machine locale).
//!
//! `gnss-vrs ecoute 127.0.0.1:2102` répond 404 (règle VIDE) tant qu'aucune époque n'est en mémoire.
//! `gnss-vrs simule 127.0.0.1:2102` sert un triangle simulé, pour voir le contrat. Pas le réseau réel.
//! Les deux prennent `--etat-service FICHIER [--etat-cadence-s S]` après l'adresse : l'état du
//! moteur pour le hub (contrat 22).

use std::process::ExitCode;
use std::sync::{Arc, RwLock};

use gnss_vrs::etat_service::Ecrivain;
use gnss_vrs::preuve;
use gnss_vrs::service::{ecouter_avec_etat, reseau_triangle, Memoire};

fn main() -> ExitCode {
    let mut args = std::env::args().skip(1);
    let commande = args.next();
    if commande.as_deref() == Some("preuve") {
        let reste: Vec<String> = args.collect();
        return preuve::lancer(&reste);
    }
    if commande.as_deref() == Some("repetition") {
        let reste: Vec<String> = args.collect();
        return gnss_vrs::repetition::lancer(&reste);
    }
    if commande.as_deref() == Some("tuiles") {
        let reste: Vec<String> = args.collect();
        return gnss_vrs::tuiles::banc::lancer(&reste);
    }
    if commande.as_deref() == Some("humide") {
        let reste: Vec<String> = args.collect();
        return gnss_vrs::humide::lancer(&reste);
    }
    if commande.as_deref() == Some("ligne") {
        let reste: Vec<String> = args.collect();
        return gnss_vrs::ligne::lancer(&reste);
    }
    let adresse = args.next();
    let reste: Vec<String> = args.collect();
    let ecrivain = match Ecrivain::lire_ligne(&reste) {
        Ok(e) => e,
        Err(e) => {
            eprintln!("gnss-vrs : {e}");
            return ExitCode::from(2);
        }
    };
    match (commande.as_deref(), adresse.as_deref()) {
        (Some("ecoute"), Some(adresse)) => {
            eprintln!(
                "mémoire vide : toute position répond 404, règle VIDE. vbsd n'est pas remplacé."
            );
            let memoire = Arc::new(RwLock::new(None));
            if let Err(e) = ecouter_avec_etat(adresse, memoire, ecrivain) {
                eprintln!("gnss-vrs : {e}");
                return ExitCode::from(1);
            }
        }
        (Some("simule"), Some(adresse)) => {
            let Some(exemple) = reseau_triangle() else {
                eprintln!("le triangle simulé n'a rien pu servir");
                return ExitCode::from(1);
            };
            eprintln!(
                "triangle simulé, rover de démonstration {:.5} {:.5}. vbsd n'est pas remplacé.",
                exemple.lat_deg, exemple.lon_deg
            );
            let memoire: Arc<RwLock<Option<Memoire>>> =
                Arc::new(RwLock::new(Some(exemple.memoire)));
            if let Err(e) = ecouter_avec_etat(adresse, memoire, ecrivain) {
                eprintln!("gnss-vrs : {e}");
                return ExitCode::from(1);
            }
        }
        _ => {
            eprintln!(
                "usage : gnss-vrs ecoute|simule ADRESSE [--etat-service FICHIER [--etat-cadence-s S]] | gnss-vrs preuve --reseau NOM --jour AAAA-JJJ --donnees DOSSIER | gnss-vrs repetition rejeu|reseau|mobile --cle valeur… | gnss-vrs tuiles fabrique|parcours|charge --cle valeur…"
            );
            return ExitCode::from(2);
        }
    }
    ExitCode::SUCCESS
}
