//! Sonde du retard humide par station (mesure locale, piste A de la note sur le retard humide).
//!
//! `gnss-vrs humide --donnees D --jour AAAA-JJJ --reseau rgp --cible MARS00FRA --debut-h 0
//! --heures 24 --csv SORTIE` rejoue le réseau sans la cible (le cœur du service) et avec elle
//! (la vérité). Sur chaque liaison, les résidus non dispersifs des satellites fixés donnent,
//! par moindres carrés, l'écart de retard humide au zénith entre ses deux bouts ; un ajustement
//! du réseau en tire un retard par station, relatif à la base d'ancrage de la cible.
//! Une ligne par époque : retard de chaque base (cœur sans la cible), retard vrai de la cible
//! (réseau avec la cible), et le triangle et les poids de la cible.
//!
//! Options : `--deplacer AGDE:1800:0.20` (antenne d'une base montée de 0,20 m, 1 800 s après le
//! début), `--sans MICH,TLTG` (stations du réseau laissées de côté), `--atx` (calibrations),
//! `--visees FICHIER` (erreur de la station virtuelle par satellite, avec azimut et élévation).
//! Rapport : `docs/vrs/note-retard-humide.md`.

use std::collections::BTreeMap;
use std::fmt::Write as _;
use std::fs;
use std::path::PathBuf;
use std::process::ExitCode;

use gnss_engine::eph::NavStore;
use gnss_engine::models::{day_of_year, niell_mapping, Geodetic};
use gnss_engine::netrtk::{NetCore, NetEpoch};
use gnss_engine::products::parse_rinex_nav;
use gnss_engine::time::DAY_S;

use crate::geometrie::Plan;
use crate::preuve::{charger_atx, charger_station, coeur_de, lire_sinex, lire_texte, RESEAUX};
use crate::{interpoler, Methode};

pub fn lancer(args: &[String]) -> ExitCode {
    match executer(args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("gnss-vrs humide : {e}");
            ExitCode::from(1)
        }
    }
}

/// La station `nom` (`MARS00FRA`) reste dans le réseau si aucun préfixe de `sans` ne la désigne.
fn garder(nom: &str, sans: &[String]) -> bool {
    !sans.iter().any(|s| nom.get(..s.len()) == Some(s.as_str()))
}

/// Écart de retard humide au zénith le long d'une liaison (b − a, m), et son poids.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct EcartLiaison {
    pub a: usize,
    pub b: usize,
    pub dz_m: f64,
    pub poids: f64,
}

/// Ajuste r = c(système) + dz × m sur les satellites fixés d'une liaison. `None` sous quatre
/// satellites ou si les élévations sont trop proches pour séparer dz de c.
pub fn ecart_zenithal(mesures: &[(u8, f64, f64)]) -> Option<(f64, f64)> {
    if mesures.len() < 4 {
        return None;
    }
    let mut par: BTreeMap<u8, Vec<(f64, f64)>> = BTreeMap::new();
    for (sys, r, m) in mesures {
        if r.is_finite() && m.is_finite() {
            par.entry(*sys).or_default().push((*r, *m));
        }
    }
    let mut srm = 0.0;
    let mut smm = 0.0;
    let mut centres = Vec::new();
    for v in par.values() {
        if v.len() < 2 {
            continue;
        }
        let n = v.len() as f64;
        let mr = v.iter().map(|x| x.0).sum::<f64>() / n;
        let mm = v.iter().map(|x| x.1).sum::<f64>() / n;
        for (r, m) in v {
            srm += (r - mr) * (m - mm);
            smm += (m - mm) * (m - mm);
            centres.push((r - mr, m - mm));
        }
    }
    if smm < 0.5 || centres.len() < 4 {
        return None;
    }
    let dz = srm / smm;
    let ddl = (centres.len() as f64 - par.len() as f64 - 1.0).max(1.0);
    let s2 = centres
        .iter()
        .map(|(r, m)| (r - dz * m).powi(2))
        .sum::<f64>()
        / ddl;
    let sigma_r = s2.sqrt().max(0.003);
    Some((dz, smm / (sigma_r * sigma_r)))
}

