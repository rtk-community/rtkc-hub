//! Oracle de rover-core, logique pure : nmea, demux, fix, mavlink.

use std::io::Write;

use rover_core::demux::{encode_ubx, ubx_checksum, Demux, Item};
use rover_core::fix::FixTracker;
use rover_core::mavlink::{self as mav, GpsRaw, Parser, Sender};
use rover_core::nmea::{self, Constellation, Gga, Gsa, Gst, Gsv, NmeaError, Rmc, Sentence, Vtg};

use crate::tok::{Corpus, Rng, W};

fn cidx(c: Constellation) -> u64 {
    c as u64
}

fn ocidx(c: Option<Constellation>) -> String {
    c.map(|c| cidx(c).to_string()).unwrap_or_else(|| "~".into())
}

// ---- Phrases ----------------------------------------------------------------------------------

const TALKERS: &[&str] = &["GP", "GN", "GL", "GA", "GB", "BD", "GQ", "QZ", "GI", "XX", "gp"];

fn hhmmss(g: &mut Rng) -> String {
    match g.below(12) {
        0 => String::new(),
        1 => "123519".into(),
        2 => "246000.00".into(),
        3 => "1235".into(),
        4 => "12a519.00".into(),
        5 => "235960.99".into(),
        6 => "235961.00".into(),
        7 => "120000.-1".into(),
        8 => "120000.nan".into(),
        _ => format!("{:02}{:02}{:05.2}", g.below(24), g.below(60), g.below(6000) as f64 / 100.0),
    }
}

fn latf(g: &mut Rng) -> (String, String) {
    let v = match g.below(14) {
        0 => String::new(),
        1 => "4850.148".into(),
        2 => "9000.0000".into(),
        3 => "9000.0001".into(),
        4 => "48.5".into(),
        5 => "4860.00".into(),
        6 => "4859.9999999".into(),
        7 => "48a0.1".into(),
        8 => "0000.0000".into(),
        _ => format!("{:02}{:08.5}", g.below(91), g.below(6_000_000) as f64 / 100_000.0),
    };
    let h = g.pick(&["N", "S", "", "n", "E", "NS"]).to_string();
    (v, h)
}

fn lonf(g: &mut Rng) -> (String, String) {
    let v = match g.below(14) {
        0 => String::new(),
        1 => "00220.184".into(),
        2 => "18000.0000".into(),
        3 => "18000.0001".into(),
        4 => "220.18".into(),
        5 => "220.1.8".into(),
        _ => format!("{:03}{:08.5}", g.below(181), g.below(6_000_000) as f64 / 100_000.0),
    };
    let h = g.pick(&["E", "W", "", "w", "N"]).to_string();
    (v, h)
}

fn numf(g: &mut Rng, m: f64) -> String {
    match g.below(14) {
        0 => String::new(),
        1 => "nan".into(),
        2 => "inf".into(),
        3 => "-1.5".into(),
        4 => "+2.5".into(),
        5 => "1e3".into(),
        6 => "1.2.3".into(),
        7 => "x".into(),
        8 => "0".into(),
        9 => "-0.0".into(),
        _ => format!("{:.3}", g.f64_in(m).abs()),
    }
}

fn intf(g: &mut Rng, m: u64) -> String {
    match g.below(10) {
        0 => String::new(),
        1 => "-1".into(),
        2 => "+5".into(),
        3 => format!("{}", m + 1 + g.below(100)),
        4 => "65536".into(),
        5 => "1a".into(),
        _ => format!("{}", g.below(m + 1)),
    }
}

