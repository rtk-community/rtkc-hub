//! Le plan imposé sur les liaisons est retrouvé au nanomètre près, et le champ simulé
//! (ionosphère et troposphère connues) est retrouvé à l'erreur de mesure près.

use gnss_engine::models::{iono_delay_m, Geodetic, V3};
use gnss_engine::netrtk::{LinkEpoch, NetConfig, NetCore, NetEpoch, NetStation, SatCorrection};
use gnss_engine::sat::{frequency, Sat, Sys};
use gnss_engine::sim::{EpochTruth, Motion, SatTruth, SimConfig};
use gnss_engine::simatmo::IonoRays;
use gnss_engine::simnet::{self, NetReceiver, NetworkConfig};

use crate::geometrie::{coordonnees, Plan};
use crate::{interpoler, ErreurPoint, Methode, Resultat};

#[test]
fn plan_impose_retrouve() {
    let core = triangle_ecef();
    assert_eq!((core.links.len(), core.triangles.len()), (3, 1));
    let marqueurs: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let plan = Plan::du_reseau(&marqueurs).expect("plan");
    let coords = coordonnees(&plan, &marqueurs);
    let champs = [
        Champ {
            sat: Sat::new(Sys::Gps, 5),
            iono: (1.0e-6, 2.0e-6),
            nondisp: (3.0e-6, -1.0e-6),
        },
        Champ {
            sat: Sat::new(Sys::Galileo, 11),
            iono: (-2.0e-6, 0.5e-6),
            nondisp: (0.0, 4.0e-6),
        },
    ];
    let epoch = epoque_plane(&core, &coords, &champs);
    let errs = crate::erreurs_triangle(&core, &epoch, 0);
    assert_eq!(errs.len(), 2);
    for e in &errs {
        assert!(e.fermeture_iono_m.abs() < 1e-9, "{}", e.fermeture_iono_m);
        assert!(
            e.fermeture_nondisp_m.abs() < 1e-9,
            "{}",
            e.fermeture_nondisp_m
        );
    }
    let est = coords.iter().map(|c| c.0).sum::<f64>() / 3.0;
    let nord = coords.iter().map(|c| c.1).sum::<f64>() / 3.0;
    for methode in [Methode::Lineaire, Methode::MoindresCarres] {
        let dedans = interpoler(&core, &epoch, est, nord, &coords, methode);
        assert!(dedans.interieur, "{methode:?}");
        ecart_au_plan(&dedans, &champs, &coords, est, nord);
        let dehors = interpoler(&core, &epoch, est + 100_000.0, nord, &coords, methode);
        assert!(!dehors.interieur, "{methode:?}");
        assert!(dehors.poids.iter().any(|w| *w < 0.0));
        ecart_au_plan(&dehors, &champs, &coords, est + 100_000.0, nord);
    }
}

