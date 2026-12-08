//! gnss_engine::netrtk : triangulation, validation des entiers, plans du réseau, et réseaux
//! simulés (simnet) traités époque par époque par le cœur réseau : corrections, doubles
//! différences, fermetures, bilans, corrections par base, comparaison à la vérité.

use crate::baseline::alter;
use crate::models::{antenna, antenna_in, atmosphere_in, geo_in};
use crate::ppp::ar_config_in;
use crate::sim::{config_in, rand_config};
use crate::tok::{Corpus, Rng, W};
use gnss_engine::ar::ArRefusal;
use gnss_engine::models::Geodetic;
use gnss_engine::netrtk::*;
use gnss_engine::obs::EpochObs;
use gnss_engine::sat::{Sat, Signal, Sys};
use gnss_engine::sim::Motion;
use gnss_engine::simnet::*;
use nalgebra::{DMatrix, DVector};
use std::collections::{BTreeMap, BTreeSet};
use std::io::Write;

fn refusal_out(o: &mut W, r: &ArRefusal) {
    o.t("E").x(r.to_string().as_bytes());
}

fn fix_out(o: &mut W, r: &Result<IntegerFix, ArRefusal>) {
    match r {
        Ok(f) => {
            o.t(f.fixed.len());
            for (i, n) in &f.fixed {
                o.t(*i).t(*n);
            }
            o.fc(f.ratio).fc(f.success_rate).t(f.excluded.len());
            for i in &f.excluded {
                o.t(*i);
            }
        }
        Err(e) => refusal_out(o, e),
    }
}

pub fn net_config_in(i: &mut W, c: &NetConfig) {
    i.t(c.systems.len());
    for s in &c.systems {
        i.t(*s as u8);
    }
    for v in [c.elevation_mask_deg, c.max_link_km, c.sigma_phase_m, c.sigma_code_m, c.orbit_sigma_m, c.corr_time_s] {
        i.f(v);
    }
    i.t(c.wl_min_epochs).f(c.wl_min_span_s).f(c.nl_min_span_s).f(c.nl_hold_span_s).b(c.wl_monitor);
    ar_config_in(i, &c.wl);
    ar_config_in(i, &c.nl);
    for v in [c.zwd_sigma_m, c.zwd_diff_sigma_m, c.zwd_diff_per_m, c.zwd_diff_per_height_m, c.zwd_walk, c.gf_slip_m, c.gf_slip_rate, c.max_gap_s, c.nl_release_m] {
        i.f(v);
    }
    i.b(c.l2_by_tracking);
}

fn station_in(i: &mut W, s: &NetStation) {
    i.x(s.name.as_bytes()).f(s.marker[0]).f(s.marker[1]).f(s.marker[2]).f(s.arp_enu[0]).f(s.arp_enu[1]).f(s.arp_enu[2]);
    match &s.antenna {
        Some(a) => antenna_in(i, a),
        None => {
            i.none();
        }
    }
    i.x(s.receiver.as_bytes()).t(s.bands.len());
    for (sys, b) in &s.bands {
        i.t(*sys as u8).t(b.len());
        for x in b {
            i.t(*x);
        }
    }
    i.t(s.phase_codes.len());
    for ((sys, band), set) in &s.phase_codes {
        i.t(*sys as u8).t(*band).t(set.len());
        for ch in set {
            i.t(*ch as u32);
        }
    }
    match s.l2_tracked {
        Some(t) => i.t(t.l1).t(t.py).t(t.civil),
        None => i.none(),
    };
}

fn rand_station(g: &mut Rng, k: usize) -> NetStation {
    let mut s = NetStation::new(&format!("S{k}"), [4_200_000.0 + g.f64_in(1e5), 170_000.0 + g.f64_in(1e5), 4_780_000.0 + g.f64_in(1e5)]);
    s.receiver = g.pick(&["", "UNICORE UM980", "SEPT POLARX5", "um-980"]).to_string();
    if g.below(4) != 0 {
        for sys in [Sys::Gps, Sys::Galileo, Sys::Beidou, Sys::Qzss] {
            if g.below(4) == 0 {
                continue;
            }
            let b: BTreeSet<u8> = [1u8, 2, 5, 6, 7].into_iter().filter(|_| g.below(4) != 0).collect();
            s.bands.insert(sys, b);
        }
    }
    if g.below(4) != 0 {
        let set: BTreeSet<char> = ['W', 'L', 'S', 'X', 'C'].into_iter().filter(|_| g.below(2) == 0).collect();
        s.phase_codes.insert((Sys::Gps, 2), set);
        if g.below(3) == 0 {
            s.phase_codes.insert((Sys::Galileo, 5), ['Q'].into_iter().collect());
        }
    }
    if g.below(2) == 0 {
        let l1 = g.below(3) * 100;
        s.l2_tracked = Some(L2Tracked { l1, py: g.below(l1 + 1), civil: g.below(l1 + 1) });
    }
    s
}

