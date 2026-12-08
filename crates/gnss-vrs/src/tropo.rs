//! Retard troposphérique ramené à la hauteur du point virtuel.
//!
//! Le cœur retire, à chaque sommet, un Saastamoinen (humidité 0,5) projeté par Niell, puis
//! interpole ce modèle. L'interpolation est horizontale : elle vaut pour une hauteur barycentrique,
//! pas pour celle du point. On remplace donc le modèle des sommets par le même modèle à la
//! hauteur demandée. Le résidu humide estimé par le réseau, lui, reste interpolé.
//!
//! L'incertitude publiée suit la loi du filtre de ligne de base (1 mm, plus 2 mm/km, plus 0,1 mm
//! par mètre de dénivelé, plafond 5 cm), appliquée à la distance moyenne aux sommets et à l'écart
//! d'altitude. Sur les triangles de ce réseau la distance moyenne dépasse 25 km : la loi est à son
//! plafond. Ce plafond est celui d'une ligne non corrigée. La virtuelle, elle, a déjà reçu la
//! correction interpolée et le modèle d'altitude ; le banc ne donne donc pas ces 5 cm au filtre
//! du rover, qui resterait sinon libre de ranger le bruit de mesure dans la hauteur.

use gnss_engine::baseline::{ZTD_HEIGHT, ZTD_MIN_M, ZTD_PPM};
use gnss_engine::models::{
    azimuth_elevation, day_of_year, niell_mapping, norm, saastamoinen_zenith, sub, Geodetic, V3,
};
use gnss_engine::netrtk::NetCore;
use gnss_engine::time::Epoch;

/// Même humidité relative que le cœur, pour que les deux modèles s'annulent.
const HUMIDITE: f64 = 0.5;
/// Plafond du filtre de ligne de base (`ppp.sigma0_ztd`).
const PLAFOND_M: f64 = 0.05;

/// Retard incliné (m), hydrostatique et humide, à l'élévation `el` (rad).
pub fn incline(g: &Geodetic, el: f64, doy: f64) -> f64 {
    let (zhd, zwd) = saastamoinen_zenith(g, HUMIDITE);
    let (mh, mw) = niell_mapping(g, el, doy);
    zhd * mh + zwd * mw
}

/// Modèle au point moins modèle barycentrique des sommets (m), pour ce satellite.
/// Zéro si une visée n'a pas d'élévation.
pub fn ecart_altitude(
    core: &NetCore,
    triangle: usize,
    poids: [f64; 3],
    sat_ecef: &V3,
    point: &V3,
    t: Epoch,
) -> f64 {
    let Some(tri) = core.triangles.get(triangle) else {
        return 0.0;
    };
    let doy = day_of_year(t);
    let geo_v = Geodetic::from_ecef(point);
    let (_, el_v) = azimuth_elevation(&geo_v, point, sat_ecef);
    if !(el_v.is_finite() && el_v > 0.0) {
        return 0.0;
    }
    let mut somme = 0.0;
    for (i, idx) in tri.stations.iter().enumerate() {
        let Some(st) = core.stations.get(*idx) else {
            return 0.0;
        };
        let geo = Geodetic::from_ecef(&st.marker);
        let (_, el) = azimuth_elevation(&geo, &st.marker, sat_ecef);
        if !(el.is_finite() && el > 0.0) {
            return 0.0;
        };
        somme += poids[i] * incline(&geo, el, doy);
    }
    incline(&geo_v, el_v, doy) - somme
}

/// Écart-type zénithal (m) : distance moyenne aux sommets et |hauteur du point − hauteur interpolée|.
pub fn incertitude(distances_m: [f64; 3], poids: [f64; 3], denivele_m: f64) -> f64 {
    let mut distance = 0.0;
    let mut poids_abs = 0.0;
    for (w, d) in poids.iter().zip(distances_m) {
        let a = w.abs();
        distance += a * d;
        poids_abs += a;
    }
    let distance = if poids_abs > 0.0 {
        distance / poids_abs
    } else {
        0.0
    };
    (ZTD_MIN_M + ZTD_PPM * distance + ZTD_HEIGHT * denivele_m.abs()).min(PLAFOND_M)
}

/// Distance à chaque sommet et dénivelé (hauteur du point moins hauteur barycentrique), en mètres.
pub fn geometrie(
    core: &NetCore,
    triangle: usize,
    poids: [f64; 3],
    point: &V3,
) -> Option<([f64; 3], f64)> {
    let tri = core.triangles.get(triangle)?;
    let h_point = Geodetic::from_ecef(point).h;
    let mut distances = [0.0; 3];
    let mut h_bary = 0.0;
    for (i, idx) in tri.stations.iter().enumerate() {
        let st = core.stations.get(*idx)?;
        distances[i] = norm(&sub(point, &st.marker));
        h_bary += poids[i] * Geodetic::from_ecef(&st.marker).h;
    }
    Some((distances, h_point - h_bary))
}

