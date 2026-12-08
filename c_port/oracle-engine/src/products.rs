//! gnss_engine::products : lecture et écriture des fichiers (RINEX, SP3, CLK, BIA, ANTEX),
//! fournisseur précis. Les textes viennent des écrivains Rust, altérés au hasard, ou sont
//! construits à la main (ANTEX).

use crate::combine::state_out;
use crate::eph::{rand_glo, rand_kepler};
use crate::models::{ep_in, str_in, v3_out};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::eph::{Ephemeris, NavStore};
use gnss_engine::obs::{EpochObs, ObsSignal, SatObs};
use gnss_engine::products::*;
use gnss_engine::provider::SatProvider;
use gnss_engine::sat::{Sat, Signal, Sys};
use gnss_engine::time::Epoch;
use std::io::Write;

pub const CREATED: f64 = 1_793_000_000.5;

pub fn eph_out(w: &mut W, e: &Ephemeris) {
    match e {
        Ephemeris::Kepler(k) => {
            w.t(0).t(k.sat.sys as u8).t(k.sat.prn).t(k.source as u8).t(k.iode).t(k.iodc);
            w.t(k.toe.sec).fc(k.toe.frac).t(k.toc.sec).fc(k.toc.frac);
            for v in [
                k.sqrt_a, k.e, k.i0, k.omega0, k.omega, k.m0, k.delta_n, k.omega_dot, k.idot, k.cuc, k.cus, k.crc, k.crs,
                k.cic, k.cis, k.af0, k.af1, k.af2, k.tgd[0], k.tgd[1],
            ] {
                w.fc(v);
            }
            w.t(k.ura_index).t(k.health).b(k.healthy);
        }
        Ephemeris::Glonass(g) => {
            w.t(1).t(g.sat.prn).t(g.channel).t(g.iode).t(g.toe.sec).fc(g.toe.frac);
            for v in g.pos.iter().chain(g.vel.iter()).chain(g.acc.iter()) {
                w.fc(*v);
            }
            w.fc(g.taun).fc(g.gamn).fc(g.dtaun).t(g.age_days).b(g.healthy);
        }
    }
}

pub fn nav_out(w: &mut W, nav: &NavStore) {
    let sats = nav.sats();
    w.t(sats.len());
    for s in sats {
        let all: Vec<&Ephemeris> = nav.all(s).collect();
        w.t(all.len());
        for e in all {
            eph_out(w, e);
        }
    }
}

/// Altère un texte : lignes supprimées, dupliquées, tronquées, caractères remplacés.
pub fn mutate(g: &mut Rng, s: &str) -> String {
    let mut lines: Vec<String> = s.lines().map(|l| l.to_string()).collect();
    let k = g.below(4);
    for _ in 0..k {
        if lines.is_empty() {
            break;
        }
        let i = g.below(lines.len() as u64) as usize;
        match g.below(7) {
            0 => {
                lines.remove(i);
            }
            1 => {
                let l = lines[i].clone();
                lines.insert(i, l);
            }
            2 => {
                let l = &mut lines[i];
                let cut = g.below(l.len() as u64 + 1) as usize;
                if l.is_char_boundary(cut) {
                    l.truncate(cut);
                }
            }
            3 => {
                let l = &mut lines[i];
                if !l.is_empty() {
                    let p = g.below(l.len() as u64) as usize;
                    if l.is_char_boundary(p) && l.is_char_boundary(p + 1) {
                        let c = *g.pick(&["x", " ", "9", "é", "-", "D", "nan", "\u{3000}"]);
                        l.replace_range(p..p + 1, c);
                    }
                }
            }
            4 => lines[i].push_str("   \r"),
            5 => lines.insert(i, "> 4 1".into()),
            _ => lines[i] = lines[i].replace('E', "D"),
        }
    }
    let mut out = lines.join(if g.below(5) == 0 { "\r\n" } else { "\n" });
    if g.below(3) != 0 {
        out.push('\n');
    }
    out
}

const OBS_TYPES_G: [&str; 8] = ["C1C", "L1C", "D1C", "S1C", "C2W", "L2W", "C5Q", "L5Q"];
const OBS_TYPES_E: [&str; 6] = ["C1C", "L1C", "S1C", "C5Q", "L5Q", "C7Q"];
const OBS_TYPES_R: [&str; 4] = ["C1C", "L1C", "C2P", "L2P"];

