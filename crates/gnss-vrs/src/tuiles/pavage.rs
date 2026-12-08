//! Pavage hexagonal du territoire, voisinage, et suivi d'un rover avec une marge.
//!
//! Les tuiles sont des hexagones réguliers « pointe en haut » (un sommet au nord), posés sur le
//! plan tangent à une origine fixe (`Pavage::nouveau`). Elles ne dépendent donc pas des bases
//! du réseau : ajouter ou retirer une base ne déplace aucune tuile, et l'identifiant RTCM d'une
//! tuile reste le même d'un jour à l'autre.
//!
//! Coordonnées axiales `(q, r)` et arrondi par coordonnées cubiques : la méthode classique des
//! grilles hexagonales (A. Patel, « Hexagonal Grids », Red Blob Games, 2013 ; même principe que
//! les grilles globales discrètes, Sahr, White et Kimerling, 2003).
//!
//! **Taille.** `rayon_m` est la distance du centre à un sommet : c'est la plus grande distance
//! entre un rover de la tuile et la station virtuelle de la tuile. L'apothème (centre-côté) vaut
//! `rayon·√3/2`, deux centres voisins sont à `rayon·√3`, une tuile couvre `rayon²·3√3/2`.
//!
//! **Marge.** Un rover garde sa tuile tant qu'il n'en est pas sorti de plus de `marge_m`
//! (distance hexagonale au centre ≤ apothème + marge) ; il passe alors dans la tuile qui le
//! contient vraiment. C'est l'hystérésis des changements de cellule en radiotéléphonie
//! (G. P. Pollini, « Trends in handover design », IEEE Communications Magazine, 1996) : un rover
//! qui longe une frontière ne bascule pas à chaque pas.

use gnss_engine::models::{add, Geodetic, V3};

const RACINE3: f64 = 1.732_050_807_568_877_2;

/// Une tuile, en coordonnées axiales.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct Tuile {
    pub q: i32,
    pub r: i32,
}

/// Les six directions axiales, dans l'ordre est, nord-est, nord-ouest, ouest, sud-ouest,
/// sud-est.
const DIRECTIONS: [(i32, i32); 6] = [(1, 0), (1, -1), (0, -1), (-1, 0), (-1, 1), (0, 1)];

impl Tuile {
    pub const fn new(q: i32, r: i32) -> Self {
        Tuile { q, r }
    }

    /// Les six voisines (un côté en commun).
    pub fn voisines(self) -> [Tuile; 6] {
        DIRECTIONS.map(|(dq, dr)| Tuile::new(self.q + dq, self.r + dr))
    }

    /// Nombre de pas de tuile en tuile (0 : la même ; 1 : voisines).
    pub fn pas_vers(self, autre: Tuile) -> i32 {
        let dq = self.q - autre.q;
        let dr = self.r - autre.r;
        (dq.abs() + dr.abs() + (dq + dr).abs()) / 2
    }

    /// Identifiant de station RTCM (12 bits, 1 à 4095). Il est différent pour toutes les tuiles
    /// d'un bloc de 63 × 65 tuiles (plus de 1 000 km de côté avec des tuiles de 10 km) : deux
    /// tuiles qui portent le même sont à 63 pas l'une de l'autre au moins, et un rover qui change
    /// de tuile voit toujours la station changer.
    pub fn identifiant(self) -> u16 {
        // 63 × 65 = 4095 valeurs : 1 à 4095.
        (self.q.rem_euclid(63) * 65 + self.r.rem_euclid(65) + 1) as u16
    }

    /// Nom court, pour les journaux et les fichiers : `T+3-1`.
    pub fn nom(self) -> String {
        format!("T{:+}{:+}", self.q, self.r)
    }
}

/// Le pavage : une origine (centre de la tuile (0, 0)) et une taille.
#[derive(Debug, Clone, Copy)]
pub struct Pavage {
    origine: Geodetic,
    origine_ecef: V3,
    rayon_m: f64,
}

impl Pavage {
    /// `origine` : centre de la tuile (0, 0) (sa hauteur est ignorée) ; `rayon_m` : distance
    /// centre-sommet. `None` si le rayon n'est pas un nombre positif ou l'origine illisible.
    pub fn nouveau(origine: Geodetic, rayon_m: f64) -> Option<Self> {
        if !(rayon_m.is_finite() && rayon_m > 0.0)
            || !origine.lat.is_finite()
            || !origine.lon.is_finite()
        {
            return None;
        }
        let origine = Geodetic {
            lat: origine.lat,
            lon: origine.lon,
            h: 0.0,
        };
        Some(Pavage {
            origine,
            origine_ecef: origine.to_ecef(),
            rayon_m,
        })
    }

