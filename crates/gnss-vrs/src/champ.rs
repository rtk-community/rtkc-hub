//! Champ d'erreurs du réseau, par satellite, à partir des corrections déjà fixées par le cœur.

use std::collections::HashMap;

use gnss_engine::netrtk::{LinkEpoch, NetCore, NetEpoch, SatCorrection, Triangle};
use gnss_engine::sat::{Sat, Sys};

use crate::geometrie::{dans_le_triangle, poids_barycentriques, surface_ancree};

/// Façon d'interpoler le champ au point demandé.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Methode {
    /// Coordonnées barycentriques dans un triangle du maillage.
    Lineaire,
    /// Plan des moindres carrés, nul à la base la plus proche du point.
    MoindresCarres,
}

/// Erreur interpolée d'un satellite, par rapport à la base d'ancrage (m).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ErreurPoint {
    pub sat: Sat,
    /// Retard ionosphérique sur la première fréquence du couple retenu par le cœur.
    pub iono_m: f64,
    /// Part non dispersive entière : résidu hors modèle, plus la troposphère du modèle.
    pub nondisp_m: f64,
    /// Écart-type indicatif (m) : propagation des écarts-types de liaison, sans les corrélations.
    pub sigma_iono_m: f64,
    pub sigma_nondisp_m: f64,
}

/// Valeur d'un sommet, relative au premier sommet du triangle (m).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ErreurSommet {
    pub station: usize,
    pub iono_m: f64,
    pub nondisp_m: f64,
    pub sigma_iono_m: f64,
    pub sigma_nondisp_m: f64,
}

/// Erreurs d'un satellite sur les trois sommets d'un triangle. Le premier sommet vaut zéro :
/// c'est l'origine locale. `fermeture_*` est la somme des trois liaisons, moins la constante
/// commune à la constellation (l'origine des entiers de chaque liaison) : nulle si le champ se
/// reboucle.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ErreurTriangle {
    pub sat: Sat,
    pub sommets: [ErreurSommet; 3],
    pub fermeture_iono_m: f64,
    pub fermeture_nondisp_m: f64,
}

/// Résultat d'une interpolation. `interieur` est faux quand le point est hors de tous les
/// triangles (les valeurs sont alors une extrapolation, encore calculée).
#[derive(Debug, Clone, PartialEq)]
pub struct Resultat {
    pub methode: Methode,
    /// Base dont les corrections valent zéro.
    pub ancrage: Option<usize>,
    /// Triangle retenu (le contenant, ou le moins éloigné).
    pub triangle: Option<usize>,
    /// Poids barycentriques de ce triangle, dans l'ordre de ses sommets.
    pub poids: [f64; 3],
    pub interieur: bool,
    pub satellites: Vec<ErreurPoint>,
}

/// Corrections par satellite aux trois sommets, pour les satellites fermés sur les trois liaisons.
pub fn erreurs_triangle(core: &NetCore, epoch: &NetEpoch, triangle: usize) -> Vec<ErreurTriangle> {
    let Some(tri) = core.triangles.get(triangle) else {
        return Vec::new();
    };
    // Chaque liaison compte ses entiers depuis une origine qui lui est propre : autour du
    // triangle, la somme des trois corrections d'un satellite ne vaut donc pas zéro mais une
    // constante, la même pour tous les satellites fermés d'une constellation (des dizaines de
    // mètres quand les récepteurs n'alignent pas leur phase sur leur code). On la retire avant
    // de fondre les deux chemins : fondue avec des poids qui changent d'un satellite à l'autre,
    // elle laissait une erreur de plusieurs centimètres entre satellites.
    let mut brutes: Vec<(Sat, [V; 3])> = Vec::new();
    for sat in satellites_communs(epoch, tri.links) {
        if let Some(d) = directions(epoch, tri, sat) {
            brutes.push((sat, d));
        }
    }
    let mut constantes: HashMap<Sys, (f64, f64)> = HashMap::new();
    for (sat, _) in &brutes {
        if constantes.contains_key(&sat.sys) {
            continue;
        }
        let du_systeme = |f: fn(&V) -> f64| {
            let mut v: Vec<f64> = brutes
                .iter()
                .filter(|(s, _)| s.sys == sat.sys)
                .map(|(_, d)| f(&d[0]) + f(&d[1]) + f(&d[2]))
                .collect();
            mediane(&mut v)
        };
        constantes.insert(sat.sys, (du_systeme(|v| v.iono), du_systeme(|v| v.nondisp)));
    }
    let mut out = Vec::new();
    for (sat, d) in brutes {
        let k = constantes.get(&sat.sys).copied().unwrap_or((0.0, 0.0));
        out.push(une_erreur(tri, sat, d, k));
    }
    out.sort_by_key(|e| e.sat);
    out
}

