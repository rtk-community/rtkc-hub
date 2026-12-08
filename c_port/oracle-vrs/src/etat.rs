//! Lot B (modele-b) : état du moteur réseau, contrat 22 (`etat_service.rs`).
//!
//! - `gv_iso_utc` : heures ISO de secondes Unix, bornes comprises ;
//! - `gv_etat_json` : états tirés au hasard (textes à échapper, flottants spéciaux), JSON de
//!   serde_json puis `borner` à des tailles choisies ;
//! - `gv_etat_maillage` : réseaux tirés (3 à 7 stations, surveillance seulement, liaisons de
//!   surveillance), époques tirées, surveillance des bases poussée par des variations imposées,
//!   événements notés (vrais et fabriqués), témoins, bases muettes : JSON à chaque pas ;
//! - `gv_etat_rovers` : rovers tirés, `tuiles_des_rovers` et `rovers_etat`.
//!
//! Les heures du PC (`ecrit_le`, `demarre_le`) et la charge lue dans `/proc` sont remplacées par
//! des valeurs fixes des deux côtés : seules elles dépendent de la machine.

use std::io::Write;

use gnss_engine::bases::{EvenementBase, ReglagesBases, SurveillanceBases, Variation};
use gnss_engine::models::{Geodetic, V3};
use gnss_engine::netrtk::{ClosureFailure, LinkEpoch, NetConfig, NetCore, NetEpoch, NetStation, Stage};
use gnss_engine::sat::{Sat, Sys};
use gnss_engine::time::Epoch;
use gnss_vrs::etat_service::*;

use crate::tok::{Corpus, Rng, W};

pub const FIXE: &str = "1970-01-01T00:00:00Z";

const TEXTES: [&str; 11] = [
    "",
    "AGDE",
    "SET1",
    "a\"b\\c",
    "ligne\nretour\r\ttab",
    "\u{1}\u{1f}\u{7f}",
    "é à ç",
    "😀 U+3000\u{3000}",
    "/chemin/vers",
    "#3",
    "déplacement de 20 cm vu par ses voisines",
];

fn texte(g: &mut Rng) -> String {
    match g.below(6) {
        0 => {
            let n = g.below(20) as usize;
            (0..n).map(|_| char::from_u32(g.below(0x80) as u32).unwrap_or('?')).collect()
        }
        _ => g.pick(&TEXTES).to_string(),
    }
}

fn of(g: &mut Rng) -> Option<f64> {
    if g.below(4) == 0 {
        None
    } else {
        Some(g.f64_any())
    }
}

fn iso(g: &mut Rng) -> String {
    iso_utc(g.range_i(-4_000_000_000, 4_000_000_000))
}

fn regle(k: u64) -> Regle {
    [Regle::Ok, Regle::Base, Regle::Temoin, Regle::Peu, Regle::Hors, Regle::Pente, Regle::Ouvert][k as usize]
}

