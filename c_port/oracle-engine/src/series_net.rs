//! gnss_engine::series (analyse de séries journalières) et gnss_engine::network (ajustement
//! réseau par lignes de base).

use crate::tok::{Corpus, Rng, W};
use gnss_engine::network::{adjust, Link, NetworkConfig};
use gnss_engine::series::{analyse, DailyPoint, SeriesConfig};
use std::io::Write;

/// Bruit à peu près gaussien (somme de 4 uniformes centrées).
fn noise(g: &mut Rng, s: f64) -> f64 {
    (g.f64_in(1.0) + g.f64_in(1.0) + g.f64_in(1.0) + g.f64_in(1.0)) * 0.5 * s
}

fn series_case(g: &mut Rng, k: usize) -> (Vec<DailyPoint>, SeriesConfig) {
    let n = match k % 10 {
        0 => g.range_i(0, 6) as usize,
        1 => g.range_i(150, 260) as usize,
        _ => g.range_i(8, 90) as usize,
    };
    let v = [g.f64_in(0.03), g.f64_in(0.03), g.f64_in(0.01)];
    let sig = [0.001 + g.f64_in(0.002).abs(), 0.001 + g.f64_in(0.002).abs(), 0.003 + g.f64_in(0.005).abs()];
    let nsteps = g.below(4) as usize;
    let steps: Vec<(f64, [f64; 3])> = (0..nsteps)
        .map(|_| {
            let a = *g.pick(&[0.002, 0.01, 0.05, 0.3]);
            (g.range_i(0, n as i64) as f64, [g.f64_in(a), g.f64_in(a), g.f64_in(a)])
        })
        .collect();
    let base = 58000.0 + g.range_i(0, 3000) as f64;
    let mut pts = Vec::new();
    let mut day = 0.0;
    for _ in 0..n {
        day += if g.below(8) == 0 { g.range_i(2, 20) as f64 } else { 1.0 };
        let mjd = base + day + 0.5;
        let mut enu = [0.0; 3];
        for c in 0..3 {
            enu[c] = v[c] * (day / 365.25) + noise(g, sig[c]);
            for (d0, a) in &steps {
                if day >= *d0 {
                    enu[c] += a[c];
                }
            }
        }
        if g.below(25) == 0 {
            enu[g.below(3) as usize] += g.f64_in(0.2);
        }
        pts.push(DailyPoint { mjd, enu, sigma: sig });
    }
    // Défauts : doublons de jour, désordre, composantes non finies, MJD non finis, constante.
    if g.below(4) == 0 && !pts.is_empty() {
        for _ in 0..g.range_i(1, 5) {
            let i = g.below(pts.len() as u64) as usize;
            let mut p = pts[i];
            p.enu[0] += 0.001;
            pts.push(p);
        }
    }
    if g.below(3) == 0 {
        for _ in 0..pts.len() {
            let i = g.below(pts.len() as u64) as usize;
            let j = g.below(pts.len() as u64) as usize;
            pts.swap(i, j);
        }
    }
    if g.below(6) == 0 && !pts.is_empty() {
        let i = g.below(pts.len() as u64) as usize;
        pts[i].enu[g.below(3) as usize] = *g.pick(&[f64::NAN, f64::INFINITY, f64::NEG_INFINITY]);
    }
    if g.below(40) == 0 && !pts.is_empty() {
        let i = g.below(pts.len() as u64) as usize;
        pts[i].mjd = *g.pick(&[f64::NAN, f64::INFINITY, -0.0]);
    }
    if g.below(30) == 0 {
        for p in pts.iter_mut() {
            p.enu = [0.01, -0.02, 0.0];
        }
    }
    let mut cfg = SeriesConfig::default();
    if g.below(3) == 0 {
        cfg.min_side = g.range_i(0, 12) as usize;
        cfg.max_steps = g.range_i(0, 6) as usize;
        cfg.step_sigma = *g.pick(&[0.0, 2.0, 6.0, 20.0, f64::NAN]);
        cfg.step_min_m = *g.pick(&[0.0, 0.003, 0.05]);
        cfg.outlier_sigma = *g.pick(&[1.0, 3.0, 5.0, f64::INFINITY]);
    }
    (pts, cfg)
}