pub fn body(g: &mut Rng) -> String {
    let t = *g.pick(TALKERS);
    match g.below(9) {
        0 => {
            let (la, lh) = latf(g);
            let (lo, oh) = lonf(g);
            let mut f = vec![
                hhmmss(g),
                la,
                lh,
                lo,
                oh,
                intf(g, 9),
                intf(g, 40),
                numf(g, 5.0),
                format!("{:.3}", g.f64_in(500.0)),
                "M".into(),
                numf(g, 60.0),
                "M".into(),
                numf(g, 30.0),
                intf(g, 4095),
            ];
            let n = if g.below(6) == 0 { g.below(15) as usize } else { 14 };
            f.truncate(n);
            format!("{t}GGA,{}", f.join(","))
        }
        1 => {
            let mut f = vec![hhmmss(g), numf(g, 1.0), numf(g, 1.0), numf(g, 1.0), numf(g, 180.0), numf(g, 0.1), numf(g, 0.1), numf(g, 0.2)];
            if g.below(6) == 0 {
                f.truncate(g.below(9) as usize);
            }
            format!("{t}GST,{}", f.join(","))
        }
        2 => {
            let (la, lh) = latf(g);
            let (lo, oh) = lonf(g);
            let date = match g.below(8) {
                0 => String::new(),
                1 => "320126".into(),
                2 => "011326".into(),
                3 => "0101800".into(),
                4 => format!("{:02}{:02}{:02}", g.below(32), g.below(13), g.below(100)),
                _ => format!("{:02}{:02}{:02}", 1 + g.below(28), 1 + g.below(12), g.below(100)),
            };
            let mut f = vec![
                hhmmss(g),
                g.pick(&["A", "V", "", "a"]).to_string(),
                la,
                lh,
                lo,
                oh,
                numf(g, 30.0),
                numf(g, 400.0),
                date,
                String::new(),
                String::new(),
                g.pick(&["A", "D", "R", "F", "N", "", "Rx"]).to_string(),
                "V".into(),
            ];
            if g.below(6) == 0 {
                f.truncate(g.below(14) as usize);
            }
            format!("{t}RMC,{}", f.join(","))
        }
        3 => {
            let mut f = vec![
                numf(g, 400.0),
                "T".into(),
                String::new(),
                "M".into(),
                numf(g, 30.0),
                "N".into(),
                numf(g, 60.0),
                "K".into(),
                g.pick(&["A", "N", "D", ""]).to_string(),
            ];
            if g.below(6) == 0 {
                f.truncate(g.below(10) as usize);
            }
            format!("{t}VTG,{}", f.join(","))
        }
        4 => {
            let n = g.below(14);
            let mut f = vec![g.pick(&["A", "M"]).to_string(), intf(g, 3)];
            for _ in 0..n {
                f.push(if g.below(5) == 0 { intf(g, 500) } else { format!("{:02}", 1 + g.below(437)) });
            }
            f.push(numf(g, 5.0));
            f.push(numf(g, 5.0));
            f.push(numf(g, 5.0));
            if g.below(2) == 0 {
                f.push(g.pick(&["1", "2", "3", "4", "5", "6", "7", "F", "+1", "x", ""]).to_string());
            }
            format!("{t}GSA,{}", f.join(","))
        }
        5 | 6 => {
            let ns = g.below(6);
            let mut f = vec![intf(g, 4), intf(g, 4), intf(g, 30)];
            for _ in 0..ns {
                let prn = match g.below(10) {
                    0 => intf(g, 500),
                    1 => format!("{}", 33 + g.below(32)),
                    2 => format!("{}", 120 + g.below(39)),
                    _ => format!("{:02}", 1 + g.below(437)),
                };
                f.push(prn);
                f.push(match g.below(8) { 0 => String::new(), 1 => "-91".into(), 2 => "91".into(), 3 => "-5".into(), _ => format!("{}", g.below(91)) });
                f.push(match g.below(8) { 0 => String::new(), 1 => "361".into(), _ => format!("{:03}", g.below(361)) });
                f.push(match g.below(8) { 0 => String::new(), 1 => "100".into(), _ => format!("{}", g.below(60)) });
            }
            if g.below(2) == 0 {
                f.push(g.pick(&["1", "7", "B", "", "zz"]).to_string());
            }
            if g.below(6) == 0 {
                let n = g.below(f.len() as u64 + 1) as usize;
                f.truncate(n);
            }
            format!("{t}GSV,{}", f.join(","))
        }
        7 => format!("PUBX,00,{}", hhmmss(g)),
        _ => format!("{t}{},a,b", g.pick(&["ZDA", "GLL", "TXT", "GG", "GGAX"])),
    }
}

