//! gnss_engine::lambda : décorrélation, recherche, taux de réussite, LAMBDA, lois.

use crate::la::{put_in, put_out};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::lambda::*;
use nalgebra::{DMatrix, DVector};
use std::io::Write;

fn cands_out(o: &mut W, c: &[DVector<f64>], d: &[f64]) {
    o.t(c.len());
    for v in c {
        o.t(v.len());
        v.iter().for_each(|x| {
            o.fc(*x);
        });
    }
    d.iter().for_each(|x| {
        o.fc(*x);
    });
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x1A3B_DA00);
    for t in 0..3000 {
        let n = g.range_i(1, 12) as usize;
        let sc = *g.pick(&[0.002, 0.02, 0.3, 4.0, 50.0]);
        let b = DMatrix::from_fn(n, n, |_, _| g.f64_in(1.0));
        let mut q = &b * b.transpose() * sc + DMatrix::identity(n, n) * (sc * *g.pick(&[0.01, 0.1, 1e-6]));
        let mut a = DVector::from_fn(n, |_, _| g.f64_in(8.0));
        let mut qn = n;
        match t % 23 {
            0 => q[(0, 0)] = -1.0,
            1 => a[0] = f64::NAN,
            2 => qn = n + 1,
            3 => q[(n - 1, n - 1)] = f64::NAN,
            4 => a[n - 1] = f64::INFINITY,
            5 => q = DMatrix::zeros(n, n),
            _ => {}
        }
        let q = if qn != n { DMatrix::from_fn(qn, qn, |i, j| if i == j { 1.0 } else { 0.0 }) } else { q };
        let (mut i, mut o) = (W::new(), W::new());
        i.t(n);
        a.iter().for_each(|x| {
            i.f(*x);
        });
        put_in(&mut i, &q);
        let starts: Vec<usize> = vec![0, g.below(n as u64 + 2) as usize, n, n + 3];
        let p0s = [0.999, 0.9, 0.5, 1.5, -0.1, f64::NAN];
        let ms = [1usize, 2, g.range_i(1, 6) as usize];
        let iters = [GE_MAX, 0usize, 1, g.range_i(2, 60) as usize];
        match decorrelate(&a, &q) {
            None => {
                o.none();
            }
            Some(dec) => {
                put_out(&mut o, &dec.l);
                dec.d.iter().for_each(|x| {
                    o.fc(*x);
                });
                put_out(&mut o, &dec.z);
                dec.zhat.iter().for_each(|x| {
                    o.fc(*x);
                });
                o.t(dec.len()).b(dec.is_empty());
                for &s in &starts {
                    o.fc(dec.success_rate(s));
                }
                for p0 in p0s {
                    match dec.partial_start(p0) {
                        Some(p) => o.t(p),
                        None => o.none(),
                    };
                }
                for &s in &starts {
                    for &m in &ms {
                        for &it in &iters {
                            let sr = dec.search(s, m, it);
                            cands_out(&mut o, &sr.cands, &sr.dists);
                            o.b(sr.complete);
                        }
                    }
                    if s <= n {
                        put_out(&mut o, &dec.rows_of(s));
                    }
                }
            }
        }
        for &m in &ms {
            match lambda(&a, &q, m) {
                Some((cc, d)) => cands_out(&mut o, &cc, &d),
                None => {
                    o.none();
                }
            }
            for &it in &iters {
                match lambda_with(&a, &q, m, it) {
                    Some((cc, d, comp)) => {
                        cands_out(&mut o, &cc, &d);
                        o.b(comp);
                    }
                    None => {
                        o.none();
                    }
                }
            }
        }
        match lambda(&a, &q, 0) {
            Some(_) => o.t("?"),
            None => o.none(),
        };
        i.t(starts[1]).t(ms[2]).t(iters[3]);
        c.case("lambda", &i, &o);
    }
    for _ in 0..20000 {
        let x = match g.below(4) {
            0 => g.f64_any(),
            1 => g.f64_in(1.0).abs(),
            2 => g.f64_in(30.0),
            _ => *g.pick(&[0.0, -0.0, 0.5, 1.0, 0.02425, 0.97575, 1e-300, 1.0 - 1e-16]),
        };
        let k = g.below(12) as usize;
        let (mut i, mut o) = (W::new(), W::new());
        i.f(x).t(k);
        o.fc(erfc(x)).fc(norm_quantile(x)).fc(chi2_quantile(k, x));
        c.case("lambda_law", &i, &o);
    }
}

const GE_MAX: usize = MAX_SEARCH_ITER;