pub fn rand_header(g: &mut Rng) -> RinexObsHeader {
    let mut h = RinexObsHeader {
        version: *g.pick(&[3.04, 3.05, 4.02, 3.0, 2.11, 3.045]),
        marker: g.pick(&["ZIM2", "Station é", "", "A VERY LONG MARKER NAME THAT GOES BEYOND SIXTY CHARACTERS FOR SURE"]).to_string(),
        receiver_type: g.pick(&["SEPT POLARX5", "UM980", ""]).to_string(),
        antenna_type: g.pick(&["TRM59800.00     NONE", "LEIAR25.R3      LEIT", ""]).to_string(),
        antenna_serial: g.pick(&["12345", ""]).to_string(),
        approx_xyz: if g.below(4) == 0 { None } else { Some([4_331_297.0 + g.f64_in(1e3), 567_555.0 + g.f64_in(1e3), 4_633_133.0 + g.f64_in(1e3)]) },
        antenna_delta_hen: [g.f64_in(2.0), g.f64_in(0.01), 0.0],
        interval: if g.below(3) == 0 { None } else { Some(*g.pick(&[1.0, 30.0, 0.5])) },
        program: g.pick(&["", "prog é 123456789012345678901234567890"]).to_string(),
        agency: g.pick(&["", "Agence"]).to_string(),
        ..Default::default()
    };
    for (sys, tys) in [(Sys::Gps, &OBS_TYPES_G[..]), (Sys::Galileo, &OBS_TYPES_E[..]), (Sys::Glonass, &OBS_TYPES_R[..])] {
        if g.below(4) == 0 {
            continue;
        }
        let mut v: Vec<String> = tys.iter().filter(|_| g.below(5) != 0).map(|s| s.to_string()).collect();
        if g.below(10) == 0 {
            // Plus de 13 types : ligne de suite.
            for _ in 0..12 {
                v.push(tys[g.below(tys.len() as u64) as usize].to_string());
            }
        }
        if g.below(15) == 0 {
            v.push("Xé1".into());
        }
        h.obs_types.insert(sys, v);
    }
    if g.below(3) == 0 {
        for p in 1..=g.range_i(1, 12) as u8 {
            h.glo_channels.insert(Sat::new(Sys::Glonass, p), g.range_i(-7, 6) as i8);
        }
    }
    h
}

pub fn rand_epochs(g: &mut Rng, start: Epoch) -> Vec<EpochObs> {
    let n = g.range_i(0, 5);
    let sats: Vec<Sat> = (0..g.range_i(1, 8))
        .map(|_| Sat::new(*g.pick(&[Sys::Gps, Sys::Galileo, Sys::Glonass, Sys::Beidou]), g.range_i(1, 30) as u8))
        .collect();
    let mut out = Vec::new();
    for k in 0..n {
        let t = start.add_secs(k as f64 * *g.pick(&[1.0, 30.0, 0.1234567]));
        let mut ss: Vec<SatObs> = Vec::new();
        for s in &sats {
            if ss.iter().any(|x| x.sat == *s) {
                continue;
            }
            let sigs: Vec<Signal> = [Signal::new(1, 'C'), Signal::new(2, 'W'), Signal::new(5, 'Q'), Signal::new(2, 'P'), Signal::new(7, 'Q')]
                .into_iter()
                .filter(|_| g.below(3) != 0)
                .collect();
            ss.push(SatObs {
                sat: *s,
                glo_channel: if s.sys == Sys::Glonass && g.below(2) == 0 { Some(g.range_i(-7, 6) as i8) } else { None },
                signals: sigs
                    .into_iter()
                    .map(|sig| ObsSignal {
                        sig,
                        code: if g.below(6) == 0 { None } else { Some(2.2e7 + g.f64_in(3e6)) },
                        phase: if g.below(6) == 0 { None } else { Some(1.1e8 + g.f64_in(3e7)) },
                        doppler: if g.below(3) == 0 { None } else { Some(g.f64_in(4000.0)) },
                        cnr: if g.below(3) == 0 { None } else { Some(30.0 + g.f64_in(20.0).abs()) },
                        lock_ms: None,
                        slip: g.below(8) == 0,
                        half_cycle: g.below(8) == 0,
                    })
                    .collect(),
            });
        }
        out.push(EpochObs { t, station_id: 0, sats: ss });
    }
    out
}

