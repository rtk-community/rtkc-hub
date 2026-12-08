//! gnss_engine::ssr (magasin de corrections, état précis) et gnss_engine::provider.
//! Les messages sont encodés par gnss-codec puis relus (decode_ssr) des deux côtés.

use crate::eph::{ep_in, eph_in, rand_glo, rand_kepler, SYS};
use crate::tok::{Corpus, Rng, W};
use gnss_codec::msm::Constellation;
use gnss_codec::ssr::*;
use gnss_engine::eph::{Ephemeris, NavStore, SatState};
use gnss_engine::provider::{BiasSource, BroadcastProvider, SatProvider, SsrProvider};
use gnss_engine::sat::{Sat, Signal, Sys};
use gnss_engine::ssr::{SsrOptions, SsrStore};
use gnss_engine::time::Epoch;
use std::io::Write;

fn sys_idx(s: Sys) -> usize {
    SYS.iter().position(|x| *x == s).unwrap()
}

fn state_out(o: &mut W, s: &SatState) {
    for v in s.pos.iter().chain(s.vel.iter()) {
        o.fc(*v);
    }
    o.fc(s.clk).fc(s.clk_drift).fc(s.var).t(s.iode);
}

fn ost(o: &mut W, s: Option<SatState>) {
    match s {
        Some(s) => state_out(o, &s),
        None => {
            o.none();
        }
    }
}

fn ofc(o: &mut W, v: Option<f64>) {
    match v {
        Some(v) => o.fc(v),
        None => o.none(),
    };
}

fn eph_for(g: &mut Rng, sat: Sat, base: Epoch) -> Ephemeris {
    if sat.sys == Sys::Glonass {
        let mut e = rand_glo(g);
        e.sat = sat;
        e.toe = base.add_secs((g.range_i(-4, 2) * 900) as f64);
        e.healthy = g.below(10) != 0;
        Ephemeris::Glonass(e)
    } else {
        let mut k = rand_kepler(g);
        while k.sat.sys != sat.sys {
            k = rand_kepler(g);
        }
        k.sat = sat;
        let dt = (g.range_i(-3, 2) * 3600) as f64;
        k.toe = Epoch::from_gps(base.to_gps().0, ((base.to_gps().1 + dt) / 16.0).round() * 16.0);
        k.toc = k.toe;
        k.healthy = g.below(10) != 0;
        Ephemeris::Kepler(k)
    }
}

fn iod_for(g: &mut Rng, e: &Ephemeris) -> u32 {
    let c = SsrStore::iod_candidates(e);
    if g.below(8) == 0 {
        g.below(256) as u32
    } else {
        *g.pick(&c)
    }
}

fn mk_header(g: &mut Rng, igs: bool, c: Option<Constellation>, kind: SsrKind, epoch: Epoch, store_bdt: bool) -> SsrHeader {
    let glo_tod = !igs && c == Some(Constellation::Glonass);
    let epoch_s = if glo_tod {
        epoch.to_glonass_tod().floor() as u32
    } else {
        let mut tow = epoch.to_gps().1;
        if !igs && c == Some(Constellation::Beidou) && store_bdt {
            tow = (tow - 14.0).rem_euclid(604_800.0);
        }
        tow.floor() as u32
    };
    SsrHeader {
        format: if igs { SsrFormat::Igs { version: 1 } } else { SsrFormat::Rtcm },
        kind,
        constellation: c,
        epoch_s,
        epoch_is_tod: glo_tod,
        update_interval: *g.pick(&[0u8, 1, 2, 3, 5, 9]),
        multiple_message: false,
        regional_crs: if igs { Some(false) } else { None },
        iod_ssr: g.below(3) as u8,
        provider_id: *g.pick(&[1u16, 1, 1, 2]),
        solution_id: g.below(2) as u8,
        dispersive_bias_consistency: if igs { Some(false) } else { None },
        mw_consistency: if igs { Some(false) } else { None },
    }
}

