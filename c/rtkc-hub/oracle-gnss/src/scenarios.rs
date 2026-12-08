// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2024-2026 RTK Community
//! Commandes `sim_*` : scénarios de métier des rovers simulés (`rtkc_hub::sim_scenarios`),
//! tels quels.

use crate::{bits, f64_of};
use rtkc_hub::sim_scenarios::{Alea, Evenement, Parametres, Scenario, Trajectoire};

fn iv(v: &serde_json::Value) -> Option<(f64, f64)> {
    Some((f64_of(v.get(0)?)??, f64_of(v.get(1)?)??))
}

fn f(v: &serde_json::Value, k: &str) -> Option<f64> {
    f64_of(v.get(k)?)?
}

fn parametres(p: &serde_json::Value) -> Option<Parametres> {
    Some(Parametres {
        vitesse_m_s: iv(p.get("vitesse")?)?,
        vitesse_verticale_m_s: iv(p.get("vitesse_verticale")?)?,
        espacement_m: iv(p.get("espacement")?)?,
        longueur_m: iv(p.get("longueur")?)?,
        arret_s: iv(p.get("arret")?)?,
        arret_intervalle_s: iv(p.get("arret_intervalle")?)?,
        hauteur_m: iv(p.get("hauteur")?)?,
        session_s: iv(p.get("session")?)?,
        gga_periode_s: iv(p.get("gga")?)?,
        masque_par_h: f(p, "masque_par_h")?,
        masque_s: iv(p.get("masque")?)?,
        coupure_par_h: f(p, "coupure_par_h")?,
        coupure_s: iv(p.get("coupure")?)?,
        coupure_reseau_proba: f(p, "coupure_reseau_proba")?,
        reconnexion_par_h: f(p, "reconnexion_par_h")?,
        mavlink: p.get("mavlink")?.as_bool()?,
    })
}

fn u64_of(v: &serde_json::Value) -> Option<u64> {
    v.as_str()?.parse().ok()
}

fn etat(t: &Trajectoire, lat0: f64, lon0: f64) -> String {
    let e = t.echantillon();
    let c = t.compteurs;
    let (lat, lon) = t.position(lat0, lon0);
    format!(
        "{:?} {} {} {} {} {} {} {} {} {} {} {} {} {}/{}/{}/{}/{}/{}/{}/{}",
        t.phase(),
        bits(e.t_s),
        bits(e.est_m),
        bits(e.nord_m),
        bits(e.alt_m),
        bits(e.vitesse_m_s),
        e.qualite,
        e.nsats,
        bits(e.hdop),
        bits(lat),
        bits(lon),
        bits(t.ecart_ab_m()),
        bits(t.hauteur_sol_m()),
        c.masques,
        c.coupures,
        c.coupures_reseau,
        c.reconnexions,
        c.arrets,
        c.demi_tours,
        c.changements_canne,
        bits(c.distance_m)
    )
}

fn evs(v: &[Evenement]) -> String {
    v.iter()
        .map(|e| match e {
            Evenement::CoupureReseau { duree_s } => format!("C{}", bits(*duree_s)),
            Evenement::Reconnexion => "R".into(),
            Evenement::FinSession => "F".into(),
        })
        .collect::<Vec<_>>()
        .join(",")
}

/// {scenario, graine, sol, params?, gga_hz?, lat0, lon0, pas: [["a"|"j", bits]…]}
pub fn traj(j: &serde_json::Value) -> Option<String> {
    let s = Scenario::TOUS
        .get(j.get("scenario")?.as_u64()? as usize)
        .copied()?;
    let graine = u64_of(j.get("graine")?)?;
    let sol = f(j, "sol")?;
    let mut t = match j.get("params") {
        Some(p) if !p.is_null() => Trajectoire::avec_parametres(s, parametres(p)?, graine, sol),
        _ => Trajectoire::new(s, graine, sol),
    };
    if let Some(h) = j.get("gga_hz") {
        if !h.is_null() {
            t.imposer_gga_hz(f64_of(h)??);
        }
    }
    let (lat0, lon0) = (f(j, "lat0")?, f(j, "lon0")?);
    let p = t.parametres();
    let mut out = vec![format!(
        "{} {} {} {} {}",
        bits(t.session_s()),
        bits(t.gga_periode_s()),
        bits(t.largeur_passe()),
        p.mavlink,
        etat(&t, lat0, lon0)
    )];
    for step in j.get("pas")?.as_array()? {
        let k = step.get(0)?.as_str()?;
        let x = f64_of(step.get(1)?)??;
        let ev = if k == "a" {
            t.avancer(x)
        } else {
            t.avancer_jusqu_a(x)
        };
        out.push(format!(
            "{} {} {} {}",
            evs(&ev),
            t.fini(),
            bits(t.temps_s()),
            etat(&t, lat0, lon0)
        ));
    }
    Some(out.join(";"))
}

/// Scenario::parse et nom.
pub fn parse(s: &str) -> String {
    match Scenario::parse(s) {
        Some(x) => format!("{} {}", x as usize, x.nom()),
        None => "none".into(),
    }
}

/// {graine, i, n, par_h, dt, a, b} : derivee et n tirages de chaque sorte.
pub fn alea(j: &serde_json::Value) -> Option<String> {
    let graine = u64_of(j.get("graine")?)?;
    let i = u64_of(j.get("i")?)?;
    let n = j.get("n")?.as_u64()?;
    let (par_h, dt, a, b) = (f(j, "par_h")?, f(j, "dt")?, f(j, "a")?, f(j, "b")?);
    let mut r = Alea::new(graine);
    let mut out = vec![Alea::derivee(graine, i).to_string()];
    for _ in 0..n {
        out.push(format!(
            "{} {} {} {} {}",
            r.suivant(),
            bits(r.f64()),
            bits(r.entre((a, b))),
            r.chance(a),
            r.evenement(par_h, dt)
        ));
    }
    Some(out.join(";"))
}