fn header_out(o: &mut W, h: &RinexObsHeader) {
    o.f(h.version).x(h.marker.as_bytes()).x(h.receiver_type.as_bytes()).x(h.antenna_type.as_bytes()).x(h.antenna_serial.as_bytes());
    match h.approx_xyz {
        Some(p) => v3_out(o, &p),
        None => {
            o.none();
        }
    }
    v3_out(o, &h.antenna_delta_hen);
    o.of(h.interval);
    let mut sys: Vec<_> = h.obs_types.iter().collect();
    sys.sort_by_key(|(s, _)| **s as u8);
    o.t(sys.len());
    for (s, v) in sys {
        o.t(*s as u8).t(v.len());
        for t in v {
            o.x(t.as_bytes());
        }
    }
    let mut ch: Vec<_> = h.glo_channels.iter().collect();
    ch.sort();
    o.t(ch.len());
    for (s, k) in ch {
        o.t(s.sys as u8).t(s.prn).t(*k);
    }
}

fn err_out(o: &mut W, e: &ProductError) {
    o.t("E").x(e.to_string().as_bytes());
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x9_0D_0C_75);
    // RINEX d'observations : écriture puis relecture d'un texte altéré.
    for _ in 0..1500 {
        let h = rand_header(&mut g);
        let start = Epoch::from_gps(g.range_i(2200, 2500), g.range_i(0, 604_799) as f64 + *g.pick(&[0.0, 0.5, 0.9999999]));
        let eps = rand_epochs(&mut g, start);
        let text = write_rinex_obs_dated(&h, &eps, CREATED);
        let mut text2 = if g.below(3) == 0 { text.clone() } else { mutate(&mut g, &text) };
        match g.below(12) {
            0 => text2 = text2.replacen("OBSERVATION DATA", "NAVIGATION DATA", 1),
            1 => text2 = text2.replacen("3.0", "2.1", 1),
            2 => text2 = text2.replacen("4.02", "1.5e0", 1),
            _ => {}
        }
        let mut i = W::new();
        str_in(&mut i, &text2);
        let mut o = W::new();
        match parse_rinex_obs(&text2) {
            Ok(r) => {
                header_out(&mut o, &r.header);
                o.t(r.epochs.len());
                for e in &r.epochs {
                    crate::obs::epoch_out(&mut o, e);
                }
                let back = write_rinex_obs_dated(&r.header, &r.epochs, CREATED);
                o.x(back.as_bytes());
                let mut hh = r.header.clone();
                add_glo_channels(&mut hh, &r.epochs);
                let mut s = String::new();
                for e in &r.epochs {
                    rinex_obs_epoch(&hh, e, &mut s);
                }
                o.x(s.as_bytes());
            }
            Err(e) => err_out(&mut o, &e),
        }
        c.case("pr_obs", &i, &o);
    }
    obs_write(c, &mut g);
    nav(c, &mut g);
    sp3_clk_bia(c, &mut g);
    antex(c, &mut g);
}

/// Écriture d'observations à partir d'en-têtes et d'époques fournis (le C les relit).
fn obs_write<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    for _ in 0..1000 {
        let h = rand_header(g);
        let start = Epoch::from_gps(g.range_i(2200, 2500), g.range_i(0, 604_799) as f64 + *g.pick(&[0.0, 0.5, 0.9999999, 59.99999999]));
        let eps = rand_epochs(g, start);
        let created = CREATED + g.f64_in(1e6);
        let mut i = W::new();
        i.f(created).f(h.version).x(h.marker.as_bytes()).x(h.receiver_type.as_bytes()).x(h.antenna_type.as_bytes()).x(h.antenna_serial.as_bytes());
        match h.approx_xyz {
            Some(p) => i.f(p[0]).f(p[1]).f(p[2]),
            None => i.none(),
        };
        i.f(h.antenna_delta_hen[0]).f(h.antenna_delta_hen[1]).f(h.antenna_delta_hen[2]).of(h.interval);
        let mut sys: Vec<_> = h.obs_types.iter().collect();
        sys.sort_by_key(|(s, _)| **s as u8);
        i.t(sys.len());
        for (s, v) in &sys {
            i.t(**s as u8).t(v.len());
            for t in v.iter() {
                i.x(t.as_bytes());
            }
        }
        let mut ch: Vec<_> = h.glo_channels.iter().collect();
        ch.sort();
        i.t(ch.len());
        for (s, k) in &ch {
            i.t(s.prn).t(**k);
        }
        i.x(h.program.as_bytes()).x(h.agency.as_bytes());
        i.t(eps.len());
        for e in &eps {
            crate::obs::epoch_in(&mut i, e);
        }
        let mut o = W::new();
        o.x(write_rinex_obs_dated(&h, &eps, created).as_bytes());
        o.x(rinex_obs_header(&h, None).lines().filter(|l| !l.ends_with("PGM / RUN BY / DATE")).collect::<Vec<_>>().join("\n").as_bytes());
        c.case("pr_obs_write", &i, &o);
    }
}

