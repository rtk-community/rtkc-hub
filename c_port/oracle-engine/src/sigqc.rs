//! gnss_engine::sigqc : multitrajet, sauts de cycle, complétude, verdict IGS.

use crate::eph::SYS;
use crate::obs::sat_in;
use crate::tok::{Corpus, Rng, W};
use gnss_engine::obs::{EpochObs, ObsSignal, SatObs};
use gnss_engine::sat::{frequency, Sat, Signal, Sys, C};
use gnss_engine::sigqc::*;
use gnss_engine::time::Epoch;
use std::collections::HashMap;
use std::io::Write;

fn sys_idx(s: Sys) -> usize {
    SYS.iter().position(|x| *x == s).unwrap()
}

fn bands_of(sys: Sys) -> &'static [(u8, char)] {
    match sys {
        Sys::Gps => &[(1, 'C'), (2, 'W'), (5, 'Q')],
        Sys::Glonass => &[(1, 'C'), (2, 'P'), (3, 'Q')],
        Sys::Galileo => &[(1, 'C'), (5, 'Q'), (7, 'Q'), (6, 'C')],
        Sys::Sbas => &[(1, 'C'), (5, 'I')],
        Sys::Qzss => &[(1, 'C'), (2, 'L'), (5, 'Q')],
        Sys::Beidou => &[(2, 'I'), (7, 'I'), (6, 'I')],
        Sys::Navic => &[(5, 'A'), (9, 'A'), (4, 'Z')],
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x5164_C000);
    for k in 0..1500 {
        let nsat = g.range_i(1, if k % 7 == 0 { 25 } else { 8 }) as usize;
        let sats: Vec<(Sat, Option<i8>, f64)> = (0..nsat)
            .map(|_| {
                let sys = *g.pick(&SYS);
                let ch = if sys == Sys::Glonass && g.below(4) != 0 { Some(g.range_i(-7, 6) as i8) } else { None };
                (Sat::new(sys, g.range_i(1, 12) as u8), ch, 2.1e7 + g.f64_in(4e6))
            })
            .collect();
        let mut qc = SignalQc::new();
        let (mut i, mut o) = (W::new(), W::new());
        let nwin = g.range_i(1, 3);
        i.t(nwin);
        let mut tt = g.range_i(0, 1_000_000) as f64;
        let mut amb: HashMap<(Sat, u8), f64> = HashMap::new();
        let mut lock: HashMap<(Sat, u8), u64> = HashMap::new();
        for _ in 0..nwin {
            let nep = g.range_i(0, 80);
            i.t(nep);
            for _ in 0..nep {
                tt += *g.pick(&[1.0, 1.0, 1.0, 0.0, 0.0005, 2.0, -3.0, 30.0]);
                let t = Epoch::new(1_400_000_000 + tt.floor() as i64, tt - tt.floor());
                let mut v = Vec::new();
                for (s, ch, r0) in &sats {
                    if g.below(8) == 0 {
                        continue;
                    }
                    let rho = r0 + 600.0 * tt;
                    let iono = 3.0 + 0.001 * tt;
                    let mut signals = Vec::new();
                    for (b, a) in bands_of(s.sys) {
                        if g.below(6) == 0 {
                            continue;
                        }
                        let f = frequency(s.sys, *b, ch.or(Some(0))).unwrap_or(1.5e9);
                        let lam = C / f;
                        let fi = (1575.42e6 / f).powi(2);
                        let e = amb.entry((*s, *b)).or_insert(g.range_i(-1000, 1000) as f64);
                        let lk = lock.entry((*s, *b)).or_insert(0);
                        *lk += 1000;
                        let slip = g.below(120) == 0;
                        if slip {
                            *e += g.range_i(1, 5) as f64;
                            if g.below(2) == 0 {
                                *lk = 0;
                            }
                        }
                        let code = if g.below(20) == 0 { None } else { Some(rho + iono * fi + g.f64_in(0.4)) };
                        let phase = if g.below(20) == 0 {
                            None
                        } else {
                            Some((rho - iono * fi) / lam + *e + g.f64_in(0.01))
                        };
                        signals.push(ObsSignal {
                            sig: Signal::new(*b, *a),
                            code,
                            phase,
                            doppler: None,
                            cnr: Some(40.0),
                            lock_ms: if g.below(10) == 0 { None } else { Some(*lk) },
                            slip: slip && g.below(2) == 0,
                            half_cycle: false,
                        });
                    }
                    v.push(SatObs { sat: *s, glo_channel: if g.below(10) == 0 { None } else { *ch }, signals });
                }
                let e = EpochObs { t, station_id: 1, sats: v };
                i.t(e.t.sec).f(e.t.frac).t(e.sats.len());
                for s in &e.sats {
                    sat_in(&mut i, s);
                }
                qc.push(&e);
            }
            // Élévations connues pour une partie des satellites.
            let mut el: Vec<(Sat, f64)> = Vec::new();
            for (s, _, _) in &sats {
                if g.below(4) != 0 && !el.iter().any(|x| x.0 == *s) {
                    el.push((*s, *g.pick(&[5.0, 9.999, 10.0, 45.0, 80.0])));
                }
            }
            i.t(el.len());
            for (s, e) in &el {
                i.t(sys_idx(s.sys)).t(s.prn).f(*e);
            }
            let w = qc.close(&|s: Sat| el.iter().find(|x| x.0 == s).map(|x| x.1));
            o.t(w.mp_rms_m.len());
            for (k, v) in &w.mp_rms_m {
                o.x(k.as_bytes()).fc(*v);
            }
            o.t(w.mp_rms_sys_m.len());
            for (k, v) in &w.mp_rms_sys_m {
                o.x(k.as_bytes()).fc(*v);
            }
            match w.slips_per_1000 {
                Some(v) => o.fc(v),
                None => o.none(),
            };
            o.t(w.slips).t(w.phases);
            match w.completeness {
                Some(v) => o.fc(v),
                None => o.none(),
            };
            o.t(w.epochs).t(w.observed).t(w.expected).ob(w.igs_ok);
        }
        c.case("sigqc_window", &i, &o);
    }
}
