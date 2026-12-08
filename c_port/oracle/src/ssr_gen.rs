//! Corpus de `ssr` : classement, tables de signaux, décodage, encodage, encodage découpé.

use crate::basic::{cfrom, ci, oci};
use crate::tok::{Corpus, Rng, W};
use gnss_codec::msm::Constellation;
use gnss_codec::sat::Signal;
use gnss_codec::ssr::*;
use std::io::Write;

pub fn kind_i(k: SsrKind) -> u8 {
    match k {
        SsrKind::Orbit => 0,
        SsrKind::Clock => 1,
        SsrKind::CodeBias => 2,
        SsrKind::OrbitClock => 3,
        SsrKind::Ura => 4,
        SsrKind::HighRateClock => 5,
        SsrKind::PhaseBias => 6,
        SsrKind::Vtec => 7,
    }
}
const KINDS: [SsrKind; 8] = [
    SsrKind::Orbit,
    SsrKind::Clock,
    SsrKind::CodeBias,
    SsrKind::OrbitClock,
    SsrKind::Ura,
    SsrKind::HighRateClock,
    SsrKind::PhaseBias,
    SsrKind::Vtec,
];

fn oc(i: i64) -> Option<Constellation> {
    if i < 0 {
        None
    } else {
        Some(cfrom(i as u64))
    }
}

fn sig_out(o: &mut W, s: Option<Signal>) {
    match s {
        Some(s) => o.t(s.band).t(s.attr as u32),
        None => o.none(),
    };
}

fn hdr_out(o: &mut W, h: &SsrHeader) {
    match h.format {
        SsrFormat::Rtcm => o.t(0).t(0),
        SsrFormat::Igs { version } => o.t(1).t(version),
    };
    o.t(kind_i(h.kind)).t(oci(h.constellation)).t(h.epoch_s).b(h.epoch_is_tod);
    o.t(h.update_interval).b(h.multiple_message).ob(h.regional_crs).t(h.iod_ssr);
    o.t(h.provider_id).t(h.solution_id).ob(h.dispersive_bias_consistency).ob(h.mw_consistency);
}

fn orbit_out(o: &mut W, x: &OrbitCorr) {
    o.t(x.prn).t(x.iod).ou(x.iod_extra.map(|v| v as u64));
    o.f(x.radial).f(x.along).f(x.cross).f(x.dot_radial).f(x.dot_along).f(x.dot_cross);
}
fn clock_out(o: &mut W, x: &ClockCorr) {
    o.t(x.prn).f(x.c0).f(x.c1).f(x.c2);
}

fn rows_out(o: &mut W, t: &[Vec<f64>]) {
    o.t(t.len());
    for r in t {
        o.t(r.len());
        for v in r {
            o.f(*v);
        }
    }
}

pub fn body_out(o: &mut W, b: &SsrBody) {
    o.t(kind_i(b.kind()));
    match b {
        SsrBody::Orbit(v) => {
            o.t(v.len());
            v.iter().for_each(|x| orbit_out(o, x));
        }
        SsrBody::Clock(v) => {
            o.t(v.len());
            v.iter().for_each(|x| clock_out(o, x));
        }
        SsrBody::OrbitClock(v) => {
            o.t(v.len());
            v.iter().for_each(|(a, c)| {
                orbit_out(o, a);
                clock_out(o, c);
            });
        }
        SsrBody::CodeBias(v) => {
            o.t(v.len());
            for e in v {
                o.t(e.prn).t(e.biases.len());
                for b in &e.biases {
                    o.t(b.indicator);
                    sig_out(o, b.signal);
                    o.f(b.bias);
                }
            }
        }
        SsrBody::PhaseBias(v) => {
            o.t(v.len());
            for e in v {
                o.t(e.prn).f(e.yaw_deg).f(e.yaw_rate_deg_s).t(e.biases.len());
                for b in &e.biases {
                    o.t(b.indicator);
                    sig_out(o, b.signal);
                    o.b(b.integer_indicator).t(b.wl_integer_indicator).t(b.discontinuity_counter).f(b.bias);
                }
            }
        }
        SsrBody::Ura(v) => {
            o.t(v.len());
            v.iter().for_each(|x| {
                o.t(x.prn).t(x.ura_raw).f(x.ura_m);
            });
        }
        SsrBody::HighRateClock(v) => {
            o.t(v.len());
            v.iter().for_each(|x| {
                o.t(x.prn).f(x.dclk);
            });
        }
        SsrBody::Vtec(v) => {
            o.f(v.quality_tecu).t(v.layers.len());
            for l in &v.layers {
                o.f(l.height_km).t(l.degree).t(l.order);
                rows_out(o, &l.cos);
                rows_out(o, &l.sin);
            }
        }
    }
}

