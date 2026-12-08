//! gnss_engine::obs : verrouillage, époques MSM, décodage MSM4 à MSM7 (rtcm-rs 0.11),
//! assemblage des époques, encodage MSM7 avec décalages de phase.

use crate::eph::{ep_in, SYS};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::obs::*;
use gnss_engine::sat::{frequency, Sat, Signal, Sys, C};
use gnss_engine::time::Epoch;
use rtcm_rs::MessageFrame;
use std::collections::HashMap;
use std::io::Write;

fn sys_idx(s: Sys) -> usize {
    SYS.iter().position(|x| *x == s).unwrap()
}

fn ofc(o: &mut W, v: Option<f64>) {
    match v {
        Some(v) => {
            o.fc(v);
        }
        None => {
            o.none();
        }
    }
}

pub fn sat_out(o: &mut W, s: &SatObs) {
    o.t(sys_idx(s.sat.sys)).t(s.sat.prn);
    match s.glo_channel {
        Some(c) => o.t(c),
        None => o.none(),
    };
    o.t(s.signals.len());
    for x in &s.signals {
        o.t(x.sig.band).t(x.sig.attr as u32);
        ofc(o, x.code);
        ofc(o, x.phase);
        ofc(o, x.doppler);
        ofc(o, x.cnr);
        o.ou(x.lock_ms).b(x.slip).b(x.half_cycle);
    }
}

pub fn sat_in(i: &mut W, s: &SatObs) {
    i.t(sys_idx(s.sat.sys)).t(s.sat.prn);
    match s.glo_channel {
        Some(c) => i.t(c),
        None => i.none(),
    };
    i.t(s.signals.len());
    for x in &s.signals {
        i.t(x.sig.band).t(x.sig.attr as u32).of(x.code).of(x.phase).of(x.doppler).of(x.cnr).ou(x.lock_ms);
        i.b(x.slip).b(x.half_cycle);
    }
}

pub fn epoch_out(o: &mut W, e: &EpochObs) {
    o.t(e.t.sec).f(e.t.frac).t(e.station_id).t(e.sats.len());
    for s in &e.sats {
        sat_out(o, s);
    }
}

fn decode(p: &[u8], near: Epoch, ch: &HashMap<Sat, i8>) -> Option<MsmBlock> {
    let frame = gnss_codec::frame::encode_frame(p);
    let mf = MessageFrame::new(&frame).ok()?;
    msm_from_rtcm(&mf.get_message(), near, ch)
}

fn block_out(o: &mut W, b: Option<MsmBlock>) {
    match b {
        None => {
            o.none();
        }
        Some(b) => {
            o.t(b.t.sec).f(b.t.frac).t(b.station_id).b(b.more).t(b.sats.len());
            for s in &b.sats {
                sat_out(o, s);
            }
        }
    }
}

/// Écrivain de bits minimal (génération d'entrées seulement).
struct Bw {
    v: Vec<u8>,
    n: usize,
}
impl Bw {
    fn put(&mut self, x: u64, len: usize) {
        for k in (0..len).rev() {
            let bit = if k >= 64 { 0 } else { (x >> k) & 1 };
            if self.n % 8 == 0 {
                self.v.push(0);
            }
            if bit == 1 {
                let l = self.v.len() - 1;
                self.v[l] |= 0x80 >> (self.n % 8);
            }
            self.n += 1;
        }
    }
}

const MSM_IDS: [&[u8]; 7] = [
    &[2, 3, 4, 8, 9, 10, 15, 16, 17, 22, 23, 24, 30, 31, 32],
    &[2, 3, 8, 9],
    &[2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 14, 15, 16, 18, 19, 20, 22, 23, 24],
    &[2, 22, 23, 24],
    &[2, 9, 10, 11, 15, 16, 17, 22, 23, 24, 30, 31, 32],
    &[2, 3, 4, 8, 9, 10, 14, 15, 16, 22, 23, 24, 25, 30, 31, 32],
    &[8, 22],
];
const BASES: [u16; 7] = [1070, 1080, 1090, 1100, 1110, 1120, 1130];

