//! Générateur aléatoire : programmes d'appels sur StdRng (rand 0.8, rand_distr 0.4).
//! Entrée : graine (u64 ou `x` + 32 octets), puis opérations `code args…` ; sortie : résultats.

use crate::tok::{Corpus, Rng as Gen, W};
use rand::prelude::*;
use rand_distr::{Normal, Open01, StandardNormal};
use std::io::Write;

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Gen(0x5EED_0001);
    let mut seeds: Vec<u64> = vec![0, 1, 2, 7, 42, 54, 9, u64::MAX, 0x5EED_5A7E_11E5, 1 << 63];
    for _ in 0..300 {
        seeds.push(g.next());
    }
    for (si, &seed) in seeds.iter().enumerate() {
        for prog in 0..6 {
            let from_seed = prog == 5;
            let bytes = g.bytes(32);
            let mut rng = if from_seed {
                let mut s = [0u8; 32];
                s.copy_from_slice(&bytes);
                StdRng::from_seed(s)
            } else {
                StdRng::seed_from_u64(seed)
            };
            let (mut i, mut o) = (W::new(), W::new());
            if from_seed {
                i.t("s").x(&bytes);
            } else {
                i.t("u").t(seed);
            }
            let nops = if si < 10 { 400 } else { 120 };
            for _ in 0..nops {
                let op = if prog == 0 { g.below(3) } else { g.below(16) };
                i.t(op);
                match op {
                    0 => {
                        o.t(rng.next_u32());
                    }
                    1 => {
                        o.t(rng.next_u64());
                    }
                    2 => {
                        o.f(rng.gen::<f64>());
                    }
                    3 => {
                        o.f(rng.sample::<f64, _>(Open01));
                    }
                    4 | 5 => {
                        let lo: f64 = *g.pick(&[-1.0, 0.0, -5.0, 0.002, -1e-12, -0.25, -1e300, 3.0]);
                        let w = *g.pick(&[2.0, 1.0, 10.0, 0.013, 2e-12, 0.5, 1e300, 1e-300]);
                        let hi = lo + w;
                        let hi = if hi > lo { hi } else { lo + lo.abs().max(1.0) };
                        i.f(lo).f(hi);
                        if op == 4 {
                            o.f(rng.gen_range(lo..hi));
                        } else {
                            o.f(rng.gen_range(lo..=hi));
                        }
                    }
                    6 | 7 => {
                        let lo = g.range_i(-4000, 100) as i32;
                        let hi = lo + g.range_i(1, 6000) as i32;
                        let (lo, hi) = if g.below(10) == 0 { (i32::MIN, i32::MAX) } else { (lo, hi) };
                        i.t(lo).t(hi);
                        if op == 6 {
                            o.t(rng.gen_range(lo..hi));
                        } else {
                            o.t(rng.gen_range(lo..=hi));
                        }
                    }
                    8 | 9 => {
                        let lo = g.next() as i64 >> g.range_i(1, 63);
                        let hi = lo.saturating_add((g.next() >> g.range_i(1, 63)) as i64).max(lo.saturating_add(1));
                        let lo = if lo == hi { lo - 1 } else { lo };
                        let (lo, hi) = if g.below(10) == 0 { (i64::MIN, i64::MAX) } else { (lo, hi) };
                        i.t(lo).t(hi);
                        if op == 8 {
                            o.t(rng.gen_range(lo..hi));
                        } else {
                            o.t(rng.gen_range(lo..=hi));
                        }
                    }
                    10 | 11 => {
                        let lo = g.below(1000) as u64;
                        let hi = lo + 1 + (g.next() >> g.range_i(0, 63));
                        let hi = hi.max(lo + 1);
                        i.t(lo).t(hi);
                        if op == 10 {
                            o.t(rng.gen_range(lo..hi));
                        } else {
                            o.t(rng.gen_range(lo..=hi));
                        }
                    }
                    12 => {
                        let lo = g.below(100) as u32;
                        let hi = lo + 1 + g.below(1 << 31) as u32;
                        i.t(lo).t(hi);
                        o.t(rng.gen_range(lo..hi));
                        o.t(rng.gen_range(lo..=hi));
                    }
                    13 => {
                        let p = *g.pick(&[0.0, 0.5, 1.0, 0.3, 1e-9, 0.999999, 0.75]);
                        i.f(p);
                        o.b(rng.gen_bool(p));
                    }
                    14 => {
                        let n = *g.pick(&[0usize, 1, 2, 3, 7, 10, 31, 1000, 65536]);
                        i.t(n);
                        let v: Vec<usize> = (0..n).collect();
                        match v.choose(&mut rng) {
                            Some(x) => o.t(*x),
                            None => o.none(),
                        };
                        let len = g.range_i(1, 1000) as usize;
                        i.t(len);
                        o.t(rng.gen_range(0..len));
                    }
                    _ => {
                        let k = g.range_i(1, 40);
                        i.t(k);
                        for _ in 0..k {
                            o.f(rng.sample::<f64, _>(StandardNormal));
                        }
                        let (m, s) = (g.f64_in(10.0), g.f64_in(3.0));
                        i.f(m).f(s);
                        o.f(Normal::new(m, s).unwrap().sample(&mut rng));
                    }
                }
            }
            c.case("rng_prog", &i, &o);
        }
    }
    // Longues séries de loi normale (le cas « zéro » du ziggurat, i = 0, tombe 1 fois sur 256).
    for seed in 0..40u64 {
        let mut rng = StdRng::seed_from_u64(seed * 7919);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(seed * 7919).t(5000);
        let mut acc = 0u64;
        for _ in 0..5000 {
            let v: f64 = rng.sample(StandardNormal);
            acc = acc.rotate_left(7) ^ v.to_bits();
        }
        o.t(acc);
        c.case("rng_normal_series", &i, &o);
    }
}