fn msg_out(o: &mut W, m: &SsrMessage) {
    hdr_out(o, &m.header);
    body_out(o, &m.body);
}

fn err_out(o: &mut W, e: &SsrEncodeError) {
    o.t("E");
    match e {
        SsrEncodeError::Unsupported => o.t(0).none().f(0.0).t(0).t(0).t(0).t(0),
        SsrEncodeError::Header { field, value } => o.t(1).x(field.as_bytes()).f(*value).t(0).t(0).t(0).t(0),
        SsrEncodeError::OutOfRange { prn, field, value } => o.t(2).x(field.as_bytes()).f(*value).t(prn).t(0).t(0).t(0),
        SsrEncodeError::TooManySatellites { n, max } => o.t(3).none().f(0.0).t(0).t(n).t(max).t(0),
        SsrEncodeError::TooLong { prn, len } => o.t(4).none().f(0.0).t(prn).t(0).t(0).t(len),
    };
    o.ou(e.satellite().map(|v| v as u64));
    o.x(e.to_string().as_bytes());
}

fn enc_out(o: &mut W, r: &Result<Vec<u8>, SsrEncodeError>) {
    match r {
        Ok(v) => {
            o.x(v);
        }
        Err(e) => err_out(o, e),
    }
}

fn split_out(o: &mut W, s: &SsrEncoded) {
    o.t(s.payloads.len());
    for p in &s.payloads {
        o.x(p);
    }
    o.t(s.skipped.len());
    for e in &s.skipped {
        err_out(o, e);
    }
    match &s.error {
        Some(e) => err_out(o, e),
        None => {
            o.none();
        }
    }
    o.x(&s.frames());
    o.t(s.problems().count());
}

// ------------------------------------------------------------------------------------------
// Génération de messages.

thread_local! {
    /// Message « propre » : toutes les valeurs dans leur champ (décodage du message ré-encodé).
    static CLEAN: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
}
fn clean() -> bool {
    CLEAN.with(|c| c.get())
}

fn val(r: &mut Rng, lsb: f64, bits: u32) -> f64 {
    let lim = ((1i64 << (bits - 1)) - 1) as f64 * lsb;
    if clean() {
        return match r.below(10) {
            0 => lim,
            1 => -lim,
            _ => r.f64_in(lim),
        };
    }
    match r.below(30) {
        0 => r.f64_any(),
        1 => lim,
        2 => -lim,
        3 => lim + lsb * 0.6,
        4 => -lim - lsb * 0.6,
        5 => lim + lsb * 0.4,
        _ => r.f64_in(lim * 0.5),
    }
}

fn prn(r: &mut Rng, c: Option<Constellation>) -> u8 {
    match r.below(if clean() { 1_000_000 } else { 12 }) {
        0 => *r.pick(&[0u8, 15, 16, 19, 20, 21, 31, 32, 63, 64, 82, 83, 255]),
        _ => match c {
            Some(Constellation::Sbas) => 120 + r.below(39) as u8,
            Some(Constellation::Qzss) => 1 + r.below(10) as u8,
            Some(Constellation::Glonass) => 1 + r.below(24) as u8,
            _ => 1 + r.below(36) as u8,
        },
    }
}

fn rsig(r: &mut Rng, c: Option<Constellation>) -> Option<Signal> {
    match r.below(4) {
        0 => None,
        1 => Some(Signal::new(r.below(10) as u8, *r.pick(&['C', 'W', 'Q', 'X', 'I', 'Z', 'é']))),
        _ => {
            let c = c.unwrap_or(Constellation::Gps);
            let i = r.below(26) as u8;
            if r.chance(1, 2) {
                rtcm_signal(c, i)
            } else {
                igs_signal(c, i)
            }
        }
    }
}

