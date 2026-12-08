//! Observations virtuelles contre la vérité, puis fixation d'un rover à 20–40 km des bases.

use std::collections::HashMap;

use gnss_codec::station::decode_1005;
use gnss_codec::Framer;
use gnss_engine::baseline::{Baseline, BaselineConfig};
use gnss_engine::models::{norm, sub, Geodetic, V3};
use gnss_engine::netrtk::{ClosureFailure, NetConfig, NetCore, NetEpoch, NetStation, Stage};
use gnss_engine::obs::{msm_from_rtcm, EpochAssembler, EpochObs, Msm7Encoder};
use gnss_engine::sat::{Sat, Signal, Sys};
use gnss_engine::sim::{EpochTruth, Motion, SimConfig};
use gnss_engine::simatmo::IonoRays;
use gnss_engine::simnet::{self, NetReceiver, NetworkConfig, NetworkRun};
use gnss_engine::time::Epoch;

use crate::geometrie::{coordonnees, Plan};
use crate::{servir, synthetiser, Decision, Demande, Methode, Motif, Synthese};

const STATION: u16 = 2101;

/// Côté du triangle (km) dont le centre est à 30 km de chaque sommet.
fn cote_km() -> f64 {
    30.0 * 3f64.sqrt()
}

struct Scene {
    run: NetworkRun,
    core: NetCore,
    epochs: Vec<NetEpoch>,
    coords: Vec<(f64, f64)>,
    rover_est: f64,
    rover_nord: f64,
    rover_ecef: V3,
    /// Base du réseau la plus proche du rover.
    proche: usize,
    dist_proche_m: f64,
    dist_pres_m: f64,
    /// Secondes depuis le début où les trois liaisons ont leur voie étroite.
    pret_s: f64,
}

struct Banc {
    duree_s: f64,
    pas_s: f64,
    graine: u64,
    bruit_code: f64,
    bruit_phase: f64,
    /// Horloges récepteur à zéro : la double différence brute n'a plus le décalage de temps.
    horloges_nulles: bool,
    /// Horloge imposée à chacune des trois bases (s), pour l'essai de l'horloge virtuelle.
    horloges_bases_s: Option<[f64; 3]>,
    marees: bool,
    vent: bool,
    /// Les trois bases ont une antenne dont le centre de phase est décalé (voir
    /// [`antenne_decalee`]) : leurs mesures en portent l'effet, et le cœur la connaît.
    antenne_bases: bool,
}

/// Antenne d'essai : centres de phase 10 cm (L1) et 12 cm (L2, L5) au-dessus du point de
/// référence, sans variation avec l'angle. L'ordre de grandeur d'une vraie antenne géodésique
/// (90 et 119 mm pour l'ASH701945E_M d'AGDE).
fn antenne_decalee() -> gnss_engine::models::AntennaModel {
    let mut a = gnss_engine::models::AntennaModel {
        name: "ESSAI DECALEE".into(),
        zen: (0.0, 90.0, 5.0),
        ..Default::default()
    };
    a.pco.insert(('G', 1), [0.0, 0.0, 0.10]);
    a.pco.insert(('G', 2), [0.0, 0.0, 0.12]);
    a.pco.insert(('G', 5), [0.0, 0.0, 0.12]);
    a
}

