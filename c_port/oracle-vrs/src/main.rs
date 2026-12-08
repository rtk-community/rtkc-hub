//! Oracle du port C de gnss-vrs (lot 3) : géométrie, champ, synthèse (RTCM d'une station
//! virtuelle), sur les jeux d'essai du crate (scènes de `essais_obs.rs` : triangle simulé de
//! 52 km, rover au centre) et sur des variantes tirées. Même format de corpus que les autres
//! oracles (`tok.rs`, partagé avec oracle-engine).

#[path = "../../oracle-engine/src/tok.rs"]
mod tok;
mod etat;

use std::io::{BufWriter, Write};

use gnss_engine::eph::NavStore;
use gnss_engine::models::{norm, sub, AntennaModel, Geodetic, V3};
use gnss_engine::netrtk::{NetConfig, NetCore, NetEpoch, NetStation};
use gnss_engine::obs::{EpochObs, Msm7Encoder};
use gnss_engine::sim::{Motion, SimConfig};
use gnss_engine::simatmo::IonoRays;
use gnss_engine::simnet::{self, NetReceiver, NetworkConfig, NetworkRun};
use gnss_vrs::champ::ErreurTriangle;
use gnss_vrs::geometrie::{coordonnees, dans_le_triangle, poids_barycentriques, surface_ancree, Plan};
use gnss_vrs::{erreurs_triangle, interpoler, juger, servir, synthetiser, Decision, Demande, Methode, Motif, Resultat, Synthese};
use tok::{Corpus, Rng, W};

fn v3_in(i: &mut W, v: &V3) {
    i.f(v[0]).f(v[1]).f(v[2]);
}

fn rand_pt(g: &mut Rng, m: f64) -> (f64, f64) {
    match g.below(12) {
        0 => (0.0, 0.0),
        1 => (f64::NAN, 1.0),
        2 => (g.below(3) as f64 * 1000.0, g.below(3) as f64 * 1000.0),
        _ => (g.f64_in(m), g.f64_in(m)),
    }
}

fn geometrie<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x6E0_3E7);
    for _ in 0..3000 {
        let s = *g.pick(&[1.0, 3e4, 1e6, 1e-3]);
        let (a, b, cc, p) = (rand_pt(&mut g, s), rand_pt(&mut g, s), rand_pt(&mut g, s), rand_pt(&mut g, 2.0 * s));
        let cc = if g.below(10) == 0 { (2.0 * b.0 - a.0, 2.0 * b.1 - a.1) } else { cc };
        let mut i = W::new();
        for x in [a, b, cc, p] {
            i.f(x.0).f(x.1);
        }
        let mut o = W::new();
        match poids_barycentriques(a, b, cc, p) {
            Some(w) => {
                o.fc(w[0]).fc(w[1]).fc(w[2]).b(dans_le_triangle(w));
            }
            None => {
                o.none();
            }
        }
        let w = [g.f64_in(1.0), g.f64_in(1e-6), *g.pick(&[-1e-7, -1.1e-7, 0.0, 1.0])];
        i.f(w[0]).f(w[1]).f(w[2]);
        o.b(dans_le_triangle(w));
        c.case("gv_poids", &i, &o);
    }
    for _ in 0..3000 {
        let n = g.below(7) as usize;
        let ancre = rand_pt(&mut g, 3e4);
        let mes: Vec<(f64, f64, f64, f64)> = (0..n)
            .map(|_| {
                let p = rand_pt(&mut g, 3e4);
                let v = if g.below(15) == 0 { f64::INFINITY } else { g.f64_in(0.5) };
                let s = *g.pick(&[0.0, 0.01, -0.02, 1e-9, 0.003]);
                (p.0, p.1, v, s)
            })
            .collect();
        let mes = if g.below(8) == 0 && n >= 2 {
            // Mesures alignées avec l'ancrage.
            mes.iter().enumerate().map(|(k, m)| (ancre.0 + k as f64, ancre.1 + 2.0 * k as f64, m.2, m.3)).collect()
        } else {
            mes
        };
        let q = (g.f64_in(1e4), g.f64_in(1e4));
        let mut i = W::new();
        i.f(ancre.0).f(ancre.1).t(mes.len());
        for m in &mes {
            i.f(m.0).f(m.1).f(m.2).f(m.3);
        }
        i.f(q.0).f(q.1);
        let mut o = W::new();
        match surface_ancree(ancre, &mes) {
            Some(a) => {
                let (v, s) = a.predire(q.0, q.1);
                o.fc(a.pente_est).fc(a.pente_nord).fc(v).fc(s);
            }
            None => {
                o.none();
            }
        }
        c.case("gv_surface", &i, &o);
    }
    for _ in 0..1500 {
        let n = g.below(6) as usize;
        let ms: Vec<V3> = (0..n)
            .map(|_| {
                let geo = Geodetic { lat: g.f64_in(1.5), lon: g.f64_in(3.1), h: g.f64_in(3000.0) };
                geo.to_ecef()
            })
            .collect();
        let q = Geodetic { lat: g.f64_in(1.5), lon: g.f64_in(3.1), h: g.f64_in(100.0) };
        let mut i = W::new();
        i.t(n);
        for m in &ms {
            v3_in(&mut i, m);
        }
        i.f(q.lat).f(q.lon).f(q.h);
        let mut o = W::new();
        match Plan::du_reseau(&ms) {
            Some(p) => {
                for (e, nn) in coordonnees(&p, &ms) {
                    o.fc(e).fc(nn);
                }
                let (e, nn) = p.projeter_geo(&q);
                o.fc(e).fc(nn);
            }
            None => {
                o.none();
            }
        }
        c.case("gv_plan", &i, &o);
    }
}

// ---- Scènes (essais_obs.rs) ------------------------------------------------------------------

#[derive(Clone, Copy)]
struct Banc {
    duree_s: f64,
    pas_s: f64,
    graine: u64,
    bruit_code: f64,
    bruit_phase: f64,
    horloges_nulles: bool,
    horloges_bases_s: Option<[f64; 3]>,
    marees: bool,
    vent: bool,
    antenne_bases: bool,
}

fn banc_in(i: &mut W, b: &Banc) {
    i.f(b.duree_s).f(b.pas_s).t(b.graine).f(b.bruit_code).f(b.bruit_phase).b(b.horloges_nulles);
    match b.horloges_bases_s {
        Some(h) => i.f(h[0]).f(h[1]).f(h[2]),
        None => i.none(),
    };
    i.b(b.marees).b(b.vent).b(b.antenne_bases);
}

fn antenne_decalee() -> AntennaModel {
    let mut a = AntennaModel { name: "ESSAI DECALEE".into(), zen: (0.0, 90.0, 5.0), ..Default::default() };
    a.pco.insert(('G', 1), [0.0, 0.0, 0.10]);
    a.pco.insert(('G', 2), [0.0, 0.0, 0.12]);
    a.pco.insert(('G', 5), [0.0, 0.0, 0.12]);
    a
}

fn porter_antenne(obs: &mut [EpochObs], marqueur: &V3, nav: &NavStore, a: &AntennaModel) {
    let geo = Geodetic::from_ecef(marqueur);
    for e in obs.iter_mut() {
        for so in &mut e.sats {
            let Some(eph) = nav.select(so.sat, e.t) else { continue };
            let pos = eph.state(e.t.add_secs(-0.075)).pos;
            let (az, el) = gnss_engine::models::azimuth_elevation(&geo, marqueur, &pos);
            for sig in &mut so.signals {
                let Some(f) = gnss_engine::sat::frequency(so.sat.sys, sig.sig.band, so.glo_channel) else { continue };
                let d = a.receiver_correction(so.sat.sys, sig.sig.band, az, el);
                if let Some(c) = sig.code.as_mut() {
                    *c += d;
                }
                if let Some(p) = sig.phase.as_mut() {
                    *p += d * f / gnss_engine::sat::C;
                }
            }
        }
    }
}

struct Scene {
    run: NetworkRun,
    core: NetCore,
    epochs: Vec<NetEpoch>,
    coords: Vec<(f64, f64)>,
    rover_est: f64,
    rover_nord: f64,
    rover_ecef: V3,
}

