//! Repère d'une position de rover, centre de phase d'antenne, contrôle sur un point connu.
//!
//! Les bases Centipède et RTK Community sont en RGF93 v2b, c'est-à-dire ETRF2000 à l'époque 2019.0
//! (IGN). Une solution ou une base en ITRF2020 (IGS20) s'en écarte d'environ 2,5 cm par an :
//! près d'un mètre en 2026. Lambert-93 et les altitudes NGF ne s'appliquent qu'après ce passage.
//!
//! Transformation : Helmert à 14 paramètres, EPSG 10586 (EUREF TN-1, mars 2024), convention
//! « position vector », époque des paramètres 2015.0. Mêmes constantes que `gnss-engine`
//! (`frames.rs`), recopiées ici pour ne pas embarquer ce crate dans l'application. Le point de
//! contrôle est celui de PROJ 9.8.1 (EPSG 9988 vers 7930). Tolérance : [`TOLERANCE_PROJ_M`].
//!
//! Les vitesses résiduelles à l'intérieur de la plaque (≲ 1 mm/an en France métropolitaine) ne
//! sont pas appliquées. Une coordonnée ETRF2000 de 2026 et la même ramenée à 2019.0, époque de
//! RGF93 v2b, diffèrent donc de quelques millimètres. C'est la limite de ce module, pas un écart
//! avec PROJ.

use crate::geodesie::{A, F};
use crate::implantation::{vers_point, Pt};

/// Écart admis avec PROJ 9.8.1 sur le point de contrôle, en mètres (0,1 mm).
pub const TOLERANCE_PROJ_M: f64 = 1e-4;

/// Ordre de grandeur du résidu intra-plaque négligé, en mètres par an.
pub const RESIDU_PLAQUE_M_PAR_AN: f64 = 0.001;

const MAS: f64 = 1e-3 / 3600.0 * std::f64::consts::PI / 180.0;
const T0: [f64; 3] = [0.0538, 0.0518, -0.0822];
const TD: [f64; 3] = [0.0001, 0.0, -0.0017];
const R0: [f64; 3] = [2.106, 12.740, -20.592];
const RD: [f64; 3] = [0.081, 0.490, -0.792];
const D0: f64 = 2.25;
const DD: f64 = 0.11;
const EPOCH0: f64 = 2015.0;

/// Repère reconnu dans un nom de base (`reference_frame` du hub, contrat R3).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Repere {
    Itrf2020,
    /// ETRF2000, dont RGF93 v2b.
    Etrf2000,
}

impl Repere {
    /// `ITRF2020`, `IGS20` → ITRF2020 ; `ETRF2000`, `RGF93`, `RGF93 v2b` → ETRF2000.
    pub fn parse(s: &str) -> Option<Self> {
        let k: String = s
            .chars()
            .filter(|c| c.is_ascii_alphanumeric())
            .collect::<String>()
            .to_ascii_uppercase();
        match k.as_str() {
            "ITRF2020" | "IGS20" | "ITRF" => Some(Self::Itrf2020),
            "ETRF2000" | "ETRS89" | "RGF93" | "RGF93V2" | "RGF93V2B" => Some(Self::Etrf2000),
            _ => None,
        }
    }
}

fn e2() -> f64 {
    F * (2.0 - F)
}

/// Géodésique GRS80 (degrés, hauteur ellipsoïdale en m) vers le repère terrestre.
pub fn geodesique_vers_xyz(lat_deg: f64, lon_deg: f64, h: f64) -> [f64; 3] {
    let lat = lat_deg.to_radians();
    let lon = lon_deg.to_radians();
    let n = A / (1.0 - e2() * lat.sin() * lat.sin()).sqrt();
    [
        (n + h) * lat.cos() * lon.cos(),
        (n + h) * lat.cos() * lon.sin(),
        (n * (1.0 - e2()) + h) * lat.sin(),
    ]
}

/// Inverse de [`geodesique_vers_xyz`].
pub fn xyz_vers_geodesique(p: [f64; 3]) -> (f64, f64, f64) {
    let (x, y, z) = (p[0], p[1], p[2]);
    let lon = y.atan2(x);
    let rho = x.hypot(y);
    let mut lat = z.atan2(rho * (1.0 - e2()));
    let mut h = 0.0;
    for _ in 0..10 {
        let s = lat.sin();
        let n = A / (1.0 - e2() * s * s).sqrt();
        let c = lat.cos();
        if c.abs() < 1e-12 {
            h = z.abs() - A * (1.0 - F);
            break;
        }
        h = rho / c - n;
        lat = z.atan2(rho * (1.0 - e2() * n / (n + h)));
    }
    (lat.to_degrees(), lon.to_degrees(), h)
}