/// Champ aléatoire, ou sa valeur « invalide » (inv), ou des extrêmes.
fn fld(g: &mut Rng, len: usize, inv: Option<u64>) -> u64 {
    let m = if len >= 64 { u64::MAX } else { (1u64 << len) - 1 };
    match g.below(10) {
        0 => inv.unwrap_or(0) & m,
        1 => m,
        2 => 0,
        _ => g.next() & m,
    }
}

fn rand_msm(g: &mut Rng) -> Vec<u8> {
    let si = g.below(7) as usize;
    let kind = g.range_i(4, 7) as u16;
    let num = if g.below(40) == 0 { *g.pick(&[1071u16, 1073, 1078, 1138, 1005, 1019]) } else { BASES[si] + kind };
    let ext = kind >= 6;
    let rate = kind == 5 || kind == 7;
    let glo = si == 1;
    let mut w = Bw { v: Vec::new(), n: 0 };
    w.put(num as u64, 12);
    w.put(g.next() & 0xfff, 12);
    if g.below(3) == 0 {
        w.put(g.next(), 30);
    } else if glo {
        w.put(g.below(8), 3);
        w.put(g.below(86_400_000 + 1000), 27);
    } else {
        w.put(g.below(604_800_000), 30);
    }
    w.put(g.below(2), 1);
    w.put(g.next(), 18);
    let nsat = match g.below(10) {
        0 => 0,
        1 => g.range_i(10, 64) as usize,
        _ => g.range_i(1, 12) as usize,
    };
    let mut sat_mask = 0u64;
    while (sat_mask.count_ones() as usize) < nsat {
        sat_mask |= 1u64 << g.below(64);
    }
    let ids = MSM_IDS[si];
    let nsig = match g.below(10) {
        0 => 0,
        1 => g.range_i(1, 16) as usize,
        _ => g.range_i(1, 5.min(ids.len() as i64)) as usize,
    };
    let mut sig_mask = 0u32;
    while (sig_mask.count_ones() as usize) < nsig {
        let id = if g.below(30) == 0 { g.range_i(1, 32) as u8 } else { *g.pick(ids) };
        sig_mask |= 1u32 << (32 - id as u32);
    }
    w.put(sat_mask, 64);
    w.put(sig_mask as u64, 32);
    let ncell = nsat * nsig;
    let mut nc = 0;
    if ncell <= 64 {
        for _ in 0..ncell {
            let b = if g.below(5) == 0 { 0 } else { 1 };
            nc += b;
            w.put(b, 1);
        }
    } else {
        w.put(g.next(), 64);
    }
    let ns = nsat;
    for _ in 0..ns {
        let v = fld(g, 8, Some(255));
        w.put(if g.below(8) == 0 { v } else { 60 + g.below(30) }, 8);
    }
    if rate {
        for _ in 0..ns {
            let v = if glo { if g.below(6) == 0 { 15 } else { g.below(14) } } else { 0 };
            w.put(v, 4);
        }
    }
    for _ in 0..ns {
        let v = fld(g, 10, None);
        w.put(v, 10);
    }
    if rate {
        for _ in 0..ns {
            let v = fld(g, 14, Some(0x2000));
            w.put(v, 14);
        }
    }
    let (lpr, lph, ipr, iph) = if ext { (20, 24, 0x80000, 0x800000) } else { (15, 22, 0x4000, 0x200000) };
    for _ in 0..nc {
        let v = fld(g, lpr, Some(ipr));
        w.put(v, lpr);
    }
    for _ in 0..nc {
        let v = fld(g, lph, Some(iph));
        w.put(v, lph);
    }
    for _ in 0..nc {
        let v = fld(g, if ext { 10 } else { 4 }, None);
        w.put(v, if ext { 10 } else { 4 });
    }
    for _ in 0..nc {
        let v = g.below(2);
        w.put(v, 1);
    }
    for _ in 0..nc {
        let v = fld(g, if ext { 10 } else { 6 }, Some(0));
        w.put(v, if ext { 10 } else { 6 });
    }
    if rate {
        for _ in 0..nc {
            let v = fld(g, 15, Some(0x4000));
            w.put(v, 15);
        }
    }
    let mut p = w.v;
    match g.below(8) {
        0 if !p.is_empty() => {
            let k = g.below(p.len() as u64) as usize;
            p.truncate(k);
        }
        1 => {
            let n = g.below(6) as usize;
            p.extend(g.bytes(n))
        }
        _ => {}
    }
    p.truncate(1023);
    p
}

