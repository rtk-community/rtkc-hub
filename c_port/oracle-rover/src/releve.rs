//! Oracle de `releve` : géodésie, géoïde, implantation, moyenne, repères, bloc `fr`, opérations
//! JSON (`Session::call`) ; les couches GeoPackage sont dans `couches.rs`.

use std::io::Write;

use releve::geodesie::Projection;
use releve::geoide::{altitude_ngf, Grid};
use releve::implantation::{intersection, vers_ligne, vers_point, Pt};
use releve::moyenne::{moyenne, Epoque, Regles};
use releve::repere;
use serde_json::{json, Value};

use crate::tok::{Corpus, Rng, W};

/// Zone : `L` pour Lambert-93, sinon le numéro CC (`cc_for(NaN)` rend `Cc(0)`).
fn zone(p: Projection) -> String {
    match p {
        Projection::Lambert93 => "L".into(),
        Projection::Cc(z) => z.to_string(),
    }
}

fn proj_of(z: u64) -> Projection {
    if z == 0 {
        Projection::Lambert93
    } else {
        Projection::Cc(z as u8)
    }
}

/// Latitude/longitude : France, monde, bords, valeurs spéciales.
fn lat_fr(g: &mut Rng) -> f64 {
    match g.below(10) {
        0 => g.f64_any(),
        1 => g.f64_in(90.0),
        2 => *g.pick(&[41.0, 51.6, 42.0, 50.0, 46.5, 41.3333, 51.0, 42.5, 49.5, 43.5]),
        _ => 41.0 + (g.next() % 1_000_000) as f64 * 1.06e-5,
    }
}

fn lon_fr(g: &mut Rng) -> f64 {
    match g.below(10) {
        0 => g.f64_any(),
        1 => g.f64_in(180.0),
        2 => *g.pick(&[-6.0, 10.0, 3.0, 8.0, 9.5, -5.1, 2.3522]),
        _ => -6.0 + (g.next() % 1_000_000) as f64 * 1.6e-5,
    }
}

fn str_pick(g: &mut Rng, v: &[&str]) -> String {
    g.pick(v).to_string()
}

fn proj_text(g: &mut Rng) -> String {
    const L: &[&str] = &[
        "L93", "l93", " lambert-93 ", "LAMBERT93", "EPSG:2154", "epsg:2154", "2154", "3942", "3946", "3950",
        "3941", "3951", "CC42", "cc46", "CC50", "cc+46", "CC046", "cc 4 6", "CC_4-6", "CC51", "CC41", "4326",
        "RGF93 Lambert-93", "rgf93_lambert93", "", "EPSG:", "CC", "\u{a0}L93\u{a0}", "L93\u{301}", "3900",
        "4155", "65535", "65536", "CC256", "é", "EPSG:3945", "EPSG:CC45", "+3944", "CC-+45", "\u{3000}cc47",
        "epsg :2154", "cc4\u{a0}7", "CC 50", "CC\t45",
    ];
    match g.below(6) {
        0 => {
            let n = g.below(8) as usize;
            String::from_utf8_lossy(&g.bytes(n)).into_owned()
        }
        1 => format!("CC{}", g.below(300)),
        2 => format!("{}", 3800 + g.below(400)),
        _ => str_pick(g, L),
    }
}

fn pt(g: &mut Rng, scale: f64) -> Pt {
    let mut e = g.f64_in(scale);
    let mut n = g.f64_in(scale);
    if g.below(15) == 0 {
        e = g.f64_any();
    }
    if g.below(15) == 0 {
        n = g.f64_any();
    }
    let alt = match g.below(4) {
        0 => None,
        1 => Some(g.f64_any()),
        _ => Some(g.f64_in(500.0)),
    };
    Pt { e, n, alt }
}

fn pt_in(i: &mut W, p: &Pt) {
    i.f(p.e).f(p.n).of(p.alt);
}

fn geodesie<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x2154_3946);
    for _ in 0..3000 {
        let s = proj_text(&mut g);
        let mut i = W::new();
        i.x(s.as_bytes());
        let mut o = W::new();
        match Projection::parse(&s) {
            Some(p) => {
                o.t(zone(p)).x(p.name().as_bytes()).t(p.epsg());
            }
            None => {
                o.none();
            }
        }
        c.case("rl_proj_parse", &i, &o);
    }
    for _ in 0..4000 {
        let lat = lat_fr(&mut g);
        let mut i = W::new();
        i.f(lat);
        let mut o = W::new();
        o.t(zone(Projection::cc_for(lat)));
        c.case("rl_cc_for", &i, &o);
    }
    for k in 0..30000 {
        let p = match (k % 10, g.below(40)) {
            (0, _) => Projection::Lambert93,
            (_, 0) => Projection::Cc(0),
            _ => proj_of(42 + g.below(9)),
        };
        let (lat, lon) = (lat_fr(&mut g), lon_fr(&mut g));
        let pl = p.forward(lat, lon);
        let mut i = W::new();
        i.t(zone(p)).f(lat).f(lon);
        let mut o = W::new();
        o.fc(pl.e).fc(pl.n).fc(pl.k).fc(pl.convergence_deg);
        c.case("rl_proj_forward", &i, &o);
        // Inverse : du point projeté (aller-retour), puis de points quelconques.
        let (e, n) = if g.below(3) == 0 {
            (g.f64_any(), g.f64_any())
        } else if g.below(2) == 0 {
            (pl.e + g.f64_in(1e5), pl.n + g.f64_in(1e5))
        } else {
            (pl.e, pl.n)
        };
        let (la, lo) = p.inverse(e, n);
        let mut i = W::new();
        i.t(zone(p)).f(e).f(n);
        let mut o = W::new();
        o.fc(la).fc(lo);
        c.case("rl_proj_inverse", &i, &o);
    }
}

