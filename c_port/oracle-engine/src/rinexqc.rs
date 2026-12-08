//! gnss_engine::rinexqc : fichiers d'observations générés puis altérés.

use crate::tok::{Corpus, Rng, W};
use gnss_engine::rinexqc::*;
use std::io::Write;

fn h(content: &str, label: &str) -> String {
    format!("{content:<60}{label}\n")
}

const TYPES: [&str; 14] = ["C1C", "L1C", "S1C", "D1C", "C2W", "L2W", "C5Q", "L5Q", "S5Q", "X1A", "C0C", "L1c", "Q1C", "C7Q"];

fn sample(g: &mut Rng) -> String {
    let mut s = String::new();
    let version = *g.pick(&["3.05", "3.04", "4.02", "4.01", "3.05", "2.11", "abc", "", "NaN", "3.00"]);
    let ftype = if g.below(15) == 0 { "N" } else { "O" };
    s += &h(&format!("{version:>9}{:11}{ftype:<20}{:<20}", "", "M: Mixed"), "RINEX VERSION / TYPE");
    let opt = |g: &mut Rng| g.below(12) != 0;
    if opt(g) {
        s += &h(&format!("{:<20}{:<20}{:<20}", "essai", "RTK Community", "20261106 120000 UTC"), "PGM / RUN BY / DATE");
    }
    if g.below(4) == 0 {
        s += &h("un commentaire", "COMMENT");
    }
    if opt(g) {
        s += &h(*g.pick(&["TEST00FRA", "  BASE é  ", ""]), "MARKER NAME");
    }
    match g.below(5) {
        0 => {}
        1 => s += &h("", "MARKER TYPE"),
        _ => s += &h("GEODETIC", "MARKER TYPE"),
    }
    if opt(g) {
        s += &h(&format!("{:<20}{:<40}", "", "RTK Community"), "OBSERVER / AGENCY");
    }
    if opt(g) {
        s += &h(&format!("{:<20}{:<20}{:<20}", "", "SEPT MOSAIC-X5", ""), "REC # / TYPE / VERS");
    }
    if opt(g) {
        s += &h(&format!("{:<20}{:<20}", "", "TWIVSP6037L     NONE"), "ANT # / TYPE");
    }
    match g.below(6) {
        0 => {}
        1 => s += &h("  4201000.0000  x77000.0000 4779000.0000", "APPROX POSITION XYZ"),
        _ => s += &h(&format!("{:14.4}{:14.4}{:14.4}", 4_201_000.0, 177_000.0, 4_779_000.0), "APPROX POSITION XYZ"),
    }
    if opt(g) {
        s += &h(&format!("{:14.4}{:14.4}{:14.4}", 0.0, 0.0, 0.0), "ANTENNA: DELTA H/E/N");
    }
    let mut systems: Vec<(char, Vec<&str>)> = Vec::new();
    let nsys = g.range_i(0, 4);
    for _ in 0..nsys {
        let c = *g.pick(&['G', 'R', 'E', 'C', 'J', 'S', 'I', 'X', 'G']);
        let nt = g.range_i(1, 17) as usize;
        let ts: Vec<&str> = (0..nt)
            .map(|_| if g.below(8) == 0 { *g.pick(&TYPES) } else { *g.pick(&TYPES[..9]) })
            .collect();
        let declared = if g.below(8) == 0 { nt + 1 } else { nt };
        let mut first = true;
        for chunk in ts.chunks(13) {
            let mut line = if first {
                if g.below(20) == 0 {
                    format!("{c}  x{:>2}", declared % 100)
                } else {
                    format!("{c}  {declared:3}")
                }
            } else {
                "      ".to_string()
            };
            for t in chunk {
                line += &format!(" {t}");
            }
            s += &h(&line, "SYS / # / OBS TYPES");
            first = false;
            if g.below(10) == 0 {
                s += &h("au milieu", "COMMENT");
            }
        }
        systems.push((c, ts));
    }
    if g.below(3) != 0 {
        s += &h("DBHZ", "SIGNAL STRENGTH UNIT");
    }
    let interval: f64 = *g.pick(&[1.0, 1.0, 30.0, 0.5, -1.0, 0.0]);
    match g.below(5) {
        0 => {}
        1 => s += &h("  abc", "INTERVAL"),
        _ => s += &h(&format!("{:10.3}", interval), "INTERVAL"),
    }
    let sysname = *g.pick(&["GPS", "GPS", "", "GLO"]);
    match g.below(8) {
        0 => {}
        1 => s += &h("  2026    13     6    12     0    0.0000000     GPS", "TIME OF FIRST OBS"),
        2 => s += &h("  2026    xx     6    12     0    0.0000000     GPS", "TIME OF FIRST OBS"),
        _ => s += &h(&format!("  2026    11     6    12     0    0.0000000     {sysname}"), "TIME OF FIRST OBS"),
    }
    if g.below(2) == 0 {
        for (c, _) in &systems {
            if g.below(4) != 0 {
                s += &h(&format!("{c}"), "SYS / PHASE SHIFT");
            }
        }
    }
    if systems.iter().any(|(c, _)| *c == 'R') || g.below(10) == 0 {
        if g.below(4) != 0 {
            s += &h(" 1 R01  1", "GLONASS SLOT / FRQ #");
        }
        if g.below(4) != 0 {
            s += &h(" C1C    0.000", "GLONASS COD/PHS/BIS");
        }
    }
    if g.below(4) != 0 {
        s += &h(&format!("{:6}", 18), "LEAP SECONDS");
    }
    if g.below(10) == 0 {
        s += &h("", "ETIQUETTE INCONNUE");
    }
    if g.below(10) != 0 {
        s += &h("", "END OF HEADER");
    }
    let nep = g.range_i(0, 25);
    let mut sec = 0.0f64;
    for _ in 0..nep {
        sec += *g.pick(&[interval.abs().max(0.5), interval.abs().max(0.5), 3.0, 0.0, -1.0, 30.0]);
        let mm = (sec / 60.0).floor().clamp(0.0, 59.0);
        let ss = sec - 60.0 * mm;
        let flag = *g.pick(&[0, 0, 0, 1, 4, 5]);
        let sats: Vec<(char, u32)> = (0..g.range_i(0, 6))
            .map(|_| {
                let (c, _) = if systems.is_empty() { ('G', vec![]) } else { systems[g.below(systems.len() as u64) as usize].clone() };
                (if g.below(20) == 0 { 'Z' } else { c }, g.range_i(1, 3) as u32)
            })
            .collect();
        let nsat_decl = if g.below(10) == 0 { sats.len() + 1 } else { sats.len() };
        if g.below(25) == 0 {
            s += &format!("> 2026 11 06 12 {:02}{:11.7}  x{:3}\n", mm as u32, ss, nsat_decl);
        } else {
            s += &format!("> 2026 11 06 12 {:02}{:11.7}  {flag}{:3}\n", mm as u32, ss, nsat_decl);
        }
        if flag > 1 {
            for _ in 0..nsat_decl {
                s += &h("evenement", "COMMENT");
            }
            continue;
        }
        for (c, prn) in &sats {
            let nt = systems.iter().find(|(x, _)| x == c).map(|(_, t)| t.len()).unwrap_or(2);
            let mut line = if g.below(30) == 0 { format!("{c} {prn}") } else { format!("{c}{prn:02}") };
            for k in 0..nt {
                match g.below(10) {
                    0 => line += &format!("{:16}", ""),
                    1 if g.below(5) == 0 => line += &format!("{:>14}  ", "1.2.3"),
                    _ => {
                        let lli = *g.pick(&[' ', ' ', '1', '0', '3', 'x']);
                        line += &format!("{:14.3}{lli}7", 2.1e7 + k as f64);
                    }
                }
            }
            if g.below(15) == 0 {
                line += "       en trop";
            }
            s += &format!("{}\n", line.trim_end());
        }
    }
    s
}