fn line(g: &mut Rng) -> String {
    let b = body(g);
    let cs = nmea::checksum(b.as_bytes());
    match g.below(25) {
        0 => format!("${b}*{:02X}", cs ^ 1),
        1 => format!("${b}*{:02x}", cs),
        2 => format!("${b}*{cs:X}"),
        3 => format!("${b}"),
        4 => format!("{b}*{cs:02X}"),
        5 => format!("${b}*{cs:02X}\r\n"),
        6 => format!("${b}é*{cs:02X}"),
        7 => format!("${}*{:02X}", "A".repeat(520), 0),
        8 => format!("$*{:02X}", 0),
        9 => format!("$,a*{:02X}", nmea::checksum(b",a")),
        10 => format!("${b}*+{:X}", cs & 0xF),
        11 => format!("${b}*{cs:02X}x"),
        12 => format!("${b}\t*{cs:02X}"),
        _ => format!("${b}*{cs:02X}"),
    }
}

fn err_code(e: &NmeaError) -> u64 {
    match e {
        NmeaError::NoDollar => 1,
        NmeaError::NotPrintable => 2,
        NmeaError::TooLong => 3,
        NmeaError::NoChecksum => 4,
        NmeaError::BadChecksum { .. } => 5,
        NmeaError::BadAddress => 6,
    }
}

fn of(o: &mut W, v: Option<f64>) {
    o.of(v);
}

fn utc_out(o: &mut W, t: Option<nmea::UtcTime>) {
    match t {
        None => {
            o.none();
        }
        Some(t) => {
            o.t(t.hour).t(t.minute).f(t.second).x(t.display().as_bytes());
        }
    }
}

fn sentence_out(o: &mut W, s: &Sentence) {
    o.x(s.talker.as_bytes()).x(s.kind.as_bytes()).t(s.fields.len());
    for f in &s.fields {
        o.x(f.as_bytes());
    }
    match Gga::from_sentence(s) {
        None => {
            o.none();
        }
        Some(g) => {
            o.t("G");
            utc_out(o, g.time);
            of(o, g.lat);
            of(o, g.lon);
            o.t(g.quality).ou(g.satellites.map(u64::from));
            of(o, g.hdop);
            of(o, g.alt_msl_m);
            of(o, g.geoid_sep_m);
            of(o, g.diff_age_s);
            o.ou(g.diff_station.map(u64::from));
        }
    }
    match Gst::from_sentence(s) {
        None => {
            o.none();
        }
        Some(g) => {
            o.t("S");
            utc_out(o, g.time);
            for v in [g.rms, g.semi_major_m, g.semi_minor_m, g.orientation_deg, g.sigma_lat_m, g.sigma_lon_m, g.sigma_alt_m] {
                of(o, v);
            }
        }
    }
    match Rmc::from_sentence(s) {
        None => {
            o.none();
        }
        Some(r) => {
            o.t("R");
            utc_out(o, r.time);
            o.b(r.valid);
            for v in [r.lat, r.lon, r.speed_knots, r.course_deg] {
                of(o, v);
            }
            match r.date {
                None => o.none(),
                Some(d) => o.t(d.year).t(d.month).t(d.day).x(d.display().as_bytes()),
            };
            o.ou(r.mode.map(|c| c as u64));
        }
    }
    match Vtg::from_sentence(s) {
        None => {
            o.none();
        }
        Some(v) => {
            o.t("V");
            for x in [v.course_true_deg, v.speed_knots, v.speed_kmh] {
                of(o, x);
            }
            o.ou(v.mode.map(|c| c as u64));
        }
    }
    match Gsa::from_sentence(s) {
        None => {
            o.none();
        }
        Some(a) => {
            o.t("A").ou(a.fix_type.map(u64::from)).t(a.prns.len());
            for p in &a.prns {
                o.t(p);
            }
            for v in [a.pdop, a.hdop, a.vdop] {
                of(o, v);
            }
            o.t(ocidx(a.system));
        }
    }
    match Gsv::from_sentence(s) {
        None => {
            o.none();
        }
        Some(v) => {
            o.t("V").ou(v.total_messages.map(u64::from)).ou(v.message_number.map(u64::from)).ou(v.in_view.map(u64::from));
            o.t(v.sats.len());
            for s in &v.sats {
                o.t(s.prn);
                match s.elevation_deg {
                    Some(e) => o.t(e),
                    None => o.none(),
                };
                o.ou(s.azimuth_deg.map(u64::from)).ou(s.snr_dbhz.map(u64::from));
            }
            o.ou(v.signal_id.map(u64::from));
        }
    }
}