fn scene(b: &Banc) -> Scene {
    let centre = Geodetic { lat: 43.6_f64.to_radians(), lon: 1.4_f64.to_radians(), h: 150.0 };
    let world = SimConfig {
        duration_s: b.duree_s,
        interval_s: b.pas_s,
        seed: b.graine,
        noise_code: b.bruit_code,
        noise_phase: b.bruit_phase,
        tides: b.marees,
        windup: b.vent,
        clk_rcv_s: if b.horloges_nulles { 0.0 } else { 50e-6 },
        clk_rcv_drift: if b.horloges_nulles { 0.0 } else { 2e-9 },
        ..Default::default()
    };
    let mut cfg = NetworkConfig::new(centre, world);
    cfg.atmosphere.iono.rays = IonoRays::Parallel;
    cfg.atmosphere.iono.bump = None;
    cfg.atmosphere.iono.wave = None;
    let atmo = cfg.atmosphere;
    for (k, (e, n)) in simnet::triangle(30.0 * 3f64.sqrt()).iter().enumerate() {
        cfg.receivers.push(NetReceiver::base(&format!("B{:03}", k + 1), atmo.geodetic_at(*e, *n, 150.0)));
    }
    let (re, rn) = (3.0, -2.0);
    cfg.receivers.push(NetReceiver::rover("ROV1", atmo.geodetic_at(re, rn, 150.0), Motion::Static));
    cfg.receivers.push(NetReceiver::base("PRES", atmo.geodetic_at(re + 1.0, rn, 150.0)));
    if b.horloges_nulles {
        for r in &mut cfg.receivers {
            r.clock_s = Some(0.0);
        }
    }
    if let Some(h) = b.horloges_bases_s {
        for (r, c) in cfg.receivers.iter_mut().zip(h) {
            r.clock_s = Some(c);
        }
    }
    let mut run = simnet::simulate(&cfg);
    let antenne = b.antenne_bases.then(antenne_decalee);
    if let Some(a) = &antenne {
        let nav = run.nav.clone();
        for (r, rc) in run.receivers[..3].iter_mut().zip(&cfg.receivers[..3]) {
            porter_antenne(&mut r.obs, &rc.marker.to_ecef(), &nav, a);
        }
    }
    let stations: Vec<NetStation> = cfg.receivers[..3]
        .iter()
        .map(|r| {
            let mut st = NetStation::new(&r.name, r.marker.to_ecef());
            st.antenna = antenne.clone();
            st
        })
        .collect();
    let mut core = NetCore::new(NetConfig::default(), stations);
    let n = run.receivers.iter().map(|r| r.truth.len()).min().unwrap_or(0);
    let mut epochs = Vec::with_capacity(n);
    for k in 0..n {
        let t = run.receivers[0].truth[k].t;
        let obs: Vec<_> = run.receivers[..3].iter().map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3)).collect();
        epochs.push(core.process(t, &obs, &run.nav));
    }
    let marqueurs: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let plan = Plan::du_reseau(&marqueurs).expect("plan");
    let coords = coordonnees(&plan, &marqueurs);
    let rover_ecef = run.receivers[3].receiver.marker.to_ecef();
    let (rover_est, rover_nord) = plan.projeter(&rover_ecef);
    let _ = norm(&sub(&rover_ecef, &rover_ecef));
    Scene { run, core, epochs, coords, rover_est, rover_nord, rover_ecef }
}

fn epoch_obs_out(o: &mut W, e: &EpochObs) {
    o.t(e.t.sec).f(e.t.frac).t(e.station_id).t(e.sats.len());
    for s in &e.sats {
        o.t(s.sat.sys as u8).t(s.sat.prn);
        match s.glo_channel {
            Some(c) => o.t(c),
            None => o.none(),
        };
        o.t(s.signals.len());
        for x in &s.signals {
            o.t(x.sig.band).t(x.sig.attr as u32);
            for v in [x.code, x.phase, x.doppler, x.cnr] {
                match v {
                    Some(v) => o.fc(v),
                    None => o.none(),
                };
            }
            o.ou(x.lock_ms).b(x.slip).b(x.half_cycle);
        }
    }
}

fn resultat_out(o: &mut W, r: &Resultat) {
    o.t(r.methode as u8).ou(r.ancrage.map(|x| x as u64)).ou(r.triangle.map(|x| x as u64));
    o.fc(r.poids[0]).fc(r.poids[1]).fc(r.poids[2]).b(r.interieur).t(r.satellites.len());
    for s in &r.satellites {
        o.t(s.sat.sys as u8).t(s.sat.prn).fc(s.iono_m).fc(s.nondisp_m).fc(s.sigma_iono_m).fc(s.sigma_nondisp_m);
    }
}

fn erreurs_out(o: &mut W, v: &[ErreurTriangle]) {
    o.t(v.len());
    for e in v {
        o.t(e.sat.sys as u8).t(e.sat.prn);
        for s in &e.sommets {
            o.t(s.station).fc(s.iono_m).fc(s.nondisp_m).fc(s.sigma_iono_m).fc(s.sigma_nondisp_m);
        }
        o.fc(e.fermeture_iono_m).fc(e.fermeture_nondisp_m);
    }
}

fn synthese_out(o: &mut W, s: &Synthese) {
    epoch_obs_out(o, &s.epoch);
    o.t(s.ancrage).ou(s.triangle.map(|x| x as u64)).b(s.interieur).t(s.n_sat).t(s.fermes_min);
    o.fc(s.sigma_iono_m).fc(s.sigma_nondisp_m).fc(s.sigma_tropo_m).x(&s.rtcm);
}

fn decision_out(o: &mut W, d: &Option<Decision>) {
    match d {
        None => {
            o.none();
        }
        Some(Decision::Sert(s)) => {
            o.t(0);
            synthese_out(o, s);
        }
        Some(Decision::Refuse { motif, .. }) => {
            let m = match motif {
                Motif::HorsDuReseau => 0,
                Motif::TriangleOuvert => 1,
                Motif::TropPeuDeSatellites => 2,
            };
            o.t(1).t(m);
        }
    }
    if let Some(d) = d {
        let q = d.qualite();
        o.b(q.interieur).b(q.ferme).t(q.n_sat).t(q.fermes_min).fc(q.sigma_iono_m).fc(q.sigma_nondisp_m).fc(q.sigma_tropo_m);
        o.x(q.raison.as_bytes()).ou(q.ancrage.map(|x| x as u64)).ou(q.triangle.map(|x| x as u64));
    }
}