fn helmert(p: [f64; 3], t: [f64; 3], r: [f64; 3], d: f64) -> [f64; 3] {
    [
        p[0] + t[0] + d * p[0] - r[2] * p[1] + r[1] * p[2],
        p[1] + t[1] + r[2] * p[0] + d * p[1] - r[0] * p[2],
        p[2] + t[2] - r[1] * p[0] + r[0] * p[1] + d * p[2],
    ]
}

fn params(year: f64) -> ([f64; 3], [f64; 3], f64) {
    let dt = year - EPOCH0;
    let t = [T0[0] + TD[0] * dt, T0[1] + TD[1] * dt, T0[2] + TD[2] * dt];
    let r = [
        (R0[0] + RD[0] * dt) * MAS,
        (R0[1] + RD[1] * dt) * MAS,
        (R0[2] + RD[2] * dt) * MAS,
    ];
    (t, r, (D0 + DD * dt) * 1e-9)
}

/// ITRF2020 à l'année décimale `year` → ETRF2000 à la même année (RGF93 v2b à quelques mm près).
pub fn itrf2020_vers_rgf93(p: [f64; 3], year: f64) -> [f64; 3] {
    let (t, r, d) = params(year);
    helmert(p, t, r, d)
}

/// ETRF2000 → ITRF2020 à la même année (inverse par itérations).
pub fn rgf93_vers_itrf2020(p: [f64; 3], year: f64) -> [f64; 3] {
    let mut x = p;
    for _ in 0..3 {
        let y = itrf2020_vers_rgf93(x, year);
        for i in 0..3 {
            x[i] -= y[i] - p[i];
        }
    }
    x
}

/// Déplacement d'un point géodésique vers RGF93 v2b. `ecart_m` est la distance 3D.
///
/// `year` est l'époque des coordonnées de la base, pas la date de la mesure. Une plaque
/// bouge d'environ 2,5 cm par an : prendre la date du jour à la place de l'époque de la
/// base décale le point d'autant.
pub fn deplacer(lat: f64, lon: f64, h: f64, year: f64, depuis: Repere) -> (f64, f64, f64, f64) {
    let xyz = geodesique_vers_xyz(lat, lon, h);
    let out = match depuis {
        Repere::Itrf2020 => itrf2020_vers_rgf93(xyz, year),
        Repere::Etrf2000 => xyz,
    };
    let (lat2, lon2, h2) = xyz_vers_geodesique(out);
    let ecart = out
        .iter()
        .zip(xyz)
        .map(|(a, b)| {
            let d = *a - b;
            d * d
        })
        .sum::<f64>()
        .sqrt();
    (lat2, lon2, h2, ecart)
}

/// Centre de phase moins l'ARP, en mètres, dans le repère local nord / est / haut.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Pco {
    pub nord_m: f64,
    pub est_m: f64,
    pub haut_m: f64,
}

/// Lit le NORTH / EAST / UP (millimètres) de l'antenne demandée.
///
/// Dans un ANTEX, le nom et le radôme partagent les 20 premiers caractères :
/// le nom va de 0 à 16, le radôme (4 caractères) de 16 à 20. La suite est le
/// numéro de série ou le PRN, pas le radôme. Un radôme vide veut dire NONE.
/// Un `igs20.atx` commence par les satellites : sans ce filtre, le premier
/// NORTH / EAST / UP serait celui d'un satellite. `frequence` vide : la
/// première fréquence de cette antenne.
pub fn pco_antex(texte: &str, antenne: &str, radome: &str, frequence: &str) -> Option<Pco> {
    let antenne = antenne.trim();
    let demande = radome.trim();
    let radome = if demande.is_empty() { "NONE" } else { demande };
    if antenne.is_empty() {
        return None;
    }
    let voulu = frequence.trim().to_ascii_uppercase();
    let mut bonne = false;
    let mut dans = false;
    for ligne in texte.lines() {
        let et = ligne.get(60..).unwrap_or("").trim();
        if et == "TYPE / SERIAL NO" {
            let gauche = ligne.get(..60).unwrap_or("");
            let type_lu = gauche.get(..16).unwrap_or("").trim();
            let lu = gauche.get(16..20).unwrap_or("").trim();
            let radome_lu = if lu.is_empty() { "NONE" } else { lu };
            bonne = type_lu.eq_ignore_ascii_case(antenne) && radome_lu.eq_ignore_ascii_case(radome);
            dans = false;
        } else if et == "END OF ANTENNA" {
            bonne = false;
            dans = false;
        } else if bonne && et == "START OF FREQUENCY" {
            let nom = ligne.get(..60).unwrap_or("").trim().to_ascii_uppercase();
            dans = voulu.is_empty() || nom == voulu;
        } else if et == "END OF FREQUENCY" {
            dans = false;
        } else if bonne && dans && et == "NORTH / EAST / UP" {
            let mut vals = ligne
                .get(..60)
                .unwrap_or("")
                .split_whitespace()
                // `parse` accepte « nan » et « inf » : un décalage non fini donnerait une
                // position au sol NaN, sans erreur visible.
                .filter_map(|s| s.parse::<f64>().ok().filter(|v| v.is_finite()));
            let n = vals.next()?;
            let e = vals.next()?;
            let u = vals.next()?;
            return Some(Pco {
                nord_m: n / 1000.0,
                est_m: e / 1000.0,
                haut_m: u / 1000.0,
            });
        }
    }
    None
}

