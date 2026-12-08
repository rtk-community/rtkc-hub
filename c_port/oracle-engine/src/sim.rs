//! gnss_engine::sim : monde simulé (constellations, éphémérides quantifiées, SSR vrai, mesures,
//! vérité), avec le générateur de rand/rand_distr reproduit côté C.

use crate::combine::{msgs_out, state_out};
use crate::models::{atmosphere, atmosphere_in, ep_in, geo_in, v3_out};
use crate::products::nav_out;
use crate::tok::{Corpus, Rng, W};
use gnss_engine::combine::CombineConfig;
use gnss_engine::models::Geodetic;
use gnss_engine::provider::SatProvider;
use gnss_engine::sat::{Sat, Signal, Sys};
use gnss_engine::sim::*;
use gnss_engine::time::Epoch;
use std::io::Write;

pub fn rand_config(g: &mut Rng, k: usize) -> SimConfig {
    let mut c = SimConfig::default();
    if k % 5 != 0 {
        c.start = Epoch::from_gps(g.range_i(2300, 2450), g.range_i(0, 604_799) as f64);
    }
    c.duration_s = *g.pick(&[0.0, 60.0, 120.0, 300.0, 600.0, 1800.0]);
    c.interval_s = *g.pick(&[1.0, 15.0, 30.0, 30.0, 60.0]);
    if c.duration_s / c.interval_s > 40.0 {
        c.interval_s = c.duration_s / 20.0;
    }
    c.marker = Geodetic { lat: g.f64_in(1.4), lon: g.f64_in(3.1), h: g.f64_in(1500.0).abs() };
    c.motion = match g.below(6) {
        0 => Motion::Circle { radius_m: 50.0 + g.f64_in(20.0), period_s: 600.0 },
        1 => Motion::Step { at_s: 60.0, enu: [g.f64_in(1.0), g.f64_in(1.0), g.f64_in(0.3)] },
        2 => Motion::Line { speed_mps: 10.0 + g.f64_in(5.0), azimuth: g.f64_in(3.0), length_m: *g.pick(&[0.0, 500.0]) },
        _ => Motion::Static,
    };
    c.systems = match g.below(7) {
        0 => vec![Sys::Gps],
        1 => vec![Sys::Galileo],
        2 => vec![Sys::Gps, Sys::Glonass],
        3 => vec![Sys::Beidou, Sys::Gps],
        4 => vec![Sys::Gps, Sys::Galileo, Sys::Beidou, Sys::Glonass],
        _ => vec![Sys::Gps, Sys::Galileo],
    };
    c.signals = vec![
        (Sys::Gps, vec![Signal::new(1, 'C'), Signal::new(2, 'W'), Signal::new(5, 'Q')]),
        (Sys::Galileo, vec![Signal::new(1, 'C'), Signal::new(5, 'Q'), Signal::new(7, 'Q')]),
        (Sys::Glonass, vec![Signal::new(1, 'C'), Signal::new(2, 'C')]),
        (Sys::Beidou, vec![Signal::new(2, 'I'), Signal::new(7, 'I'), Signal::new(6, 'I')]),
    ];
    if g.below(4) == 0 {
        c.signals[0].1.push(Signal::new(1, 'W'));
        c.signals.swap(0, 1);
    }
    c.noise_code = *g.pick(&[0.3, 0.0, 1.0]);
    c.noise_phase = *g.pick(&[0.002, 0.0, 0.01]);
    c.clk_rcv_s = g.f64_in(1e-3);
    c.clk_rcv_drift = g.f64_in(1e-8);
    c.tides = g.below(3) != 0;
    c.windup = g.below(3) != 0;
    c.ssr_offsets = g.below(3) != 0;
    c.sat_code_bias_m = *g.pick(&[3.0, 0.0, 1.0]);
    c.sat_phase_bias_m = *g.pick(&[0.1, 0.0]);
    c.rcv_code_bias_m = *g.pick(&[2.0, 0.0]);
    c.rcv_phase_bias_m = *g.pick(&[0.05, 0.0]);
    c.slip_every_s = if g.below(3) == 0 { Some(*g.pick(&[30.0, 90.0, 1.0])) } else { None };
    c.elevation_mask_deg = *g.pick(&[5.0, 10.0, 0.0, 30.0]);
    c.arp_offset_enu = [g.f64_in(0.1), g.f64_in(0.1), g.f64_in(2.0).abs()];
    c.seed = g.next() % 1000;
    c.receiver_seed = if g.below(3) == 0 { g.next() } else { 0 };
    c.atmosphere = if g.below(3) == 0 {
        let mut a = atmosphere(g);
        a.origin = c.marker;
        a.t0 = c.start;
        Some(a)
    } else {
        None
    };
    c
}

