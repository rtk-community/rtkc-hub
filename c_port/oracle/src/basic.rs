//! Corpus des modules bits, frame, nmea, geo, time, sat, msm, station, classify, eph, crs.

use crate::tok::{Corpus, Rng, W};
use gnss_codec::bits::{BitReader, BitWriter};
use gnss_codec::classify::{family, Family};
use gnss_codec::crs::{crs_family, decode_crs, encode_service_crs, CrsFamily};
use gnss_codec::eph::{ephemeris_id, is_ephemeris, validity_s};
use gnss_codec::frame::{crc24q, encode_frame, msg_type, try_encode_frame, Frame, FrameError, Framer};
use gnss_codec::geo::{ecef_distance, ecef_to_llh, enu_delta, haversine_km, llh_to_ecef, Ecef, Llh};
use gnss_codec::msm::{decode_msm_header, msm_kind, signal_band, Constellation, MsmEpoch};
use gnss_codec::nmea::{build_gga, build_gga_full, parse_gga, GgaFields};
use gnss_codec::sat::{frequency, sys_from_letter, sys_letter, wavelength, Sat, Signal};
use gnss_codec::station::*;
use gnss_codec::time::{gps_tow_ms, gps_utc_leap_s, gps_week, latency_ms, set_signal_leaps};
use std::io::Write;

pub fn ci(c: Constellation) -> i64 {
    Constellation::all().iter().position(|x| *x == c).unwrap() as i64
}
pub fn oci(c: Option<Constellation>) -> i64 {
    c.map(ci).unwrap_or(-1)
}
pub fn cfrom(i: u64) -> Constellation {
    Constellation::all()[(i % 7) as usize]
}

fn bits_n(r: &mut Rng) -> usize {
    match r.below(6) {
        0 => *r.pick(&[0usize, 1, 7, 8, 9, 63, 64, 65, 70, 1000]),
        _ => r.below(40) as usize,
    }
}

pub fn bits<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(1);
    for _ in 0..4000 {
        let len = r.below(14) as usize;
        let data = r.bytes(len);
        let mut inp = W::new();
        inp.x(&data);
        let mut out = W::new();
        let mut br = BitReader::new(&data);
        for _ in 0..r.below(14) {
            match r.below(7) {
                0 => {
                    let n = bits_n(&mut r);
                    inp.t("u").t(n);
                    out.ou(br.u(n));
                }
                1 => {
                    let n = bits_n(&mut r);
                    inp.t("i").t(n);
                    match br.i(n) {
                        Some(v) => out.t(v),
                        None => out.none(),
                    };
                }
                2 => {
                    inp.t("b");
                    out.ob(br.bool());
                }
                3 => {
                    let n = r.below(120) as usize;
                    inp.t("s").t(n);
                    out.b(br.skip(n).is_some());
                }
                4 => {
                    let n = r.below(8) as usize;
                    inp.t("y").t(n);
                    match br.bytes(n) {
                        Some(v) => out.x(&v),
                        None => out.none(),
                    };
                }
                5 => {
                    inp.t("p");
                    out.t(br.pos());
                }
                _ => {
                    inp.t("r");
                    out.t(br.remaining());
                }
            }
            out.t(br.pos());
        }
        c.case("br", &inp, &out);
    }
    for _ in 0..4000 {
        let mut inp = W::new();
        let mut w = BitWriter::new();
        for _ in 0..r.below(12) {
            let n = (bits_n(&mut r)).min(64);
            match r.below(3) {
                0 => {
                    let v = if r.chance(1, 2) { r.next() } else { r.below(1 << 12) };
                    inp.t("u").t(v).t(n);
                    w.u(v, n);
                }
                1 => {
                    let v = match r.below(4) {
                        0 => *r.pick(&[i64::MIN, i64::MAX, -1, 0, 1]),
                        1 => r.next() as i64,
                        _ => r.range_i(-5000, 5000),
                    };
                    inp.t("i").t(v).t(n);
                    w.i(v, n);
                }
                _ => {
                    let b = r.chance(1, 2);
                    inp.t("b").b(b);
                    w.bool(b);
                }
            }
        }
        let mut out = W::new();
        out.t(w.len_bits());
        out.x(&w.into_bytes());
        c.case("bw", &inp, &out);
    }
}

fn frame_out(out: &mut W, res: Result<Vec<u8>, FrameError>) {
    match res {
        Ok(v) => out.x(&v),
        Err(FrameError::PayloadTooLong(n)) => out.t("E").t(n),
    };
}