fn nav<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    for _ in 0..1500 {
        let mut store = NavStore::unbounded();
        let n = g.range_i(0, 8);
        let mut seq = Vec::new();
        for _ in 0..n {
            let e = if g.below(4) == 0 {
                let mut gl = rand_glo(g);
                gl.toe = Epoch::new(gl.toe.sec, 0.0);
                Ephemeris::Glonass(gl)
            } else {
                Ephemeris::Kepler(rand_kepler(g))
            };
            seq.push(e.clone());
            store.insert(e);
        }
        let ver = *g.pick(&[RinexVersion::V304, RinexVersion::V305, RinexVersion::V402]);
        let created = CREATED + g.f64_in(1e7);
        let text = write_rinex_nav_dated(&store, ver, created);
        let mut text2 = if g.below(3) == 0 { text.clone() } else { mutate(g, &text) };
        match g.below(12) {
            0 => text2 = text2.replacen("N: GNSS", "O: GNSS", 1),
            1 => text2 = text2.replacen("3.0", "2.1", 1),
            _ => {}
        }
        let mut i = W::new();
        i.t(ver as u8).f(created).t(n);
        for e in &seq {
            crate::eph::eph_in(&mut i, e);
        }
        str_in(&mut i, &text2);
        let mut o = W::new();
        o.x(text.as_bytes());
        let mut nav2 = NavStore::new();
        match parse_rinex_nav(&text2, &mut nav2) {
            Ok(k) => {
                o.t(k);
                nav_out(&mut o, &nav2);
            }
            Err(e) => err_out(&mut o, &e),
        }
        c.case("pr_nav", &i, &o);
    }
    // Lot 3 : enregistrements SBAS (trois lignes de suite, sautés) au milieu d'un fichier de
    // navigation ; même format que pr_nav.
    {
        let mut g = Rng(0x5BA5_0003);
        let g = &mut g;
        for _ in 0..800 {
            let mut store = NavStore::unbounded();
            let n = g.range_i(0, 6);
            let mut seq = Vec::new();
            for _ in 0..n {
                let e = if g.below(4) == 0 {
                    let mut gl = rand_glo(g);
                    gl.toe = Epoch::new(gl.toe.sec, 0.0);
                    Ephemeris::Glonass(gl)
                } else {
                    Ephemeris::Kepler(rand_kepler(g))
                };
                seq.push(e.clone());
                store.insert(e);
            }
            let ver = *g.pick(&[RinexVersion::V304, RinexVersion::V305, RinexVersion::V402]);
            let created = CREATED + g.f64_in(1e7);
            let text = write_rinex_nav_dated(&store, ver, created);
            let lines: Vec<&str> = text.split_inclusive('\n').collect();
            let fin_entete = lines.iter().position(|l| l.contains("END OF HEADER")).map_or(0, |k| k + 1);
            // Débuts d'enregistrement possibles : après l'en-tête, avant une ligne qui ne
            // commence pas par une espace.
            let mut bords: Vec<usize> = (fin_entete..=lines.len())
                .filter(|k| *k == lines.len() || !lines[*k].starts_with(' '))
                .collect();
            if bords.is_empty() {
                bords.push(lines.len());
            }
            let nsbas = g.range_i(1, 3);
            let mut ajouts: Vec<(usize, String)> = Vec::new();
            for _ in 0..nsbas {
                let ou = *g.pick(&bords);
                let prn = g.range_i(20, 58);
                let mut r = format!(
                    "S{prn:02} 2026 10 {:02} {:02} {:02} {:02} 1.000000000000D-08 0.000000000000D+00 5.592000000000D+05\n",
                    g.range_i(1, 28),
                    g.range_i(0, 23),
                    g.range_i(0, 59),
                    g.range_i(0, 59)
                );
                let nl = match g.below(8) {
                    0 => g.range_i(0, 2),
                    1 => 4,
                    _ => 3,
                };
                for _ in 0..nl {
                    r.push_str(&format!(
                        "    {:19.12E}{:19.12E}{:19.12E}{:19.12E}\n",
                        g.f64_in(1e5),
                        g.f64_in(1.0),
                        g.f64_in(1e-3),
                        g.f64_in(10.0)
                    ));
                }
                if ver == RinexVersion::V402 && g.below(2) == 0 {
                    r = format!("> EPH S{prn:02} SBAS\n{r}");
                }
                ajouts.push((ou, r));
            }
            ajouts.sort_by_key(|a| a.0);
            let mut text2 = String::new();
            for (k, l) in lines.iter().enumerate() {
                for (ou, r) in &ajouts {
                    if *ou == k {
                        text2.push_str(r);
                    }
                }
                text2.push_str(l);
            }
            for (ou, r) in &ajouts {
                if *ou == lines.len() {
                    text2.push_str(r);
                }
            }
            let mut i = W::new();
            i.t(ver as u8).f(created).t(n);
            for e in &seq {
                crate::eph::eph_in(&mut i, e);
            }
            str_in(&mut i, &text2);
            let mut o = W::new();
            o.x(text.as_bytes());
            let mut nav2 = NavStore::new();
            match parse_rinex_nav(&text2, &mut nav2) {
                Ok(k) => {
                    o.t(k);
                    nav_out(&mut o, &nav2);
                }
                Err(e) => err_out(&mut o, &e),
            }
            c.case("pr_nav_sbas", &i, &o);
        }
    }
}