fn grid_bytes(g: &mut Rng) -> Vec<u8> {
    let cols = 2 + g.below(6) as u32;
    let rows = 2 + g.below(6) as u32;
    let mut b = b"MGRD".to_vec();
    b.extend_from_slice(&[1, 0, 0, 0]);
    for v in [g.f64_in(10.0), 40.0 + g.f64_in(10.0), 0.1 + g.below(10) as f64 * 0.05, 0.1 + g.below(10) as f64 * 0.025] {
        b.extend_from_slice(&v.to_le_bytes());
    }
    b.extend_from_slice(&cols.to_le_bytes());
    b.extend_from_slice(&rows.to_le_bytes());
    for _ in 0..cols * rows {
        let v = if g.below(20) == 0 { f32::from_bits(g.next() as u32) } else { 40.0 + g.f64_in(15.0) as f32 };
        b.extend_from_slice(&v.to_le_bytes());
    }
    match g.below(12) {
        0 => {
            let n = g.below(b.len() as u64) as usize;
            b.truncate(n)
        }
        1 => b[4] = 2,
        2 => b[0] = b'X',
        3 => b.push(0),
        4 => {
            b[40..44].copy_from_slice(&1u32.to_le_bytes());
        }
        5 => {
            // 4 × cols × rows déborde en usize (à repli) : taille incohérente.
            b[40..44].copy_from_slice(&u32::MAX.to_le_bytes());
            b[44..48].copy_from_slice(&u32::MAX.to_le_bytes());
        }
        _ => {}
    }
    b
}

fn geoide<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x4D47_5244);
    for _ in 0..1500 {
        let b = grid_bytes(&mut g);
        let mut i = W::new();
        i.x(&b);
        let mut pts = Vec::new();
        let mut o = W::new();
        match Grid::parse(&b) {
            Err(e) => {
                o.t("E").x(e.to_string().as_bytes());
            }
            Ok(gr) => {
                o.t("G").f(gr.lon0).f(gr.lat0).f(gr.dlon).f(gr.dlat).t(gr.cols).t(gr.rows);
                for k in 0..12 {
                    let (lat, lon) = match k {
                        0 => (gr.lat0, gr.lon0),
                        1 => (gr.lat0 - (gr.rows - 1) as f64 * gr.dlat, gr.lon0 + (gr.cols - 1) as f64 * gr.dlon),
                        2 => (gr.lat0 - g.below(gr.rows as u64) as f64 * gr.dlat, gr.lon0 + g.below(gr.cols as u64) as f64 * gr.dlon),
                        3 => (gr.lat0 + 1e-12, gr.lon0 - 1e-12),
                        4 => (g.f64_any(), g.f64_any()),
                        _ => (
                            gr.lat0 - g.f64_in(1.0).abs() * (gr.rows as f64) * gr.dlat,
                            gr.lon0 + g.f64_in(1.0).abs() * (gr.cols as f64) * gr.dlon,
                        ),
                    };
                    pts.push((lat, lon));
                    o.of(gr.value(lat, lon).map(|v| if v.is_nan() { f64::NAN } else { v }));
                }
            }
        }
        // Points demandés recopiés dans l'entrée (le C les relit).
        let mut i2 = W::new();
        i2.x(&b).t(pts.len());
        for (a, b2) in &pts {
            i2.f(*a).f(*b2);
        }
        let _ = i;
        c.case("rl_grid", &i2, &o);
    }
    for k in 0..20000 {
        let (lat, lon) = if k % 3 == 0 {
            (41.3 + g.f64_in(1.0).abs() * 1.8, 8.4 + g.f64_in(1.0).abs() * 1.3)
        } else {
            (lat_fr(&mut g), lon_fr(&mut g))
        };
        let h = match g.below(4) {
            0 => None,
            1 => Some(g.f64_any()),
            _ => Some(g.f64_in(3000.0)),
        };
        let mut i = W::new();
        i.f(lat).f(lon).of(h);
        let mut o = W::new();
        match altitude_ngf(lat, lon, h) {
            None => {
                o.none();
            }
            Some(a) => {
                o.x(a.grille.as_bytes()).x(a.systeme.as_bytes()).fc(a.n);
                match a.h {
                    Some(v) => o.fc(v),
                    None => o.none(),
                };
            }
        }
        c.case("rl_altitude", &i, &o);
        let mut o = W::new();
        o.x(releve::position_fr(lat, lon, h).to_string().as_bytes());
        c.case("rl_position_fr", &i, &o);
    }
}

