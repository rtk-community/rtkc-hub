//! gnss_engine::spp : position autonome en code sur des époques simulées (le C recalcule le
//! monde), avec doublons, codes aberrants et positions approchées variées.

use crate::sim::{config_in, rand_config};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::sat::Sys;
use gnss_engine::sim::*;
use gnss_engine::spp::solve;
use std::io::Write;

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x5_99);
    for k in 0..300 {
        let mut cfg = rand_config(&mut g, k);
        cfg.duration_s = *g.pick(&[0.0, 120.0, 300.0]);
        cfg.interval_s = 30.0;
        if g.below(5) == 0 {
            cfg.systems = vec![Sys::Glonass];
        }
        let mut world = SimWorld::new(cfg.clone());
        let eps = world.generate();
        let truth = world.truth_position(cfg.start);
        let mut i = W::new();
        config_in(&mut i, &cfg);
        let mut o = W::new();
        i.t(eps.len());
        for e in &eps {
            let mut e = e.clone();
            // Altérations : doublon, code aberrant, satellites retirés.
            let alt = g.below(6);
            let a1 = g.below(e.sats.len() as u64 + 1) as usize;
            let a2 = g.f64_in(2000.0);
            i.t(alt).t(a1).f(a2);
            if !e.sats.is_empty() {
                let j = a1.min(e.sats.len() - 1);
                match alt {
                    0 => {
                        let d = e.sats[j].clone();
                        e.sats.push(d);
                    }
                    1 => {
                        for s in e.sats[j].signals.iter_mut() {
                            if let Some(p) = s.code.as_mut() {
                                *p += a2;
                            }
                        }
                    }
                    2 => e.sats.truncate(j),
                    _ => {}
                }
            }
            let approx = match g.below(4) {
                0 => None,
                1 => Some(truth),
                2 => Some([1e6, 0.0, 0.0]),
                _ => Some([truth[0] + 1000.0, truth[1], f64::NAN]),
            };
            match approx {
                Some(p) => i.f(p[0]).f(p[1]).f(p[2]),
                None => i.none(),
            };
            match solve(&e, &world.nav, approx) {
                Some(s) => o.fc(s.pos[0]).fc(s.pos[1]).fc(s.pos[2]).t(s.n_sats).fc(s.rms_m).b(s.iono_free),
                None => o.none(),
            };
        }
        c.case("spp_solve", &i, &o);
    }
}