/// Chaque liaison compte ses entiers depuis sa propre origine : la somme des trois côtés d'un
/// satellite vaut alors une constante par constellation (81 m et −106 m en Galileo sur le
/// réseau Centipède du 12 octobre), pas zéro. Elle ne doit pas entrer dans le champ, même
/// quand les poids des deux chemins vers le troisième sommet changent d'un satellite à l'autre.
#[test]
fn la_constante_de_fermeture_n_entre_pas_dans_le_champ() {
    let core = triangle_ecef();
    let marqueurs: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let plan = Plan::du_reseau(&marqueurs).expect("plan");
    let coords = coordonnees(&plan, &marqueurs);
    let champs = [
        Champ {
            sat: Sat::new(Sys::Gps, 5),
            iono: (1.0e-6, 2.0e-6),
            nondisp: (3.0e-6, -1.0e-6),
        },
        Champ {
            sat: Sat::new(Sys::Gps, 12),
            iono: (-1.5e-6, 0.5e-6),
            nondisp: (1.0e-6, 2.0e-6),
        },
        Champ {
            sat: Sat::new(Sys::Galileo, 11),
            iono: (-2.0e-6, 0.5e-6),
            nondisp: (0.0, 4.0e-6),
        },
        Champ {
            sat: Sat::new(Sys::Galileo, 19),
            iono: (0.5e-6, -1.0e-6),
            nondisp: (-2.0e-6, 1.0e-6),
        },
    ];
    let mut epoch = epoque_plane(&core, &coords, &champs);
    // Une origine d'entiers différente sur le troisième côté, par constellation.
    let (cote, _) = core.triangles[0].links[2];
    for s in &mut epoch.links[cote].sats {
        let (ki, kn) = if s.sat.sys == Sys::Galileo {
            (81.4, -106.2)
        } else {
            (-0.38, -0.38)
        };
        s.iono_m += ki;
        s.nondisp_m += kn;
    }
    // Des écarts-types qui changent d'un satellite et d'une liaison à l'autre (l'élévation).
    for (i, l) in epoch.links.iter_mut().enumerate() {
        for (j, s) in l.sats.iter_mut().enumerate() {
            s.sigma_iono_m = 0.004 * (1.0 + i as f64 + 0.5 * j as f64);
            s.sigma_nondisp_m = 0.006 * (1.0 + 0.7 * i as f64 + 0.3 * j as f64);
        }
    }
    for e in crate::erreurs_triangle(&core, &epoch, 0) {
        assert!(e.fermeture_iono_m.abs() < 1e-9, "{}", e.fermeture_iono_m);
        assert!(
            e.fermeture_nondisp_m.abs() < 1e-9,
            "{}",
            e.fermeture_nondisp_m
        );
    }
    let est = coords.iter().map(|c| c.0).sum::<f64>() / 3.0 + 4_000.0;
    let nord = coords.iter().map(|c| c.1).sum::<f64>() / 3.0 - 2_000.0;
    let r = interpoler(&core, &epoch, est, nord, &coords, Methode::Lineaire);
    assert!(r.interieur);
    let (ae, an) = coords[r.ancrage.expect("ancrage")];
    // Entre deux satellites d'une même constellation, le champ est celui du plan imposé.
    let vrai = |p: (f64, f64)| pente(p, est, nord) - pente(p, ae, an);
    let trouve = |c: &Champ| {
        *r.satellites
            .iter()
            .find(|s| s.sat == c.sat)
            .expect("satellite")
    };
    for (a, b) in [(0, 1), (2, 3)] {
        let (pa, pb) = (trouve(&champs[a]), trouve(&champs[b]));
        let iono = vrai(champs[a].iono) - vrai(champs[b].iono);
        let nondisp = vrai(champs[a].nondisp) - vrai(champs[b].nondisp);
        assert!(
            ((pa.iono_m - pb.iono_m) - iono).abs() < 1e-8,
            "ionosphère {}",
            (pa.iono_m - pb.iono_m) - iono
        );
        assert!(
            ((pa.nondisp_m - pb.nondisp_m) - nondisp).abs() < 1e-8,
            "non dispersif {}",
            (pa.nondisp_m - pb.nondisp_m) - nondisp
        );
    }
}

struct Champ {
    sat: Sat,
    iono: (f64, f64),
    nondisp: (f64, f64),
}

fn pente(p: (f64, f64), est: f64, nord: f64) -> f64 {
    p.0 * est + p.1 * nord
}

fn ecart_au_plan(r: &Resultat, champs: &[Champ], coords: &[(f64, f64)], est: f64, nord: f64) {
    let ancre = r.ancrage.expect("ancrage");
    let (ae, an) = coords[ancre];
    assert_eq!(r.satellites.len(), champs.len());
    for c in champs {
        let e = r
            .satellites
            .iter()
            .find(|s| s.sat == c.sat)
            .expect("satellite");
        let iono = pente(c.iono, est, nord) - pente(c.iono, ae, an);
        let nondisp = pente(c.nondisp, est, nord) - pente(c.nondisp, ae, an);
        assert!(
            (e.iono_m - iono).abs() < 1e-8,
            "{:?} {}",
            c.sat,
            e.iono_m - iono
        );
        assert!(
            (e.nondisp_m - nondisp).abs() < 1e-8,
            "{:?} {}",
            c.sat,
            e.nondisp_m - nondisp
        );
    }
}

