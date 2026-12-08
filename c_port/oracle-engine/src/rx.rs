//! gnss_engine::ubx, sbf, rxhealth : bits, tramages, état matériel, encodeurs des messages de
//! navigation, flux complets (mondes simulés encodés en UBX ou en SBF, pages UTC, altérations,
//! découpage quelconque) relus par les convertisseurs, charges quelconques.

use crate::eph::{eph_in, rand_glo, rand_kepler};
use crate::obs::epoch_out;
use crate::products::eph_out;
use crate::sim::{config_in, rand_config};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::eph::Ephemeris;
use gnss_engine::rxhealth::*;
use gnss_engine::sat::Sys;
use gnss_engine::sim::{Motion, SimWorld};
use gnss_engine::time::{Epoch, LeapSource};
use gnss_engine::{sbf, ubx};
use std::collections::HashMap;
use std::io::Write;
use std::sync::Arc;

fn health_out(o: &mut W, h: &Option<RxHealth>) {
    match h {
        Some(h) => {
            o.t(h.antenna as u8);
            match h.temperature_c {
                Some(t) => o.f(t),
                None => o.none(),
            };
            match h.cpu_load_pct {
                Some(c) => o.t(c),
                None => o.none(),
            };
            o.b(h.cpu_overload);
            match h.jamming {
                Some(j) => o.t(j),
                None => o.none(),
            };
            match h.uptime_s {
                Some(u) => o.t(u),
                None => o.none(),
            };
        }
        None => {
            o.none();
        }
    }
}

fn output_out(o: &mut W, out: &ubx::Output) {
    o.t(out.epochs.len());
    for e in &out.epochs {
        epoch_out(o, e);
    }
    o.t(out.ephemerides.len());
    for e in &out.ephemerides {
        eph_out(o, e);
    }
}

fn ephs_out(o: &mut W, mut v: Vec<&Ephemeris>) {
    v.sort_by_key(|e| e.sat());
    o.t(v.len());
    for e in v {
        eph_out(o, e);
    }
}

fn leap_out(o: &mut W, ls: &LeapSource, t: Epoch) {
    for d in [-400 * 86400i64, 0, 200 * 86400, 900 * 86400] {
        o.t(ls.at_gps(t.sec + d));
    }
    o.b(ls.disagrees());
}

/// Page UTC LNAV (sous-trame 4, page 18) en trame SFRBX.
fn lnav_utc_frame(g: &mut Rng, prn: u8, tow: f64) -> Vec<u8> {
    let mut b = [0u8; 30];
    ubx::setbitu(&mut b, 0, 8, 0x8B);
    ubx::setbitu(&mut b, 24, 17, ((tow / 6.0) as u64) % 100_800);
    ubx::setbitu(&mut b, 43, 3, 4);
    ubx::setbitu(&mut b, 50, 6, 56);
    let cur = *g.pick(&[18u64, 18, 19, 17]);
    ubx::setbitu(&mut b, 192, 8, cur);
    ubx::setbitu(&mut b, 200, 8, g.below(256));
    ubx::setbitu(&mut b, 208, 8, g.below(9));
    ubx::setbitu(&mut b, 216, 8, if g.below(3) == 0 { cur + 1 } else { cur });
    let w: Vec<u32> = (0..10).map(|i| (ubx::getbitu(&b, 24 * i, 24) as u32) << 6).collect();
    let mut p = vec![0u8, prn, 0, 0, 10, 0, 2, 0];
    for x in &w {
        p.extend_from_slice(&x.to_le_bytes());
    }
    ubx::frame(ubx::RXM, ubx::SFRBX, &p)
}