/// Ce que le texte des signaux dit du GPS L2.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LectureL2 {
    /// Le cœur n'a pas encore choisi.
    Inconnu,
    /// Un couple a été choisi, et ce n'est pas L2 (L1+L5, par exemple).
    Absent,
    /// Attribut RINEX : `W` pour L2P, `X` pour L2C.
    Code(char),
}

/// Code GPS L2 retenu sur un côté, lu dans le texte du cœur (« G 1C+2W »).
pub fn lire_l2(signaux: &str) -> LectureL2 {
    if signaux.trim().is_empty() {
        return LectureL2::Inconnu;
    }
    match code_l2(signaux) {
        Some(c) => LectureL2::Code(c),
        None => LectureL2::Absent,
    }
}

fn code_l2(signaux: &str) -> Option<char> {
    for part in signaux.split(',') {
        let part = part.trim();
        let Some(reste) = part.strip_prefix("G ") else {
            continue;
        };
        let gauche = reste.split('/').next().unwrap_or(reste);
        let bande = gauche.split('+').nth(1).unwrap_or("");
        let mut lettres = bande.chars();
        let numero = lettres.next()?;
        let attribut = lettres.next()?;
        if numero == '2' {
            return Some(attribut);
        }
        return None;
    }
    None
}

/// Phrase du refus quand un côté n'a pas de L2. Vide si le cœur n'a pas encore choisi, ou si
/// chaque côté a un code : deux lettres différentes (L2W d'un bout, L2C de l'autre) sont le
/// choix de la règle fine, pas un refus.
pub fn raison_codes(cotes: &[(&str, LectureL2)]) -> String {
    if cotes.is_empty() || cotes.iter().any(|(_, c)| *c == LectureL2::Inconnu) {
        return String::new();
    }
    let attribut = |c: &LectureL2| match c {
        LectureL2::Code(a) => Some(*a),
        _ => None,
    };
    let connus: Vec<char> = cotes.iter().filter_map(|(_, c)| attribut(c)).collect();
    if connus.is_empty() {
        return String::new();
    }
    if cotes.iter().all(|(_, c)| matches!(c, LectureL2::Code(_))) {
        return String::new();
    }
    let mut bouts = Vec::new();
    for (nom, code) in cotes {
        let texte = match code {
            LectureL2::Code(c) => format!("2{c}"),
            LectureL2::Absent => "sans L2".to_string(),
            LectureL2::Inconnu => continue,
        };
        bouts.push(format!("{nom} ({texte})"));
    }
    format!("codes L2 incompatibles sur le côté {}", bouts.join(", "))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn geo(h: f64) -> Geodetic {
        Geodetic {
            lat: 43.4_f64.to_radians(),
            lon: 3.7_f64.to_radians(),
            h,
        }
    }

    #[test]
    fn le_retard_baisse_quand_on_monte() {
        let el = 40.0_f64.to_radians();
        let bas = incline(&geo(60.0), el, 285.0);
        let haut = incline(&geo(81.0), el, 285.0);
        let ecart = bas - haut;
        assert!(
            (0.004..0.020).contains(&ecart),
            "21 m à 40° devraient valoir quelques millimètres, pas {ecart}"
        );
    }

    #[test]
    fn l_incertitude_croit_avec_la_distance_et_le_denivele() {
        let pres = incertitude([1_000.0; 3], [1.0 / 3.0; 3], 0.0);
        let loin = incertitude([30_000.0; 3], [1.0 / 3.0; 3], 0.0);
        let haut = incertitude([1_000.0; 3], [1.0 / 3.0; 3], 200.0);
        assert!(loin > pres, "{loin} {pres}");
        assert!(haut > pres, "{haut} {pres}");
        assert!(loin <= PLAFOND_M + 1e-12);
    }

    #[test]
    fn des_codes_l2_differents_nomment_les_cotes() {
        assert!(
            raison_codes(&[("A-B", LectureL2::Code('W')), ("B-C", LectureL2::Code('W'))])
                .is_empty()
        );
        assert!(
            raison_codes(&[("A-B", LectureL2::Code('W')), ("B-C", LectureL2::Code('X'))])
                .is_empty()
        );
        assert!(
            raison_codes(&[("A-B", LectureL2::Inconnu), ("B-C", LectureL2::Code('W'))]).is_empty()
        );
        let phrase = raison_codes(&[
            ("PALI-EXL2", LectureL2::Code('X')),
            ("EXL2-AXPV", LectureL2::Absent),
            ("PALI-AXPV", LectureL2::Code('W')),
        ]);
        assert!(phrase.starts_with("codes L2 incompatibles sur le côté "));
        assert!(phrase.contains("PALI-EXL2 (2X)"));
        assert!(phrase.contains("EXL2-AXPV (sans L2)"));
        assert!(phrase.contains("PALI-AXPV (2W)"));
    }

    #[test]
    fn le_texte_du_coeur_donne_le_code_l2() {
        assert_eq!(code_l2("G 1C+2W, E 1X+5X"), Some('W'));
        assert_eq!(code_l2("G 1C+5X/1C+5Q"), None);
        assert_eq!(code_l2("G 1C+2X"), Some('X'));
    }
}
