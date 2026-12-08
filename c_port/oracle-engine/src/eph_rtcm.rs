//! gnss_engine::eph, partie RTCM : from_rtcm (messages 1019, 1020, 1042, 1044, 1045, 1046 lus
//! par rtcm-rs 0.11), to_rtcm, to_rtcm_glonass, et near_week (par from_rtcm).

use crate::eph::{ep_in, eph_in, glo_in, kep_in, rand_glo, rand_kepler, SYS};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::eph::*;
use gnss_engine::sat::{Sat, Sys};
use gnss_engine::time::Epoch;
use rtcm_rs::MessageFrame;
use std::io::Write;

/// from_rtcm sur une charge utile (tramée puis relue par rtcm-rs, comme le ferait un flux).
fn decode(payload: &[u8], now: Epoch) -> Option<Ephemeris> {
    let frame = gnss_codec::frame::encode_frame(payload);
    let mf = MessageFrame::new(&frame).ok()?;
    from_rtcm(&mf.get_message(), now)
}

fn out_eph(o: &mut W, e: Option<Ephemeris>) {
    match e {
        Some(e) => eph_in(o, &e),
        None => {
            o.none();
        }
    }
}

fn rand_now(g: &mut Rng, near: Epoch) -> Epoch {
    match g.below(8) {
        0 => Epoch::new(g.range_i(-2_000_000_000, 4_000_000_000), g.f64_in(1.0).abs()),
        1 => near.add_secs(*g.pick(&[302_399.0, 302_400.0, 302_401.0, -302_399.0, -302_400.0, -302_401.0, 0.0])),
        2 => near.add_secs(g.f64_in(2_000_000.0)),
        3 => Epoch::new(g.next() as i64 >> g.range_i(8, 30), 0.25),
        _ => near.add_secs(g.f64_in(86_400.0)),
    }
}

fn wild(g: &mut Rng, v: f64) -> f64 {
    if g.below(12) == 0 {
        g.f64_any()
    } else {
        v
    }
}

fn wild_kepler(g: &mut Rng) -> KeplerEph {
    let mut k = rand_kepler(g);
    if g.below(4) == 0 {
        k.sat = Sat::new(*g.pick(&SYS), g.range_i(0, 255) as u8);
    }
    if g.below(3) == 0 {
        k.sat.sys = *g.pick(&[Sys::Gps, Sys::Galileo, Sys::Beidou]);
    }
    if g.below(3) == 0 {
        for v in [
            &mut k.sqrt_a, &mut k.e, &mut k.i0, &mut k.omega0, &mut k.omega, &mut k.m0, &mut k.delta_n,
            &mut k.omega_dot, &mut k.idot, &mut k.cuc, &mut k.cus, &mut k.crc, &mut k.crs, &mut k.cic,
            &mut k.cis, &mut k.af0, &mut k.af1, &mut k.af2,
        ] {
            *v = wild(g, *v);
        }
        k.tgd[0] = wild(g, k.tgd[0]);
        k.tgd[1] = wild(g, k.tgd[1]);
        if g.below(3) == 0 {
            k.iode = g.next() as u32;
            k.iodc = g.next() as u32;
            k.health = g.next() as u32;
            k.ura_index = g.next() as u8;
        }
        if g.below(4) == 0 {
            k.toe = Epoch::new(g.next() as i64 >> g.range_i(1, 40), g.f64_in(1.0).abs());
            k.toc = if g.below(2) == 0 { k.toe } else { Epoch::new(g.next() as i64 >> g.range_i(1, 40), 0.5) };
        }
    }
    k
}

fn wild_glo(g: &mut Rng) -> GloEph {
    let mut e = rand_glo(g);
    if g.below(5) == 0 {
        e.channel = g.next() as i8;
    } else if g.below(10) == 0 {
        e.channel = *g.pick(&[-7i8, -8, 24, 25, 120, 121, 127, -128]);
    }
    if g.below(6) == 0 {
        e.toe = match g.below(4) {
            0 => Epoch::new(g.next() as i64 >> g.range_i(1, 40), g.f64_in(1.0).abs()),
            1 => Epoch::from_utc(*g.pick(&[1979i64, 1980, 1991, 1992, 1995, 1996, 2099, 2100]), 6, 1, 0, 0, 0.0),
            2 => Epoch::new(g.range_i(-500_000_000, 0), 0.0),
            _ => e.toe.add_secs(g.f64_in(1e6)),
        };
    }
    if g.below(3) == 0 {
        for v in e.pos.iter_mut().chain(e.vel.iter_mut()).chain(e.acc.iter_mut()) {
            *v = wild(g, *v);
        }
        e.taun = wild(g, e.taun);
        e.gamn = wild(g, e.gamn);
        e.dtaun = wild(g, e.dtaun);
        if g.below(3) == 0 {
            e.age_days = g.next() as u32;
            e.sat.prn = g.next() as u8;
        }
    }
    e
}