/// Écarts zénithaux de toutes les liaisons d'une époque (satellites fermés seulement).
pub fn ecarts(core: &NetCore, ep: &NetEpoch, doy: f64) -> Vec<EcartLiaison> {
    let mut out = Vec::new();
    for l in &ep.links {
        let Some(lien) = core.links.get(l.link) else {
            continue;
        };
        let (Some(sa), Some(sb)) = (core.stations.get(lien.a), core.stations.get(lien.b)) else {
            continue;
        };
        let ga = Geodetic::from_ecef(&sa.marker);
        let gb = Geodetic::from_ecef(&sb.marker);
        let milieu = Geodetic {
            lat: 0.5 * (ga.lat + gb.lat),
            lon: 0.5 * (ga.lon + gb.lon),
            h: 0.5 * (ga.h + gb.h),
        };
        let mesures: Vec<(u8, f64, f64)> = l
            .sats
            .iter()
            .filter(|s| s.closed)
            .map(|s| {
                let (_, mw) = niell_mapping(&milieu, s.el_deg.to_radians(), doy);
                (s.sat.sys as u8, s.nondisp_m, mw)
            })
            .collect();
        if let Some((dz_m, poids)) = ecart_zenithal(&mesures) {
            out.push(EcartLiaison {
                a: lien.a,
                b: lien.b,
                dz_m,
                poids,
            });
        }
    }
    out
}

/// Retard par station, relatif à `jauge` (qui vaut zéro). `None` pour une station sans liaison
/// rattachée à la jauge.
pub fn ajuster(n: usize, liaisons: &[EcartLiaison], jauge: usize) -> Vec<Option<f64>> {
    let mut vu = vec![false; n];
    if jauge < n {
        vu[jauge] = true;
    }
    // Stations rattachées à la jauge par des liaisons.
    let mut change = true;
    while change {
        change = false;
        for l in liaisons {
            if l.a < n && l.b < n && vu[l.a] != vu[l.b] {
                vu[l.a] = true;
                vu[l.b] = true;
                change = true;
            }
        }
    }
    let inconnues: Vec<usize> = (0..n).filter(|i| vu[*i] && *i != jauge).collect();
    let k = inconnues.len();
    let mut out = vec![None; n];
    if jauge < n {
        out[jauge] = Some(0.0);
    }
    if k == 0 {
        return out;
    }
    let rang = |i: usize| inconnues.iter().position(|x| *x == i);
    let mut a = vec![vec![0.0; k + 1]; k];
    for l in liaisons {
        let (ra, rb) = (rang(l.a), rang(l.b));
        if !(vu[l.a] && vu[l.b]) {
            continue;
        }
        // z_b − z_a = dz
        let w = l.poids;
        if let Some(i) = rb {
            a[i][i] += w;
            a[i][k] += w * l.dz_m;
        }
        if let Some(i) = ra {
            a[i][i] += w;
            a[i][k] -= w * l.dz_m;
        }
        if let (Some(i), Some(j)) = (ra, rb) {
            a[i][j] -= w;
            a[j][i] -= w;
        }
    }
    let Some(x) = resoudre(a) else {
        return out;
    };
    for (r, i) in inconnues.iter().enumerate() {
        out[*i] = Some(x[r]);
    }
    out
}

fn resoudre(mut a: Vec<Vec<f64>>) -> Option<Vec<f64>> {
    let k = a.len();
    for c in 0..k {
        let p = (c..k).max_by(|i, j| a[*i][c].abs().total_cmp(&a[*j][c].abs()))?;
        if a[p][c].abs() < 1e-9 {
            return None;
        }
        a.swap(c, p);
        let pivot = a[c].clone();
        for (r, ligne) in a.iter_mut().enumerate() {
            if r != c {
                let f = ligne[c] / pivot[c];
                if f != 0.0 {
                    for (x, y) in ligne.iter_mut().zip(&pivot).skip(c) {
                        *x -= f * y;
                    }
                }
            }
        }
    }
    Some((0..k).map(|i| a[i][k] / a[i][i]).collect())
}

