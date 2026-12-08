//! Jeux de données du banc des commandes de gnss-vrs (lot 3b) : des « jours publics » simulés,
//! écrits comme le catalogue que lisent `gnss-vrs ligne`, `humide` et `preuve` (un dossier par
//! jour avec un RINEX ou un CRINEX par station, `nav.rnx`, `rgp.snx`, `epn.snx`, et
//! `igs20.atx` à la racine), puis des jours altérés pour les chemins d'erreur.
//!
//! `gv-jeux DOSSIER [--duree-s S] [--pas-s S]` : aucune donnée extérieure, tout est simulé par
//! `gnss_engine::simnet` (graine fixe) ; deux exécutions écrivent les mêmes octets.

use std::fs;
use std::path::Path;

use gnss_engine::crinex;
use gnss_engine::models::Geodetic;
use gnss_engine::products::{write_rinex_nav_dated, write_rinex_obs_dated, RinexObsHeader, RinexVersion};
use gnss_engine::sim::SimConfig;
use gnss_engine::simatmo::IonoRays;
use gnss_engine::simnet::{self, NetReceiver, NetworkConfig};
use gnss_engine::time::Epoch;
use gnss_vrs::temoin::deplacer_antenne;

const ATX: &str = "     1.4            M                                       ANTEX VERSION / SYST
                                                            END OF HEADER
                                                            START OF ANTENNA
TRM59800.00     NONE                                        TYPE / SERIAL NO
     0.0                                                    DAZI
     0.0  90.0   5.0                                        ZEN1 / ZEN2 / DZEN
   G01                                                      START OF FREQUENCY
      1.20     -0.80     66.40                              NORTH / EAST / UP
   NOAZI    0.00   -0.20   -0.70   -1.30   -1.90   -2.40   -2.70   -2.80   -2.60   -2.20   -1.50   -0.70    0.20    1.10    1.90    2.50    2.80    2.70    2.20
   G01                                                      END OF FREQUENCY
   G02                                                      START OF FREQUENCY
      0.40      1.10     57.70                              NORTH / EAST / UP
   NOAZI    0.00   -0.10   -0.30   -0.60   -0.90   -1.20   -1.40   -1.50   -1.40   -1.10   -0.60    0.00    0.70    1.40    2.00    2.40    2.50    2.30    1.80
   G02                                                      END OF FREQUENCY
                                                            END OF ANTENNA
                                                            START OF ANTENNA
LEIAR25.R3      NONE                                        TYPE / SERIAL NO
     0.0                                                    DAZI
     0.0  90.0   5.0                                        ZEN1 / ZEN2 / DZEN
   G01                                                      START OF FREQUENCY
      0.90      0.30    155.10                              NORTH / EAST / UP
   NOAZI    0.00   -0.30   -0.90   -1.50   -2.00   -2.40   -2.60   -2.60   -2.30   -1.80   -1.10   -0.30    0.60    1.40    2.10    2.60    2.80    2.60    2.00
   G01                                                      END OF FREQUENCY
   G02                                                      START OF FREQUENCY
      0.10      0.60    157.80                              NORTH / EAST / UP
   NOAZI    0.00   -0.10   -0.40   -0.80   -1.10   -1.40   -1.60   -1.60   -1.40   -1.00   -0.50    0.10    0.80    1.50    2.10    2.50    2.60    2.40    1.90
   G02                                                      END OF FREQUENCY
   E01                                                      START OF FREQUENCY
      0.90      0.30    155.00                              NORTH / EAST / UP
   NOAZI    0.00   -0.30   -0.90   -1.50   -2.00   -2.40   -2.60   -2.60   -2.30   -1.80   -1.10   -0.30    0.60    1.40    2.10    2.60    2.80    2.60    2.00
   E01                                                      END OF FREQUENCY
   E05                                                      START OF FREQUENCY
      0.20      0.50    158.40                              NORTH / EAST / UP
   NOAZI    0.00   -0.10   -0.40   -0.80   -1.10   -1.40   -1.60   -1.60   -1.40   -1.00   -0.50    0.10    0.80    1.50    2.10    2.50    2.60    2.40    1.90
   E05                                                      END OF FREQUENCY
                                                            END OF ANTENNA
";