/// Un état tiré au hasard, et son écriture dans le corpus (champ pour champ, dans l'ordre).
fn etat_hasard(g: &mut Rng, i: &mut W) -> EtatReseau {
    let nom = if g.below(5) == 0 { "x\"y".to_string() } else { "gnss-vrs".to_string() };
    let version = if g.below(5) == 0 { "0.1.0+é".to_string() } else { "0.1.0".to_string() };
    let (dem, ecr) = (iso(g), iso(g));
    let epoque = (g.below(3) != 0).then(|| iso(g));
    let cadence = (g.below(3) != 0).then(|| g.next() >> g.below(64));
    i.x(nom.as_bytes()).x(version.as_bytes()).x(dem.as_bytes()).x(ecr.as_bytes());
    match &epoque {
        Some(e) => i.x(e.as_bytes()),
        None => i.none(),
    };
    i.ou(cadence);
    let mode = g.below(3);
    let (tk, pm, rr) = (of(g), of(g), of(g));
    i.t(mode).of(tk).of(pm).of(rr);
    let tuiles = (g.below(3) != 0).then(|| {
        let f = g.below(2);
        let (a, b, o) = (of(g), of(g), g.f64_any());
        i.t(f).of(a).of(b).f(o);
        GeometrieTuiles {
            forme: if f == 0 { FormeTuile::Hexagone } else { FormeTuile::Carre },
            taille_km: a,
            taille_deg: b,
            orientation_deg: o,
        }
    });
    if tuiles.is_none() {
        i.none();
    }
    let reglages = ReglagesEtat {
        mode: [Mode::Vrs, Mode::Tuiles, Mode::VrsTuiles][mode as usize],
        tuile_km: tk,
        pente_max_cm: pm,
        refus_avant_renvoi_s: rr,
        tuiles,
    };
    let etats = [EtatBase::EnService, EtatBase::MiseDeCote, EtatBase::SuiviPerdu, EtatBase::HorsReseau, EtatBase::Muette];
    let codes = [
        RaisonBase::DeplacementVu,
        RaisonBase::PositionProposee,
        RaisonBase::PositionAppliquee,
        RaisonBase::Revenue,
        RaisonBase::MiseDeCote,
        RaisonBase::SuiviPerdu,
        RaisonBase::StationSurveillance,
        RaisonBase::LiaisonSurveillance,
        RaisonBase::HorsMaillage,
        RaisonBase::Muette,
    ];
    let nb = g.below(5) as usize;
    i.t(nb);
    let mut bases = Vec::new();
    for _ in 0..nb {
        let (n, lat, lon, dans, et) = (texte(g), g.f64_any(), g.f64_any(), g.below(2) == 0, g.below(5));
        let raison = (g.below(2) == 0).then(|| texte(g));
        let code = (g.below(2) == 0).then(|| g.below(10));
        let (dep, l, lf) = (iso(g), g.next() >> g.below(64), g.next() >> g.below(64));
        i.x(n.as_bytes()).f(lat).f(lon).b(dans).t(et);
        match &raison {
            Some(r) => i.x(r.as_bytes()),
            None => i.none(),
        };
        i.ou(code).x(dep.as_bytes()).t(l).t(lf);
        let pp = (g.below(3) == 0).then(|| {
            let p = PositionProposee {
                lat: g.f64_any(),
                lon: g.f64_any(),
                h: g.f64_any(),
                ecart_cm: g.f64_any(),
                repere: (g.below(2) == 0).then_some(RepereCoordonnees::Declare),
                point: match g.below(3) {
                    0 => None,
                    1 => Some(PointAntenne::Arp),
                    _ => Some(PointAntenne::CentrePhaseL1),
                },
                ecart_plan_cm: of(g),
                ecart_h_cm: of(g),
            };
            i.f(p.lat).f(p.lon).f(p.h).f(p.ecart_cm).b(p.repere.is_some());
            i.ou(p.point.map(|x| if x == PointAntenne::Arp { 0 } else { 1 }));
            i.of(p.ecart_plan_cm).of(p.ecart_h_cm);
            p
        });
        if pp.is_none() {
            i.none();
        }
        bases.push(BaseEtat {
            nom: n,
            lat,
            lon,
            dans_le_reseau: dans,
            etat: etats[et as usize],
            raison,
            raison_code: code.map(|c| codes[c as usize]),
            depuis: dep,
            liaisons: l as usize,
            liaisons_fixees: lf as usize,
            position_proposee: pp,
        });
    }
    let nl = g.below(4) as usize;
    i.t(nl);
    let mut liaisons = Vec::new();
    for _ in 0..nl {
        let l = LiaisonEtat {
            a: texte(g),
            b: texte(g),
            km: g.f64_any(),
            fixee: g.below(2) == 0,
            satellites_fixes: g.below(40) as usize,
            depuis: iso(g),
        };
        i.x(l.a.as_bytes()).x(l.b.as_bytes()).f(l.km).b(l.fixee).t(l.satellites_fixes).x(l.depuis.as_bytes());
        liaisons.push(l);
    }
    let nt = g.below(4) as usize;
    i.t(nt);
    let mut triangles = Vec::new();
    for _ in 0..nt {
        let k = g.below(4) as usize;
        let bs: Vec<String> = (0..k).map(|_| texte(g)).collect();
        let (f, e) = (g.below(2) == 0, of(g));
        i.t(k);
        for b in &bs {
            i.x(b.as_bytes());
        }
        i.b(f).of(e);
        triangles.push(TriangleEtat { bases: bs, ferme: f, ecart_max_cycles: e });
    }
    let nw = g.below(3) as usize;
    i.t(nw);
    let mut temoins = Vec::new();
    for _ in 0..nw {
        let t = TemoinEtat {
            nom: texte(g),
            lat: of(g),
            lon: of(g),
            zone_retiree: g.below(2) == 0,
            ecart_cm: of(g),
            depuis: iso(g),
        };
        i.x(t.nom.as_bytes()).of(t.lat).of(t.lon).b(t.zone_retiree).of(t.ecart_cm).x(t.depuis.as_bytes());
        temoins.push(t);
    }
    let ntu = g.below(4) as usize;
    i.t(ntu);
    let mut tuiles = Vec::new();
    for _ in 0..ntu {
        let (id, lat, lon, s, r) = (g.below(65536) as u16, g.f64_any(), g.f64_any(), g.below(2) == 0, g.below(7));
        let k = g.below(4) as usize;
        let bs: Vec<String> = (0..k).map(|_| texte(g)).collect();
        let (p, ab) = (of(g), g.next() >> g.below(64));
        let ns = g.below(7) as usize;
        let so: Vec<[f64; 2]> = (0..ns).map(|_| [g.f64_any(), g.f64_any()]).collect();
        i.t(id).f(lat).f(lon).b(s).t(r).t(k);
        for b in &bs {
            i.x(b.as_bytes());
        }
        i.of(p).t(ab).t(ns);
        for x in &so {
            i.f(x[0]).f(x[1]);
        }
        tuiles.push(TuileEtat {
            id,
            lat,
            lon,
            servie: s,
            regle: regle(r),
            bases: bs,
            pente_cm: p,
            abonnes: ab as usize,
            sommets: so,
        });
    }
    let nr = match g.below(4) {
        0 => g.below(400) as usize,
        _ => g.below(6) as usize,
    };
    i.t(nr);
    let mut rovers = Vec::new();
    for _ in 0..nr {
        let r = RoverEtat {
            session: format!("r-{:08x}", g.next() as u32),
            mode: if g.below(2) == 0 { ModeRover::Vrs } else { ModeRover::Vbs },
            tuile: (g.below(2) == 0).then(|| g.below(65536) as u16),
            regle: regle(g.below(7)),
            servi_par: [ServiPar::Tuile, ServiPar::Personnelle, ServiPar::BaseProche][g.below(3) as usize],
            depuis: iso(g),
            fixe_annonce: match g.below(3) {
                0 => None,
                1 => Some(true),
                _ => Some(false),
            },
        };
        rover_in(i, &r);
        rovers.push(r);
    }
    let tr = match g.below(4) {
        0 => u64::MAX - g.below(3),
        1 => g.next(),
        _ => 0,
    };
    let charge = Charge {
        rovers: (g.next() >> g.below(64)) as usize,
        flux_tuiles: g.below(9) as usize,
        flux_personnels: g.below(9) as usize,
        cpu_ms_par_s: of(g),
        memoire_mio: of(g),
    };
    i.t(tr).t(charge.rovers).t(charge.flux_tuiles).t(charge.flux_personnels).of(charge.cpu_ms_par_s).of(charge.memoire_mio);
    EtatReseau {
        schema: SCHEMA.into(),
        moteur: Moteur { nom, version, demarre_le: dem },
        ecrit_le: ecr,
        epoque,
        cadence_s: cadence,
        reglages,
        bases,
        liaisons,
        triangles,
        temoins,
        tuiles,
        rovers,
        rovers_tronques: tr,
        charge,
    }
}

