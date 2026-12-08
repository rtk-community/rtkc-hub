//! gnss_engine::combine (combinaison de flux SSR) et gnss_engine::stream (distributeur RTCM).

use crate::eph::{eph_in, rand_glo, rand_kepler};
use crate::models::{ep_in, str_in, v3_in};
use crate::tok::{Corpus, Rng, W};
use gnss_codec::msm::Constellation;
use gnss_codec::ssr::*;
use gnss_engine::combine::*;
use gnss_engine::eph::{Ephemeris, NavStore, SatState};
use gnss_engine::sat::{Sat, Signal, Sys};
use gnss_engine::ssr::{SsrOptions, SsrStore};
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;
use std::io::Write;

pub fn state_out(o: &mut W, s: &SatState) {
    for v in s.pos.iter().chain(s.vel.iter()) {
        o.fc(*v);
    }
    o.fc(s.clk).fc(s.clk_drift).fc(s.var).t(s.iode);
}

fn eph_for(g: &mut Rng, sat: Sat, base: Epoch) -> Ephemeris {
    if sat.sys == Sys::Glonass {
        let mut e = rand_glo(g);
        e.sat = sat;
        e.toe = base.add_secs((g.range_i(-2, 1) * 900) as f64);
        e.healthy = g.below(15) != 0;
        Ephemeris::Glonass(e)
    } else {
        let mut k = rand_kepler(g);
        k.sat = sat;
        k.source = match sat.sys {
            Sys::Galileo => gnss_engine::eph::EphSource::GalInav,
            Sys::Beidou => gnss_engine::eph::EphSource::BdsD1D2,
            Sys::Qzss => gnss_engine::eph::EphSource::QzssLnav,
            _ => gnss_engine::eph::EphSource::GpsLnav,
        };
        k.sqrt_a = 5153.7 + g.f64_in(2.0);
        let dt = (g.range_i(-2, 1) * 3600) as f64;
        k.toe = Epoch::from_gps(base.to_gps().0, ((base.to_gps().1 + dt) / 16.0).round() * 16.0);
        k.toc = k.toe;
        k.healthy = g.below(15) != 0;
        k.e = g.f64_in(0.02).abs();
        Ephemeris::Kepler(k)
    }
}

fn sig_for(c: Constellation, ind: u8) -> Option<Signal> {
    igs_signal(c, ind)
}

pub struct World {
    pub base: Epoch,
    pub ephs: Vec<Ephemeris>,
    pub nav: NavStore,
    pub sats: Vec<Sat>,
}

pub fn world(g: &mut Rng, big: bool) -> World {
    let base = Epoch::from_gps(g.range_i(2300, 2450), (g.range_i(4, 160) * 3600) as f64 + g.range_i(0, 3599) as f64);
    let mut sats: Vec<Sat> = Vec::new();
    let n = if big { g.range_i(40, 63) } else { g.range_i(1, 14) };
    for _ in 0..n {
        let sys = if big { Sys::Beidou } else { *g.pick(&[Sys::Gps, Sys::Gps, Sys::Galileo, Sys::Beidou, Sys::Glonass, Sys::Qzss]) };
        let prn = match sys {
            Sys::Qzss => g.range_i(1, 7) as u8,
            Sys::Beidou => g.range_i(6, 63) as u8,
            _ => g.range_i(1, 24) as u8,
        };
        let s = Sat::new(sys, prn);
        if !sats.contains(&s) {
            sats.push(s);
        }
    }
    let mut nav = NavStore::new();
    let mut ephs = Vec::new();
    for s in &sats {
        for _ in 0..g.range_i(if big { 1 } else { 0 }, 2) {
            let e = eph_for(g, *s, base);
            nav.insert(e.clone());
            ephs.push(e);
        }
    }
    World { base, ephs, nav, sats }
}

