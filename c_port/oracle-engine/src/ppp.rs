//! gnss_engine::ppp, ar et atmo : filtre PPP sur des mondes simulés (le C recalcule le monde avec
//! son propre simulateur), résolution des ambiguïtés, atmosphère régionale.

use crate::combine::msgs_out;
use crate::models::v3_out;
use crate::sim::{config_in, rand_config};
use crate::tok::{Corpus, Rng, W};
use gnss_codec::ssr::{decode_ssr, encode_ssr_igs};
use gnss_engine::ar::{ArConfig, ArSummary};
use gnss_engine::atmo::*;
use gnss_engine::combine::CombineConfig;
use gnss_engine::models::Geodetic;
use gnss_engine::ppp::*;
use gnss_engine::provider::SatProvider;
use gnss_engine::sat::Sys;
use gnss_engine::sim::*;
use gnss_engine::ssr::SsrStore;
use gnss_engine::tides::StationTides;
use std::io::Write;

fn summary_out(o: &mut W, a: &ArSummary) {
    o.b(a.fixed).fc(a.ratio).fc(a.success_rate).t(a.n_candidates).t(a.n_fixed).t(a.n_held);
    o.fc(a.max_resid_sigma).fc(a.consistency).fc(a.pos_var_ratio).t(a.excluded.len());
    for (s, why) in &a.excluded {
        o.t(s.sys as u8).t(s.prn).x(why.as_bytes());
    }
    match &a.reason {
        Some(r) => o.x(r.as_bytes()),
        None => o.none(),
    };
}

pub fn solution_out(o: &mut W, r: &Result<Solution, PppError>) {
    let s = match r {
        Ok(s) => s,
        Err(e) => {
            o.t("E").x(e.to_string().as_bytes());
            return;
        }
    };
    o.t(s.t.sec).fc(s.t.frac);
    v3_out(o, &s.pos);
    for row in &s.cov {
        v3_out(o, row);
    }
    v3_out(o, &s.sigma_enu);
    o.fc(s.ztd_wet).fc(s.ztd_sigma).fc(s.zhd).t(s.clk.len());
    for (sy, c) in &s.clk {
        o.t(*sy as u8).fc(*c);
    }
    o.t(s.n_sat).t(s.n_obs).t(s.n_rejected).fc(s.rms_code).fc(s.rms_phase).t(s.epochs).b(s.fixed).fc(s.ratio);
    o.t(s.sats.len());
    for q in &s.sats {
        o.t(q.sat.sys as u8).t(q.sat.prn).fc(q.az_deg).fc(q.el_deg).t(q.residuals.len());
        for (b, c, p) in &q.residuals {
            o.t(*b);
            match c {
                Some(v) => o.fc(*v),
                None => o.none(),
            };
            match p {
                Some(v) => o.fc(*v),
                None => o.none(),
            };
        }
        match q.iono_m {
            Some(v) => o.fc(v),
            None => o.none(),
        };
        o.b(q.slip).b(q.rejected);
    }
    match &s.ar {
        Some(a) => summary_out(o, a),
        None => {
            o.none();
        }
    }
}

pub fn ar_config(g: &mut Rng) -> ArConfig {
    let mut a = ArConfig::default();
    if g.below(3) != 0 {
        // Réglages relâchés : la résolution est tentée dès les premières minutes.
        a.max_var_cycles2 = *g.pick(&[25.0, 4.0, 1.0]);
        a.min_arc_epochs = g.range_i(1, 6) as u32;
        a.min_success_rate = *g.pick(&[0.9, 0.99, 0.999]);
        a.min_elevation_deg = *g.pick(&[10.0, 15.0]);
        a.ratio_threshold = *g.pick(&[2.0, 3.0]);
    }
    a.hold = g.below(2) == 0;
    a.hold_min_epochs = g.range_i(2, 10) as u32;
    a.max_pos_var_ratio = *g.pick(&[0.0, 2.0]);
    if g.below(3) == 0 {
        a.max_pos_sigma_h_m = 0.05;
        a.max_pos_sigma_u_m = 0.1;
    }
    a.consistency_alpha = *g.pick(&[1e-3, 0.0, 1e-3]);
    a.max_exclusions = g.range_i(0, 3) as usize;
    a
}