pub fn frame<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(2);
    let mut lens: Vec<usize> = vec![0, 1, 2, 3, 5, 6, 7, 100, 1022, 1023, 1024, 1025, 2047, 3000];
    for _ in 0..300 {
        lens.push(r.below(1100) as usize);
    }
    for (k, &n) in lens.iter().enumerate() {
        let data = if k == 3 { b"123456789".to_vec() } else { r.bytes(n) };
        c.case("crc", W::new().x(&data), W::new().t(crc24q(&data)));
        let mut o = W::new();
        frame_out(&mut o, try_encode_frame(&data));
        c.case("try_encode_frame", W::new().x(&data), &o);
        c.case("encode_frame", W::new().x(&data), W::new().x(&encode_frame(&data)));
    }
    for _ in 0..500 {
        let n = r.below(5) as usize;
        let d = r.bytes(n);
        c.case("msg_type", W::new().x(&d), W::new().t(msg_type(&d)));
    }
    for k in 0..800 {
        let raw = if k % 2 == 0 {
            let n = r.below(14) as usize;
            r.bytes(n)
        } else {
            let n = r.below(40) as usize;
            encode_frame(&r.bytes(n))
        };
        let f = Frame { raw: raw.clone() };
        let mut o = W::new();
        o.x(f.payload()).t(f.msg_type()).t(f.len()).b(f.is_empty());
        c.case("frame_payload", W::new().x(&raw), &o);
    }
}

/// Flux mêlant trames valides, octets parasites, faux préambules, trames tronquées ou à CRC
/// faux.
fn stream(r: &mut Rng, nparts: usize) -> Vec<u8> {
    let mut s = Vec::new();
    for _ in 0..nparts {
        match r.below(8) {
            0 | 1 | 2 => {
                let n = if r.chance(1, 20) { 1023 } else { r.below(300) as usize };
                let mut p = r.bytes(n);
                if r.chance(1, 3) {
                    for b in p.iter_mut().step_by(7) {
                        *b = 0xD3;
                    }
                }
                s.extend(encode_frame(&p));
            }
            3 => {
                let n = r.below(200) as usize;
                s.extend(r.bytes(n));
            }
            4 => {
                // Faux préambule à grande longueur.
                s.extend([0xD3, r.next() as u8 | 0x01, r.next() as u8]);
            }
            5 => {
                let n = r.below(100) as usize;
                let mut f = encode_frame(&r.bytes(n));
                let k = r.below(f.len() as u64) as usize;
                f[k] ^= 1 << r.below(8);
                s.extend(f);
            }
            6 => {
                let n = r.below(100) as usize;
                let f = encode_frame(&r.bytes(n));
                let k = r.below(f.len() as u64) as usize;
                s.extend(&f[..k]);
            }
            _ => s.extend(std::iter::repeat_n(0xD3u8, r.below(20) as usize)),
        }
    }
    s
}

fn framer_case<O: Write>(c: &mut Corpus<O>, r: &mut Rng, data: &[u8], max_chunk: usize) {
    let mut inp = W::new();
    let mut out = W::new();
    let mut f = Framer::new();
    let counters = |out: &mut W, f: &Framer| {
        out.t(f.discarded).t(f.crc_errors);
    };
    let mut pos = 0;
    while pos < data.len() {
        let n = (1 + r.below(max_chunk as u64) as usize).min(data.len() - pos);
        let chunk = &data[pos..pos + n];
        pos += n;
        inp.t("P").x(chunk);
        f.push(chunk);
        counters(&mut out, &f);
        match r.below(4) {
            0 => {
                inp.t("N");
                match f.next_frame() {
                    Some(fr) => out.x(&fr.raw),
                    None => out.none(),
                };
                counters(&mut out, &f);
            }
            1 | 2 => {
                inp.t("D");
                let v = f.drain_frames();
                out.t(v.len());
                for fr in v {
                    out.x(&fr.raw);
                }
                counters(&mut out, &f);
            }
            _ => {}
        }
    }
    inp.t("D");
    let v = f.drain_frames();
    out.t(v.len());
    for fr in v {
        out.x(&fr.raw);
    }
    counters(&mut out, &f);
    c.case("framer", &inp, &out);
}

pub fn framer<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(3);
    for k in 0..400 {
        let parts = 1 + r.below(if k < 300 { 30 } else { 200 }) as usize;
        let s = stream(&mut r, parts);
        let max_chunk = *r.pick(&[1usize, 3, 50, 733, 5000, 100_000]);
        framer_case(c, &mut r, &s, max_chunk);
    }
    // Grosse poussée d'un coup (> 64 Kio en attente) et flux non RTCM borné.
    let mut big = Vec::new();
    for k in 0..400u32 {
        let mut p = vec![0x43, 0x50, (k >> 8) as u8, k as u8];
        p.extend_from_slice(&[0xD3; 600]);
        big.extend(encode_frame(&p));
    }
    framer_case(c, &mut r, &big, big.len());
    framer_case(c, &mut r, &vec![0x55u8; 300 * 1024], 300 * 1024);
    let mixed = stream(&mut r, 2000);
    framer_case(c, &mut r, &mixed, mixed.len());
    framer_case(c, &mut r, &[], 1);
}

// ------------------------------------------------------------------------------------------