fn mediane(v: &mut [f64]) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.total_cmp(b));
    let n = v.len();
    if n % 2 == 1 {
        v[n / 2]
    } else {
        0.5 * (v[n / 2 - 1] + v[n / 2])
    }
}

/// Interpole le champ au point (est, nord), dans le même plan que `coords` (une paire par
/// station, le même ordre que `core.stations`).
pub fn interpoler(
    core: &NetCore,
    epoch: &NetEpoch,
    est_m: f64,
    nord_m: f64,
    coords: &[(f64, f64)],
    methode: Methode,
) -> Resultat {
    if coords.len() != core.stations.len()
        || !est_m.is_finite()
        || !nord_m.is_finite()
        || coords.iter().any(|c| !c.0.is_finite() || !c.1.is_finite())
    {
        return vide(methode);
    }
    let p = (est_m, nord_m);
    let choix = choisir_triangle(core, coords, p);
    match methode {
        Methode::Lineaire => lineaire(core, epoch, coords, p, choix),
        Methode::MoindresCarres => surface(core, epoch, coords, p, choix),
    }
}

fn vide(methode: Methode) -> Resultat {
    Resultat {
        methode,
        ancrage: None,
        triangle: None,
        poids: [0.0; 3],
        interieur: false,
        satellites: Vec::new(),
    }
}

struct Choix {
    index: usize,
    poids: [f64; 3],
    interieur: bool,
}

fn choisir_triangle(core: &NetCore, coords: &[(f64, f64)], p: (f64, f64)) -> Option<Choix> {
    let mut dedans: Option<(f64, Choix)> = None;
    let mut dehors: Option<(f64, Choix)> = None;
    for (index, tri) in core.triangles.iter().enumerate() {
        let s = tri.stations;
        if s.iter().any(|i| *i >= coords.len()) {
            continue;
        }
        let Some(poids) = poids_barycentriques(coords[s[0]], coords[s[1]], coords[s[2]], p) else {
            continue;
        };
        let score = poids.iter().copied().fold(f64::MAX, f64::min);
        let choix = Choix {
            index,
            poids,
            interieur: dans_le_triangle(poids),
        };
        let garde = if choix.interieur {
            &mut dedans
        } else {
            &mut dehors
        };
        match garde {
            Some((deja, _)) if score <= *deja => {}
            _ => *garde = Some((score, choix)),
        }
    }
    dedans.or(dehors).map(|(_, c)| c)
}

fn lineaire(
    core: &NetCore,
    epoch: &NetEpoch,
    coords: &[(f64, f64)],
    p: (f64, f64),
    choix: Option<Choix>,
) -> Resultat {
    let Some(choix) = choix else {
        return vide(Methode::Lineaire);
    };
    let stations = core.triangles[choix.index].stations;
    let k = sommet_proche(coords, stations, p);
    let ancrage = stations[k];
    let mut satellites = Vec::new();
    for e in erreurs_triangle(core, epoch, choix.index) {
        let base = e.sommets[k];
        let mut iono = 0.0;
        let mut nondisp = 0.0;
        let mut vi = 0.0;
        let mut vn = 0.0;
        for (i, w) in choix.poids.iter().copied().enumerate() {
            let di = e.sommets[i].iono_m - base.iono_m;
            let dn = e.sommets[i].nondisp_m - base.nondisp_m;
            iono += w * di;
            nondisp += w * dn;
            let (si, sn) = if i == k {
                (0.0, 0.0)
            } else {
                (
                    e.sommets[i].sigma_iono_m.hypot(base.sigma_iono_m),
                    e.sommets[i].sigma_nondisp_m.hypot(base.sigma_nondisp_m),
                )
            };
            vi += w * w * si * si;
            vn += w * w * sn * sn;
        }
        if iono.is_finite() && nondisp.is_finite() {
            satellites.push(ErreurPoint {
                sat: e.sat,
                iono_m: iono,
                nondisp_m: nondisp,
                sigma_iono_m: vi.sqrt(),
                sigma_nondisp_m: vn.sqrt(),
            });
        }
    }
    satellites.sort_by_key(|s| s.sat);
    Resultat {
        methode: Methode::Lineaire,
        ancrage: Some(ancrage),
        triangle: Some(choix.index),
        poids: choix.poids,
        interieur: choix.interieur,
        satellites,
    }
}