/// Mot I/NAV de type 6 (paramètres UTC) en pages u-blox, CRC calculé.
fn inav_utc_frame(g: &mut Rng, prn: u8) -> Vec<u8> {
    let mut w = [0u8; 16];
    ubx::setbitu(&mut w, 0, 6, 6);
    let cur = *g.pick(&[18u64, 18, 19]);
    ubx::setbitu(&mut w, 62, 8, cur);
    ubx::setbitu(&mut w, 86, 8, g.below(256));
    ubx::setbitu(&mut w, 94, 3, g.below(8));
    ubx::setbitu(&mut w, 97, 8, if g.below(3) == 0 { cur + 1 } else { cur });
    let mut b = [0u8; 32];
    {
        let (even, odd) = b.split_at_mut(16);
        ubx::setbitu(odd, 0, 1, 1);
        for i in 0..14 {
            ubx::setbitu(even, 2 + 8 * i, 8, w[i] as u64);
        }
        for i in 0..2 {
            ubx::setbitu(odd, 2 + 8 * i, 8, w[14 + i] as u64);
        }
        let mut crc_buf = [0u8; 26];
        for i in 0..15 {
            ubx::setbitu(&mut crc_buf, 4 + 8 * i, 8, ubx::getbitu(even, 8 * i, 8));
        }
        for i in 0..11 {
            ubx::setbitu(&mut crc_buf, 118 + 8 * i, 8, ubx::getbitu(odd, 8 * i, 8));
        }
        let crc = gnss_codec::frame::crc24q(&crc_buf[..25]);
        ubx::setbitu(odd, 82, 24, crc as u64);
    }
    let mut p = vec![2u8, prn, 1, 0, 8, 0, 2, 0];
    for k in 0..8 {
        p.extend_from_slice(&(ubx::getbitu(&b, 32 * k, 32) as u32).to_le_bytes());
    }
    ubx::frame(ubx::RXM, ubx::SFRBX, &p)
}

fn corrupt(g: &mut Rng, v: &mut Vec<u8>) {
    match g.below(12) {
        0 if !v.is_empty() => {
            let p = g.below(v.len() as u64) as usize;
            v[p] ^= 1 << g.below(8);
        }
        1 => v.truncate(g.below(v.len() as u64 + 1) as usize),
        2 => {
            let jn = g.below(40) as usize;
            let junk = g.bytes(jn);
            v.splice(0..0, junk);
        }
        _ => {}
    }
}

/// Flux d'un monde simulé (`sbf` vrai : SBF, faux : UBX), découpé et éventuellement altéré.
fn stream(g: &mut Rng, k: usize, sbf_fmt: bool, i: &mut W) -> (Vec<Vec<u8>>, SimWorld, Epoch) {
    let mut cfg = rand_config(g, k);
    cfg.duration_s = *g.pick(&[0.0, 30.0, 60.0]);
    cfg.interval_s = 30.0;
    cfg.motion = Motion::Static;
    cfg.atmosphere = None;
    if g.below(2) == 0 {
        cfg.systems = vec![Sys::Gps, Sys::Galileo, Sys::Glonass, Sys::Beidou];
    }
    config_in(i, &cfg);
    let mut w = SimWorld::new(cfg.clone());
    let eps = w.generate();
    let start = cfg.start;
    let mut msgs: Vec<Vec<u8>> = Vec::new();
    for (n, e) in eps.iter().enumerate() {
        msgs.push(if sbf_fmt { sbf::encode_meas_epoch(e) } else { ubx::encode_rawx(e) });
        if n == 0 {
            let t = start.add_secs(1.0);
            let toe = |e: &Ephemeris| match e {
                Ephemeris::Kepler(k) => k.toe,
                Ephemeris::Glonass(g) => g.toe,
            };
            for sat in w.nav.sats() {
                let Some(eph) = w.nav.all(sat).min_by(|a, b| toe(a).diff(t).abs().total_cmp(&toe(b).diff(t).abs())) else {
                    continue;
                };
                for _ in 0..2 {
                    let frames = if sbf_fmt { sbf::encode_raw_nav(eph, t) } else { ubx::encode_sfrbx(eph, t) };
                    msgs.extend(frames);
                }
            }
            if !sbf_fmt {
                for _ in 0..2 {
                    msgs.push(lnav_utc_frame(g, 5, start.to_gps().1));
                    msgs.push(inav_utc_frame(g, 11));
                }
                msgs.push(ubx::frame(rxhealth::UBX_MON, rxhealth::UBX_MON_RF, &encode_ubx_mon_rf(&[(2, 1, 1), (g.below(5) as u8, g.below(3) as u8, 3)])));
            } else {
                msgs.push(encode_sbf_receiver_status(g.below(120) as u8, g.next() as u32, g.next() as u32, Some(g.f64_in(80.0))));
            }
        }
    }
    let alter = g.below(3) == 0;
    for m in msgs.iter_mut() {
        if alter {
            corrupt(g, m);
        }
    }
    let flat: Vec<u8> = msgs.concat();
    let mut chunks = Vec::new();
    let mut p = 0;
    while p < flat.len() {
        let n = if g.below(3) == 0 { flat.len() - p } else { (g.below(3000) as usize + 1).min(flat.len() - p) };
        chunks.push(flat[p..p + n].to_vec());
        p += n;
    }
    (chunks, w, start)
}