fn rover_in(i: &mut W, r: &RoverEtat) {
    i.x(r.session.as_bytes()).t(r.mode as u64).ou(r.tuile.map(u64::from)).t(r.regle as u64);
    i.t(r.servi_par as u64).x(r.depuis.as_bytes()).ob(r.fixe_annonce);
}

/// Sortie d'un état : heures du PC et charge mesurée remplacées, JSON complet.
pub fn etat_out(o: &mut W, e: &mut EtatReseau) {
    e.ecrit_le = FIXE.into();
    e.moteur.demarre_le = FIXE.into();
    e.charge.cpu_ms_par_s = None;
    e.charge.memoire_mio = None;
    let j = borner(e, usize::MAX).expect("json");
    o.x(&j);
}

/// Sortie d'un état dont les sessions sont tirées au hasard : rovers sans leur session, triés
/// par leur JSON (l'ordre du fichier suit les sessions), puis l'état sans ses rovers.
pub fn etat_out_sessions(o: &mut W, e: &mut EtatReseau) {
    let mut rs: Vec<Vec<u8>> = std::mem::take(&mut e.rovers)
        .into_iter()
        .map(|mut r| {
            r.session = String::new();
            serde_json::to_vec(&r).expect("json")
        })
        .collect();
    rs.sort();
    o.t(rs.len());
    for r in &rs {
        o.x(r);
    }
    etat_out(o, e);
}