struct Mesure {
    est: f64,
    nord: f64,
    iono: f64,
    sigma_iono: f64,
    nondisp: f64,
    sigma_nondisp: f64,
}

fn surface(
    core: &NetCore,
    epoch: &NetEpoch,
    coords: &[(f64, f64)],
    p: (f64, f64),
    choix: Option<Choix>,
) -> Resultat {
    let Some(ancrage) = plus_proche(coords, p) else {
        return vide(Methode::MoindresCarres);
    };
    let ancre = coords[ancrage];
    let mut par: HashMap<Sat, Vec<Mesure>> = HashMap::new();
    for b in core.corrections_from(ancrage, epoch, true) {
        if b.station >= coords.len() {
            continue;
        }
        let (est, nord) = coords[b.station];
        for s in &b.sats {
            let nondisp = s.nondisp_m + s.tropo_model_m;
            if !s.closed || !s.iono_m.is_finite() || !nondisp.is_finite() {
                continue;
            }
            par.entry(s.sat).or_default().push(Mesure {
                est,
                nord,
                iono: s.iono_m,
                sigma_iono: s.sigma_iono_m,
                nondisp,
                sigma_nondisp: s.sigma_nondisp_m,
            });
        }
    }
    let mut clefs: Vec<Sat> = par.keys().copied().collect();
    clefs.sort();
    let mut satellites = Vec::new();
    for sat in clefs {
        let Some(pts) = par.get(&sat) else {
            continue;
        };
        if pts.len() < 2 {
            continue;
        }
        let iono: Vec<(f64, f64, f64, f64)> = pts
            .iter()
            .map(|m| (m.est, m.nord, m.iono, m.sigma_iono))
            .collect();
        let nondisp: Vec<(f64, f64, f64, f64)> = pts
            .iter()
            .map(|m| (m.est, m.nord, m.nondisp, m.sigma_nondisp))
            .collect();
        let (Some(ai), Some(an)) = (
            surface_ancree(ancre, &iono),
            surface_ancree(ancre, &nondisp),
        ) else {
            continue;
        };
        let (iono_m, sigma_iono_m) = ai.predire(p.0 - ancre.0, p.1 - ancre.1);
        let (nondisp_m, sigma_nondisp_m) = an.predire(p.0 - ancre.0, p.1 - ancre.1);
        if iono_m.is_finite() && nondisp_m.is_finite() {
            satellites.push(ErreurPoint {
                sat,
                iono_m,
                nondisp_m,
                sigma_iono_m,
                sigma_nondisp_m,
            });
        }
    }
    let (triangle, poids, interieur) = match choix {
        Some(c) => (Some(c.index), c.poids, c.interieur),
        None => (None, [0.0; 3], false),
    };
    Resultat {
        methode: Methode::MoindresCarres,
        ancrage: Some(ancrage),
        triangle,
        poids,
        interieur,
        satellites,
    }
}

fn plus_proche(coords: &[(f64, f64)], p: (f64, f64)) -> Option<usize> {
    let mut meilleur: Option<(usize, f64)> = None;
    for (i, c) in coords.iter().enumerate() {
        let d = dist2(*c, p);
        if !d.is_finite() {
            continue;
        }
        match meilleur {
            Some((_, deja)) if d >= deja => {}
            _ => meilleur = Some((i, d)),
        }
    }
    meilleur.map(|(i, _)| i)
}

/// Rang local (0, 1 ou 2) du sommet le plus proche du point.
fn sommet_proche(coords: &[(f64, f64)], stations: [usize; 3], p: (f64, f64)) -> usize {
    let mut k = 0;
    let mut meilleur = f64::MAX;
    for (i, s) in stations.iter().enumerate() {
        let d = dist2(coords[*s], p);
        if d < meilleur {
            meilleur = d;
            k = i;
        }
    }
    k
}

fn dist2(a: (f64, f64), b: (f64, f64)) -> f64 {
    let de = a.0 - b.0;
    let dn = a.1 - b.1;
    de * de + dn * dn
}

fn lien(epoch: &NetEpoch, index: usize) -> Option<&LinkEpoch> {
    epoch.links.iter().find(|l| l.link == index)
}