fn implantation<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x1A7_0A7);
    for _ in 0..8000 {
        let s = *g.pick(&[1.0, 1e3, 1e6, 1e-7]);
        let (p, q) = (pt(&mut g, s), pt(&mut g, s));
        let mut i = W::new();
        pt_in(&mut i, &p);
        pt_in(&mut i, &q);
        let v = vers_point(p, q);
        let mut o = W::new();
        o.fc(v.distance_m).fc(v.gisement_deg).fc(v.de_m).fc(v.dn_m);
        match v.dalt_m {
            Some(x) => o.fc(x),
            None => o.none(),
        };
        o.x(serde_json::to_value(&v).unwrap().to_string().as_bytes());
        c.case("rl_vers_point", &i, &o);
        let r = pt(&mut g, s);
        let b = if g.below(10) == 0 { q } else { r };
        let mut i = W::new();
        pt_in(&mut i, &p);
        pt_in(&mut i, &q);
        pt_in(&mut i, &b);
        let mut o = W::new();
        // Longueur NaN : `s.clamp(0.0, l)` panique (défaut du Rust, noté « P »).
        let r = std::panic::catch_unwind(|| vers_ligne(p, q, b));
        match r {
            Err(_) => {
                o.t("P");
            }
            Ok(None) => {
                o.none();
            }
            Ok(Some(l)) => {
                o.fc(l.abscisse_m).fc(l.ecart_m).fc(l.longueur_m).fc(l.distance_segment_m);
                match l.alt_projet {
                    Some(x) => o.fc(x),
                    None => o.none(),
                };
                o.x(serde_json::to_value(&l).unwrap().to_string().as_bytes());
            }
        }
        c.case("rl_vers_ligne", &i, &o);
        let d = pt(&mut g, s);
        let d = if g.below(8) == 0 { Pt { e: b.e + (q.e - p.e), n: b.n + (q.n - p.n), alt: None } } else { d };
        let mut i = W::new();
        for x in [&p, &q, &b, &d] {
            pt_in(&mut i, x);
        }
        let mut o = W::new();
        match intersection(p, q, b, d) {
            None => {
                o.none();
            }
            Some(k) => {
                o.fc(k.point.e).fc(k.point.n);
                match k.point.alt {
                    Some(x) => o.fc(x),
                    None => o.none(),
                };
                o.fc(k.angle_deg).fc(k.t).fc(k.s);
            }
        }
        c.case("rl_intersection", &i, &o);
    }
}

const QUALITES: &[&str] = &["fixed", "float", "dgnss", "autonomous", "none", "", "Fixed", "rtk", "fixed "];

fn epoque(g: &mut Rng, base: (f64, f64)) -> Epoque {
    let opt = |g: &mut Rng, m: f64| match g.below(5) {
        0 => None,
        1 => Some(g.f64_any()),
        _ => Some(g.f64_in(m).abs()),
    };
    Epoque {
        lat: if g.below(30) == 0 { g.f64_any() } else { base.0 + g.f64_in(1e-6) },
        lon: if g.below(30) == 0 { g.f64_any() } else { base.1 + g.f64_in(1e-6) },
        h: match g.below(5) {
            0 => None,
            1 => Some(g.f64_any()),
            _ => Some(300.0 + g.f64_in(0.05)),
        },
        qualite: g.pick(QUALITES).to_string(),
        sigma_lat: opt(g, 0.02),
        sigma_lon: opt(g, 0.02),
        sigma_h: opt(g, 0.05),
        age: match g.below(6) {
            0 => None,
            1 => Some(g.f64_any()),
            2 => Some(*g.pick(&[0.0, -0.0, 10.0, 10.000001, 15.0, 2.5, 9.5])),
            _ => Some(g.f64_in(20.0).abs()),
        },
        satellites: match g.below(4) {
            0 => None,
            1 => Some(g.next() as u32),
            _ => Some(g.below(40) as u32),
        },
    }
}

fn ep_in(i: &mut W, e: &Epoque) {
    i.f(e.lat).f(e.lon).of(e.h).x(e.qualite.as_bytes()).of(e.sigma_lat).of(e.sigma_lon).of(e.sigma_h).of(e.age);
    match e.satellites {
        Some(s) => i.t(s),
        None => i.none(),
    };
}

fn regles(g: &mut Rng) -> Regles {
    if g.below(3) == 0 {
        return Regles::default();
    }
    Regles {
        fixe_seulement: g.below(2) == 0,
        epoques_min: g.below(12) as usize,
        dispersion_max_m: match g.below(4) {
            0 => None,
            1 => Some(g.f64_any()),
            _ => Some(g.f64_in(0.1).abs()),
        },
        age_max_s: match g.below(4) {
            0 => None,
            1 => Some(g.f64_any()),
            _ => Some(g.f64_in(20.0).abs()),
        },
    }
}

