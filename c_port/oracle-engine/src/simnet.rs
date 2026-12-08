//! gnss_engine::simnet : dispositions de bases, poids d'un plan, réseaux simulés (mondes,
//! mesures, vérité), fichier de vérité JSON écrit puis relu, et textes JSON altérés.

use crate::models::{atmosphere, atmosphere_in, geo_in};
use crate::obs::epoch_out;
use crate::products::nav_out;
use crate::sim::{config_in, rand_config, truth_out};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::models::Geodetic;
use gnss_engine::sim::Motion;
use gnss_engine::simatmo::Atmosphere;
use gnss_engine::simnet::*;
use std::collections::BTreeMap;
use std::io::Write;

fn motion_in(i: &mut W, m: &Motion) {
    match *m {
        Motion::Static => i.t(0),
        Motion::Circle { radius_m, period_s } => i.t(1).f(radius_m).f(period_s),
        Motion::Step { at_s, enu } => i.t(2).f(at_s).f(enu[0]).f(enu[1]).f(enu[2]),
        Motion::Line { speed_mps, azimuth, length_m } => i.t(3).f(speed_mps).f(azimuth).f(length_m),
    };
}

const NAMES: [&str; 8] = ["BASE", "ROV1", "é\"q\"", "a\\b", "\u{1}\t\n", "", "MLVL", "😀x"];

fn json_out(o: &mut W, t: &NetworkTruth) {
    let j = t.to_json().expect("json");
    o.x(&j);
    match NetworkTruth::from_json(&j) {
        Ok(back) => {
            o.t(0).x(&back.to_json().expect("json"));
        }
        Err(_) => {
            o.t("E");
        }
    }
}

fn f_any(g: &mut Rng) -> f64 {
    match g.below(4) {
        0 => g.f64_any(),
        _ => g.f64_in(1e4),
    }
}

/// Vérité construite à la main (valeurs quelconques), pour l'écriture et les altérations.
fn rand_truth(g: &mut Rng) -> NetworkTruth {
    let mut a = atmosphere(g);
    if g.below(5) == 0 {
        a.t0.frac = f64::NAN;
    }
    let receivers = (0..g.range_i(0, 3))
        .map(|_| ReceiverTruth {
            name: g.pick(&NAMES).to_string(),
            role: if g.below(2) == 0 { Role::Base } else { Role::Rover },
            obs: format!("{}.obs", g.pick(&NAMES)),
            lat_deg: f_any(g),
            lon_deg: f_any(g),
            h_m: f_any(g),
            ecef: [f_any(g), f_any(g), f_any(g)],
            east_km: f_any(g),
            north_km: f_any(g),
            arp_h_m: f_any(g),
            receiver_seed: g.next() >> g.below(64),
            moving: g.below(2) == 0,
            epochs: (0..g.range_i(0, 3))
                .map(|_| EpochRecord {
                    t_s: f_any(g),
                    ecef: [f_any(g), f_any(g), f_any(g)],
                    clock_s: f_any(g),
                    zhd_m: f_any(g),
                    zwd_m: f_any(g),
                    sats: (0..g.range_i(0, 3))
                        .map(|_| {
                            let mut amb = BTreeMap::new();
                            for _ in 0..g.range_i(0, 4) {
                                amb.insert(g.pick(&["1C", "2W", "5Q", "7Q", "é", ""]).to_string(), g.next() as i64 >> g.below(64));
                            }
                            SatRecord {
                                sat: g.pick(&["G05", "E11", "R24", "C30", "J01", ""]).to_string(),
                                az_deg: f_any(g),
                                el_deg: f_any(g),
                                stec_tecu: f_any(g),
                                vtec_tecu: f_any(g),
                                tropo_m: f_any(g),
                                range_m: f_any(g),
                                sat_clock_m: f_any(g),
                                orbit_m: f_any(g),
                                windup_cycles: f_any(g),
                                amb,
                            }
                        })
                        .collect(),
                })
                .collect(),
        })
        .collect();
    NetworkTruth {
        format: TRUTH_FORMAT.to_string(),
        start_utc: g.pick(&["2026-11-06T00:00:00.000Z", "", "x\u{7f}y"]).to_string(),
        start_gps_week: g.next() as i64 >> g.below(64),
        start_gps_tow: f_any(g),
        duration_s: f_any(g),
        interval_s: f_any(g),
        seed: g.next() >> g.below(64),
        orbit_errors: g.below(2) == 0,
        noise_code_m: f_any(g),
        noise_phase_m: f_any(g),
        center: Center { lat_deg: f_any(g), lon_deg: f_any(g), h_m: f_any(g) },
        plane_radius_km: 6371.0,
        atmosphere: a,
        nav: "brdc.nav".into(),
        receivers,
    }
}

