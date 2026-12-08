//! gnss_engine::crinex : compression Hatanaka (texte entier, ligne à ligne, écrivain par
//! morceaux) et décompression (avec limite), sur des RINEX écrits par gnss-engine, enrichis
//! (horloge du récepteur, époques d'événement, valeurs extrêmes, longues séries) puis altérés.

use crate::products::{mutate, rand_header, CREATED};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::crinex::*;
use gnss_engine::obs::{EpochObs, ObsSignal, SatObs};
use gnss_engine::products::write_rinex_obs_dated;
use gnss_engine::sat::{Sat, Signal, Sys};
use gnss_engine::time::Epoch;
use std::io::Write;

fn err_out(o: &mut W, e: &CrxError) {
    o.t("E").t(e.line).x(e.msg.as_bytes()).x(e.to_string().as_bytes());
}

fn res_out(o: &mut W, r: Result<String, CrxError>) {
    match r {
        Ok(s) => {
            o.x(s.as_bytes());
        }
        Err(e) => err_out(o, &e),
    }
}

/// Époques continues : satellites qui entrent et sortent, valeurs qui dérivent (séries
/// d'ordre 3 longues), signaux absents par moments.
fn epochs(g: &mut Rng, start: Epoch) -> Vec<EpochObs> {
    let n = *g.pick(&[0, 1, 2, 5, 12, 30]) as usize;
    let pool: Vec<Sat> = (0..g.range_i(1, 10))
        .map(|_| Sat::new(*g.pick(&[Sys::Gps, Sys::Galileo, Sys::Glonass, Sys::Beidou]), g.range_i(1, 36) as u8))
        .collect();
    let sigs = [Signal::new(1, 'C'), Signal::new(2, 'W'), Signal::new(5, 'Q'), Signal::new(2, 'P'), Signal::new(7, 'Q')];
    let base: Vec<(f64, f64, f64)> = pool.iter().map(|_| (2.0e7 + g.f64_in(5e6), g.f64_in(800.0), g.f64_in(1.0))).collect();
    let dt = *g.pick(&[1.0, 30.0, 0.5]);
    let mut out = Vec::new();
    for k in 0..n {
        let t = start.add_secs(k as f64 * dt);
        let mut ss: Vec<SatObs> = Vec::new();
        for (i, s) in pool.iter().enumerate() {
            if ss.iter().any(|x| x.sat == *s) || g.below(8) == 0 {
                continue;
            }
            let tt = k as f64 * dt;
            let (r0, v, a) = base[i];
            let r = r0 + v * tt + a * tt * tt;
            ss.push(SatObs {
                sat: *s,
                glo_channel: None,
                signals: sigs
                    .iter()
                    .enumerate()
                    .filter(|(j, _)| (i + j) % 3 != 2)
                    .map(|(j, sig)| ObsSignal {
                        sig: *sig,
                        code: if g.below(10) == 0 { None } else { Some(r + j as f64 * 1.5) },
                        phase: if g.below(10) == 0 { None } else { Some(r / 0.19 + j as f64 * 7.25) },
                        doppler: if g.below(4) == 0 { None } else { Some(-v / 0.19) },
                        cnr: if g.below(4) == 0 { None } else { Some(35.0 + (i + j) as f64) },
                        lock_ms: None,
                        slip: g.below(20) == 0,
                        half_cycle: g.below(20) == 0,
                    })
                    .collect(),
            });
        }
        out.push(EpochObs { t, station_id: 0, sats: ss });
    }
    out
}

/// Enrichit un RINEX : horloge du récepteur sur les lignes d'époque, événements, valeurs
/// extrêmes, indicateurs non ASCII.
fn enrich(g: &mut Rng, s: &str) -> String {
    let mut out = String::new();
    let clk_on = g.below(2) == 0;
    let mut clk = g.f64_in(1e-3);
    let mut in_body = false;
    for l in s.lines() {
        let mut l = l.to_string();
        if l.starts_with('>') && l.len() >= 35 {
            in_body = true;
            if clk_on && g.below(6) != 0 {
                clk += g.f64_in(1e-7);
                while l.chars().count() < 41 {
                    l.push(' ');
                }
                l.push_str(&format!("{clk:15.12}"));
            }
            if g.below(12) == 0 {
                let k = g.range_i(0, 3);
                out.push_str(&format!("> 2026 11 06 00 00 30.0000000  {}{:3}\n", g.pick(&["2", "3", "4", "5", "6"]), k));
                for j in 0..k {
                    out.push_str(&format!("COMMENT {j} é{:>40}COMMENT\n", ""));
                }
            }
        } else if in_body && g.below(25) == 0 && l.len() > 20 {
            let at = 3 + 16 * g.below(((l.len() - 3) / 16).max(1) as u64) as usize;
            if l.is_char_boundary(at) && l.len() >= at + 14 && l.is_char_boundary(at + 14) {
                let v = *g.pick(&["9999999999.999", "-999999999.999", "        -0.001", "         0.000", " 1234567890123", "99999999999999999999.999"]);
                l.replace_range(at..at + 14, v);
            }
        } else if in_body && g.below(40) == 0 && l.len() > 18 && l.is_char_boundary(17) && l.is_char_boundary(18) {
            l.replace_range(17..18, g.pick(&["\u{85}", "é", "\u{a0}", "7"]));
        }
        out.push_str(&l);
        out.push('\n');
    }
    out
}

fn rinex(g: &mut Rng) -> String {
    let mut h = rand_header(g);
    h.version = *g.pick(&[3.04, 3.05, 4.02, 3.05, 2.11]);
    let start = Epoch::from_gps(g.range_i(2200, 2500), g.range_i(0, 604_799) as f64 + *g.pick(&[0.0, 0.5]));
    let eps = epochs(g, start);
    let text = write_rinex_obs_dated(&h, &eps, CREATED);
    let text = if g.below(5) == 0 { text } else { enrich(g, &text) };
    if g.below(4) == 0 {
        mutate(g, &text)
    } else {
        text
    }
}