fn scenes<O: Write>(c: &mut Corpus<O>) {
    let base = Banc {
        duree_s: 1_200.0,
        pas_s: 30.0,
        graine: 42,
        bruit_code: 0.0,
        bruit_phase: 0.0,
        horloges_nulles: true,
        horloges_bases_s: None,
        marees: false,
        vent: true,
        antenne_bases: false,
    };
    // Les jeux d'essai du crate (essais_obs.rs), puis des variantes tirées.
    let mut bancs = vec![
        base,
        Banc { antenne_bases: true, ..base },
        Banc { horloges_nulles: false, horloges_bases_s: Some([300e-6, -450e-6, 400e-6]), ..base },
        Banc {
            duree_s: 1_100.0,
            pas_s: 1.0,
            graine: 43,
            bruit_code: 0.3,
            bruit_phase: 0.002,
            horloges_nulles: false,
            horloges_bases_s: None,
            marees: true,
            vent: true,
            antenne_bases: false,
        },
    ];
    let mut g = Rng(0x56_2501);
    for _ in 0..16 {
        let pas = *g.pick(&[30.0, 15.0, 10.0, 5.0]);
        bancs.push(Banc {
            duree_s: pas * *g.pick(&[40.0, 80.0, 120.0]),
            pas_s: pas,
            graine: g.below(1000),
            bruit_code: *g.pick(&[0.0, 0.3, 0.1]),
            bruit_phase: *g.pick(&[0.0, 0.002, 0.001]),
            horloges_nulles: g.below(2) == 0,
            horloges_bases_s: if g.below(3) == 0 { Some([g.f64_in(5e-4), g.f64_in(5e-4), g.f64_in(5e-4)]) } else { None },
            marees: g.below(2) == 0,
            vent: g.below(4) != 0,
            antenne_bases: g.below(3) == 0,
        });
    }
    for b in &bancs {
        let sc = scene(b);
        let mut i = W::new();
        banc_in(&mut i, b);
        let mut o = W::new();
        o.t(sc.epochs.len()).fc(sc.rover_est).fc(sc.rover_nord);
        for (x, y) in &sc.coords {
            o.fc(*x).fc(*y);
        }
        let mut enc_sert = Msm7Encoder::new();
        let mut enc_haut = Msm7Encoder::new();
        let mut enc_mc = Msm7Encoder::new();
        let (mut servies, mut octets) = (0usize, 0usize);
        for (k, ep) in sc.epochs.iter().enumerate() {
            let t = sc.run.receivers[0].truth[k].t;
            let bases: Vec<Option<&EpochObs>> =
                sc.run.receivers[..3].iter().map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3)).collect();
            let dem = |est: f64, nord: f64, position: V3, hauteur: Option<f64>, methode: Methode| Demande {
                nav: &sc.run.nav,
                coords: &sc.coords,
                est_m: est,
                nord_m: nord,
                position,
                bases: &bases,
                station_id: 2101,
                hauteur_antenne_m: hauteur,
                methode,
            };
            resultat_out(&mut o, &interpoler(&sc.core, ep, sc.rover_est, sc.rover_nord, &sc.coords, Methode::Lineaire));
            resultat_out(&mut o, &interpoler(&sc.core, ep, sc.rover_est, sc.rover_nord, &sc.coords, Methode::MoindresCarres));
            erreurs_out(&mut o, &erreurs_triangle(&sc.core, ep, 0));
            // Le rover : servir (encodeur gardé d'une époque à l'autre).
            let dsert = servir(&sc.core, ep, &dem(sc.rover_est, sc.rover_nord, sc.rover_ecef, None, Methode::Lineaire), &mut enc_sert);
            if let Some(Decision::Sert(s)) = &dsert {
                servies += 1;
                octets += s.rtcm.len();
            }
            decision_out(&mut o, &dsert);
            // Un autre point, 1006 avec hauteur d'antenne.
            let geo = Geodetic::from_ecef(&sc.rover_ecef);
            let d = geo.from_enu(&[-4000.0, 6000.0, 35.0]);
            let p2 = [sc.rover_ecef[0] + d[0], sc.rover_ecef[1] + d[1], sc.rover_ecef[2] + d[2]];
            let h = if k % 3 == 0 { Some(1.5) } else if k % 3 == 1 { Some(-1.0) } else { None };
            match synthetiser(&sc.core, ep, &dem(sc.rover_est - 4000.0, sc.rover_nord + 6000.0, p2, h, Methode::Lineaire), &mut enc_haut) {
                Some(s) => synthese_out(&mut o, &s),
                None => {
                    o.none();
                }
            }
            // Dehors, puis moindres carrés.
            decision_out(&mut o, &juger(&sc.core, ep, &dem(sc.rover_est + 80_000.0, sc.rover_nord, sc.rover_ecef, None, Methode::Lineaire)));
            decision_out(
                &mut o,
                &servir(&sc.core, ep, &dem(sc.rover_est, sc.rover_nord, sc.rover_ecef, None, Methode::MoindresCarres), &mut enc_mc),
            );
        }
        eprintln!("gv_scene pas {} s : {servies}/{} époques servies au rover, {octets} octets RTCM", b.pas_s, sc.epochs.len());
        c.case("gv_scene", &i, &o);
    }
}

fn pavage<O: Write>(c: &mut Corpus<O>) {
    use gnss_vrs::tuiles::{Affectation, Pavage, Tuile};
    let mut g = Rng(0x7A_7A6E);
    let tq = |g: &mut Rng| -> i32 {
        match g.below(8) {
            0 => *g.pick(&[i32::MIN, i32::MAX, i32::MIN + 1, -1, 0]),
            1 => g.next() as i32,
            _ => g.range_i(-200, 200) as i32,
        }
    };
    for _ in 0..3000 {
        let a = Tuile::new(tq(&mut g), tq(&mut g));
        let b = Tuile::new(tq(&mut g), tq(&mut g));
        let mut i = W::new();
        i.t(a.q).t(a.r).t(b.q).t(b.r);
        let mut o = W::new();
        for v in a.voisines() {
            o.t(v.q).t(v.r);
        }
        o.t(a.pas_vers(b)).t(a.identifiant()).x(a.nom().as_bytes()).t(a.cmp(&b) as i8);
        c.case("gv_tuile", &i, &o);
    }
    for _ in 0..1500 {
        let origine = Geodetic {
            lat: if g.below(20) == 0 { f64::NAN } else { g.f64_in(1.4) },
            lon: g.f64_in(3.1),
            h: g.f64_in(500.0),
        };
        let rayon = *g.pick(&[10e3, 15e3, 20e3, 0.0, -5.0, f64::INFINITY, 2500.0, 1.0]);
        let mut i = W::new();
        i.f(origine.lat).f(origine.lon).f(origine.h).f(rayon);
        let mut o = W::new();
        let Some(p) = Pavage::nouveau(origine, rayon) else {
            o.none();
            c.case("gv_pavage", &i, &o);
            continue;
        };
        o.fc(p.rayon_m()).fc(p.apotheme_m()).fc(p.surface_m2());
        let n = g.range_i(1, 12) as usize;
        let marge = *g.pick(&[0.0, 500.0, -10.0, 2000.0]);
        i.t(n).f(marge);
        let mut aff = Affectation::default();
        for _ in 0..n {
            let geo = Geodetic {
                lat: origine.lat + g.f64_in(0.02),
                lon: origine.lon + g.f64_in(0.02),
                h: g.f64_in(300.0),
            };
            let x = geo.to_ecef();
            let x = if g.below(25) == 0 { [f64::NAN, x[1], x[2]] } else { x };
            v3_in(&mut i, &x);
            let (e, nn) = p.plan(&x);
            o.fc(e).fc(nn);
            let t = p.tuile(&x);
            o.t(t.q).t(t.r);
            let (ce, cn) = p.centre_plan(t);
            o.fc(ce).fc(cn);
            for v in p.centre(t, 50.0) {
                o.fc(v);
            }
            for (a, b) in p.sommets_plan(t) {
                o.fc(a).fc(b);
            }
            for (a, b) in p.sommets(t) {
                o.fc(a).fc(b);
            }
            o.fc(p.norme_hex(t, e, nn)).b(p.dans(t, e, nn, marge)).fc(p.distance_centre_m(t, &x));
            match aff.suivre(&p, e, nn, marge) {
                Some((a, b)) => o.t(a.q).t(a.r).t(b.q).t(b.r),
                None => o.none(),
            };
            o.t(aff.changements);
        }
        c.case("gv_pavage", &i, &o);
    }
}

fn site_reglages_in(i: &mut W, r: &gnss_vrs::biais_site::ReglagesSite) {
    i.t(r.jours).t(r.min_jours).t(r.min_epoques).f(r.case_az_deg).f(r.case_el_deg).t(r.min_case);
    i.f(r.max_plan_m).f(r.max_haut_m).f(r.saut_plan_m).f(r.saut_haut_m);
}

fn etat_site_out(o: &mut W, e: &gnss_vrs::biais_site::EtatSite) {
    use gnss_vrs::biais_site::EtatSite;
    match e {
        EtatSite::Connu { enu_m, cases, jours, premier, dernier } => {
            o.t(0).fc(enu_m[0]).fc(enu_m[1]).fc(enu_m[2]).t(cases).t(jours).t(premier).t(dernier)
        }
        EtatSite::Apprentissage { jours, requis } => o.t(1).t(jours).t(requis),
        EtatSite::TropGrand { enu_m } => o.t(2).fc(enu_m[0]).fc(enu_m[1]).fc(enu_m[2]),
    };
    o.b(e.connu()).x(e.texte().as_bytes());
}

