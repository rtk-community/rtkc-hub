//! gnss_engine::hybrid : suites d'époques de couplage (branches RTK et PPP aux repères, points,
//! époques, générations et covariances variés), écarts-types horizontal et vertical.

use crate::tok::{Corpus, Rng, W};
use gnss_engine::frames::RefFrame;
use gnss_engine::hybrid::*;
use gnss_engine::time::Epoch;
use std::io::Write;

fn point(g: &mut Rng) -> Point {
    *g.pick(&[Point::Arp, Point::ApcL1, Point::Marker])
}

fn pidx(p: Point) -> u8 {
    match p {
        Point::Arp => 0,
        Point::ApcL1 => 1,
        Point::Marker => 2,
    }
}

fn cov(g: &mut Rng, scale: f64) -> [[f64; 3]; 3] {
    let a: Vec<f64> = (0..9).map(|_| g.f64_in(1.0)).collect();
    let mut c = [[0.0; 3]; 3];
    for i in 0..3 {
        for j in 0..3 {
            c[i][j] = (0..3).map(|k| a[i * 3 + k] * a[j * 3 + k]).sum::<f64>() * scale;
        }
        c[i][i] += scale * 0.05;
    }
    match g.below(80) {
        0 => c[0][0] = -1e-4,
        1 => c[1][2] = f64::NAN,
        2 => c = [[0.0; 3]; 3],
        3 => c[0][1] += 1e-3,
        _ => {}
    }
    c
}

fn branch(g: &mut Rng, kind: Kind, now: Epoch, base: [f64; 3], gen: u64) -> Branch {
    let scale = *g.pick(&[1e-5, 4e-5, 1e-4, 1e-3, 1e-6]);
    let mut pos = [base[0] + g.f64_in(0.02), base[1] + g.f64_in(0.02), base[2] + g.f64_in(0.02)];
    if g.below(15) == 0 {
        pos[0] += g.f64_in(2.0);
    }
    if g.below(150) == 0 {
        pos[2] = f64::INFINITY;
    }
    Branch {
        kind,
        t: now.add_secs(*g.pick(&[0.0, 0.0, 0.0, 0.0, 0.0, -0.02, 0.03, -1.0, -40.0, 0.2, -0.06])),
        pos,
        cov: cov(g, scale),
        frame: if g.below(2) == 0 { RefFrame::Itrf2020 } else { RefFrame::Etrf2000 },
        point: point(g),
        fixed: g.below(8) != 0,
        partial: g.below(20) == 0,
        generation: if g.below(10) == 0 { gen.saturating_sub(1) } else { gen + g.below(2) },
    }
}

fn branch_in(i: &mut W, b: &Branch) {
    i.t(b.kind as u8).t(b.t.sec).f(b.t.frac);
    for v in b.pos {
        i.f(v);
    }
    for r in b.cov {
        for v in r {
            i.f(v);
        }
    }
    i.t(b.frame as u8).t(pidx(b.point)).b(b.fixed).b(b.partial).t(b.generation);
}

fn refusal_out(o: &mut W, r: &Refusal) {
    o.x(r.to_string().as_bytes());
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x4_7B_1D);
    for _ in 0..800 {
        let mut p = Policy::default();
        let mut i = W::new();
        if g.below(3) == 0 {
            p.frame = RefFrame::Itrf2020;
            p.point = point(&mut g);
            p.ppp_float_ok = g.below(2) == 0;
            p.alpha = *g.pick(&[1e-3, 0.05, 1e-6]);
            p.floor_m = *g.pick(&[0.005, 0.0, 0.05]);
            p.max_sigma_h = *g.pick(&[0.02, 0.05, 0.01]);
        }
        i.t(p.frame as u8).t(pidx(p.point)).f(p.epoch_tol_s).f(p.max_age_s).f(p.alpha).f(p.floor_m);
        i.f(p.max_sigma_h).f(p.max_sigma_u).b(p.ppp_float_ok);
        let mut cp = Coupler::new(p);
        let base = [4_331_297.0 + g.f64_in(1e5), 567_555.0 + g.f64_in(1e5), 4_633_133.0 + g.f64_in(1e5)];
        let mut now = Epoch::new(1_400_000_000 + g.below(1_000_000) as i64, 0.0);
        let n = g.range_i(1, 12);
        i.t(n);
        let mut o = W::new();
        let mut gen = 0u64;
        for _ in 0..n {
            if g.below(4) == 0 {
                gen += 1;
            }
            now = now.add_secs(*g.pick(&[1.0, 1.0, 0.0, -1.0, 0.5]));
            let mut now2 = now;
            if g.below(150) == 0 {
                now2.frac = f64::NAN;
            }
            let rtk = (g.below(5) != 0).then(|| branch(&mut g, Kind::Rtk, now, base, gen));
            let mut ppp = (g.below(4) != 0).then(|| branch(&mut g, Kind::Ppp, now, base, gen));
            if let (Some(r), Some(q)) = (&rtk, ppp.as_mut()) {
                if g.below(2) == 0 {
                    q.t = r.t;
                    q.pos = [r.pos[0] + g.f64_in(0.01), r.pos[1] + g.f64_in(0.01), r.pos[2] + g.f64_in(0.01)];
                    q.frame = r.frame;
                }
            }
            let off = (g.below(3) != 0).then(|| Offsets {
                arp_from_marker: [g.f64_in(0.1), g.f64_in(0.1), g.f64_in(2.0).abs()],
                pco_l1: [g.f64_in(0.003), g.f64_in(0.003), 0.06 + g.f64_in(0.02)],
            });
            i.t(now2.sec).f(now2.frac);
            for b in [&rtk, &ppp] {
                match b {
                    Some(b) => branch_in(&mut i, b),
                    None => {
                        i.none();
                    }
                }
            }
            match &off {
                Some(f) => {
                    for v in f.arp_from_marker.iter().chain(f.pco_l1.iter()) {
                        i.f(*v);
                    }
                }
                None => {
                    i.none();
                }
            }
            match cp.step(now2, rtk.as_ref(), ppp.as_ref(), off.as_ref()) {
                Ok(out) => {
                    o.t(0).t(out.t.sec).fc(out.t.frac);
                    for v in out.pos {
                        o.fc(v);
                    }
                    for r in out.cov {
                        for v in r {
                            o.fc(v);
                        }
                    }
                    o.x(out.frame.as_bytes()).t(pidx(out.point)).t(out.mode as u8);
                    match out.omega_rtk {
                        Some(w) => o.fc(w),
                        None => o.none(),
                    };
                    match out.score {
                        Some(s) => o.fc(s),
                        None => o.none(),
                    };
                    o.fc(out.threshold).t(out.dropped.len());
                    for (k, r) in &out.dropped {
                        o.t(*k as u8);
                        refusal_out(&mut o, r);
                    }
                }
                Err(r) => {
                    o.t("E");
                    refusal_out(&mut o, &r);
                }
            }
        }
        c.case("hy_steps", &i, &o);
    }
    for _ in 0..500 {
        let p = [g.f64_in(7e6), g.f64_in(7e6), g.f64_in(7e6)];
        let cv = cov(&mut g, 1e-4);
        let mut i = W::new();
        for v in p {
            i.f(v);
        }
        for r in cv {
            for v in r {
                i.f(v);
            }
        }
        let (h, u) = sigma_hu(&p, &cv);
        let mut o = W::new();
        o.fc(h).fc(u);
        c.case("hy_sigma", &i, &o);
    }
}