const NUMS: [u16; 6] = [1019, 1020, 1042, 1044, 1045, 1046];
const LENS: [usize; 6] = [61, 45, 64, 61, 62, 63];

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xE9E3_7C30);
    // to_rtcm, puis relecture (from_rtcm) à un instant voisin.
    for _ in 0..12000 {
        let k = wild_kepler(&mut g);
        let now = rand_now(&mut g, k.toe);
        let (mut i, mut o) = (W::new(), W::new());
        kep_in(&mut i, &k);
        ep_in(&mut i, now);
        match to_rtcm(&k) {
            Some(p) => {
                o.x(&p);
                out_eph(&mut o, decode(&p, now));
            }
            None => {
                o.none();
            }
        }
        c.case("eph_to_rtcm", &i, &o);
    }
    for _ in 0..6000 {
        let e = wild_glo(&mut g);
        let now = rand_now(&mut g, e.toe);
        let (mut i, mut o) = (W::new(), W::new());
        glo_in(&mut i, &e);
        ep_in(&mut i, now);
        match to_rtcm_glonass(&e) {
            Some(p) => {
                o.x(&p);
                out_eph(&mut o, decode(&p, now));
            }
            None => {
                o.none();
            }
        }
        c.case("eph_to_rtcm_glo", &i, &o);
    }
    // from_rtcm sur des charges quelconques : tous les motifs de bits (signes, valeur absolue
    // nulle et négative des champs GLONASS), troncatures, octets en trop, autres messages.
    for n in 0..30000 {
        let k = n % 6;
        let mut len = match g.below(10) {
            0 => g.below(LENS[k] as u64) as usize,
            1 => LENS[k] + g.below(40) as usize,
            2 => g.below(4) as usize,
            _ => LENS[k],
        };
        let num: u16 = match g.below(20) {
            0 => g.next() as u16 & 0xfff,
            1 => *g.pick(&[1005u16, 1077, 4076, 0, 4095, 1043, 1047]),
            _ => NUMS[k],
        };
        if n % 997 == 0 {
            len = 1023;
        }
        let mut p = g.bytes(len);
        match g.below(6) {
            0 => p.iter_mut().for_each(|b| *b = 0xff),
            1 => p.iter_mut().for_each(|b| *b = 0),
            _ => {}
        }
        if len >= 1 {
            p[0] = (num >> 4) as u8;
        }
        if len >= 2 {
            p[1] = (p[1] & 0x0f) | ((num as u8 & 0x0f) << 4);
        }
        let near = Epoch::from_gps(g.range_i(1800, 2700), g.f64_in(604_800.0).abs());
        let now = rand_now(&mut g, near);
        let (mut i, mut o) = (W::new(), W::new());
        i.x(&p);
        ep_in(&mut i, now);
        out_eph(&mut o, decode(&p, now));
        c.case("eph_from_rtcm", &i, &o);
    }
    // 1042 en fin de semaine BDT (samedi 2026-11-28 23:00 UTC ; témoin à 22:00) : toe dans la
    // semaine suivante ; semaine du message (DF489, 13 bits au bit 18) celle de toe ou celle de
    // l'émission. La toe relue doit être celle émise dans les deux cas.
    for t0 in [1_795_906_800.0, 1_795_903_200.0] {
        let start = Epoch::new(Epoch::from_unix_utc(t0).sec, 0.0);
        let w = gnss_engine::sim::SimWorld::new(gnss_engine::sim::SimConfig {
            start,
            duration_s: 86_400.0,
            interval_s: 1.0,
            systems: vec![Sys::Beidou],
            seed: 1,
            ..Default::default()
        });
        let now = start.add_secs(600.0);
        for sat in w.nav.sats() {
            let Some(Ephemeris::Kepler(k)) = w.nav.select(sat, now).cloned() else {
                continue;
            };
            let Some(p0) = to_rtcm(&k) else {
                continue;
            };
            for week in [k.toe.to_bdt().0, now.to_bdt().0] {
                let mut p = p0.clone();
                gnss_engine::ubx::setbitu(&mut p, 18, 13, week as u64);
                let got = decode(&p, now);
                assert_eq!(got.as_ref().map(|e| e.toe()), Some(k.toe), "{sat:?} : semaine {week}");
                let (mut i, mut o) = (W::new(), W::new());
                i.x(&p);
                ep_in(&mut i, now);
                out_eph(&mut o, got);
                c.case("eph_from_rtcm", &i, &o);
            }
        }
    }
}