fn phrases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x4E4D_4541);
    for _ in 0..40000 {
        let l = line(&mut g);
        let mut i = W::new();
        i.x(l.as_bytes());
        let mut o = W::new();
        match nmea::parse_sentence(&l) {
            Ok(s) => {
                o.t("O");
                sentence_out(&mut o, &s);
            }
            Err(e) => {
                o.t("E").t(err_code(&e)).x(e.to_string().as_bytes());
                if let NmeaError::BadChecksum { expected, got } = e {
                    o.t(expected).t(got);
                }
            }
        }
        c.case("rv_nmea_parse", &i, &o);
    }
    // Champs isolés : heure, date, nombre, latitude, longitude.
    for _ in 0..6000 {
        let s = match g.below(4) {
            0 => hhmmss(&mut g),
            1 => numf(&mut g, 1e4),
            2 => latf(&mut g).0,
            _ => {
                let n = g.below(9) as usize;
                String::from_utf8_lossy(&g.bytes(n)).into_owned()
            }
        };
        let h = g.pick(&["N", "S", "E", "W", ""]).to_string();
        let mut i = W::new();
        i.x(s.as_bytes()).x(h.as_bytes());
        let mut o = W::new();
        utc_out(&mut o, nmea::UtcTime::parse(&s));
        match nmea::Date::parse(&s) {
            None => o.none(),
            Some(d) => o.t(d.year).t(d.month).t(d.day).x(d.display().as_bytes()),
        };
        o.of(nmea::num(&s)).of(nmea::parse_lat(&s, &h)).of(nmea::parse_lon(&s, &h));
        c.case("rv_nmea_champs", &i, &o);
    }
    for k in 0..2000u64 {
        let prn = if k < 600 { k as u16 } else { g.next() as u16 };
        let t = *g.pick(TALKERS);
        let id = g.below(9) as u8;
        let hint = match g.below(9) {
            8 => None,
            h => Some([Constellation::Gps, Constellation::Glonass, Constellation::Galileo, Constellation::Beidou, Constellation::Qzss, Constellation::Navic, Constellation::Sbas, Constellation::Unknown][h as usize]),
        };
        let mut i = W::new();
        i.t(prn).x(t.as_bytes()).t(id).t(ocidx(hint));
        let mut o = W::new();
        o.t(cidx(Constellation::from_prn(prn)))
            .t(ocidx(Constellation::from_talker(t)))
            .t(ocidx(Constellation::from_system_id(id)))
            .t(cidx(Constellation::classify(prn, hint)));
        c.case("rv_const", &i, &o);
    }
}

// ---- Démultiplexeur ---------------------------------------------------------------------------

fn rtcm_frame(g: &mut Rng) -> Vec<u8> {
    let n = match g.below(6) {
        0 => 0,
        1 => 1023,
        _ => 2 + g.below(200) as usize,
    };
    let mut p = g.bytes(n);
    if n >= 2 {
        let t = *g.pick(&[1005u16, 1006, 1074, 1077, 1127, 1230, 4095]);
        p[0] = (t >> 4) as u8;
        p[1] = (p[1] & 0x0F) | ((t & 0x0F) << 4) as u8;
    }
    gnss_codec::encode_frame(&p)
}