/// Mondes lancés le samedi 2026-11-28 à 23:00 UTC (dernière heure de la semaine GPS et BDT) et à
/// 22:00 (témoin), systèmes `systems` : chaque éphéméride émise 10 min plus tard est encodée à cet
/// instant, relue en UBX et en SBF (deux passages), et doit revenir avec la toe émise (BeiDou GEO,
/// en D2, laissés de côté).
fn fin_de_semaine<O: Write>(c: &mut Corpus<O>, name: &str, systems: Vec<Sys>) {
    for t0 in [1_795_906_800.0, 1_795_903_200.0] {
        let start = Epoch::new(Epoch::from_unix_utc(t0).sec, 0.0);
        let w = SimWorld::new(gnss_engine::sim::SimConfig {
            start,
            duration_s: 86_400.0,
            interval_s: 1.0,
            systems: systems.clone(),
            seed: 1,
            ..Default::default()
        });
        let t = start.add_secs(600.0);
        for sat in w.nav.sats() {
            if sat.sys == Sys::Beidou && (sat.prn <= 5 || sat.prn >= 59) {
                continue;
            }
            let Some(e) = w.nav.select(sat, t).cloned() else {
                continue;
            };
            let mut i = W::new();
            eph_in(&mut i, &e);
            i.t(t.sec).f(t.frac);
            let mut o = W::new();
            let mut cu = ubx::Converter::new(3);
            cu.nav.leap = Some(Arc::new(LeapSource::new()));
            cu.time_hint = Some(t);
            let mut cs = sbf::Converter::new(3);
            cs.nav.leap = Some(Arc::new(LeapSource::new()));
            for _ in 0..2 {
                for f in ubx::encode_sfrbx(&e, t) {
                    cu.push(&f);
                }
                for f in sbf::encode_raw_nav(&e, t) {
                    cs.push(&f);
                }
            }
            for got in [cu.ephemerides().find(|x| x.sat() == sat), cs.ephemerides().find(|x| x.sat() == sat)] {
                assert_eq!(got.map(|x| x.toe()), Some(e.toe()), "{sat:?} : toe relue");
                o.t(e.toe().sec).f(e.toe().frac);
            }
            c.case(name, &i, &o);
        }
    }
}