fn triangle_ecef() -> NetCore {
    let lat0 = 43.6_f64.to_radians();
    let lon0 = 1.4_f64.to_radians();
    let r = 6_378_137.0;
    let mut stations = Vec::new();
    for (k, (est, nord)) in [(0.0, 0.0), (30_000.0, 0.0), (0.0, 30_000.0)]
        .into_iter()
        .enumerate()
    {
        let g = Geodetic {
            lat: lat0 + nord / r,
            lon: lon0 + est / (r * lat0.cos()),
            h: 150.0,
        };
        stations.push(NetStation::new(&format!("B{k}"), g.to_ecef()));
    }
    NetCore::new(NetConfig::default(), stations)
}

fn epoque_plane(core: &NetCore, coords: &[(f64, f64)], champs: &[Champ]) -> NetEpoch {
    let mut links = Vec::new();
    for (i, l) in core.links.iter().enumerate() {
        let mut sats = Vec::new();
        for c in champs {
            let (ea, na) = coords[l.a];
            let (eb, nb) = coords[l.b];
            let di = pente(c.iono, eb, nb) - pente(c.iono, ea, na);
            let dn = pente(c.nondisp, eb, nb) - pente(c.nondisp, ea, na);
            sats.push(SatCorrection {
                sat: c.sat,
                el_deg: 45.0,
                wl: 0,
                n1: 0,
                iono_m: di,
                nondisp_m: 0.3 * dn,
                tropo_model_m: 0.7 * dn,
                sigma_iono_m: 0.01,
                sigma_nondisp_m: 0.01,
                closed: true,
            });
        }
        links.push(LinkEpoch {
            link: i,
            n_sats: sats.len(),
            n_wl: sats.len(),
            n_nl: sats.len(),
            zwd_a_m: 0.0,
            zwd_b_m: 0.0,
            sats,
        });
    }
    NetEpoch {
        links,
        failures: Vec::new(),
    }
}

/// Bruit de phase de 2 mm. Cette graine donne environ 4 mm et 6 mm d'écart quadratique :
/// les seuils laissent un peu plus du double, et refusent un entier faux (un décimètre).
#[test]
fn triangle_bruite_contre_verite() {
    let (lin, surf, nl) = campagne(1_500.0, 31, 0.3, 0.002);
    println!("première voie étroite : {nl:?} s");
    let seuils = Seuils {
        rms_i: 0.010,
        rms_n: 0.015,
        moy_i: 0.003,
        moy_n: 0.003,
        max_i: 0.040,
        max_n: 0.045,
    };
    exiger("bruité linéaire", &lin, seuils);
    exiger("bruité surface", &surf, seuils);
}

/// Sans bruit de mesure, ionosphère plane (rayons parallèles). L'interpolation d'un plan est
/// exacte au dixième de millimètre : le seuil est à 0,5 mm, assez bas pour voir un signe faux.
#[test]
fn triangle_sans_bruit_plan_retrouve() {
    let (lin, surf, nl) = campagne(1_200.0, 32, 0.0, 0.0);
    println!("sans bruit, première voie étroite : {nl:?} s");
    let seuils = Seuils {
        rms_i: 0.0005,
        rms_n: 0.0005,
        moy_i: 0.0003,
        moy_n: 0.0003,
        max_i: 0.001,
        max_n: 0.001,
    };
    exiger("sans bruit linéaire", &lin, seuils);
    exiger("sans bruit surface", &surf, seuils);
}

struct Acc {
    n: u64,
    sum_i: f64,
    sum_n: f64,
    sq_i: f64,
    sq_n: f64,
    max_i: f64,
    max_n: f64,
    hors: u64,
}

