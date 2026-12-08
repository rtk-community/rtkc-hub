//! gnss_engine::motion (Track, same_jump, culprit) et gnss_engine::frames (sans rtcm).

use crate::tok::{Corpus, Rng, W};
use gnss_engine::frames::*;
use gnss_engine::motion::*;
use gnss_engine::time::Epoch;
use std::io::Write;

fn opt3(o: &mut W, v: Option<[f64; 3]>) {
    match v {
        Some(p) => {
            o.fc(p[0]).fc(p[1]).fc(p[2]);
        }
        None => {
            o.none();
        }
    }
}

fn snapshot(o: &mut W, tr: &Track, now: i64) {
    opt3(o, tr.median());
    o.fc(tr.fixed_pct()).b(tr.settled()).b(tr.moved(now)).x(tr.state(now).as_bytes());
    match tr.jump_at {
        Some(j) => o.t(j),
        None => o.none(),
    };
    opt3(o, tr.jump);
    o.t(tr.fixes.len()).t(tr.epochs.len());
}

pub fn motion<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x0D07_1011);
    for prog in 0..700 {
        let window = *g.pick(&[600_000i64, 60_000, 10_000, 0, -5, 20_000, 1_200_000, i64::MAX, i64::MIN]);
        let mut tr = Track::new(window);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(window);
        let n = g.range_i(1, 900);
        i.t(n);
        let mut t = g.range_i(-1_000_000, 1_000_000_000);
        let mut base = [g.f64_in(0.01), g.f64_in(0.01), g.f64_in(0.01)];
        let step = *g.pick(&[1000i64, 1000, 5000, 200, 30_000]);
        for k in 0..n {
            t = match g.below(60) {
                0 => t,                               // instant figé
                1 => t - g.range_i(0, 5000),          // retour en arrière
                2 => t + g.range_i(100_000, 900_000), // trou
                3 if prog % 50 == 0 => *g.pick(&[i64::MAX, i64::MIN, 0]),
                _ => t.saturating_add(step),
            };
            if g.below(150) == 0 {
                // saut de l'antenne
                base[g.below(3) as usize] += *g.pick(&[0.05, -0.08, 0.2, 0.031, 0.046]);
            }
            let enu = match g.below(10) {
                0 => None,
                1 if g.below(10) == 0 => Some([f64::NAN, 0.0, 0.0]),
                1 => Some([0.0, f64::INFINITY, 0.0]),
                _ => Some([
                    base[0] + g.f64_in(0.004),
                    base[1] + g.f64_in(0.004),
                    base[2] + g.f64_in(0.008),
                ]),
            };
            i.t(t);
            match enu {
                Some(p) => i.t(1).f(p[0]).f(p[1]).f(p[2]),
                None => i.t(0),
            };
            o.b(tr.push(t, enu));
            if k % 37 == 0 || k == n - 1 {
                let now = t.saturating_add(g.range_i(-1000, 700_000));
                i.t(now);
                snapshot(&mut o, &tr, now);
            } else {
                i.t("~");
            }
        }
        c.case("motion_track", &i, &o);
    }
    // File pleine (MAX_KEPT = 100 000) : instant figé, aucune purge par le temps.
    {
        let mut tr = Track::new(600_000);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(100_050);
        for k in 0..100_050 {
            o.b(tr.push(5, if k % 2 == 0 { Some([0.001, 0.002, 0.003]) } else { None }));
        }
        snapshot(&mut o, &tr, 5);
        c.case("motion_full", &i, &o);
    }
    // Médiane, same_jump, culprit.
    for _ in 0..3000 {
        let n = g.below(12) as usize;
        let v: Vec<f64> = (0..n).map(|_| if g.below(8) == 0 { g.f64_any() } else { g.f64_in(1.0) }).collect();
        let (mut i, mut o) = (W::new(), W::new());
        i.t(n);
        v.iter().for_each(|x| {
            i.f(*x);
        });
        // médiane exposée par med3 via Track::median : reproduite ici par la même formule
        let mut s = v.clone();
        s.sort_by(|a, b| a.total_cmp(b));
        let m = if n == 0 {
            0.0
        } else if n % 2 == 1 {
            s[n / 2]
        } else {
            (s[n / 2 - 1] + s[n / 2]) / 2.0
        };
        o.f(m);
        c.case("motion_median", &i, &o);
    }
    let names = ["A", "B", "C", "base é", ""];
    for _ in 0..4000 {
        let mut v = || {
            if g.below(10) == 0 {
                g.f64_any()
            } else {
                *g.pick(&[0.03, -0.03, 0.05, 0.0, 0.1, -0.1, 0.012, 0.016])
            }
        };
        let a = [v(), v(), v()];
        let b = [v(), v(), v()];
        let (mut i, mut o) = (W::new(), W::new());
        a.iter().chain(b.iter()).for_each(|x| {
            i.f(*x);
        });
        o.b(same_jump(&a, &b));
        c.case("motion_same_jump", &i, &o);
        let nj = g.below(6) as usize;
        let (mut i, mut o) = (W::new(), W::new());
        let t = g.range_i(0, 100_000);
        let mut jumps: Vec<Jump> = Vec::new();
        i.t(nj);
        for _ in 0..nj {
            let bb = g.pick(&names).to_string();
            let rr = g.pick(&names).to_string();
            let x = if g.below(20) == 0 { *g.pick(&[i64::MAX, i64::MIN]) } else { t + g.range_i(-20_000, 20_000) };
            let s = if g.below(2) == 0 { 1.0 } else { -1.0 };
            let vv = [0.05 * s + g.f64_in(0.003), -0.02 * s, 0.01 * s];
            i.x(bb.as_bytes()).x(rr.as_bytes()).t(x).f(vv[0]).f(vv[1]).f(vv[2]);
            jumps.push((bb, rr, x, vv));
        }
        let lb = *g.pick(&names);
        let lr = *g.pick(&names);
        let d = [0.05, -0.02, 0.01];
        let tol = *g.pick(&[5000i64, 0, 60_000, i64::MAX]);
        i.x(lb.as_bytes()).x(lr.as_bytes()).t(t).t(tol);
        let r = culprit(&jumps, (lb, lr), t, d, tol);
        match r {
            Culprit::Base(b) => o.t(0).x(b.as_bytes()),
            Culprit::Reference(r) => o.t(1).x(r.as_bytes()),
            Culprit::Either { base, reference } => o.t(2).x(base.as_bytes()).x(reference.as_bytes()),
        };
        c.case("motion_culprit", &i, &o);
    }
}