fn jour_site_out(o: &mut W, j: &gnss_vrs::biais_site::JourSite) {
    o.t(j.jour).t(j.epoques).fc(j.enu_m[0]).fc(j.enu_m[1]).fc(j.enu_m[2]).b(j.appris).t(j.carte.len());
    for ((a, e), (m, n)) in &j.carte {
        o.t(a).t(e).fc(*m).t(n);
    }
}

fn rand_csv(g: &mut Rng) -> String {
    use gnss_vrs::biais_site::{ecrire_historique, JourSite};
    use std::collections::BTreeMap;
    let nj = g.below(10) as usize;
    let mut jours = Vec::new();
    for _ in 0..nj {
        let mut carte = BTreeMap::new();
        for _ in 0..g.below(12) {
            carte.insert((g.range_i(-2, 25) as i32, g.range_i(-1, 18) as i32), (g.f64_in(0.03), g.range_i(0, 60) as usize));
        }
        jours.push(JourSite {
            jour: 20_000 + g.range_i(0, 40),
            epoques: g.range_i(0, 3000) as usize,
            enu_m: [g.f64_in(0.03), g.f64_in(0.03), g.f64_in(0.06)],
            carte,
            appris: g.below(5) != 0,
        });
    }
    let mut t = ecrire_historique(&jours);
    for _ in 0..g.below(4) {
        let junk = *g.pick(&[
            "jour,2026-999,5,1,2,3,1\n",
            "jour,2026-010,x,1,2,3,1\n",
            "case,2026-010,1,2,3\n",
            "case,2026-010,1,2,3.5,7\n",
            " jour , 2026-011 , +5 , 1.5 , -2 , 3e1 , 1 \r\n",
            "case,1970-001,99999999999,2,3,4\n",
            "jour,1970-001,10,inf,NaN,0,0\n",
            "\n,,,\n",
        ]);
        t.push_str(junk);
    }
    t
}

fn biais_site<O: Write>(c: &mut Corpus<O>) {
    use gnss_engine::time::Epoch;
    use gnss_vrs::biais_site::*;
    let mut g = Rng(0xB1A5_517E);
    for _ in 0..1500 {
        let csv = rand_csv(&mut g);
        let mut i = W::new();
        i.x(csv.as_bytes());
        let h = lire_historique(&csv);
        let mut o = W::new();
        o.t(h.len());
        for j in &h {
            jour_site_out(&mut o, j);
        }
        o.x(ecrire_historique(&h).as_bytes());
        let s = *g.pick(&["2026-285", " 1999-1 ", "2026-367", "2026-0", "x-3", "-5-3", "2024-366", "2026285", "+2026-+01"]);
        i.x(s.as_bytes());
        o.ou(lire_jour(s).map(|x| x as u64));
        let d = g.range_i(-1000, 30000);
        i.t(d);
        o.x(aaaa_jjj(d).as_bytes());
        let t = Epoch::new(g.range_i(-400_000_000, 2_000_000_000), 0.0);
        i.t(t.sec);
        o.t(jour_de(t));
        c.case("gv_site_csv", &i, &o);
    }
    for _ in 0..600 {
        let mut r = ReglagesSite::default();
        if g.below(5) != 0 {
            r.min_epoques = g.range_i(0, 40) as usize;
            r.min_jours = g.range_i(0, 4) as usize;
            r.jours = g.range_i(0, 8) as usize;
            r.min_case = g.range_i(0, 5) as usize;
            r.case_az_deg = *g.pick(&[15.0, 30.0, 0.5, 45.0]);
            r.case_el_deg = *g.pick(&[5.0, 10.0, 0.0]);
        }
        let csv = if g.below(2) == 0 { rand_csv(&mut g) } else { String::new() };
        let hist = lire_historique(&csv);
        let mut i = W::new();
        site_reglages_in(&mut i, &r);
        i.x(csv.as_bytes());
        let mut b = BiaisSite::new(r, hist);
        let mut o = W::new();
        etat_site_out(&mut o, &b.etat());
        let nep = g.range_i(0, 400) as usize;
        let pas = *g.pick(&[600i64, 1800, 3600, 7200, 30]);
        let t0 = 20_000 * 86_400 - 315_964_800 + g.range_i(0, 86_399);
        let gros = g.below(4) == 0;
        i.t(nep).t(pas).t(t0).b(gros);
        for k in 0..nep {
            let t = Epoch::new(t0 + k as i64 * pas, 0.0);
            let nm = g.below(10) as usize;
            let ms: Vec<Mesure> = (0..nm)
                .map(|_| Mesure {
                    systeme: *g.pick(&['G', 'E', 'C', 'R', 'é']),
                    az_deg: g.f64_in(400.0),
                    el_deg: g.f64_in(95.0),
                    e_m: g.f64_in(0.03),
                })
                .collect();
            let echelle = if gros { 0.1 } else { 0.01 };
            let brut = [g.f64_in(echelle), g.f64_in(echelle), g.f64_in(2.0 * echelle)];
            let reste = [g.f64_in(echelle), g.f64_in(echelle), g.f64_in(2.0 * echelle)];
            i.t(nm);
            for m in &ms {
                i.t(m.systeme as u32).f(m.az_deg).f(m.el_deg).f(m.e_m);
                o.fc(b.corriger(m));
                let (a, e) = b.case(m.az_deg, m.el_deg);
                o.t(a).t(e);
            }
            for v in brut.iter().chain(&reste) {
                i.f(*v);
            }
            fermeture_out(&mut o, &b.noter(t, &ms, brut, reste));
        }
        fermeture_out(&mut o, &b.fermer());
        fermeture_out(&mut o, &b.fermer());
        etat_site_out(&mut o, &b.etat());
        o.x(ecrire_historique(b.historique()).as_bytes());
        c.case("gv_site", &i, &o);
    }
}

fn fermeture_out(o: &mut W, f: &Option<gnss_vrs::biais_site::Fermeture>) {
    match f {
        None => {
            o.none();
        }
        Some(f) => {
            jour_site_out(o, &f.jour);
            match f.reste_m {
                Some(x) => o.fc(x[0]).fc(x[1]).fc(x[2]),
                None => o.none(),
            };
            match &f.changement {
                Some(s) => o.x(s.as_bytes()),
                None => o.none(),
            };
            etat_site_out(o, &f.etat);
        }
    }
}

const ANTEX_ESSAI: &str = "     1.4            M                                       ANTEX VERSION / SYST
                                                            END OF HEADER
                                                            START OF ANTENNA
TRM59800.00     NONE                                        TYPE / SERIAL NO
     0.0                                                    DAZI
     0.0  90.0   5.0                                        ZEN1 / ZEN2 / DZEN
   G01                                                      START OF FREQUENCY
      1.20     -0.80     66.40                              NORTH / EAST / UP
   NOAZI    0.00   -0.20   -0.70   -1.30   -1.90   -2.40   -2.70   -2.80   -2.60   -2.20   -1.50   -0.70    0.20    1.10    1.90    2.50    2.80    2.70    2.20
   G01                                                      END OF FREQUENCY
   G02                                                      START OF FREQUENCY
      0.40      1.10     57.70                              NORTH / EAST / UP
   NOAZI    0.00   -0.10   -0.30   -0.60   -0.90   -1.20   -1.40   -1.50   -1.40   -1.10   -0.60    0.00    0.70    1.40    2.00    2.40    2.50    2.30    1.80
   G02                                                      END OF FREQUENCY
                                                            END OF ANTENNA
";