fn nbias(r: &mut Rng) -> usize {
    match r.below(15) {
        0 => 31,
        1 => if clean() { 31 } else { 32 },
        2 => 0,
        _ => 1 + r.below(4) as usize,
    }
}

fn orbit(r: &mut Rng, c: Option<Constellation>) -> OrbitCorr {
    OrbitCorr {
        prn: prn(r, c),
        iod: match r.below(if clean() { 1_000_000 } else { 10 }) {
            0 => *r.pick(&[255u32, 256, 511, 512, 1023, 1024, u32::MAX]),
            _ => r.below(256) as u32,
        },
        iod_extra: match r.below(4) {
            0 => None,
            1 if !clean() => Some(*r.pick(&[0u32, 0xFF_FFFF, 0x100_0000, u32::MAX])),
            _ => Some(r.below(1 << 24) as u32),
        },
        radial: val(r, 1e-4, 22),
        along: val(r, 4e-4, 20),
        cross: val(r, 4e-4, 20),
        dot_radial: val(r, 1e-6, 21),
        dot_along: val(r, 4e-6, 19),
        dot_cross: val(r, 4e-6, 19),
    }
}

fn clock(r: &mut Rng, p: u8) -> ClockCorr {
    ClockCorr { prn: p, c0: val(r, 1e-4, 22), c1: val(r, 1e-6, 21), c2: val(r, 2e-8, 27) }
}

fn rows(r: &mut Rng, n: usize, m: usize) -> Vec<Vec<f64>> {
    let (nr, nc) = match r.below(if clean() { 1_000_000 } else { 6 }) {
        0 => (r.below(n as u64 + 3) as usize, r.below(m as u64 + 3) as usize),
        _ => (n + 1, m + 1),
    };
    (0..nr)
        .map(|_| {
            let k = if bad(r, 10) { r.below(nc as u64 + 1) as usize } else { nc };
            (0..k).map(|_| val(r, 0.005, 16)).collect()
        })
        .collect()
}

fn vtec(r: &mut Rng) -> Vtec {
    let nl = match r.below(if clean() { 1_000_000 } else { 10 }) {
        0 => *r.pick(&[0usize, 5]),
        _ => 1 + r.below(4) as usize,
    };
    let layers = (0..nl)
        .map(|_| {
            let degree = if bad(r, 10) { *r.pick(&[0u8, 17, 255]) } else { let m = if r.chance(1, 5) { 16 } else { 4 };
                1 + r.below(m) as u8
            };
            let order = if bad(r, 10) { *r.pick(&[0u8, 17, 16]) } else { 1 + r.below(degree.clamp(1, 16) as u64) as u8 };
            let (n, m) = (degree.min(18) as usize, order.min(18) as usize);
            VtecLayer {
                height_km: match r.below(if clean() { 1_000_000 } else { 8 }) {
                    0 => *r.pick(&[-5.1, -4.9, 2550.0, 2554.9, 2555.0, f64::NAN, f64::INFINITY]),
                    _ => r.below(256) as f64 * 10.0 + r.f64_in(4.0),
                },
                degree,
                order,
                cos: rows(r, n, m),
                sin: rows(r, n, m),
            }
        })
        .collect();
    Vtec {
        quality_tecu: match r.below(if clean() { 1_000_000 } else { 6 }) {
            0 => r.f64_any(),
            _ => r.below(600) as f64 * 0.05,
        },
        layers,
    }
}

fn nsat(r: &mut Rng) -> usize {
    match r.below(20) {
        0 => 0,
        1 => *r.pick(&[15usize, 16, 63, 64]),
        2 => 20 + r.below(40) as usize,
        _ => 1 + r.below(6) as usize,
    }
}

pub fn gen_msg(r: &mut Rng, big: bool) -> SsrMessage {
    let cl = r.chance(1, 2);
    CLEAN.with(|c| c.set(cl));
    let m = gen_msg_inner(r, big);
    CLEAN.with(|c| c.set(false));
    m
}

fn bad(r: &mut Rng, n: u64) -> bool {
    !clean() && r.chance(1, n)
}