fn gga_string(r: &mut Rng) -> String {
    const PIECES: &[&str] = &[
        "4807.038", "01131.000", "9000.000", "18000.000", "4875.000", "01199.000", "48inf",
        "011NaN", "481e99", "-807.038", "+807.038", "4807", "48", "4.", "..", "48..1", "4807.0.3",
        "1é07.038", "0113é.000", "", ".5", "0000.000", "8959.9999999", "17959.99999", "1",
        "12345678901234567890.5", "4807.038 ",
    ];
    const NUMS: &[&str] = &[
        "1", "4", "08", "+5", "-0", "256", "255", "", "abc", "12", "0", "1e2", "٣",
    ];
    const FLOATS: &[&str] = &[
        "0.9", "545.4", "nan", "inf", "-inf", "Infinity", "-NaN", "1e3", ".5", "5.", ".", "1_0",
        "0x10", " 1", "", "+.5e-3", "1e", "1e+", "-0.0", "1E400", "9.9",
    ];
    let lat = *r.pick(PIECES);
    let lon = *r.pick(PIECES);
    let ns = *r.pick(&["N", "S", "", "s", "SS"]);
    let ew = *r.pick(&["E", "W", "", "w"]);
    let talker = *r.pick(&["GPGGA", "GNGGA", "GAGGA", "GGA", "GPGGB", "GPRMC", "gpgga", "XGGA"]);
    let q = *r.pick(NUMS);
    let ns_ = *r.pick(NUMS);
    let hdop = *r.pick(FLOATS);
    let alt = *r.pick(FLOATS);
    let mut fields = vec![
        talker.to_string(),
        "123519".into(),
        lat.into(),
        ns.into(),
        lon.into(),
        ew.into(),
        q.into(),
        ns_.into(),
        hdop.into(),
        alt.into(),
        "M".into(),
        "46.9".into(),
        "M".into(),
        "".into(),
        "".into(),
    ];
    let cut = r.below(4);
    if cut == 0 {
        let k = r.below(fields.len() as u64) as usize;
        fields.truncate(k);
    } else if cut == 1 {
        fields.push("extra".into());
    }
    let body = fields.join(",");
    let cs = body.bytes().fold(0u8, |a, b| a ^ b);
    let tail = match r.below(12) {
        0 => String::new(),
        1 => format!("*{cs:02x}"),
        2 => format!("*{:02X}", cs ^ 1),
        3 => format!("*{:X}", cs & 0x0F),
        4 => format!("*+{:X}", cs & 0x0F),
        5 => "*".into(),
        6 => "*é".into(),
        7 => format!("*{cs:02X}*{cs:02X}"),
        8 => format!("*{cs:02X}ZZ"),
        9 => "*G0".into(),
        _ => format!("*{cs:02X}"),
    };
    let lead = *r.pick(&["", "", " ", "\t", "\u{A0}", "\u{3000}", "\u{200B}", "\u{85}", "\n"]);
    let trail = *r.pick(&["", "\r\n", "\r\n", " ", "\u{2028}", "\u{FEFF}", "\u{1680}"]);
    let dollar = if r.chance(1, 15) { "" } else { "$" };
    format!("{lead}{dollar}{body}{tail}{trail}")
}

pub fn nmea<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(4);
    let lats: [f64; 16] = [
        43.949317,
        -4.805528,
        43.9999999999,
        -4.9999999999,
        90.0,
        -90.0,
        180.0,
        0.0,
        -0.0,
        59.999999999,
        1e10,
        1e300,
        f64::NAN,
        f64::INFINITY,
        f64::NEG_INFINITY,
        4.29e9,
    ];
    let secs: [f64; 12] = [
        0.0, 3.0, 9.995, 59.999, 59.995, 1.125, -1.0, -0.001, 1e20, f64::NAN, f64::INFINITY,
        123.456,
    ];
    let pick_f = |r: &mut Rng, pool: &[f64]| -> f64 {
        if r.chance(1, 2) {
            *r.pick(pool)
        } else {
            r.f64_any()
        }
    };
    for _ in 0..3000 {
        let lat = pick_f(&mut r, &lats);
        let lon = pick_f(&mut r, &lats);
        let alt = pick_f(&mut r, &secs);
        let h = *r.pick(&[0u32, 9, 23, 99, 100, 12345, u32::MAX]);
        let m = *r.pick(&[0u32, 5, 59, 60, 1000, u32::MAX]);
        let s = pick_f(&mut r, &secs);
        let mut inp = W::new();
        inp.f(lat).f(lon).f(alt).t(h).t(m).f(s);
        let line = build_gga(lat, lon, alt, (h, m, s));
        c.case("build_gga", &inp, W::new().x(line.as_bytes()));
        // Relecture de la phrase construite.
        let mut o = W::new();
        gga_out(&mut o, &line);
        c.case("parse_gga", W::new().x(line.as_bytes()), &o);

        let g = GgaFields {
            lat,
            lon,
            alt_m: alt,
            utc_hms: (h, m, s),
            quality: r.next() as u8,
            nsats: *r.pick(&[0u8, 5, 12, 99, 100, 255]),
            hdop: pick_f(&mut r, &secs),
            diff_age_s: if r.chance(1, 2) { Some(pick_f(&mut r, &secs)) } else { None },
        };
        let mut inp = W::new();
        inp.f(g.lat).f(g.lon).f(g.alt_m).t(h).t(m).f(s).t(g.quality).t(g.nsats).f(g.hdop).of(g.diff_age_s);
        c.case("build_gga_full", &inp, W::new().x(build_gga_full(&g).as_bytes()));
    }
    let fixed = [
        "$GPGGA,123519,4807.038,N,01131.000,E,4,08,0.9,545.4,M,46.9,M,,*42",
        "$GPGGA,123519,4807.038,N,01131.000,E,4,08,0.9,545.4,M,46.9,M,,*00",
        "",
        "$",
        "$*",
        "$GPGGA",
        "   ",
    ];
    for line in fixed {
        let mut o = W::new();
        gga_out(&mut o, line);
        c.case("parse_gga", W::new().x(line.as_bytes()), &o);
    }
    for _ in 0..8000 {
        let line = gga_string(&mut r);
        let mut o = W::new();
        gga_out(&mut o, &line);
        c.case("parse_gga", W::new().x(line.as_bytes()), &o);
    }
}