fn gardes_reglages(g: &mut Rng) -> gnss_vrs::temoin::ReglagesTemoin {
    let mut r = gnss_vrs::temoin::ReglagesTemoin::default();
    if g.below(2) == 0 {
        r.fenetre = g.range_i(0, 12) as usize;
        r.depassements = g.range_i(0, 4) as usize;
        r.biais_n = g.range_i(0, 25) as usize;
        r.biais_plan_m = *g.pick(&[0.03, 0.01, 0.005]);
        r.biais_haut_m = *g.pick(&[0.05, 0.02, 0.01]);
        r.retour_s = *g.pick(&[1800.0, 300.0, 60.0]);
        r.justes_retour = g.range_i(0, 25) as usize;
        r.relance_s = *g.pick(&[900.0, 120.0, 0.0]);
        r.biais_sans_filtre_n = g.range_i(0, 70) as usize;
    }
    r
}

fn reglages_temoin_in(i: &mut W, r: &gnss_vrs::temoin::ReglagesTemoin) {
    i.f(r.seuil_plan_m).f(r.seuil_haut_m).t(r.fenetre).t(r.depassements).t(r.biais_n).f(r.biais_plan_m).f(r.biais_haut_m);
    i.f(r.retour_s).t(r.justes_retour).f(r.relance_s).t(r.biais_sans_filtre_n);
}

fn evenement_temoin_out(o: &mut W, e: &Option<gnss_vrs::temoin::Evenement>) {
    use gnss_vrs::temoin::Evenement;
    match e {
        None => o.none(),
        Some(Evenement::Retrait { t, zone, raison }) => o.t(0).t(t.sec).f(t.frac).t(zone).x(raison.as_bytes()),
        Some(Evenement::Retour { t, zone }) => o.t(1).t(t.sec).f(t.frac).t(zone),
    };
}

fn gardes<O: Write>(c: &mut Corpus<O>) {
    use gnss_engine::time::Epoch;
    use gnss_vrs::temoin::{Constat, Garde};
    let mut g = Rng(0x6A2D_E5);
    for _ in 0..2000 {
        let r = gardes_reglages(&mut g);
        let mut i = W::new();
        reglages_temoin_in(&mut i, &r);
        let mut garde = Garde::new(r);
        let mut o = W::new();
        let n = g.range_i(0, 300) as usize;
        i.t(n);
        let mut t = g.range_i(0, 1_000_000_000);
        for _ in 0..n {
            t += *g.pick(&[30i64, 30, 1, 120, 0]);
            let zone = g.below(3) as usize;
            let mode = g.below(3);
            let fixe = g.below(6) != 0;
            let haut = match g.below(6) {
                0 => g.f64_in(0.3),
                1 => 0.06 + g.f64_in(0.01),
                _ => g.f64_in(0.02),
            };
            let cst = Constat { t: Epoch::new(t, 0.0), fixe, est_m: g.f64_in(0.04), nord_m: g.f64_in(0.04), haut_m: haut };
            let mes = if g.below(4) == 0 { None } else { Some([g.f64_in(0.05), g.f64_in(0.05), g.f64_in(0.1)]) };
            i.t(t).t(zone).t(mode).b(fixe).f(cst.est_m).f(cst.nord_m).f(cst.haut_m);
            match mes {
                Some(m) => i.f(m[0]).f(m[1]).f(m[2]),
                None => i.none(),
            };
            o.fc(cst.plan_m()).b(cst.fausse(&r));
            let ev = if mode == 0 { garde.noter(zone, &cst) } else { garde.noter_sans_filtre(zone, &cst, mes) };
            evenement_temoin_out(&mut o, &ev);
            o.b(garde.retiree(zone)).b(garde.prendre_relance(zone)).b(garde.prendre_relance(zone));
        }
        o.b(garde.retiree(7));
        c.case("gv_garde", &i, &o);
    }
}

fn temoins<O: Write>(c: &mut Corpus<O>) {
    use gnss_codec::station::{encode_1033, ReceiverInfo};
    use gnss_vrs::temoin::{deplacer_antenne_enu, Garde, Temoin};
    let atx = gnss_engine::products::parse_antex(ANTEX_ESSAI).expect("antex");
    let mut g = Rng(0x7E30_1);
    let base = Banc {
        duree_s: 1_800.0,
        pas_s: 30.0,
        graine: 42,
        bruit_code: 0.3,
        bruit_phase: 0.002,
        horloges_nulles: false,
        horloges_bases_s: None,
        marees: true,
        vent: true,
        antenne_bases: false,
    };
    for k in 0..10 {
        let b = Banc { graine: 42 + k, antenne_bases: k % 3 == 1, ..base };
        let sc = scene(&b);
        let mut i = W::new();
        banc_in(&mut i, &b);
        let mut o = W::new();
        o.t(sc.epochs.len()).fc(sc.rover_est).fc(sc.rover_nord);
        for (x, y) in &sc.coords {
            o.fc(*x).fc(*y);
        }
        let marqueurs: Vec<V3> = sc.core.stations.iter().map(|s| s.marker).collect();
        let plan = Plan::du_reseau(&marqueurs).expect("plan");
        let pres = sc.run.receivers[4].receiver.marker.to_ecef();
        let (pe, pn) = plan.projeter(&pres);
        let r = gardes_reglages(&mut g);
        reglages_temoin_in(&mut i, &r);
        let arp = g.below(8) != 0;
        let mat = g.below(3);
        let ajout_1033 = g.below(3);
        let sans_filtre = g.below(2) == 0;
        let deplace = g.below(2) == 0;
        i.b(arp).t(mat).t(ajout_1033).b(sans_filtre).b(deplace);
        let mut tem = Temoin::new("PRES");
        if arp {
            tem.arp = Some(pres);
        }
        let info = |ant: &str, rcv: &str| ReceiverInfo {
            station_id: 7,
            antenna: ant.into(),
            antenna_setup_id: 0,
            antenna_serial: String::new(),
            receiver: rcv.into(),
            firmware: "1.0".into(),
            receiver_serial: "X".into(),
        };
        tem.materiel = match mat {
            0 => None,
            1 => Some(info("TRM59800.00     NONE", "SEPT POLARX5")),
            _ => Some(info("TRM59800.00     SCIS", "TRIMBLE NETR9")),
        };
        let mut garde = Garde::new(r);
        let mut enc = Msm7Encoder::new();
        for (kk, ep) in sc.epochs.iter().enumerate() {
            let t = sc.run.receivers[0].truth[kk].t;
            let bases: Vec<Option<&EpochObs>> =
                sc.run.receivers[..3].iter().map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3)).collect();
            let d = servir(
                &sc.core,
                ep,
                &Demande {
                    nav: &sc.run.nav,
                    coords: &sc.coords,
                    est_m: pe,
                    nord_m: pn,
                    position: pres,
                    bases: &bases,
                    station_id: 2102,
                    hauteur_antenne_m: None,
                    methode: Methode::Lineaire,
                },
                &mut enc,
            );
            let (mut rtcm, zone) = match &d {
                Some(Decision::Sert(s)) => (s.rtcm.clone(), s.triangle),
                _ => (Vec::new(), None),
            };
            let ajoute = match ajout_1033 {
                1 => Some(info("ADVNULLANTENNA      NONE", "RTKC VRS")),
                2 => Some(info("TRM59800.00     NONE", "TRIMBLE NETR9")),
                _ => None,
            };
            if let (Some(a), false) = (ajoute, rtcm.is_empty()) {
                rtcm.extend(gnss_codec::try_encode_frame(&encode_1033(&a)).expect("1033"));
            }
            let mut obs = sc.run.receivers[4].obs.iter().find(|o| o.t.diff(t).abs() < 1e-3).cloned();
            if deplace && kk >= sc.epochs.len() / 2 {
                if let Some(e) = obs.as_mut() {
                    deplacer_antenne_enu(e, &pres, [0.02, -0.01, 0.07], &sc.run.nav);
                }
            }
            let ordre = g.below(4);
            i.t(ordre);
            if ordre != 3 {
                if ordre == 0 {
                    tem.virtuelle(t, &rtcm, zone);
                }
                if let Some(e) = &obs {
                    tem.mesure(e.clone());
                }
                if ordre != 0 {
                    tem.virtuelle(t, &rtcm, zone);
                }
            }
            o.b(tem.mesure_a(t).is_some()).t(tem.mesures_en_attente().count()).b(tem.filtre_en_place());
            let constats = tem.calculer(&sc.run.nav, &atx);
            o.t(constats.len());
            for (z, cst) in &constats {
                o.ou(z.map(|x| x as u64)).t(cst.t.sec).f(cst.t.frac).b(cst.fixe).fc(cst.est_m).fc(cst.nord_m).fc(cst.haut_m);
                let zz = z.unwrap_or(99);
                let ev = if sans_filtre {
                    garde.noter_sans_filtre(zz, cst, Some([cst.est_m, cst.nord_m, cst.haut_m]))
                } else {
                    garde.noter(zz, cst)
                };
                evenement_temoin_out(&mut o, &ev);
                if garde.prendre_relance(zz) {
                    tem.relancer();
                    o.t(1);
                }
            }
            o.b(garde.retiree(0)).b(tem.filtre_en_place());
        }
        c.case("gv_temoin", &i, &o);
    }
}