fn sp3_clk_bia<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    for k in 0..1500 {
        let start = Epoch::from_gps(g.range_i(2200, 2500), (g.range_i(0, 600_000) / 30 * 30) as f64);
        let dt = *g.pick(&[300.0, 900.0, 30.0]);
        let ne = if k % 10 == 0 { g.range_i(0, 3) } else { g.range_i(3, 20) };
        let sats: Vec<Sat> = (0..g.range_i(1, 5))
            .map(|_| Sat::new(*g.pick(&[Sys::Gps, Sys::Galileo, Sys::Glonass]), g.range_i(1, 30) as u8))
            .collect();
        let orbit: Vec<(f64, f64, f64)> = sats.iter().map(|_| (g.f64_in(3.14), g.f64_in(1.0), 1.4e-4 + g.f64_in(1e-5))).collect();
        let mut sp3_eps: Vec<Sp3Epoch> = Vec::new();
        let mut clk_eps: Vec<ClkEpoch> = Vec::new();
        for e in 0..ne {
            let t = start.add_secs(e as f64 * dt);
            let mut v = Vec::new();
            let mut cv = Vec::new();
            for (si, s) in sats.iter().enumerate() {
                let (a0, inc, w) = orbit[si];
                let a = a0 + w * e as f64 * dt;
                let r = 26_560_000.0;
                let p = [r * a.cos(), r * a.sin() * inc.cos(), r * a.sin() * inc.sin()];
                let clk = if g.below(8) == 0 { None } else { Some(1e-4 + 1e-9 * e as f64 + g.f64_in(1e-11)) };
                v.push((*s, p, clk));
                cv.push((*s, 1e-4 + 1e-9 * e as f64));
            }
            if g.below(15) == 0 {
                v.push((Sat::new(Sys::Gps, 31), [0.0; 3], None));
            }
            sp3_eps.push((t, v));
            clk_eps.push((t, cv));
        }
        if k % 7 == 3 && sp3_eps.len() > 3 {
            sp3_eps.swap(1, 2);
        }
        let text = write_sp3(&sp3_eps, dt);
        let mut text2 = if g.below(4) == 0 { mutate(g, &text) } else { text.clone() };
        if g.below(20) == 0 {
            text2 = text2.replacen("#dP", "dP", 1);
        }
        let ctext = write_clk(&clk_eps);
        let ctext2 = if g.below(4) == 0 { mutate(g, &ctext) } else { ctext.clone() };
        let osb: Vec<(Sat, Signal, bool, f64)> = sats
            .iter()
            .flat_map(|s| [(*s, Signal::new(1, 'C'), false, 1.5), (*s, Signal::new(1, 'C'), true, -0.25), (*s, Signal::new(2, 'W'), false, 3.0)])
            .collect();
        let bend = start.add_secs(*g.pick(&[86_400.0, 3600.0]));
        let btext = write_bia(&osb, start, bend);
        let btext2 = if g.below(4) == 0 { mutate(g, &btext) } else { btext.clone() };
        let mut i = W::new();
        i.f(dt).t(sp3_eps.len());
        for (t, v) in &sp3_eps {
            ep_in(&mut i, *t);
            i.t(v.len());
            for (s, p, clk) in v {
                i.t(s.sys as u8).t(s.prn).f(p[0]).f(p[1]).f(p[2]).of(*clk);
            }
        }
        i.t(clk_eps.len());
        for (t, v) in &clk_eps {
            ep_in(&mut i, *t);
            i.t(v.len());
            for (s, b) in v {
                i.t(s.sys as u8).t(s.prn).f(*b);
            }
        }
        i.t(osb.len());
        for (s, sig, ph, ns) in &osb {
            i.t(s.sys as u8).t(s.prn).t(sig.band).t(sig.attr as u32).b(*ph).f(*ns);
        }
        ep_in(&mut i, start);
        ep_in(&mut i, bend);
        str_in(&mut i, &text2);
        str_in(&mut i, &ctext2);
        str_in(&mut i, &btext2);
        let mut o = W::new();
        o.x(text.as_bytes()).x(ctext.as_bytes()).x(btext.as_bytes());
        let sp3 = match parse_sp3(&text2) {
            Ok(s) => s,
            Err(e) => {
                err_out(&mut o, &e);
                c.case("pr_sp3", &i, &o);
                continue;
            }
        };
        o.x(sp3.agency.as_bytes()).x(sp3.coord_sys.as_bytes()).x(sp3.time_sys.as_bytes()).fc(sp3.interval);
        let mut keys: Vec<&Sat> = sp3.positions.keys().collect();
        keys.sort();
        o.t(keys.len());
        for s in &keys {
            let v = &sp3.positions[s];
            o.t(s.sys as u8).t(s.prn).t(v.len());
            for (t, p, clk) in v {
                o.t(t.sec).fc(t.frac);
                v3_out(&mut o, p);
                match clk {
                    Some(x) => o.fc(*x),
                    None => o.none(),
                };
            }
        }
        let clk = parse_clk(&ctext2).unwrap();
        let mut ck: Vec<&Sat> = clk.sats.keys().collect();
        ck.sort();
        o.t(ck.len());
        for s in &ck {
            let v = &clk.sats[s];
            o.t(s.sys as u8).t(s.prn).t(v.len());
            for (t, b) in v {
                o.t(t.sec).fc(t.frac).fc(*b);
            }
        }
        let bia = parse_bia(&btext2).unwrap();
        let mut bk: Vec<_> = bia.osb.keys().collect();
        bk.sort();
        o.t(bk.len());
        for key in &bk {
            let v = &bia.osb[key];
            o.t(key.0.sys as u8).t(key.0.prn).t(key.1.band).t(key.1.attr as u32).b(key.2).t(v.len());
            for (a, b, x) in v {
                o.t(a.sec).fc(a.frac).t(b.sec).fc(b.frac).fc(*x);
            }
        }
        // Fournisseur précis : avec ou sans CLK, BIA, nombre de points variable.
        // Série d'horloge d'un seul point : `clamp(1, 0)` panique en Rust (voir README).
        let use_clk = g.below(2) == 0 && clk.sats.values().all(|v| v.len() >= 2);
        let use_bia = g.below(2) == 0;
        let np = *g.pick(&[10usize, 2, 0, 5, 30]);
        i.b(use_clk).b(use_bia).t(np);
        let pp = PreciseProvider {
            sp3: &sp3,
            clk: use_clk.then_some(&clk),
            bia: use_bia.then_some(&bia),
            antex: None,
            nav: None,
            n_points: np,
        };
        let nq = g.range_i(1, 6);
        i.t(nq);
        for _ in 0..nq {
            let s = if g.below(8) == 0 { Sat::new(Sys::Gps, 32) } else { *g.pick(&sats) };
            let t = start.add_secs(g.f64_in((ne as f64 + 2.0) * dt).abs() - dt);
            let sig = *g.pick(&[Signal::new(1, 'C'), Signal::new(2, 'W'), Signal::new(5, 'Q')]);
            i.t(s.sys as u8).t(s.prn);
            ep_in(&mut i, t);
            i.t(sig.band).t(sig.attr as u32);
            match pp.sat_state(s, t) {
                Some(st) => state_out(&mut o, &st),
                None => {
                    o.none();
                }
            }
            o.of(pp.code_bias(s, sig, t));
            match pp.phase_bias(s, sig, t) {
                Some((b, int)) => o.fc(b).b(int),
                None => o.none(),
            };
            o.ob(pp.sat_pco_delta(s, 2, t).map(|_| true));
            o.of(bia.osb_ns(s, sig, t)).of(bia.phase_osb_ns(s, sig, t));
        }
        o.x(pp.name().as_bytes());
        c.case("pr_sp3", &i, &o);
    }
}