fn moyennes<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x40_7E77E);
    for _ in 0..6000 {
        let base = (lat_fr(&mut g), lon_fr(&mut g));
        let n = g.below(14) as usize;
        let ep: Vec<Epoque> = (0..n).map(|_| epoque(&mut g, base)).collect();
        let r = regles(&mut g);
        let hi = if g.below(5) == 0 { g.f64_any() } else { g.f64_in(2.0) };
        let mut i = W::new();
        i.t(n);
        for e in &ep {
            ep_in(&mut i, e);
        }
        i.b(r.fixe_seulement).t(r.epoques_min).of(r.dispersion_max_m).of(r.age_max_s).f(hi);
        let mut o = W::new();
        match moyenne(&ep, hi, &r) {
            None => {
                o.none();
            }
            Some(m) => {
                o.fc(m.lat).fc(m.lon);
                for v in [m.h] {
                    match v {
                        Some(x) => o.fc(x),
                        None => o.none(),
                    };
                }
                o.fc(m.hauteur_instrument).t(m.epoques_recues).t(m.epoques).fc(m.part_fixe).x(m.qualite.as_bytes());
                for v in [m.ecart_e, m.ecart_n, m.ecart_u, m.sigma_h, m.sigma_v, m.age_max_s, m.satellites] {
                    match v {
                        Some(x) => o.fc(x),
                        None => o.none(),
                    };
                }
                o.t(m.refus.len());
                for s in &m.refus {
                    o.x(s.as_bytes());
                }
                o.x(serde_json::to_value(&m).unwrap().to_string().as_bytes());
            }
        }
        c.case("rl_moyenne", &i, &o);
    }
}

fn atx_line(left: &str, label: &str) -> String {
    format!("{left:<60}{label}\n")
}