// ---- Lot 3b : humide (fonctions publiques) --------------------------------------------------
fn humide<O: Write>(c: &mut Corpus<O>) {
    use gnss_vrs::humide::{ajuster, ecart_zenithal, EcartLiaison};
    let mut g = Rng(0x40_31DE);
    for _ in 0..3000 {
        let n = g.below(14) as usize;
        let serre = g.below(6) == 0;
        let mes: Vec<(u8, f64, f64)> = (0..n)
            .map(|_| {
                let sys = *g.pick(&[0u8, 0, 0, 2, 2, 5, 1]);
                let m = if serre { 1.0 + g.f64_in(0.05) } else { 1.0 + 4.0 * g.f64_in(1.0).abs() };
                let r = 0.2 + 0.012 * m + g.f64_in(0.01);
                match g.below(30) {
                    0 => (sys, f64::NAN, m),
                    1 => (sys, r, f64::INFINITY),
                    2 => (sys, 1e308, m),
                    3 => (sys, -0.0, 0.0),
                    _ => (sys, r, m),
                }
            })
            .collect();
        let mut i = W::new();
        i.t(n);
        for (s, r, m) in &mes {
            i.t(*s).f(*r).f(*m);
        }
        let mut o = W::new();
        match ecart_zenithal(&mes) {
            Some((dz, p)) => {
                o.fc(dz).fc(p);
            }
            None => {
                o.none();
            }
        }
        c.case("gv_ecart_zenithal", &i, &o);
    }
    for _ in 0..3000 {
        let n = g.below(8) as usize;
        let nl = if n == 0 { 0 } else { g.below(12) as usize };
        let ls: Vec<EcartLiaison> = (0..nl)
            .map(|_| EcartLiaison {
                a: g.below(n as u64) as usize,
                b: g.below(n as u64) as usize,
                dz_m: g.f64_in(0.05),
                poids: match g.below(10) {
                    0 => 0.0,
                    1 => 1e12,
                    2 => 1e-12,
                    _ => g.f64_in(1e4).abs(),
                },
            })
            .collect();
        let jauge = g.below(n as u64 + 2) as usize;
        let mut i = W::new();
        i.t(n).t(jauge).t(nl);
        for l in &ls {
            i.t(l.a).t(l.b).f(l.dz_m).f(l.poids);
        }
        let mut o = W::new();
        for z in ajuster(n, &ls, jauge) {
            match z {
                Some(v) => o.fc(v),
                None => o.none(),
            };
        }
        c.case("gv_ajuster", &i, &o);
    }
}

// ---- Lot 3b : service par tuiles ----------------------------------------------------------------
fn hash64(b: &[u8]) -> u64 {
    // FNV-1a 64 bits : les octets servis, comparés par leur empreinte et leur longueur.
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    for x in b {
        h ^= u64::from(*x);
        h = h.wrapping_mul(0x0000_0100_0000_01b3);
    }
    h
}

fn pentes_out(o: &mut W, p: &gnss_vrs::tuiles::Pentes) {
    o.fc(p.iono).fc(p.nondisp).t(p.n).t(p.par_satellite.len());
    for (s, v) in &p.par_satellite {
        o.t(s.sys as u8).t(s.prn).fc(*v);
    }
    for v in p.triees() {
        o.fc(v);
    }
}

fn trames<O: Write>(c: &mut Corpus<O>) {
    use gnss_vrs::tuiles::service::encode_1008;
    use gnss_vrs::tuiles::trames_station;
    let mut g = Rng(0x7A_3E5);
    for k in 0..400 {
        let id = if k < 4 { [0u16, 1, 4095, 65535][k] } else { g.below(65536) as u16 };
        let pos = match g.below(8) {
            0 => [f64::NAN, 0.0, 1e30],
            1 => [0.0, 0.0, 0.0],
            _ => [g.f64_in(7e6), g.f64_in(7e6), g.f64_in(7e6)],
        };
        let ant: String = match g.below(5) {
            0 => String::new(),
            1 => "é".repeat(20),
            2 => "ADVNULLANTENNA  NONE".into(),
            _ => (0..g.below(40)).map(|_| (b'A' + g.below(26) as u8) as char).collect(),
        };
        let mut i = W::new();
        i.t(id).f(pos[0]).f(pos[1]).f(pos[2]).x(ant.as_bytes());
        let mut o = W::new();
        o.x(&trames_station(id, &pos)).x(&encode_1008(id, &ant));
        c.case("gv_trames_station", &i, &o);
    }
}