/// Messages SSR d'un fournisseur (charges utiles IGS ou RTCM), datés de `ep`.
fn provider_msgs(g: &mut Rng, w: &World, ep: Epoch, offs: &[f64; 7], bad: Option<Sat>) -> Vec<Vec<u8>> {
    let mut out = Vec::new();
    let mut by_sys: Vec<(Sys, Vec<Sat>)> = Vec::new();
    for s in &w.sats {
        match by_sys.iter_mut().find(|(k, _)| *k == s.sys) {
            Some((_, v)) => v.push(*s),
            None => by_sys.push((s.sys, vec![*s])),
        }
    }
    let iod_ssr = 1u8;
    for (sys, sats) in &by_sys {
        let hdr = |kind: SsrKind, g: &mut Rng| SsrHeader {
            format: SsrFormat::Igs { version: 1 },
            kind,
            constellation: Some(*sys),
            epoch_s: ep.to_gps().1.floor() as u32,
            epoch_is_tod: false,
            update_interval: *g.pick(&[0u8, 1, 2]),
            multiple_message: false,
            regional_crs: matches!(kind, SsrKind::Orbit | SsrKind::OrbitClock).then_some(false),
            iod_ssr,
            provider_id: 7,
            solution_id: 1,
            dispersive_bias_consistency: (kind == SsrKind::PhaseBias).then_some(false),
            mw_consistency: (kind == SsrKind::PhaseBias).then_some(false),
        };
        let mut items = Vec::new();
        for s in sats {
            let es: Vec<&Ephemeris> = w.ephs.iter().filter(|e| e.sat() == *s).collect();
            if es.is_empty() || g.below(12) == 0 {
                continue;
            }
            let e = match w.nav.select(*s, ep) {
                Some(e) if g.below(10) != 0 => e,
                _ => *g.pick(&es),
            };
            let c = SsrStore::iod_candidates(e);
            let iod = *g.pick(&c) & 0xff;
            let k = if Some(*s) == bad { 30.0 } else { 1.0 };
            items.push((
                OrbitCorr {
                    prn: s.prn,
                    iod,
                    iod_extra: None,
                    radial: g.f64_in(0.05) * k,
                    along: g.f64_in(0.1) * k,
                    cross: g.f64_in(0.1),
                    dot_radial: g.f64_in(1e-4),
                    dot_along: g.f64_in(1e-4),
                    dot_cross: g.f64_in(1e-4),
                },
                ClockCorr { prn: s.prn, c0: (offs[*sys as usize] + g.f64_in(0.05) * k).clamp(-200.0, 200.0), c1: g.f64_in(1e-4), c2: 0.0 },
            ));
        }
        if !items.is_empty() {
            let m = SsrMessage { header: hdr(SsrKind::OrbitClock, g), body: SsrBody::OrbitClock(items) };
            if let Ok(p) = encode_ssr_igs(&m) {
                out.push(p);
            }
        }
        let keep: Vec<Sat> = sats.iter().copied().filter(|_| g.below(5) != 0).collect();
        let cb: Vec<CodeBiasEntry> = keep
            .iter()
            .map(|s| CodeBiasEntry {
                prn: s.prn,
                biases: {
                    let mut inds: Vec<u8> = (0..g.range_i(0, 3)).map(|_| g.below(4) as u8).collect();
                    inds.sort();
                    inds.dedup();
                    inds.into_iter()
                        .filter_map(|ind| {
                            let sig = sig_for(*sys, ind)?;
                            Some(CodeBias { indicator: ind, signal: Some(sig), bias: g.f64_in(3.0) + if g.below(10) == 0 { 5.0 } else { 0.0 } })
                        })
                        .collect()
                },
            })
            .collect();
        if !cb.is_empty() {
            let m = SsrMessage { header: hdr(SsrKind::CodeBias, g), body: SsrBody::CodeBias(cb) };
            if let Ok(p) = encode_ssr_igs(&m) {
                out.push(p);
            }
        }
        let keep: Vec<Sat> = sats.iter().copied().filter(|_| g.below(4) != 0).collect();
        let pb: Vec<PhaseBiasEntry> = keep
            .iter()
            .map(|s| PhaseBiasEntry {
                prn: s.prn,
                yaw_deg: g.f64_in(180.0) + 180.0,
                yaw_rate_deg_s: g.f64_in(0.01),
                biases: {
                    let mut inds: Vec<u8> = (0..g.range_i(0, 3)).map(|_| g.below(4) as u8).collect();
                    inds.sort();
                    inds.dedup();
                    inds.into_iter()
                        .filter_map(|ind| {
                            let sig = sig_for(*sys, ind)?;
                            Some(PhaseBias {
                                indicator: ind,
                                signal: Some(sig),
                                integer_indicator: g.below(3) != 0,
                                wl_integer_indicator: g.below(3) as u8,
                                discontinuity_counter: g.below(16) as u8,
                                bias: g.f64_in(1.0),
                            })
                        })
                        .collect()
                },
            })
            .collect();
        if !pb.is_empty() {
            let m = SsrMessage { header: hdr(SsrKind::PhaseBias, g), body: SsrBody::PhaseBias(pb) };
            if let Ok(p) = encode_ssr_igs(&m) {
                out.push(p);
            }
        }
    }
    out
}