/// Une station du catalogue simulé : nom complet, position, hauteur d'antenne du RINEX,
/// excentricité publiée (SINEX), antenne, récepteur, CRINEX ou non.
struct Def {
    nom: &'static str,
    lat: f64,
    lon: f64,
    h: f64,
    arp_h: f64,
    exc: Option<f64>,
    antenne: &'static str,
    recepteur: &'static str,
    crx: bool,
}

const fn d(
    nom: &'static str,
    lat: f64,
    lon: f64,
    h: f64,
    arp_h: f64,
    exc: Option<f64>,
    antenne: &'static str,
    recepteur: &'static str,
    crx: bool,
) -> Def {
    Def { nom, lat, lon, h, arp_h, exc, antenne, recepteur, crx }
}

const RGP: &[Def] = &[
    d("AGDE00FRA", 43.296, 3.466, 12.0, 0.1, Some(0.1), "TRM59800.00     NONE", "TRIMBLE NETR9", true),
    // SET1 : le SINEX publie l'antenne (excentricité nulle), le RINEX 0,50 m (cas inscrit).
    d("SET100FRA", 43.398, 3.697, 60.0, 0.5, Some(0.0), "LEIAR25.R3      LEIT", "LEICA GR50", false),
    d("MTP200FRA", 43.637, 3.865, 52.0, 0.0, Some(0.0), "TRM59800.00     NONE", "SEPT POLARX5", false),
    d("STMR00FRA", 43.640, 4.810, 22.0, 0.0, None, "LEIAR25.R3      NONE", "TRIMBLE ALLOY", true),
    d("PALI00FRA", 43.530, 3.930, 6.0, 0.0, Some(0.0), "TRM59800.00     NONE", "TRIMBLE NETR9", false),
    d("MARS00FRA", 43.279, 5.354, 61.0, 0.0, Some(0.0), "TRM59800.00     NONE", "SEPT POLARX5", false),
    d("EXL200FRA", 43.700, 5.100, 300.0, 0.0, Some(0.0), "ESSAI INCONNUE  NONE", "LEICA GR50", false),
    d("AXPV00FRA", 43.490, 5.330, 205.0, 0.0, Some(0.0), "TRM59800.00     NONE", "TRIMBLE NETR9", false),
    d("MICH00FRA", 43.920, 5.720, 600.0, 0.0, Some(0.0), "LEIAR25.R3      NONE", "SEPT POLARX5", true),
    d("TLTG00FRA", 43.500, 2.700, 300.0, 0.0, Some(0.0), "TRM59800.00     NONE", "TRIMBLE NETR9", false),
    d("PARD00FRA", 43.480, 2.970, 500.0, 0.0, Some(0.0), "TRM59800.00     NONE", "LEICA GR50", false),
];

const EPN: &[Def] = &[
    d("TLSE00FRA", 43.561, 1.481, 207.0, 1.053, Some(1.053), "TRM59800.00     NONE", "SEPT POLARX5", false),
    d("TLSG00FRA", 43.570, 1.400, 200.0, 0.0, Some(0.0), "TRM59800.00     NONE", "TRIMBLE NETR9", true),
    d("TLMF00FRA", 43.575, 1.380, 180.0, 0.0, Some(0.0), "LEIAR25.R3      NONE", "LEICA GR50", false),
    d("GRAS00FRA", 43.755, 6.921, 1319.0, 0.0, Some(0.0), "TRM59800.00     NONE", "TRIMBLE NETR9", false),
];

fn geo(df: &Def) -> Geodetic {
    Geodetic { lat: df.lat.to_radians(), lon: df.lon.to_radians(), h: df.h }
}

fn sinex(defs: &[&Def], epoque: &str, notation_e: bool) -> String {
    let mut s = String::from("%=SNX 2.01 IGN 26:304:00000 IGN 26:304:00000 26:304:86370 P 00033 2 S\n");
    s.push_str("+SITE/ECCENTRICITY\n*SITE PT SOLN T DATA START DATA END AXE UP NORTH EAST\n");
    for df in defs {
        if let Some(e) = df.exc {
            s.push_str(&format!(
                " {} A    1 P 26:304:00000 26:304:86370 UNE {:8.4} {:8.4} {:8.4}\n",
                &df.nom[..4],
                e,
                0.0,
                0.0
            ));
        }
    }
    s.push_str("-SITE/ECCENTRICITY\n+SOLUTION/ESTIMATE\n*INDEX TYPE CODE PT SOLN EPOCH UNIT S ESTIMATED STD\n");
    let mut k = 1;
    for df in defs {
        // Le point publié : le repère, ou l'antenne quand l'excentricité publiée est nulle et le
        // RINEX porte une hauteur (SET1).
        let mut g = geo(df);
        if df.exc.is_some_and(|e| (e - df.arp_h).abs() > 0.01) {
            g.h += df.arp_h;
        }
        let xyz = g.to_ecef();
        for (i, axe) in ["STAX", "STAY", "STAZ"].iter().enumerate() {
            let v = if notation_e {
                format!("{:.15E}", xyz[i])
            } else {
                format!("{:.5}", xyz[i])
            };
            s.push_str(&format!(" {k:5} {axe}   {} A    1 {epoque} m    2 {v} .100000E-02\n", &df.nom[..4]));
            k += 1;
        }
    }
    s.push_str("-SOLUTION/ESTIMATE\n%ENDSNX\n");
    s
}