/// Altérations qui gardent un texte UTF-8 valide.
fn mutate(g: &mut Rng, s: String) -> String {
    let mut lines: Vec<String> = s.split('\n').map(|x| x.to_string()).collect();
    let k = g.below(4);
    for _ in 0..k {
        if lines.is_empty() {
            break;
        }
        let i = g.below(lines.len() as u64) as usize;
        match g.below(8) {
            0 => {
                lines.remove(i);
            }
            1 => {
                let l = lines[i].clone();
                lines.insert(i, l);
            }
            2 => {
                let j = g.below(lines.len() as u64) as usize;
                lines.swap(i, j);
            }
            3 => lines[i].push_str(&" ".repeat(30)),
            4 => lines[i].push('\r'),
            5 => {
                let chars: Vec<char> = lines[i].chars().collect();
                if !chars.is_empty() {
                    let p = g.below(chars.len() as u64) as usize;
                    let r = *g.pick(&['é', '>', '\t', '0', 'x', ' ', 'G', '\u{3000}', '\u{0}', 'L']);
                    let mut c2 = chars.clone();
                    c2[p] = r;
                    lines[i] = c2.into_iter().collect();
                }
            }
            6 => {
                let cut: String = lines[i].chars().take(g.below(80) as usize).collect();
                lines[i] = cut;
            }
            _ => lines.insert(i, String::new()),
        }
    }
    let mut out = lines.join("\n");
    if g.below(10) == 0 {
        out = out.replace('\n', "\r\n");
    }
    if g.below(15) == 0 {
        let cut: String = out.chars().take(g.below(out.chars().count() as u64 + 1) as usize).collect();
        out = cut;
    }
    out
}