fn iso_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x15_0C7C);
    let speciaux = [0, -1, 1, 86399, 86400, -86400, -86401, i64::MAX, i64::MIN, i64::MIN + 1, 951_782_400, 4_107_542_400, -62_135_596_800, -62_135_596_801, 253_402_300_799, 253_402_300_800];
    for k in 0..2000 {
        let s = if k < speciaux.len() {
            speciaux[k]
        } else {
            match g.below(4) {
                0 => g.next() as i64,
                1 => g.range_i(-100_000_000_000, 100_000_000_000),
                _ => g.range_i(0, 4_102_444_800),
            }
        };
        let mut i = W::new();
        i.t(s);
        let mut o = W::new();
        o.x(iso_utc(s).as_bytes());
        c.case("gv_iso_utc", &i, &o);
    }
}

fn json_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x7_50A);
    for _ in 0..1500 {
        let mut i = W::new();
        let mut e = etat_hasard(&mut g, &mut i);
        let complet = serde_json::to_vec(&e).expect("json").len();
        let max = match g.below(5) {
            0 => usize::MAX,
            1 => complet,
            2 => complet.saturating_sub(1 + g.below(complet as u64 + 1) as usize),
            3 => g.below(400) as usize,
            _ => complet / 2 + g.below(200) as usize,
        };
        i.t(max);
        let mut o = W::new();
        match borner(&mut e, max) {
            Ok(b) => o.x(&b),
            Err(m) => o.t("E").x(m.as_bytes()),
        };
        o.t(e.rovers.len()).t(e.rovers_tronques);
        c.case("gv_etat_json", &i, &o);
    }
}

const NOMS: [&str; 9] = ["AGDE", "SET1", "MTP2", "LUNE", "PRES", "B001", "é😀", "a\"b", "AGDE"];

fn epoch_de(g: &mut Rng) -> (Epoch, i64) {
    let sec = g.range_i(1_000_000_000, 1_500_000_000);
    let frac = *g.pick(&[0.0, 0.25, 0.5, 0.75, 0.999]);
    (Epoch::new(sec, frac), sec)
}