    pub fn rayon_m(&self) -> f64 {
        self.rayon_m
    }

    /// Distance du centre au milieu d'un côté.
    pub fn apotheme_m(&self) -> f64 {
        self.rayon_m * RACINE3 / 2.0
    }

    /// Surface d'une tuile (m²).
    pub fn surface_m2(&self) -> f64 {
        1.5 * RACINE3 * self.rayon_m * self.rayon_m
    }

    /// Est et nord (m) d'un point ECEF dans le plan tangent à l'origine.
    pub fn plan(&self, ecef: &V3) -> (f64, f64) {
        let d = [
            ecef[0] - self.origine_ecef[0],
            ecef[1] - self.origine_ecef[1],
            ecef[2] - self.origine_ecef[2],
        ];
        let e = self.origine.to_enu(&d);
        (e[0], e[1])
    }

    /// Tuile qui contient le point (est, nord) du plan.
    pub fn tuile_plan(&self, est: f64, nord: f64) -> Tuile {
        let qf = (RACINE3 / 3.0 * est - nord / 3.0) / self.rayon_m;
        let rf = (2.0 / 3.0 * nord) / self.rayon_m;
        arrondi_cubique(qf, rf)
    }

    /// Tuile qui contient le point ECEF.
    pub fn tuile(&self, ecef: &V3) -> Tuile {
        let (e, n) = self.plan(ecef);
        self.tuile_plan(e, n)
    }

    /// Centre de la tuile dans le plan (est, nord).
    pub fn centre_plan(&self, t: Tuile) -> (f64, f64) {
        let q = f64::from(t.q);
        let r = f64::from(t.r);
        (
            self.rayon_m * RACINE3 * (q + r / 2.0),
            self.rayon_m * 1.5 * r,
        )
    }

    /// Centre de la tuile, ECEF, à `h_m` au-dessus de l'ellipsoïde. Le point est corrigé pour
    /// que sa projection sur le plan tangent tombe exactement sur le centre (à 1 mm près).
    pub fn centre(&self, t: Tuile, h_m: f64) -> V3 {
        let (e0, n0) = self.centre_plan(t);
        self.point_du_plan(e0, n0, h_m)
    }

    /// Point ECEF à `h_m` au-dessus de l'ellipsoïde dont la projection sur le plan tangent tombe
    /// sur (`e0`, `n0`) à 1 mm près.
    fn point_du_plan(&self, e0: f64, n0: f64, h_m: f64) -> V3 {
        let (mut e, mut n) = (e0, n0);
        let mut p = self.origine_ecef;
        for _ in 0..6 {
            let brut = add(&self.origine_ecef, &self.origine.from_enu(&[e, n, 0.0]));
            let mut g = Geodetic::from_ecef(&brut);
            g.h = h_m;
            p = g.to_ecef();
            let (e1, n1) = self.plan(&p);
            if (e0 - e1).abs() < 1e-3 && (n0 - n1).abs() < 1e-3 {
                break;
            }
            e += e0 - e1;
            n += n0 - n1;
        }
        p
    }

    /// Sommets de la tuile dans le plan, en partant du nord, dans le sens des aiguilles d'une
    /// montre.
    pub fn sommets_plan(&self, t: Tuile) -> [(f64, f64); 6] {
        let (ce, cn) = self.centre_plan(t);
        let mut s = [(0.0, 0.0); 6];
        for (k, p) in s.iter_mut().enumerate() {
            let az = (60.0 * k as f64).to_radians();
            *p = (ce + self.rayon_m * az.sin(), cn + self.rayon_m * az.cos());
        }
        s
    }

    /// Sommets de la tuile en latitude et longitude (degrés, sur l'ellipsoïde), dans l'ordre de
    /// [`Pavage::sommets_plan`] : les points dont la projection sur le plan tangent est un sommet
    /// de l'hexagone, ceux-là mêmes qui bornent la tuile pour [`Pavage::tuile`].
    pub fn sommets(&self, t: Tuile) -> [(f64, f64); 6] {
        self.sommets_plan(t).map(|(e, n)| {
            let g = Geodetic::from_ecef(&self.point_du_plan(e, n, 0.0));
            (g.lat.to_degrees(), g.lon.to_degrees())
        })
    }