fn truth_in(i: &mut W, t: &NetworkTruth) {
    i.x(t.format.as_bytes()).x(t.start_utc.as_bytes()).t(t.start_gps_week).f(t.start_gps_tow).f(t.duration_s);
    i.f(t.interval_s).t(t.seed).b(t.orbit_errors).f(t.noise_code_m).f(t.noise_phase_m);
    i.f(t.center.lat_deg).f(t.center.lon_deg).f(t.center.h_m).f(t.plane_radius_km);
    atmosphere_in(i, &t.atmosphere);
    i.x(t.nav.as_bytes()).t(t.receivers.len());
    for r in &t.receivers {
        i.x(r.name.as_bytes()).t(r.role as u8).x(r.obs.as_bytes()).f(r.lat_deg).f(r.lon_deg).f(r.h_m);
        i.f(r.ecef[0]).f(r.ecef[1]).f(r.ecef[2]).f(r.east_km).f(r.north_km).f(r.arp_h_m).t(r.receiver_seed).b(r.moving);
        i.t(r.epochs.len());
        for e in &r.epochs {
            i.f(e.t_s).f(e.ecef[0]).f(e.ecef[1]).f(e.ecef[2]).f(e.clock_s).f(e.zhd_m).f(e.zwd_m).t(e.sats.len());
            for s in &e.sats {
                i.x(s.sat.as_bytes());
                for v in [s.az_deg, s.el_deg, s.stec_tecu, s.vtec_tecu, s.tropo_m, s.range_m, s.sat_clock_m, s.orbit_m, s.windup_cycles] {
                    i.f(v);
                }
                i.t(s.amb.len());
                for (k, v) in &s.amb {
                    i.x(k.as_bytes()).t(*v);
                }
            }
        }
    }
}

/// Objet `"name":{a:1,b:2}` → tableau `"name":[1,2]` (forme séquence de serde).
fn to_seq(s: &str, name: &str) -> String {
    let key = format!("\"{name}\":{{");
    let Some(p) = s.find(&key) else { return s.to_string() };
    let start = p + key.len();
    let Some(end) = s[start..].find('}').map(|e| start + e) else { return s.to_string() };
    let vals: Vec<&str> = s[start..end].split(',').map(|kv| kv.split_once(':').map_or(kv, |x| x.1)).collect();
    format!("{}\"{name}\":[{}]{}", &s[..p], vals.join(","), &s[end + 1..])
}

fn rand_number(g: &mut Rng) -> String {
    match g.below(4) {
        0 => g
            .pick(&[
                "1e400", "-1e400", "1e-400", "123456789012345678901234567890", "0.1e1", "1E+2", "-0", "00", "1.", ".5", "18446744073709551615",
                "18446744073709551616", "-9223372036854775808", "-9223372036854775809", "1.7976931348623157e308", "2.2250738585072014e-308",
                "4.9e-324", "1e-7", "0.000001", "1e16", "1e15", "-", "1e", "1e+", "2.5e-3x", "0e999999999999", "1e2147483648",
                "1e-2147483649", "0.00000000000000000000000000000000000001e-300", "9007199254740993", "-0.0", "1.0e-0",
            ])
            .to_string(),
        1 => {
            let n = g.range_i(1, 30) as usize;
            let mut s: String = (0..n).map(|_| char::from(b'0' + g.below(10) as u8)).collect();
            if s.len() > 1 && s.starts_with('0') {
                s.replace_range(0..1, "1");
            }
            if g.below(2) == 0 {
                let p = g.below(s.len() as u64) as usize + 1;
                if p < s.len() {
                    s.insert(p, '.');
                }
            }
            if g.below(2) == 0 {
                s.push_str(&format!("e{}", g.range_i(-340, 320)));
            }
            if g.below(3) == 0 {
                s.insert(0, '-');
            }
            s
        }
        _ => format!("{:e}", g.f64_any()).replace("inf", "1e999").replace("NaN", "null"),
    }
}

