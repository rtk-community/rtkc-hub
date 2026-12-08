//! Implantation : guidage vers un point ou le long d'une ligne, dans le plan de la projection
//! (Lambert-93 ou CC). Distances et gisements sont ceux du quadrillage (plan). L'écart avec la
//! distance sur le terrain est le facteur d'échelle de la projection (`geodesie::Plan::k`) :
//! moins de 0,1 mm par mètre en CC ; en Lambert-93, −0,95 mm par mètre sur le parallèle 46,5° N
//! et jusqu'à +3 mm par mètre au sud de la Corse. Négligeable pour guider un piquet, à rendre
//! pour un calcul de distance.

use serde::Serialize;

/// Position ou cible dans le plan, altitude facultative.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Pt {
    pub e: f64,
    pub n: f64,
    pub alt: Option<f64>,
}

/// Guidage vers un point.
#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct VersPoint {
    /// Distance horizontale dans le plan (m).
    pub distance_m: f64,
    /// Gisement de la cible depuis la position (degrés, depuis le nord du quadrillage, sens
    /// horaire, 0 à 360).
    pub gisement_deg: f64,
    /// Écarts cible − position (m) : à l'est, au nord, en altitude.
    pub de_m: f64,
    pub dn_m: f64,
    pub dalt_m: Option<f64>,
}

pub fn vers_point(pos: Pt, cible: Pt) -> VersPoint {
    let (de, dn) = (cible.e - pos.e, cible.n - pos.n);
    let mut g = de.atan2(dn).to_degrees();
    if g < 0.0 {
        g += 360.0;
    }
    VersPoint {
        distance_m: de.hypot(dn),
        gisement_deg: g,
        de_m: de,
        dn_m: dn,
        dalt_m: match (pos.alt, cible.alt) {
            (Some(a), Some(b)) => Some(b - a),
            _ => None,
        },
    }
}

/// Position par rapport à une ligne A → B.
#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct VersLigne {
    /// Abscisse le long de A → B depuis A (m), négative avant A, au-delà de la longueur après B.
    pub abscisse_m: f64,
    /// Écart perpendiculaire à la droite (m) : positif à droite de A → B.
    pub ecart_m: f64,
    pub longueur_m: f64,
    /// Distance au segment [A, B] (m).
    pub distance_segment_m: f64,
    /// Altitude du projet au droit de la position (interpolée entre A et B), si connue.
    pub alt_projet: Option<f64>,
}

pub fn vers_ligne(pos: Pt, a: Pt, b: Pt) -> Option<VersLigne> {
    let (ux, uy) = (b.e - a.e, b.n - a.n);
    let l = ux.hypot(uy);
    if l < 1e-6 {
        return None;
    }
    let (ux, uy) = (ux / l, uy / l);
    let (px, py) = (pos.e - a.e, pos.n - a.n);
    let s = px * ux + py * uy;
    // Droite de A → B : (uy, −ux).
    let d = px * uy - py * ux;
    let along = s.clamp(0.0, l);
    let dist = (px - along * ux).hypot(py - along * uy);
    let alt_projet = match (a.alt, b.alt) {
        (Some(za), Some(zb)) => Some(za + (zb - za) * (s / l).clamp(0.0, 1.0)),
        _ => None,
    };
    Some(VersLigne {
        abscisse_m: s,
        ecart_m: d,
        longueur_m: l,
        distance_segment_m: dist,
        alt_projet,
    })
}

/// Croisement de deux droites du plan.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Croisement {
    pub point: Pt,
    /// Angle entre les deux directions, en degrés, entre 0 et 180.
    pub angle_deg: f64,
    /// Abscisse sur la première droite (0 en A1, 1 en A2).
    pub t: f64,
    /// Abscisse sur la seconde droite (0 en B1, 1 en B2).
    pub s: f64,
}