fn gga_out(o: &mut W, line: &str) {
    match parse_gga(line) {
        None => o.none(),
        Some(g) => o.f(g.lat).f(g.lon).t(g.quality).t(g.satellites).of(g.hdop).of(g.alt_m),
    };
}

// ------------------------------------------------------------------------------------------

pub fn geo<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(5);
    let special = [0.0, -0.0, 90.0, -90.0, 180.0, -180.0, f64::NAN, f64::INFINITY, 1e7, 6378137.0];
    for k in 0..3000 {
        let llh = if k % 5 == 0 {
            Llh { lat: *r.pick(&special), lon: *r.pick(&special), h: *r.pick(&special) }
        } else if k % 5 == 1 {
            Llh { lat: r.f64_any(), lon: r.f64_any(), h: r.f64_any() }
        } else {
            Llh { lat: r.f64_in(90.0), lon: r.f64_in(180.0), h: r.f64_in(10_000.0) }
        };
        let e = llh_to_ecef(llh);
        c.case("llh_to_ecef", W::new().f(llh.lat).f(llh.lon).f(llh.h), W::new().fc(e.x).fc(e.y).fc(e.z));
        let p = if k % 7 == 0 {
            Ecef { x: r.f64_any(), y: r.f64_any(), z: r.f64_any() }
        } else if k % 7 == 1 {
            Ecef { x: *r.pick(&special), y: *r.pick(&special), z: *r.pick(&special) }
        } else {
            e
        };
        let l = ecef_to_llh(p);
        c.case("ecef_to_llh", W::new().f(p.x).f(p.y).f(p.z), W::new().fc(l.lat).fc(l.lon).fc(l.h));
        let q = if k % 3 == 0 {
            Ecef { x: r.f64_any(), y: r.f64_any(), z: r.f64_any() }
        } else {
            Ecef { x: p.x + r.f64_in(100.0), y: p.y + r.f64_in(100.0), z: p.z + r.f64_in(100.0) }
        };
        let mut i = W::new();
        i.f(p.x).f(p.y).f(p.z).f(q.x).f(q.y).f(q.z);
        c.case("ecef_distance", &i, W::new().fc(ecef_distance(p, q)));
        let (de, dn, du) = enu_delta(p, q);
        c.case("enu_delta", &i, W::new().fc(de).fc(dn).fc(du));
        let (a, b, cc, d) = if k % 4 == 0 {
            (r.f64_any(), r.f64_any(), r.f64_any(), r.f64_any())
        } else {
            (r.f64_in(90.0), r.f64_in(180.0), r.f64_in(90.0), r.f64_in(180.0))
        };
        c.case("haversine_km", W::new().f(a).f(b).f(cc).f(d), W::new().fc(haversine_km(a, b, cc, d)));
        let x = r.f64_any();
        c.case("to_degrees", W::new().f(x), W::new().fc(x.to_degrees()));
        c.case("to_radians", W::new().f(x), W::new().fc(x.to_radians()));
    }
}

// ------------------------------------------------------------------------------------------