fn stream(g: &mut Rng) -> Vec<u8> {
    let mut v = Vec::new();
    for _ in 0..1 + g.below(12) {
        match g.below(10) {
            0 | 1 | 2 => {
                v.extend_from_slice(line(g).as_bytes());
                v.extend_from_slice(g.pick(&[&b"\r\n"[..], b"\n", b"\r", b""]));
            }
            3 => v.extend(rtcm_frame(g)),
            4 => {
                let n = g.below(300) as usize;
                let b = g.bytes(n);
                v.extend(encode_ubx(g.next() as u8, g.next() as u8, &b));
            }
            5 => {
                let n = g.below(40) as usize;
                v.extend(g.bytes(n));
            }
            6 => {
                let mut f = rtcm_frame(g);
                let k = g.below(f.len() as u64) as usize;
                f[k] ^= 0x10;
                v.extend(f);
            }
            7 => {
                v.extend_from_slice(&[0xB5, 0x62, 1, 7, 0xFF, 0xFF]);
            }
            8 => {
                v.extend_from_slice(b"$GNGGA,");
                v.extend_from_slice(&[0xD3, 0x00]);
            }
            _ => {
                let mut f = encode_ubx(1, 7, &g.bytes(20));
                let k = g.below(f.len() as u64) as usize;
                f[k] ^= 1;
                v.extend(f);
            }
        }
    }
    v
}

fn demux_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xD3_B562);
    for _ in 0..6000 {
        let s = stream(&mut g);
        let mut d = Demux::new();
        let mut i = W::new();
        let mut o = W::new();
        let mut pos = 0;
        let mut chunks = Vec::new();
        while pos < s.len() {
            let k = 1 + { let m = if g.below(3) == 0 { 8 } else { 600 }; g.below(m) } as usize;
            let e = (pos + k).min(s.len());
            chunks.push(&s[pos..e]);
            pos = e;
        }
        i.t(chunks.len());
        for ch in &chunks {
            i.x(ch);
            let items = d.push(ch);
            o.t(items.len());
            for it in items {
                match it {
                    Item::Nmea(l) => o.t("N").x(l.as_bytes()),
                    Item::Ubx { class, id, len } => o.t("U").t(class).t(id).t(len),
                    Item::Rtcm { msg_type, len, frame } => o.t("R").t(msg_type).t(len).x(&frame),
                };
            }
            let st = &d.stats;
            o.t(st.nmea_sentences).t(st.bad_checksums).t(st.malformed).t(st.ubx_frames).t(st.rtcm_frames).t(st.skipped_bytes).t(d.pending());
        }
        c.case("rv_demux", &i, &o);
    }
    for _ in 0..1000 {
        let n = { let m = if g.below(10) == 0 { 70000 } else { 300 }; g.below(m) } as usize;
        let p = g.bytes(n);
        let (cl, id) = (g.next() as u8, g.next() as u8);
        let mut i = W::new();
        i.t(cl).t(id).x(&p);
        let mut o = W::new();
        let (a, b) = ubx_checksum(&p);
        o.x(&encode_ubx(cl, id, &p)).t(a).t(b);
        c.case("rv_ubx", &i, &o);
    }
}

// ---- Solution ---------------------------------------------------------------------------------