use gnss_engine::rxhealth;

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x5BF_0B1);
    // Bits.
    for _ in 0..500 {
        let n = g.below(20) as usize;
        let mut b = g.bytes(n);
        let mut i = W::new();
        i.x(&b);
        let mut o = W::new();
        for _ in 0..8 {
            let pos = g.below(170) as usize;
            let len = g.below(64) as usize;
            let v = g.next();
            i.t(pos).t(len).t(v);
            o.t(ubx::getbitu(&b, pos, len)).t(ubx::getbits(&b, pos, len.max(1)) as u64);
            ubx::setbitu(&mut b, pos, len, v);
            o.x(&b);
        }
        c.case("rx_bits", &i, &o);
    }
    // État matériel.
    for _ in 0..500 {
        let (cpu, st, er) = (g.below(256) as u8, g.next() as u32, g.next() as u32);
        let temp = match g.below(4) {
            0 => None,
            1 => Some(g.f64_any()),
            _ => Some(g.f64_in(120.0)),
        };
        let blocks: Vec<(u8, u8, u8)> = (0..g.below(4)).map(|_| (g.below(6) as u8, g.below(4) as u8, g.below(8) as u8)).collect();
        let rn = g.below(120) as usize;
        let raw = g.bytes(rn);
        let mut i = W::new();
        i.t(cpu).t(st).t(er).of(temp).t(blocks.len());
        for b in &blocks {
            i.t(b.0).t(b.1).t(b.2);
        }
        i.x(&raw);
        let mut o = W::new();
        let s = encode_sbf_receiver_status(cpu, st, er, temp);
        o.x(&s);
        health_out(&mut o, &from_sbf_receiver_status(&s));
        let u = encode_ubx_mon_rf(&blocks);
        o.x(&u);
        health_out(&mut o, &from_ubx_mon_rf(&u));
        health_out(&mut o, &from_sbf_receiver_status(&raw));
        health_out(&mut o, &from_ubx_mon_rf(&raw));
        let mut rb = raw.clone();
        if rb.len() >= 6 {
            rb[4..6].copy_from_slice(&4014u16.to_le_bytes());
        }
        health_out(&mut o, &from_sbf_receiver_status(&rb));
        c.case("rx_health", &i, &o);
    }
    // Encodeurs des messages de navigation, relus par le décodeur commun.
    for _ in 0..1500 {
        let e = if g.below(4) == 0 { Ephemeris::Glonass(rand_glo(&mut g)) } else { Ephemeris::Kepler(rand_kepler(&mut g)) };
        let t = match &e {
            Ephemeris::Kepler(k) => k.toe.add_secs(g.f64_in(7000.0)),
            Ephemeris::Glonass(gl) => gl.toe.add_secs(g.f64_in(900.0)),
        };
        let mut i = W::new();
        eph_in(&mut i, &e);
        i.t(t.sec).f(t.frac);
        let mut o = W::new();
        for f in ubx::encode_sfrbx(&e, t) {
            o.x(&f);
        }
        o.t(0);
        for f in sbf::encode_raw_nav(&e, t) {
            o.x(&f);
        }
        o.t(0);
        // UBX : deux passages ; SBF : deux passages (deux décodages identiques exigés).
        let mut cu = ubx::Converter::new(3);
        cu.nav.leap = Some(Arc::new(LeapSource::new()));
        cu.time_hint = Some(t);
        if let Ephemeris::Glonass(gl) = &e {
            cu.nav.glo_channels.insert(gl.sat.prn, gl.channel);
        }
        let mut cs = sbf::Converter::new(3);
        cs.nav.leap = Some(Arc::new(LeapSource::new()));
        for _ in 0..2 {
            let mut fu = ubx::encode_sfrbx(&e, t).concat();
            let mut fs = sbf::encode_raw_nav(&e, t).concat();
            if g.below(10) == 0 {
                corrupt(&mut g, &mut fu);
                corrupt(&mut g, &mut fs);
            }
            i.x(&fu).x(&fs);
            output_out(&mut o, &cu.push(&fu));
            output_out(&mut o, &cs.push(&fs));
        }
        ephs_out(&mut o, cu.ephemerides().collect());
        ephs_out(&mut o, cs.ephemerides().collect());
        o.t(cu.sfrbx).t(cs.raw_nav).t(cu.deframer.frames).t(cs.deframer.blocks);
        c.case("rx_nav", &i, &o);
    }
    // Dernière heure de la semaine GPS (samedi 2026-11-28 23:00 UTC, semaine 2446, 601 218 s) :
    // éphémérides GPS et Galileo de toe 0 de la semaine 2447, émises pendant la semaine 2446 ;
    // témoin à 22:00 UTC. La semaine écrite (sous-trame 1, mot 5) est celle de l'émission.
    fin_de_semaine(c, "rx_nav_semaine", vec![Sys::Gps, Sys::Galileo]);
    // Flux complets.
    for k in 0..300 {
        let sbf_fmt = k % 2 == 1;
        let mut i = W::new();
        i.b(sbf_fmt);
        let (chunks, _w, start) = stream(&mut g, k, sbf_fmt, &mut i);
        i.t(chunks.len());
        for ch in &chunks {
            i.x(ch);
        }
        let mut o = W::new();
        let ls = Arc::new(LeapSource::new());
        if sbf_fmt {
            let mut cv = sbf::Converter::new(7);
            cv.nav.leap = Some(ls.clone());
            for ch in &chunks {
                output_out(&mut o, &cv.push(ch));
            }
            ephs_out(&mut o, cv.ephemerides().collect());
            o.t(cv.meas).t(cv.raw_nav).t(cv.deframer.blocks).t(cv.deframer.crc_errors);
            health_out(&mut o, &cv.health);
            match cv.last_epoch {
                Some(t) => o.t(t.sec).f(t.frac),
                None => o.none(),
            };
        } else {
            let hint = g.below(3) == 0;
            i.b(hint);
            let mut cv = ubx::Converter::new(7);
            cv.nav.leap = Some(ls.clone());
            if hint {
                cv.time_hint = Some(start);
            }
            for ch in &chunks {
                output_out(&mut o, &cv.push(ch));
            }
            ephs_out(&mut o, cv.ephemerides().collect());
            o.t(cv.rawx).t(cv.sfrbx).t(cv.deframer.frames).t(cv.deframer.checksum_errors);
            health_out(&mut o, &cv.health);
            match cv.last_epoch {
                Some(t) => o.t(t.sec).f(t.frac),
                None => o.none(),
            };
        }
        leap_out(&mut o, &ls, start);
        c.case("rx_stream", &i, &o);
    }
    // Charges quelconques.
    for _ in 0..2000 {
        let n = *g.pick(&[0usize, 8, 14, 16, 20, 40, 48, 92, 100, 200]);
        let extra = g.below(8) as usize;
        let mut p = g.bytes(n + extra);
        if p.len() >= 15 && g.below(2) == 0 {
            p[11] = g.below(4) as u8;
            p[4] = g.below(4) as u8;
            p[14] = g.below(3) as u8;
        }
        if p.len() >= 22 && g.below(2) == 0 {
            p[20] = *g.pick(&[3u8, 4, 5, 2]);
            p[21] |= 1;
            p[1] = g.below(3) as u8;
            p[0] = g.below(8) as u8;
        }
        if p.len() >= 12 && g.below(3) == 0 {
            p[4..6].copy_from_slice(&[4027u16, 4007, 4017, 4023, 4026, 4047][g.below(6) as usize].to_le_bytes());
            p[8..12].copy_from_slice(&(g.below(604_800_000) as u32).to_le_bytes());
        }
        let mut i = W::new();
        i.x(&p);
        let mut o = W::new();
        match ubx::parse_nav_pvt(&p) {
            Some((a, b, h)) => o.f(a).f(b).f(h),
            None => o.none(),
        };
        match sbf::parse_pvt_geodetic(&p) {
            Some((a, b, h)) => o.fc(a).fc(b).f(h),
            None => o.none(),
        };
        let mut lock = HashMap::new();
        match ubx::parse_rawx(&p, 2, &mut lock) {
            Some(e) => epoch_out(&mut o, &e),
            None => {
                o.none();
            }
        }
        match ubx::rawx_leap(&p) {
            Some((l, v)) => o.t(l as u64).b(v),
            None => o.none(),
        };
        match ubx::parse_sfrbx(&p) {
            Some((s, prn, ch, w)) => {
                o.t(s as u8).t(prn);
                match ch {
                    Some(c) => o.t(c as i64 as u64),
                    None => o.none(),
                };
                o.t(w.len());
                for x in w {
                    o.t(x);
                }
            }
            None => {
                o.none();
            }
        }
        let mut lock2 = HashMap::new();
        match sbf::parse_meas_epoch(&p, 2, &mut lock2) {
            Some(e) => epoch_out(&mut o, &e),
            None => {
                o.none();
            }
        }
        let mut d = sbf::Deframer::default();
        d.push(&p);
        let blk = sbf::block(sbf::block_id(&p), p.first().copied().unwrap_or(0) & 7, &p);
        d.push(&blk);
        while let Some(b) = d.next_block() {
            o.x(&b);
        }
        o.t(d.blocks).t(d.crc_errors).t(sbf::crc16(&p));
        let mut du = ubx::Deframer::default();
        du.push(&p);
        du.push(&ubx::frame(p.first().copied().unwrap_or(0), p.get(1).copied().unwrap_or(0), &p));
        while let Some((cl, id, pl)) = du.next_frame() {
            o.t(cl).t(id).x(&pl);
        }
        o.t(du.frames).t(du.checksum_errors);
        for v in 0..=255u8 {
            if let Some(s) = sbf::sat_of(v) {
                o.t(s.sys as u8).t(s.prn);
            }
        }
        c.case("rx_raw", &i, &o);
    }
    // Fin de semaine BDT (samedi 2026-11-28 23:00 UTC ; témoin à 22:00) : éphémérides D1 de toe
    // dans la semaine BDT suivante, émises avec la semaine en cours (sous-trame 1).
    fin_de_semaine(c, "rx_nav_bdt", vec![Sys::Beidou]);
}
