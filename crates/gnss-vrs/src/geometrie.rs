//! Plan local du réseau et interpolation : barycentre d'un triangle, plan des moindres carrés.

use gnss_engine::models::{add, scale, sub, Geodetic, V3};

/// Poids encore compté comme « dans le triangle ». Sur un côté de 30 km, 1e-7 représente
/// environ 3 mm : en deçà, le point est sur le bord.
const BORD: f64 = 1e-7;

/// Plan local, le même que le maillage du cœur : est et nord (m) autour du barycentre ECEF.
#[derive(Debug, Clone, Copy)]
pub struct Plan {
    origin: Geodetic,
    centroid: V3,
}

impl Plan {
    /// Barycentre des repères, puis axes est/nord. `None` s'il n'y a aucun point.
    pub fn du_reseau(marqueurs: &[V3]) -> Option<Self> {
        if marqueurs.is_empty() {
            return None;
        }
        let mut c = [0.0; 3];
        let k = 1.0 / marqueurs.len() as f64;
        for m in marqueurs {
            c = add(&c, &scale(m, k));
        }
        Some(Plan {
            origin: Geodetic::from_ecef(&c),
            centroid: c,
        })
    }

    /// Est et nord (m) d'un point ECEF dans ce plan.
    pub fn projeter(&self, ecef: &V3) -> (f64, f64) {
        let e = self.origin.to_enu(&sub(ecef, &self.centroid));
        (e[0], e[1])
    }

    /// Est et nord (m) d'un point géodésique.
    pub fn projeter_geo(&self, g: &Geodetic) -> (f64, f64) {
        self.projeter(&g.to_ecef())
    }
}

/// Coordonnées planes des repères, dans l'ordre donné.
pub fn coordonnees(plan: &Plan, marqueurs: &[V3]) -> Vec<(f64, f64)> {
    marqueurs.iter().map(|m| plan.projeter(m)).collect()
}

/// Poids barycentriques de `p` dans le triangle `a`, `b`, `c` (est, nord, mêmes unités).
/// `w[0]·a + w[1]·b + w[2]·c`, et la somme des poids vaut 1. `None` si les sommets sont
/// alignés.
pub fn poids_barycentriques(
    a: (f64, f64),
    b: (f64, f64),
    c: (f64, f64),
    p: (f64, f64),
) -> Option<[f64; 3]> {
    let (ux, uy) = (b.0 - a.0, b.1 - a.1);
    let (vx, vy) = (c.0 - a.0, c.1 - a.1);
    let det = ux * vy - uy * vx;
    let echelle = (ux * ux + uy * uy).sqrt() * (vx * vx + vy * vy).sqrt();
    if echelle == 0.0 || !det.is_finite() || det.abs() < 1e-12 * echelle {
        return None;
    }
    let (px, py) = (p.0 - a.0, p.1 - a.1);
    let wb = (px * vy - py * vx) / det;
    let wc = (ux * py - uy * px) / det;
    let w = [1.0 - wb - wc, wb, wc];
    w.iter().all(|x| x.is_finite()).then_some(w)
}

/// Vrai si aucun poids n'est franchement négatif (point dans le triangle ou sur son bord).
pub fn dans_le_triangle(poids: [f64; 3]) -> bool {
    poids.iter().all(|w| *w >= -BORD)
}

/// Plan `v = b·(est − est₀) + c·(nord − nord₀)`, ajusté par moindres carrés pondérés.
#[derive(Debug, Clone, Copy)]
pub struct Ajustement {
    pub pente_est: f64,
    pub pente_nord: f64,
    var_ee: f64,
    var_nn: f64,
    cov_en: f64,
}

impl Ajustement {
    /// Valeur et écart-type au point (est, nord), l'ancrage étant l'origine des écarts.
    pub fn predire(&self, d_est: f64, d_nord: f64) -> (f64, f64) {
        let v = self.pente_est * d_est + self.pente_nord * d_nord;
        let var = self.var_ee * d_est * d_est
            + self.var_nn * d_nord * d_nord
            + 2.0 * self.cov_en * d_est * d_nord;
        (v, var.max(0.0).sqrt())
    }
}