/// Ajoute aux mesures d'une base l'effet de son antenne, comme le ferait une vraie antenne :
/// la correction que le cœur retire (`receiver_correction`), en mètres sur le code et en cycles
/// sur la phase.
fn porter_antenne(
    obs: &mut [EpochObs],
    marqueur: &V3,
    nav: &gnss_engine::eph::NavStore,
    a: &gnss_engine::models::AntennaModel,
) {
    let geo = Geodetic::from_ecef(marqueur);
    for e in obs.iter_mut() {
        for so in &mut e.sats {
            let Some(eph) = nav.select(so.sat, e.t) else {
                continue;
            };
            let pos = eph.state(e.t.add_secs(-0.075)).pos;
            let (az, el) = gnss_engine::models::azimuth_elevation(&geo, marqueur, &pos);
            for sig in &mut so.signals {
                let Some(f) = gnss_engine::sat::frequency(so.sat.sys, sig.sig.band, so.glo_channel)
                else {
                    continue;
                };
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

fn scene(b: &Banc) -> Scene {
    let centre = Geodetic {
        lat: 43.6_f64.to_radians(),
        lon: 1.4_f64.to_radians(),
        h: 150.0,
    };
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
    for (k, (e, n)) in simnet::triangle(cote_km()).iter().enumerate() {
        cfg.receivers.push(NetReceiver::base(
            &format!("B{:03}", k + 1),
            atmo.geodetic_at(*e, *n, 150.0),
        ));
    }
    // Rover à l'intérieur, à 26–32 km des bases. Une base réelle à 1 km, hors du calcul.
    let (re, rn) = (3.0, -2.0);
    cfg.receivers.push(NetReceiver::rover(
        "ROV1",
        atmo.geodetic_at(re, rn, 150.0),
        Motion::Static,
    ));
    cfg.receivers.push(NetReceiver::base(
        "PRES",
        atmo.geodetic_at(re + 1.0, rn, 150.0),
    ));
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
    let n = run
        .receivers
        .iter()
        .map(|r| r.truth.len())
        .min()
        .unwrap_or(0);
    let mut epochs = Vec::with_capacity(n);
    for k in 0..n {
        let t = run.receivers[0].truth[k].t;
        let obs: Vec<_> = run.receivers[..3]
            .iter()
            .map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3))
            .collect();
        epochs.push(core.process(t, &obs, &run.nav));
    }
    let marqueurs: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let plan = Plan::du_reseau(&marqueurs).expect("plan");
    let coords = coordonnees(&plan, &marqueurs);
    let rover_ecef = run.receivers[3].receiver.marker.to_ecef();
    let (rover_est, rover_nord) = plan.projeter(&rover_ecef);
    let mut proche = 0;
    let mut dist_proche_m = f64::MAX;
    for (i, s) in core.stations.iter().enumerate() {
        let d = norm(&sub(&s.marker, &rover_ecef));
        if d < dist_proche_m {
            dist_proche_m = d;
            proche = i;
        }
    }
    let dist_pres_m = norm(&sub(
        &run.receivers[4].receiver.marker.to_ecef(),
        &rover_ecef,
    ));
    let pret_s = core
        .links
        .iter()
        .filter_map(|l| l.stats.first_nl_s)
        .fold(0.0_f64, f64::max);
    assert!(
        core.links.iter().all(|l| l.stats.first_nl_s.is_some()),
        "une liaison n'a pas fixé"
    );
    Scene {
        run,
        core,
        epochs,
        coords,
        rover_est,
        rover_nord,
        rover_ecef,
        proche,
        dist_proche_m,
        dist_pres_m,
        pret_s,
    }
}

fn obs_a(rec: &simnet::ReceiverRun, t: Epoch) -> Option<&EpochObs> {
    rec.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3)
}

fn synthese_de(
    scene: &Scene,
    k: usize,
    hauteur: Option<f64>,
    enc: &mut Msm7Encoder,
) -> Option<Synthese> {
    let t = scene.run.receivers[0].truth[k].t;
    let bases: Vec<Option<&EpochObs>> = scene.run.receivers[..3]
        .iter()
        .map(|r| obs_a(r, t))
        .collect();
    synthetiser(
        &scene.core,
        &scene.epochs[k],
        &Demande {
            nav: &scene.run.nav,
            coords: &scene.coords,
            est_m: scene.rover_est,
            nord_m: scene.rover_nord,
            position: scene.rover_ecef,
            bases: &bases,
            station_id: STATION,
            hauteur_antenne_m: hauteur,
            methode: Methode::Lineaire,
        },
        enc,
    )
}

/// Sans bruit, la double différence entre la VRS et le rover qui est à son point est nulle
/// au bruit de modèle près, sur chaque bande : le décalage de phase tombe sur un entier.
#[test]
fn vrs_egale_le_rover_en_double_difference() {
    // Horloges, marées et vent coupés : la double différence brute doit tomber sur un entier.
    // Le banc de fixation, lui, les laisse tels que le simulateur les produit.
    let scene = scene(&Banc {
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
    });
    println!(
        "bases à {:.1} km, base à 1 km à {:.2} km, voie étroite à {:.0} s",
        scene.dist_proche_m / 1e3,
        scene.dist_pres_m / 1e3,
        scene.pret_s
    );
    assert!(scene.dist_proche_m > 20_000.0 && scene.dist_proche_m < 40_000.0);
    assert!((scene.dist_pres_m - 1_000.0).abs() < 50.0);
    let mut enc = Msm7Encoder::new();
    let mut vu = None;
    for k in 0..scene.epochs.len() {
        let Some(s) = synthese_de(&scene, k, None, &mut enc) else {
            continue;
        };
        if s.interieur
            && s.n_sat >= 6
            && scene.run.receivers[0].truth[k]
                .t
                .diff(scene.run.receivers[0].truth[0].t)
                >= scene.pret_s
        {
            vu = Some((k, s));
        }
    }
    let (k, s) = vu.expect("aucune époque virtuelle");
    let t = scene.run.receivers[0].truth[k].t;
    let rover = obs_a(&scene.run.receivers[3], t).expect("rover");
    let verite = &scene.run.receivers[3].truth[k];
    let (n, code_m, phase_cycle) = doubles_differences(&s.epoch, rover, verite);
    println!(
        "double différence : {n} paires, code max {code_m:.4} m, phase hors entier max {phase_cycle:.4} cycle"
    );
    assert!(n >= 8, "{n}");
    assert!(code_m < 0.02, "{code_m}");
    assert!(phase_cycle < 0.02, "{phase_cycle}");
    let (pos, relu) = relire(&s.rtcm, t);
    let pos = pos.expect("1005");
    assert_eq!(pos.msg_type, 1005);
    assert!(pos.non_physical);
    assert!(pos.single_oscillator);
    assert!((pos.x - scene.rover_ecef[0]).abs() < 2e-4);
    assert!((pos.y - scene.rover_ecef[1]).abs() < 2e-4);
    assert!((pos.z - scene.rover_ecef[2]).abs() < 2e-4);
    let relu = relu.expect("msm");
    let (nc, ecart_code, ecart_phase) = aller_retour(&s.epoch, &relu);
    println!(
        "RTCM : {nc} signaux, code max {ecart_code:.4} m, phase hors entier max {ecart_phase:.4} cycle"
    );
    assert!(nc >= 12, "{nc}");
    assert!(ecart_code < 0.05, "{ecart_code}");
    assert!(ecart_phase < 0.02, "{ecart_phase}");
    let mut enc_h = Msm7Encoder::new();
    let avec = synthese_de(&scene, k, Some(1.8), &mut enc_h).expect("1006");
    let (pos6, _) = relire(&avec.rtcm, t);
    let pos6 = pos6.expect("1006");
    assert_eq!(pos6.msg_type, 1006);
    assert!((pos6.antenna_height.unwrap_or(-1.0) - 1.8).abs() < 2e-4);
}

/// Les bases ont une vraie antenne (centre de phase 10 à 12 cm au-dessus du point de
/// référence) ; le rover, lui, n'en a pas. La station virtuelle doit être un point sans antenne
/// (`ADVNULLANTENNA`, ce qu'annonce le mode tuiles) : la double différence avec le rover tombe
/// sur un entier. Avant la correction du 20/11, elle gardait l'antenne de sa base d'ancrage :
/// 3 à 7 cm trop bas sur les données réelles du RGP (`docs/vbs/vbs-rtkc.md`).
#[test]
fn la_vrs_est_un_point_sans_antenne() {
    let scene = scene(&Banc {
        duree_s: 1_200.0,
        pas_s: 30.0,
        graine: 42,
        bruit_code: 0.0,
        bruit_phase: 0.0,
        horloges_nulles: true,
        horloges_bases_s: None,
        marees: false,
        vent: true,
        antenne_bases: true,
    });
    let mut enc = Msm7Encoder::new();
    let mut vu = None;
    for k in 0..scene.epochs.len() {
        let Some(s) = synthese_de(&scene, k, None, &mut enc) else {
            continue;
        };
        let t = scene.run.receivers[0].truth[k].t;
        if s.interieur && s.n_sat >= 6 && t.diff(scene.run.receivers[0].truth[0].t) >= scene.pret_s
        {
            vu = Some((k, s));
        }
    }
    let (k, s) = vu.expect("aucune époque virtuelle");
    let t = scene.run.receivers[0].truth[k].t;
    let rover = obs_a(&scene.run.receivers[3], t).expect("rover");
    let (n, code_m, phase_cycle) =
        doubles_differences(&s.epoch, rover, &scene.run.receivers[3].truth[k]);
    println!(
        "bases avec antenne : {n} paires, code max {code_m:.4} m, phase hors entier max {phase_cycle:.4} cycle"
    );
    assert!(n >= 8, "{n}");
    // Avec l'antenne de l'ancrage, l'écart vaut 10 à 12 cm × (sin e₁ − sin e₂) : plusieurs
    // centimètres, soit un quart de cycle et plus.
    assert!(code_m < 0.02, "{code_m}");
    assert!(phase_cycle < 0.02, "{phase_cycle}");
}

/// Deux bases laissent dériver leur horloge (comme un mosaic ou un F9P), la troisième la tient
/// ailleurs : la station virtuelle doit garder l'horloge de sa base d'ancrage, celle de l'instant
/// où ses mesures ont été prises. Avant la correction elle recevait en plus l'écart d'horloge
/// des deux autres sommets, pondéré : des dizaines de kilomètres sur la pseudodistance, donc un
/// instant d'émission faux de dizaines de microsecondes pour le mobile.
#[test]
fn la_vrs_garde_l_horloge_de_sa_base_d_ancrage() {
    let scene = scene(&Banc {
        duree_s: 1_200.0,
        pas_s: 30.0,
        graine: 42,
        bruit_code: 0.0,
        bruit_phase: 0.0,
        horloges_nulles: false,
        horloges_bases_s: Some([300e-6, -450e-6, 400e-6]),
        marees: false,
        vent: true,
        antenne_bases: false,
    });
    let mut enc = Msm7Encoder::new();
    let mut vu = None;
    for k in 0..scene.epochs.len() {
        let Some(s) = synthese_de(&scene, k, None, &mut enc) else {
            continue;
        };
        let t = scene.run.receivers[0].truth[k].t;
        if s.interieur && s.n_sat >= 6 && t.diff(scene.run.receivers[0].truth[0].t) >= scene.pret_s
        {
            vu = Some((k, s));
        }
    }
    let (k, s) = vu.expect("aucune époque virtuelle");
    let t = scene.run.receivers[0].truth[k].t;
    let maitre = obs_a(&scene.run.receivers[s.ancrage], t).expect("base d'ancrage");
    let maitre_ecef = scene.core.stations[s.ancrage].marker;
    // Code sans ionosphère, virtuelle moins ancrage, moins l'écart de distance : il ne doit
    // rester que la troposphère entre les deux points, pas une horloge.
    let mut ecarts = Vec::new();
    for sv in &s.epoch.sats {
        let Some(sm) = maitre.sat(sv.sat) else {
            continue;
        };
        let mut codes: Vec<(f64, f64)> = Vec::new();
        for sig in &sv.signals {
            let (Some(cv), Some(cm), Some(f)) = (
                sig.code,
                sm.signal(sig.sig).and_then(|x| x.code),
                gnss_engine::sat::frequency(sv.sat.sys, sig.sig.band, None),
            ) else {
                continue;
            };
            if codes.iter().all(|(g, _)| (*g - f).abs() > 1.0) {
                codes.push((f, cv - cm));
            }
        }
        if codes.len() < 2 {
            continue;
        }
        let (f1, d1) = codes[0];
        let (f2, d2) = codes[1];
        let sans_iono = (f1 * f1 * d1 - f2 * f2 * d2) / (f1 * f1 - f2 * f2);
        let (Some((rho_m, _)), Some((rho_v, _))) = (
            crate::synthese::visee(&scene.run.nav, sv.sat, t, &maitre_ecef, 2.2e7),
            crate::synthese::visee(&scene.run.nav, sv.sat, t, &scene.rover_ecef, 2.2e7),
        ) else {
            continue;
        };
        ecarts.push((sv.sat.sys, sans_iono - (rho_v - rho_m)));
    }
    assert!(ecarts.len() >= 6, "{}", ecarts.len());
    // Par constellation : entre deux constellations il reste un décalage constant (l'origine
    // des entiers), que le mobile range dans son horloge par constellation.
    let mut meilleure = f64::MAX;
    for sys in [Sys::Gps, Sys::Galileo] {
        let mut v: Vec<f64> = ecarts
            .iter()
            .filter(|(s, _)| *s == sys)
            .map(|(_, e)| *e)
            .collect();
        if v.len() < 3 {
            continue;
        }
        v.sort_by(|a, b| a.total_cmp(b));
        let mediane = v[v.len() / 2];
        let etendue = v[v.len() - 1] - v[0];
        println!(
            "{sys:?} : horloge de la virtuelle moins celle de l'ancrage {mediane:.3} m, étendue {etendue:.3} m ({} satellites)",
            v.len()
        );
        // Entre satellites d'une constellation, il ne reste que la troposphère.
        assert!(etendue < 1.0, "{sys:?} {etendue}");
        meilleure = meilleure.min(mediane.abs());
    }
    // Un tiers de 750 µs d'écart d'horloge ferait 75 km.
    assert!(meilleure < 1.0, "{meilleure}");
}

fn doubles_differences(vrs: &EpochObs, rover: &EpochObs, verite: &EpochTruth) -> (u64, f64, f64) {
    let mut systemes: Vec<Sys> = vrs.sats.iter().map(|s| s.sat.sys).collect();
    systemes.sort();
    systemes.dedup();
    let mut n = 0_u64;
    let mut code_m = 0.0_f64;
    let mut phase_m = 0.0_f64;
    for sys in systemes {
        let mut groupe: Vec<(Sat, f64)> = Vec::new();
        for s in vrs.sats.iter().filter(|s| s.sat.sys == sys) {
            let Some(el) = verite.sats.iter().find(|t| t.sat == s.sat).map(|t| t.el) else {
                continue;
            };
            if el.to_degrees() < 15.0 || rover.sat(s.sat).is_none() {
                continue;
            }
            groupe.push((s.sat, el));
        }
        let Some(reference) = groupe
            .iter()
            .max_by(|a, b| a.1.total_cmp(&b.1))
            .map(|r| r.0)
        else {
            continue;
        };
        for (sat, _) in groupe.iter().filter(|(s, _)| *s != reference) {
            let Some(sv) = vrs.sat(*sat) else { continue };
            let Some(sr) = rover.sat(*sat) else { continue };
            let Some(rv) = vrs.sat(reference) else {
                continue;
            };
            let Some(rr) = rover.sat(reference) else {
                continue;
            };
            for sig in &sv.signals {
                let Some(a) = paire(sig.sig, sv, sr) else {
                    continue;
                };
                let Some(b) = paire(sig.sig, rv, rr) else {
                    continue;
                };
                let dc = (a.0 - b.0).abs();
                let dp = a.1 - b.1;
                code_m = code_m.max(dc);
                phase_m = phase_m.max((dp - dp.round()).abs());
                n += 1;
            }
        }
    }
    (n, code_m, phase_m)
}

/// Code et phase, station virtuelle moins rover, pour un signal.
fn paire(
    sig: Signal,
    vrs: &gnss_engine::obs::SatObs,
    rover: &gnss_engine::obs::SatObs,
) -> Option<(f64, f64)> {
    let a = vrs.signal(sig)?;
    let b = rover.signal(sig)?;
    Some((a.code? - b.code?, a.phase? - b.phase?))
}

fn aller_retour(orig: &EpochObs, relu: &EpochObs) -> (u64, f64, f64) {
    let mut n = 0_u64;
    let mut code_m = 0.0_f64;
    let mut phase_m = 0.0_f64;
    for s in &orig.sats {
        let Some(r) = relu.sat(s.sat) else { continue };
        for sig in &s.signals {
            let Some(g) = r.signal(sig.sig) else { continue };
            if let (Some(a), Some(b)) = (sig.code, g.code) {
                code_m = code_m.max((a - b).abs());
                n += 1;
            }
            if let (Some(a), Some(b)) = (sig.phase, g.phase) {
                let d = a - b;
                phase_m = phase_m.max((d - d.round()).abs());
            }
        }
    }
    (n, code_m, phase_m)
}

fn relire(
    rtcm: &[u8],
    t: Epoch,
) -> (
    Option<gnss_codec::station::StationPosition>,
    Option<EpochObs>,
) {
    let mut fr = Framer::new();
    fr.push(rtcm);
    let mut asm = EpochAssembler::new();
    let mut pos = None;
    let mut epoch = None;
    while let Some(frame) = fr.next_frame() {
        if frame.msg_type() == 1005 || frame.msg_type() == 1006 {
            pos = decode_1005(frame.payload());
            continue;
        }
        let Ok(mf) = rtcm_rs::MessageFrame::new(&frame.raw) else {
            continue;
        };
        let Some(bloc) = msm_from_rtcm(&mf.get_message(), t, &HashMap::new()) else {
            continue;
        };
        if let Some(e) = asm.push(bloc) {
            epoch = Some(e);
        }
        while let Some(e) = asm.pop() {
            epoch = Some(e);
        }
    }
    if epoch.is_none() {
        epoch = asm.flush();
    }
    (pos, epoch)
}

struct Ligne {
    n: u64,
    fixes: u64,
    fausses: u64,
    premiere_s: Option<f64>,
    pire_h: f64,
    pire_u: f64,
}

impl Ligne {
    fn new() -> Self {
        Ligne {
            n: 0,
            fixes: 0,
            fausses: 0,
            premiere_s: None,
            pire_h: 0.0,
            pire_u: 0.0,
        }
    }
}

/// Rover à ~26 km de la base la plus proche. La VRS placée sur lui doit fixer comme la base
/// réelle située à 1 km : même taux à 10 points près, première fixation à 30 s près, aucune
/// fausse fixation. La base lointaine est mesurée dans le même passage, pour la comparaison.
#[test]
fn rover_lointain_fixe_avec_la_vrs() {
    let scene = scene(&Banc {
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
    });
    println!(
        "base la plus proche {:.1} km, base à {:.2} km, voie étroite des trois liaisons à {:.0} s",
        scene.dist_proche_m / 1e3,
        scene.dist_pres_m / 1e3,
        scene.pret_s
    );
    assert!(scene.dist_proche_m > 20_000.0 && scene.dist_proche_m < 40_000.0);
    let t0 = scene.run.receivers[0].truth[0].t + scene.pret_s;
    let mut enc = Msm7Encoder::new();
    let mut vrs_b = Baseline::new(BaselineConfig::default(), scene.rover_ecef);
    let mut pres_b = Baseline::new(
        BaselineConfig::default(),
        scene.run.receivers[4].receiver.marker.to_ecef(),
    );
    let mut loin_b = Baseline::new(
        BaselineConfig::default(),
        scene.core.stations[scene.proche].marker,
    );
    let mut vrs = Ligne::new();
    let mut pres = Ligne::new();
    let mut loin = Ligne::new();
    let mut debut = None;
    for k in 0..scene.epochs.len() {
        if vrs.n >= 300 {
            break;
        }
        let t = scene.run.receivers[0].truth[k].t;
        if t.diff(t0) < 0.0 {
            // L'encodeur doit quand même voir le flux, pour que le décalage de phase soit stable
            // quand la fenêtre de fixation commence. On jette ces époques.
            let _ = synthese_de(&scene, k, None, &mut enc);
            continue;
        }
        let Some(s) = synthese_de(&scene, k, None, &mut enc) else {
            continue;
        };
        if !s.interieur || s.n_sat < 6 {
            continue;
        }
        let Some(rover) = obs_a(&scene.run.receivers[3], t) else {
            continue;
        };
        let Some(base_pres) = obs_a(&scene.run.receivers[4], t) else {
            continue;
        };
        let Some(base_loin) = obs_a(&scene.run.receivers[scene.proche], t) else {
            continue;
        };
        debut.get_or_insert(t);
        let d0 = debut.unwrap_or(t);
        if let Ok(sol) = vrs_b.process_pair(&s.epoch, rover, &scene.run.nav) {
            noter(&mut vrs, &sol, &scene.rover_ecef, d0);
        }
        if let Ok(sol) = pres_b.process_pair(base_pres, rover, &scene.run.nav) {
            noter(&mut pres, &sol, &scene.rover_ecef, d0);
        }
        if let Ok(sol) = loin_b.process_pair(base_loin, rover, &scene.run.nav) {
            noter(&mut loin, &sol, &scene.rover_ecef, d0);
        }
    }
    afficher("VRS", &vrs);
    afficher("base 1 km", &pres);
    afficher("base la plus proche", &loin);
    assert!(vrs.fausses == 0, "VRS : {} fausses fixations", vrs.fausses);
    assert!(
        pres.fausses == 0,
        "1 km : {} fausses fixations",
        pres.fausses
    );
    let (tv, tp) = (
        vrs.premiere_s.expect("VRS sans fixation"),
        pres.premiere_s.expect("1 km sans fixation"),
    );
    let taux_v = vrs.fixes as f64 / vrs.n.max(1) as f64;
    let taux_p = pres.fixes as f64 / pres.n.max(1) as f64;
    assert!(
        taux_v + 0.10 >= taux_p,
        "taux VRS {taux_v} contre 1 km {taux_p}"
    );
    assert!(
        tv <= tp + 30.0,
        "première fixation VRS {tv} s, base à 1 km {tp} s"
    );
    assert!(taux_v > 0.4, "{taux_v}");
}

fn noter(ligne: &mut Ligne, sol: &gnss_engine::ppp::Solution, vrai: &V3, debut: Epoch) {
    ligne.n += 1;
    if !sol.fixed {
        return;
    }
    ligne.fixes += 1;
    if ligne.premiere_s.is_none() {
        ligne.premiere_s = Some(sol.t.diff(debut));
    }
    let g = Geodetic::from_ecef(vrai);
    let e = g.to_enu(&sub(&sol.pos, vrai));
    let h = (e[0] * e[0] + e[1] * e[1]).sqrt();
    ligne.pire_h = ligne.pire_h.max(h);
    ligne.pire_u = ligne.pire_u.max(e[2].abs());
    if h > 0.05 || e[2].abs() > 0.10 {
        ligne.fausses += 1;
    }
}

fn afficher(nom: &str, l: &Ligne) {
    let taux = 100.0 * l.fixes as f64 / l.n.max(1) as f64;
    println!(
        "{nom} : {} époques, {:.0} % fixées, première {:?} s, fausses {}, pire plan {:.1} mm, hauteur {:.1} mm",
        l.n,
        taux,
        l.premiere_s,
        l.fausses,
        1e3 * l.pire_h,
        1e3 * l.pire_u
    );
}

fn decision(
    core: &NetCore,
    scene: &Scene,
    k: usize,
    est: f64,
    nord: f64,
    epoch: &NetEpoch,
    enc: &mut Msm7Encoder,
) -> Option<Decision> {
    let t = scene.run.receivers[0].truth[k].t;
    let bases: Vec<Option<&EpochObs>> = scene.run.receivers[..3]
        .iter()
        .map(|r| obs_a(r, t))
        .collect();
    servir(
        core,
        epoch,
        &Demande {
            nav: &scene.run.nav,
            coords: &scene.coords,
            est_m: est,
            nord_m: nord,
            position: scene.rover_ecef,
            bases: &bases,
            station_id: STATION,
            hauteur_antenne_m: None,
            methode: Methode::Lineaire,
        },
        enc,
    )
}

/// On sert dans le triangle quand il ferme. On refuse dehors, ou si ce triangle-ci ne ferme pas
/// (un autre triangle n'y change rien), ou trop tôt, quand aucun satellite n'est corrigé.
#[test]
fn on_ne_sert_pas_dehors_ni_si_le_triangle_est_ouvert() {
    let scene = scene(&Banc {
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
    });
    let mut enc = Msm7Encoder::new();
    let tot = decision(
        &scene.core,
        &scene,
        0,
        scene.rover_est,
        scene.rover_nord,
        &scene.epochs[0],
        &mut enc,
    )
    .expect("décision");
    assert!(matches!(
        tot,
        Decision::Refuse {
            motif: Motif::TropPeuDeSatellites,
            ..
        }
    ));
    let q = tot.qualite();
    assert!(
        q.interieur && q.ferme,
        "trop tôt n'est pas un triangle ouvert"
    );
    assert!(q.n_sat < 4, "{}", q.n_sat);

    let mut bon = None;
    for k in 0..scene.epochs.len() {
        let mut enc = Msm7Encoder::new();
        let Some(d) = decision(
            &scene.core,
            &scene,
            k,
            scene.rover_est,
            scene.rover_nord,
            &scene.epochs[k],
            &mut enc,
        ) else {
            continue;
        };
        if matches!(d, Decision::Sert(ref s) if s.n_sat >= 6 && !s.rtcm.is_empty()) {
            bon = Some((k, d));
            break;
        }
    }
    let (k, d) = bon.expect("aucune époque servie");
    let q = d.qualite();
    let tri = q.triangle.expect("triangle");
    println!(
        "servi à l'intérieur : {} satellites, triangle {tri}, sigma iono {:.1} mm, non dispersif {:.1} mm",
        q.n_sat,
        1e3 * q.sigma_iono_m,
        1e3 * q.sigma_nondisp_m
    );
    assert!(q.interieur && q.ferme);

    let mut enc = Msm7Encoder::new();
    let hors = decision(
        &scene.core,
        &scene,
        k,
        scene.rover_est + 100_000.0,
        scene.rover_nord,
        &scene.epochs[k],
        &mut enc,
    )
    .expect("décision");
    assert!(matches!(
        hors,
        Decision::Refuse {
            motif: Motif::HorsDuReseau,
            ..
        }
    ));
    assert!(!hors.qualite().interieur);

    let sat = scene.epochs[k]
        .links
        .iter()
        .find_map(|l| l.sats.first().map(|s| s.sat))
        .expect("satellite");
    let mut autre = scene.epochs[k].clone();
    autre.failures.push(ClosureFailure {
        triangle: 9_999,
        sat,
        stage: Stage::NarrowLane,
        misclosure: 1,
    });
    let mut enc = Msm7Encoder::new();
    let d = decision(
        &scene.core,
        &scene,
        k,
        scene.rover_est,
        scene.rover_nord,
        &autre,
        &mut enc,
    )
    .expect("décision");
    assert!(
        matches!(d, Decision::Sert(_)),
        "un autre triangle ne concerne pas le point"
    );

    autre.failures.push(ClosureFailure {
        triangle: tri,
        sat,
        stage: Stage::NarrowLane,
        misclosure: 1,
    });
    let mut enc = Msm7Encoder::new();
    let d = decision(
        &scene.core,
        &scene,
        k,
        scene.rover_est,
        scene.rover_nord,
        &autre,
        &mut enc,
    )
    .expect("décision");
    assert!(matches!(
        d,
        Decision::Refuse {
            motif: Motif::TriangleOuvert,
            ..
        }
    ));
    assert!(d.qualite().interieur && !d.qualite().ferme);

    let mut core = NetCore::new(
        NetConfig {
            wl_monitor: false,
            ..NetConfig::default()
        },
        scene.core.stations.clone(),
    );
    let mut arme = false;
    let mut vu = None;
    for i in 0..scene.epochs.len() {
        let t = scene.run.receivers[0].truth[i].t;
        let obs: Vec<Option<&EpochObs>> = scene.run.receivers[..3]
            .iter()
            .map(|r| obs_a(r, t))
            .collect();
        let ep = core.process(t, &obs, &scene.run.nav);
        if arme {
            vu = Some((i, ep));
            break;
        }
        let lien = core.triangles[tri].links[0].0;
        let ferme = ep
            .links
            .iter()
            .find(|l| l.link == lien)
            .and_then(|l| l.sats.iter().find(|s| s.closed).map(|s| s.sat));
        if let Some(sat) = ferme {
            arme = core.inject_integer_error(lien, sat, Stage::NarrowLane, 1);
        }
    }
    let (i, ep) = vu.expect("l'entier faux n'a pas été revu");
    let n = ep.failures.iter().filter(|f| f.triangle == tri).count();
    println!("fermeture : {n} échecs sur le triangle {tri} à l'époque {i}");
    assert!(n >= 1, "le cœur n'a pas vu l'entier faux");
    let mut enc = Msm7Encoder::new();
    let d = decision(
        &core,
        &scene,
        i,
        scene.rover_est,
        scene.rover_nord,
        &ep,
        &mut enc,
    )
    .expect("décision");
    assert!(matches!(
        d,
        Decision::Refuse {
            motif: Motif::TriangleOuvert,
            ..
        }
    ));
}