pub fn frames<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xF4A3_E500);
    let words = [
        "ITRF2020", "igs20", "ITRF", "wgs84", "WGS 84", "ETRF2000", "etrs89", "RGF93", "RGF93 v2", "rgf93-v2b",
        "RGF93V2B", "ETRF-2000", "ITRF2014", "", "é", "RGF93é", "I-T-R-F", "ITRF2020ITRF2020ITRF2020", " ETRS 89 ",
        "ＩＴＲＦ", "RGF\u{0}93",
    ];
    for w in words {
        let (mut i, mut o) = (W::new(), W::new());
        i.x(w.as_bytes());
        match RefFrame::parse(w) {
            Some(f) => o.t(f.name()),
            None => o.none(),
        };
        c.case("frames_parse", &i, &o);
    }
    for _ in 0..6000 {
        let p = if g.below(10) == 0 {
            [g.f64_any(), g.f64_any(), g.f64_any()]
        } else {
            [4.2e6 + g.f64_in(5e5), 1.7e5 + g.f64_in(5e5), 4.7e6 + g.f64_in(5e5)]
        };
        let t = if g.below(10) == 0 {
            Epoch::new(g.next() as i64, g.f64_any())
        } else {
            Epoch::new(1_400_000_000 + g.range_i(0, 200_000_000), g.f64_in(1.0).abs())
        };
        let year = if g.below(10) == 0 { g.f64_any() } else { 2015.0 + g.f64_in(20.0) };
        let (mut i, mut o) = (W::new(), W::new());
        i.f(p[0]).f(p[1]).f(p[2]).t(t.sec).f(t.frac).f(year);
        o.fc(decimal_year(t));
        for f in [RefFrame::Itrf2020, RefFrame::Etrf2000] {
            for v in f.from_itrf2020(&p, t) {
                o.fc(v);
            }
            for v in f.to_itrf2020(&p, t) {
                o.fc(v);
            }
        }
        for v in itrf2020_to_etrf2000(&p, year) {
            o.fc(v);
        }
        for v in etrf2000_to_itrf2020(&p, year) {
            o.fc(v);
        }
        c.case("frames_helmert", &i, &o);
    }
}