pub fn series<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x5E81_E500);
    for k in 0..700 {
        let (pts, cfg) = series_case(&mut g, k);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(cfg.min_side).f(cfg.step_sigma).f(cfg.step_min_m).f(cfg.outlier_sigma).t(cfg.max_steps);
        i.t(pts.len());
        for p in &pts {
            i.f(p.mjd);
            for v in p.enu.iter().chain(p.sigma.iter()) {
                i.f(*v);
            }
        }
        match analyse(&pts, &cfg) {
            None => {
                o.none();
            }
            Some(a) => {
                o.t(a.n).fc(a.span_days);
                for v in a.velocity.iter().chain(a.velocity_sigma.iter()) {
                    o.fc(*v);
                }
                o.t(a.steps.len());
                for s in &a.steps {
                    o.f(s.mjd);
                    for v in s.delta_enu {
                        o.fc(v);
                    }
                    o.fc(s.significance);
                }
                o.t(a.outliers.len());
                for v in &a.outliers {
                    o.f(*v);
                }
                for v in a.scatter.iter().chain(a.last_level.iter()) {
                    o.fc(*v);
                }
            }
        }
        c.case("series_analyse", &i, &o);
    }
}

pub fn network<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x2E70_0000);
    for k in 0..2500 {
        let n = match k % 8 {
            0 => g.range_i(0, 3) as usize,
            1 => g.range_i(40, 120) as usize,
            _ => g.range_i(3, 25) as usize,
        };
        let moved: Vec<[f64; 3]> = (0..n)
            .map(|_| {
                if g.below(6) == 0 {
                    let a = *g.pick(&[0.005, 0.02, 0.1, 1.0]);
                    [g.f64_in(a), g.f64_in(a), g.f64_in(a)]
                } else {
                    [0.0; 3]
                }
            })
            .collect();
        let nl = if n == 0 { g.below(3) as usize } else { g.range_i(0, (n * 3) as i64) as usize };
        let mut links = Vec::new();
        for _ in 0..nl {
            let (from, to) = if n == 0 || g.below(30) == 0 {
                (g.below(n as u64 + 3) as usize, g.below(n as u64 + 3) as usize)
            } else {
                let a = g.below(n as u64) as usize;
                let b = if g.below(20) == 0 { a } else { g.below(n as u64) as usize };
                (a, b)
            };
            let s: f64 = *g.pick(&[0.002, 0.005, 0.01, 0.0, 0.003]);
            let mut l = [0.0; 3];
            for c in 0..3 {
                let mt = if to < n { moved[to][c] } else { 0.0 };
                let mf = if from < n { moved[from][c] } else { 0.0 };
                l[c] = mt - mf + noise(&mut g, s.max(0.001));
            }
            if g.below(40) == 0 {
                l[g.below(3) as usize] = *g.pick(&[f64::NAN, f64::INFINITY]);
            }
            let sigma = if g.below(30) == 0 { *g.pick(&[f64::NAN, -1.0, 1e-9, 1e3]) } else { s };
            links.push(Link { from, to, l, sigma });
        }
        let mut cfg = NetworkConfig::default();
        if g.below(3) == 0 {
            cfg.sigma_prior = *g.pick(&[0.001, 0.01, 0.1, 1.0]);
            cfg.min_link_sigma = *g.pick(&[0.0, 0.001, 0.003, 0.05]);
            cfg.k = *g.pick(&[0.5, 2.5, 5.0, 100.0]);
            cfg.max_iter = g.range_i(0, 40) as usize;
        }
        let (mut i, mut o) = (W::new(), W::new());
        i.t(n).f(cfg.sigma_prior).f(cfg.min_link_sigma).f(cfg.k).t(cfg.max_iter).t(links.len());
        for l in &links {
            i.t(l.from).t(l.to).f(l.l[0]).f(l.l[1]).f(l.l[2]).f(l.sigma);
        }
        let r = adjust(n, &links, &cfg);
        o.t(r.iterations).t(r.stations.len());
        for s in &r.stations {
            for v in s.u {
                o.fc(v);
            }
            o.fc(s.prior_weight).t(s.n_links).t(s.component_size).b(s.identifiable);
        }
        o.t(r.link_residuals.len());
        for v in &r.link_residuals {
            o.fc(*v);
        }
        c.case("network_adjust", &i, &o);
    }
}