fn sig_for(c: Constellation, ind: u8) -> Option<Signal> {
    rtcm_signal(c, ind)
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x55E0_0000);
    for k in 0..1500 {
        let mut opts = SsrOptions::default();
        if g.below(3) == 0 {
            opts.half_interval = g.below(2) == 0;
            opts.bds_epoch_is_bdt = g.below(2) == 0;
            opts.max_age_orbit_s = *g.pick(&[30.0, 120.0, 600.0]);
            opts.max_age_clock_s = *g.pick(&[10.0, 60.0, 300.0]);
            opts.max_age_hr_clock_s = *g.pick(&[2.0, 10.0]);
            opts.max_age_bias_s = *g.pick(&[60.0, 1800.0]);
            opts.glonass_relativity = g.below(2) == 0;
        }
        let base = Epoch::from_gps(g.range_i(2300, 2450), (g.range_i(0, 604_000)) as f64);
        let nsat = g.range_i(1, if k % 5 == 0 { 12 } else { 5 });
        let sats: Vec<Sat> = (0..nsat)
            .map(|_| {
                let sys = *g.pick(&[Sys::Gps, Sys::Gps, Sys::Galileo, Sys::Beidou, Sys::Glonass, Sys::Qzss]);
                let prn = match sys {
                    Sys::Qzss => g.range_i(1, 7) as u8,
                    Sys::Beidou => *g.pick(&[3u8, 8, 19, 23, 60]),
                    _ => g.range_i(1, 24) as u8,
                };
                Sat::new(sys, prn)
            })
            .collect();
        let mut nav = NavStore::new();
        let mut ephs = Vec::new();
        for s in &sats {
            for _ in 0..g.range_i(0, 3) {
                let e = eph_for(&mut g, *s, base);
                nav.insert(e.clone());
                ephs.push(e);
            }
        }
        let (mut i, mut o) = (W::new(), W::new());
        i.b(opts.half_interval).b(opts.bds_epoch_is_bdt).f(opts.max_age_orbit_s).f(opts.max_age_clock_s);
        i.f(opts.max_age_hr_clock_s).f(opts.max_age_bias_s).b(opts.glonass_relativity);
        i.t(ephs.len());
        for e in &ephs {
            eph_in(&mut i, e);
        }
        let mut store = SsrStore::new(opts.clone());
        let nmsg = g.range_i(1, 25);
        i.t(nmsg);
        let mut recv = base.add_secs(g.f64_in(1800.0));
        let mut last: Option<(Vec<u8>, Epoch)> = None;
        for _ in 0..nmsg {
            recv = recv.add_secs(*g.pick(&[1.0, 2.0, 5.0, 0.0, 30.0]));
            // Charge à ingérer : nouvelle, rejouée, ou rejouée modifiée.
            let payload = match (&last, g.below(8)) {
                (Some((p, _)), 0) => p.clone(),
                _ => {
                    let igs = g.below(3) == 0;
                    let s0 = *g.pick(&sats);
                    let cons = Some(s0.sys);
                    let delay = match g.below(12) {
                        0 => 400.0,
                        1 => -500.0,
                        2 => 100.0,
                        _ => g.f64_in(5.0).abs(),
                    };
                    let ep = recv.add_secs(-delay);
                    let kind = *g.pick(&[
                        SsrKind::Orbit,
                        SsrKind::Clock,
                        SsrKind::OrbitClock,
                        SsrKind::OrbitClock,
                        SsrKind::CodeBias,
                        SsrKind::PhaseBias,
                        SsrKind::Ura,
                        SsrKind::HighRateClock,
                        SsrKind::Vtec,
                    ]);
                    let mut hdr = mk_header(&mut g, igs, cons, kind, ep, opts.bds_epoch_is_bdt);
                    let same: Vec<Sat> = sats.iter().copied().filter(|s| s.sys == s0.sys).collect();
                    let iodof = |g: &mut Rng, s: Sat| -> u32 {
                        let es: Vec<&Ephemeris> = ephs.iter().filter(|e| e.sat() == s).collect();
                        if es.is_empty() {
                            g.below(256) as u32
                        } else {
                            let e = *g.pick(&es);
                            iod_for(g, e)
                        }
                    };
                    let orb = |g: &mut Rng, s: Sat| OrbitCorr {
                        prn: s.prn,
                        iod: iodof(g, s),
                        iod_extra: None,
                        radial: g.f64_in(0.4),
                        along: g.f64_in(1.0),
                        cross: g.f64_in(1.0),
                        dot_radial: g.f64_in(1e-3),
                        dot_along: g.f64_in(2e-3),
                        dot_cross: g.f64_in(2e-3),
                    };
                    let clk = |g: &mut Rng, s: Sat| ClockCorr { prn: s.prn, c0: g.f64_in(1.0), c1: g.f64_in(1e-3), c2: g.f64_in(1e-6) };
                    let body = match kind {
                        SsrKind::Orbit => SsrBody::Orbit(same.iter().map(|s| orb(&mut g, *s)).collect()),
                        SsrKind::Clock => SsrBody::Clock(same.iter().map(|s| clk(&mut g, *s)).collect()),
                        SsrKind::OrbitClock => SsrBody::OrbitClock(
                            same.iter()
                                .map(|s| {
                                    let o = orb(&mut g, *s);
                                    (o, clk(&mut g, *s))
                                })
                                .collect(),
                        ),
                        SsrKind::CodeBias => SsrBody::CodeBias(
                            same.iter()
                                .map(|s| CodeBiasEntry {
                                    prn: s.prn,
                                    biases: (0..g.range_i(0, 4))
                                        .map(|_| {
                                            let ind = g.below(8) as u8;
                                            CodeBias { indicator: ind, signal: sig_for(s.sys, ind), bias: g.f64_in(5.0) }
                                        })
                                        .collect(),
                                })
                                .collect(),
                        ),
                        SsrKind::PhaseBias => SsrBody::PhaseBias(
                            same.iter()
                                .map(|s| PhaseBiasEntry {
                                    prn: s.prn,
                                    yaw_deg: g.f64_in(180.0) + 180.0,
                                    yaw_rate_deg_s: 0.0,
                                    biases: (0..g.range_i(0, 4))
                                        .map(|_| {
                                            let ind = g.below(8) as u8;
                                            PhaseBias {
                                                indicator: ind,
                                                signal: sig_for(s.sys, ind),
                                                integer_indicator: g.below(2) == 0,
                                                wl_integer_indicator: g.below(3) as u8,
                                                discontinuity_counter: g.below(16) as u8,
                                                bias: g.f64_in(1.0),
                                            }
                                        })
                                        .collect(),
                                })
                                .collect(),
                        ),
                        SsrKind::Ura => SsrBody::Ura(
                            same.iter()
                                .map(|s| {
                                    let raw = g.below(64) as u8;
                                    UraEntry { prn: s.prn, ura_raw: raw, ura_m: ssr_ura_m(raw) }
                                })
                                .collect(),
                        ),
                        SsrKind::HighRateClock => SsrBody::HighRateClock(
                            same.iter().map(|s| HighRateClock { prn: s.prn, dclk: g.f64_in(0.2) }).collect(),
                        ),
                        SsrKind::Vtec => {
                            hdr.format = SsrFormat::Igs { version: 1 };
                            hdr.constellation = None;
                            SsrBody::Vtec(Vtec {
                                quality_tecu: 1.5,
                                layers: vec![VtecLayer {
                                    height_km: 450.0,
                                    degree: 1,
                                    order: 1,
                                    cos: vec![vec![g.f64_in(5.0), g.f64_in(5.0)], vec![g.f64_in(5.0), g.f64_in(5.0)]],
                                    sin: vec![vec![0.0, g.f64_in(5.0)], vec![0.0, g.f64_in(5.0)]],
                                }],
                            })
                        }
                    };
                    let m = SsrMessage { header: hdr, body };
                    let r = match m.header.format {
                        SsrFormat::Igs { .. } => encode_ssr_igs(&m),
                        SsrFormat::Rtcm => encode_ssr_rtcm(&m),
                    };
                    r.unwrap_or_default()
                }
            };
            let recv_used = match (&last, g.below(10)) {
                (Some((_, t)), 0) => t.add_secs(-1.0),
                _ => recv,
            };
            i.x(&payload);
            ep_in(&mut i, recv_used);
            match decode_ssr(&payload) {
                Some(m) => {
                    o.t(store.ingest(&m, recv_used));
                }
                None => {
                    o.none();
                }
            }
            last = Some((payload, recv_used));
            o.t(store.messages).t(store.stale_rejected).t(store.future_rejected).t(store.older_ignored);
            o.t(store.contradictions).ou(store.provider_id.map(|v| v as u64)).ou(store.solution_id.map(|v| v as u64));
            // Requêtes.
            let nq = g.range_i(1, 4);
            i.t(nq);
            for _ in 0..nq {
                let s = if g.below(10) == 0 { Sat::new(Sys::Gps, 31) } else { *g.pick(&sats) };
                let ind = g.below(8) as u8;
                let sig = sig_for(s.sys, ind).unwrap_or(Signal::new(1, 'C'));
                let t = recv_used.add_secs(*g.pick(&[0.0, 0.5, 1.0, 30.0, -10.0, 200.0, 4000.0]));
                let bias = g.below(3);
                let fb = g.below(2) == 0;
                i.t(sys_idx(s.sys)).t(s.prn).t(sig.band).t(sig.attr as u32);
                ep_in(&mut i, t);
                i.t(bias).b(fb);
                ofc(&mut o, store.code_bias(s, sig, t));
                match store.phase_bias(s, sig, t) {
                    Some(b) => o.fc(b.bias).b(b.integer_indicator).t(b.indicator).t(b.discontinuity_counter),
                    None => o.none(),
                };
                ost(&mut o, store.precise_state(&nav, s, t));
                ofc(&mut o, store.orbit_age(s, t));
                let bp = BroadcastProvider {
                    nav: &nav,
                    bias: [BiasSource::Products, BiasSource::Broadcast, BiasSource::None][bias as usize],
                };
                let sp = SsrProvider { nav: &nav, ssr: &store, fallback_broadcast: fb };
                for p in [&bp as &dyn SatProvider, &sp as &dyn SatProvider] {
                    ost(&mut o, p.sat_state(s, t));
                    ofc(&mut o, p.code_bias(s, sig, t));
                    match p.phase_bias(s, sig, t) {
                        Some((b, int)) => o.fc(b).b(int),
                        None => o.none(),
                    };
                    match p.glo_channel(s) {
                        Some(ch) => o.t(ch),
                        None => o.none(),
                    };
                    o.b(p.sat_pco_delta(s, 1, t).is_some()).x(p.name().as_bytes());
                }
                let mut cand: Vec<u32> = Vec::new();
                if let Some(e) = nav.all(s).next() {
                    cand = SsrStore::iod_candidates(e);
                }
                o.t(cand.len());
                for v in cand {
                    o.t(v);
                }
            }
        }
        match &store.vtec {
            Some(v) => o.f(v.value.quality_tecu).t(v.value.layers.len()).t(v.epoch.sec).f(v.t0.frac),
            None => o.none(),
        };
        c.case("ssr_stream", &i, &o);
    }
}