pub fn time<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(6);
    const NOW: i64 = 1_793_437_200_000;
    let extremes = [i64::MIN, i64::MIN + 1, -1, 0, 1, i64::MAX, i64::MAX - 1, 315_964_800_000, NOW];
    let tables: Vec<Vec<(i64, i64)>> = vec![
        vec![],
        vec![(2_208_988_800, 19)],
        vec![(2_208_988_800, 19), (1_483_228_800, 18), (2_208_988_800, 17)],
        vec![(-5, -3), (i64::MIN, i64::MAX), (i64::MAX, i64::MIN)],
        vec![(1_793_437_200, 20), (1_793_437_199, 21), (1_793_437_201, 22)],
    ];
    for t in &tables {
        let mut inp = W::new();
        inp.t(t.len());
        for (a, b) in t {
            inp.t(a).t(b);
        }
        set_signal_leaps(t);
        c.case("set_leaps", &inp, &W::new());
        for k in 0..600 {
            let ms = match k % 4 {
                0 => *r.pick(&extremes),
                1 => NOW + r.range_i(-10_000_000_000, 10_000_000_000),
                2 => r.next() as i64,
                _ => t.first().map(|x| x.0.wrapping_mul(1000)).unwrap_or(NOW) + r.range_i(-2000, 2000),
            };
            c.case("gps_utc_leap_s", W::new().t(ms), W::new().t(gps_utc_leap_s(ms)));
            c.case("gps_tow_ms", W::new().t(ms), W::new().t(gps_tow_ms(ms)));
            c.case("gps_week", W::new().t(ms), W::new().t(gps_week(ms)));
            let (ep, kind, a, b) = match r.below(3) {
                0 => {
                    let tow = if r.chance(1, 2) { r.next() as u32 } else { r.below(604_800_000) as u32 };
                    (MsmEpoch::GpsTow(tow), 0, tow as u64, 0u64)
                }
                1 => {
                    let tow = if r.chance(1, 2) { r.next() as u32 } else { r.below(604_800_000) as u32 };
                    (MsmEpoch::BdsTow(tow), 1, tow as u64, 0)
                }
                _ => {
                    let day = if r.chance(1, 3) { r.next() as u8 } else { r.below(8) as u8 };
                    let tod = if r.chance(1, 3) { r.next() as u32 } else { r.below(86_400_000) as u32 };
                    (MsmEpoch::Glonass { day, tod_ms: tod }, 2, day as u64, tod as u64)
                }
            };
            let lat = latency_ms(&ep, ms).unwrap();
            c.case("latency_ms", W::new().t(kind).t(a).t(b).t(ms), W::new().t(lat));
        }
    }
    set_signal_leaps(&[]);
    c.case("set_leaps", W::new().t(0), &W::new());
}

// ------------------------------------------------------------------------------------------

fn rand_str(r: &mut Rng, pieces: &[&str], max: u64) -> String {
    let mut s = String::new();
    for _ in 0..r.below(max + 1) {
        s.push_str(r.pick(pieces));
    }
    s
}

pub fn sat<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(7);
    const P: &[&str] = &[
        "G", "R", "E", "C", "J", "S", "I", "X", "g", "L", "D", "0", "1", "5", "05", "9", "+", "-",
        " ", "\u{3000}", "\u{A0}", "\t", "é", "１", "\u{1F600}", "W", "Q", "255", "256", "\u{200B}",
    ];
    for _ in 0..4000 {
        let s = rand_str(&mut r, P, 5);
        let mut o = W::new();
        match Sat::parse(&s) {
            Some(x) => o.t(ci(x.sys)).t(x.prn),
            None => o.none(),
        };
        c.case("sat_parse", W::new().x(s.as_bytes()), &o);
        let mut o = W::new();
        match Signal::parse(&s) {
            Some(x) => o.t(x.band).t(x.attr as u32),
            None => o.none(),
        };
        c.case("signal_parse", W::new().x(s.as_bytes()), &o);
    }
    for _ in 0..1500 {
        let a = Sat::new(cfrom(r.next()), r.next() as u8);
        let b = Sat::new(cfrom(r.next()), if r.chance(1, 3) { a.prn } else { r.next() as u8 });
        c.case("sat_display", W::new().t(ci(a.sys)).t(a.prn), W::new().x(a.to_string().as_bytes()));
        c.case(
            "sat_cmp",
            W::new().t(ci(a.sys)).t(a.prn).t(ci(b.sys)).t(b.prn),
            W::new().t(a.cmp(&b) as i8),
        );
        let ch = |r: &mut Rng| -> char {
            loop {
                let cp = match r.below(4) {
                    0 => r.below(128) as u32,
                    1 => r.below(0x800) as u32,
                    2 => r.below(0x10000) as u32,
                    _ => r.below(0x110000) as u32,
                };
                if let Some(c) = char::from_u32(cp) {
                    return c;
                }
            }
        };
        let s1 = Signal::new(r.next() as u8, ch(&mut r));
        let s2 = Signal::new(if r.chance(1, 2) { s1.band } else { r.next() as u8 }, if r.chance(1, 2) { s1.attr } else { ch(&mut r) });
        c.case(
            "signal_display",
            W::new().t(s1.band).t(s1.attr as u32),
            W::new().x(s1.to_string().as_bytes()),
        );
        c.case(
            "signal_cmp",
            W::new().t(s1.band).t(s1.attr as u32).t(s2.band).t(s2.attr as u32),
            W::new().t(s1.cmp(&s2) as i8),
        );
    }
    for k in 0..7 {
        let s = cfrom(k);
        c.case("sys_letter", W::new().t(k), W::new().t(sys_letter(s) as u32));
    }
    for cp in (0u32..200).chain([0xE9, 0x1F600, 0x10FFFF]) {
        if let Some(ch) = char::from_u32(cp) {
            let mut o = W::new();
            match sys_from_letter(ch) {
                Some(s) => o.t(ci(s)),
                None => o.none(),
            };
            c.case("sys_from_letter", W::new().t(cp), &o);
        }
    }
    for k in 0..7 {
        for band in 0..=12u8 {
            for chn in [None, Some(-128i8), Some(-7), Some(-1), Some(0), Some(6), Some(127)] {
                let s = cfrom(k);
                let mut i = W::new();
                i.t(k).t(band);
                match chn {
                    Some(v) => i.t(v),
                    None => i.none(),
                };
                c.case("frequency", &i, W::new().of(frequency(s, band, chn)));
                c.case("wavelength", &i, W::new().of(wavelength(s, band, chn)));
            }
        }
    }
}