fn maillage_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x3A_111A);
    for _ in 0..500 {
        let mut i = W::new();
        let n = 3 + g.below(5) as usize;
        let centre = Geodetic { lat: (43.0 + g.f64_in(2.0)).to_radians(), lon: (2.0 + g.f64_in(3.0)).to_radians(), h: 100.0 };
        let mut stations = Vec::new();
        i.t(n);
        for k in 0..n {
            let nom = if g.below(10) == 0 { g.pick(&NOMS).to_string() } else { format!("S{k:03}") };
            let d = centre.from_enu(&[g.f64_in(60e3), g.f64_in(60e3), g.f64_in(300.0)]);
            let c0 = centre.to_ecef();
            let m = [c0[0] + d[0], c0[1] + d[1], c0[2] + d[2]];
            i.x(nom.as_bytes()).f(m[0]).f(m[1]).f(m[2]);
            stations.push(NetStation::new(&nom, m));
        }
        let mut cfg = NetConfig::default();
        cfg.max_link_km = *g.pick(&[200.0, 200.0, 60.0, 30.0]);
        let ns = g.below(3) as usize;
        for _ in 0..ns {
            cfg.surveillance_only.push(if g.below(4) == 0 { "ZZZZ".into() } else { stations[g.below(n as u64) as usize].name.clone() });
        }
        let nlk = g.below(3) as usize;
        for _ in 0..nlk {
            let a = stations[g.below(n as u64) as usize].name.clone();
            let b = stations[g.below(n as u64) as usize].name.clone();
            cfg.surveillance_links.push((a, b));
        }
        i.f(cfg.max_link_km).t(ns);
        for s in &cfg.surveillance_only {
            i.x(s.as_bytes());
        }
        i.t(nlk);
        for (a, b) in &cfg.surveillance_links {
            i.x(a.as_bytes()).x(b.as_bytes());
        }
        let core = NetCore::new(cfg, stations);
        let noms: Vec<String> = core.stations.iter().map(|s| s.name.clone()).collect();
        let reperes: Vec<V3> = core.stations.iter().map(|s| s.marker).collect();
        let mut surv = SurveillanceBases::new(n, ReglagesBases { liaisons_min: 2, ..ReglagesBases::default() });
        let mut suivi = Suivi::nouveau();
        let mut o = W::new();
        o.t(core.links.len()).t(core.triangles.len());
        let pas = 1 + g.below(14) as usize;
        i.t(pas);
        let (_, mut t) = epoch_de(&mut g);
        i.t(t);
        for _ in 0..pas {
            t += *g.pick(&[1, 1, 30, 0, -5, 3600]);
            let te = Epoch::new(t, 0.0);
            i.t(t);
            // Variations imposées : un saut sur les liaisons d'une base (mise de côté, retour…).
            let saut = g.below(3);
            let base = g.below(n as u64) as usize;
            let h = *g.pick(&[0.25, -0.25, 0.0, 0.4]);
            i.t(saut).t(base).f(h);
            let mut evs: Vec<EvenementBase> = Vec::new();
            if saut != 0 {
                let v: Vec<Variation> = core
                    .links
                    .iter()
                    .enumerate()
                    .map(|(k, l)| Variation {
                        lien: k,
                        a: l.a,
                        b: l.b,
                        d_m: if saut == 2 && g.below(3) == 0 { None } else { Some(if l.a == base || l.b == base { [0.0, 0.0, if l.a == base { -h } else { h }] } else { [0.0; 3] }) },
                    })
                    .collect();
                for x in &v {
                    match x.d_m {
                        Some(d) => i.f(d[2]),
                        None => i.none(),
                    };
                }
                evs = surv.avancer(te, &v, &reperes);
            }
            // Événements fabriqués : toutes les variantes, bases connues ou non.
            let nf = g.below(3);
            i.t(nf);
            for _ in 0..nf {
                let k = g.below(5);
                let b = g.below(n as u64 + 2) as usize;
                let (tt, ts) = epoch_de(&mut g);
                let s = [g.f64_in(0.5), g.f64_in(0.5), g.f64_in(0.5)];
                let r = [reperes[0][0] + s[0], reperes[0][1] + s[1], reperes[0][2] + s[2]];
                i.t(k).t(b).t(ts).f(tt.frac).f(s[0]).f(s[1]).f(s[2]).f(r[0]).f(r[1]).f(r[2]);
                evs.push(match k {
                    0 => EvenementBase::Ecartee { t: tt, base: b, saut_m: s },
                    1 => EvenementBase::Revenue { t: tt, base: b },
                    2 => EvenementBase::NouvellePosition { t: tt, base: b, saut_m: s, repere: r },
                    3 => EvenementBase::Reintegree { t: tt, base: b },
                    _ => EvenementBase::SuiviPerdu { t: tt, base: b },
                });
            }
            let auto = g.below(2) == 0;
            i.b(auto);
            o.t(evs.len());
            for e in &evs {
                suivi.noter_base(e, &noms, auto);
            }
            // Époque du cœur tirée.
            let epoch = (g.below(5) != 0).then(|| {
                let nl = g.below(core.links.len() as u64 + 3) as usize;
                let links: Vec<LinkEpoch> = (0..nl)
                    .map(|_| LinkEpoch {
                        link: g.below(core.links.len() as u64 + 1) as usize,
                        n_sats: 0,
                        n_wl: 0,
                        n_nl: g.below(9) as usize,
                        zwd_a_m: 0.0,
                        zwd_b_m: 0.0,
                        sats: Vec::new(),
                    })
                    .collect();
                let nfa = g.below(4) as usize;
                let failures: Vec<ClosureFailure> = (0..nfa)
                    .map(|_| ClosureFailure {
                        triangle: g.below(core.triangles.len() as u64 + 1) as usize,
                        sat: Sat { sys: Sys::Gps, prn: 1 },
                        stage: Stage::NarrowLane,
                        misclosure: match g.below(5) {
                            0 => i64::MIN,
                            1 => i64::MAX,
                            _ => g.range_i(-5, 5),
                        },
                    })
                    .collect();
                NetEpoch { links, failures }
            });
            match &epoch {
                Some(ep) => {
                    i.t(ep.links.len());
                    for l in &ep.links {
                        i.t(l.link).t(l.n_nl);
                    }
                    i.t(ep.failures.len());
                    for f in &ep.failures {
                        i.t(f.triangle).t(f.misclosure);
                    }
                }
                None => {
                    i.none();
                }
            }
            let nm = g.below(n as u64 + 2) as usize;
            let muettes: Vec<bool> = (0..nm).map(|_| g.below(4) == 0).collect();
            i.t(nm);
            for m in &muettes {
                i.b(*m);
            }
            let avec_surv = g.below(4) != 0;
            i.b(avec_surv);
            let en = EntreeReseau { core: &core, epoch: epoch.as_ref(), surveillance: avec_surv.then_some(&surv), muettes: &muettes, t };
            if g.below(6) == 0 {
                i.b(true);
                suivi.observer(&en);
                continue;
            }
            i.b(false);
            let maillage = suivi.maillage(&en);
            let reglages = ReglagesEtat {
                mode: Mode::VrsTuiles,
                tuile_km: None,
                pente_max_cm: Some(2.0),
                refus_avant_renvoi_s: Some(3.0),
                tuiles: Some(geometrie_grille_degres()),
            };
            let mut e = suivi.etat(Some(t), reglages, maillage);
            let nw = g.below(3);
            i.t(nw);
            for _ in 0..nw {
                let nom = *g.pick(&NOMS);
                let pos = (g.below(3) != 0).then(|| [reperes[0][0] + g.f64_in(1e3), reperes[0][1], reperes[0][2]]);
                let (z, ec) = (g.below(2) == 0, (g.below(2) == 0).then(|| g.f64_in(0.05)));
                i.x(nom.as_bytes());
                match pos {
                    Some(p) => i.f(p[0]).f(p[1]).f(p[2]),
                    None => i.none(),
                };
                i.b(z).of(ec);
                e.temoins.push(suivi.temoin(nom, pos.as_ref(), z, ec, t));
            }
            etat_out(&mut o, &mut e);
        }
        c.case("gv_etat_maillage", &i, &o);
    }
}

