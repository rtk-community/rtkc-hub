//! gnss_engine::time : calendrier, secondes intercalaires, époques, sources GPS − UTC.

use crate::tok::{Corpus, Rng, W};
use gnss_engine::time::*;
use std::io::Write;

fn ep_in(w: &mut W, e: Epoch) {
    w.t(e.sec).f(e.frac);
}
fn ep_out(w: &mut W, e: Epoch) {
    w.t(e.sec).fc(e.frac);
}
fn civil_out(w: &mut W, c: (i64, u32, u32, u32, u32, f64)) {
    w.t(c.0).t(c.1).t(c.2).t(c.3).t(c.4).fc(c.5);
}

fn any_sec(g: &mut Rng) -> i64 {
    match g.below(6) {
        0 => *g.pick(&[i64::MAX, i64::MIN, 0, -1, 1 << 50, -(1 << 50), (1 << 50) + 1, 1_000_000_000_000]),
        1 => g.next() as i64,
        2 => g.range_i(-2_000_000_000, 3_000_000_000),
        _ => g.range_i(1_400_000_000, 1_600_000_000), // 2024-2030
    }
}
fn any_frac(g: &mut Rng) -> f64 {
    match g.below(4) {
        0 => g.f64_any(),
        1 => g.below(1000) as f64 / 1000.0,
        _ => g.f64_in(1.0).abs(),
    }
}
fn epoch(g: &mut Rng) -> Epoch {
    Epoch::new(any_sec(g), any_frac(g))
}