/// Antenne d'une base déplacée sans que son repère publié change : (préfixe du nom, de, à
/// (secondes depuis le début), hauteur (m)). Sert à la surveillance des bases de `preuve`.
type Saut = (&'static str, f64, f64, f64);

fn ecrire_jour(dossier: &Path, defs: &[&Def], duree_s: f64, pas_s: f64, graine: u64, trous: bool, sauts: &[Saut]) {
    fs::create_dir_all(dossier).expect("dossier");
    let monde = SimConfig {
        start: Epoch::from_gps_civil(2026, 10, 31, 7, 50, 0.0),
        duration_s: duree_s,
        interval_s: pas_s,
        seed: graine,
        ..Default::default()
    };
    let centre = Geodetic { lat: 43.5_f64.to_radians(), lon: 4.0_f64.to_radians(), h: 100.0 };
    let mut cfg = NetworkConfig::new(centre, monde);
    cfg.atmosphere.iono.rays = IonoRays::Parallel;
    for df in defs {
        let mut r = NetReceiver::base(&df.nom[..4], geo(df));
        r.arp_h = df.arp_h;
        cfg.receivers.push(r);
    }
    let run = simnet::simulate(&cfg);
    let date = cfg.world.start.to_unix_utc();
    for (k, (r, df)) in run.receivers.iter().zip(defs).enumerate() {
        let repere = r.receiver.marker.to_ecef();
        let mut entete = RinexObsHeader {
            version: 3.04,
            marker: df.nom[..4].to_string(),
            receiver_type: df.recepteur.to_string(),
            antenna_type: df.antenne.to_string(),
            approx_xyz: Some(repere),
            antenna_delta_hen: [df.arp_h, 0.0, 0.0],
            interval: Some(pas_s),
            ..Default::default()
        };
        let signaux = cfg.receiver_config(k).expect("récepteur").signals;
        for (sys, sigs) in &signaux {
            let types = sigs
                .iter()
                .flat_map(|g| [format!("C{}{}", g.band, g.attr), format!("L{}{}", g.band, g.attr)])
                .collect();
            entete.obs_types.insert(*sys, types);
        }
        // Jour à trous : la deuxième station perd une époque sur sept (mesures de base absentes).
        let mut obs: Vec<_> = if trous && k == 1 {
            r.obs.iter().enumerate().filter(|(i, _)| i % 7 != 3).map(|(_, e)| e.clone()).collect()
        } else {
            r.obs.clone()
        };
        for (_, de, a, haut) in sauts.iter().filter(|s| df.nom.starts_with(s.0)) {
            for e in obs.iter_mut() {
                let dt = e.t.diff(cfg.world.start);
                if dt >= *de && dt < *a {
                    deplacer_antenne(e, &repere, *haut, &run.nav);
                }
            }
        }
        let rnx = write_rinex_obs_dated(&entete, &obs, date);
        if df.crx {
            let crx = crinex::compress(&rnx, "gv-jeux", "20261031 000000 UTC").expect("crinex");
            fs::write(dossier.join(format!("{}.crx", df.nom)), crx).expect("crx");
        } else {
            fs::write(dossier.join(format!("{}.rnx", df.nom)), rnx).expect("rnx");
        }
    }
    fs::write(dossier.join("nav.rnx"), write_rinex_nav_dated(&run.nav, RinexVersion::V304, date)).expect("nav");
}

/// Réseau simulé à la manière de `gnss-sim network` (`--simule DOSSIER` des commandes
/// `repetition` et `tuiles`) : un `<NOM>.obs` par récepteur, `brdc.nav`, `coordonnees.csv`
/// (récepteurs fixes) et `truth.json` (trajectoires vraies). Neuf bases en maillage de 15 km
/// (V5 au centre), un rover R1 qui roule d'ouest en est.
fn reseau_simule(dossier: &Path, duree_s: f64, pas_s: f64) {
    use gnss_engine::sim::Motion;
    use gnss_engine::simnet::NetworkTruth;
    fs::create_dir_all(dossier).expect("dossier");
    let monde = SimConfig {
        start: Epoch::from_gps_civil(2026, 11, 2, 9, 0, 0.0),
        duration_s: duree_s,
        interval_s: pas_s,
        seed: 0x5EED_51B,
        ..Default::default()
    };
    let centre = Geodetic { lat: 44.2_f64.to_radians(), lon: 4.6_f64.to_radians(), h: 150.0 };
    let mut cfg = NetworkConfig::new(centre, monde);
    let atmo = cfg.atmosphere;
    for (k, (e, n)) in simnet::grid(3, 3, 15.0).iter().enumerate() {
        cfg.receivers.push(NetReceiver::base(&format!("V{}", k + 1), atmo.geodetic_at(*e, *n, 120.0 + 15.0 * k as f64)));
    }
    let depart = atmo.geodetic_at(-14.0, 3.0, 130.0);
    cfg.receivers.push(NetReceiver::rover(
        "R1",
        depart,
        Motion::Line { speed_mps: 12.0, azimuth: 90.0_f64.to_radians(), length_m: 0.0 },
    ));
    let run = simnet::simulate(&cfg);
    let date = cfg.world.start.to_unix_utc();
    let mut csv = String::from("station,x,y,z\n");
    for (k, r) in run.receivers.iter().enumerate() {
        let repere = r.receiver.marker.to_ecef();
        if r.receiver.name != "R1" {
            csv.push_str(&format!("{},{:.4},{:.4},{:.4}\n", r.receiver.name, repere[0], repere[1], repere[2]));
        }
        let mut entete = RinexObsHeader {
            version: 3.04,
            marker: r.receiver.name.clone(),
            receiver_type: "SIMULE GNSS-SIM".into(),
            antenna_type: "TRM59800.00     NONE".into(),
            approx_xyz: Some(repere),
            interval: Some(pas_s),
            ..Default::default()
        };
        let signaux = cfg.receiver_config(k).expect("récepteur").signals;
        for (sys, sigs) in &signaux {
            let types = sigs.iter().flat_map(|g| [format!("C{}{}", g.band, g.attr), format!("L{}{}", g.band, g.attr)]).collect();
            entete.obs_types.insert(*sys, types);
        }
        fs::write(dossier.join(format!("{}.obs", r.receiver.name)), write_rinex_obs_dated(&entete, &r.obs, date)).expect("obs");
    }
    fs::write(dossier.join("coordonnees.csv"), csv).expect("csv");
    fs::write(dossier.join("brdc.nav"), write_rinex_nav_dated(&run.nav, RinexVersion::V304, date)).expect("nav");
    let verite = NetworkTruth::from_run(&cfg, &run).to_json().expect("json");
    fs::write(dossier.join("truth.json"), verite).expect("truth");
    // Variantes altérées de coordonnees.csv.
    for (nom, texte) in [
        ("simule-double", "station,x,y,z\nV1,1,2,3\nV1,1,2,3\n"),
        ("simule-vide", "station,x,y,z\n\n"),
        ("simule-court", "station,x,y,z\nV1,1,2\n"),
        ("simule-inf", "station,x,y,z\nV1,1,inf,3\n"),
    ] {
        let d = dossier.with_file_name(nom);
        fs::create_dir_all(&d).expect("dossier");
        for f in ["brdc.nav", "V1.obs"] {
            fs::copy(dossier.join(f), d.join(f)).expect("copie");
        }
        fs::write(d.join("coordonnees.csv"), texte).expect("csv");
    }
}

/// Tranches d'un RINEX pour `repetition fusionner` : trois morceaux (le deuxième en CRINEX),
/// des fichiers d'un autre nom, et un dossier dont une tranche n'a pas d'en-tête complet.
fn tranches(source: &Path, dossier: &Path) {
    use gnss_engine::products::parse_rinex_obs;
    fs::create_dir_all(dossier).expect("dossier");
    let texte = fs::read_to_string(source).expect("rnx");
    let obs = parse_rinex_obs(&texte).expect("obs");
    let n = obs.epochs.len();
    let date = obs.epochs[0].t.to_unix_utc();
    for (k, (a, b)) in [(0, n / 3), (n / 3, 2 * n / 3), (2 * n / 3, n)].iter().enumerate() {
        let rnx = write_rinex_obs_dated(&obs.header, &obs.epochs[*a..*b], date);
        if k == 1 {
            let crx = crinex::compress(&rnx, "gv-jeux", "20261031 000000 UTC").expect("crinex");
            fs::write(dossier.join(format!("SET100FRA_{}.crx", k + 1)), crx).expect("crx");
        } else {
            fs::write(dossier.join(format!("SET100FRA_{}.rnx", k + 1)), rnx).expect("rnx");
        }
    }
    fs::write(dossier.join("SET100FRA_9.txt"), "ignoré\n").expect("txt");
    fs::write(dossier.join("AGDE00FRA_1.rnx"), "pas une tranche de SET1\n").expect("rnx");
    let casse = dossier.with_file_name("tranches-casse");
    fs::create_dir_all(&casse).expect("dossier");
    fs::copy(dossier.join("SET100FRA_1.rnx"), casse.join("SET100FRA_1.rnx")).expect("copie");
    fs::write(casse.join("SET100FRA_2.rnx"), "     3.04           OBSERVATION DATA    M\nsans fin d'en-tête").expect("rnx");
    let crx = casse.with_file_name("tranches-crx");
    fs::create_dir_all(&crx).expect("dossier");
    fs::copy(dossier.join("SET100FRA_1.rnx"), crx.join("SET100FRA_1.rnx")).expect("copie");
    let t = fs::read(dossier.join("SET100FRA_2.crx")).expect("crx");
    fs::write(crx.join("SET100FRA_2.crx"), &t[..t.len() / 2]).expect("crx");
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let racine = Path::new(args.first().map(String::as_str).unwrap_or("jeux"));
    let mut duree_s = 3.0 * 3600.0;
    let mut pas_s = 30.0;
    let mut i = 1;
    while i + 1 < args.len() {
        match args[i].as_str() {
            "--duree-s" => duree_s = args[i + 1].parse().expect("--duree-s"),
            "--pas-s" => pas_s = args[i + 1].parse().expect("--pas-s"),
            autre => panic!("option inconnue {autre}"),
        }
        i += 2;
    }
    fs::create_dir_all(racine).expect("racine");
    fs::write(racine.join("igs20.atx"), ATX).expect("atx");

    // Jour complet : le catalogue RGP (rgp, rgp9, rgp-bord) et l'EPN (toulouse, marseille).
    let jour = racine.join("2026-304");
    let rgp: Vec<&Def> = RGP.iter().collect();
    let mut tous: Vec<&Def> = RGP.iter().collect();
    tous.extend(EPN.iter());
    ecrire_jour(&jour, &tous, duree_s, pas_s, 0x5EED_304, false, &[]);
    fs::write(jour.join("rgp.snx"), sinex(&rgp, "26:304:43185", false)).expect("rgp.snx");
    let epn: Vec<&Def> = EPN.iter().chain(RGP.iter().filter(|d| d.nom.starts_with("MARS") || d.nom.starts_with("AXPV"))).collect();
    fs::write(jour.join("epn.snx"), sinex(&epn, "26:304:43200", true)).expect("epn.snx");

    // Jour à 1 Hz, court : trois stations du sud-ouest et Sète (rgp9 incomplet, erreurs).
    let jour1 = racine.join("2026-305");
    let quelques: Vec<&Def> = RGP.iter().take(6).collect();
    ecrire_jour(&jour1, &quelques, 1200.0, 1.0, 0x5EED_305, true, &[]);
    fs::write(jour1.join("rgp.snx"), sinex(&quelques, "26:305:43185", true)).expect("rgp.snx");

    // Banc `preuve` : le réseau rgp9 à 30 s, deux antennes déplacées (surveillance des bases :
    // AGDE montée de 25 cm pendant 40 min puis revenue, MICH de 30 cm jusqu'à la fin), puis
    // rgp9 à 1 Hz, court.
    let rgp9: Vec<&Def> = RGP.iter().take(9).collect();
    let jour6 = racine.join("2026-306");
    ecrire_jour(&jour6, &rgp9, duree_s, pas_s, 0x5EED_306, false, &[("AGDE", 2400.0, 4800.0, 0.25), ("MICH", 5400.0, 1e9, 0.30)]);
    fs::write(jour6.join("rgp.snx"), sinex(&rgp9, "26:306:43185", false)).expect("rgp.snx");
    let jour7 = racine.join("2026-307");
    ecrire_jour(&jour7, &rgp9, 900.0, 1.0, 0x5EED_307, false, &[]);
    fs::write(jour7.join("rgp.snx"), sinex(&rgp9, "26:307:43185", true)).expect("rgp.snx");

    tranches(&jour1.join("SET100FRA.rnx"), &racine.join("tranches"));
    // Réseau simulé (`--simule`) des commandes `repetition` et `tuiles`.
    reseau_simule(&racine.join("simule"), 7200.0, 10.0);

    // Jours altérés : copies du premier avec un fichier changé.
    let alterer = |nom: &str, f: &dyn Fn(&Path)| {
        let d = racine.join(nom);
        fs::create_dir_all(&d).expect("dossier");
        for e in fs::read_dir(&jour).expect("jour") {
            let e = e.expect("entrée");
            fs::copy(e.path(), d.join(e.file_name())).expect("copie");
        }
        f(&d);
    };
    // Sans rgp.snx (jour 2026-299 réel).
    alterer("sans-rgp", &|d| fs::remove_file(d.join("rgp.snx")).expect("rm"));
    // SINEX sans coordonnées.
    alterer("sinex-vide", &|d| fs::write(d.join("rgp.snx"), "+SOLUTION/ESTIMATE\n-SOLUTION/ESTIMATE\n").expect("w"));
    // Navigation sans éphéméride, navigation illisible.
    alterer("nav-vide", &|d| {
        let t = fs::read_to_string(d.join("nav.rnx")).expect("nav");
        let fin = t.find("END OF HEADER").expect("entête") + "END OF HEADER".len();
        fs::write(d.join("nav.rnx"), format!("{}\n", &t[..fin])).expect("w")
    });
    alterer("nav-illisible", &|d| fs::write(d.join("nav.rnx"), "pas un fichier RINEX\n").expect("w"));
    // Hauteur d'antenne non inscrite : MTP2 publiée à 0,30 m, 0 dans le RINEX.
    alterer("hauteur", &|d| {
        let t = fs::read_to_string(d.join("rgp.snx")).expect("snx");
        let t = t.replacen(" MTP2 A    1 P 26:304:00000 26:304:86370 UNE   0.0000", " MTP2 A    1 P 26:304:00000 26:304:86370 UNE   0.3000", 1);
        fs::write(d.join("rgp.snx"), t).expect("w")
    });
    // SET1 à un décalage différent de l'inscrit, avec le cas inscrit : -0,30 m constaté.
    alterer("set1-faux", &|d| {
        let t = fs::read_to_string(d.join("rgp.snx")).expect("snx");
        let t = t.replacen(" SET1 A    1 P 26:304:00000 26:304:86370 UNE   0.0000", " SET1 A    1 P 26:304:00000 26:304:86370 UNE   0.2000", 1);
        fs::write(d.join("rgp.snx"), t).expect("w")
    });
    // Une station absente du SINEX ; un CRINEX tronqué ; un RINEX illisible ; utf-8 invalide.
    alterer("absente", &|d| {
        let t = fs::read_to_string(d.join("rgp.snx")).expect("snx");
        let t: String = t.lines().filter(|l| !l.contains(" PALI ")).map(|l| format!("{l}\n")).collect();
        fs::write(d.join("rgp.snx"), t).expect("w")
    });
    alterer("crx-tronque", &|d| {
        let t = fs::read(d.join("AGDE00FRA.crx")).expect("crx");
        let mut u = t[..t.len() / 3].to_vec();
        u.extend_from_slice(b"\n&&&& illisible\n");
        fs::write(d.join("AGDE00FRA.crx"), u).expect("w")
    });
    alterer("rnx-illisible", &|d| fs::write(d.join("SET100FRA.rnx"), b"\xff\xfe pas un RINEX\n").expect("w"));
    alterer("sans-station", &|d| fs::remove_file(d.join("MTP200FRA.rnx")).expect("rm"));
    eprintln!("gv-jeux : jeux écrits dans {}", racine.display());
}
