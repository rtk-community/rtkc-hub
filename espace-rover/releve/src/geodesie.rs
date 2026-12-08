//! Projections françaises officielles sur l'ellipsoïde IAG GRS 1980 (RGF93) : Lambert-93
//! (EPSG:2154) et les coniques conformes 9 zones CC42 à CC50 (EPSG:3942 à 3950). Conique conforme
//! de Lambert sécante (« 2SP »), formules de l'IGN (notes ALG0054, ALG0063) et de Snyder ;
//! vérifiées contre PROJ 9.8.1 au dixième de millimètre (essais ci-dessous).
//!
//! Les coordonnées géographiques doivent être en **RGF93 v2b** (ETRF2000) : c'est le repère des
//! bases Centipède et RTK Community, donc celui d'une position RTK sur ces bases. Une position dans un
//! autre repère (ITRF2020, environ 1 m d'écart en 2026) donnerait un Lambert faux d'autant.

use std::f64::consts::{FRAC_PI_2, FRAC_PI_4};

/// Demi-grand axe de l'ellipsoïde GRS 1980 (m).
pub const A: f64 = 6_378_137.0;
/// Aplatissement de l'ellipsoïde GRS 1980.
pub const F: f64 = 1.0 / 298.257_222_101;

fn e2() -> f64 {
    F * (2.0 - F)
}

fn e() -> f64 {
    e2().sqrt()
}

/// Projection plane.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Projection {
    Lambert93,
    /// Conique conforme 9 zones : 42 à 50 (latitude du parallèle d'origine).
    Cc(u8),
}

impl Projection {
    /// « L93 », « LAMBERT93 », « CC46 », « EPSG:2154 », « 3946 »…
    pub fn parse(s: &str) -> Option<Self> {
        let u = s.trim().to_ascii_uppercase().replace(['-', ' ', '_'], "");
        let u = u.strip_prefix("EPSG:").unwrap_or(&u).to_string();
        match u.as_str() {
            "L93" | "LAMBERT93" | "RGF93LAMBERT93" | "2154" => Some(Self::Lambert93),
            _ => {
                let z: u8 = if let Some(z) = u.strip_prefix("CC") {
                    z.parse().ok()?
                } else {
                    let code: u16 = u.parse().ok()?;
                    u8::try_from(code.checked_sub(3900)?).ok()?
                };
                (42..=50).contains(&z).then_some(Self::Cc(z))
            }
        }
    }

    pub fn name(self) -> String {
        match self {
            Self::Lambert93 => "Lambert-93".into(),
            Self::Cc(z) => format!("CC{z}"),
        }
    }

    pub fn epsg(self) -> u16 {
        match self {
            Self::Lambert93 => 2154,
            Self::Cc(z) => 3900 + z as u16,
        }
    }

    /// Zone CC conseillée pour une latitude : celle dont le parallèle d'origine est le plus proche.
    pub fn cc_for(lat: f64) -> Self {
        Self::Cc(lat.round().clamp(42.0, 50.0) as u8)
    }

    fn params(self) -> Lcc {
        match self {
            Self::Lambert93 => Lcc::new(46.5, 3.0, 49.0, 44.0, 700_000.0, 6_600_000.0),
            Self::Cc(z) => {
                let lat0 = z as f64;
                Lcc::new(
                    lat0,
                    3.0,
                    lat0 - 0.75,
                    lat0 + 0.75,
                    1_700_000.0,
                    (z as f64 - 41.0) * 1_000_000.0 + 200_000.0,
                )
            }
        }
    }

    /// Géographiques RGF93 (degrés) → plan (E, N en mètres).
    pub fn forward(self, lat: f64, lon: f64) -> Plan {
        self.params().forward(lat, lon)
    }

    /// Plan (E, N) → géographiques RGF93 (degrés).
    pub fn inverse(self, e: f64, n: f64) -> (f64, f64) {
        self.params().inverse(e, n)
    }
}

/// Coordonnées planes et éléments de la projection au point.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Plan {
    pub e: f64,
    pub n: f64,
    /// Facteur d'échelle (longueur plane / longueur sur l'ellipsoïde).
    pub k: f64,
    /// Convergence des méridiens (degrés) : angle entre le nord du quadrillage et le nord
    /// géographique, positif à l'est du méridien d'origine.
    pub convergence_deg: f64,
}

/// Conique conforme de Lambert sécante.
struct Lcc {
    lon0: f64,
    x0: f64,
    y0: f64,
    n: f64,
    /// a·F (rayon de la projection pour t = 1).
    af: f64,
    rho0: f64,
}

