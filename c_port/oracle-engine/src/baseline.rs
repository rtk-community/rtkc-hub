//! gnss_engine::baseline : lignes de base entre deux récepteurs simulés (réseau de simnet),
//! observations altérées (codes de signal changés, phases ou C/N0 absents, temps de
//! verrouillage, signaux retirés) pour exercer l'harmonisation, puis suites d'époques avec
//! références manquantes ou décalées, déplacement de la référence et remise à zéro.

use crate::models::{antenna, antenna_in, atmosphere_in, geo_in};
use crate::ppp::{ar_config, ppp_config_in, solution_out};
use crate::sim::{config_in, rand_config};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::baseline::*;
use gnss_engine::models::Geodetic;
use gnss_engine::obs::EpochObs;
use gnss_engine::ppp::PosMode;
use gnss_engine::sat::{Signal, Sys};
use gnss_engine::sim::Motion;
use gnss_engine::simnet::*;
use std::io::Write;

/// Altération reproductible des observations (le C rejoue le même générateur).
pub fn alter(g: &mut Rng, e: &mut EpochObs) {
    for s in e.sats.iter_mut() {
        let mut drop = Vec::new();
        for (q, x) in s.signals.iter_mut().enumerate() {
            match g.below(20) {
                0 => {
                    if s.sat.sys == Sys::Gps && x.sig.band == 2 && x.sig.attr == 'W' {
                        x.sig = Signal::new(2, 'L');
                    }
                }
                1 => {
                    if s.sat.sys == Sys::Gps && x.sig.band == 2 {
                        x.sig = Signal::new(2, 'X');
                    }
                }
                2 => x.phase = None,
                3 => x.cnr = None,
                4 => x.lock_ms = Some(g.below(100_000)),
                5 => drop.push(q),
                _ => {}
            }
        }
        for q in drop.into_iter().rev() {
            s.signals.remove(q);
        }
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xBA5E_11E);
    // Fonctions simples.
    for _ in 0..300 {
        let rec = *g.pick(&["UNICORE UM980", "um980", "Um-980 x", "UM982", "SEPT", "", "é um980"]);
        let sys = *g.pick(&[Sys::Gps, Sys::Galileo, Sys::Beidou, Sys::Qzss, Sys::Sbas, Sys::Glonass, Sys::Navic]);
        let (a, b) = (
            Signal::new(*g.pick(&[1u8, 2, 5, 6, 7, 8]), *g.pick(&['C', 'S', 'L', 'X', 'I', 'Q', 'B', 'D', 'P', 'Z', 'W'])),
            Signal::new(*g.pick(&[1u8, 2, 5, 6, 7, 8]), *g.pick(&['C', 'S', 'L', 'X', 'I', 'Q', 'B', 'D', 'P', 'Z', 'W'])),
        );
        let cfg = BaselineConfig::default();
        let (l, dh) = (g.f64_any(), g.f64_in(1e3));
        let mut i = W::new();
        i.x(rec.as_bytes()).t(sys as u8).t(a.band).t(a.attr as u32).t(b.band).t(b.attr as u32).f(l).f(dh);
        let mut o = W::new();
        o.b(l2w_unreliable(rec)).b(same_signal(sys, a, b)).b(same_signal(sys, a, a)).fc(cfg.ztd_sigma(l, dh));
        c.case("bl_misc", &i, &o);
    }
    for k in 0..150 {
        let mut world = rand_config(&mut g, k);
        world.duration_s = *g.pick(&[60.0, 150.0, 300.0]);
        world.interval_s = 30.0;
        world.atmosphere = None;
        world.motion = Motion::Static;
        if g.below(3) == 0 {
            world.systems = vec![Sys::Gps, Sys::Galileo];
        }
        let center = Geodetic { lat: 0.8 + g.f64_in(0.1), lon: 0.05 + g.f64_in(0.1), h: 200.0 };
        let mut net = NetworkConfig::new(center, world.clone());
        let d = *g.pick(&[0.0, 1e-5, 3e-4, 1.5e-3]);
        net.receivers.push(NetReceiver::base("A", center));
        net.receivers.push(NetReceiver::base("B", Geodetic { lat: center.lat + d, lon: center.lon - d, h: 200.0 + g.f64_in(30.0) }));
        net.receivers[1].arp_h = g.f64_in(2.0).abs();
        let mut cfg = BaselineConfig::default();
        if g.below(3) == 0 {
            cfg.ppp.ar = Some(ar_config(&mut g));
        }
        if g.below(4) == 0 {
            cfg.ppp.mode = PosMode::Kinematic { q: 1.0 };
        }
        cfg.ppp.elevation_mask_deg = *g.pick(&[10.0, 5.0, 15.0]);
        cfg.avoid_gps_l2w_b = g.below(3) == 0;
        cfg.avoid_gps_l2w_a = g.below(3) == 0;
        cfg.humidity = *g.pick(&[0.7, 0.5]);
        if g.below(4) == 0 {
            cfg.ref_antenna = Some(antenna(&mut g));
        }
        if g.below(4) == 0 {
            cfg.ppp.rcv_antenna = Some(antenna(&mut g));
        }
        let mut i = W::new();
        config_in(&mut i, &world);
        geo_in(&mut i, &center);
        atmosphere_in(&mut i, &net.atmosphere);
        for r in &net.receivers {
            geo_in(&mut i, &r.marker);
            i.f(r.arp_h);
        }
        ppp_config_in(&mut i, &cfg.ppp);
        for a in [&cfg.ref_antenna, &cfg.ppp.rcv_antenna] {
            match a {
                Some(a) => antenna_in(&mut i, a),
                None => {
                    i.none();
                }
            }
        }
        i.b(cfg.avoid_gps_l2w_b).b(cfg.avoid_gps_l2w_a).f(cfg.humidity);
        let run = simulate(&net);
        let ra = &run.receivers[0];
        let rb = &run.receivers[1];
        let ref_pos = gnss_engine::models::add(&center.to_ecef(), &[g.f64_in(0.01), g.f64_in(0.01), g.f64_in(0.01)]);
        i.f(ref_pos[0]).f(ref_pos[1]).f(ref_pos[2]);
        let mut bl = Baseline::new(cfg, ref_pos);
        let seed = g.next();
        i.t(seed);
        let mut h = Rng(seed);
        let mut o = W::new();
        for k in 0..ra.obs.len() {
            let mut ea = ra.obs[k].clone();
            let mut eb = rb.obs[k].clone();
            alter(&mut h, &mut ea);
            alter(&mut h, &mut eb);
            match h.below(12) {
                0 => {}
                1 => {
                    ea.t = ea.t.add_secs(1.0);
                    bl.push_reference(ea);
                }
                2 => {
                    let p = bl.reference();
                    bl.move_reference(gnss_engine::models::add(&p, &[0.01, -0.02, 0.005]));
                    bl.push_reference(ea);
                }
                3 if k > 2 => {
                    bl.reset();
                    bl.push_reference(ea);
                }
                _ => bl.push_reference(ea),
            }
            match bl.push_rover(&eb, &run.nav) {
                Some(r) => solution_out(&mut o, &r),
                None => {
                    o.none();
                }
            }
            o.t(bl.n_epochs).t(bl.n_skipped).x(bl.signal_codes().as_bytes());
            match bl.ppp.position() {
                Some(p) => o.fc(p[0]).fc(p[1]).fc(p[2]),
                None => o.none(),
            };
        }
        let fb = bl.antenna_fallbacks();
        o.t(fb.len());
        for f in fb {
            o.t(f.sys as u32).t(f.band).t(f.used_sys as u32).t(f.used_band);
        }
        c.case("bl_run", &i, &o);
    }
}