// ---------------------------------------------------------------------------------------------
// ANTEX

fn antex_block(g: &mut Rng, s: &mut String, name: &str, serial: &str, freqs: &[(char, u8)], sat: bool) {
    let line = |content: String, label: &str| format!("{content:<60}{label}\n");
    s.push_str(&line(String::new(), "START OF ANTENNA"));
    s.push_str(&line(format!("{name:<20}{serial:<20}"), "TYPE / SERIAL NO"));
    let dazi = *g.pick(&[0.0, 5.0, 10.0]);
    s.push_str(&line(format!("  {dazi:6.1}"), "DAZI"));
    let (z1, z2, dz) = if sat { (0.0, 17.0, 1.0) } else { (0.0, 90.0, 5.0) };
    s.push_str(&line(format!("  {z1:6.1}{z2:6.1}{dz:6.1}"), "ZEN1 / ZEN2 / DZEN"));
    if sat && g.below(2) == 0 {
        s.push_str(&line(format!("{:>6}{:>6}{:>6}{:>6}{:>6}{:13.7}", 2020, 1, 1, 0, 0, 0.0), "VALID FROM"));
        if g.below(2) == 0 {
            s.push_str(&line(format!("{:>6}{:>6}{:>6}{:>6}{:>6}{:13.7}", 2030, 1, 1, 0, 0, 0.0), "VALID UNTIL"));
        }
    }
    let nz = ((z2 - z1) / dz) as usize + 1;
    for (sy, b) in freqs {
        s.push_str(&line(format!("   {sy}{b:02}"), "START OF FREQUENCY"));
        s.push_str(&line(format!("{:10.2}{:10.2}{:10.2}", g.f64_in(5.0), g.f64_in(5.0), 50.0 + g.f64_in(100.0)), "NORTH / EAST / UP"));
        let mut row = String::from("   NOAZI");
        for _ in 0..nz {
            row.push_str(&format!("{:8.2}", g.f64_in(10.0)));
        }
        s.push_str(&row);
        s.push('\n');
        if dazi > 0.0 {
            let mut a = 0.0;
            while a <= 360.0 {
                let mut row = format!("{a:8.1}");
                for _ in 0..nz {
                    row.push_str(&format!("{:8.2}", g.f64_in(10.0)));
                }
                s.push_str(&row);
                s.push('\n');
                a += dazi;
            }
        }
        s.push_str(&line(format!("   {sy}{b:02}"), "END OF FREQUENCY"));
    }
    s.push_str(&line(String::new(), "END OF ANTENNA"));
}