/// t(φ) = tan(π/4 − φ/2) / ((1 − e sin φ)/(1 + e sin φ))^(e/2) = exp(−latitude isométrique).
fn t_of(phi: f64) -> f64 {
    let es = e() * phi.sin();
    (FRAC_PI_4 - phi / 2.0).tan() / ((1.0 - es) / (1.0 + es)).powf(e() / 2.0)
}

fn m_of(phi: f64) -> f64 {
    phi.cos() / (1.0 - e2() * phi.sin().powi(2)).sqrt()
}

impl Lcc {
    fn new(lat0: f64, lon0: f64, lat1: f64, lat2: f64, x0: f64, y0: f64) -> Self {
        let (p0, p1, p2) = (lat0.to_radians(), lat1.to_radians(), lat2.to_radians());
        let (m1, m2) = (m_of(p1), m_of(p2));
        let (t0, t1, t2) = (t_of(p0), t_of(p1), t_of(p2));
        let n = (m1.ln() - m2.ln()) / (t1.ln() - t2.ln());
        let af = A * m1 / (n * t1.powf(n));
        Lcc {
            lon0: lon0.to_radians(),
            x0,
            y0,
            n,
            af,
            rho0: af * t0.powf(n),
        }
    }

    fn forward(&self, lat: f64, lon: f64) -> Plan {
        let phi = lat.to_radians();
        let rho = self.af * t_of(phi).powf(self.n);
        let theta = self.n * (lon.to_radians() - self.lon0);
        Plan {
            e: self.x0 + rho * theta.sin(),
            n: self.y0 + self.rho0 - rho * theta.cos(),
            k: rho * self.n / (A * m_of(phi)),
            convergence_deg: theta.to_degrees(),
        }
    }