fn gen_msg_inner(r: &mut Rng, big: bool) -> SsrMessage {
    let format = if r.chance(1, 2) {
        SsrFormat::Rtcm
    } else {
        SsrFormat::Igs { version: if bad(r, 8) { *r.pick(&[0u8, 7, 8, 255]) } else { 1 } }
    };
    let c = match r.below(12) {
        0 => None,
        1 => Some(Constellation::Navic),
        _ => Some(cfrom(r.below(6))),
    };
    let kind = *r.pick(&KINDS);
    let n = if big { 20 + r.below(50) as usize } else { nsat(r) };
    let body = match kind {
        SsrKind::Orbit => SsrBody::Orbit((0..n).map(|_| orbit(r, c)).collect()),
        SsrKind::Clock => SsrBody::Clock((0..n).map(|_| {
            let p = prn(r, c);
            clock(r, p)
        }).collect()),
        SsrKind::OrbitClock => SsrBody::OrbitClock(
            (0..n)
                .map(|_| {
                    let o = orbit(r, c);
                    let p = if r.chance(1, 10) { prn(r, c) } else { o.prn };
                    (o, clock(r, p))
                })
                .collect(),
        ),
        SsrKind::CodeBias => SsrBody::CodeBias(
            (0..n)
                .map(|_| CodeBiasEntry {
                    prn: prn(r, c),
                    biases: (0..if big { 5 + r.below(27) as usize } else { nbias(r) })
                        .map(|_| CodeBias {
                            indicator: if bad(r, 10) { 31 + r.below(10) as u8 } else { r.below(20) as u8 },
                            signal: rsig(r, c),
                            bias: val(r, 0.01, 14),
                        })
                        .collect(),
                })
                .collect(),
        ),
        SsrKind::PhaseBias => SsrBody::PhaseBias(
            (0..n)
                .map(|_| PhaseBiasEntry {
                    prn: prn(r, c),
                    yaw_deg: match r.below(8) {
                        0 => r.f64_any(),
                        1 => *r.pick(&[-0.0, 359.99, 360.0, -360.0, 720.5, -0.35, 0.35]),
                        _ => r.f64_in(360.0) + 360.0 * 0.5,
                    },
                    yaw_rate_deg_s: val(r, 180.0 / 8192.0, 8),
                    biases: (0..if big { 5 + r.below(27) as usize } else { nbias(r) })
                        .map(|_| PhaseBias {
                            indicator: if bad(r, 10) { 31 + r.below(10) as u8 } else { r.below(20) as u8 },
                            signal: rsig(r, c),
                            integer_indicator: r.chance(1, 2),
                            wl_integer_indicator: if bad(r, 10) { 4 + r.below(10) as u8 } else { r.below(4) as u8 },
                            discontinuity_counter: r.next() as u8,
                            bias: val(r, 1e-4, 20),
                        })
                        .collect(),
                })
                .collect(),
        ),
        SsrKind::Ura => SsrBody::Ura(
            (0..n)
                .map(|_| {
                    let raw = if bad(r, 10) { 64 + r.below(192) as u8 } else { r.below(64) as u8 };
                    UraEntry { prn: prn(r, c), ura_raw: raw, ura_m: r.f64_any() }
                })
                .collect(),
        ),
        SsrKind::HighRateClock => SsrBody::HighRateClock(
            (0..n).map(|_| HighRateClock { prn: prn(r, c), dclk: val(r, 1e-4, 22) }).collect(),
        ),
        SsrKind::Vtec => SsrBody::Vtec(vtec(r)),
    };
    let hk = if r.chance(1, 10) { *r.pick(&KINDS) } else { kind };
    let header = SsrHeader {
        format,
        kind: hk,
        constellation: c,
        epoch_s: match r.below(if clean() { 1_000_000 } else { 10 }) {
            0 => *r.pick(&[86_399u32, 131_071, 131_072, 604_799, 1_048_575, 1_048_576, u32::MAX]),
            _ => r.below(131_072) as u32,
        },
        epoch_is_tod: r.chance(1, 2),
        update_interval: if bad(r, 10) { 16 + r.below(240) as u8 } else { r.below(16) as u8 },
        multiple_message: r.chance(1, 2),
        regional_crs: if r.chance(1, 2) { Some(r.chance(1, 2)) } else { None },
        iod_ssr: if bad(r, 10) { 16 + r.below(240) as u8 } else { r.below(16) as u8 },
        provider_id: r.next() as u16,
        solution_id: if bad(r, 10) { 16 + r.below(240) as u8 } else { r.below(16) as u8 },
        dispersive_bias_consistency: if r.chance(1, 2) { Some(r.chance(1, 2)) } else { None },
        mw_consistency: if r.chance(1, 2) { Some(r.chance(1, 2)) } else { None },
    };
    SsrMessage { header, body }
}