impl Acc {
    fn new() -> Self {
        Acc {
            n: 0,
            sum_i: 0.0,
            sum_n: 0.0,
            sq_i: 0.0,
            sq_n: 0.0,
            max_i: 0.0,
            max_n: 0.0,
            hors: 0,
        }
    }

    fn ajouter(&mut self, di: f64, dn: f64) {
        self.n += 1;
        self.sum_i += di;
        self.sum_n += dn;
        self.sq_i += di * di;
        self.sq_n += dn * dn;
        self.max_i = self.max_i.max(di.abs());
        self.max_n = self.max_n.max(dn.abs());
    }
}

#[derive(Clone, Copy)]
struct Seuils {
    rms_i: f64,
    rms_n: f64,
    moy_i: f64,
    moy_n: f64,
    max_i: f64,
    max_n: f64,
}

fn exiger(nom: &str, a: &Acc, s: Seuils) {
    let n = a.n.max(1) as f64;
    let (ri, rn) = ((a.sq_i / n).sqrt(), (a.sq_n / n).sqrt());
    let (mi, mn) = (a.sum_i / n, a.sum_n / n);
    println!(
        "{nom} : {} doubles différences, ionosphère {:.2} mm rms (moyenne {:+.2}, max {:.2}), \
         non dispersif {:.2} mm rms (moyenne {:+.2}, max {:.2}), hors triangle {}",
        a.n,
        1e3 * ri,
        1e3 * mi,
        1e3 * a.max_i,
        1e3 * rn,
        1e3 * mn,
        1e3 * a.max_n,
        a.hors,
    );
    assert!(a.n >= 80, "{nom} : {} doubles différences", a.n);
    assert_eq!(a.hors, 0, "{nom} : point hors du triangle");
    assert!(ri < s.rms_i && rn < s.rms_n, "{nom} : rms {ri} {rn}");
    assert!(
        mi.abs() < s.moy_i && mn.abs() < s.moy_n,
        "{nom} : moyenne {mi} {mn}"
    );
    assert!(
        a.max_i < s.max_i && a.max_n < s.max_n,
        "{nom} : max {} {}",
        a.max_i,
        a.max_n
    );
}

fn campagne(
    duree_s: f64,
    graine: u64,
    bruit_code: f64,
    bruit_phase: f64,
) -> (Acc, Acc, Option<f64>) {
    let centre = Geodetic {
        lat: 43.6_f64.to_radians(),
        lon: 1.4_f64.to_radians(),
        h: 150.0,
    };
    let world = SimConfig {
        duration_s: duree_s,
        interval_s: 30.0,
        seed: graine,
        noise_code: bruit_code,
        noise_phase: bruit_phase,
        ..Default::default()
    };
    let mut cfg = NetworkConfig::new(centre, world);
    cfg.atmosphere.iono.rays = IonoRays::Parallel;
    cfg.atmosphere.iono.bump = None;
    cfg.atmosphere.iono.wave = None;
    for (k, (est, nord)) in simnet::triangle(30.0).iter().enumerate() {
        cfg.receivers.push(NetReceiver::base(
            &format!("B{:03}", k + 1),
            cfg.atmosphere.geodetic_at(*est, *nord, 150.0),
        ));
    }
    // À l'intérieur du triangle, à quelques kilomètres du centre.
    cfg.receivers.push(NetReceiver::rover(
        "ROV1",
        cfg.atmosphere.geodetic_at(3.0, -2.0, 150.0),
        Motion::Static,
    ));
    let run = simnet::simulate(&cfg);
    let stations: Vec<NetStation> = cfg.receivers[..3]
        .iter()
        .map(|r| NetStation::new(&r.name, r.marker.to_ecef()))
        .collect();
    let mut core = NetCore::new(NetConfig::default(), stations);
    let marqueurs: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
    let plan = Plan::du_reseau(&marqueurs).expect("plan");
    let coords = coordonnees(&plan, &marqueurs);
    let (er, nr) = plan.projeter(&run.receivers[3].receiver.marker.to_ecef());
    let mut lin = Acc::new();
    let mut surf = Acc::new();
    let n = run
        .receivers
        .iter()
        .map(|r| r.truth.len())
        .min()
        .unwrap_or(0);
    for k in 0..n {
        let t = run.receivers[0].truth[k].t;
        let obs: Vec<_> = run.receivers[..3]
            .iter()
            .map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3))
            .collect();
        let epoch = core.process(t, &obs, &run.nav);
        let rover = &run.receivers[3].truth[k];
        noter(
            &mut lin,
            &interpoler(&core, &epoch, er, nr, &coords, Methode::Lineaire),
            &run,
            rover,
        );
        noter(
            &mut surf,
            &interpoler(&core, &epoch, er, nr, &coords, Methode::MoindresCarres),
            &run,
            rover,
        );
    }
    let mut premiere = None;
    for l in &core.links {
        if let Some(t) = l.stats.first_nl_s {
            premiere = Some(premiere.map_or(t, |d: f64| d.min(t)));
        }
    }
    (lin, surf, premiere)
}