pub fn epoch_lines(g: &mut Rng, t: u64) -> Vec<String> {
    let hms = format!("{:02}{:02}{:02}.{:02}", (t / 3600) % 24, (t / 60) % 60, t % 60, g.below(100));
    let q = *g.pick(&["4", "5", "1", "2", "0", "7", "8", "6", "3", "9", "12"]);
    let mut v = Vec::new();
    let gga = if g.below(8) == 0 {
        body(g)
    } else {
        format!(
            "GNGGA,{hms},48{:08.5},N,002{:08.5},E,{q},{},{},{:.3},M,{},M,{},{}",
            g.below(6_000_000) as f64 / 100_000.0,
            g.below(6_000_000) as f64 / 100_000.0,
            g.below(30),
            if g.below(6) == 0 { String::new() } else { format!("{:.2}", g.below(300) as f64 / 100.0) },
            g.f64_in(300.0),
            if g.below(5) == 0 { String::new() } else { format!("{:.3}", 40.0 + g.f64_in(10.0)) },
            if g.below(3) == 0 { String::new() } else { format!("{:.1}", g.below(50) as f64 / 10.0) },
            if g.below(3) == 0 { String::new() } else { format!("{:04}", g.below(4096)) }
        )
    };
    for _ in 0..g.below(4) {
        v.push(body(g));
    }
    v.push(gga);
    if g.below(3) != 0 {
        v.push(format!("GNGST,{hms},0.011,{:.3},0.009,45.0,{:.3},{:.3},{:.3}", g.f64_in(1.0).abs(), g.f64_in(0.05).abs(), g.f64_in(0.05).abs(), g.f64_in(0.1).abs()));
    }
    for _ in 0..g.below(3) {
        let mut f = vec!["A".to_string(), "3".into()];
        for _ in 0..g.below(13) {
            f.push(format!("{:02}", 1 + { let m = if g.below(3) == 0 { 140 } else { 36 }; g.below(m) }));
        }
        f.push("1.0".into());
        f.push("0.5".into());
        f.push("0.8".into());
        if g.below(2) == 0 {
            f.push(format!("{}", 1 + g.below(6)));
        }
        v.push(format!("{}GSA,{}", g.pick(&["GN", "GP", "GL"]), f.join(",")));
    }
    for _ in 0..g.below(4) {
        let mut f = vec!["2".to_string(), "1".into(), "08".into()];
        for _ in 0..g.below(5) {
            f.push(format!("{:02}", 1 + { let m = if g.below(3) == 0 { 140 } else { 36 }; g.below(m) }));
            f.push(format!("{}", g.below(90)));
            f.push(format!("{:03}", g.below(360)));
            f.push(if g.below(4) == 0 { String::new() } else { format!("{}", g.below(55)) });
        }
        v.push(format!("{}GSV,{}", g.pick(&["GP", "GL", "GA", "GB", "GN", "GQ"]), f.join(",")));
    }
    if g.below(2) == 0 {
        v.push(format!(
            "GNRMC,{hms},{},4850.14800,N,00220.18400,E,{},{},{},,,R",
            g.pick(&["A", "V"]),
            g.below(500) as f64 / 100.0,
            if g.below(3) == 0 { String::new() } else { format!("{:.1}", g.below(3600) as f64 / 10.0) },
            if g.below(4) == 0 { String::new() } else { format!("{:02}{:02}{:02}", 1 + g.below(28), 1 + g.below(12), g.below(100)) }
        ));
    }
    if g.below(3) == 0 {
        v.push(format!("GNVTG,{},T,,M,1.5,N,{},K,{}", if g.below(3) == 0 { "" } else { "123.4" }, if g.below(3) == 0 { "" } else { "2.778" }, g.pick(&["A", "N", ""])));
    }
    // Ordre mêlé : les séries ne sont pas toujours contiguës.
    if g.below(4) == 0 {
        let n = v.len();
        let a = g.below(n as u64) as usize;
        let b = g.below(n as u64) as usize;
        v.swap(a, b);
    }
    v.into_iter().map(|b| format!("${b}*{:02X}", nmea::checksum(b.as_bytes()))).collect()
}

fn fix_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xF1_7E57);
    for _ in 0..3000 {
        let mut tr = FixTracker::new();
        let mut now: i64 = match g.below(6) {
            0 => g.next() as i64,
            1 => -5_000,
            _ => 1_790_000_000_000 + g.below(1_000_000_000) as i64,
        };
        let mut i = W::new();
        let mut o = W::new();
        let n = 1 + g.below(12);
        i.t(n);
        for k in 0..n {
            let lines = epoch_lines(&mut g, 45_000 + k);
            i.t(lines.len());
            for l in &lines {
                now = now.wrapping_add(g.below(400) as i64);
                i.x(l.as_bytes()).t(now);
                o.b(tr.push_line(l, now));
            }
            let dt = match g.below(6) {
                0 => 5_000,
                1 => 5_001,
                2 => 15_001,
                3 => g.below(40_000) as i64,
                _ => g.below(2_000) as i64,
            };
            let at = now.wrapping_add(dt);
            i.t(at);
            let f = tr.snapshot(at);
            o.x(serde_json::to_value(&f).unwrap().to_string().as_bytes());
            o.b(tr.fresh_position(at).is_some()).b(tr.has_epoch());
            match tr.caster_gga(at) {
                Some(s) => o.x(s.as_bytes()),
                None => o.none(),
            };
            // GGA d'une solution quelconque (heure de l'appareil si la GGA n'en a pas).
            match f.caster_gga(at) {
                Some(s) => o.x(s.as_bytes()),
                None => o.none(),
            };
        }
        c.case("rv_fix", &i, &o);
    }
}

