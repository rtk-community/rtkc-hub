//! gnss_engine::eph (partie calcul) : orbites, horloges, variances, semaines, NavStore.

use crate::tok::{Corpus, Rng, W};
use gnss_engine::eph::*;
use gnss_engine::sat::{Sat, Sys};
use gnss_engine::time::Epoch;
use std::io::Write;

pub const SYS: [Sys; 7] = [Sys::Gps, Sys::Glonass, Sys::Galileo, Sys::Sbas, Sys::Qzss, Sys::Beidou, Sys::Navic];
const SRC: [EphSource; 6] =
    [EphSource::GpsLnav, EphSource::GalInav, EphSource::GalFnav, EphSource::BdsD1D2, EphSource::QzssLnav, EphSource::Glonass];

pub fn sys_idx(s: Sys) -> usize {
    SYS.iter().position(|x| *x == s).unwrap()
}
fn src_idx(s: EphSource) -> usize {
    SRC.iter().position(|x| *x == s).unwrap()
}

pub fn ep_in(w: &mut W, e: Epoch) {
    w.t(e.sec).f(e.frac);
}

pub fn kep_in(w: &mut W, k: &KeplerEph) {
    w.t(sys_idx(k.sat.sys)).t(k.sat.prn).t(src_idx(k.source)).t(k.iode).t(k.iodc);
    ep_in(w, k.toe);
    ep_in(w, k.toc);
    for v in [
        k.sqrt_a, k.e, k.i0, k.omega0, k.omega, k.m0, k.delta_n, k.omega_dot, k.idot, k.cuc, k.cus, k.crc, k.crs, k.cic,
        k.cis, k.af0, k.af1, k.af2, k.tgd[0], k.tgd[1],
    ] {
        w.f(v);
    }
    w.t(k.ura_index).t(k.health).b(k.healthy);
}

pub fn glo_in(w: &mut W, g: &GloEph) {
    w.t(sys_idx(g.sat.sys)).t(g.sat.prn).t(g.channel).t(g.iode);
    ep_in(w, g.toe);
    for v in g.pos.iter().chain(g.vel.iter()).chain(g.acc.iter()) {
        w.f(*v);
    }
    w.f(g.taun).f(g.gamn).f(g.dtaun).t(g.age_days).b(g.healthy);
}

pub fn eph_in(w: &mut W, e: &Ephemeris) {
    match e {
        Ephemeris::Kepler(k) => {
            w.t(0);
            kep_in(w, k);
        }
        Ephemeris::Glonass(g) => {
            w.t(1);
            glo_in(w, g);
        }
    }
}

fn state_out(o: &mut W, s: &SatState) {
    for v in s.pos.iter().chain(s.vel.iter()) {
        o.fc(*v);
    }
    o.fc(s.clk).fc(s.clk_drift).fc(s.var).t(s.iode);
}

pub fn rand_kepler(g: &mut Rng) -> KeplerEph {
    let (sys, src, prn) = match g.below(6) {
        0 => (Sys::Gps, EphSource::GpsLnav, g.range_i(1, 32) as u8),
        1 => (Sys::Galileo, *g.pick(&[EphSource::GalInav, EphSource::GalFnav]), g.range_i(1, 36) as u8),
        2 => (Sys::Beidou, EphSource::BdsD1D2, *g.pick(&[1u8, 3, 5, 6, 10, 19, 30, 59, 60, 61, 62, 63, 64])),
        3 => (Sys::Qzss, EphSource::QzssLnav, g.range_i(1, 10) as u8),
        4 => (Sys::Beidou, EphSource::BdsD1D2, g.range_i(1, 63) as u8),
        _ => (Sys::Gps, EphSource::GpsLnav, g.range_i(1, 32) as u8),
    };
    let sqrt_a = match (sys, prn) {
        (Sys::Galileo, _) => 5440.6,
        (Sys::Beidou, p) if p <= 10 || p >= 59 => 6493.4,
        (Sys::Beidou, _) => 5282.6,
        (Sys::Qzss, _) => 6493.0,
        _ => 5153.7,
    } + g.f64_in(2.0);
    let week = g.range_i(2300, 2500);
    let sow = (g.range_i(0, 37800) * 16) as f64;
    let toe = Epoch::from_gps(week, sow);
    let toc = if g.below(5) == 0 { toe.add_secs(16.0) } else { toe };
    let pi = std::f64::consts::PI;
    KeplerEph {
        sat: Sat::new(sys, prn),
        source: src,
        iode: g.range_i(0, 255) as u32,
        iodc: g.range_i(0, 1023) as u32,
        toe,
        toc,
        sqrt_a,
        e: if g.below(30) == 0 { *g.pick(&[0.85, 0.95, 0.0, 0.79999]) } else { g.f64_in(0.02).abs() },
        i0: 0.96 + g.f64_in(0.05),
        omega0: g.f64_in(pi),
        omega: g.f64_in(pi),
        m0: g.f64_in(pi),
        delta_n: 4.5e-9 + g.f64_in(1e-9),
        omega_dot: -8e-9 + g.f64_in(1e-9),
        idot: g.f64_in(1e-10),
        cuc: g.f64_in(1e-5),
        cus: g.f64_in(1e-5),
        crc: g.f64_in(300.0),
        crs: g.f64_in(100.0),
        cic: g.f64_in(1e-7),
        cis: g.f64_in(1e-7),
        af0: g.f64_in(1e-3),
        af1: g.f64_in(1e-11),
        af2: if g.below(3) == 0 { g.f64_in(1e-18) } else { 0.0 },
        tgd: [g.f64_in(1e-8), g.f64_in(1e-8)],
        ura_index: g.below(140) as u8,
        health: if g.below(8) == 0 { g.range_i(1, 63) as u32 } else { 0 },
        healthy: g.below(8) != 0,
    }
}