fn tuiles_scenes<O: Write>(c: &mut Corpus<O>) {
    use gnss_engine::bases::{ReglagesBases, SurveillanceBases, Variation};
    use gnss_vrs::temoin::{Constat, Garde, ReglagesTemoin};
    use gnss_vrs::tuiles::{Envoi, Gardes, Hauteur, Pavage, Reglages, Reseau, ServiceTuiles, Tuile};
    let mut g = Rng(0x7_1E5);
    for k in 0..16 {
        let pas = *g.pick(&[30.0, 30.0, 15.0]);
        let b = Banc {
            duree_s: pas * *g.pick(&[80.0, 110.0]),
            pas_s: pas,
            graine: g.below(1000),
            bruit_code: *g.pick(&[0.0, 0.0, 0.3]),
            bruit_phase: *g.pick(&[0.0, 0.0, 0.002]),
            horloges_nulles: g.below(2) == 0,
            horloges_bases_s: None,
            marees: g.below(2) == 0,
            vent: true,
            antenne_bases: false,
        };
        let sc = scene(&b);
        let mut i = W::new();
        banc_in(&mut i, &b);
        let rayon_km = *g.pick(&[3.0, 8.0, 15.0, 30.0]);
        let mut rg = Reglages::default();
        rg.marge_m = *g.pick(&[0.0, 500.0, 1000.0]);
        rg.periode_station_s = *g.pick(&[10.0, 30.0, 0.0, 45.0]);
        rg.methode = if g.below(4) == 0 { Methode::MoindresCarres } else { Methode::Lineaire };
        rg.hauteur = if g.below(3) == 0 { Hauteur::Fixe(g.f64_in(300.0)) } else { Hauteur::Bases };
        rg.ecart_max_m = match g.below(4) {
            0 => None,
            1 => Some(0.002),
            2 => Some(1e-5),
            _ => Some(0.02),
        };
        rg.retour_s = *g.pick(&[600.0, 60.0, 0.0]);
        rg.suivi_perso_m = *g.pick(&[5000.0, 500.0]);
        let bases_saut = if g.below(3) == 0 { Some(g.below(15) as usize) } else { None };
        let temoin_k = if g.below(3) == 0 { Some(g.below(15) as usize) } else { None };
        let epingles: Vec<(i32, i32)> = (0..g.below(3)).map(|_| (g.range_i(-2, 2) as i32, g.range_i(-2, 2) as i32)).collect();
        i.f(rayon_km).f(rg.marge_m).f(rg.periode_station_s).b(rg.methode == Methode::MoindresCarres);
        match rg.hauteur {
            Hauteur::Fixe(h) => i.f(h),
            Hauteur::Bases => i.none(),
        };
        i.of(rg.ecart_max_m).f(rg.retour_s).f(rg.suivi_perso_m).ou(bases_saut.map(|x| x as u64)).ou(temoin_k.map(|x| x as u64));
        i.t(epingles.len());
        for (q, r) in &epingles {
            i.t(q).t(r);
        }
        let m: Vec<V3> = sc.core.stations.iter().map(|s| s.marker).collect();
        let bc = [(m[0][0] + m[1][0] + m[2][0]) / 3.0, (m[0][1] + m[1][1] + m[2][1]) / 3.0, (m[0][2] + m[1][2] + m[2][2]) / 3.0];
        let geo_c = Geodetic::from_ecef(&bc);
        let pav = Pavage::nouveau(geo_c, rayon_km * 1e3).expect("pavage");
        let mut svc = ServiceTuiles::nouveau(pav, rg, &sc.core).expect("service");
        for (q, r) in &epingles {
            svc.epingler(Tuile::new(*q, *r));
        }
        let mut surv = SurveillanceBases::new(3, ReglagesBases { liaisons_min: 2, ..ReglagesBases::default() });
        let mut garde = Garde::new(ReglagesTemoin::default());
        let mut suivi_etat = gnss_vrs::etat_service::Suivi::nouveau();
        let mut sessions_etat = gnss_vrs::etat_service::Sessions::default();
        let noms_etat: Vec<String> = sc.core.stations.iter().map(|s| s.name.clone()).collect();
        // Rovers : identifiant, position (est, nord) autour du barycentre, pas par époque.
        let n_rov = 1 + g.below(6) as usize;
        let mut rov: Vec<(u64, f64, f64, f64, f64)> = (0..n_rov)
            .map(|_| (g.below(1000), g.f64_in(18e3), g.f64_in(18e3), g.f64_in(800.0), g.f64_in(800.0)))
            .collect();
        let mut o = W::new();
        let n = sc.epochs.len();
        o.t(n).fc(sc.rover_est).fc(sc.rover_nord);
        for (x, y) in &sc.coords {
            o.fc(*x).fc(*y);
        }
        for (kk, ep) in sc.epochs.iter().enumerate() {
            let t = sc.run.receivers[0].truth[kk].t;
            let bases: Vec<Option<&EpochObs>> =
                sc.run.receivers[..3].iter().map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3)).collect();
            // Positions de l'époque (dans le corpus : ECEF exacts).
            let mut evts = Vec::new();
            for r in rov.iter_mut() {
                match g.below(25) {
                    0 => evts.push((r.0, None)),
                    1 => {
                        r.1 = g.f64_in(18e3);
                        r.2 = g.f64_in(18e3);
                    }
                    _ => {
                        r.1 += r.3;
                        r.2 += r.4;
                    }
                }
                let d = geo_c.from_enu(&[r.1, r.2, 0.0]);
                let mut p = [bc[0] + d[0], bc[1] + d[1], bc[2] + d[2]];
                if g.below(40) == 0 {
                    p[1] = f64::NAN;
                }
                evts.push((r.0, Some(p)));
            }
            i.t(evts.len());
            for (id, p) in &evts {
                i.t(id);
                match p {
                    Some(p) => i.f(p[0]).f(p[1]).f(p[2]),
                    None => i.none(),
                };
            }
            for (id, p) in &evts {
                match p {
                    Some(p) => match svc.position(*id, *p) {
                        Some((a, b2)) => o.t(a.q).t(a.r).t(b2.q).t(b2.r),
                        None => o.none(),
                    },
                    None => {
                        svc.retirer(*id);
                        o.t("r")
                    }
                };
            }
            // Gardes : sauts de base imposés, constats faux du témoin sur la zone 0.
            let mut ev_b = 0usize;
            if let Some(k0) = bases_saut {
                let h = if kk == k0 { 0.25 } else { 0.0 };
                let v = [
                    Variation { lien: 0, a: 0, b: 1, d_m: Some([0.0, 0.0, h]) },
                    Variation { lien: 1, a: 0, b: 2, d_m: Some([0.0, 0.0, h]) },
                ];
                let evs = surv.avancer(t, &v, &m);
                ev_b = evs.len();
                // Lot B : l'état du moteur note les événements des bases.
                for e in &evs {
                    suivi_etat.noter_base(e, &noms_etat, kk % 2 == 0);
                }
            }
            if temoin_k.is_some_and(|k0| kk >= k0) {
                let cst = Constat { t, fixe: true, est_m: 0.5, nord_m: 0.0, haut_m: 0.0 };
                let _ = garde.noter(0, &cst);
            }
            o.t(ev_b).b(surv.ecartee(0)).b(garde.retiree(0));
            let gardes = Gardes { bases: Some(&surv), temoin: Some(&garde) };
            let res = Reseau { core: &sc.core, epoch: ep, nav: &sc.run.nav, bases: &bases, t };
            let envois = svc.epoque(&res, &gardes);
            // Lot B : état du moteur (contrat 22) du service par tuiles à cette époque.
            let mut et = gnss_vrs::etat_service::etat_tuiles(&mut suivi_etat, &mut sessions_etat, &svc, &res, &envois, Some(&surv));
            etat::etat_out_sessions(&mut o, &mut et);
            o.t(envois.len());
            for (id, e) in &envois {
                o.t(id);
                match e {
                    Envoi::Tuile { tuile, station_id, entete, octets } => {
                        o.t(0).t(tuile.q).t(tuile.r).t(station_id);
                        o.ou(entete.as_ref().map(|x| hash64(x))).t(octets.len()).t(hash64(octets));
                    }
                    Envoi::Personnelle { entete, octets, ecart_m } => {
                        o.t(1).ou(entete.as_ref().map(|x| hash64(x))).t(octets.len()).t(hash64(octets)).fc(*ecart_m);
                    }
                    Envoi::Repli { base, refus } => {
                        o.t(2).ou(base.map(|x| x as u64)).t(refus.regle());
                    }
                };
            }
            o.t(svc.syntheses).t(svc.personnelles);
            for f in svc.tuiles() {
                o.t(f.tuile.q).t(f.tuile.r).t(f.station_id).t(f.abonnes()).fc(f.centre[0]).fc(f.centre[1]).fc(f.centre[2]);
                o.t(f.refus.map(|r| r.regle()).unwrap_or("-")).t(f.servies).b(f.derniere.is_some());
                o.t(f.entete().len()).t(hash64(&f.entete()));
                match &f.octets {
                    Some(x) => o.x(x),
                    None => o.none(),
                };
                for (r, n) in &f.refusees {
                    o.t(r.regle()).t(n);
                }
                o.t(";");
            }
            for (id, _) in &rov.iter().map(|r| (r.0, ())).collect::<Vec<_>>() {
                match svc.abonne(*id) {
                    Some(a) => {
                        o.ou(a.triangle.map(|x| x as u64)).b(a.personnelle.is_some());
                        if let Some(p) = &a.personnelle {
                            o.fc(p.position[0]).b(p.derniere.is_some());
                        }
                    }
                    None => {
                        o.none();
                    }
                }
            }
            let d = geo_c.from_enu(&[g.f64_in(30e3), g.f64_in(30e3), 0.0]);
            let q = [bc[0] + d[0], bc[1] + d[1], bc[2] + d[2]];
            i.f(q[0]).f(q[1]).f(q[2]);
            match svc.pentes_au(&res, &q) {
                Some(p) => pentes_out(&mut o, &p),
                None => {
                    o.none();
                }
            }
            pentes_out(&mut o, &gnss_vrs::tuiles::pentes(&sc.core, ep, &sc.coords, kk % 2));
        }
        eprintln!("gv_tuiles {k} : {n} époques, {} synthèses dont {} personnelles", svc.syntheses, svc.personnelles);
        c.case("gv_tuiles", &i, &o);
    }
}

// ---- Lot 3b : service au contrat du caster ------------------------------------------------------
fn lecture_out(o: &mut W, l: &gnss_vrs::service::Lecture) {
    use gnss_vrs::service::Lecture;
    match l {
        Lecture::Table { ntrip1 } => o.t(0).b(*ntrip1),
        Lecture::Chemin { ntrip1 } => o.t(2).b(*ntrip1),
        Lecture::Point(p) => o.t(1).f(p.lat_deg).f(p.lon_deg).f(p.alt_m).b(p.ntrip1).b(p.depuis_gga),
    };
}