fn satellites_communs(epoch: &NetEpoch, links: [(usize, i8); 3]) -> Vec<Sat> {
    let Some(premiere) = lien(epoch, links[0].0) else {
        return Vec::new();
    };
    let mut out = Vec::new();
    for s in &premiere.sats {
        if !s.closed {
            continue;
        }
        let tous = links.iter().all(|(idx, sign)| {
            (*sign == 1 || *sign == -1)
                && lien(epoch, *idx).is_some_and(|l| {
                    l.sats
                        .iter()
                        .any(|c| c.sat == s.sat && c.closed && valeurs_finies(c))
                })
        });
        if tous {
            out.push(s.sat);
        }
    }
    out
}

fn valeurs_finies(c: &SatCorrection) -> bool {
    c.iono_m.is_finite() && c.nondisp_m.is_finite() && c.tropo_model_m.is_finite()
}

/// Corrections dirigées d'un satellite le long des trois côtés du triangle.
fn directions(epoch: &NetEpoch, tri: &Triangle, sat: Sat) -> Option<[V; 3]> {
    let mut d = [V::nul(); 3];
    for (i, (idx, sign)) in tri.links.iter().copied().enumerate() {
        let c = lien(epoch, idx)?.sats.iter().find(|s| s.sat == sat)?;
        d[i] = dirige(c, sign)?;
    }
    Some(d)
}

/// `constante` : somme des trois côtés commune à la constellation (ionosphère, non dispersif).
fn une_erreur(tri: &Triangle, sat: Sat, d: [V; 3], constante: (f64, f64)) -> ErreurTriangle {
    let v1 = d[0];
    let mut long = ajouter(d[0], d[1]);
    long.iono -= constante.0;
    long.nondisp -= constante.1;
    let v2 = fusion(long, neg(d[2]));
    let brut = [V::nul(), v1, v2];
    let sommets = [
        en_sommet(tri.stations[0], brut[0]),
        en_sommet(tri.stations[1], brut[1]),
        en_sommet(tri.stations[2], brut[2]),
    ];
    ErreurTriangle {
        sat,
        sommets,
        fermeture_iono_m: d[0].iono + d[1].iono + d[2].iono - constante.0,
        fermeture_nondisp_m: d[0].nondisp + d[1].nondisp + d[2].nondisp - constante.1,
    }
}

fn en_sommet(station: usize, v: V) -> ErreurSommet {
    ErreurSommet {
        station,
        iono_m: v.iono,
        nondisp_m: v.nondisp,
        sigma_iono_m: v.si,
        sigma_nondisp_m: v.sn,
    }
}

/// Simple différence dirigée le long d'une arête du triangle (tête moins queue).
#[derive(Clone, Copy)]
struct V {
    iono: f64,
    nondisp: f64,
    si: f64,
    sn: f64,
}

impl V {
    fn nul() -> Self {
        V {
            iono: 0.0,
            nondisp: 0.0,
            si: 0.0,
            sn: 0.0,
        }
    }
}

fn dirige(c: &SatCorrection, sign: i8) -> Option<V> {
    let s = match sign {
        1 => 1.0,
        -1 => -1.0,
        _ => return None,
    };
    if !valeurs_finies(c) {
        return None;
    }
    Some(V {
        iono: s * c.iono_m,
        nondisp: s * (c.nondisp_m + c.tropo_model_m),
        si: c.sigma_iono_m.abs(),
        sn: c.sigma_nondisp_m.abs(),
    })
}

fn ajouter(a: V, b: V) -> V {
    V {
        iono: a.iono + b.iono,
        nondisp: a.nondisp + b.nondisp,
        si: a.si.hypot(b.si),
        sn: a.sn.hypot(b.sn),
    }
}

fn neg(a: V) -> V {
    V {
        iono: -a.iono,
        nondisp: -a.nondisp,
        ..a
    }
}

/// Moyenne des deux chemins vers le troisième sommet, pondérée par l'inverse de la variance.
fn fusion(a: V, b: V) -> V {
    let (iono, si) = fondre(a.iono, a.si, b.iono, b.si);
    let (nondisp, sn) = fondre(a.nondisp, a.sn, b.nondisp, b.sn);
    V {
        iono,
        nondisp,
        si,
        sn,
    }
}

fn fondre(a: f64, sa: f64, b: f64, sb: f64) -> (f64, f64) {
    let wa = 1.0 / sa.abs().max(1e-6).powi(2);
    let wb = 1.0 / sb.abs().max(1e-6).powi(2);
    let v = (wa * a + wb * b) / (wa + wb);
    (v, (1.0 / (wa + wb)).sqrt())
}