pub fn rand_glo(g: &mut Rng) -> GloEph {
    let week = g.range_i(2300, 2500);
    let toe = Epoch::from_gps(week, (g.range_i(0, 672) * 900) as f64);
    let r = 25_510_000.0;
    let th = g.f64_in(3.14);
    let ph = g.f64_in(1.1);
    GloEph {
        sat: Sat::new(Sys::Glonass, g.range_i(1, 24) as u8),
        channel: g.range_i(-7, 6) as i8,
        iode: g.range_i(0, 127) as u32,
        toe,
        pos: [r * ph.cos() * th.cos(), r * ph.cos() * th.sin(), r * ph.sin()],
        vel: [g.f64_in(3000.0), g.f64_in(3000.0), g.f64_in(3000.0)],
        acc: [g.f64_in(3e-6), g.f64_in(3e-6), g.f64_in(3e-6)],
        taun: g.f64_in(1e-4),
        gamn: g.f64_in(1e-11),
        dtaun: g.f64_in(1e-8),
        age_days: g.range_i(0, 31) as u32,
        healthy: g.below(8) != 0,
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xE9E3_0000);
    for idx in 0..=255u8 {
        let (mut i, mut o) = (W::new(), W::new());
        i.t(idx);
        o.f(ura_variance(idx)).f(sisa_variance(idx));
        c.case("eph_variance", &i, &o);
    }
    for _ in 0..20000 {
        let m = if g.below(5) == 0 { g.f64_any() } else { g.f64_in(10.0) };
        let e = match g.below(5) {
            0 => g.f64_any(),
            1 => *g.pick(&[0.8, 0.79999999, 0.0, 0.99, 1.0, 1.5]),
            _ => g.f64_in(1.0).abs(),
        };
        let (mut i, mut o) = (W::new(), W::new());
        i.f(m).f(e);
        o.fc(kepler_e(m, e));
        c.case("eph_kepler_e", &i, &o);
    }
    for _ in 0..6000 {
        let k = rand_kepler(&mut g);
        let (mut i, mut o) = (W::new(), W::new());
        kep_in(&mut i, &k);
        let nt = 4;
        i.t(nt);
        for _ in 0..nt {
            let t = match g.below(6) {
                0 => Epoch::new(g.next() as i64 >> 14, g.f64_in(1.0).abs()),
                1 => k.toe.add_secs(g.f64_in(400_000.0)),
                _ => k.toe.add_secs(g.f64_in(14_400.0)),
            };
            ep_in(&mut i, t);
            let (p, ek) = k.position(t);
            for v in p {
                o.fc(v);
            }
            o.fc(ek).fc(k.clock(t));
            state_out(&mut o, &k.state(t));
            let e = Ephemeris::Kepler(k.clone());
            o.fc(e.clock(t)).fc(e.max_age());
            state_out(&mut o, &e.state(t));
        }
        c.case("eph_kepler", &i, &o);
    }
    for n in 0..1500 {
        let gl = rand_glo(&mut g);
        let (mut i, mut o) = (W::new(), W::new());
        glo_in(&mut i, &gl);
        let dt = match n % 6 {
            0 => 0.0,
            1 => 1e-10,
            2 => g.f64_in(60.0),
            3 => *g.pick(&[60.0, -60.0, 120.0, 59.999999999, 60.000000001, -1800.0, 1800.0]),
            _ => g.f64_in(3600.0),
        };
        let t = gl.toe.add_secs(dt);
        ep_in(&mut i, t);
        for v in gl.integrate(t) {
            o.fc(v);
        }
        o.fc(gl.clock(t));
        state_out(&mut o, &gl.state(t));
        let e = Ephemeris::Glonass(gl.clone());
        o.fc(e.max_age()).fc(e.clock(t));
        c.case("eph_glonass", &i, &o);
    }
    for _ in 0..5000 {
        let raw = if g.below(4) == 0 { g.next() as i64 >> g.range_i(1, 62) } else { g.range_i(-10, 5000) };
        let bits = *g.pick(&[10u32, 8, 13, 1, 0, 30, 31, 40, 62]);
        let near = Epoch::new(g.range_i(-1_000_000_000, 3_000_000_000), 0.5);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(raw).t(bits);
        ep_in(&mut i, near);
        o.t(resolve_week(raw, bits, near));
        c.case("eph_resolve_week", &i, &o);
    }
    navstore(c, &mut g);
}