fn channels(g: &mut Rng) -> HashMap<Sat, i8> {
    let mut h = HashMap::new();
    for _ in 0..g.below(30) {
        h.insert(Sat::new(Sys::Glonass, g.range_i(1, 64) as u8), g.range_i(-7, 6) as i8);
    }
    h
}

fn ch_in(i: &mut W, h: &HashMap<Sat, i8>) {
    let mut v: Vec<(&Sat, &i8)> = h.iter().collect();
    v.sort();
    i.t(v.len());
    for (s, c) in v {
        i.t(s.prn).t(*c);
    }
}

/// Signaux candidats d'une constellation (dont des signaux sans numéro MSM).
fn rand_sig(g: &mut Rng, sys: Sys) -> Signal {
    let all: &[(u8, char)] = match sys {
        Sys::Gps => &[(1, 'C'), (1, 'W'), (2, 'W'), (2, 'L'), (5, 'Q'), (1, 'L'), (2, 'X'), (1, 'Z')],
        Sys::Glonass => &[(1, 'C'), (1, 'P'), (2, 'C'), (2, 'P'), (3, 'Q'), (4, 'A')],
        Sys::Galileo => &[(1, 'C'), (5, 'Q'), (7, 'Q'), (8, 'Q'), (6, 'C'), (1, 'X'), (5, 'X')],
        Sys::Sbas => &[(1, 'C'), (5, 'I'), (5, 'Q')],
        Sys::Qzss => &[(1, 'C'), (2, 'L'), (5, 'Q'), (6, 'L'), (1, 'L'), (6, 'E')],
        Sys::Beidou => &[(2, 'I'), (7, 'I'), (6, 'I'), (5, 'P'), (1, 'P'), (7, 'D'), (8, 'X')],
        Sys::Navic => &[(5, 'A'), (9, 'A')],
    };
    let (b, a) = *g.pick(all);
    Signal::new(b, a)
}

fn rand_sat(g: &mut Rng, sys: Sys) -> Sat {
    let prn = match sys {
        Sys::Sbas => {
            if g.below(15) == 0 {
                g.range_i(0, 25) as u8
            } else {
                g.range_i(120, 158) as u8
            }
        }
        Sys::Glonass => g.range_i(1, 24) as u8,
        _ => {
            if g.below(40) == 0 {
                *g.pick(&[0u8, 65, 200])
            } else {
                g.range_i(1, 40) as u8
            }
        }
    };
    Sat::new(sys, prn)
}

/// Observations d'un satellite, cohérentes (phase ≈ distance, Doppler, C/N0) ou dégradées.
/// `dup` : doublons de signal admis (au plus 4 signaux) ; sans cela, rtcm-rs paniquerait au-delà
/// de 64 entrées de signal dans un message (ArrayVec plein).
fn rand_satobs(g: &mut Rng, sat: Sat, rng0: f64, ph_off: &mut HashMap<(Sat, Signal), f64>, t: f64, dup: bool) -> SatObs {
    let ch = if sat.sys == Sys::Glonass && g.below(5) != 0 { Some(g.range_i(-7, 6) as i8) } else { None };
    let ch = if sat.sys == Sys::Glonass && g.below(40) == 0 { Some(-8) } else { ch };
    let nsig = match g.below(12) {
        0 => 0,
        1 => g.range_i(5, 12) as usize,
        _ => g.range_i(1, 4) as usize,
    };
    let range = rng0 + 800.0 * t;
    let mut signals: Vec<ObsSignal> = Vec::new();
    for _ in 0..nsig {
        let sig = rand_sig(g, sat.sys);
        if signals.iter().any(|x| x.sig == sig) && (!dup || nsig > 4 || g.below(10) != 0) {
            continue;
        }
        let f = frequency(sat.sys, sig.band, ch.or(Some(0))).unwrap_or(1.5e9);
        let off = *ph_off.entry((sat, sig)).or_insert_with(|| match g.below(4) {
            0 => g.range_i(-3_000_000, 3_000_000) as f64,
            1 => 0.0,
            _ => g.range_i(-2000, 2000) as f64,
        });
        let code = if g.below(15) == 0 {
            None
        } else if g.below(80) == 0 {
            Some(*g.pick(&[f64::NAN, f64::INFINITY, -1.0, 1e12]))
        } else {
            Some(range + g.f64_in(3.0))
        };
        let phase = if g.below(12) == 0 {
            None
        } else if g.below(60) == 0 {
            Some(*g.pick(&[f64::NAN, f64::INFINITY, 1e17]))
        } else {
            Some(range * f / C + off + g.f64_in(0.01))
        };
        let doppler = if g.below(8) == 0 {
            None
        } else if g.below(30) == 0 {
            Some(g.f64_in(1e6))
        } else {
            Some(-800.0 * f / C + g.f64_in(2.0))
        };
        signals.push(ObsSignal {
            sig,
            code,
            phase,
            doppler,
            cnr: if g.below(10) == 0 { None } else { Some(*g.pick(&[0.01, 35.0, 44.5625, 63.9, 70.0, 2000.0])) },
            lock_ms: if g.below(6) == 0 { None } else { Some(*g.pick(&[0u64, 1, 64, 1000, 524_288, 1 << 40])) },
            slip: g.below(10) == 0,
            half_cycle: g.below(5) == 0,
        });
    }
    SatObs { sat, glo_channel: ch, signals }
}