pub fn config_in(i: &mut W, c: &SimConfig) {
    ep_in(i, c.start);
    i.f(c.duration_s).f(c.interval_s);
    geo_in(i, &c.marker);
    match c.motion {
        Motion::Static => i.t(0),
        Motion::Circle { radius_m, period_s } => i.t(1).f(radius_m).f(period_s),
        Motion::Step { at_s, enu } => i.t(2).f(at_s).f(enu[0]).f(enu[1]).f(enu[2]),
        Motion::Line { speed_mps, azimuth, length_m } => i.t(3).f(speed_mps).f(azimuth).f(length_m),
    };
    i.t(c.systems.len());
    for s in &c.systems {
        i.t(*s as u8);
    }
    i.t(c.signals.len());
    for (s, v) in &c.signals {
        i.t(*s as u8).t(v.len());
        for sig in v {
            i.t(sig.band).t(sig.attr as u32);
        }
    }
    i.f(c.noise_code).f(c.noise_phase).f(c.vtec_tecu).f(c.vtec_amplitude).f(c.zwd_m).f(c.zwd_amplitude);
    i.f(c.clk_rcv_s).f(c.clk_rcv_drift).b(c.tides).b(c.windup).b(c.ssr_offsets);
    i.f(c.sat_code_bias_m).f(c.sat_phase_bias_m).f(c.rcv_code_bias_m).f(c.rcv_phase_bias_m);
    i.of(c.slip_every_s).f(c.elevation_mask_deg).f(c.arp_offset_enu[0]).f(c.arp_offset_enu[1]).f(c.arp_offset_enu[2]);
    i.t(c.seed).t(c.receiver_seed);
    match &c.atmosphere {
        Some(a) => atmosphere_in(i, a),
        None => {
            i.none();
        }
    }
}

pub fn truth_out(o: &mut W, t: &EpochTruth) {
    o.t(t.t.sec).fc(t.t.frac);
    v3_out(o, &t.pos);
    o.fc(t.clock_s).fc(t.zhd).fc(t.zwd).t(t.sats.len());
    for s in &t.sats {
        o.t(s.sat.sys as u8).t(s.sat.prn);
        for v in [s.az, s.el, s.stec, s.vtec, s.tropo, s.range, s.sat_clock, s.orbit, s.windup] {
            o.fc(v);
        }
        o.t(s.ambiguities.len());
        for (sig, n) in &s.ambiguities {
            o.t(sig.band).t(sig.attr as u32).t(*n);
        }
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x51_3E_2C);
    for k in 0..400 {
        let cfg = rand_config(&mut g, k);
        let mut i = W::new();
        config_in(&mut i, &cfg);
        let mut o = W::new();
        let mut w = SimWorld::new(cfg.clone());
        nav_out(&mut o, &w.nav);
        let (eps, truths) = w.generate_with_truth();
        o.t(eps.len());
        for (e, t) in eps.iter().zip(truths.iter()) {
            crate::obs::epoch_out(&mut o, e);
            truth_out(&mut o, t);
        }
        o.t(w.injected_slips.len());
        for (t, s) in &w.injected_slips {
            o.t(t.sec).fc(t.frac).t(s.sys as u8).t(s.prn);
        }
        // Époque suivante (temps réel), prolongation des éphémérides.
        let t_next = cfg.start + cfg.duration_s + cfg.interval_s;
        let (e, t) = w.next_epoch_with_truth(t_next);
        crate::obs::epoch_out(&mut o, &e);
        truth_out(&mut o, &t);
        let ext = *g.pick(&[0.0, 3600.0, 4.0 * 3600.0]);
        i.f(ext);
        o.t(w.extend_nav(t_next + ext));
        o.t(w.nav.len());
        // Messages SSR de la vérité.
        let mut ccfg = CombineConfig::default();
        ccfg.update_interval_s = *g.pick(&[5.0, 1.0]);
        ccfg.provider_id = 3;
        i.f(ccfg.update_interval_s);
        msgs_out(&mut o, &w.truth_ssr_messages(cfg.start + cfg.duration_s / 2.0, &ccfg, 4));
        // Fournisseurs.
        let tp = w.provider();
        let sp = w.ssr_provider();
        let sats = w.sats();
        let nq = g.range_i(1, 5);
        i.t(nq);
        for _ in 0..nq {
            let s = if sats.is_empty() || g.below(10) == 0 { Sat::new(Sys::Qzss, 1) } else { *g.pick(&sats) };
            let tq = cfg.start + g.f64_in(cfg.duration_s + 100.0);
            let sig = *g.pick(&[Signal::new(1, 'C'), Signal::new(5, 'Q'), Signal::new(2, 'W')]);
            i.t(s.sys as u8).t(s.prn);
            ep_in(&mut i, tq);
            i.t(sig.band).t(sig.attr as u32);
            for p in [&tp as &dyn SatProvider, &sp as &dyn SatProvider] {
                match p.sat_state(s, tq) {
                    Some(st) => state_out(&mut o, &st),
                    None => {
                        o.none();
                    }
                }
                o.of(p.code_bias(s, sig, tq));
                match p.phase_bias(s, sig, tq) {
                    Some((b, int)) => o.fc(b).b(int),
                    None => o.none(),
                };
                match p.glo_channel(s) {
                    Some(ch) => o.t(ch),
                    None => o.none(),
                };
                o.x(p.name().as_bytes());
            }
            let (bc, bp) = w.truth_sat_bias(s, sig);
            o.fc(bc).fc(bp);
            v3_out(&mut o, &w.truth_position(tq));
            o.fc(w.truth_zwd(tq)).fc(w.truth_vtec(tq, 0.3));
        }
        c.case("sim_world", &i, &o);
    }
}