/// Ajuste un plan nul au point d'ancrage. `mesures` : est, nord, valeur, écart-type.
/// Il faut au moins deux mesures non alignées avec l'ancrage. L'écart-type nul est
/// ramené à 1 µm pour que le poids reste fini.
pub fn surface_ancree(ancre: (f64, f64), mesures: &[(f64, f64, f64, f64)]) -> Option<Ajustement> {
    let mut see = 0.0;
    let mut sen = 0.0;
    let mut snn = 0.0;
    let mut sev = 0.0;
    let mut snv = 0.0;
    let mut n = 0;
    for (est, nord, valeur, sigma) in mesures {
        if !est.is_finite() || !nord.is_finite() || !valeur.is_finite() || !sigma.is_finite() {
            continue;
        }
        let de = est - ancre.0;
        let dn = nord - ancre.1;
        let w = 1.0 / sigma.abs().max(1e-6).powi(2);
        see += w * de * de;
        sen += w * de * dn;
        snn += w * dn * dn;
        sev += w * de * valeur;
        snv += w * dn * valeur;
        n += 1;
    }
    if n < 2 {
        return None;
    }
    let det = see * snn - sen * sen;
    let echelle = see + snn;
    if !det.is_finite() || echelle == 0.0 || det.abs() < 1e-12 * echelle * echelle {
        return None;
    }
    Some(Ajustement {
        pente_est: (snn * sev - sen * snv) / det,
        pente_nord: (see * snv - sen * sev) / det,
        var_ee: snn / det,
        var_nn: see / det,
        cov_en: -sen / det,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn centre_du_triangle_et_exterieur() {
        let a = (0.0, 0.0);
        let b = (30_000.0, 0.0);
        let c = (0.0, 30_000.0);
        let w = poids_barycentriques(a, b, c, (10_000.0, 10_000.0)).expect("triangle");
        assert!((w.iter().sum::<f64>() - 1.0).abs() < 1e-12);
        assert!(dans_le_triangle(w));
        assert!((w[0] - 1.0 / 3.0).abs() < 1e-12);
        let dehors = poids_barycentriques(a, b, c, (40_000.0, 40_000.0)).expect("triangle");
        assert!(!dans_le_triangle(dehors));
        assert!(dans_le_triangle([1.0, 0.0, 0.0]));
        assert!(!dans_le_triangle([1.001, 0.0, -0.001]));
        assert!(poids_barycentriques(a, b, (60_000.0, 0.0), (1.0, 1.0)).is_none());
    }

    #[test]
    fn surface_retrouve_un_plan() {
        let ancre = (1_000.0, -2_000.0);
        // v = 1e-5·(est − est₀) − 2e-5·(nord − nord₀)
        let v = |e: f64, n: f64| 1e-5 * (e - ancre.0) - 2e-5 * (n - ancre.1);
        let pts = [
            (1_000.0, 8_000.0, v(1_000.0, 8_000.0), 0.01),
            (11_000.0, -2_000.0, v(11_000.0, -2_000.0), 0.02),
            (6_000.0, 3_000.0, v(6_000.0, 3_000.0), 0.01),
            (4_000.0, 0.0, v(4_000.0, 0.0), 0.03),
        ];
        let a = surface_ancree(ancre, &pts).expect("plan");
        let (val, sigma) = a.predire(2_500.0, -700.0);
        let attendu = v(ancre.0 + 2_500.0, ancre.1 - 700.0);
        assert!((val - attendu).abs() < 1e-9, "{val} contre {attendu}");
        assert!(sigma.is_finite() && sigma > 0.0);
        let alignes = [
            (2_000.0, -2_000.0, 0.0, 0.01),
            (5_000.0, -2_000.0, 0.0, 0.01),
        ];
        assert!(surface_ancree(ancre, &alignes).is_none());
    }

    #[test]
    fn barycentre_ecef_projete_a_l_origine() {
        let lat0 = 43.6_f64.to_radians();
        let lon0 = 1.4_f64.to_radians();
        let r = 6_378_137.0;
        let mut pts = Vec::new();
        for (est, nord) in [(0.0, 0.0), (20_000.0, 0.0), (0.0, 20_000.0)] {
            let g = Geodetic {
                lat: lat0 + nord / r,
                lon: lon0 + est / (r * lat0.cos()),
                h: 150.0,
            };
            pts.push(g.to_ecef());
        }
        let plan = Plan::du_reseau(&pts).expect("plan");
        let mut c = [0.0; 3];
        for p in &pts {
            c = add(&c, &scale(p, 1.0 / 3.0));
        }
        let (e, n) = plan.projeter(&c);
        assert!(e.abs() < 1e-6 && n.abs() < 1e-6, "{e} {n}");
    }
}
