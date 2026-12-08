//! Essais de la flotte contre le faux caster en mémoire (aucun réseau extérieur).

use super::faux_caster::{FauxCaster, ReglagesFauxCaster};
use super::*;
use std::sync::atomic::Ordering::Relaxed;

async fn caster(periode_ms: u64) -> FauxCaster {
    FauxCaster::demarrer(
        "127.0.0.1:0",
        ReglagesFauxCaster {
            periode_ms,
            ..Default::default()
        },
    )
    .await
    .unwrap()
}

fn fichier(port: u16, corps: &str) -> FichierFlotte {
    FichierFlotte::depuis_toml(&format!(
        "[caster]\nhote = \"127.0.0.1\"\nport = {port}\n\n{corps}"
    ))
    .unwrap()
}

const MIXTE: &str = r#"
[flotte]
graine = 7
echelle_temps = 200
duree_max_s = 900
connexions_par_s = 500
[garde]
actif = false
[[groupe]]
scenario = "geometre"
nombre = 2
centre = [43.95, 4.80]
rayon_km = 5
montage = "NEAR"
[[groupe]]
scenario = "tracteur"
nombre = 2
centre = [44.05, 4.95]
rayon_km = 5
montage = "NEAR"
gga_hz = 5
[[groupe]]
scenario = "moissonneuse"
nombre = 1
centre = [43.80, 4.60]
montage = "BASE22"
[[groupe]]
scenario = "voiture"
nombre = 2
centre = [44.20, 4.80]
montage = "VBS"
[[groupe]]
scenario = "drone"
nombre = 1
centre = [43.98, 4.85]
montage = "NEAR"
[[groupe]]
scenario = "avion"
nombre = 1
centre = [43.70, 4.45]
montage = "NEAR"
[[groupe]]
nom = "mauvais mot de passe"
scenario = "pieton"
nombre = 1
centre = [43.95, 4.80]
montage = "NEAR"
mot_de_passe = "faux"
[[groupe]]
nom = "montage inconnu"
scenario = "statique"
nombre = 1
centre = [43.95, 4.80]
montage = "NULLEPART"
"#;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn flotte_mixte_contre_faux_caster() {
    let c = caster(100).await;
    let r = executer(fichier(c.adresse.port(), MIXTE), false)
        .await
        .unwrap();
    assert_eq!(r.rovers_prevus, 11);
    assert_eq!(r.rovers_lances, 11);
    assert!(r.arret_securite.is_none());
    assert!(r.fin.starts_with("normale"), "{}", r.fin);
    let g = &r.global;
    assert_eq!(g.rovers, 11);
    assert_eq!(g.connectes, 9, "{:?}", g.erreurs);
    assert_eq!(g.jamais_connectes, 2);
    assert!(g.erreurs.get("auth_401").is_some_and(|&n| n >= 1));
    assert!(g.erreurs.get("montage_404").is_some_and(|&n| n >= 1));
    assert_eq!(g.connexion_ms.n, 9);
    assert!(g.premier_rtcm_ms.p50.is_some());
    assert!(g.age_correction_ms.p50.is_some_and(|a| a <= 1500.0));
    assert!(g.trames.get(&1005).is_some_and(|&n| n > 0));
    assert!(g.trames.get(&1074).is_some_and(|&n| n > 0));
    assert_eq!(g.crc_faux, 0);
    assert!(g.gga_envoyees > 100);
    assert!(c.stats.gga.load(Relaxed) > 100);
    // Les voitures sur VBS changent de tuile : la base virtuelle change.
    let v = &r.scenarios["voiture"];
    assert!(v.changements_base >= 1, "{v:?}");
    assert!(v.distance_km > 5.0);
    // Base fixe : jamais de bascule.
    assert_eq!(r.scenarios["moissonneuse"].changements_base, 0);
    for nom in [
        "geometre", "tracteur", "drone", "avion", "pieton", "statique",
    ] {
        assert!(r.scenarios.contains_key(nom), "{nom}");
    }
    assert!(r.simulateur.rss_max_mo.is_some());
    let md = r.markdown();
    assert!(md.contains("| voiture | 2 | 2 |"), "{md}");
    assert!(md.contains("auth_401"));
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn coupures_reproductibles_et_reconnexions_mesurees() {
    let c = caster(100).await;
    let corps = r#"
[flotte]
graine = 3
echelle_temps = 400
duree_max_s = 3600
connexions_par_s = 500
[garde]
actif = false
[[groupe]]
scenario = "voiture"
nombre = 4
centre = [43.95, 4.80]
rayon_km = 10
montage = "NEAR"
"#;
    let a = executer(fichier(c.adresse.port(), corps), false)
        .await
        .unwrap();
    let b = executer(fichier(c.adresse.port(), corps), false)
        .await
        .unwrap();
    let (va, vb) = (&a.scenarios["voiture"], &b.scenarios["voiture"]);
    assert!(va.coupures >= 1, "{va:?}");
    assert_eq!(
        (va.coupures, va.coupures_reseau, va.masques),
        (vb.coupures, vb.coupures_reseau, vb.masques)
    );
    assert!((va.distance_km - vb.distance_km).abs() < 1e-6);
    assert!((va.heures_simulees - vb.heures_simulees).abs() < 1e-6);
    // Chaque coupure réseau se termine par une reconnexion mesurée.
    assert!(va.reconnexions >= va.coupures_reseau, "{va:?}");
    if va.coupures_reseau > 0 {
        assert!(va.reconnexion_ms.p50.is_some());
    }
    // NEAR : en une heure de route, au moins une voiture change de base.
    assert!(va.changements_base >= 1, "{va:?}");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn arret_de_securite_ferme_tout_et_le_dit() {
    let c = caster(200).await;
    let corps = r#"
[flotte]
echelle_temps = 10
connexions_par_s = 1000
[garde]
actif = true
min_mem_disponible_pct = 101
max_cpu_pct = 101
periode_s = 0.5
[[groupe]]
scenario = "tracteur"
nombre = 20
centre = [44.0, 4.9]
rayon_km = 5
montage = "NEAR"
"#;
    let t0 = Instant::now();
    let r = executer(fichier(c.adresse.port(), corps), false)
        .await
        .unwrap();
    assert!(t0.elapsed() < Duration::from_secs(15));
    let raison = r.arret_securite.clone().unwrap();
    assert!(
        raison.starts_with("arrêt de sécurité : mémoire disponible"),
        "{raison}"
    );
    assert_eq!(r.fin, raison);
    assert!(r.rovers_lances <= 20);
    assert!(r.markdown().contains("arrêt de sécurité"));
    // Toutes les connexions sont refermées.
    tokio::time::sleep(Duration::from_millis(300)).await;
    assert_eq!(c.stats.actives.load(Relaxed), 0);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn paliers_de_charge() {
    let c = caster(100).await;
    let corps = r#"
[flotte]
echelle_temps = 20
connexions_par_s = 1000
paliers = [3, 8, 50]
palier_duree_s = 1.0
[garde]
actif = false
[[groupe]]
scenario = "tracteur"
nombre = 5
centre = [44.0, 4.9]
montage = "NEAR"
[[groupe]]
scenario = "voiture"
nombre = 5
centre = [44.0, 4.9]
montage = "VBS"
"#;
    let r = executer(fichier(c.adresse.port(), corps), false)
        .await
        .unwrap();
    assert_eq!(r.fin, "fin des paliers");
    assert!(r.arret_securite.is_none());
    let cibles: Vec<usize> = r.paliers.iter().map(|p| p.cible).collect();
    assert_eq!(cibles, vec![3, 8, 10]);
    for p in &r.paliers {
        assert_eq!(p.lances, p.cible);
        assert!(p.connectes <= p.cible);
        assert!(p.octets_par_s > 0.0);
    }
    // Une reconnexion volontaire peut tomber pendant la lecture : marge d'un ou deux rovers.
    assert!(r.paliers[2].connectes >= 8, "{:?}", r.paliers[2]);
    assert!(r.connectes_a_l_arret >= 8);
    assert!(r.paliers[1].connexion_ms.n >= 5);
    assert!(r.markdown().contains("## Paliers"));
}

/// Arrêt de sécurité pendant un palier : la ligne du palier donne les rovers connectés au moment
/// de l'arrêt (la capacité mesurée), pas ceux qui restent pendant la fermeture. Essai de charge
/// du vrai caster (10/11) : « 500 rovers, 97 connectés » alors que les 500 tenaient.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn arret_pendant_un_palier_garde_les_connectes() {
    let c = caster(100).await;
    // Seuil de processeur négatif : la garde se déclenche à coup sûr après la fenêtre (1 s),
    // pendant que le premier palier (6 rovers) est tenu.
    let corps = r#"
[flotte]
echelle_temps = 1
connexions_par_s = 1000
paliers = [6, 12]
palier_duree_s = 30
[garde]
actif = true
max_cpu_pct = -1
fenetre_cpu_s = 1
periode_s = 0.2
[[groupe]]
scenario = "statique"
nombre = 12
centre = [44.0, 4.9]
montage = "NEAR"
"#;
    let t0 = Instant::now();
    let r = executer(fichier(c.adresse.port(), corps), false)
        .await
        .unwrap();
    assert!(t0.elapsed() < Duration::from_secs(15));
    assert!(r.arret_securite.is_some());
    assert_eq!(r.paliers.len(), 1, "{:?}", r.paliers);
    assert_eq!(r.connectes_a_l_arret, 6);
    assert_eq!(r.paliers[0].connectes, 6, "{:?}", r.paliers[0]);
}