fn repere_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x17F2_020);
    const NOMS: &[&str] = &[
        "ITRF2020", "itrf2020", "IGS20", "igs-20", "ITRF", "ETRF2000", "ETRS89", "RGF93", "RGF93 v2", "RGF93 v2b",
        "rgf93_v2b", "NAD83", "", "ITRF2014", "é", "R.G.F.9.3", "ITRF 2020 ", "rgf93v2b\u{301}",
    ];
    for _ in 0..1500 {
        let s = if g.below(5) == 0 {
            { let n = g.below(10) as usize; String::from_utf8_lossy(&g.bytes(n)).into_owned() }
        } else {
            g.pick(NOMS).to_string()
        };
        let mut i = W::new();
        i.x(s.as_bytes());
        let mut o = W::new();
        match repere::Repere::parse(&s) {
            None => o.none(),
            Some(repere::Repere::Itrf2020) => o.t(0),
            Some(repere::Repere::Etrf2000) => o.t(1),
        };
        c.case("rl_repere_parse", &i, &o);
    }
    for _ in 0..15000 {
        let (lat, lon) = (if g.below(4) == 0 { g.f64_in(90.0) } else { lat_fr(&mut g) }, lon_fr(&mut g));
        let h = if g.below(8) == 0 { g.f64_any() } else { g.f64_in(5000.0) };
        let year = if g.below(8) == 0 { g.f64_any() } else { 2000.0 + g.f64_in(40.0).abs() };
        let xyz = repere::geodesique_vers_xyz(lat, lon, h);
        let mut i = W::new();
        i.f(lat).f(lon).f(h);
        let mut o = W::new();
        o.fc(xyz[0]).fc(xyz[1]).fc(xyz[2]);
        c.case("rl_xyz", &i, &o);
        let p = if g.below(6) == 0 {
            [g.f64_any(), g.f64_any(), if g.below(3) == 0 { 0.0 } else { g.f64_any() }]
        } else if g.below(10) == 0 {
            [0.0, 0.0, g.f64_in(7e6)]
        } else {
            xyz
        };
        let (a, b, hh) = repere::xyz_vers_geodesique(p);
        let mut i = W::new();
        i.f(p[0]).f(p[1]).f(p[2]);
        let mut o = W::new();
        o.fc(a).fc(b).fc(hh);
        c.case("rl_geod", &i, &o);
        let q = repere::itrf2020_vers_rgf93(p, year);
        let r = repere::rgf93_vers_itrf2020(p, year);
        let mut i = W::new();
        i.f(p[0]).f(p[1]).f(p[2]).f(year);
        let mut o = W::new();
        o.fc(q[0]).fc(q[1]).fc(q[2]).fc(r[0]).fc(r[1]).fc(r[2]);
        c.case("rl_helmert", &i, &o);
        let dep = if g.below(2) == 0 { repere::Repere::Itrf2020 } else { repere::Repere::Etrf2000 };
        let (l2, o2, h2, e) = repere::deplacer(lat, lon, h, year, dep);
        let mut i = W::new();
        i.f(lat).f(lon).f(h).f(year).t(if dep == repere::Repere::Itrf2020 { 0 } else { 1 });
        let mut o = W::new();
        o.fc(l2).fc(o2).fc(h2).fc(e);
        c.case("rl_deplacer", &i, &o);
        let pco = repere::Pco { nord_m: g.f64_in(0.01), est_m: g.f64_in(0.01), haut_m: g.f64_in(0.2) };
        let pco = if g.below(10) == 0 { repere::Pco { nord_m: g.f64_any(), est_m: g.f64_any(), haut_m: g.f64_any() } } else { pco };
        let arp = if g.below(6) == 0 { g.f64_any() } else { g.f64_in(3.0) };
        let (a2, b2, c2) = repere::au_sol(lat, lon, h, arp, pco);
        let mut i = W::new();
        i.f(lat).f(lon).f(h).f(arp).f(pco.nord_m).f(pco.est_m).f(pco.haut_m);
        let mut o = W::new();
        o.fc(a2).fc(b2).fc(c2);
        c.case("rl_au_sol", &i, &o);
    }
    // ANTEX
    const ANT: &[&str] = &["TRM59800.00", "TRM159900.00", "LEIAR25.R4", "BLOCK IIA", "trm59800.00", " TRM59800.00 ", ""];
    const RAD: &[&str] = &["NONE", "", "SCIS", "LEIT", "none", "  "];
    const FRQ: &[&str] = &["", "G01", "g01", "G02", "E01", " G01 ", "R01"];
    for _ in 0..4000 {
        let mut t = String::new();
        for _ in 0..1 + g.below(4) {
            t.push_str(&atx_line("", "START OF ANTENNA"));
            let a = g.pick(ANT);
            let r = g.pick(RAD);
            let left = match g.below(4) {
                0 => format!("{a:<16}{r:<4}"),
                1 => format!("{a:<15}é{r}"),
                _ => format!("{a:<16}{r:<4}   serial"),
            };
            t.push_str(&atx_line(&left, if g.below(10) == 0 { "TYPE / SERIAL NO extra" } else { "TYPE / SERIAL NO" }));
            for _ in 0..1 + g.below(3) {
                let f = g.pick(FRQ);
                t.push_str(&atx_line(&format!("   {f}"), "START OF FREQUENCY"));
                let neu = match g.below(8) {
                    0 => "       nan      2.00    100.00".to_string(),
                    1 => "      1.00       inf    100.00".to_string(),
                    2 => "      1.00      2.00".to_string(),
                    3 => "     +0.61     +0.08   +114.07   7".to_string(),
                    4 => "      x       1.0  2.0  3.0".to_string(),
                    _ => format!("{:10.2}{:10.2}{:10.2}", g.f64_in(5.0), g.f64_in(5.0), g.f64_in(150.0)),
                };
                t.push_str(&atx_line(&neu, "NORTH / EAST / UP"));
                if g.below(5) != 0 {
                    t.push_str(&atx_line(&format!("   {f}"), "END OF FREQUENCY"));
                }
            }
            if g.below(6) != 0 {
                t.push_str(&atx_line("", "END OF ANTENNA"));
            }
        }
        if g.below(10) == 0 {
            t = t.replace('\n', "\r\n");
        }
        if g.below(15) == 0 {
            let n = g.below(t.len() as u64) as usize;
            t = String::from_utf8_lossy(&t.as_bytes()[..n]).into_owned();
        }
        let (a, r, f) = (g.pick(ANT), g.pick(RAD), g.pick(FRQ));
        let mut i = W::new();
        i.x(t.as_bytes()).x(a.as_bytes()).x(r.as_bytes()).x(f.as_bytes());
        let mut o = W::new();
        match repere::pco_antex(&t, a, r, f) {
            None => {
                o.none();
            }
            Some(p) => {
                o.f(p.nord_m).f(p.est_m).f(p.haut_m);
            }
        }
        c.case("rl_pco_antex", &i, &o);
    }
}

// ---- Requêtes JSON -------------------------------------------------------------------------

fn jnum(g: &mut Rng, typ: f64, spread: f64) -> Value {
    match g.below(40) {
        0 => json!(g.f64_any()),
        1 => json!(g.next() as i64),
        2 => json!(g.below(100)),
        3 => json!("12.5"),
        4 => Value::Null,
        5 => json!(true),
        6 => json!([1, 2]),
        _ => json!(typ + g.f64_in(spread)),
    }
}

fn jpoint(g: &mut Rng) -> Value {
    match g.below(9) {
        0 => Value::Null,
        1 => json!("point"),
        2 => json!([1.0, 2.0]),
        3 => {
            let mut m = serde_json::Map::new();
            m.insert("e".into(), jnum(g, 700_000.0, 1e4));
            if g.below(6) != 0 {
                m.insert("n".into(), jnum(g, 6_600_000.0, 1e4));
            }
            if g.below(2) == 0 {
                m.insert("alt".into(), jnum(g, 100.0, 50.0));
            }
            Value::Object(m)
        }
        4 => json!({"e": null, "n": 1.0}),
        _ => {
            let mut m = serde_json::Map::new();
            if g.below(12) != 0 {
                m.insert("lat".into(), jnum(g, 46.5, 4.0));
            }
            if g.below(12) != 0 {
                m.insert("lon".into(), jnum(g, 3.0, 5.0));
            }
            if g.below(2) == 0 {
                m.insert("h".into(), jnum(g, 150.0, 100.0));
            }
            Value::Object(m)
        }
    }
}