fn antex_text(g: &mut Rng) -> String {
    let mut s = String::new();
    s.push_str(&format!("{:<60}{}\n", "     1.4            M", "ANTEX VERSION / SYST"));
    s.push_str(&format!("{:<60}{}\n", "", "END OF HEADER"));
    let names = ["TRM59800.00     NONE", "TRM59800.00     SCIS", "LEIAR25.R3      LEIT", "LEIAR25.R3      NONE", "trm55971.00     none", "JAVRINGANT_DM   NONE", "SEPCHOKE_B3E6   SPKE"];
    let mut used: Vec<&str> = Vec::new();
    let mut serials = false;
    for _ in 0..g.range_i(0, 5) {
        let n = *g.pick(&names);
        if used.contains(&n) {
            continue;
        }
        used.push(n);
        let freqs: Vec<(char, u8)> = [('G', 1u8), ('G', 2), ('E', 1), ('E', 5), ('C', 2), ('G', 5)].into_iter().filter(|_| g.below(2) == 0).collect();
        antex_block(g, &mut s, n, "", &freqs, false);
        if g.below(3) == 0 {
            antex_block(g, &mut s, n, "SN12345", &freqs, false);
            serials = true;
        }
    }
    for _ in 0..g.range_i(0, 5) {
        let sys = *g.pick(&['G', 'E', 'R']);
        let prn = g.range_i(1, 12);
        let serial = format!("{sys}{prn:02}");
        let own = (sys, 1u8);
        let mut freqs = vec![own];
        if g.below(2) == 0 {
            freqs.push((sys, *g.pick(&[2u8, 5])));
        }
        antex_block(g, &mut s, "BLOCK IIF", &serial, &freqs, true);
    }
    // Pas d'altération avec des numéros de série : une série altérée rendrait le choix de
    // `receiver` dépendant de l'ordre d'une table de hachage (voir README).
    if !serials && g.below(4) == 0 {
        s = crate::products::mutate(g, &s);
    }
    s
}