/// Intersection de deux droites du plan, (A1→A2) et (B1→B2).
///
/// `None` si un segment est nul ou si l'angle est trop fermé. Le seuil est angulaire
/// (`|det| / (la·lb)`, sinus de l'angle) : une droite très longue ne rend plus « parallèle »
/// un croisement qui ne l'est pas. En dessous d'environ 0,06°, on refuse.
/// L'altitude, quand A1 et A2 en ont une, suit la première droite.
pub fn intersection(a1: Pt, a2: Pt, b1: Pt, b2: Pt) -> Option<Croisement> {
    let (dxa, dna) = (a2.e - a1.e, a2.n - a1.n);
    let (dxb, dnb) = (b2.e - b1.e, b2.n - b1.n);
    let det = dxa * dnb - dna * dxb;
    let la = dxa.hypot(dna);
    let lb = dxb.hypot(dnb);
    if la < 1e-6 || lb < 1e-6 || det.abs() < 1e-3 * la * lb {
        return None;
    }
    let t = ((b1.e - a1.e) * dnb - (b1.n - a1.n) * dxb) / det;
    let s = ((b1.e - a1.e) * dna - (b1.n - a1.n) * dxa) / det;
    let cos = (dxa * dxb + dna * dnb) / (la * lb);
    let angle_deg = (det / (la * lb)).atan2(cos).to_degrees().abs();
    let alt = match (a1.alt, a2.alt) {
        (Some(za), Some(zb)) => Some(za + (zb - za) * t),
        _ => None,
    };
    Some(Croisement {
        point: Pt {
            e: a1.e + t * dxa,
            n: a1.n + t * dna,
            alt,
        },
        angle_deg,
        t,
        s,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn p(e: f64, n: f64) -> Pt {
        Pt { e, n, alt: None }
    }

    #[test]
    fn guidage_vers_un_point() {
        let v = vers_point(p(1000.0, 2000.0), p(1003.0, 2004.0));
        assert!((v.distance_m - 5.0).abs() < 1e-12);
        assert!((v.gisement_deg - 36.869_897_645_844_02).abs() < 1e-9);
        assert_eq!((v.de_m, v.dn_m), (3.0, 4.0));
        // Cible à l'ouest : gisement 270°.
        assert!((vers_point(p(0.0, 0.0), p(-2.0, 0.0)).gisement_deg - 270.0).abs() < 1e-12);
        let mut a = p(0.0, 0.0);
        a.alt = Some(100.0);
        let mut c = p(0.0, 1.0);
        c.alt = Some(99.25);
        assert_eq!(vers_point(a, c).dalt_m, Some(-0.75));
    }

    #[test]
    fn guidage_le_long_d_une_ligne() {
        let (mut a, mut b) = (p(0.0, 0.0), p(10.0, 0.0));
        a.alt = Some(10.0);
        b.alt = Some(12.0);
        // À 4 m de A, 1,5 m au sud : à droite de la ligne vers l'est.
        let v = vers_ligne(p(4.0, -1.5), a, b).unwrap();
        assert!((v.abscisse_m - 4.0).abs() < 1e-12 && (v.ecart_m - 1.5).abs() < 1e-12);
        assert!((v.distance_segment_m - 1.5).abs() < 1e-12);
        assert!((v.alt_projet.unwrap() - 10.8).abs() < 1e-12);
        // Au-delà de B : abscisse > longueur, distance au segment comptée depuis B.
        let v = vers_ligne(p(13.0, 4.0), a, b).unwrap();
        assert!((v.abscisse_m - 13.0).abs() < 1e-12 && (v.ecart_m + 4.0).abs() < 1e-12);
        assert!((v.distance_segment_m - 5.0).abs() < 1e-12);
        assert_eq!(v.alt_projet, Some(12.0));
        assert!(vers_ligne(p(1.0, 1.0), a, a).is_none());
    }

    #[test]
    fn intersection_de_deux_droites() {
        let q = intersection(p(0.0, 0.0), p(2.0, 2.0), p(0.0, 2.0), p(2.0, 0.0)).unwrap();
        assert!((q.point.e - 1.0).abs() < 1e-12 && (q.point.n - 1.0).abs() < 1e-12);
        assert!((q.angle_deg - 90.0).abs() < 1e-9);
        assert!((q.t - 0.5).abs() < 1e-12 && (q.s - 0.5).abs() < 1e-12);
        assert!(intersection(p(0.0, 0.0), p(1.0, 0.0), p(0.0, 1.0), p(1.0, 1.0)).is_none());
        let mut a1 = p(0.0, 0.0);
        let mut a2 = p(10.0, 0.0);
        a1.alt = Some(100.0);
        a2.alt = Some(110.0);
        let q = intersection(a1, a2, p(4.0, -1.0), p(4.0, 1.0)).unwrap();
        assert!((q.point.e - 4.0).abs() < 1e-9);
        assert!((q.point.alt.expect("altitude") - 104.0).abs() < 1e-9);
    }
}