fn executer(args: &[String]) -> Result<(), String> {
    let mut o: BTreeMap<String, String> = BTreeMap::new();
    let mut it = args.iter();
    while let Some(cle) = it.next() {
        let nom = cle
            .strip_prefix("--")
            .ok_or_else(|| format!("option attendue : {cle}"))?;
        let v = it
            .next()
            .ok_or_else(|| format!("--{nom} : valeur manquante"))?;
        o.insert(nom.to_string(), v.clone());
    }
    let requis = |c: &str| o.get(c).cloned().ok_or_else(|| format!("--{c} manquant"));
    let nombre = |c: &str, d: f64| -> Result<f64, String> {
        o.get(c)
            .map(|v| {
                v.parse::<f64>()
                    .map_err(|_| format!("--{c} : nombre attendu"))
            })
            .unwrap_or(Ok(d))
    };
    let donnees = PathBuf::from(requis("donnees")?);
    let jour = donnees.join(requis("jour")?);
    let reseau_nom = o.get("reseau").cloned().unwrap_or_else(|| "rgp".into());
    let reseau = RESEAUX
        .iter()
        .find(|r| r.nom == reseau_nom)
        .ok_or_else(|| format!("réseau inconnu : {reseau_nom}"))?;
    let cible_nom = requis("cible")?;
    let debut = (nombre("debut-h", 0.0)? * 3600.0).round() as i64;
    let fin = debut + (nombre("heures", 24.0)? * 3600.0).round() as i64;
    let sortie = PathBuf::from(requis("csv")?);
    // --deplacer AGDE:1800:0.20,AGDE:5400:-0.20 (secondes après le début, montée en m)
    let mut deplacements: Vec<(String, f64, f64)> = Vec::new();
    if let Some(v) = o.get("deplacer") {
        for part in v.split(',') {
            let c: Vec<&str> = part.split(':').collect();
            if c.len() != 3 {
                return Err(format!("--deplacer : {part}"));
            }
            let a = c[1]
                .parse::<f64>()
                .map_err(|_| format!("--deplacer : {part}"))?;
            let h = c[2]
                .parse::<f64>()
                .map_err(|_| format!("--deplacer : {part}"))?;
            deplacements.push((c[0].to_string(), a, h));
        }
    }

    let atx = charger_atx(
        &o.get("atx")
            .map(PathBuf::from)
            .unwrap_or_else(|| donnees.join("igs20.atx")),
    )?;
    let mut nav = NavStore::default();
    parse_rinex_nav(&lire_texte(&jour.join("nav.rnx"))?, &mut nav)
        .map_err(|e| format!("navigation : {e}"))?;
    let publies = lire_sinex(&lire_texte(&jour.join("rgp.snx"))?)?;
    // --sans PRIE,SCYR : stations du réseau laissées de côté.
    let sans: Vec<String> = o
        .get("sans")
        .map(|v| v.split(',').map(|s| s.trim().to_uppercase()).collect())
        .unwrap_or_default();
    let mut stations = Vec::new();
    for nom in reseau.stations {
        if !garder(nom, &sans) {
            continue;
        }
        stations.push(charger_station(&jour, nom, &publies, &atx)?);
    }
    let ci = stations
        .iter()
        .position(|s| s.nom == cible_nom || s.nom.get(..4) == Some(cible_nom.as_str()))
        .ok_or_else(|| format!("{cible_nom} : absente du réseau"))?;
    let cible = &stations[ci];
    let autres: Vec<&crate::preuve::Station> = stations
        .iter()
        .enumerate()
        .filter(|(k, _)| *k != ci)
        .map(|(_, s)| s)
        .collect();
    let n = autres.len();
    let mut tous = autres.clone();
    tous.push(cible);
    let mut coeur = coeur_de(&autres);
    let mut verite = coeur_de(&tous);
    let marqueurs: Vec<_> = autres.iter().map(|s| s.arp).collect();
    let plan = Plan::du_reseau(&marqueurs).ok_or("plan du réseau")?;
    let coords: Vec<(f64, f64)> = marqueurs.iter().map(|m| plan.projeter(m)).collect();
    let (est, nord) = plan.projeter(&cible.arp);

    let mut texte = String::new();
    texte.push_str("# station,est_m,nord_m,h_m\n");
    for (i, s) in autres.iter().enumerate() {
        let h = Geodetic::from_ecef(&s.arp).h;
        let _ = writeln!(
            texte,
            "# {},{:.1},{:.1},{:.1}",
            s.nom, coords[i].0, coords[i].1, h
        );
    }
    let _ = writeln!(
        texte,
        "# {},{:.1},{:.1},{:.1}",
        cible.nom,
        est,
        nord,
        Geodetic::from_ecef(&cible.arp).h
    );
    texte.push_str("sod,ancre,t0,t1,t2,w0,w1,w2,de_mm,dn_mm,du_mm,ku,n_pos,z_vrai_mm");
    // --visees FICHIER : erreur de la station virtuelle par satellite (interpolée moins vraie).
    let mut visees = o
        .get("visees")
        .map(|_| String::from("sod,sat,az_deg,el_deg,e_mm\n"));
    for s in &autres {
        let _ = write!(texte, ",{}", &s.nom[..4]);
    }
    for s in &tous {
        let _ = write!(texte, ",v_{}", &s.nom[..4]);
    }
    texte.push('\n');
    for (cle, i_cible) in &cible.index {
        let sod = cle.rem_euclid(DAY_S);
        if sod < debut || sod >= fin {
            continue;
        }
        let obs_c = &cible.epochs[*i_cible];
        let depuis = (sod - debut) as f64;
        let deplacees: Vec<Option<gnss_engine::obs::EpochObs>> = autres
            .iter()
            .map(|s| {
                let h: f64 = deplacements
                    .iter()
                    .filter(|(n, a, _)| s.nom.starts_with(n.as_str()) && depuis >= *a)
                    .map(|(_, _, h)| *h)
                    .sum();
                if h == 0.0 {
                    return None;
                }
                let mut e = s.a(*cle)?.clone();
                crate::temoin::deplacer_antenne(&mut e, &s.arp, h, &nav);
                Some(e)
            })
            .collect();
        let bases: Vec<_> = autres
            .iter()
            .enumerate()
            .map(|(i, s)| deplacees[i].as_ref().or_else(|| s.a(*cle)))
            .collect();
        let ep = coeur.process(obs_c.t, &bases, &nav);
        let mut bases_v = bases.clone();
        bases_v.push(Some(obs_c));
        let ep_v = verite.process(obs_c.t, &bases_v, &nav);
        let champ = interpoler(&coeur, &ep, est, nord, &coords, Methode::Lineaire);
        let (Some(ancre), Some(t)) = (champ.ancrage, champ.triangle) else {
            continue;
        };
        if !champ.interieur {
            continue;
        }
        let doy = day_of_year(obs_c.t);
        let z = ajuster(n, &ecarts(&coeur, &ep, doy), ancre);
        let zv = ajuster(n + 1, &ecarts(&verite, &ep_v, doy), ancre);
        let mm = |v: Option<f64>| v.map(|x| format!("{:.1}", x * 1e3)).unwrap_or_default();
        let tri = coeur.triangles[t].stations;
        let reseaux = Reseaux {
            coeur: &coeur,
            verite: &verite,
            ep_v: &ep_v,
            nav: &nav,
        };
        let mut vues = Vec::new();
        let pos = erreur_position(&reseaux, &champ, cible.arp, n, obs_c.t, &mut vues);
        if let Some(v) = visees.as_mut() {
            for x in &vues {
                let _ = writeln!(
                    v,
                    "{sod},{},{:.1},{:.1},{:.1}",
                    x.sat,
                    x.az_deg,
                    x.el_deg,
                    x.e_m * 1e3
                );
            }
        }
        let (de, dn, du, ku, npos) = match pos {
            Some(p) => (
                format!("{:.1}", p.0 * 1e3),
                format!("{:.1}", p.1 * 1e3),
                format!("{:.1}", p.2 * 1e3),
                format!("{:.3}", p.3),
                p.4,
            ),
            None => (
                String::new(),
                String::new(),
                String::new(),
                String::new(),
                0,
            ),
        };
        let _ = write!(
            texte,
            "{sod},{},{},{},{},{:.3},{:.3},{:.3},{de},{dn},{du},{ku},{npos},{}",
            &autres[ancre].nom[..4],
            &autres[tri[0]].nom[..4],
            &autres[tri[1]].nom[..4],
            &autres[tri[2]].nom[..4],
            champ.poids[0],
            champ.poids[1],
            champ.poids[2],
            mm(zv[n])
        );
        for zi in &z {
            let _ = write!(texte, ",{}", mm(*zi));
        }
        for zi in &zv {
            let _ = write!(texte, ",{}", mm(*zi));
        }
        texte.push('\n');
    }
    fs::write(&sortie, texte).map_err(|e| format!("{} : {e}", sortie.display()))?;
    if let (Some(chemin), Some(v)) = (o.get("visees"), visees) {
        fs::write(chemin, v).map_err(|e| format!("{chemin} : {e}"))?;
    }
    Ok(())
}