// ------------------------------------------------------------------------------------------

pub fn build_msm(r: &mut Rng, t: u16) -> Vec<u8> {
    let mut w = BitWriter::new();
    w.u(t as u64, 12);
    w.u(r.below(4096), 12);
    w.u(r.next() & 0x3FFF_FFFF, 30);
    w.u(r.below(2), 1);
    w.u(r.next(), 18);
    let nsat = *r.pick(&[0u32, 1, 2, 5, 8, 12, 20, 64]);
    let nsig = *r.pick(&[0u32, 1, 2, 3, 4, 5, 8, 32]);
    let mut sm = 0u64;
    for _ in 0..nsat {
        sm |= 1 << r.below(64);
    }
    let mut gm = 0u64;
    for _ in 0..nsig {
        gm |= 1 << r.below(32);
    }
    w.u(sm, 64);
    w.u(gm, 32);
    let n = (sm.count_ones() * gm.count_ones()).min(64) as usize;
    w.u(r.next(), n);
    let extra = r.below(10) as usize;
    w.u(r.next(), extra);
    w.into_bytes()
}

pub fn msm<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(8);
    for k in 0..7u64 {
        c.case("constellation_code", W::new().t(k), W::new().x(cfrom(k).code().as_bytes()));
    }
    for t in (0u16..=4200).chain([65535, 8191, 4095]) {
        let mut o = W::new();
        match msm_kind(t) {
            Some((cc, l)) => o.t(ci(cc)).t(l),
            None => o.none(),
        };
        c.case("msm_kind", W::new().t(t), &o);
    }
    for k in 0..7u64 {
        for s in (0u8..=40).chain([64, 255]) {
            let mut o = W::new();
            match signal_band(cfrom(k), s) {
                Some(b) => o.x(b.as_bytes()),
                None => o.none(),
            };
            c.case("signal_band", W::new().t(k).t(s), &o);
        }
    }
    for k in 0..3000 {
        let t = if k % 10 == 0 { r.below(4096) as u16 } else { 1071 + r.below(67) as u16 };
        let p = build_msm(&mut r, t);
        let cuts: Vec<usize> = if k % 20 == 0 { (0..=p.len()).collect() } else { vec![p.len()] };
        for cut in cuts {
            let mut o = W::new();
            match decode_msm_header(&p[..cut]) {
                None => o.none(),
                Some(h) => {
                    o.t(h.msg_type).t(ci(h.constellation)).t(h.level).t(h.station_id);
                    match h.epoch {
                        MsmEpoch::GpsTow(t) => o.t(0).t(t).t(0),
                        MsmEpoch::BdsTow(t) => o.t(1).t(t).t(0),
                        MsmEpoch::Glonass { day, tod_ms } => o.t(2).t(day).t(tod_ms),
                    };
                    o.b(h.multiple_message).t(h.satellites.len());
                    for s in &h.satellites {
                        o.t(s);
                    }
                    o.t(h.signals.len());
                    for s in &h.signals {
                        o.t(s);
                    }
                    o.t(h.cells);
                    let b = h.bands();
                    o.t(b.len());
                    for s in b {
                        o.x(s.as_bytes());
                    }
                    &mut o
                }
            };
            c.case("decode_msm_header", W::new().x(&p[..cut]), &o);
        }
    }
}

// ------------------------------------------------------------------------------------------

fn sp_out(o: &mut W, p: &StationPosition) {
    o.t(p.msg_type).t(p.station_id).t(p.itrf_year).b(p.gps).b(p.glonass).b(p.galileo);
    o.b(p.non_physical).b(p.single_oscillator).t(p.quarter_cycle);
    o.f(p.x).f(p.y).f(p.z).of(p.antenna_height);
}

fn rand_coord(r: &mut Rng) -> f64 {
    match r.below(4) {
        0 => r.f64_any(),
        1 => *r.pick(&[13_743_895.3471, -13_743_895.3472, 13_743_895.3472, 1e15, -0.00005, 0.00005]),
        _ => r.f64_in(7_000_000.0),
    }
}

fn rand_ri_string(r: &mut Rng) -> String {
    const P: &[&str] = &[
        "SEPCHOKE_B3E6", " ", "NONE", "é", "\u{3000}", "\u{A0}", "\0", "a", "MOSAIC-X5", "4.14.4",
        "\u{1F600}", "\t", "0123456789", "\u{FFFD}",
    ];
    rand_str(r, P, 10)
}