fn plans_out(o: &mut W, bp: &BTreeMap<Sys, (u8, u8)>, l2: Option<L2Code>, l2s: &[Option<L2Code>]) {
    o.t(bp.len());
    for (s, (a, b)) in bp {
        o.t(*s as u8).t(*a).t(*b);
    }
    match l2 {
        Some(c) => o.t(c as u8),
        None => o.none(),
    };
    o.t(l2s.len());
    for c in l2s {
        match c {
            Some(c) => o.t(*c as u8),
            None => o.none(),
        };
    }
}

fn epoch_out(o: &mut W, e: &NetEpoch) {
    o.t(e.links.len());
    for le in &e.links {
        o.t(le.link).t(le.n_sats).t(le.n_wl).t(le.n_nl).fc(le.zwd_a_m).fc(le.zwd_b_m).t(le.sats.len());
        for s in &le.sats {
            o.t(s.sat.sys as u8).t(s.sat.prn).fc(s.el_deg).t(s.wl).t(s.n1).fc(s.iono_m).fc(s.nondisp_m).fc(s.tropo_model_m);
            o.fc(s.sigma_iono_m).fc(s.sigma_nondisp_m).b(s.closed);
        }
        let dd = le.double_differences();
        o.t(dd.len());
        for d in dd {
            o.t(d.sat.sys as u8).t(d.sat.prn).t(d.reference.sys as u8).t(d.reference.prn).t(d.wl).t(d.n1);
            o.fc(d.iono_m).fc(d.nondisp_m).fc(d.sigma_iono_m).fc(d.sigma_nondisp_m).b(d.closed);
        }
    }
    o.t(e.failures.len());
    for f in &e.failures {
        o.t(f.triangle).t(f.sat.sys as u8).t(f.sat.prn).t(f.stage as u8).t(f.misclosure);
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x4E7_27C);
    // Triangulation.
    for _ in 0..600 {
        let n = g.below(14) as usize;
        let pts: Vec<(f64, f64)> = (0..n)
            .map(|_| match g.below(10) {
                0 => (0.0, 0.0),
                1 => (g.below(3) as f64, g.below(3) as f64),
                _ => (g.f64_in(100.0), g.f64_in(100.0)),
            })
            .collect();
        let mut i = W::new();
        i.t(n);
        for p in &pts {
            i.f(p.0).f(p.1);
        }
        let t = delaunay(&pts);
        let mut o = W::new();
        o.t(t.len());
        for x in t {
            o.t(x[0]).t(x[1]).t(x[2]);
        }
        c.case("nr_delaunay", &i, &o);
    }
    // Validation des entiers.
    for _ in 0..1500 {
        let k = g.range_i(0, 7) as usize;
        let mut cfg = gnss_engine::ar::ArConfig { min_amb: 1, max_exclusions: g.below(3) as usize, ..Default::default() };
        cfg.consistency_alpha = *g.pick(&[1e-3, 0.0, 0.05]);
        cfg.ratio_threshold = *g.pick(&[2.0, 3.0, 1.5]);
        cfg.min_success_rate = *g.pick(&[0.99, 0.9, 0.999]);
        let spread = *g.pick(&[0.05, 0.3, 0.5]);
        let a = DVector::from_fn(k, |_, _| (g.range_i(-20, 20) as f64) + g.f64_in(spread));
        let l = DMatrix::from_fn(k, k, |r, c| if r >= c { g.f64_in(0.1) + if r == c { 0.05 } else { 0.0 } } else { 0.0 });
        let mut q = &l * l.transpose() * *g.pick(&[1.0, 0.01, 100.0, 1e-4]);
        if k > 0 && g.below(10) == 0 {
            q[(0, 0)] = -1.0;
        }
        let min_amb = g.below(4) as usize;
        let mut i = W::new();
        ar_config_in(&mut i, &cfg);
        i.t(k).t(min_amb);
        for v in a.iter() {
            i.f(*v);
        }
        for v in q.iter() {
            i.f(*v);
        }
        let mut o = W::new();
        fix_out(&mut o, &validate_integers(&a, &q, &cfg, min_amb));
        c.case("nr_validate", &i, &o);
    }
    // Plans du réseau.
    for _ in 0..800 {
        let n = g.below(6) as usize;
        let st: Vec<NetStation> = (0..n).map(|k| rand_station(&mut g, k)).collect();
        let systems: Vec<Sys> = [Sys::Gps, Sys::Galileo, Sys::Beidou, Sys::Glonass].into_iter().filter(|_| g.below(3) != 0).collect();
        let by = g.below(2) == 0;
        let mut i = W::new();
        i.t(n);
        for s in &st {
            station_in(&mut i, s);
        }
        i.t(systems.len());
        for s in &systems {
            i.t(*s as u8);
        }
        i.b(by);
        let bp = band_plan(&st, &systems);
        let mut o = W::new();
        plans_out(&mut o, &bp, l2_plan(&st, &bp), &l2_station_plan(&st, &bp, by));
        for code in [L2Code::Py, L2Code::Civil] {
            for a in ['W', 'L', 'S', 'X', 'C'] {
                o.b(code.has(a));
            }
        }
        c.case("nr_plans", &i, &o);
    }
    // Réseaux simulés.
    for k in 0..100 {
        let (i, o) = sim_case(&mut g, k, Mode::Plain);
        c.case("nr_run", &i, &o);
    }
    // Lot 3 : stations et liaisons de surveillance seulement, base déplacée, cadences rapides.
    let mut g = Rng(0x4E7_27D);
    for k in 0..60 {
        let (i, o) = sim_case(&mut g, k, Mode::Surv);
        c.case("nr_surv", &i, &o);
    }
    // Lot 3 : surveillance des bases (crate::bases) sur un réseau simulé dont une base saute.
    let mut g = Rng(0x4E7_27E);
    for k in 0..40 {
        let (i, o) = sim_case(&mut g, k, Mode::Bases);
        c.case("bs_run", &i, &o);
    }
    let n: Vec<usize> = BS_EVENTS.iter().map(|x| x.load(std::sync::atomic::Ordering::Relaxed)).collect();
    eprintln!("bs_run : événements (écartée, revenue, nouvelle position, réintégrée, suivi perdu) = {n:?}");
}