fn jepoque(g: &mut Rng) -> Value {
    let mut m = serde_json::Map::new();
    let base = (46.5, 3.0);
    if g.below(25) != 0 {
        m.insert("lat".into(), if g.below(20) == 0 { jnum(g, 0.0, 1.0) } else { json!(base.0 + g.f64_in(1e-6)) });
    }
    if g.below(25) != 0 {
        m.insert("lon".into(), if g.below(20) == 0 { jnum(g, 0.0, 1.0) } else { json!(base.1 + g.f64_in(1e-6)) });
    }
    if g.below(3) != 0 {
        m.insert("h".into(), if g.below(10) == 0 { jnum(g, 0.0, 1.0) } else { json!(300.0 + g.f64_in(0.02)) });
    }
    if g.below(25) != 0 {
        m.insert(
            "qualite".into(),
            if g.below(15) == 0 { json!(3) } else { json!(g.pick(&["fixed", "float", "dgnss", "autonomous", "x\"\n\t\u{1}é"])) },
        );
    }
    for k in ["sigma_lat", "sigma_lon", "sigma_h", "age"] {
        if g.below(3) == 0 {
            m.insert(k.into(), if g.below(10) == 0 { jnum(g, 0.0, 1.0) } else { json!(g.f64_in(0.02).abs()) });
        }
    }
    if g.below(3) == 0 {
        m.insert(
            "satellites".into(),
            match g.below(8) {
                0 => json!(-1),
                1 => json!(5_000_000_000u64),
                2 => json!(1.5),
                3 => json!("12"),
                4 => Value::Null,
                _ => json!(g.below(40)),
            },
        );
    }
    if g.below(10) == 0 {
        m.insert("inconnu".into(), json!(1));
    }
    if g.below(30) == 0 {
        // Forme tableau (désérialisation d'une structure depuis une séquence).
        let n = g.below(11) as usize;
        let all = [json!(46.5), json!(3.0), json!(300.0), json!("fixed"), json!(0.01), json!(0.01), json!(0.02), json!(1.0), json!(20)];
        return Value::Array((0..n).map(|k| all.get(k).cloned().unwrap_or(json!(0))).collect());
    }
    Value::Object(m)
}

fn jregles(g: &mut Rng) -> Value {
    match g.below(10) {
        0 => Value::Null,
        1 => json!("strict"),
        2 => json!([false, 2]),
        3 => json!([true, 1, null, 3.0, 4]),
        _ => {
            let mut m = serde_json::Map::new();
            if g.below(2) == 0 {
                m.insert("fixe_seulement".into(), if g.below(8) == 0 { json!(1) } else { json!(g.below(2) == 0) });
            }
            if g.below(2) == 0 {
                m.insert("epoques_min".into(), match g.below(8) { 0 => json!(-2), 1 => json!(2.5), _ => json!(g.below(12)) });
            }
            if g.below(2) == 0 {
                m.insert("dispersion_max_m".into(), if g.below(4) == 0 { Value::Null } else { jnum(g, 0.03, 0.03) });
            }
            if g.below(2) == 0 {
                m.insert("age_max_s".into(), if g.below(4) == 0 { Value::Null } else { jnum(g, 10.0, 8.0) });
            }
            Value::Object(m)
        }
    }
}

const ANTEX_OK: &str = "BLOCK IIA           G01                 G032      1992-079A TYPE / SERIAL NO\n   G01                                                      START OF FREQUENCY\n    279.00      0.00   2253.47                              NORTH / EAST / UP\nTRM159900.00    NONE                                        TYPE / SERIAL NO\n   G01                                                      START OF FREQUENCY\n     +0.61     +0.08   +114.07                              NORTH / EAST / UP\n";