fn decode_cases<O: Write>(c: &mut Corpus<O>, r: &mut Rng, p: &[u8], all_cuts: bool) {
    let mut payload = p.to_vec();
    if r.chance(1, 4) && !payload.is_empty() {
        let b = r.below(payload.len() as u64 * 8) as usize;
        payload[b / 8] ^= 0x80 >> (b % 8);
    }
    let cuts: Vec<usize> = if all_cuts {
        (0..=payload.len()).collect()
    } else if r.chance(1, 5) && !payload.is_empty() {
        vec![payload.len(), r.below(payload.len() as u64) as usize]
    } else {
        vec![payload.len()]
    };
    for cut in cuts {
        let pl = &payload[..cut];
        let mut o = W::new();
        match decode_ssr(pl) {
            Some(m) => msg_out(&mut o, &m),
            None => {
                o.none();
            }
        }
        c.case("decode_ssr", W::new().x(pl), &o);
        let mut o = W::new();
        match decode_igs_ssr_header(pl) {
            Some(h) => {
                o.t(h.version).t(h.subtype).t(oci(h.constellation)).t(kind_i(h.kind)).t(h.epoch_s);
                o.t(h.update_interval).b(h.multiple_message).ob(h.regional_crs).t(h.iod_ssr);
                o.t(h.provider_id).t(h.solution_id).ob(h.dispersive_bias_consistency);
                o.ob(h.mw_consistency).ou(h.n_satellites.map(|v| v as u64));
            }
            None => {
                o.none();
            }
        }
        c.case("decode_igs_ssr_header", W::new().x(pl), &o);
    }
}