    fn inverse(&self, x: f64, y: f64) -> (f64, f64) {
        let dx = x - self.x0;
        let dy = self.rho0 - (y - self.y0);
        let rho = dx.hypot(dy).copysign(self.n);
        let t = (rho / self.af).powf(1.0 / self.n);
        let theta = dx.atan2(dy);
        let lon = theta / self.n + self.lon0;
        let mut phi = FRAC_PI_2 - 2.0 * t.atan();
        for _ in 0..30 {
            let es = e() * phi.sin();
            let next = FRAC_PI_2 - 2.0 * (t * ((1.0 - es) / (1.0 + es)).powf(e() / 2.0)).atan();
            let done = (next - phi).abs() < 1e-14;
            phi = next;
            if done {
                break;
            }
        }
        (phi.to_degrees(), lon.to_degrees())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// (lat, lon, E, N) : PROJ 9.8.1, EPSG:4171 → EPSG:2154 (villes, puis points tirés au hasard).
    const L93: &[(f64, f64, f64, f64)] = &[
        (48.8566, 2.3522, 652469.0227, 6862035.2594),
        (43.6047, 1.4442, 574357.8201, 6279642.9723),
        (45.1885, 5.7245, 913924.1012, 6458045.1580),
        (47.2184, -1.5536, 355577.8016, 6689723.1029),
        (49.4431, 1.0993, 562122.0930, 6928734.0866),
        (42.6977, 2.8956, 691435.0723, 6177571.5064),
        (50.6292, 3.0573, 704061.1459, 7059136.5895),
        (44.8378, -0.5792, 417241.5391, 6421813.3459),
        (46.5, 3.0, 700000.0000, 6600000.0000),
        (48.5734, 7.7521, 1050362.6954, 6840899.6472),
        (47.719245, 4.794873, 834558.3973, 6736957.6007),
        (49.218184, 7.363364, 1017772.4409, 6910835.5345),
        (48.737118, 7.10576, 1001809.7147, 6856403.4607),
        (42.552345, 1.25997, 556904.0057, 6162974.6882),
        (50.507203, 3.606874, 743116.3317, 7045708.0170),
        (50.137834, -3.250964, 253096.2047, 7022100.3503),
        (46.380901, -1.543868, 350963.4830, 6596818.8784),
        (47.030719, 2.646447, 673150.1132, 6659002.9237),
        (42.414093, -1.925859, 294179.9937, 6158680.1244),
        (44.731497, 7.029221, 1018883.4238, 6411734.1114),
    ];

    /// (zone, lat, lon, E, N) : PROJ 9.8.1, EPSG:4171 → EPSG:39zz.
    const CC: &[(u8, f64, f64, f64, f64)] = &[
        (49, 48.8566, 2.3522, 1652467.8689, 8184256.8691),
        (44, 43.6047, 1.4442, 1574404.8784, 3157266.8519),
        (45, 45.1885, 5.7245, 1914055.1781, 4224546.0725),
        (47, 47.2184, -1.5536, 1355306.3600, 6234298.8555),
        (49, 49.4431, 1.0993, 1562182.3594, 8251000.5749),
        (43, 42.6977, 2.8956, 1691446.1216, 2166425.5802),
        (50, 50.6292, 3.0573, 1704054.1985, 9269986.1049),
        (45, 44.8378, -0.5792, 1417111.3522, 4188225.2912),
        (46, 46.5, 3.0, 1700000.0000, 5255574.0521),
        (49, 48.5734, 7.7521, 2050430.4223, 8163534.8762),
        (48, 47.719245, 4.794873, 1834646.1117, 7170353.4700),
        (49, 49.218184, 7.363364, 2017678.3813, 8233394.6846),
        (49, 48.737118, 7.10576, 2001833.9258, 8178932.1048),
        (43, 42.552345, 1.25997, 1557108.6651, 2151754.3321),
        (50, 50.507203, 3.606874, 1743048.3472, 9256588.7506),
        (50, 50.137834, -3.250964, 1253672.0076, 9233992.4520),
        (46, 46.380901, -1.543868, 1350651.8449, 5252303.4808),
        (47, 47.030719, 2.646447, 1673127.9725, 6203475.4125),
        (42, 42.414093, -1.925859, 1294793.1540, 1257651.4847),
        (45, 44.731497, 7.029221, 2019016.3526, 4178097.4927),
    ];

    #[test]
    fn lambert93_conforme_a_proj() {
        for &(lat, lon, e, n) in L93 {
            let p = Projection::Lambert93.forward(lat, lon);
            assert!(
                (p.e - e).abs() < 1e-4 && (p.n - n).abs() < 1e-4,
                "{lat} {lon} : {p:?}"
            );
            let (la, lo) = Projection::Lambert93.inverse(e, n);
            // 1e-9 ° ≈ 0,1 mm.
            assert!(
                (la - lat).abs() < 1e-9 && (lo - lon).abs() < 1e-9,
                "{la} {lo}"
            );
        }
    }

    #[test]
    fn coniques_conformes_9_zones_conformes_a_proj() {
        for &(z, lat, lon, e, n) in CC {
            let pr = Projection::Cc(z);
            let p = pr.forward(lat, lon);
            assert!(
                (p.e - e).abs() < 1e-4 && (p.n - n).abs() < 1e-4,
                "CC{z} {lat} {lon} : {p:?}"
            );
            let (la, lo) = pr.inverse(e, n);
            assert!((la - lat).abs() < 1e-9 && (lo - lon).abs() < 1e-9);
            // 46,5° N est la limite entre CC46 et CC47 : l'une ou l'autre convient.
            if lat.fract() != 0.5 {
                assert_eq!(Projection::cc_for(lat), pr, "zone conseillée");
            }
        }
    }

    #[test]
    fn echelle_convergence_et_noms() {
        // Sur les parallèles automécoïques, k = 1 ; au parallèle d'origine, k < 1.
        let p = Projection::Lambert93.forward(49.0, 3.0);
        assert!((p.k - 1.0).abs() < 1e-12 && p.convergence_deg.abs() < 1e-12);
        let p = Projection::Lambert93.forward(46.5, 3.0);
        assert!(p.k < 1.0 && p.k > 0.9990, "{}", p.k);
        // À l'est du méridien d'origine, le nord du quadrillage tourne vers l'est.
        assert!(Projection::Lambert93.forward(46.5, 7.0).convergence_deg > 2.0);
        assert!((Projection::Cc(46).forward(45.25, 5.0).k - 1.0).abs() < 1e-12);
        for (s, p) in [
            ("L93", Projection::Lambert93),
            ("lambert-93", Projection::Lambert93),
            ("EPSG:2154", Projection::Lambert93),
            ("cc46", Projection::Cc(46)),
            ("3950", Projection::Cc(50)),
        ] {
            assert_eq!(Projection::parse(s), Some(p), "{s}");
        }
        assert_eq!(Projection::parse("CC51"), None);
        assert_eq!(Projection::parse("4326"), None);
        assert_eq!(Projection::Cc(44).epsg(), 3944);
        assert_eq!(Projection::Cc(44).name(), "CC44");
        assert_eq!(Projection::cc_for(41.2), Projection::Cc(42));
        assert_eq!(Projection::cc_for(51.1), Projection::Cc(50));
    }
}