/// Ce que l'erreur de la station virtuelle (interpolée moins vraie, satellite par satellite)
/// fait à un rover posé sur la cible : décalage est, nord, haut (m) par moindres carrés, avec une
/// horloge par constellation. `ku` : décalage en hauteur pour 1 m de retard humide au zénith.
pub(crate) fn erreur_position(
    r: &Reseaux,
    champ: &crate::Resultat,
    arp: gnss_engine::models::V3,
    cible: usize,
    t: gnss_engine::time::Epoch,
    vues: &mut Vec<Vue>,
) -> Option<(f64, f64, f64, f64, usize)> {
    let Reseaux {
        coeur,
        verite,
        ep_v,
        nav,
    } = *r;
    let ancre = champ.ancrage?;
    let tri = champ.triangle?;
    let (lien, signe) = verite.link_between(ancre, cible)?;
    let liaison = ep_v.links.iter().find(|l| l.link == lien)?;
    let geo = Geodetic::from_ecef(&arp);
    let doy = day_of_year(t);
    let mut lignes: Vec<Visee> = Vec::new();
    for point in &champ.satellites {
        let Some(corr) = liaison.sats.iter().find(|s| s.sat == point.sat && s.closed) else {
            continue;
        };
        let Some((_, pos)) = crate::synthese::visee(nav, point.sat, t, &arp, 0.0) else {
            continue;
        };
        let d_tropo = crate::tropo::ecart_altitude(coeur, tri, champ.poids, &pos, &arp, t);
        let vrai = signe as f64 * (corr.nondisp_m + corr.tropo_model_m);
        let e = point.nondisp_m + d_tropo - vrai;
        let (az, el) = gnss_engine::models::azimuth_elevation(&geo, &arp, &pos);
        if !(el.is_finite() && el > 0.0) {
            continue;
        }
        let (_, mw) = niell_mapping(&geo, el, doy);
        let u = [el.cos() * az.sin(), el.cos() * az.cos(), el.sin()];
        lignes.push((point.sat.sys as u8, e, mw, u));
        vues.push(Vue {
            sat: point.sat.to_string(),
            az_deg: az.to_degrees(),
            el_deg: el.to_degrees(),
            e_m: e,
            visee: (point.sat.sys as u8, e, mw, u),
        });
    }
    decalage(&lignes)
}