pub fn station<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(9);
    for k in 0..3000 {
        let p = StationPosition {
            msg_type: r.next() as u16,
            station_id: r.next() as u16,
            itrf_year: r.next() as u8,
            gps: r.chance(1, 2),
            glonass: r.chance(1, 2),
            galileo: r.chance(1, 2),
            non_physical: r.chance(1, 2),
            single_oscillator: r.chance(1, 2),
            quarter_cycle: r.next() as u8,
            x: rand_coord(&mut r),
            y: rand_coord(&mut r),
            z: rand_coord(&mut r),
            antenna_height: if r.chance(1, 2) {
                Some(*r.pick(&[1.2345, 6.5535, 6.55355, 7.0, -0.2, -0.00004, f64::NAN, f64::INFINITY, 0.0, 1e300]))
            } else {
                None
            },
        };
        let mut i = W::new();
        sp_out(&mut i, &p);
        let enc = encode_1005(&p);
        c.case("encode_1005", &i, W::new().x(&enc));
        let mut payload = enc.clone();
        if k % 3 == 0 {
            let b = r.below(payload.len() as u64 * 8) as usize;
            payload[b / 8] ^= 0x80 >> (b % 8);
        }
        if k % 5 == 0 {
            let n = r.below(25) as usize;
            payload = r.bytes(n);
        }
        let cuts: Vec<usize> = if k % 25 == 0 { (0..=payload.len()).collect() } else { vec![payload.len()] };
        for cut in cuts {
            let pl = &payload[..cut];
            let mut o = W::new();
            match decode_1005(pl) {
                Some(d) => sp_out(&mut o, &d),
                None => {
                    o.none();
                }
            }
            c.case("decode_1005", W::new().x(pl), &o);
            let (x, y, z) = (rand_coord(&mut r), rand_coord(&mut r), rand_coord(&mut r));
            let mut o = W::new();
            match rewrite_1005(pl, x, y, z) {
                Some(v) => o.x(&v),
                None => o.none(),
            };
            c.case("rewrite_1005", W::new().x(pl).f(x).f(y).f(z), &o);
        }
    }
    for k in 0..2000 {
        let info = ReceiverInfo {
            station_id: r.next() as u16,
            antenna: rand_ri_string(&mut r),
            antenna_setup_id: r.next() as u8,
            antenna_serial: rand_ri_string(&mut r),
            receiver: rand_ri_string(&mut r),
            firmware: rand_ri_string(&mut r),
            receiver_serial: rand_ri_string(&mut r),
        };
        let mut i = W::new();
        ri_out(&mut i, &info);
        let enc = encode_1033(&info);
        c.case("encode_1033", &i, W::new().x(&enc));
        let mut payload = enc;
        if k % 4 == 1 {
            // Chaînes d'octets arbitraires (UTF-8 invalide).
            let mut w = BitWriter::new();
            w.u(1033, 12);
            w.u(r.below(4096), 12);
            for f in 0..6 {
                if f == 1 {
                    w.u(r.below(256), 8);
                    continue;
                }
                let n = if r.chance(1, 10) { 255 } else { r.below(12) };
                w.u(n, 8);
                for _ in 0..n {
                    w.u(*r.pick(&[0x20, 0x41, 0x00, 0x80, 0xC3, 0xA9, 0xE0, 0xED, 0xF0, 0xF4, 0xFF, 0xBF, 0x9F, 0x90]), 8);
                }
            }
            payload = w.into_bytes();
        }
        let cuts: Vec<usize> = if k % 30 == 0 { (0..=payload.len()).collect() } else { vec![payload.len()] };
        for cut in cuts {
            let pl = &payload[..cut];
            let mut o = W::new();
            match decode_1033(pl) {
                Some(d) => ri_out(&mut o, &d),
                None => {
                    o.none();
                }
            }
            c.case("decode_1033", W::new().x(pl), &o);
        }
    }
    let opt = |r: &mut Rng| -> Option<f64> {
        if r.chance(1, 2) {
            Some(match r.below(3) {
                0 => r.f64_any(),
                1 => *r.pick(&[0.5, -1.26, 0.0, 655.34, 655.35, -655.36, -655.37, 0.01, -0.01, 0.03]),
                _ => r.f64_in(700.0),
            })
        } else {
            None
        }
    };
    for k in 0..2000 {
        let b = GlonassBias {
            station_id: r.next() as u16,
            aligned: r.chance(1, 2),
            l1ca: opt(&mut r),
            l1p: opt(&mut r),
            l2ca: opt(&mut r),
            l2p: opt(&mut r),
        };
        let mut i = W::new();
        gb_out(&mut i, &b);
        let enc = encode_1230(&b);
        c.case("encode_1230", &i, W::new().x(&enc));
        let mut payload = enc;
        if k % 3 == 0 {
            let n = r.below(14) as usize;
            payload = r.bytes(n);
            if payload.len() >= 2 && r.chance(1, 2) {
                payload[0] = 0x4C;
                payload[1] = (payload[1] & 0x0F) | 0xE0;
            }
        }
        let cuts: Vec<usize> = if k % 20 == 0 { (0..=payload.len()).collect() } else { vec![payload.len()] };
        for cut in cuts {
            let pl = &payload[..cut];
            let mut o = W::new();
            match decode_1230(pl) {
                Some(d) => gb_out(&mut o, &d),
                None => {
                    o.none();
                }
            }
            c.case("decode_1230", W::new().x(pl), &o);
        }
    }
}