fn sat_in(w: &mut W, s: Sat) {
    w.t(s.sys as u8).t(s.prn);
}

pub fn msgs_out(o: &mut W, msgs: &[SsrMessage]) {
    o.t(msgs.len());
    for m in msgs {
        o.b(m.header.multiple_message).t(m.body.n_satellites());
        match encode_ssr_igs(&m) {
            Ok(p) => o.x(&p),
            Err(e) => o.t("E").x(e.to_string().as_bytes()),
        };
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xC0_3B_1E);
    for _ in 0..3000 {
        let mk = |g: &mut Rng| SatState {
            pos: crate::models::sat_pos(g),
            vel: [g.f64_in(4000.0), g.f64_in(4000.0), g.f64_in(4000.0)],
            clk: g.f64_in(1e-3),
            clk_drift: g.f64_in(1e-11),
            var: 0.0,
            iode: 0,
        };
        let a = mk(&mut g);
        let mut b = mk(&mut g);
        if g.below(10) == 0 {
            b.vel = [0.0; 3];
        }
        let mut i = W::new();
        for s in [&a, &b] {
            v3_in(&mut i, &s.pos);
            v3_in(&mut i, &s.vel);
            i.f(s.clk);
        }
        let mut o = W::new();
        let (d, dc) = corrections_from_state(&b, &a);
        o.fc(d[0]).fc(d[1]).fc(d[2]).fc(dc);
        c.case("cb_corr", &i, &o);
    }
    for k in 0..700 {
        let w = world(&mut g, k % 25 == 24);
        let np = g.range_i(1, 4) as usize;
        let mut opts = SsrOptions::default();
        opts.max_age_orbit_s = 1e6;
        opts.max_age_clock_s = 1e6;
        opts.max_age_bias_s = *g.pick(&[1e6, 30.0]);
        let ep = w.base.add_secs(g.range_i(-20, 0) as f64);
        let mut i = W::new();
        ep_in(&mut i, w.base);
        i.f(opts.max_age_bias_s).t(w.ephs.len());
        for e in &w.ephs {
            eph_in(&mut i, e);
        }
        let mut stores = Vec::new();
        let mut names = Vec::new();
        let mut weights = Vec::new();
        i.t(np);
        for p in 0..np {
            let mut offs = [0.0; 7];
            for o in offs.iter_mut() {
                *o = g.f64_in(3.0);
            }
            let bad = if g.below(4) == 0 { Some(*g.pick(&w.sats)) } else { None };
            let msgs = provider_msgs(&mut g, &w, ep, &offs, bad);
            let mut st = SsrStore::new(opts.clone());
            let name = format!("fournisseur {p} é");
            let weight = *g.pick(&[1.0, 1.0, 0.5, 2.0, 0.0, -1.0]);
            str_in(&mut i, &name);
            i.f(weight).t(msgs.len());
            for m in &msgs {
                i.x(m);
                if let Some(d) = decode_ssr(m) {
                    st.ingest(&d, w.base);
                }
            }
            stores.push(st);
            names.push(name);
            weights.push(weight);
        }
        let mut cfg = CombineConfig::default();
        cfg.min_providers = g.range_i(0, 3) as usize;
        cfg.max_clock_dev_m = *g.pick(&[0.3, 0.05, 1.0]);
        cfg.max_orbit_dev_m = *g.pick(&[0.5, 0.1, 2.0]);
        cfg.phase_bias_from = match g.below(3) {
            0 => None,
            1 => Some(0),
            _ => Some(g.below(5) as usize),
        };
        cfg.update_interval_s = *g.pick(&[5.0, 10.0, 1.0, 2.0]);
        cfg.provider_id = g.below(4000) as u16;
        cfg.solution_id = g.below(16) as u8;
        let max_dev = *g.pick(&[1.0, 0.5, 10.0]);
        let iod_ssr = g.below(16) as u8;
        let t = w.base.add_secs(*g.pick(&[0.0, 1.5, 3.0, 40.0]));
        i.f(cfg.max_clock_dev_m).f(cfg.max_orbit_dev_m).t(cfg.min_providers).ou(cfg.phase_bias_from.map(|v| v as u64));
        i.f(cfg.update_interval_s).t(cfg.provider_id).t(cfg.solution_id).f(max_dev).t(iod_ssr);
        ep_in(&mut i, t);
        let inputs: Vec<ProviderInput> = (0..np)
            .map(|p| ProviderInput { name: names[p].clone(), store: &stores[p], weight: weights[p] })
            .collect();
        let res = combine(t, &w.nav, &inputs, &cfg);
        let mut o = W::new();
        o.t(res.sats.len());
        for s in &res.sats {
            sat_in(&mut o, s.sat);
            for v in s.pos.iter() {
                o.fc(*v);
            }
            o.fc(s.clk);
            for v in s.pos2.iter() {
                o.fc(*v);
            }
            o.fc(s.clk2).t(s.n_providers).fc(s.spread_orbit).fc(s.spread_clock).t(s.iode);
        }
        for p in &res.providers {
            o.x(p.name.as_bytes()).t(p.n_sats).t(p.n_used).t(p.n_rejected).t(p.n_compared).t(p.clock_offset_m.len());
            for (s, v) in &p.clock_offset_m {
                o.t(*s as u8).fc(*v);
            }
            for v in p.rms {
                o.fc(v);
            }
        }
        let (code, phase) = combine_biases(t, &inputs, &cfg, max_dev);
        let mut cv: Vec<(&(Sat, Signal), &f64)> = code.iter().collect();
        cv.sort_by_key(|(k, _)| **k);
        o.t(cv.len());
        for ((s, sig), b) in &cv {
            sat_in(&mut o, *s);
            o.t(sig.band).t(sig.attr as u32).fc(**b);
        }
        o.t(phase.len());
        for (s, e) in &phase {
            sat_in(&mut o, *s);
            o.f(e.yaw_deg).f(e.yaw_rate_deg_s).t(e.biases.len());
            for b in &e.biases {
                o.f(b.bias).b(b.integer_indicator);
            }
        }
        let msgs = to_messages(&res, &w.nav, &code, &phase, &cfg, iod_ssr);
        msgs_out(&mut o, &msgs);
        let store = res.to_store(&w.nav, &cfg);
        for s in &res.sats {
            match store.precise_state(&w.nav, s.sat, t.add_secs(1.0)) {
                Some(st) => state_out(&mut o, &st),
                None => {
                    o.none();
                }
            }
        }
        c.case("cb_combine", &i, &o);
    }
    stream(c, &mut g);
}