    /// Distance hexagonale du point au centre de la tuile : la plus grande projection sur les
    /// trois normales aux côtés. Elle vaut l'apothème sur le bord de la tuile.
    pub fn norme_hex(&self, t: Tuile, est: f64, nord: f64) -> f64 {
        let (ce, cn) = self.centre_plan(t);
        let x = est - ce;
        let y = nord - cn;
        let a = x.abs();
        let b = (0.5 * x + RACINE3 / 2.0 * y).abs();
        let c = (-0.5 * x + RACINE3 / 2.0 * y).abs();
        a.max(b).max(c)
    }

    /// Vrai si le point est dans la tuile agrandie de `marge_m` sur chaque côté.
    pub fn dans(&self, t: Tuile, est: f64, nord: f64, marge_m: f64) -> bool {
        self.norme_hex(t, est, nord) <= self.apotheme_m() + marge_m.max(0.0)
    }

    /// Distance (m) du point ECEF au centre de la tuile, dans le plan.
    pub fn distance_centre_m(&self, t: Tuile, ecef: &V3) -> f64 {
        let (e, n) = self.plan(ecef);
        let (ce, cn) = self.centre_plan(t);
        (e - ce).hypot(n - cn)
    }
}

fn arrondi_cubique(qf: f64, rf: f64) -> Tuile {
    let sf = -qf - rf;
    let mut q = qf.round();
    let mut r = rf.round();
    let s = sf.round();
    let dq = (q - qf).abs();
    let dr = (r - rf).abs();
    let ds = (s - sf).abs();
    if dq > dr && dq > ds {
        q = -r - s;
    } else if dr > ds {
        r = -q - s;
    }
    Tuile::new(q as i32, r as i32)
}

/// Tuile d'un rover, avec la marge.
#[derive(Debug, Clone, Copy, Default)]
pub struct Affectation {
    pub tuile: Option<Tuile>,
    /// Changements de tuile depuis la première position.
    pub changements: u32,
}

impl Affectation {
    /// Nouvelle position (plan du pavage). Rend `Some((ancienne, nouvelle))` si le rover change
    /// de tuile ; la première position n'est pas un changement.
    pub fn suivre(
        &mut self,
        pavage: &Pavage,
        est: f64,
        nord: f64,
        marge_m: f64,
    ) -> Option<(Tuile, Tuile)> {
        if !est.is_finite() || !nord.is_finite() {
            return None;
        }
        match self.tuile {
            None => {
                self.tuile = Some(pavage.tuile_plan(est, nord));
                None
            }
            Some(t) if pavage.dans(t, est, nord, marge_m) => None,
            Some(t) => {
                let n = pavage.tuile_plan(est, nord);
                self.tuile = Some(n);
                self.changements += 1;
                Some((t, n))
            }
        }
    }
}

#[cfg(test)]
mod essais {
    use super::*;

    fn pavage(rayon_km: f64) -> Pavage {
        Pavage::nouveau(
            Geodetic {
                lat: 43.6_f64.to_radians(),
                lon: 3.9_f64.to_radians(),
                h: 0.0,
            },
            rayon_km * 1e3,
        )
        .expect("pavage")
    }

    #[test]
    fn chaque_centre_est_dans_sa_tuile_et_les_voisines_se_touchent() {
        for rayon in [10.0, 15.0, 20.0] {
            let p = pavage(rayon);
            for q in -4..=4 {
                for r in -4..=4 {
                    let t = Tuile::new(q, r);
                    let (e, n) = p.centre_plan(t);
                    assert_eq!(p.tuile_plan(e, n), t);
                    assert!(p.norme_hex(t, e, n) < 1e-6);
                    for v in t.voisines() {
                        assert_eq!(t.pas_vers(v), 1);
                        let (ve, vn) = p.centre_plan(v);
                        // Deux centres voisins sont à rayon·√3.
                        let d = (ve - e).hypot(vn - n);
                        assert!((d - rayon * 1e3 * RACINE3).abs() < 1e-6, "{d}");
                        // Le milieu de deux centres voisins est sur le bord des deux tuiles.
                        let (me, mn) = ((e + ve) / 2.0, (n + vn) / 2.0);
                        assert!((p.norme_hex(t, me, mn) - p.apotheme_m()).abs() < 1e-6);
                        assert!((p.norme_hex(v, me, mn) - p.apotheme_m()).abs() < 1e-6);
                    }
                }
            }
        }
    }

