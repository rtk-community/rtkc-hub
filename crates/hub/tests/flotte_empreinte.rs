//! Empreinte mémoire de la flotte de rovers simulés, dans **son propre processus**.
//!
//! La mesure lit le pic de mémoire du processus entier (VmHWM) : lancée parmi les essais unitaires
//! du hub, qui tournent en parallèle dans le même processus, elle comptait aussi leur mémoire
//! (jusqu'à 195 Kio « par rover » au lieu d'environ 12). Un fichier d'essai d'intégration est
//! compilé en programme séparé : la mesure ne voit plus que la flotte et son faux caster.

use rtkc_hub::sim_flotte::faux_caster::{FauxCaster, ReglagesFauxCaster};
use rtkc_hub::sim_flotte::{executer, verifier_descripteurs, FichierFlotte};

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

/// Mille rovers contre le faux caster du même processus : mesure de l'empreinte du simulateur
/// (mémoire, processeur), extrapolée à 10 000 dans la documentation.
#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
async fn mille_rovers_empreinte() {
    // Le faux caster est dans le même processus : deux descripteurs par rover.
    let mut n = 1000usize;
    if verifier_descripteurs(2 * n as u64 + 200).is_err() {
        n = 400;
        eprintln!("limite de descripteurs trop basse : essai réduit à {n} rovers");
    }
    let c = caster(1000).await;
    let corps = format!(
        r#"
[flotte]
graine = 9
echelle_temps = 10
duree_max_s = 60
connexions_par_s = 2000
[garde]
actif = false
[[groupe]]
scenario = "tracteur"
nombre = {a}
centre = [44.0, 4.9]
rayon_km = 30
montage = "NEAR"
[[groupe]]
scenario = "voiture"
nombre = {b}
centre = [43.95, 4.8]
rayon_km = 30
montage = "VBS"
[[groupe]]
scenario = "geometre"
nombre = {b}
centre = [43.95, 4.8]
rayon_km = 20
montage = "NEAR"
"#,
        a = n / 2,
        b = n / 4
    );
    let r = executer(fichier(c.adresse.port(), &corps), false)
        .await
        .unwrap();
    let g = &r.global;
    eprintln!(
        "{n} rovers : connectés au plus fort {}, mémoire max {:?} Mo, {:?} Kio/rover (faux caster compris), processeur {:?} s sur {:.1} s",
        r.connectes_max, r.simulateur.rss_max_mo, r.simulateur.kio_par_rover, r.simulateur.cpu_s, r.duree_s
    );
    assert_eq!(g.rovers as usize, n);
    assert_eq!(g.connectes as usize, n, "{:?}", g.erreurs);
    assert!(r.connectes_max >= n * 9 / 10, "{}", r.connectes_max);
    assert!(g.premier_rtcm_ms.n as usize >= n * 9 / 10);
    // Empreinte : moins de 64 Kio par rover connecté, faux caster compris.
    let kio = r.simulateur.kio_par_rover.unwrap_or(0.0);
    assert!(kio < 64.0, "{kio} Kio par rover");
}