fn service<O: Write>(c: &mut Corpus<O>) {
    use gnss_codec::nmea::{build_gga_full, GgaFields};
    use gnss_vrs::service::{identifiant_tuile, lire, repondre, reseau_triangle, tuile, Position};
    let mut g = Rng(0x5E_7F1CE);
    let gga = |g: &mut Rng, lat: f64, lon: f64| {
        build_gga_full(&GgaFields {
            lat,
            lon,
            alt_m: 150.0 + g.f64_in(50.0),
            utc_hms: (12, 0, 0.0),
            quality: 1,
            nsats: 12,
            hdop: 0.7,
            diff_age_s: None,
        })
    };
    let uris = [
        "/", "", "/43.58/1.42/150", "/43.58/1.42", "/43.58/1.42/", "/x/y/z", "/91/0/0", "/-90/-180/1", "/43.5/1.5/nan",
        "/43.5/1.5/inf", "/43.5/1.5/1e3?c=12", "//43.5/1.5", "/43.5", "?c=1", "/1e1/2e1/3e1", "/+43.5/-1.5/-0",
        "/43.5/180.0001/0", "/NaN/1/1", "/43.5/1.5/100/extra",
    ];
    for _ in 0..3000 {
        let mut r = String::new();
        let verbe = *g.pick(&["GET", "GET", "GET", "get", "POST", "", " GET"]);
        r.push_str(verbe);
        r.push(' ');
        r.push_str(g.pick(&uris));
        r.push_str(g.pick(&[" HTTP/1.1", " HTTP/1.0", "", "\u{3000}HTTP/1.1"]));
        let fin = *g.pick(&["\r\n", "\n"]);
        r.push_str(fin);
        for _ in 0..g.below(3) {
            r.push_str(g.pick(&["Ntrip-Version: Ntrip/2.0", "NTRIP-VERSION:x", "User-Agent: NTRIP essai", " ntrip-version: 2", "Host: x"]));
            r.push_str(fin);
        }
        if g.below(4) != 0 {
            r.push_str(fin);
        }
        if g.below(2) == 0 {
            let lat = 43.58 + g.f64_in(0.3);
            let lon = 1.42 + g.f64_in(0.3);
            r.push_str(&gga(&mut g, lat, lon));
            r.push_str(fin);
        }
        if g.below(10) == 0 {
            r.push_str("$GPGGA,abc*00\r\n");
        }
        let mut i = W::new();
        i.x(r.as_bytes());
        let mut o = W::new();
        lecture_out(&mut o, &lire(&r));
        c.case("gv_lire", &i, &o);
    }
    let ex = reseau_triangle().expect("triangle");
    for k in 0..600 {
        let mut enc = Msm7Encoder::new();
        let mut i = W::new();
        let mut o = W::new();
        let vide = k % 17 == 0;
        i.b(vide).t(2);
        for _ in 0..2 {
            let (ea, eo) = (*g.pick(&[0.02, 0.1, 0.4]), *g.pick(&[0.02, 0.1, 0.4]));
            let p = Position {
                lat_deg: ex.lat_deg + g.f64_in(ea),
                lon_deg: ex.lon_deg + g.f64_in(eo),
                alt_m: *g.pick(&[150.0, 0.0, -50.0, 3000.0]),
                ntrip1: g.below(2) == 0,
                depuis_gga: g.below(2) == 0,
            };
            i.f(p.lat_deg).f(p.lon_deg).f(p.alt_m).b(p.ntrip1).b(p.depuis_gga);
            let rep = repondre(if vide { None } else { Some(&ex.memoire) }, &p, &mut enc);
            let (tl, tn) = tuile(p.lat_deg, p.lon_deg);
            o.f(tl).f(tn).t(identifiant_tuile(p.lat_deg, p.lon_deg));
            o.t(rep.statut).t(rep.regle).x(rep.raison.as_bytes()).t(rep.station_id).x(&rep.octets());
        }
        c.case("gv_service", &i, &o);
    }
}

/// Formats `Debug` de la commande `preuve` (lot 3b) : `{:?}` d'un f64, et des événements de la
/// surveillance des bases que la commande écrit sur la sortie d'erreur (`{e:?}`).
fn preuve_formats<O: Write>(c: &mut Corpus<O>) {
    use gnss_engine::bases::EvenementBase as E;
    use gnss_engine::time::Epoch;
    let mut g = Rng(0x9E_0E5E);
    let speciaux = [
        0.0, -0.0, 1.0, -1.0, 0.1, 1e-4, 9.999999999999999e-5, 1e-5, 1e16, 9999999999999998.0, 1.5e16, 123456789.0,
        f64::MAX, f64::MIN_POSITIVE, 5e-324, f64::INFINITY, f64::NEG_INFINITY, f64::NAN, -f64::NAN, 0.30000000000000004,
        1e21, 1e22, 1e-7, 0.002288737254741091, 0.31513210574944645, 100.0, 1e15, 2.5e-4,
    ];
    let valeur = |g: &mut Rng, k: usize| -> f64 {
        if k < speciaux.len() {
            return speciaux[k];
        }
        match g.below(4) {
            0 => f64::from_bits(g.next()),
            1 => {
                let e = g.below(40) as i32 - 20;
                g.f64_in(1.0) * 10f64.powi(e)
            }
            2 => (g.below(1 << 20) as f64) * 10f64.powi(g.below(24) as i32),
            _ => g.f64_in(1.0),
        }
    };
    for k in 0..4000 {
        let v = valeur(&mut g, k);
        let mut i = W::new();
        i.f(v);
        let mut o = W::new();
        o.x(format!("{v:?}").as_bytes());
        c.case("gv_dbg_f64", &i, &o);
    }
    for k in 0..1500 {
        let t = Epoch { sec: g.next() as i64 >> g.below(40), frac: valeur(&mut g, k % 7 + 30) };
        let base = g.below(20) as usize;
        let mut v3 = || [valeur(&mut g, 100), valeur(&mut g, 100), valeur(&mut g, 100)];
        let saut = v3();
        let repere = v3();
        let kind = g.below(5);
        let e = match kind {
            0 => E::Ecartee { t, base, saut_m: saut },
            1 => E::Revenue { t, base },
            2 => E::NouvellePosition { t, base, saut_m: saut, repere },
            3 => E::Reintegree { t, base },
            _ => E::SuiviPerdu { t, base },
        };
        let mut i = W::new();
        i.t(kind).t(t.sec).f(t.frac).t(base);
        for v in saut.iter().chain(repere.iter()) {
            i.f(*v);
        }
        let mut o = W::new();
        o.x(format!("{e:?}").as_bytes());
        c.case("gv_dbg_evenement", &i, &o);
    }
}

fn main() {
    let stdout = std::io::stdout();
    let mut c = Corpus::new(BufWriter::with_capacity(1 << 20, stdout.lock()));
    let seuls = std::env::var("GV_ORACLE_SEULS").unwrap_or_default();
    let veut = |nom: &str| seuls.is_empty() || seuls.split(',').any(|s| s == nom);
    if veut("geometrie") {
        geometrie(&mut c);
    }
    if veut("pavage") {
        pavage(&mut c);
    }
    if veut("biais_site") {
        biais_site(&mut c);
    }
    if veut("temoin") {
        gardes(&mut c);
        temoins(&mut c);
    }
    if veut("service") {
        service(&mut c);
    }
    if veut("tuiles") {
        trames(&mut c);
        tuiles_scenes(&mut c);
    }
    if veut("etat") {
        etat::etat(&mut c);
    }
    if veut("humide") {
        humide(&mut c);
    }
    if veut("preuve") {
        preuve_formats(&mut c);
    }
    if veut("scenes") {
        scenes(&mut c);
    }
    eprintln!("oracle-vrs : {} cas écrits", c.count);
}