fn mutate_json(g: &mut Rng, s: &str) -> Vec<u8> {
    let mut b = s.as_bytes().to_vec();
    match g.below(16) {
        0 => {}
        1 => {
            for _ in 0..g.range_i(1, 6) {
                let p = g.below(b.len() as u64 + 1) as usize;
                b.insert(p, *g.pick(&[b' ', b'\n', b'\t', b'\r']));
            }
        }
        2 => {
            if !b.is_empty() {
                let p = g.below(b.len() as u64) as usize;
                b[p] = *g.pick(&[b' ', b'{', b'}', b'[', b']', b',', b':', b'"', b'\\', b'0', b'e', b'-', b'.', b'n', 1, 0xC3, 0xFF]);
            }
        }
        3 => {
            if !b.is_empty() {
                let p = g.below(b.len() as u64) as usize;
                b.remove(p);
            }
        }
        4 => b.truncate(g.below(b.len() as u64 + 1) as usize),
        5 => {
            let t = s.replacen(*g.pick(&["\"seed\":", "\"nav\":", "\"t0\":", "\"rays\":", "\"bump\":", "\"amb\":", "\"name\":"]), "\"inconnu\":", 1);
            b = t.into_bytes();
        }
        6 => {
            let ins = *g.pick(&[
                "\"nav\":\"x\",",
                "\"zz\":[1,{\"a\":[]},\"\\u00e9\\ud83d\\ude00\",-0.5e-3,true,null,[[[[]]]]],",
                "\"zz\":[1,],",
                "\"zz\":{\"a\":1,},",
                "\"zz\":\"\\x\",",
                "\"zz\":\u{1},",
                "\"zz\":01,",
                "\"zz\":nul,",
                "\"\\u0066ormat\":\"y\",",
                "\"zz\":\"\u{ff}\",",
            ]);
            let mut t = s.to_string();
            let p = if g.below(2) == 0 { 1 } else { t.find("\"tropo\":{").map_or(1, |x| x + 9) };
            t.insert_str(p.min(t.len()), ins);
            b = t.into_bytes();
        }
        7 => {
            let r = *g.pick(&[
                "\"role\":{\"base\":null}",
                "\"role\": { \"rover\" : null } ",
                "\"role\":\"Base\"",
                "\"role\":{\"base\":0}",
                "\"role\":{\"base\":null,}",
                "\"role\":\"\\u0062ase\"",
            ]);
            b = s.replacen("\"role\":\"base\"", r, 1).replacen("\"role\":\"rover\"", r, 1).into_bytes();
        }
        8 | 9 | 10 => {
            // Remplace un nombre (après un « : » ou dans un tableau) par un nombre quelconque.
            let t = s.to_string();
            let starts: Vec<usize> = t
                .char_indices()
                .filter(|(i, c)| (c.is_ascii_digit() || *c == '-') && *i > 0 && matches!(t.as_bytes()[i - 1], b':' | b'[' | b','))
                .map(|(i, _)| i)
                .collect();
            if let Some(&p) = (!starts.is_empty()).then(|| g.pick(&starts)) {
                let e = t[p..].find(|c: char| !(c.is_ascii_digit() || matches!(c, '-' | '+' | '.' | 'e' | 'E'))).map_or(t.len(), |x| p + x);
                let mut u = t.clone();
                u.replace_range(p..e, &rand_number(g));
                b = u.into_bytes();
            }
        }
        11 => {
            let t = match g.below(4) {
                0 => to_seq(s, "center"),
                1 => to_seq(&to_seq(s, "origin"), "t0"),
                2 => to_seq(s, "tropo"),
                _ => to_seq(s, "bump"),
            };
            b = t.into_bytes();
        }
        12 => {
            let t = s
                .replacen("\"G", "\"\\u0047", 1)
                .replacen("brdc.nav", *g.pick(&["brdc\\/nav\\ud83d\\ude00", "\\ud800", "\\udc00x", "\\ud83dx", "a\\u00", "\\b\\f\\n\\r\\t\\\"\\\\"]), 1);
            b = t.into_bytes();
        }
        13 => {
            let t = s.replacen("null", *g.pick(&["{\"amplitude_tecu\":1,\"east_km\":2,\"north_km\":3,\"radius_km\":4,\"speed_east_kmh\":5,\"speed_north_kmh\":6}", "nul", "[]", "{}"]), 1);
            b = t.into_bytes();
        }
        14 => {
            // Option absente (bump/wave) : None ; champ obligatoire absent : erreur.
            let t = s.replacen("\"bump\":null,", "", 1).replacen(*g.pick(&["\"wave\":null,", "\"sec\":", "\"rays\":\"shell\","]), "", 1);
            b = t.into_bytes();
        }
        _ => {
            let mut t = s.trim_end().to_string();
            t.push_str(*g.pick(&["  \n", " x", "{}", "\u{0}"]));
            b = t.into_bytes();
        }
    }
    b
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x5_1E7);
    // Dispositions et poids.
    for _ in 0..400 {
        let side = g.f64_any();
        let (nx, ny) = (g.below(7) as usize, g.below(7) as usize);
        let sp = if g.below(6) == 0 { g.f64_any() } else { g.f64_in(50.0) };
        let seed = g.next();
        let mut i = W::new();
        i.f(side).t(nx).t(ny).f(sp).t(seed);
        let mut o = W::new();
        for v in [triangle(side), grid(nx, ny, sp), sparse(nx, ny, sp, seed)] {
            o.t(v.len());
            for (e, n) in v {
                o.fc(e).fc(n);
            }
        }
        let pts: Vec<(f64, f64)> = (0..4)
            .map(|k| match g.below(5) {
                0 => (g.f64_any(), g.f64_any()),
                1 if k == 2 => (0.0, 0.0),
                _ => (g.f64_in(100.0), g.f64_in(100.0)),
            })
            .collect();
        for p in &pts {
            i.f(p.0).f(p.1);
        }
        match plane_weights(pts[0], pts[1], pts[2], pts[3]) {
            Some(w) => o.fc(w[0]).fc(w[1]).fc(w[2]),
            None => o.none(),
        };
        let (a, b) = (
            Geodetic { lat: g.f64_in(1.5), lon: g.f64_in(3.1), h: g.f64_in(1e3) },
            Geodetic { lat: g.f64_in(1.5), lon: g.f64_in(3.1), h: g.f64_in(1e3) },
        );
        geo_in(&mut i, &a);
        geo_in(&mut i, &b);
        o.fc(distance_km(&a, &b));
        c.case("sn_layout", &i, &o);
    }
    // Réseaux simulés.
    for k in 0..120 {
        let mut world = rand_config(&mut g, k);
        world.duration_s = *g.pick(&[0.0, 30.0, 60.0]);
        world.interval_s = 30.0;
        world.atmosphere = None;
        let center = Geodetic { lat: g.f64_in(1.0), lon: g.f64_in(3.0), h: 100.0 };
        let mut cfg = NetworkConfig::new(center, world.clone());
        if g.below(2) == 0 {
            cfg.atmosphere = atmosphere(&mut g);
        }
        let nr = g.range_i(0, 3) as usize;
        for j in 0..nr {
            let marker = Geodetic { lat: center.lat + g.f64_in(0.002), lon: center.lon + g.f64_in(0.002), h: g.f64_in(300.0).abs() };
            let name = if j == 0 { "BASE".to_string() } else { format!("{}{j}", g.pick(&NAMES)) };
            let mut r = if g.below(3) == 0 {
                NetReceiver::rover(&name, marker, Motion::Circle { radius_m: 20.0, period_s: 300.0 })
            } else {
                NetReceiver::base(&name, marker)
            };
            r.arp_h = g.f64_in(2.0).abs();
            r.receiver_seed = if g.below(2) == 0 { 0 } else { g.next() % 1000 };
            r.clock_s = if g.below(3) == 0 { Some(g.f64_in(1e-4)) } else { None };
            cfg.receivers.push(r);
        }
        let mut i = W::new();
        config_in(&mut i, &world);
        geo_in(&mut i, &center);
        atmosphere_in(&mut i, &cfg.atmosphere);
        i.t(nr);
        for r in &cfg.receivers {
            i.x(r.name.as_bytes()).t(r.role as u8);
            geo_in(&mut i, &r.marker);
            motion_in(&mut i, &r.motion);
            i.f(r.arp_h).t(r.receiver_seed).of(r.clock_s);
        }
        let mut o = W::new();
        for k in 0..=nr {
            o.t(cfg.receiver_seed(k));
            match cfg.receiver_config(k) {
                Some(w) => o.f(w.clk_rcv_s).t(w.receiver_seed).f(w.arp_offset_enu[2]),
                None => o.none(),
            };
        }
        for r in &cfg.receivers {
            let (e, n) = cfg.plane_km(r);
            o.fc(e).fc(n);
        }
        let run = simulate(&cfg);
        nav_out(&mut o, &run.nav);
        o.t(run.receivers.len());
        for r in &run.receivers {
            o.x(r.receiver.name.as_bytes()).t(r.receiver_seed).t(r.obs.len());
            for e in &r.obs {
                epoch_out(&mut o, e);
            }
            for t in &r.truth {
                truth_out(&mut o, t);
            }
        }
        for name in ["BASE", "ROV1", "x"] {
            o.ob(run.receiver(name).map(|r| r.receiver.role == Role::Base));
        }
        let truth = NetworkTruth::from_run(&cfg, &run);
        json_out(&mut o, &truth);
        for name in ["BASE", "nope"] {
            match truth.receiver(name) {
                Some(r) => {
                    for k in 0..=r.epochs.len() {
                        match r.plane_km(&cfg.atmosphere, k) {
                            Some((e, n)) => o.fc(e).fc(n),
                            None => o.none(),
                        };
                    }
                    if let Some(e) = r.epochs.first() {
                        match e.sats.first() {
                            Some(s) => {
                                o.ob(e.sat(&s.sat).map(|x| x.sat == s.sat)).fc(s.iono_m(1.57542e9));
                            }
                            None => {
                                o.none();
                            }
                        }
                        o.ob(e.sat("Z99").map(|_| true));
                    }
                }
                None => {
                    o.none();
                }
            }
        }
        c.case("sn_simulate", &i, &o);
    }
    // Vérité quelconque : écriture, relecture, textes altérés.
    for _ in 0..3000 {
        let t = rand_truth(&mut g);
        let mut i = W::new();
        truth_in(&mut i, &t);
        let mut o = W::new();
        json_out(&mut o, &t);
        let j = String::from_utf8(t.to_json().expect("json")).expect("utf8");
        let bad = mutate_json(&mut g, &j);
        i.x(&bad);
        match NetworkTruth::from_json(&bad) {
            Ok(x) => {
                o.t(0).x(&x.to_json().expect("json"));
            }
            Err(_) => {
                o.t("E");
            }
        }
        c.case("sn_json", &i, &o);
    }
    // Écriture des flottants (zmij) : puissances de deux, valeurs à mi-chemin sur 17 chiffres.
    let mut vals: Vec<f64> = (-1074..=1023).map(|e| 2f64.powi(e)).collect();
    for _ in 0..3000 {
        let n = (1_000_000_000_000_000 + g.below(1_251_799_813_685_248)) as f64;
        vals.push(n + *g.pick(&[0.25, 0.75, 0.5]));
        vals.push(-(n / 2.0f64.powi(g.range_i(0, 40) as i32)));
        vals.push(f64::from_bits(g.next()));
    }
    for chunk in vals.chunks(900) {
        let mut t = rand_truth(&mut g);
        t.receivers.truncate(1);
        let sats: Vec<SatRecord> = chunk
            .chunks(9)
            .map(|v| SatRecord {
                sat: "G01".into(),
                az_deg: v[0],
                el_deg: *v.get(1).unwrap_or(&0.0),
                stec_tecu: *v.get(2).unwrap_or(&0.0),
                vtec_tecu: *v.get(3).unwrap_or(&0.0),
                tropo_m: *v.get(4).unwrap_or(&0.0),
                range_m: *v.get(5).unwrap_or(&0.0),
                sat_clock_m: *v.get(6).unwrap_or(&0.0),
                orbit_m: *v.get(7).unwrap_or(&0.0),
                windup_cycles: *v.get(8).unwrap_or(&0.0),
                amb: BTreeMap::new(),
            })
            .collect();
        if t.receivers.is_empty() {
            t.receivers.push(rand_truth(&mut g).receivers.pop().unwrap_or(ReceiverTruth {
                name: "X".into(),
                role: Role::Base,
                obs: "X.obs".into(),
                lat_deg: 0.0,
                lon_deg: 0.0,
                h_m: 0.0,
                ecef: [0.0; 3],
                east_km: 0.0,
                north_km: 0.0,
                arp_h_m: 0.0,
                receiver_seed: 0,
                moving: false,
                epochs: Vec::new(),
            }));
        }
        t.receivers[0].epochs = vec![EpochRecord { t_s: 0.0, ecef: [0.0; 3], clock_s: 0.0, zhd_m: 0.0, zwd_m: 0.0, sats }];
        let mut i = W::new();
        truth_in(&mut i, &t);
        let mut o = W::new();
        json_out(&mut o, &t);
        i.x(b"{}");
        o.t("E");
        c.case("sn_json", &i, &o);
    }
    let _ = Atmosphere::new(Geodetic { lat: 0.0, lon: 0.0, h: 0.0 }, gnss_engine::time::Epoch::new(0, 0.0));
}