pub fn ar_config_in(i: &mut W, a: &ArConfig) {
    i.b(a.enabled).f(a.ratio_threshold).f(a.min_success_rate).f(a.consistency_alpha).f(a.consistency_tolerance_cycles);
    i.f(a.max_resid_sigma).t(a.max_exclusions).t(a.max_search_iter).f(a.min_elevation_deg).t(a.min_arc_epochs).t(a.min_amb);
    i.f(a.max_pos_var_ratio).f(a.max_pos_sigma_h_m).f(a.max_pos_sigma_u_m).f(a.max_var_cycles2).b(a.hold).t(a.hold_min_epochs);
    i.f(a.hold_sigma_cycles).t(a.systems.len());
    for s in &a.systems {
        i.t(*s as u8);
    }
}

pub fn ppp_config_in(i: &mut W, c: &PppConfig) {
    match c.mode {
        PosMode::Static => i.t(0),
        PosMode::Kinematic { q } => i.t(1).f(q),
        PosMode::Fixed(p) => i.t(2).f(p[0]).f(p[1]).f(p[2]),
    };
    i.t(c.systems.len());
    for s in &c.systems {
        i.t(*s as u8);
    }
    i.t(c.bands.len());
    for (s, b) in &c.bands {
        i.t(*s as u8).t(b.len());
        for x in b {
            i.t(*x);
        }
    }
    for v in [
        c.elevation_mask_deg, c.sigma_code, c.sigma_phase, c.glonass_code_factor, c.q_ztd, c.q_iono, c.sigma0_pos,
        c.sigma0_ztd, c.sigma0_iono, c.sigma0_amb, c.max_gap_s, c.outlier_sigma, c.gf_slip_m, c.mw_slip_cycles,
        c.noise_correlation_s,
    ] {
        i.f(v);
    }
    i.b(c.tides);
    match c.station_tides.pole_arcsec {
        Some((x, y)) => i.f(x).f(y),
        None => i.none(),
    };
    i.b(c.windup).f(c.arp_offset_enu[0]).f(c.arp_offset_enu[1]).f(c.arp_offset_enu[2]).f(c.humidity);
    i.b(c.use_code_bias).b(c.use_phase_bias);
    match &c.ar {
        Some(a) => ar_config_in(i, a),
        None => {
            i.none();
        }
    }
    match c.iono_gm {
        Some((a, b)) => i.f(a).f(b),
        None => i.none(),
    };
}

fn ppp_config(g: &mut Rng, w: &SimWorld, truth: [f64; 3]) -> PppConfig {
    let mut c = PppConfig::default();
    c.mode = match g.below(6) {
        0 => PosMode::Kinematic { q: *g.pick(&[1.0, 1e-4]) },
        1 => PosMode::Fixed(truth),
        _ => PosMode::Static,
    };
    c.systems = w.cfg.systems.clone();
    if g.below(5) == 0 && c.systems.len() > 1 {
        c.systems.pop();
    }
    if g.below(6) == 0 {
        c.bands[0].1 = vec![1, 2];
    }
    c.elevation_mask_deg = *g.pick(&[10.0, 5.0, 15.0]);
    c.noise_correlation_s = *g.pick(&[5.0, 0.0, 60.0]);
    c.tides = g.below(4) != 0;
    if g.below(4) == 0 {
        c.station_tides = StationTides { ocean: None, pole_arcsec: Some((0.1, 0.35)) };
    }
    c.windup = g.below(4) != 0;
    c.arp_offset_enu = w.cfg.arp_offset_enu;
    c.use_code_bias = g.below(4) != 0;
    c.use_phase_bias = g.below(3) != 0;
    c.ar = if g.below(3) != 0 { Some(ar_config(g)) } else { None };
    c.iono_gm = if g.below(5) == 0 { Some((0.05, 600.0)) } else { None };
    if g.below(8) == 0 {
        c.outlier_sigma = 2.0;
    }
    if g.below(8) == 0 {
        c.max_gap_s = 10.0;
    }
    c
}