const PROGRAMS: [&str; 4] = ["gnss-engine 0.1.0", "", "RNX2CRX ver.4.1.0 très long nom de programme qui dépasse", "é"];
const DATES: [&str; 3] = ["06-Nov-26 16:25", "", "20261106 162500 UTC très longue"];

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0xC_41E7);
    for _ in 0..1500 {
        let text = rinex(&mut g);
        let prog = *g.pick(&PROGRAMS);
        let date = *g.pick(&DATES);
        let mut i = W::new();
        i.x(text.as_bytes()).x(prog.as_bytes()).x(date.as_bytes());
        let mut o = W::new();
        match compress(&text, prog, date) {
            Ok(crx) => {
                o.x(crx.as_bytes());
                res_out(&mut o, decompress(&crx));
                // Limite : juste en dessous, exacte, et petite.
                let full = decompress(&crx).map(|s| s.len()).unwrap_or(0);
                for lim in [full.saturating_sub(1), full, 100] {
                    o.t(lim);
                    res_out(&mut o, decompress_limited(&crx, lim));
                }
                // CRINEX altéré.
                let bad = mutate(&mut g, &crx);
                let bad = match g.below(8) {
                    0 => bad.replacen("3&", "12&", 1),
                    1 => bad.replacen("3&", "x&", 1),
                    2 => bad.replacen('>', "&", 1),
                    3 => bad.replacen("3.0", "2.0", 1),
                    _ => bad,
                };
                i.x(bad.as_bytes());
                res_out(&mut o, decompress(&bad));
            }
            Err(e) => {
                err_out(&mut o, &e);
                i.x(b"");
                res_out(&mut o, decompress(&text));
            }
        }
        c.case("crx_roundtrip", &i, &o);
    }
    // Compression ligne à ligne : `take` à des moments quelconques, lignes poussées malgré les
    // erreurs, `finish` à la fin.
    for _ in 0..600 {
        let text = rinex(&mut g);
        let mut cp = Compressor::new("p", "d");
        let mut i = W::new();
        let lines: Vec<&str> = text.lines().collect();
        i.t(lines.len());
        let mut o = W::new();
        for l in &lines {
            let take = g.below(5) == 0;
            i.x(l.as_bytes()).b(take);
            match cp.push_line(l) {
                Ok(()) => {
                    o.t(0);
                }
                Err(e) => err_out(&mut o, &e),
            }
            if take {
                o.x(cp.take().as_bytes());
            }
        }
        res_out(&mut o, cp.finish());
        c.case("crx_stream", &i, &o);
    }
    // Écrivain : le RINEX en morceaux quelconques (lignes coupées, UTF-8 coupé compris).
    for _ in 0..400 {
        let text = rinex(&mut g);
        let bytes = text.as_bytes();
        let mut w = CrxWriter::new(Vec::new(), "w", "d");
        let mut i = W::new();
        let mut o = W::new();
        let mut p = 0;
        let mut chunks = Vec::new();
        while p < bytes.len() {
            let n = (g.below(200) as usize + 1).min(bytes.len() - p);
            chunks.push(&bytes[p..p + n]);
            p += n;
        }
        i.t(chunks.len());
        let mut failed = false;
        for ch in &chunks {
            i.x(ch);
            if failed {
                continue;
            }
            match w.write(ch) {
                Ok(n) => {
                    o.t(n);
                }
                Err(e) => {
                    o.t("E").x(e.to_string().as_bytes());
                    failed = true;
                }
            }
        }
        if !failed {
            match w.finish() {
                Ok(v) => {
                    o.x(&v);
                }
                Err(e) => {
                    o.t("E").x(e.to_string().as_bytes());
                }
            }
        }
        c.case("crx_writer", &i, &o);
    }
    // Décompression de textes quelconques.
    for _ in 0..500 {
        let mut s = String::from("3.0                 COMPACT RINEX FORMAT                    CRINEX VERS   / TYPE\n");
        s.push_str(&format!("{:<60}CRINEX PROG / DATE\n", "x"));
        s.push_str(&format!("{:<60}SYS / # / OBS TYPES\n", format!("G{:>5} C1C L1C", g.range_i(0, 3))));
        s.push_str(&format!("{:<60}END OF HEADER\n", ""));
        for _ in 0..g.range_i(0, 8) {
            let l = match g.below(9) {
                0 => format!("> 2026 11 06 00 00  0.0000000  0{:3}      G01G02", g.range_i(0, 3)),
                1 => format!("{}&{}", g.range_i(0, 12), g.range_i(-1_000_000, 1_000_000)),
                2 => format!("{}", g.range_i(-5000, 5000)),
                3 => format!("3&{} 3&{}  1 2", g.range_i(0, 99_999_999), g.range_i(0, 99_999_999)),
                4 => format!("{} {}", g.range_i(-99, 99), g.range_i(-99, 99)),
                5 => "&".into(),
                6 => format!("               {}", g.range_i(0, 9)),
                7 => format!("> 2026 11 06 00 00 30.0000000  {}{:3}", g.range_i(0, 9), g.range_i(0, 3)),
                _ => String::new(),
            };
            s.push_str(&l);
            s.push('\n');
        }
        let lim = if g.below(3) == 0 { g.below(800) as usize } else { usize::MAX };
        let mut i = W::new();
        i.x(s.as_bytes()).t(lim);
        let mut o = W::new();
        res_out(&mut o, decompress_limited(&s, lim));
        c.case("crx_decompress", &i, &o);
    }
}