// ---------------------------------------------------------------------------------------------
// stream

fn stream<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    use gnss_engine::obs::{encode_msm7, EpochObs, ObsSignal, SatObs};
    for k in 0..800 {
        let w = world(g, false);
        let replay = k % 2 == 1;
        let keep = g.below(2) == 0;
        let mut bytes: Vec<u8> = Vec::new();
        // Éphémérides.
        for e in &w.ephs {
            let p = match e {
                Ephemeris::Kepler(kk) => gnss_engine::eph::to_rtcm(kk),
                Ephemeris::Glonass(gg) => gnss_engine::eph::to_rtcm_glonass(gg),
            };
            if let Some(p) = p {
                bytes.extend(gnss_codec::frame::encode_frame(&p));
            }
        }
        // SSR.
        for m in provider_msgs(g, &w, w.base, &[0.0; 7], None) {
            bytes.extend(gnss_codec::frame::encode_frame(&m));
        }
        // Observations : quelques époques MSM7 de station 1 (et parfois 2).
        let n_ep = g.range_i(0, 4);
        for e in 0..n_ep {
            let t = w.base.add_secs(e as f64);
            let keep: Vec<Sat> = w.sats.iter().copied().filter(|s| s.sys != Sys::Glonass || g.below(2) == 0).collect();
            let sats: Vec<SatObs> = keep
                .iter()
                .map(|s| SatObs {
                    sat: *s,
                    glo_channel: None,
                    signals: vec![ObsSignal {
                        sig: Signal::new(1, 'C'),
                        code: Some(2.2e7 + g.f64_in(1e6)),
                        phase: Some(1.1e8 + g.f64_in(1e6)),
                        doppler: Some(g.f64_in(3000.0)),
                        cnr: Some(40.0),
                        lock_ms: Some(1000 * e as u64),
                        slip: false,
                        half_cycle: false,
                    }],
                })
                .collect();
            let ep = EpochObs { t, station_id: if g.below(8) == 0 { 2 } else { 1 }, sats };
            for p in encode_msm7(&ep, ep.station_id) {
                bytes.extend(gnss_codec::frame::encode_frame(&p));
            }
        }
        // Bruit, trames d'autres types, MSM corrompu.
        if g.below(3) == 0 {
            bytes.extend(gnss_codec::frame::encode_frame(&[0x3e, 0xd0, 0, 0, 0, 0]));
            bytes.extend(gnss_codec::frame::encode_frame(&[0x43, 0x50, 1, 2, 3]));
            let nb = g.below(40) as usize;
            bytes.extend(g.bytes(nb));
        }
        let cuts = g.range_i(1, 6) as usize;
        let mut i = W::new();
        i.b(replay).b(keep);
        let mut o = W::new();
        let mut feeder = if replay { Feeder::replay() } else { Feeder::new() };
        feeder.keep_fresh = keep;
        i.t(cuts);
        let mut pos = 0;
        for q in 0..cuts {
            let end = if q + 1 == cuts { bytes.len() } else { (pos + g.below((bytes.len() - pos) as u64 + 1) as usize).min(bytes.len()) };
            let chunk = &bytes[pos..end];
            pos = end;
            let now = w.base.add_secs(g.f64_in(10.0));
            i.x(chunk);
            ep_in(&mut i, now);
            let eps = feeder.push(chunk, now);
            o.t(eps.len());
            for e in &eps {
                crate::obs::epoch_out(&mut o, e);
            }
            let s = feeder.stats;
            o.t(s.frames).t(s.ephemerides).t(s.ssr).t(s.msm).t(s.msm_rejected).t(s.epochs).t(s.unknown).t(s.mixed_station_ids);
            let fresh = feeder.take_new_ephemerides();
            o.t(fresh.len());
            if g.below(4) == 0 {
                feeder.reset_framing();
                i.t(1);
            } else {
                i.t(0);
            }
        }
        match feeder.flush() {
            Some(e) => crate::obs::epoch_out(&mut o, &e),
            None => {
                o.none();
            }
        };
        o.x(feeder.summary().as_bytes()).t(feeder.nav.len()).t(feeder.ssr.messages);
        c.case("st_feed", &i, &o);
    }
}