fn run_one(g: &mut Rng, k: usize, step: bool) -> (W, W) {
    let mut cfg = rand_config(g, k);
    cfg.duration_s = *g.pick(&[300.0, 600.0, 900.0, 1200.0]);
    cfg.interval_s = 30.0;
    if g.below(4) == 0 {
        cfg.interval_s = 15.0;
        cfg.duration_s = 450.0;
    }
    if step {
        cfg.interval_s = *g.pick(&[1.0, 5.0, 10.0]);
        cfg.duration_s = cfg.interval_s * *g.pick(&[60.0, 150.0]);
    }
    cfg.systems.retain(|s| *s != Sys::Beidou || g.below(2) == 0);
    if cfg.systems.is_empty() {
        cfg.systems = vec![Sys::Gps];
    }
    if !matches!(cfg.motion, Motion::Static) && g.below(2) == 0 {
        cfg.motion = Motion::Static;
    }
    let mut world = SimWorld::new(cfg.clone());
    let epochs = world.generate();
    let truth = world.truth_position(cfg.start);
    let mut pcfg = ppp_config(g, &world, truth);
    let prov_kind = g.below(3);
    let mut i = W::new();
    if step {
        // Lot 3 : pas d'arc en secondes (min_arc_step_s) et temps de corrélation.
        let mut a = ar_config(g);
        a.min_arc_step_s = *g.pick(&[0.0, 5.0, 30.0, -1.0, 60.0]);
        pcfg.noise_correlation_s = *g.pick(&[5.0, 30.0, 0.0]);
        i.f(a.min_arc_step_s);
        pcfg.ar = Some(a);
    }
    config_in(&mut i, &cfg);
    ppp_config_in(&mut i, &pcfg);
    i.t(prov_kind);
    let mut o = W::new();
    let mut ppp = Ppp::new(pcfg);
    let tp = world.provider();
    let sp = world.ssr_provider();
    let prov: &dyn SatProvider = if prov_kind == 0 { &sp } else { &tp };
    // Trous et époques retirées pour éprouver le suivi.
    let drop_from = g.below(epochs.len() as u64 + 1) as usize;
    let drop_n = if g.below(3) == 0 { g.range_i(1, 4) as usize } else { 0 };
    i.t(drop_from).t(drop_n);
    for (e_i, e) in epochs.iter().enumerate() {
        if e_i >= drop_from && e_i < drop_from + drop_n {
            continue;
        }
        let r = ppp.process(e, prov);
        solution_out(&mut o, &r);
    }
    let (vc, vp) = ppp.variance_factors();
    o.fc(vc).fc(vp).t(ppp.keys().len());
    for (s, b, v, idx) in ppp.ambiguities() {
        o.t(s.sys as u8).t(s.prn).t(b).fc(v).t(idx);
    }
    let held = ppp.ar_memory().held();
    o.t(held.len()).t(ppp.ar_memory().releases);
    for (s, b, r, n) in held {
        o.t(s.sys as u8).t(s.prn).t(b).t(r.prn).t(n);
    }
    (i, o)
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x999_A2);
    for k in 0..240 {
        let (i, o) = run_one(&mut g, k, false);
        c.case("ppp_run", &i, &o);
    }
    atmo(c, &mut g);
    // Lot 3 : PPP à 1, 5 et 10 s avec résolution d'ambiguïtés et pas d'arc en secondes.
    let mut g = Rng(0x999_A3);
    for k in 0..60 {
        let (i, o) = run_one(&mut g, k, true);
        c.case("ppp_run_step", &i, &o);
    }
}