fn model_out(o: &mut W, a: &gnss_engine::models::AntennaModel) {
    crate::models::antenna_in(o, a);
}

fn antex<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    for _ in 0..1500 {
        let text = antex_text(g);
        let mut i = W::new();
        str_in(&mut i, &text);
        let mut o = W::new();
        let atx = parse_antex(&text).unwrap();
        let mut rk: Vec<_> = atx.receivers.keys().collect();
        rk.sort();
        o.t(rk.len());
        for k in &rk {
            o.x(k.0.as_bytes()).x(k.1.as_bytes());
            model_out(&mut o, &atx.receivers[k]);
        }
        let mut sk: Vec<_> = atx.satellites.keys().collect();
        sk.sort();
        o.t(sk.len());
        for s in &sk {
            let v = &atx.satellites[s];
            o.t(s.sys as u8).t(s.prn).t(v.len());
            for (a, b, m) in v {
                o.t(a.sec).fc(a.frac).t(b.sec).fc(b.frac);
                model_out(&mut o, m);
            }
        }
        let names = atx.receiver_names();
        o.t(names.len());
        for n in &names {
            o.x(n.as_bytes());
        }
        let nq = g.range_i(1, 6);
        i.t(nq);
        for _ in 0..nq {
            let t = *g.pick(&["TRM59800.00     NONE", "TRM59800.00 SCIS", "trm59800.00", " LEIAR25.R3 LEIT ", "LEIAR25.R3      XXXX", "TRM55971.00     NONE", "TRM55971.00 TZGD", "", "UNKNOWN", "JAVRINGANT_DM", "SEPCHOKE_B3E6 NONE"]);
            let sn = *g.pick(&["", "SN12345", " SN12345 ", "999"]);
            str_in(&mut i, t);
            str_in(&mut i, sn);
            match atx.receiver(t, sn) {
                Some(m) => o.x(m.name.as_bytes()),
                None => o.none(),
            };
            match atx.receiver_or_no_radome(t, sn) {
                Some((m, how)) => o.x(m.name.as_bytes()).x(how.label().as_bytes()),
                None => o.none(),
            };
            let (a, b) = antenna_key(t);
            o.x(a.as_bytes()).x(b.as_bytes());
        }
        let ns = g.range_i(0, 4);
        i.t(ns);
        for _ in 0..ns {
            let s = Sat::new(*g.pick(&[Sys::Gps, Sys::Galileo, Sys::Glonass]), g.range_i(1, 12) as u8);
            let t = Epoch::from_gps(*g.pick(&[1000i64, 2300, 3000]), 0.0);
            i.t(s.sys as u8).t(s.prn);
            ep_in(&mut i, t);
            match atx.satellite(s, t) {
                Some(m) => model_out(&mut o, m),
                None => {
                    o.none();
                }
            }
        }
        // Fusion avec un second fichier, et modèle d'antenne d'un en-tête RINEX.
        let text2 = antex_text(g);
        str_in(&mut i, &text2);
        let mut atx2 = parse_antex(&text).unwrap();
        atx2.merge_receivers(parse_antex(&text2).unwrap());
        let mut rk: Vec<_> = atx2.receivers.keys().collect();
        rk.sort();
        o.t(rk.len());
        for k in &rk {
            o.x(k.0.as_bytes()).x(k.1.as_bytes());
        }
        let h = RinexObsHeader { antenna_type: "TRM59800.00     NONE".into(), antenna_serial: "SN12345".into(), ..Default::default() };
        o.b(receiver_antenna(&atx, &h).is_some());
        c.case("pr_antex", &i, &o);
    }
}