    #[test]
    fn un_point_appartient_a_la_tuile_du_centre_le_plus_proche() {
        // Pavage de Voronoï : la tuile d'un point est celle du centre le plus proche.
        let p = pavage(10.0);
        let mut graine = 12345_u64;
        let mut tirer = || {
            graine = graine
                .wrapping_mul(6_364_136_223_846_793_005)
                .wrapping_add(1_442_695_040_888_963_407);
            ((graine >> 11) as f64 / (1u64 << 53) as f64 - 0.5) * 120e3
        };
        for _ in 0..5_000 {
            let (e, n) = (tirer(), tirer());
            let t = p.tuile_plan(e, n);
            let d = |u: Tuile| {
                let (ce, cn) = p.centre_plan(u);
                (e - ce).hypot(n - cn)
            };
            let dt = d(t);
            for v in t.voisines() {
                assert!(
                    dt <= d(v) + 1e-6,
                    "({e}, {n}) : {t:?} à {dt}, {v:?} à {}",
                    d(v)
                );
            }
            assert!(dt <= p.rayon_m() + 1e-6);
            assert!(p.dans(t, e, n, 0.0));
        }
    }

    #[test]
    fn les_sommets_sont_au_rayon_et_un_sommet_est_au_nord() {
        let p = pavage(15.0);
        let t = Tuile::new(2, -1);
        let (ce, cn) = p.centre_plan(t);
        let s = p.sommets_plan(t);
        assert!((s[0].0 - ce).abs() < 1e-6 && (s[0].1 - cn - 15e3).abs() < 1e-6);
        for (e, n) in s {
            assert!(((e - ce).hypot(n - cn) - 15e3).abs() < 1e-6);
            assert!((p.norme_hex(t, e, n) - p.apotheme_m()).abs() < 1e-6);
        }
        assert!((p.surface_m2() - 1.5 * RACINE3 * 225e6).abs() < 1.0);
    }

    #[test]
    fn le_centre_ecef_retombe_sur_le_centre_du_plan() {
        let p = pavage(10.0);
        for t in [Tuile::new(0, 0), Tuile::new(5, -3), Tuile::new(-8, 8)] {
            for h in [0.0, 60.0, 900.0] {
                let c = p.centre(t, h);
                let (e, n) = p.plan(&c);
                let (ce, cn) = p.centre_plan(t);
                assert!((e - ce).abs() < 2e-3 && (n - cn).abs() < 2e-3, "{e} {n}");
                assert!((Geodetic::from_ecef(&c).h - h).abs() < 1e-3);
                assert_eq!(p.tuile(&c), t);
            }
        }
    }

    #[test]
    fn identifiants_differents_dans_le_voisinage() {
        let mut vus = std::collections::BTreeMap::new();
        for q in -31..=32 {
            for r in -31..=32 {
                let id = Tuile::new(q, r).identifiant();
                assert!((1..=4095).contains(&id));
                if let Some(autre) = vus.insert(id, (q, r)) {
                    // Seul doublon possible : à 63 tuiles de distance.
                    let a = Tuile::new(autre.0, autre.1);
                    assert!(
                        a.pas_vers(Tuile::new(q, r)) >= 63,
                        "{autre:?} et ({q}, {r})"
                    );
                }
            }
        }
        let t = Tuile::new(0, 0);
        for v in t.voisines() {
            assert_ne!(v.identifiant(), t.identifiant());
        }
    }

    #[test]
    fn la_marge_evite_les_bascules_en_bordure() {
        let p = pavage(10.0);
        let t0 = Tuile::new(0, 0);
        let t1 = Tuile::new(1, 0); // voisine à l'est
        let bord = p.apotheme_m();
        // Un rover qui zigzague à ±300 m autour du bord est-ouest.
        let mut sans = Affectation::default();
        let mut avec = Affectation::default();
        for k in 0..200 {
            let x = bord + if k % 2 == 0 { -300.0 } else { 300.0 };
            sans.suivre(&p, x, 0.0, 0.0);
            avec.suivre(&p, x, 0.0, 500.0);
        }
        let x = bord + 300.0;
        assert!(sans.changements >= 150, "{}", sans.changements);
        assert_eq!(avec.changements, 0);
        assert_eq!(avec.tuile, Some(t0));
        // Il passe franchement : un seul changement, vers la voisine.
        let mut changement = None;
        for k in 0..40 {
            let c = avec.suivre(&p, x + 100.0 * f64::from(k), 0.0, 500.0);
            if c.is_some() {
                assert!(changement.is_none(), "deux changements");
                changement = c;
            }
        }
        assert_eq!(changement, Some((t0, t1)));
        // Et il ne revient pas tant qu'il ne repasse pas 500 m au-delà du bord.
        assert!(avec.suivre(&p, bord - 400.0, 0.0, 500.0).is_none());
        assert_eq!(avec.suivre(&p, bord - 600.0, 0.0, 500.0), Some((t1, t0)));
    }
}