fn ri_out(o: &mut W, i: &ReceiverInfo) {
    o.t(i.station_id).x(i.antenna.as_bytes()).t(i.antenna_setup_id).x(i.antenna_serial.as_bytes());
    o.x(i.receiver.as_bytes()).x(i.firmware.as_bytes()).x(i.receiver_serial.as_bytes());
}

fn gb_out(o: &mut W, b: &GlonassBias) {
    o.t(b.station_id).b(b.aligned).of(b.l1ca).of(b.l1p).of(b.l2ca).of(b.l2p);
}

// ------------------------------------------------------------------------------------------

pub fn classify<O: Write>(c: &mut Corpus<O>) {
    for t in (0u16..=4200).chain([65535, 4096, 4095]) {
        let f = family(t);
        let name = match f {
            Family::Msm => "msm",
            Family::LegacyObs => "legacy_obs",
            Family::Station => "station",
            Family::Ephemeris => "ephemeris",
            Family::GlonassBias => "glonass_bias",
            Family::Ssr => "ssr",
            Family::IgsSsr => "igs_ssr",
            Family::NetworkRtk => "network_rtk",
            Family::Transformation => "transformation",
            Family::Proprietary => "proprietary",
            Family::Other => "other",
        };
        c.case("family", W::new().t(t), W::new().x(name.as_bytes()));
    }
}

pub fn eph<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(10);
    for t in (0u16..=1300).chain([4076, 65535]) {
        c.case("is_ephemeris", W::new().t(t), W::new().b(is_ephemeris(t)));
        c.case("validity_s", W::new().t(t), W::new().t(validity_s(t)));
    }
    let types = [1019u16, 1020, 1041, 1042, 1044, 1045, 1046, 1005, 1077];
    for k in 0..3000 {
        let t = *r.pick(&types);
        let mut w = BitWriter::new();
        w.u(t as u64, 12);
        let n = r.below(600) as usize;
        for _ in 0..n {
            w.u(r.below(2), 1);
        }
        let p = w.into_bytes();
        let cuts: Vec<usize> = if k % 10 == 0 { (0..=p.len()).collect() } else { vec![p.len()] };
        for cut in cuts {
            let mut o = W::new();
            match ephemeris_id(&p[..cut]) {
                Some(id) => o.t(id.msg_type).t(id.sys as u32).t(id.prn).t(id.issue),
                None => o.none(),
            };
            c.case("ephemeris_id", W::new().x(&p[..cut]), &o);
        }
    }
}

pub fn crs<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(11);
    let igs: Vec<u8> = {
        let h = concat!(
            "516fa4a3a999180000000000000000000000000000000000000000000000000000",
            "009254d3cb9254d3cb80"
        );
        (0..h.len()).step_by(2).map(|i| u8::from_str_radix(&h[i..i + 2], 16).unwrap()).collect()
    };
    let mut payloads = vec![igs];
    for k in 0..3000 {
        let mut w = BitWriter::new();
        let t = *r.pick(&[1300u64, 1302, 1300, 1302, 1301, 1021]);
        w.u(t, 12);
        let n = r.below(32);
        w.u(n, 5);
        for _ in 0..n {
            let b = match r.below(5) {
                0 => 0,
                1 => *r.pick(&[0x20, 0x7E, 0x7F, 0x09, 0x0A, 0xE9, 0xFF, 0x21, 0x1F]),
                _ => 0x41 + r.below(26),
            };
            w.u(b, 8);
        }
        w.u(r.next(), 16 + (k % 7));
        payloads.push(w.into_bytes());
    }
    for (k, p) in payloads.iter().enumerate() {
        let cuts: Vec<usize> = if k % 15 == 0 { (0..=p.len()).collect() } else { vec![p.len()] };
        for cut in cuts {
            let mut o = W::new();
            match decode_crs(&p[..cut]) {
                Some(a) => o
                    .t(a.msg_type)
                    .x(a.name.as_bytes())
                    .ou(a.coord_epoch_raw.map(|v| v as u64))
                    .ob(a.plate_fixed)
                    .ou(a.plate.map(|v| v as u64)),
                None => o.none(),
            };
            c.case("decode_crs", W::new().x(&p[..cut]), &o);
        }
    }
    const P: &[&str] = &[
        "IGS20", "igs20", "IGb14", "itrf", "ITRF-2020", "ITRF2014", "ETRF2000", "etrs89", "RGF93",
        "rgf-93", "WGS84", " ", "é", "\u{1F600}", "_", "2", "0", "IG", "S20", "ı", "ﬀ",
    ];
    for _ in 0..3000 {
        let name = rand_str(&mut r, P, 6);
        let f = match crs_family(&name) {
            CrsFamily::Itrf2020 => 0,
            CrsFamily::Itrf2014 => 1,
            CrsFamily::Etrs89 => 2,
            CrsFamily::Unknown => 3,
        };
        c.case("crs_family", W::new().x(name.as_bytes()), W::new().t(f));
        let ep = r.next() as u16;
        c.case("encode_service_crs", W::new().x(name.as_bytes()).t(ep), W::new().x(&encode_service_crs(&name, ep)));
    }
}