static BS_EVENTS: [std::sync::atomic::AtomicUsize; 5] = [
    std::sync::atomic::AtomicUsize::new(0),
    std::sync::atomic::AtomicUsize::new(0),
    std::sync::atomic::AtomicUsize::new(0),
    std::sync::atomic::AtomicUsize::new(0),
    std::sync::atomic::AtomicUsize::new(0),
];

#[derive(Clone, Copy, PartialEq, Eq)]
enum Mode {
    Plain,
    Surv,
    Bases,
}

pub fn reglages_in(i: &mut W, r: &gnss_engine::bases::ReglagesBases) {
    i.f(r.saut_m).t(r.liaisons_min).f(r.travers).f(r.maintien_s).f(r.maintien_m).f(r.maintien_rapide_m).t(r.rapide_s);
    i.f(r.trou_max_s).f(r.attente_max_s).f(r.calme_s).f(r.stable_s).f(r.retour_part);
}

pub fn variations_out(o: &mut W, v: &[gnss_engine::bases::Variation]) {
    o.t(v.len());
    for x in v {
        o.t(x.lien).t(x.a).t(x.b);
        match x.d_m {
            Some(d) => o.fc(d[0]).fc(d[1]).fc(d[2]),
            None => o.none(),
        };
    }
}

pub fn evenements_out(o: &mut W, ev: &[gnss_engine::bases::EvenementBase]) {
    use gnss_engine::bases::EvenementBase as E;
    o.t(ev.len());
    for e in ev {
        match e {
            E::Ecartee { t, base, saut_m } => o.t(0).t(t.sec).f(t.frac).t(base).fc(saut_m[0]).fc(saut_m[1]).fc(saut_m[2]),
            E::Revenue { t, base } => o.t(1).t(t.sec).f(t.frac).t(base),
            E::NouvellePosition { t, base, saut_m, repere } => o
                .t(2)
                .t(t.sec)
                .f(t.frac)
                .t(base)
                .fc(saut_m[0])
                .fc(saut_m[1])
                .fc(saut_m[2])
                .fc(repere[0])
                .fc(repere[1])
                .fc(repere[2]),
            E::Reintegree { t, base } => o.t(3).t(t.sec).f(t.frac).t(base),
            E::SuiviPerdu { t, base } => o.t(4).t(t.sec).f(t.frac).t(base),
        };
    }
}