fn requete(g: &mut Rng) -> Value {
    const OPS: &[&str] = &[
        "projeter", "inverse", "implanter", "transformer", "antenne", "controler", "entre", "croiser", "moyenne",
        "projet_ouvrir", "objets", "inconnue", "", "PROJETER",
    ];
    let op = if g.below(4) == 0 { *g.pick(OPS) } else { OPS[g.below(9) as usize] };
    let mut m = serde_json::Map::new();
    match g.below(25) {
        0 => {}
        1 => {
            m.insert("op".into(), json!(3));
        }
        _ => {
            m.insert("op".into(), json!(op));
        }
    }
    if g.below(3) != 0 {
        let p = match g.below(10) {
            0 => json!(2154),
            1..=4 => json!(proj_text(g)),
            _ => json!(g.pick(&["L93", "CC46", "EPSG:3949", "cc50", "3942", "lambert93"])),
        };
        m.insert("projection".into(), p);
    }
    match op {
        "projeter" | "transformer" | "antenne" => {
            if g.below(12) != 0 {
                m.insert("lat".into(), jnum(g, 46.5, 5.0));
            }
            if g.below(12) != 0 {
                m.insert("lon".into(), jnum(g, 3.0, 6.0));
            }
            if g.below(3) != 0 {
                m.insert("h".into(), jnum(g, 200.0, 100.0));
            }
            if op == "transformer" {
                if g.below(10) != 0 {
                    m.insert("annee".into(), jnum(g, 2026.0, 10.0));
                }
                if g.below(10) != 0 {
                    m.insert("depuis".into(), json!(g.pick(&["ITRF2020", "RGF93 v2b", "igs20", "NAD83", "etrs89"])));
                }
            }
            if op == "antenne" {
                if g.below(2) == 0 {
                    m.insert("hauteur_arp".into(), jnum(g, 1.8, 1.0));
                }
                match g.below(3) {
                    0 => {
                        m.insert("antex".into(), json!(ANTEX_OK));
                        m.insert("antenne".into(), json!(g.pick(&["TRM159900.00", "", " trm159900.00 ", "BLOCK IIA", "LEIAR25"])));
                        if g.below(2) == 0 {
                            m.insert("radome".into(), json!(g.pick(&["NONE", "", "SCIS"])));
                        }
                        if g.below(2) == 0 {
                            m.insert("frequence".into(), json!(g.pick(&["G01", "", "E01"])));
                        }
                    }
                    1 => {
                        for k in ["pco_nord_mm", "pco_est_mm", "pco_haut_mm"] {
                            if g.below(2) == 0 {
                                m.insert(k.into(), jnum(g, 1.0, 100.0));
                            }
                        }
                    }
                    _ => {}
                }
            }
        }
        "inverse" => {
            if g.below(12) != 0 {
                m.insert("e".into(), jnum(g, 700_000.0, 4e5));
            }
            if g.below(12) != 0 {
                m.insert("n".into(), jnum(g, 6_600_000.0, 6e5));
            }
        }
        "implanter" => {
            m.insert("position".into(), jpoint(g));
            m.insert("cible".into(), jpoint(g));
            if g.below(2) == 0 {
                m.insert("vers".into(), jpoint(g));
            }
        }
        "controler" => {
            m.insert("mesure".into(), jpoint(g));
            m.insert("connu".into(), jpoint(g));
            if g.below(2) == 0 {
                m.insert("qualite".into(), json!(g.pick(&["fixed", "float", ""])));
            }
            if g.below(2) == 0 {
                m.insert("base".into(), json!(g.pick(&["MLVL", "", "é"])));
            }
            if g.below(2) == 0 {
                m.insert("age".into(), jnum(g, 2.0, 3.0));
            }
        }
        "entre" => {
            m.insert("a".into(), jpoint(g));
            m.insert("b".into(), jpoint(g));
        }
        "croiser" => {
            for k in ["a", "b", "c", "d"] {
                if g.below(15) != 0 {
                    m.insert(k.into(), jpoint(g));
                }
            }
        }
        "moyenne" => {
            let ep = match g.below(12) {
                0 => Value::Null,
                1 => json!({"lat": 1}),
                2 => json!([]),
                _ => Value::Array((0..g.below(12)).map(|_| jepoque(g)).collect()),
            };
            m.insert("epoques".into(), ep);
            if g.below(2) == 0 {
                m.insert("regles".into(), jregles(g));
            }
            if g.below(2) == 0 {
                m.insert("hauteur_instrument".into(), jnum(g, 1.8, 1.0));
            }
        }
        _ => {}
    }
    Value::Object(m)
}

/// Altère un texte JSON (erreurs de syntaxe à toutes les positions).
fn alterer(g: &mut Rng, s: &str) -> String {
    let mut b = s.as_bytes().to_vec();
    match g.below(8) {
        0 if !b.is_empty() => {
            let n = g.below(b.len() as u64) as usize;
            b.truncate(n);
        }
        1 if !b.is_empty() => {
            let n = g.below(b.len() as u64) as usize;
            b.remove(n);
        }
        2 => {
            let n = g.below(b.len() as u64 + 1) as usize;
            let c = *g.pick(b"{}[],:\"\\ \n\t-0123456789.eE+tfnu\x01x");
            b.insert(n, c);
        }
        3 => {
            b.extend_from_slice(g.pick(&[&b" "[..], b"x", b"\n\n}", b",", b"\r\n"]));
        }
        4 if !b.is_empty() => {
            let n = g.below(b.len() as u64) as usize;
            b[n] = b'\n';
        }
        _ => {}
    }
    String::from_utf8(b).unwrap_or_else(|e| String::from_utf8_lossy(e.as_bytes()).into_owned())
}