fn atmo<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    for k in 0..60 {
        let mut base = rand_config(g, k);
        base.duration_s = *g.pick(&[300.0, 600.0]);
        base.interval_s = 30.0;
        base.systems = vec![Sys::Gps];
        base.motion = Motion::Static;
        base.slip_every_s = None;
        let mut atm = crate::models::atmosphere(g);
        atm.origin = base.marker;
        atm.t0 = base.start;
        base.atmosphere = Some(atm);
        let ns = g.range_i(3, 5) as usize;
        let mut i = W::new();
        config_in(&mut i, &base);
        i.t(ns);
        let mut stations: Vec<Vec<StationAtmo>> = Vec::new();
        let mut o = W::new();
        let mut last_t = base.start;
        for s in 0..ns {
            let mut cfg = base.clone();
            cfg.receiver_seed = 100 + s as u64;
            cfg.marker = Geodetic { lat: base.marker.lat + g.f64_in(0.004), lon: base.marker.lon + g.f64_in(0.004), h: base.marker.h + g.f64_in(50.0) };
            i.f(cfg.marker.lat).f(cfg.marker.lon).f(cfg.marker.h);
            let mut world = SimWorld::new(cfg.clone());
            let eps = world.generate();
            let mut pc = PppConfig::default();
            pc.mode = PosMode::Fixed(world.truth_position(cfg.start));
            pc.systems = vec![Sys::Gps];
            pc.arp_offset_enu = cfg.arp_offset_enu;
            let mut ppp = Ppp::new(pc);
            let tp = world.provider();
            let mut v = Vec::new();
            for e in &eps {
                if let Ok(sol) = ppp.process(e, &tp) {
                    let name = format!("BASE{s}");
                    v.push(extract(&name, &ppp, &sol));
                    last_t = e.t;
                }
            }
            stations.push(v);
        }
        // Modèle à chaque époque commune (même indice).
        let ne = stations.iter().map(|v| v.len()).min().unwrap_or(0);
        let sb = *g.pick(&[5.0, 0.5]);
        i.f(sb);
        let mut last_model = None;
        for e in 0..ne {
            let at: Vec<StationAtmo> = stations.iter().map(|v| v[e].clone()).collect();
            for st in &at {
                o.x(st.station.as_bytes()).fc(st.pos.lat).fc(st.pos.lon).fc(st.pos.h).fc(st.zwd).fc(st.zwd_sigma).t(st.slants.len());
                for sl in &st.slants {
                    o.t(sl.sat.prn).fc(sl.az).fc(sl.el).fc(sl.lat_pp).fc(sl.lon_pp).fc(sl.mf).fc(sl.stec_tecu).fc(sl.sigma_tecu);
                }
            }
            match fit(&at, sb) {
                Some(m) => {
                    o.fc(m.lat0).fc(m.lon0);
                    for a in m.a {
                        o.fc(a);
                    }
                    o.fc(m.sigma_vtec);
                    for a in m.cov_diag {
                        o.fc(a);
                    }
                    o.t(m.station_bias.len());
                    for (n, s, b) in &m.station_bias {
                        o.x(n.as_bytes()).t(*s as u8).fc(*b);
                    }
                    o.t(m.zwd_nodes.len()).fc(m.h0).t(m.n_obs);
                    for (a, b, cc, d, e2) in &m.zwd_nodes {
                        o.fc(*a).fc(*b).fc(*cc).fc(*d).fc(*e2);
                    }
                    let q = (m.lat0 + 0.001, m.lon0 - 0.001);
                    o.fc(m.vtec_at(q.0, q.1)).fc(m.sigma_at(q.0, q.1)).of(m.zwd_at(q.0, q.1, 120.0));
                    last_model = Some(m);
                }
                None => {
                    o.none();
                }
            }
        }
        // Message VTEC, magasin SSR, rover contraint (une seule constellation : voir README).
        let Some(mut m) = last_model else {
            c.case("ppp_atmo", &i, &o);
            continue;
        };
        m.zwd_constraint = g.below(2) == 0;
        i.b(m.zwd_constraint);
        let ccfg = CombineConfig::default();
        let msg = to_message(&m, &ccfg, 3);
        msgs_out(&mut o, &[msg.clone()]);
        let mut store = SsrStore::default();
        if let Ok(p) = encode_ssr_igs(&msg) {
            if let Some(d) = decode_ssr(&p) {
                store.ingest(&d, last_t);
            }
        }
        let mut rcfg = base.clone();
        rcfg.receiver_seed = 999;
        rcfg.marker = Geodetic { lat: base.marker.lat + g.f64_in(0.003), lon: base.marker.lon + g.f64_in(0.003), h: base.marker.h };
        i.f(rcfg.marker.lat).f(rcfg.marker.lon);
        let mut world = SimWorld::new(rcfg.clone());
        let eps = world.generate();
        let tp = world.provider();
        let mut pc = PppConfig::default();
        pc.systems = vec![Sys::Gps];
        pc.arp_offset_enu = rcfg.arp_offset_enu;
        let use_ssr = g.below(2) == 0;
        i.b(use_ssr);
        let mut ppp = Ppp::new(pc);
        let sv = SsrVtec { store: &store, max_age_s: 1e9 };
        for e in &eps {
            let r = if use_ssr { ppp.process_with(e, &tp, Some(&sv)) } else { ppp.process_with(e, &tp, Some(&Unbiased(&m))) };
            solution_out(&mut o, &r);
        }
        c.case("ppp_atmo", &i, &o);
    }
}