fn sim_case(g: &mut Rng, k: usize, mode: Mode) -> (W, W) {
    let mut world = rand_config(g, k);
    world.duration_s = *g.pick(&[300.0, 900.0, 1500.0]);
    world.noise_code = *g.pick(&[0.3, 0.1, 1.0]);
    world.noise_phase = *g.pick(&[0.002, 0.001]);
    if g.below(4) != 0 {
        world.slip_every_s = None;
    }
    world.interval_s = 30.0;
    if mode == Mode::Surv {
        world.interval_s = *g.pick(&[5.0, 10.0, 30.0]);
        world.duration_s = world.interval_s * *g.pick(&[30.0, 60.0]);
    }
    if mode == Mode::Bases {
        world.duration_s = *g.pick(&[3000.0, 3600.0]);
        world.slip_every_s = None;
        world.noise_phase = 0.001;
        world.noise_code = 0.3;
    }
    world.atmosphere = None;
    world.motion = Motion::Static;
    world.systems = match g.below(4) {
        0 => vec![Sys::Gps],
        1 => vec![Sys::Gps, Sys::Galileo, Sys::Beidou],
        _ => vec![Sys::Gps, Sys::Galileo],
    };
    if g.below(2) == 0 {
        world.signals[0] = (Sys::Gps, vec![Signal::new(1, 'C'), Signal::new(2, 'W'), Signal::new(2, 'L'), Signal::new(5, 'Q')]);
        world.signals[1] = (Sys::Galileo, vec![Signal::new(1, 'C'), Signal::new(5, 'Q'), Signal::new(7, 'Q')]);
    }
    let center = Geodetic { lat: 0.8 + g.f64_in(0.1), lon: 0.05 + g.f64_in(0.1), h: 200.0 };
    let mut net = NetworkConfig::new(center, world.clone());
    let side = *g.pick(&[5.0, 15.0, 40.0]);
    let layout = match g.below(3) {
        0 => triangle(side),
        1 => grid(2, 2, side),
        _ => sparse(3, 2, side, g.next()),
    };
    for (j, (e, n)) in layout.iter().enumerate() {
        let m = net.atmosphere.geodetic_at(*e, *n, 100.0 + g.f64_in(50.0));
        let mut r = NetReceiver::base(&format!("B{j}"), m);
        r.arp_h = g.f64_in(2.0).abs();
        net.receivers.push(r);
    }
    let run = simulate(&net);
    let truth = NetworkTruth::from_run(&net, &run);
    let mut cfg = NetConfig::default();
    if g.below(3) != 0 {
        cfg.wl_min_epochs = 3;
        cfg.wl_min_span_s = 60.0;
        cfg.nl_min_span_s = 30.0;
        cfg.nl_hold_span_s = 30.0;
        cfg.nl.min_arc_epochs = 2;
        cfg.nl.hold_min_epochs = 2;
    }
    cfg.l2_by_tracking = g.below(2) == 0;
    cfg.wl_monitor = g.below(5) != 0;
    cfg.max_link_km = *g.pick(&[100.0, 30.0]);
    if g.below(3) == 0 {
        cfg.systems = vec![Sys::Gps, Sys::Galileo, Sys::Beidou, Sys::Glonass];
    }
    if mode == Mode::Bases {
        cfg.wl_min_epochs = 3;
        cfg.wl_min_span_s = 60.0;
        cfg.nl_min_span_s = 30.0;
        cfg.nl_hold_span_s = 30.0;
        cfg.nl.min_arc_epochs = 2;
        cfg.nl.hold_min_epochs = 2;
        cfg.max_link_km = 100.0;
    }
    let drops: Vec<(bool, bool, bool)> = (0..run.receivers.len()).map(|_| (g.below(6) == 0, g.below(6) == 0, g.below(8) == 0)).collect();
    let seed = g.next();
    let mut h = Rng(seed);
    // Mesures altérées (le C rejoue le même générateur).
    let obs: Vec<Vec<EpochObs>> = run
        .receivers
        .iter()
        .zip(&drops)
        .map(|(r, (dw, dl, alt))| {
            r.obs
                .iter()
                .map(|e| {
                    let mut e = e.clone();
                    for s in e.sats.iter_mut() {
                        s.signals.retain(|x| {
                            !(s.sat.sys == Sys::Gps && x.sig.band == 2 && ((*dw && x.sig.attr == 'W') || (*dl && x.sig.attr == 'L')))
                        });
                    }
                    if *alt {
                        alter(&mut h, &mut e);
                    }
                    e
                })
                .collect()
        })
        .collect();
    let mut pre = W::new();
    let ne0 = obs.first().map_or(0, |v| v.len());
    // Lot 3, surveillance des bases : une base saute (et revient parfois) ; ses mesures portent
    // la différence de distance aux satellites.
    let mut saut: Option<(usize, usize, usize, [f64; 3])> = None;
    if mode == Mode::Bases {
        let j = g.below(run.receivers.len() as u64) as usize;
        let k0 = g.range_i(ne0 as i64 / 2, 3 * ne0 as i64 / 4).max(0) as usize;
        let k1 = if g.below(2) == 0 { k0 + g.range_i(10, 30) as usize } else { usize::MAX };
        let d = [g.f64_in(0.05), g.f64_in(0.05), *g.pick(&[0.2, -0.25, 0.15, 0.3])];
        pre.t(j).t(k0).t(if k1 == usize::MAX { 0 } else { k1 }).b(k1 != usize::MAX).f(d[0]).f(d[1]).f(d[2]);
        saut = Some((j, k0, k1, d));
    }
    let mut obs = obs;
    if let Some((j, k0, k1, d)) = saut {
        let tr = truth.receiver(&run.receivers[j].receiver.name).expect("vérité");
        let p = tr.ecef;
        let de = Geodetic::from_ecef(&p).from_enu(&d);
        let q = [p[0] + de[0], p[1] + de[1], p[2] + de[2]];
        let dist = |a: &[f64; 3], b: &[f64; 3]| {
            let v = [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
            (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt()
        };
        for (k, e) in obs[j].iter_mut().enumerate() {
            if k < k0 || k >= k1 {
                continue;
            }
            let t = e.t;
            for s in e.sats.iter_mut() {
                let Some(eph) = run.nav.select(s.sat, t) else { continue };
                let sp = eph.state(t).pos;
                let delta = dist(&sp, &q) - dist(&sp, &p);
                let ch = s.glo_channel;
                let sys = s.sat.sys;
                for x in s.signals.iter_mut() {
                    if let Some(c) = x.code.as_mut() {
                        *c += delta;
                    }
                    if let (Some(ph), Some(f)) = (x.phase.as_mut(), gnss_engine::sat::frequency(sys, x.sig.band, ch)) {
                        *ph += delta * f / gnss_engine::sat::C;
                    }
                }
            }
        }
    }
    let stations: Vec<NetStation> = run
        .receivers
        .iter()
        .enumerate()
        .map(|(j, r)| {
            let tr = truth.receiver(&r.receiver.name).expect("vérité");
            let mut s = NetStation::new(&r.receiver.name, tr.ecef);
            s.arp_enu = [0.0, 0.0, r.receiver.arp_h];
            s.receiver = g.pick(&["", "", "UNICORE UM980"]).to_string();
            if g.below(5) == 0 {
                s.antenna = Some(antenna(g));
            }
            if g.below(4) != 0 {
                for (sys, sigs) in &world.signals {
                    let b: BTreeSet<u8> = sigs.iter().map(|x| x.band).collect();
                    s.bands.insert(*sys, b);
                }
            }
            if g.below(3) != 0 {
                for (sys, sigs) in &world.signals {
                    for x in sigs {
                        if *sys == Sys::Gps && x.band == 2 && ((drops[j].0 && x.attr == 'W') || (drops[j].1 && x.attr == 'L')) {
                            continue;
                        }
                        s.phase_codes.entry((*sys, x.band)).or_default().insert(x.attr);
                    }
                }
            }
            if g.below(2) == 0 {
                let mut t = L2Tracked::default();
                for e in &obs[j] {
                    t.add(e);
                }
                s.l2_tracked = Some(t);
            }
            s
        })
        .collect();
    let mut move_spec: Option<(usize, usize, [f64; 3])> = None;
    if mode == Mode::Surv {
        let noms: Vec<String> = (0..stations.len()).map(|j| format!("B{j}")).chain(["zz".to_string()]).collect();
        let ns = g.below(3) as usize;
        let seuls: Vec<String> = (0..ns).map(|_| g.pick(&noms).clone()).collect();
        let nl = g.below(5) as usize;
        let liens: Vec<(String, String)> = (0..nl).map(|_| (g.pick(&noms).clone(), g.pick(&noms).clone())).collect();
        pre.t(seuls.len());
        for x in &seuls {
            pre.x(x.as_bytes());
        }
        pre.t(liens.len());
        for (a, b) in &liens {
            pre.x(a.as_bytes()).x(b.as_bytes());
        }
        cfg.surveillance_only = seuls;
        cfg.surveillance_links = liens;
        let at = g.below(ne0 as u64 + 1) as usize;
        let idx = g.below(stations.len() as u64 + 1) as usize;
        let dd = [g.f64_in(0.3), g.f64_in(0.3), g.f64_in(0.3)];
        pre.t(at).t(idx).f(dd[0]).f(dd[1]).f(dd[2]);
        move_spec = Some((at, idx, dd));
    }
    let mut regl = gnss_engine::bases::ReglagesBases::default();
    let mut use_noter = false;
    let mut appliquer = false;
    if mode == Mode::Bases {
        regl.liaisons_min = *g.pick(&[2usize, 3, 2]);
        regl.maintien_s = *g.pick(&[150.0, 90.0, 150.0]);
        regl.calme_s = *g.pick(&[1800.0, 300.0, 600.0]);
        regl.stable_s = *g.pick(&[3600.0, 300.0, 600.0]);
        regl.trou_max_s = *g.pick(&[600.0, 120.0]);
        regl.saut_m = *g.pick(&[0.10, 0.08]);
        use_noter = g.below(2) == 0;
        appliquer = g.below(2) == 0;
        reglages_in(&mut pre, &regl);
        pre.b(use_noter).b(appliquer);
    }
    let mut i = W::new();
    i.raw(pre.as_str());
    config_in(&mut i, &world);
    geo_in(&mut i, &center);
    atmosphere_in(&mut i, &net.atmosphere);
    i.t(net.receivers.len());
    for r in &net.receivers {
        i.x(r.name.as_bytes()).f(r.arp_h);
        geo_in(&mut i, &r.marker);
    }
    net_config_in(&mut i, &cfg);
    for (s, d) in stations.iter().zip(&drops) {
        station_in(&mut i, s);
        i.b(d.0).b(d.1).b(d.2);
    }
    i.t(seed);
    let n_st = stations.len();
    let mut core = NetCore::new(cfg, stations);
    let mut sb = gnss_engine::bases::SurveillanceBases::new(n_st, regl);
    let mut o = W::new();
    plans_out(&mut o, &core.band_plan, core.l2_plan, &core.l2_stations);
    o.t(core.links.len());
    for l in &core.links {
        o.t(l.a).t(l.b).fc(l.len_m).fc(l.dh_m);
    }
    o.t(core.triangles.len());
    for t in &core.triangles {
        o.t(t.stations[0]).t(t.stations[1]).t(t.stations[2]);
        for (l, s) in t.links {
            o.t(l).t(s);
        }
    }
    let ne = obs.first().map_or(0, |v| v.len());
    let mut ts = TruthStats::default();
    let mut last = NetEpoch::default();
    let inject_at = g.below(ne as u64 + 1) as usize;
    let inject_stage = if g.below(2) == 0 { Stage::WideLane } else { Stage::NarrowLane };
    i.t(ne).t(inject_at).t(inject_stage as u8);
    for k in 0..ne {
        let present: Vec<bool> = (0..obs.len()).map(|_| g.below(if mode == Mode::Bases { 200 } else { 15 }) != 0).collect();
        for p in &present {
            i.b(*p);
        }
        let refs: Vec<Option<&EpochObs>> = obs.iter().zip(&present).map(|(v, p)| p.then(|| &v[k])).collect();
        let t = obs[0][k].t;
        let e = core.process(t, &refs, &run.nav);
        epoch_out(&mut o, &e);
        ts.compare(&core, &e, &truth, k);
        if let Some((at, idx, dd)) = move_spec.filter(|m| m.0 == k) {
            let m = core.stations.get(idx).map_or([1.0, 2.0, 3.0], |s| s.marker);
            o.b(core.deplacer_station(idx, [m[0] + dd[0], m[1] + dd[1], m[2] + dd[2]]));
            let _ = at;
        }
        if mode == Mode::Bases {
            let ev = if use_noter {
                sb.noter(&core, &e, &run.nav, t)
            } else {
                let v = sb.variations(&core, &e, &run.nav, t);
                variations_out(&mut o, &v);
                let reperes: Vec<[f64; 3]> = core.stations.iter().map(|s| s.marker).collect();
                sb.avancer(t, &v, &reperes)
            };
            evenements_out(&mut o, &ev);
            for x in &ev {
                let k = match x {
                    gnss_engine::bases::EvenementBase::Ecartee { .. } => 0,
                    gnss_engine::bases::EvenementBase::Revenue { .. } => 1,
                    gnss_engine::bases::EvenementBase::NouvellePosition { .. } => 2,
                    gnss_engine::bases::EvenementBase::Reintegree { .. } => 3,
                    gnss_engine::bases::EvenementBase::SuiviPerdu { .. } => 4,
                };
                BS_EVENTS[k].fetch_add(1, std::sync::atomic::Ordering::Relaxed);
            }
            for x in &ev {
                if let gnss_engine::bases::EvenementBase::NouvellePosition { base, repere, .. } = x {
                    if appliquer {
                        o.b(core.deplacer_station(*base, *repere));
                        sb.position_appliquee(*base, t);
                    }
                }
            }
            for b in 0..n_st + 1 {
                o.b(sb.ecartee(b));
            }
            for tr in &core.triangles {
                o.b(sb.zone_ecartee(&tr.stations));
            }
        }
        if k == inject_at {
            let mut done = false;
            for li in 0..core.links.len() {
                for s in [1u8, 2, 3, 5, 7, 8, 11, 13, 15, 19, 20, 24, 30] {
                    for sys in [Sys::Gps, Sys::Galileo] {
                        if !done && core.inject_integer_error(li, Sat::new(sys, s), inject_stage, 1) {
                            done = true;
                            o.t(li).t(sys as u8).t(s);
                        }
                    }
                }
            }
            o.b(done);
        }
        last = e;
    }
    for l in &core.links {
        let s = &l.stats;
        o.x(l.signals().as_bytes()).t(s.epochs).t(s.sat_epochs).t(s.wl_sat_epochs).t(s.nl_sat_epochs).t(s.closed_sat_epochs);
        o.of(s.first_wl_s).of(s.first_nl_s).t(s.wl_fixed).t(s.nl_fixed).t(s.slips).t(s.wl_released).t(s.nl_released);
        o.t(s.closure_resets).t(s.nl_refusals.len());
        for (kname, n) in &s.nl_refusals {
            o.x(kname.as_bytes()).t(*n);
        }
        for sys in [Sys::Gps, Sys::Galileo, Sys::Beidou] {
            match l.band_pair(sys) {
                Some((a, b)) => o.t(a).t(b),
                None => o.none(),
            };
            for st in [l.a, l.b, 99] {
                match l.station_signals(sys, st) {
                    Some(x) => o.t(x[0].band).t(x[0].attr as u32).t(x[1].band).t(x[1].attr as u32),
                    None => o.none(),
                };
            }
        }
        for prn in [1u8, 5, 12] {
            let (a, b) = l.integers(Sat::new(Sys::Gps, prn));
            o.ou(a.map(|x| x as u64)).ou(b.map(|x| x as u64));
            o.ou(l.held(Sat::new(Sys::Gps, prn), Stage::NarrowLane).map(|x| x as u64));
        }
    }
    for cs in &core.closures {
        o.t(cs.wl_checked).t(cs.wl_failed).t(cs.nl_checked).t(cs.nl_failed).t(cs.wl_incomparable).t(cs.nl_incomparable);
        o.t(cs.no_majority.len());
        for (s, v) in &cs.no_majority {
            o.t(*s as u8).t(v[0]).t(v[1]);
        }
        o.t(cs.too_few.len());
        for (s, v) in &cs.too_few {
            o.t(*s as u8).t(v[0]).t(v[1]);
        }
        o.t(cs.no_majority_total(Stage::WideLane)).t(cs.too_few_total(Stage::NarrowLane));
    }
    for closed in [true, false] {
        let bc = core.corrections_from(0, &last, closed);
        o.t(bc.len());
        for b in bc {
            o.t(b.station).t(b.hops).t(b.sats.len());
            for s in &b.sats {
                o.t(s.sat.sys as u8).t(s.sat.prn).fc(s.el_deg).t(s.wl).t(s.n1).fc(s.iono_m).fc(s.nondisp_m);
                o.fc(s.tropo_model_m).fc(s.sigma_iono_m).fc(s.sigma_nondisp_m).b(s.closed);
            }
        }
    }
    for name in ["B0", "B2", "zz"] {
        o.ou(core.station(name).map(|x| x as u64));
    }
    match core.link_between(1, 0) {
        Some((l, s)) => o.t(l).t(s),
        None => o.none(),
    };
    o.t(ts.wl_checked).t(ts.wl_wrong).t(ts.nl_checked).t(ts.nl_wrong).t(ts.nl_wrong_closed).t(ts.corrections);
    for v in [
        ts.iono_rms_m, ts.iono_max_m, ts.nondisp_rms_m, ts.nondisp_max_m, ts.iono_truth_rms_m, ts.nondisp_truth_rms_m, ts.iono_max_sigma,
        ts.nondisp_max_sigma, ts.iono_chi2, ts.nondisp_chi2,
    ] {
        o.fc(v);
    }
    if mode == Mode::Surv {
        o.t(core.links.len());
        for l in &core.links {
            o.b(l.surveillance_only);
        }
    }
    (i, o)
}

/// Lot 3 : logique seule de la surveillance des bases (`avancer`) sur des variations tirées.
pub fn bases_avancer<O: Write>(c: &mut Corpus<O>) {
    use gnss_engine::bases::{EvenementBase, ReglagesBases, SurveillanceBases, Variation};
    use gnss_engine::time::Epoch;
    let mut g = Rng(0xBA5E_5);
    for k in 0..1500usize {
        let n = g.range_i(3, 6) as usize;
        // Liaisons : un anneau, des diagonales ; indices parfois très grands.
        let mut liens: Vec<(usize, usize, usize)> = Vec::new();
        let decal = if g.below(10) == 0 { 1_000_000_000usize } else { 0 };
        for a in 0..n {
            for b in a + 1..n {
                if b == a + 1 || g.below(3) != 0 {
                    liens.push((decal + liens.len() * if g.below(4) == 0 { 7 } else { 1 }, a, b));
                }
            }
        }
        let geo = |la: f64, lo: f64| Geodetic { lat: la.to_radians(), lon: lo.to_radians(), h: 50.0 }.to_ecef();
        let n_rep = if g.below(10) == 0 { n - 1 } else { n };
        let reperes: Vec<[f64; 3]> = (0..n_rep).map(|_| geo(43.0 + g.f64_in(0.5), 4.5 + g.f64_in(0.5))).collect();
        let mut r = ReglagesBases::default();
        if g.below(2) == 0 {
            r.liaisons_min = *g.pick(&[2usize, 3, 1, 0]);
            r.maintien_s = *g.pick(&[150.0, 60.0, 90.4]);
            r.calme_s = *g.pick(&[1800.0, 300.0, 120.0]);
            r.stable_s = *g.pick(&[3600.0, 300.0, 200.0]);
            r.trou_max_s = *g.pick(&[600.0, 60.0]);
            r.attente_max_s = *g.pick(&[600.0, 30.0]);
            r.travers = *g.pick(&[0.5, 0.2]);
            r.retour_part = *g.pick(&[0.5, 0.8]);
        }
        let pas = *g.pick(&[30i64, 30, 1, 5, 10]);
        let nep = if pas == 1 { g.range_i(200, 900) } else { g.range_i(60, 300) } as usize;
        let n_bases = if g.below(8) == 0 { n - 1 } else { n };
        let bruit = *g.pick(&[0.004, 0.0, 0.02]);
        // Sauts : (époque, base, vecteur) ; parfois un retour.
        let mut sauts: Vec<(usize, usize, [f64; 3])> = Vec::new();
        for _ in 0..g.below(4) {
            let e = g.below(nep as u64) as usize;
            let b = g.below(n as u64) as usize;
            let v = [g.f64_in(0.3), g.f64_in(0.3), *g.pick(&[0.2, -0.2, 0.12, 0.0, 0.05])];
            sauts.push((e, b, v));
            if g.below(2) == 0 {
                sauts.push((e + g.range_i(1, 200) as usize, b, [-v[0], -v[1], -v[2]]));
            }
        }
        let p_def = *g.pick(&[0u64, 0, 20, 5]);
        let p_abs = *g.pick(&[0u64, 0, 30]);
        let appliquer = g.below(2) == 0;
        let frac = *g.pick(&[0.0, 0.0, 0.4, 0.5, 0.6]);
        let t0 = g.range_i(0, 1_500_000_000) + (k as i64 % 3);
        let mut i = W::new();
        i.t(n).t(liens.len());
        for (l, a, b) in &liens {
            i.t(*l).t(*a).t(*b);
        }
        i.t(reperes.len());
        for p in &reperes {
            i.f(p[0]).f(p[1]).f(p[2]);
        }
        reglages_in(&mut i, &r);
        i.t(n_bases).t(pas).t(nep).f(bruit).t(t0).f(frac).b(appliquer);
        i.t(sauts.len());
        for (e, b, v) in &sauts {
            i.t(*e).t(*b).f(v[0]).f(v[1]).f(v[2]);
        }
        let mut s = SurveillanceBases::new(n_bases, r);
        let mut o = W::new();
        let rr = s.reglages();
        o.f(rr.saut_m).t(rr.liaisons_min);
        for e in 0..nep {
            let mut vs: Vec<Variation> = Vec::new();
            for (q, (l, a, b)) in liens.iter().enumerate() {
                if p_abs > 0 && g.below(p_abs) == 0 {
                    i.t(2);
                    continue;
                }
                if p_def > 0 && g.below(p_def) == 0 {
                    i.t(1);
                    vs.push(Variation { lien: *l, a: *a, b: *b, d_m: None });
                    continue;
                }
                i.t(0);
                let sgn = if (e + q) % 2 == 0 { 1.0 } else { -1.0 };
                let mut d = [bruit * sgn, -0.5 * bruit * sgn, 0.3 * bruit * sgn];
                for (se, sbase, v) in &sauts {
                    if *se == e {
                        for c in 0..3 {
                            if *b == *sbase {
                                d[c] += v[c];
                            } else if *a == *sbase {
                                d[c] -= v[c];
                            }
                        }
                    }
                }
                vs.push(Variation { lien: *l, a: *a, b: *b, d_m: Some(d) });
            }
            let t = Epoch::new(t0 + e as i64 * pas, frac);
            let ev = s.avancer(t, &vs, &reperes);
            evenements_out(&mut o, &ev);
            for x in &ev {
                if let EvenementBase::NouvellePosition { base, .. } = x {
                    if appliquer {
                        s.position_appliquee(*base, t);
                    }
                }
            }
            let mut flags = 0u64;
            for b in 0..n + 1 {
                if s.ecartee(b) {
                    flags |= 1 << b;
                }
            }
            o.t(flags);
        }
        o.b(s.zone_ecartee(&[0, 1, 2])).b(s.zone_ecartee(&[]));
        c.case("bs_avancer", &i, &o);
    }
}