fn rand_epoch(g: &mut Rng, t: Epoch, sats: &[(Sat, f64)], ph_off: &mut HashMap<(Sat, Signal), f64>, dt: f64) -> EpochObs {
    let dup = sats.len() <= 16;
    let mut v = Vec::new();
    for (s, r0) in sats {
        if g.below(10) == 0 {
            continue;
        }
        v.push(rand_satobs(g, *s, *r0, ph_off, dt, dup));
    }
    EpochObs { t, station_id: g.range_i(0, 4095) as u16, sats: v }
}

pub fn epoch_in(i: &mut W, e: &EpochObs) {
    ep_in(i, e.t);
    i.t(e.station_id).t(e.sats.len());
    for s in &e.sats {
        sat_in(i, s);
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x0B5E_7700);
    // Verrouillage.
    {
        let (mut i, mut o) = (W::new(), W::new());
        for n in 0..=255u8 {
            o.t(lock_ms_4bit(n));
        }
        for n in (0..=1100u16).chain([u16::MAX, 32768, 4095]) {
            o.t(lock_ms_10bit(n));
        }
        for ms in [0u64, 1, 63, 64, 65, 127, 128, 1000, 524_287, 524_288, 1 << 30, 1 << 40, u64::MAX] {
            o.t(lock_10bit_from_ms(ms));
        }
        for _ in 0..400 {
            let ms = g.next() >> g.range_i(0, 63);
            i.t(ms);
            o.t(lock_10bit_from_ms(ms));
        }
        c.case("obs_lock", &i, &o);
    }
    // msm_epoch, msm_sat, msm_signal_ok.
    for _ in 0..6000 {
        let sys = *g.pick(&SYS);
        let raw = match g.below(4) {
            0 => g.next() as u32,
            1 => *g.pick(&[0u32, 86_399_999, 86_400_000, 604_799_999, 604_800_000, (1 << 30) - 1, u32::MAX]),
            _ => g.below(604_800_000) as u32,
        };
        let near = match g.below(4) {
            0 => Epoch::new(g.range_i(-2_000_000_000, 4_000_000_000), g.f64_in(1.0).abs()),
            _ => Epoch::from_gps(g.range_i(2000, 2600), g.f64_in(604_800.0).abs()),
        };
        let id = g.range_i(0, 64) as u8;
        let sys2 = *g.pick(&SYS);
        let sig = rand_sig(&mut g, sys2);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(sys_idx(sys)).t(raw);
        ep_in(&mut i, near);
        i.t(id).t(sig.band).t(sig.attr as u32);
        let e = msm_epoch(sys, raw, None, near);
        o.t(e.sec).f(e.frac);
        let s = msm_sat(sys, id);
        o.t(s.prn).b(msm_signal_ok(sys, sig));
        c.case("obs_msm_epoch", &i, &o);
    }
    // Décodage de charges MSM quelconques.
    for _ in 0..25000 {
        let p = rand_msm(&mut g);
        let near = Epoch::from_gps(g.range_i(2000, 2600), g.f64_in(604_800.0).abs());
        let ch = channels(&mut g);
        let (mut i, mut o) = (W::new(), W::new());
        i.x(&p);
        ep_in(&mut i, near);
        ch_in(&mut i, &ch);
        block_out(&mut o, decode(&p, near, &ch));
        c.case("obs_msm_decode", &i, &o);
    }
    // Encodeur MSM7 sur un flux d'époques, relecture de chaque message.
    for k in 0..2500 {
        let mut enc = Msm7Encoder::new();
        let mut ph_off = HashMap::new();
        let nsat = if k % 10 == 0 { g.range_i(20, 60) } else { g.range_i(1, 16) };
        let sats: Vec<(Sat, f64)> = (0..nsat)
            .map(|_| {
                let sys = if g.below(4) == 0 { Sys::Gps } else { *g.pick(&SYS) };
                (rand_sat(&mut g, sys), 20_000_000.0 + g.f64_in(6_000_000.0).abs())
            })
            .collect();
        let t0 = match g.below(5) {
            0 => Epoch::new(g.range_i(0, 2_000_000_000), 0.0),
            _ => Epoch::from_gps(g.range_i(2200, 2500), (g.range_i(0, 604_799) as f64).round()),
        };
        let nep = g.range_i(1, 5);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(nep);
        let mut dt = 0.0;
        for _ in 0..nep {
            let t = t0.add_secs(dt);
            let e = rand_epoch(&mut g, t, &sats, &mut ph_off, dt);
            let station = g.range_i(0, 5000) as u16;
            epoch_in(&mut i, &e);
            let fresh = g.below(6) == 0;
            i.t(station).b(fresh);
            let out = if fresh { encode_msm7(&e, station) } else { enc.encode(&e, station) };
            o.t(out.len());
            let ch: HashMap<Sat, i8> = HashMap::new();
            for p in &out {
                o.x(p);
                block_out(&mut o, decode(p, t, &ch));
            }
            for s in &e.sats {
                for x in &s.signals {
                    match enc.phase_offset_cycles(s.sat, x.sig) {
                        Some(n) => o.t(n),
                        None => o.none(),
                    };
                }
                let f = s.frequency(1);
                ofc(&mut o, f);
                o.b(e.sat(s.sat).is_some());
            }
            dt += *g.pick(&[1.0, 1.0, 0.5, 30.0, 0.0]);
        }
        c.case("obs_msm7", &i, &o);
    }
    // Assemblage des époques.
    for _ in 0..3000 {
        let mut a = EpochAssembler::new();
        let base = Epoch::from_gps(g.range_i(2200, 2500), g.range_i(0, 600_000) as f64);
        let nops = g.range_i(1, 40);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(nops);
        let mut ph_off = HashMap::new();
        for _ in 0..nops {
            let op = g.below(10);
            i.t(op);
            match op {
                0 => {
                    match a.pop() {
                        Some(e) => epoch_out(&mut o, &e),
                        None => {
                            o.none();
                        }
                    }
                }
                1 => {
                    match a.flush() {
                        Some(e) => epoch_out(&mut o, &e),
                        None => {
                            o.none();
                        }
                    }
                }
                _ => {
                    let dt = *g.pick(&[0.0, 0.0, 0.0005, 1.0, 1.0, 2.0, -1.0, 0.0011, f64::NAN]);
                    let t = base.add_secs(dt + g.below(3) as f64);
                    let station_id = *g.pick(&[1u16, 1, 2, 3, 4, 5]);
                    let more = g.below(3) != 0;
                    let ns = g.below(4);
                    let mut sats = Vec::new();
                    for _ in 0..ns {
                        let sys = *g.pick(&[Sys::Gps, Sys::Glonass, Sys::Galileo]);
                        let sat = Sat::new(sys, g.range_i(1, 6) as u8);
                        sats.push(rand_satobs(&mut g, sat, 2.2e7, &mut ph_off, 0.0, true));
                    }
                    let b = MsmBlock { t, station_id, more, sats };
                    ep_in(&mut i, t);
                    i.t(station_id).b(more).t(b.sats.len());
                    for s in &b.sats {
                        sat_in(&mut i, s);
                    }
                    match a.push(b) {
                        Some(e) => epoch_out(&mut o, &e),
                        None => {
                            o.none();
                        }
                    }
                }
            }
            o.t(a.mixed_station_ids);
        }
        while let Some(e) = a.flush() {
            epoch_out(&mut o, &e);
        }
        o.t(a.mixed_station_ids);
        c.case("obs_assembler", &i, &o);
    }
    // Lot 3 : distance grossière MSM7 arrondie au plus près (deux signaux d'un satellite dont
    // les codes diffèrent de quelques mètres, balayés sur plus d'un pas de 293 m, et la limite
    // d'une milliseconde entière). Même format que obs_msm7.
    let mut g = Rng(0x0B5_3A7);
    let ms = C / 1e3;
    for k in 0..1200usize {
        let ecart = [-30.0, -8.0, 8.0, 30.0, -146.0, 146.0, 0.0][k % 7];
        let p1 = match k % 5 {
            0 => (g.range_i(67, 86) as f64) * ms + g.f64_in(0.02),
            1 => 21_234_000.0 + 0.37 * (k / 5) as f64,
            _ => 20_000_000.0 + g.f64_in(6_000_000.0).abs(),
        };
        let t = Epoch::from_gps(g.range_i(2300, 2450), (g.range_i(0, 604_799) as f64).round());
        let sig = |band: u8, attr: char, code: f64, f: f64, g: &mut Rng| ObsSignal {
            sig: Signal::new(band, attr),
            code: Some(code),
            phase: Some(code * f / C - g.range_i(0, 5000) as f64),
            doppler: if g.below(3) == 0 { Some(g.f64_in(4000.0)) } else { None },
            cnr: Some(45.0),
            lock_ms: Some(60_000),
            slip: false,
            half_cycle: false,
        };
        let mut sats = Vec::new();
        let nsat = g.range_i(1, 4);
        for q in 0..nsat {
            let off = if q == 0 { 0.0 } else { g.f64_in(3_000_000.0) };
            let (sys, b2, a2) = match g.below(4) {
                0 => (Sys::Galileo, 5u8, 'Q'),
                1 => (Sys::Glonass, 2u8, 'C'),
                _ => (Sys::Gps, 2u8, 'W'),
            };
            let ch = if sys == Sys::Glonass { Some(g.range_i(-7, 6) as i8) } else { None };
            let f1 = frequency(sys, 1, ch).unwrap_or(1_575.42e6);
            let f2 = frequency(sys, b2, ch).unwrap_or(1_227.60e6);
            let a1 = 'C';
            let p = p1 + off;
            sats.push(SatObs {
                sat: Sat::new(sys, (q as u8) + 3),
                glo_channel: ch,
                signals: vec![sig(1, a1, p, f1, &mut g), sig(b2, a2, p + ecart, f2, &mut g)],
            });
        }
        let e = EpochObs { t, station_id: 3, sats };
        let station = g.range_i(0, 4095) as u16;
        let fresh = g.below(2) == 0;
        let (mut i, mut o) = (W::new(), W::new());
        i.t(1);
        epoch_in(&mut i, &e);
        i.t(station).b(fresh);
        let mut enc = Msm7Encoder::new();
        let out = if fresh { encode_msm7(&e, station) } else { enc.encode(&e, station) };
        o.t(out.len());
        let ch: HashMap<Sat, i8> = HashMap::new();
        for p in &out {
            o.x(p);
            block_out(&mut o, decode(p, t, &ch));
        }
        for s in &e.sats {
            for x in &s.signals {
                match enc.phase_offset_cycles(s.sat, x.sig) {
                    Some(n) => o.t(n),
                    None => o.none(),
                };
            }
            let f = s.frequency(1);
            ofc(&mut o, f);
            o.b(e.sat(s.sat).is_some());
        }
        c.case("obs_msm7_proche", &i, &o);
    }
}