const TEXTES: &[&str] = &[
    "", " ", "null", "1", "[]", "{}", "{\"op\":\"projeter\",\"lat\":1e400,\"lon\":2}",
    "{\"op\":\"projeter\",\"lat\":46.5,\"lon\":3}", "{\"op\":\"projeter\",\"lat\":-0,\"lon\":-0.0}",
    "{\"op\":\"projeter\",\"lat\":46.5e0,\"lon\":3E-0,\"h\":1.5e-400}",
    "{\"op\":\"projeter\",\"lat\":46.50000000000000000000001,\"lon\":3.000000000000000000000000000000000001}",
    "{\"op\":\"projeter\",\"lat\":123456789012345678901234567890e-28,\"lon\":0.30000000000000004}",
    "{\"op\":\"projeter\",\"lat\":4.65e1,\"lon\":3}x", "{\"op\":\"projeter\",,}", "{\"op\" \"x\"}", "{\"op\":}",
    "{\"op\":\"projeter\",\"lat\":01}", "{\"op\":\"projeter\",\"lat\":1.}", "{\"op\":\"projeter\",\"lat\":1.e5}",
    "{\"op\":\"projeter\",\"lat\":1e}", "{\"op\":\"projeter\",\"lat\":-}", "{\"op\":\"projeter\",\"lat\":1e99999999999}",
    "{\"op\":\"projeter\",\"lat\":0e99999999999}", "{\"op\":\"projeter\",\"lat\":1e-99999999999}",
    "{\"op\":\"\\u0070rojeter\",\"lat\":46,\"lon\":3}", "{\"op\":\"\\ud83d\\ude00\"}", "{\"op\":\"\\ud83d\"}",
    "{\"op\":\"\\ude00\"}", "{\"op\":\"\\ud83d\\u0041\"}", "{\"op\":\"\\x\"}", "{\"op\":\"\\u12\"}", "{\"op\":\"\\u12g4\"}",
    "{\"op\":\"a\tb\"}", "{\"op\":\"é\\/\\b\\f\\n\\r\\t\\\"\\\\\"}", "[1,2,]", "{\"a\":1,}", "{1:2}", "{\"a\":1 \"b\":2}",
    "[1 2]", "tru", "nul", "fals", "true false", "\"abc", "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":1,\"lon\":2,\"qualite\":\"fixed\",\"lat\":3}]}",
    "{\"op\":\"moyenne\",\"epoques\":[[46.5,3,null,\"fixed\"]]}", "{\"op\":\"moyenne\",\"epoques\":[[46.5,3,null]]}",
    "{\"op\":\"moyenne\",\"epoques\":[[46.5,3,300,\"fixed\",1,1,1,1,1,1]]}",
    "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":46.5,\"lon\":3,\"qualite\":\"fixed\",\"satellites\":-5}]}",
    "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":46.5,\"lon\":3,\"qualite\":\"fixed\",\"satellites\":1e3}]}",
    "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":\"x\\u0000\\u007f\\u001f\",\"lon\":3,\"qualite\":\"fixed\"}]}",
    "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":46.5,\"lon\":3,\"qualite\":\"fixed\"}],\"regles\":{\"epoques_min\":18446744073709551615}}",
    "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":46.5,\"lon\":3,\"qualite\":\"fixed\"}],\"regles\":{\"epoques_min\":18446744073709551616}}",
    "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":46.5,\"lon\":3,\"qualite\":\"fixed\"}],\"regles\":{\"epoques_min\":-9223372036854775808}}",
    "{\"op\":\"moyenne\",\"epoques\":[{\"lat\":46.5,\"lon\":3,\"qualite\":\"fixed\"}],\"regles\":[true,1,0.001,null,7]}",
];

fn requetes<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x0A_1E7E);
    let mut s = releve::api::Session::new();
    let mut run = |c: &mut Corpus<O>, txt: &str| {
        let mut i = W::new();
        i.x(txt.as_bytes());
        let mut o = W::new();
        o.x(s.call(txt).as_bytes());
        c.case("rl_call", &i, &o);
    };
    for t in TEXTES {
        run(c, t);
    }
    // Profondeur : limite de récursion de serde_json (128).
    for d in [126usize, 127, 128, 129, 200] {
        let t = format!("{}{}", "[".repeat(d), "]".repeat(d));
        run(c, &t);
        let t = format!("{}1{}", "{\"a\":".repeat(d), "}".repeat(d));
        run(c, &t);
    }
    for _ in 0..60000 {
        let v = requete(&mut g);
        let t = v.to_string();
        let t = if g.below(6) == 0 { alterer(&mut g, &t) } else { t };
        let t = if g.below(20) == 0 { serde_json::to_string_pretty(&v).unwrap() } else { t };
        run(c, &t);
    }
}

pub fn tout<O: Write>(c: &mut Corpus<O>, veut: &dyn Fn(&str) -> bool) {
    if veut("geodesie") {
        geodesie(c);
    }
    if veut("geoide") {
        geoide(c);
    }
    if veut("implantation") {
        implantation(c);
    }
    if veut("moyenne") {
        moyennes(c);
    }
    if veut("repere") {
        repere_cases(c);
    }
    if veut("api") {
        requetes(c);
    }
}