fn msg_cases<O: Write>(c: &mut Corpus<O>, r: &mut Rng, m: &SsrMessage, k: usize) {
    let mut i = W::new();
    msg_out(&mut i, m);
    let er = encode_ssr_rtcm(m);
    let mut o = W::new();
    enc_out(&mut o, &er);
    c.case("encode_ssr_rtcm", &i, &o);
    let ei = encode_ssr_igs(m);
    let mut o = W::new();
    enc_out(&mut o, &ei);
    c.case("encode_ssr_igs", &i, &o);
    let mut o = W::new();
    split_out(&mut o, &encode_ssr_rtcm_split(m));
    c.case("encode_ssr_rtcm_split", &i, &o);
    let mut o = W::new();
    split_out(&mut o, &encode_ssr_igs_split(m));
    c.case("encode_ssr_igs_split", &i, &o);
    // Sélection, satellite d'indice i, nombre, type.
    let n = m.body.n_satellites();
    let idx: Vec<usize> = (0..r.below(6)).map(|_| r.below(n as u64 + 3) as usize).collect();
    let mut si = i.clone();
    si.t(idx.len());
    for j in &idx {
        si.t(j);
    }
    let mut o = W::new();
    body_out(&mut o, &m.body.select(&idx));
    c.case("body_select", &si, &o);
    let j = r.below(n as u64 + 2) as usize;
    let mut pi = i.clone();
    pi.t(j);
    let mut o = W::new();
    o.ou(m.body.prn_at(j).map(|v| v as u64)).t(m.body.n_satellites()).t(kind_i(m.body.kind()));
    o.f(m.header.update_interval_s());
    c.case("body_info", &pi, &o);
    for p in [er, ei].into_iter().flatten() {
        decode_cases(c, r, &p, k % 50 == 0);
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(13);
    for t in (1000u16..=1300).chain([0, 4076, 4095, 65535]) {
        let mut o = W::new();
        match rtcm_ssr_kind(t) {
            Some((cc, k)) => o.t(oci(cc)).t(kind_i(k)),
            None => o.none(),
        };
        c.case("rtcm_ssr_kind", W::new().t(t), &o);
    }
    for ci_ in -1i64..7 {
        for k in KINDS {
            let mut o = W::new();
            o.ou(rtcm_ssr_msg(oc(ci_), k).map(|v| v as u64));
            c.case("rtcm_ssr_msg", W::new().t(ci_).t(kind_i(k)), &o);
            let mut o = W::new();
            o.ou(igs_ssr_subtype(oc(ci_), k).map(|v| v as u64));
            c.case("igs_ssr_subtype", W::new().t(ci_).t(kind_i(k)), &o);
        }
    }
    for s in 0u8..=255 {
        let mut o = W::new();
        match igs_ssr_kind(s) {
            Some((cc, k)) => o.t(oci(cc)).t(kind_i(k)),
            None => o.none(),
        };
        c.case("igs_ssr_kind", W::new().t(s), &o);
        c.case("update_interval_s", W::new().t(s), W::new().f(update_interval_s(s)));
        c.case("ssr_ura_m", W::new().t(s), W::new().f(ssr_ura_m(s)));
    }
    for k in 0..3000 {
        let x = match k % 4 {
            0 => r.f64_any(),
            1 => update_interval_s(r.below(16) as u8) + r.f64_in(100.0),
            2 => ssr_ura_m(r.below(64) as u8),
            _ => r.f64_in(6.0),
        };
        c.case("update_interval_index", W::new().f(x), W::new().t(update_interval_index(x)));
        c.case("ssr_ura_index", W::new().f(x), W::new().t(ssr_ura_index(x)));
    }
    for k in 0..7u64 {
        let cc = cfrom(k);
        for ind in (0u8..=40).chain([255]) {
            let mut o = W::new();
            sig_out(&mut o, rtcm_signal(cc, ind));
            c.case("rtcm_signal", W::new().t(k).t(ind), &o);
            let mut o = W::new();
            sig_out(&mut o, igs_signal(cc, ind));
            c.case("igs_signal", W::new().t(k).t(ind), &o);
        }
        for _ in 0..150 {
            let s = rsig(&mut r, Some(cc)).unwrap_or(Signal::new(1, 'C'));
            let mut o = W::new();
            o.ou(rtcm_signal_indicator(cc, s).map(|v| v as u64));
            c.case("rtcm_signal_indicator", W::new().t(ci(cc)).t(s.band).t(s.attr as u32), &o);
            let mut o = W::new();
            o.ou(igs_signal_indicator(cc, s).map(|v| v as u64));
            c.case("igs_signal_indicator", W::new().t(ci(cc)).t(s.band).t(s.attr as u32), &o);
        }
    }
    // Échantillons publics QZSS (JAXA).
    for h in [
        "4de1515d03000000897401513ffe3f003d50000900010fffb26ba01086000040028280007ffff27ffe10eff3",
        "4df1515d0600000117f4f780000000000007fdaa0800000000000072",
        "4e21515d0600000112c698",
        "4e31515d0600000110000006000000f1",
    ] {
        let raw: Vec<u8> = (0..h.len()).step_by(2).map(|i| u8::from_str_radix(&h[i..i + 2], 16).unwrap()).collect();
        decode_cases(c, &mut r, &raw, true);
    }
    for k in 0..6000 {
        let m = gen_msg(&mut r, k % 10 == 9);
        msg_cases(c, &mut r, &m, k);
    }
    // Charges quelconques portant un numéro SSR.
    for _ in 0..3000 {
        let n = r.below(80) as usize;
        let mut p = r.bytes(n);
        if p.len() >= 2 {
            let t = if r.chance(1, 3) {
                4076
            } else {
                *r.pick(&[1057u16, 1058, 1059, 1060, 1061, 1062, 1063, 1066, 1240, 1246, 1250, 1252, 1258, 1263, 1264, 1265, 1270, 1271])
            };
            p[0] = (t >> 4) as u8;
            p[1] = (p[1] & 0x0F) | ((t & 0x0F) << 4) as u8;
        }
        decode_cases(c, &mut r, &p, false);
    }
}