/// Dates des sauts de la table (secondes GPS), pour viser les bornes.
fn borders() -> Vec<i64> {
    let mut v = Vec::new();
    for (y, m) in [(2017, 1), (2015, 7), (2012, 7), (2009, 1), (2006, 1), (1999, 1), (1981, 7), (1985, 7)] {
        let s = days_from_civil(y, m, 1) * DAY_S - GPS_EPOCH_UNIX;
        for d in -3..=20 {
            v.push(s + d);
        }
    }
    v
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x7114_E000);
    // Calendrier.
    for _ in 0..4000 {
        let y = match g.below(4) {
            0 => *g.pick(&[i64::MAX, i64::MIN, 99_999_999_999_999, 1_000_000, -1_000_001, 0, -1, 1600, 2000, 2100]),
            _ => g.range_i(1900, 2200),
        };
        let m = g.below(15) as u32;
        let d = g.below(33) as u32;
        let (mut i, mut o) = (W::new(), W::new());
        i.t(y).t(m).t(d);
        o.t(days_from_civil(y, m, d));
        c.case("time_days_from_civil", &i, &o);
        let z = match g.below(4) {
            0 => *g.pick(&[i64::MAX, i64::MIN, i64::MAX - 719_467, i64::MIN + 146_000, -719_468, 0, -1]),
            1 => g.next() as i64,
            _ => g.range_i(-1_000_000, 1_000_000),
        };
        let (mut i, mut o) = (W::new(), W::new());
        i.t(z);
        let (y, m, d) = civil_from_days(z);
        o.t(y).t(m).t(d);
        c.case("time_civil_from_days", &i, &o);
    }
    // Table et source globale (sans lecture).
    let mut secs = borders();
    for _ in 0..2000 {
        secs.push(any_sec(&mut g));
    }
    for s in secs {
        let (mut i, mut o) = (W::new(), W::new());
        i.t(s);
        o.t(table_leap_seconds(s)).t(leap_seconds(s));
        c.case("time_table_leap", &i, &o);
    }
    for _ in 0..3000 {
        let tr = if g.below(3) == 0 { g.next() as i64 } else { g.range_i(-100, 5000) };
        let bits = g.below(70) as u32;
        let near = if g.below(5) == 0 { g.next() as i64 } else { g.range_i(-10, 4000) };
        let (mut i, mut o) = (W::new(), W::new());
        i.t(tr).t(bits).t(near);
        o.t(resolve_week(tr, bits, near));
        c.case("time_resolve_week", &i, &o);
        let dt = if g.below(2) == 0 { g.f64_any() } else { g.f64_in(700_000.0) };
        let (mut i, mut o) = (W::new(), W::new());
        i.f(dt);
        o.f(fold_week(dt));
        c.case("time_fold_week", &i, &o);
        let (wn, dn, af) = (any_sec(&mut g) >> g.range_i(0, 40), g.range_i(-10, 10), g.range_i(0, 30));
        let (mut i, mut o) = (W::new(), W::new());
        i.t(wn).t(dn).t(af);
        let a = LeapAnnouncement::from_week_day(wn, dn, af);
        o.t(a.utc_nominal).t(a.after_s);
        c.case("time_announce", &i, &o);
    }
    // Époques.
    for k in 0..12000 {
        let raw = k % 10 == 9;
        let e = if raw {
            Epoch { sec: any_sec(&mut g), frac: any_frac(&mut g) }
        } else {
            Epoch::new(any_sec(&mut g), any_frac(&mut g))
        };
        let (sec, frac) = (any_sec(&mut g), any_frac(&mut g));
        let dt = if g.below(2) == 0 { g.f64_any() } else { g.f64_in(1e6) };
        let other = epoch(&mut g);
        let (mut i, mut o) = (W::new(), W::new());
        ep_in(&mut i, e);
        i.t(sec).f(frac).f(dt);
        ep_in(&mut i, other);
        ep_out(&mut o, Epoch::new(sec, frac));
        if !raw || e.sec.unsigned_abs() <= 1 << 50 {
            let (w, t) = e.to_gps();
            o.t(w).fc(t);
            let (w, t) = e.to_bdt();
            o.t(w).fc(t);
            o.fc(e.to_unix_utc());
            civil_out(&mut o, e.to_utc());
            civil_out(&mut o, e.to_gps_civil());
            o.fc(e.to_glonass_tod());
            o.fc(e.mjd_utc()).fc(e.julian_centuries_tt()).fc(e.gmst());
            o.x(e.to_string().as_bytes());
        }
        ep_out(&mut o, e.add_secs(dt));
        ep_out(&mut o, e + dt);
        ep_out(&mut o, e - dt);
        o.fc(e.diff(other));
        o.t(match e.partial_cmp(&other) {
            Some(std::cmp::Ordering::Less) => 0,
            Some(std::cmp::Ordering::Equal) => 1,
            Some(std::cmp::Ordering::Greater) => 2,
            None => 3,
        });
        c.case(if raw { "time_epoch_raw" } else { "time_epoch" }, &i, &o);
    }
    // Constructeurs.
    for _ in 0..8000 {
        let week = match g.below(4) {
            0 => *g.pick(&[i64::MAX, i64::MIN, i64::MAX / WEEK_S + 1, -1, 0]),
            _ => g.range_i(-100, 5000),
        };
        let tow = if g.below(3) == 0 { g.f64_any() } else { g.f64_in(700_000.0).abs() };
        let unix = if g.below(3) == 0 { g.f64_any() } else { 1.7e9 + g.f64_in(2e8) };
        let y = if g.below(5) == 0 { *g.pick(&[i64::MAX, i64::MIN, 99_999_999_999_999]) } else { g.range_i(1970, 2100) };
        let (m, d) = (g.below(14) as u32, g.below(33) as u32);
        let (h, mi) = if g.below(6) == 0 { (u32::MAX, u32::MAX) } else { (g.below(25) as u32, g.below(61) as u32) };
        let s = if g.below(4) == 0 { g.f64_any() } else { g.f64_in(61.0).abs() };
        let tod = if g.below(4) == 0 { g.f64_any() } else { g.f64_in(90000.0).abs() };
        let near = epoch(&mut g);
        let (mut i, mut o) = (W::new(), W::new());
        i.t(week).f(tow).f(unix).t(y).t(m).t(d).t(h).t(mi).f(s).f(tod);
        ep_in(&mut i, near);
        ep_out(&mut o, Epoch::from_gps(week, tow));
        ep_out(&mut o, Epoch::from_gst(week, tow));
        ep_out(&mut o, Epoch::from_bdt(week, tow));
        ep_out(&mut o, Epoch::from_unix_utc(unix));
        ep_out(&mut o, Epoch::from_utc(y, m, d, h, mi, s));
        ep_out(&mut o, Epoch::from_gps_civil(y, m, d, h, mi, s));
        ep_out(&mut o, Epoch::from_glonass_tod(tod, near));
        c.case("time_from", &i, &o);
    }
    // Sources GPS − UTC : programmes de lectures sur une source indépendante.
    let t2026 = Epoch::from_gps_civil(2026, 6, 1, 0, 0, 0.0).sec;
    for prog in 0..800 {
        let src = LeapSource::new();
        let (mut i, mut o) = (W::new(), W::new());
        let n = g.range_i(1, 25);
        i.t(n);
        for _ in 0..n {
            let origin = g.below(4);
            let validated = g.below(5) != 0;
            let at = match g.below(5) {
                0 => epoch(&mut g),
                1 => Epoch::new(*g.pick(&borders()), 0.0),
                _ => Epoch::new(t2026 + g.range_i(-200_000_000, 400_000_000), g.below(10) as f64 / 10.0),
            };
            let current = if g.below(6) == 0 { g.range_i(-5, 120) } else { g.range_i(17, 21) };
            let next = if g.below(2) == 0 {
                let wk = at.to_gps().0 + g.range_i(-60, 60);
                let a = if g.below(4) == 0 {
                    LeapAnnouncement { utc_nominal: g.next() as i64, after_s: g.range_i(-5, 120) }
                } else {
                    LeapAnnouncement::from_week_day(wk, g.range_i(1, 7), g.range_i(17, 21))
                };
                Some(a)
            } else {
                None
            };
            let obs = LeapObservation {
                origin: [LeapOrigin::UbxRawx, LeapOrigin::GpsLnav, LeapOrigin::GalileoInav, LeapOrigin::Other]
                    [origin as usize],
                validated,
                at,
                current_s: current,
                next,
            };
            i.t(origin).b(validated);
            ep_in(&mut i, at);
            i.t(current);
            match next {
                Some(a) => i.t(1).t(a.utc_nominal).t(a.after_s),
                None => i.t(0),
            };
            o.b(src.observe(&obs));
        }
        let st = src.status();
        o.t(st.signal_leaps.len());
        for (s, l) in &st.signal_leaps {
            o.t(*s).t(*l);
        }
        o.t(st.disagreements).t(st.rejected).b(src.disagrees());
        match st.last {
            Some(l) => {
                o.t(l.current_s).t(l.at.sec);
            }
            None => {
                o.none();
            }
        }
        let nq = 12;
        i.t(nq);
        for _ in 0..nq {
            let q = if g.below(3) == 0 { any_sec(&mut g) } else { t2026 + g.range_i(-100_000_000, 500_000_000) };
            let e = Epoch::new(q, g.below(100) as f64 / 100.0);
            let unix = 1.75e9 + g.f64_in(2e8);
            let tod = g.f64_in(90000.0).abs();
            ep_in(&mut i, e);
            i.f(unix).f(tod);
            o.t(src.at_gps(e.sec)).t(src.at_utc_nominal(e.sec));
            ep_out(&mut o, Epoch::from_unix_utc_with(unix, &src));
            o.fc(e.to_unix_utc_with(&src));
            civil_out(&mut o, e.to_utc_with(&src));
            ep_out(&mut o, Epoch::from_glonass_tod_with(tod, e, &src));
            o.fc(e.to_glonass_tod_with(&src));
        }
        let _ = prog;
        c.case("time_leapsrc", &i, &o);
    }
}