// ---- MAVLink ----------------------------------------------------------------------------------

const MSGS: &[u32] = &[0, 24, 33, 76, 124, 233];

fn mav_stream(g: &mut Rng) -> Vec<u8> {
    let mut v = Vec::new();
    for _ in 0..1 + g.below(10) {
        match g.below(10) {
            0..=3 => {
                let id = *g.pick(MSGS);
                let n = g.below(60) as usize;
                let p = g.bytes(n);
                v.extend(mav::encode(g.next() as u8, g.next() as u8, g.next() as u8, id, &p));
            }
            4 => {
                // v1
                let id = *g.pick(&[0u32, 24, 76, 200]);
                let p = { let n = g.below(40) as usize; g.bytes(n) };
                let mut f = vec![0xfe, p.len() as u8, g.next() as u8, 1, 1, id as u8];
                f.extend_from_slice(&p);
                let extra = mav::crc_extra(id).unwrap_or(0);
                let crc = mav::x25_accumulate(mav::x25(&f[1..]), extra);
                f.extend_from_slice(&crc.to_le_bytes());
                v.extend(f);
            }
            5 => {
                // message inconnu (v2), drapeaux parfois signés
                let p = { let n = g.below(30) as usize; g.bytes(n) };
                let mut f = vec![0xfd, p.len() as u8, *g.pick(&[0u8, 1, 2]), 0, 7, 1, 1, 0x10, 0x27, 0];
                f.extend_from_slice(&p);
                f.extend_from_slice(&[0x12, 0x34]);
                if f[2] & 1 != 0 {
                    f.extend(g.bytes(13));
                }
                v.extend(f);
            }
            6 => {
                let id = *g.pick(MSGS);
                let mut f = mav::encode(1, 1, 1, id, &g.bytes(10));
                let k = g.below(f.len() as u64) as usize;
                f[k] ^= 0x40;
                v.extend(f);
            }
            7 => {
                let n = g.below(30) as usize;
                v.extend(g.bytes(n));
            }
            _ => {
                let raw = gps_raw_payload(g);
                v.extend(mav::encode(1, 1, 1, *g.pick(&[24u32, 124]), &raw));
            }
        }
    }
    v
}

fn gps_raw_payload(g: &mut Rng) -> Vec<u8> {
    let mut p = Vec::new();
    let t: u64 = match g.below(4) {
        0 => g.below(1_000_000_000),
        1 => 1_000_000_000_000_000,
        2 => g.next(),
        _ => 1_790_000_000_000_000 + g.below(1_000_000_000_000),
    };
    p.extend_from_slice(&t.to_le_bytes());
    let lat: i32 = if g.below(8) == 0 { g.next() as i32 } else { 485_000_000 + g.below(10_000_000) as i32 * if g.below(4) == 0 { -1 } else { 1 } };
    let lon: i32 = if g.below(8) == 0 { g.next() as i32 } else { 23_000_000 + g.below(10_000_000) as i32 * if g.below(4) == 0 { -1 } else { 1 } };
    p.extend_from_slice(&lat.to_le_bytes());
    p.extend_from_slice(&lon.to_le_bytes());
    p.extend_from_slice(&(g.below(500_000) as i32 - 10_000).to_le_bytes());
    for _ in 0..4 {
        let r = g.next() as u16;
        let v: u16 = *g.pick(&[0u16, 0xFFFF, 58, 120, 3599, r]);
        p.extend_from_slice(&v.to_le_bytes());
    }
    p.push(g.below(10) as u8);
    p.push(g.below(40) as u8);
    if g.below(3) != 0 {
        p.extend_from_slice(&(g.below(500_000) as i32 + 40_000).to_le_bytes());
        for _ in 0..4 {
            let v: u32 = if g.below(5) == 0 { 0 } else { g.below(3000) as u32 };
            p.extend_from_slice(&v.to_le_bytes());
        }
        p.extend_from_slice(&g.bytes(3));
    }
    let n = if g.below(5) == 0 { g.below(p.len() as u64 + 1) as usize } else { p.len() };
    p.truncate(n);
    p
}