fn rovers_cases<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x20_7E25);
    for _ in 0..800 {
        let mut i = W::new();
        let avec_core = g.below(3) != 0;
        i.b(avec_core);
        let core = avec_core.then(|| {
            let n = 3 + g.below(3) as usize;
            let centre = Geodetic { lat: 43.6f64.to_radians(), lon: 1.4f64.to_radians(), h: 150.0 };
            let c0 = centre.to_ecef();
            i.t(n);
            let st: Vec<NetStation> = (0..n)
                .map(|k| {
                    let d = centre.from_enu(&[g.f64_in(40e3), g.f64_in(40e3), 0.0]);
                    let m = [c0[0] + d[0], c0[1] + d[1], c0[2] + d[2]];
                    let nom = format!("{}{k}", g.pick(&NOMS));
                    i.x(nom.as_bytes()).f(m[0]).f(m[1]).f(m[2]);
                    NetStation::new(&nom, m)
                })
                .collect();
            NetCore::new(NetConfig::default(), st)
        });
        let nr = g.below(12) as usize;
        i.t(nr);
        let mut rv = Vec::new();
        for _ in 0..nr {
            let r = RoverVu {
                session: format!("r-{:08x}", g.below(6) as u32),
                mode: if g.below(4) == 0 { ModeRover::Vrs } else { ModeRover::Vbs },
                tuile: (g.below(5) != 0).then(|| (g.below(4) as u16 * 1000, 43.0 + g.f64_in(1.0), g.f64_any())),
                regle: regle(g.below(7)),
                servi_par: [ServiPar::Tuile, ServiPar::Personnelle, ServiPar::BaseProche][g.below(3) as usize],
                servi: g.below(3) == 0,
                depuis: g.range_i(-1_000_000, 2_000_000_000),
                fixe_annonce: match g.below(3) {
                    0 => None,
                    1 => Some(true),
                    _ => Some(false),
                },
                triangle: (g.below(2) == 0).then(|| g.below(4) as usize),
            };
            i.x(r.session.as_bytes()).t(r.mode as u64);
            match r.tuile {
                Some((id, la, lo)) => i.t(id).f(la).f(lo),
                None => i.none(),
            };
            i.t(r.regle as u64).t(r.servi_par as u64).b(r.servi).t(r.depuis).ob(r.fixe_annonce);
            i.ou(r.triangle.map(|x| x as u64));
            rv.push(r);
        }
        let suivi = Suivi::nouveau();
        let reglages = ReglagesEtat { mode: Mode::Tuiles, tuile_km: None, pente_max_cm: None, refus_avant_renvoi_s: None, tuiles: Some(geometrie_grille_degres()) };
        let mut e = suivi.etat(None, reglages, EtatMaillage::vide());
        e.tuiles = tuiles_des_rovers(&rv, core.as_ref());
        e.rovers = rovers_etat(&rv);
        let mut o = W::new();
        etat_out(&mut o, &mut e);
        c.case("gv_etat_rovers", &i, &o);
    }
}

pub fn etat<O: Write>(c: &mut Corpus<O>) {
    iso_cases(c);
    json_cases(c);
    maillage_cases(c);
    rovers_cases(c);
}