fn eph_brief(o: &mut W, e: Option<&Ephemeris>) {
    match e {
        None => {
            o.none();
        }
        Some(e) => {
            let s = e.sat();
            o.t(sys_idx(s.sys)).t(s.prn).t(src_idx(e.source())).t(e.toe().sec).f(e.toe().frac).t(e.iode()).b(e.healthy());
            if let Ephemeris::Kepler(k) = e {
                o.f(k.m0).f(k.af0);
            } else if let Ephemeris::Glonass(gl) = e {
                o.f(gl.pos[0]).t(gl.channel);
            }
        }
    }
}

fn navstore<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    for prog in 0..800 {
        let mut stores = [NavStore::new(), NavStore::unbounded(), NavStore::default()];
        let mut pool: Vec<Ephemeris> = Vec::new();
        let base = rand_kepler(g);
        let (mut i, mut o) = (W::new(), W::new());
        let nops = g.range_i(5, 120);
        i.t(nops);
        for _ in 0..nops {
            let op = g.below(10);
            let si = g.below(3) as usize;
            i.t(op).t(si);
            match op {
                0..=4 => {
                    // insertion : nouvelle, rejouée, ou variante d'une existante
                    let e = if !pool.is_empty() && g.below(3) == 0 {
                        let mut e = g.pick(&pool).clone();
                        if g.below(2) == 0 {
                            if let Ephemeris::Kepler(k) = &mut e {
                                k.m0 += 1e-3;
                            }
                        }
                        e
                    } else if g.below(4) == 0 {
                        let mut gl = rand_glo(g);
                        gl.sat = Sat::new(Sys::Glonass, (prog % 3 + 1) as u8);
                        Ephemeris::Glonass(gl)
                    } else {
                        let mut k = rand_kepler(g);
                        if g.below(2) == 0 {
                            k.sat = base.sat;
                            k.source = base.source;
                            let dt = (g.range_i(-60, 60) * 600) as f64;
                            k.toe = base.toe.add_secs(dt);
                            k.toc = k.toe;
                            k.iode = g.range_i(0, 3) as u32;
                        }
                        if g.below(40) == 0 {
                            k.toe = Epoch { sec: k.toe.sec, frac: f64::NAN };
                        }
                        if g.below(40) == 0 {
                            k.af1 = f64::NAN;
                        }
                        Ephemeris::Kepler(k)
                    };
                    pool.push(e.clone());
                    eph_in(&mut i, &e);
                    o.b(stores[si].insert(e));
                }
                5 => {
                    let sj = g.below(3) as usize;
                    i.t(sj);
                    let other = stores[sj].clone();
                    stores[si].merge(&other);
                    o.t(stores[si].len());
                }
                _ => {
                    let sat = if g.below(3) == 0 || pool.is_empty() {
                        Sat::new(*g.pick(&SYS), g.range_i(1, 64) as u8)
                    } else {
                        g.pick(&pool).sat()
                    };
                    let t = if pool.is_empty() || g.below(4) == 0 {
                        base.toe.add_secs(g.f64_in(30_000.0))
                    } else {
                        g.pick(&pool).toe().add_secs(g.f64_in(9000.0))
                    };
                    let iode = g.range_i(0, 3) as u32;
                    i.t(sys_idx(sat.sys)).t(sat.prn).t(t.sec).f(t.frac).t(iode);
                    let s = &stores[si];
                    eph_brief(&mut o, s.select(sat, t));
                    eph_brief(&mut o, s.select_iode(sat, iode, t));
                    match s.glo_channel(sat) {
                        Some(ch) => o.t(ch),
                        None => o.none(),
                    };
                    let all: Vec<&Ephemeris> = s.all(sat).collect();
                    o.t(all.len());
                    for e in all {
                        eph_brief(&mut o, Some(e));
                    }
                    o.t(s.len()).b(s.is_empty());
                    let sats = s.sats();
                    o.t(sats.len());
                    for x in sats {
                        o.t(sys_idx(x.sys)).t(x.prn);
                    }
                }
            }
        }
        c.case("eph_navstore", &i, &o);
    }
}