fn mav_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x4D41_564C);
    for _ in 0..1000 {
        let n = g.below(300) as usize;
        let b = g.bytes(n);
        let mut i = W::new();
        i.x(&b);
        let mut o = W::new();
        o.t(mav::x25(&b));
        for id in 0..300u32 {
            if let Some(e) = mav::crc_extra(id) {
                o.t(id).t(e);
            }
        }
        c.case("rv_x25", &i, &o);
    }
    for _ in 0..4000 {
        let s = mav_stream(&mut g);
        let mut p = Parser::new();
        let mut i = W::new();
        let mut o = W::new();
        let mut pos = 0;
        let mut chunks = Vec::new();
        while pos < s.len() {
            let k = 1 + { let m = if g.below(3) == 0 { 5 } else { 400 }; g.below(m) } as usize;
            let e = (pos + k).min(s.len());
            chunks.push(s[pos..e].to_vec());
            pos = e;
        }
        i.t(chunks.len());
        for ch in &chunks {
            i.x(ch);
            let fr = p.push(ch);
            o.t(fr.len());
            for f in &fr {
                o.t(f.seq).t(f.system_id).t(f.component_id).t(f.msg_id).x(&f.payload);
            }
            o.t(p.frames).t(p.bad_crc).t(p.unknown).t(p.dropped_bytes);
        }
        c.case("rv_mav_parser", &i, &o);
    }
    for _ in 0..2000 {
        let (sys, comp) = (g.next() as u8, g.next() as u8);
        let mut s = Sender::new(sys, comp);
        let mut i = W::new();
        let mut o = W::new();
        i.t(sys).t(comp);
        let n = 1 + g.below(8);
        i.t(n);
        for _ in 0..n {
            match g.below(3) {
                0 => {
                    i.t(0);
                    o.x(&s.heartbeat());
                }
                1 => {
                    let r = g.next() as u32;
                    let (ts, tc, id) = (g.next() as u8, g.next() as u8, *g.pick(&[24u32, 124, 16_777_217, r]));
                    let r = g.next() as u32;
                    let iv = *g.pick(&[1_000_000u32, 0, u32::MAX, r]);
                    i.t(1).t(ts).t(tc).t(id).t(iv);
                    o.x(&s.set_message_interval(ts, tc, id, iv));
                }
                _ => {
                    let r = g.below(800) as usize;
                    let len = *g.pick(&[0usize, 1, 179, 180, 181, 359, 360, 361, 540, 719, 720, 721, 1029, r]);
                    let b = g.bytes(len);
                    i.t(2).x(&b);
                    let fr = s.rtcm(&b);
                    o.t(fr.len());
                    for f in &fr {
                        o.x(f);
                    }
                }
            }
        }
        c.case("rv_mav_sender", &i, &o);
    }
    for _ in 0..8000 {
        let p = if g.below(10) == 0 { { let n = g.below(60) as usize; g.bytes(n) } } else { gps_raw_payload(&mut g) };
        let now: i64 = match g.below(4) {
            0 => g.next() as i64,
            1 => -1,
            _ => 1_790_000_000_000 + g.below(1_000_000_000) as i64,
        };
        let mut i = W::new();
        i.x(&p).t(now);
        let r: GpsRaw = mav::decode_gps_raw(&p).unwrap();
        let mut o = W::new();
        o.t(r.time_usec).f(r.lat).f(r.lon).f(r.alt_msl).of(r.alt_ellipsoid).of(r.hdop).of(r.vdop).of(r.speed_ms).of(r.course_deg);
        o.t(r.fix_type).t(r.satellites).of(r.h_acc).of(r.v_acc).t(mav::gga_quality(r.fix_type));
        let mut text = String::new();
        for l in mav::to_nmea(&r, now) {
            text.push_str(&l);
            text.push_str("\r\n");
        }
        o.x(text.as_bytes());
        c.case("rv_mav_gps", &i, &o);
    }
}

pub fn tout<O: Write>(c: &mut Corpus<O>, veut: &dyn Fn(&str) -> bool) {
    if veut("nmea") {
        phrases(c);
    }
    if veut("demux") {
        demux_cases(c);
    }
    if veut("fix") {
        fix_cases(c);
    }
    if veut("mavlink") {
        mav_cases(c);
    }
}