/// L'erreur de la station virtuelle sur un satellite, vue de la cible (option `--visees`).
#[derive(Debug, Clone, PartialEq)]
pub(crate) struct Vue {
    pub(crate) sat: String,
    pub(crate) az_deg: f64,
    pub(crate) el_deg: f64,
    pub(crate) e_m: f64,
    /// La même mesure, prête pour [`decalage`].
    pub(crate) visee: Visee,
}

/// Une visée : système, erreur (m), fonction de projection humide, direction (est, nord, haut).
pub(crate) type Visee = (u8, f64, f64, [f64; 3]);

/// Le cœur sans la cible, le réseau avec elle (la vérité), et la navigation.
#[derive(Clone, Copy)]
pub(crate) struct Reseaux<'a> {
    pub(crate) coeur: &'a NetCore,
    pub(crate) verite: &'a NetCore,
    pub(crate) ep_v: &'a NetEpoch,
    pub(crate) nav: &'a NavStore,
}

/// Moindres carrés : décalage est, nord, haut (m) qui explique les erreurs des visées, avec une
/// horloge par constellation, et `ku` (hauteur pour 1 m de retard au zénith). Le décalage est
/// celui de la position calculée, donc de signe opposé à l'erreur portée par la direction.
pub(crate) fn decalage(lignes: &[Visee]) -> Option<(f64, f64, f64, f64, usize)> {
    let systemes: Vec<u8> = {
        let mut v: Vec<u8> = lignes.iter().map(|l| l.0).collect();
        v.sort_unstable();
        v.dedup();
        v
    };
    let k = 3 + systemes.len();
    if lignes.len() < k + 2 {
        return None;
    }
    let resout = |y: &dyn Fn(&Visee) -> f64| -> Option<Vec<f64>> {
        let mut a = vec![vec![0.0; k + 1]; k];
        for l in lignes {
            let mut v = vec![0.0; k];
            v[0] = l.3[0];
            v[1] = l.3[1];
            v[2] = l.3[2];
            let s = systemes.iter().position(|x| *x == l.0)?;
            v[3 + s] = 1.0;
            let yy = y(l);
            for i in 0..k {
                for j in 0..k {
                    a[i][j] += v[i] * v[j];
                }
                a[i][k] += v[i] * yy;
            }
        }
        resoudre(a)
    };
    let x = resout(&|l| l.1)?;
    let m = resout(&|l| l.2)?;
    Some((x[0], x[1], x[2], m[2], lignes.len()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ecart_retrouve_un_retard_zenithal_et_l_ajustement_le_place() {
        // r = 0,2 (horloge) + 0,012 × m, sur six satellites GPS.
        let m = [1.0, 1.2, 1.6, 2.1, 3.0, 4.5];
        let mesures: Vec<(u8, f64, f64)> = m.iter().map(|x| (0, 0.2 + 0.012 * x, *x)).collect();
        let (dz, _) = ecart_zenithal(&mesures).unwrap_or((f64::NAN, 0.0));
        assert!((dz - 0.012).abs() < 1e-9);
        let l = [
            EcartLiaison {
                a: 0,
                b: 1,
                dz_m: 0.012,
                poids: 1.0,
            },
            EcartLiaison {
                a: 1,
                b: 2,
                dz_m: -0.004,
                poids: 1.0,
            },
            EcartLiaison {
                a: 0,
                b: 2,
                dz_m: 0.008,
                poids: 1.0,
            },
        ];
        let z = ajuster(4, &l, 0);
        assert_eq!(z[3], None);
        assert!((z[1].unwrap_or(f64::NAN) - 0.012).abs() < 1e-9);
        assert!((z[2].unwrap_or(f64::NAN) - 0.008).abs() < 1e-9);
    }

    #[test]
    fn decalage_retrouve_la_position_et_le_facteur_du_retard() {
        // Erreur = u · (0,01 ; −0,02 ; 0,03) + horloge par système, sur huit satellites.
        let dirs: [(f64, f64); 8] = [
            (0.0, 80.0),
            (45.0, 50.0),
            (90.0, 30.0),
            (135.0, 15.0),
            (180.0, 60.0),
            (225.0, 25.0),
            (270.0, 40.0),
            (315.0, 12.0),
        ];
        let x = [0.01, -0.02, 0.03];
        let lignes: Vec<Visee> = dirs
            .iter()
            .enumerate()
            .map(|(i, (az, el))| {
                let (az, el) = (az.to_radians(), el.to_radians());
                let u = [el.cos() * az.sin(), el.cos() * az.cos(), el.sin()];
                let sys = (i % 2) as u8;
                let e = u[0] * x[0] + u[1] * x[1] + u[2] * x[2] + 0.1 * f64::from(sys);
                (sys, e, 1.0 / el.sin(), u)
            })
            .collect();
        let d = decalage(&lignes).unwrap_or((f64::NAN, 0.0, 0.0, 0.0, 0));
        assert!((d.0 - 0.01).abs() < 1e-9 && (d.1 + 0.02).abs() < 1e-9);
        assert!((d.2 - 0.03).abs() < 1e-9);
        // Un retard au zénith tire la hauteur vers le bas, de plus de deux fois sa valeur.
        assert!(d.3 < -2.0, "ku = {}", d.3);
        assert_eq!(d.4, 8);
        // Trop peu de satellites : pas de solution.
        assert_eq!(decalage(&lignes[..5]), None);
    }

    #[test]
    fn garder_laisse_de_cote_les_stations_nommees() {
        let sans = vec!["MICH".to_string(), "TLTG00FRA".to_string()];
        assert!(!garder("MICH00FRA", &sans));
        assert!(!garder("TLTG00FRA", &sans));
        assert!(garder("MARS00FRA", &sans));
        assert!(garder("MARS00FRA", &[]));
    }
}