fn noter(acc: &mut Acc, r: &Resultat, run: &simnet::NetworkRun, rover: &EpochTruth) {
    if !r.interieur {
        acc.hors += 1;
        return;
    }
    let Some(ancre) = r.ancrage else {
        return;
    };
    let Some(base) = run
        .receivers
        .get(ancre)
        .and_then(|b| b.truth.iter().find(|e| e.t.diff(rover.t).abs() < 1e-3))
    else {
        return;
    };
    let mut systemes: Vec<Sys> = r.satellites.iter().map(|s| s.sat.sys).collect();
    systemes.sort();
    systemes.dedup();
    for sys in systemes {
        let groupe: Vec<&ErreurPoint> = r.satellites.iter().filter(|s| s.sat.sys == sys).collect();
        let Some(f) = frequency(sys, 1, None) else {
            continue;
        };
        let Some(reference) = groupe
            .iter()
            .filter_map(|s| {
                let er = sat_de(rover, s.sat)?;
                let ea = sat_de(base, s.sat)?;
                (er.el.to_degrees() >= 10.0 && ea.el.to_degrees() >= 10.0).then_some((s.sat, er.el))
            })
            .max_by(|a, b| a.1.total_cmp(&b.1))
        else {
            continue;
        };
        let Some(ref_est) = groupe.iter().find(|s| s.sat == reference.0) else {
            continue;
        };
        let Some(ref_vrai) = ecart_vrai(base, rover, reference.0, f) else {
            continue;
        };
        for s in groupe.iter().filter(|s| s.sat != reference.0) {
            let Some(vrai) = ecart_vrai(base, rover, s.sat, f) else {
                continue;
            };
            acc.ajouter(
                (s.iono_m - ref_est.iono_m) - (vrai.0 - ref_vrai.0),
                (s.nondisp_m - ref_est.nondisp_m) - (vrai.1 - ref_vrai.1),
            );
        }
    }
}

fn sat_de(e: &EpochTruth, sat: Sat) -> Option<&SatTruth> {
    e.sats.iter().find(|s| s.sat == sat)
}

/// Écart vrai (rover − ancre) : ionosphère sur L1/E1, troposphère et orbite.
fn ecart_vrai(ancre: &EpochTruth, rover: &EpochTruth, sat: Sat, f_hz: f64) -> Option<(f64, f64)> {
    let a = sat_de(ancre, sat)?;
    let r = sat_de(rover, sat)?;
    if a.el.to_degrees() < 10.0 || r.el.to_degrees() < 10.0 {
        return None;
    }
    Some((
        iono_delay_m(r.stec, f_hz) - iono_delay_m(a.stec, f_hz),
        (r.tropo + r.orbit) - (a.tropo + a.orbit),
    ))
}