/// Position du repère au sol à partir du centre de phase.
///
/// L'ANTEX donne le centre de phase par rapport à l'ARP (nord, est, haut). `hauteur_arp` est la
/// canne, du sol à l'ARP. Une canne négative est comptée pour zéro. Le pôle est supposé vertical :
/// le décalage horizontal est celui du PCO, en mètres vers le sud et l'ouest pour retrouver l'ARP.
pub fn au_sol(lat: f64, lon: f64, h_centre: f64, hauteur_arp: f64, pco: Pco) -> (f64, f64, f64) {
    let lat_r = lat.to_radians();
    let s = lat_r.sin();
    let w2 = 1.0 - e2() * s * s;
    let n = A / w2.sqrt();
    let m = A * (1.0 - e2()) / w2.powf(1.5);
    let dlat = if m.abs() < 1.0 {
        0.0
    } else {
        (-pco.nord_m / m).to_degrees()
    };
    let cos = lat_r.cos();
    let dlon = if cos.abs() < 1e-8 || n.abs() < 1.0 {
        0.0
    } else {
        (-pco.est_m / (n * cos)).to_degrees()
    };
    let h = h_centre - hauteur_arp.max(0.0) - pco.haut_m;
    (lat + dlat, lon + dlon, h)
}

/// Écart d'une mesure à un point connu, dans le plan de la projection.
/// `de_m` et `dn_m` sont mesure − connu (positif : la mesure est à l'est, au nord).
pub fn controle(connu: Pt, mesure: Pt) -> crate::implantation::VersPoint {
    vers_point(connu, mesure)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Décalage non fini dans l'ANTEX (« nan », « inf ») : antenne non trouvée, plutôt qu'une
    /// position au sol NaN.
    #[test]
    fn pco_non_fini_refuse() {
        let atx = |neu: &str| {
            format!(
                "{:<60}START OF ANTENNA\n{:<60}TYPE / SERIAL NO\n{:<60}START OF FREQUENCY\n{:<60}NORTH / EAST / UP\n{:<60}END OF FREQUENCY\n{:<60}END OF ANTENNA\n",
                "", "TRM59800.00     NONE", "   G01", neu, "   G01", ""
            )
        };
        let ok = pco_antex(
            &atx("      1.00      2.00    100.00"),
            "TRM59800.00",
            "",
            "",
        )
        .unwrap();
        assert_eq!((ok.nord_m, ok.est_m, ok.haut_m), (0.001, 0.002, 0.1));
        for neu in [
            "       nan      2.00    100.00",
            "      1.00       inf    100.00",
            "      1.00      2.00      -inf",
        ] {
            assert!(
                pco_antex(&atx(neu), "TRM59800.00", "", "").is_none(),
                "{neu}"
            );
        }
    }

    /// Point fictif (45° N, 4° E, 200 m). Référence : PROJ 9.8.1, même essai que `frames.rs`.
    const P: [f64; 3] = [
        4_506_727.331_382_301,
        315_141.074_582_248_7,
        4_487_489.830_222_157,
    ];

    #[test]
    fn comme_proj() {
        for (year, want) in [
            (
                2019.0,
                [
                    4_506_727.753_819_725,
                    315_140.555_225_261_8,
                    4_487_489.435_822_481,
                ],
            ),
            (
                2026.84,
                [
                    4_506_727.851_554_87,
                    315_140.406_013_139_6,
                    4_487_489.343_398_731,
                ],
            ),
        ] {
            let got = itrf2020_vers_rgf93(P, year);
            for (i, (g, w)) in got.iter().zip(want).enumerate() {
                let ecart = *g - w;
                assert!(
                    ecart.abs() < TOLERANCE_PROJ_M,
                    "{year} axe {i} : {g} contre {w}, tolérance {TOLERANCE_PROJ_M} m"
                );
            }
        }
    }

    #[test]
    fn aller_retour_et_ordre_de_grandeur() {
        let e = itrf2020_vers_rgf93(P, 2026.84);
        let back = rgf93_vers_itrf2020(e, 2026.84);
        for (b, p) in back.iter().zip(P) {
            assert!((*b - p).abs() < 1e-6);
        }
        let d = e
            .iter()
            .zip(P)
            .map(|(a, b)| {
                let x = *a - b;
                x * x
            })
            .sum::<f64>()
            .sqrt();
        assert!(d > 0.9 && d < 1.1, "{d}");
        let (lat, lon, h) = xyz_vers_geodesique(P);
        let xyz = geodesique_vers_xyz(lat, lon, h);
        for (i, (a, b)) in xyz.iter().zip(P).enumerate() {
            assert!((*a - b).abs() < 1e-6, "{i}");
        }
    }

    #[test]
    fn noms_de_repere() {
        assert_eq!(Repere::parse("RGF93 v2b"), Some(Repere::Etrf2000));
        assert_eq!(Repere::parse("igs20"), Some(Repere::Itrf2020));
        assert_eq!(Repere::parse("NAD83"), None);
        let (lat, lon, h, ecart) = deplacer(45.0, 4.0, 200.0, 2026.84, Repere::Etrf2000);
        assert!((lat - 45.0).abs() < 1e-8 && (lon - 4.0).abs() < 1e-8);
        assert!((h - 200.0).abs() < 1e-4);
        assert!(ecart.abs() < 1e-9);
        let (_, _, _, ecart) = deplacer(45.0, 4.0, 200.0, 2026.84, Repere::Itrf2020);
        assert!(ecart > 0.9 && ecart < 1.1, "{ecart}");
    }

    #[test]
    fn antex_et_canne() {
        // Extrait d'igs20.atx (novembre 2026) : BLOCK IIA, puis TRM159900.00 NONE.
        // Le radôme NONE est dans les colonnes 16..20, pas dans le numéro de série.
        let texte = "\
BLOCK IIA           G01                 G032      1992-079A TYPE / SERIAL NO
   G01                                                      START OF FREQUENCY
    279.00      0.00   2253.47                              NORTH / EAST / UP
TRM159900.00    NONE                                        TYPE / SERIAL NO
   G01                                                      START OF FREQUENCY
     +0.61     +0.08   +114.07                              NORTH / EAST / UP
";
        let pco = pco_antex(texte, "TRM159900.00", "NONE", "G01").expect("pco");
        assert!((pco.nord_m - 0.00061).abs() < 1e-9);
        assert!((pco.est_m - 0.00008).abs() < 1e-9);
        assert!((pco.haut_m - 0.11407).abs() < 1e-9);
        let sans = pco_antex(texte, "TRM159900.00", "", "G01").expect("radôme vide = NONE");
        assert!((sans.haut_m - pco.haut_m).abs() < 1e-12);
        assert!(pco_antex(texte, "TRM159900.00", "NONE", "E01").is_none());
        assert!(pco_antex(texte, "TRM159900.00", "SCIS", "G01").is_none());
        assert!(pco_antex(texte, "BLOCK IIA", "G032", "G01").is_none());
        let (lat, lon, h) = au_sol(45.0, 4.0, 200.0, 1.8, pco);
        assert!(lat < 45.0, "un PCO nord positif place le repère au sud");
        assert!(lon < 4.0, "un PCO est positif place le repère à l'ouest");
        assert!((h - (200.0 - 1.8 - 0.11407)).abs() < 1e-9);
        let (lat0, lon0, h0) = au_sol(
            45.0,
            4.0,
            50.0,
            -0.2,
            Pco {
                nord_m: 0.0,
                est_m: 0.0,
                haut_m: 0.0,
            },
        );
        assert_eq!((lat0, lon0), (45.0, 4.0));
        assert!(
            (h0 - 50.0).abs() < 1e-12,
            "une canne négative ne relève pas le sol"
        );
    }

    #[test]
    fn controle_sur_un_point_connu() {
        let connu = Pt {
            e: 1000.0,
            n: 2000.0,
            alt: Some(100.0),
        };
        let mesure = Pt {
            e: 1000.03,
            n: 2000.04,
            alt: Some(99.98),
        };
        let r = controle(connu, mesure);
        assert!((r.distance_m - 0.05).abs() < 1e-12);
        assert!((r.de_m - 0.03).abs() < 1e-12);
        assert!((r.dn_m - 0.04).abs() < 1e-12);
        let dalt = r.dalt_m.expect("écart d'altitude");
        assert!(
            (dalt - -0.02).abs() < 1e-9,
            "99,98 − 100 n'est pas exactement −0,02 en flottant ({dalt})"
        );
    }
}