fn report(o: &mut W, r: &ObsReport) {
    o.x(r.version.as_bytes()).x(r.marker.as_bytes()).x(r.receiver.as_bytes()).x(r.antenna.as_bytes());
    o.t(r.epochs);
    for f in [&r.first, &r.last] {
        match f {
            Some(s) => o.x(s.as_bytes()),
            None => o.none(),
        };
    }
    match r.interval_s {
        Some(v) => o.f(v),
        None => o.none(),
    };
    o.t(r.gaps).t(r.missing_epochs);
    o.t(r.systems.len());
    for s in &r.systems {
        o.x(s.as_bytes());
    }
    o.t(r.obs_types.len());
    for (k, v) in &r.obs_types {
        o.x(k.as_bytes()).t(v.len());
        for t in v {
            o.x(t.as_bytes());
        }
    }
    o.t(r.errors).t(r.warnings).t(r.findings.len());
    for f in &r.findings {
        o.t(matches!(f.level, Level::Warning) as u8).t(f.line).x(f.message.as_bytes());
    }
    o.t(r.sats.len());
    for s in &r.sats {
        o.x(s.sat.as_bytes()).t(s.epochs).f(s.presence).t(s.obs.len());
        for (k, v) in &s.obs {
            o.x(k.as_bytes()).t(*v);
        }
        o.t(s.slips);
    }
    o.b(r.conform);
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x41E4_9C00);
    for k in 0..6000 {
        let s = sample(&mut g);
        let s = if k % 3 == 0 { s } else { mutate(&mut g, s) };
        let (mut i, mut o) = (W::new(), W::new());
        i.x(s.as_bytes());
        report(&mut o, &check_obs(&s));
        c.case("rinexqc", &i, &o);
    }
    for s in ["", "\n", "\r\n", "a", ">", &"x".repeat(200), "\u{feff}", "      é"] {
        let (mut i, mut o) = (W::new(), W::new());
        i.x(s.as_bytes());
        report(&mut o, &check_obs(s));
        c.case("rinexqc", &i, &o);
    }
}
