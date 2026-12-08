//! Biais connu du site d'une station témoin : une carte par direction de satellite, apprise
//! chaque jour sur les jours précédents, retirée de la mesure sans filtre du témoin avant le
//! jugement du biais ([`crate::temoin::Garde::noter_sans_filtre`]).
//!
//! Une base témoin peut porter un défaut qui lui est propre : réflexions autour de l'antenne,
//! centre de phase. C'est le cas de MARS (`docs/vrs/station-temoin.md`, « Biais connu du
//! site ») : vue satellite par satellite, l'erreur de la station virtuelle y dépend de la
//! direction du satellite (azimut, élévation) et se répète chaque jour ; elle vaut environ
//! −25 mm en hauteur sur la journée, mais bien plus pendant une heure selon les satellites
//! visibles. Un décalage constant ne l'enlève pas ; une carte par direction, si.
//!
//! La mesure sans filtre est celle de la sonde `gnss-vrs humide` : à chaque époque, l'erreur de
//! la station virtuelle sur chaque satellite (interpolée moins vraie, la vraie venant d'un cœur
//! qui contient le témoin), puis le décalage de position qu'elle donne à un rover. Le filtre du
//! témoin (celui d'un rover) en range une partie dans son retard troposphérique, plus ou moins
//! selon son histoire : appris sur lui, le biais serait faux un jour sur deux.
//!
//! Règles (décisions du propriétaire du 18/11) :
//! - le calage se demande station par station (`--temoin-biais-site FICHIER`), jamais d'office ;
//! - **réappris chaque jour, jamais figé** : chaque jour fermé (au moins
//!   [`ReglagesSite::min_epoques`] époques mesurées) donne sa carte (moyenne de l'erreur par case
//!   de [`ReglagesSite::case_az_deg`] × [`ReglagesSite::case_el_deg`], horloge retirée par époque
//!   et par constellation) ; la carte connue est la médiane, case par case, des
//!   [`ReglagesSite::jours`] derniers jours appris, dès qu'il y en a [`ReglagesSite::min_jours`] ;
//! - **affiché** : « biais connu du site : … », au démarrage, à chaque jour fermé, dans chaque
//!   alerte du témoin et dans le bilan ;
//! - **ne masque pas un changement brusque** : le jour courant n'entre jamais dans la carte qui
//!   le corrige ; un jour dont la mesure, carte retirée, reste à plus de
//!   [`ReglagesSite::saut_plan_m`] ou [`ReglagesSite::saut_haut_m`] en médiane n'est pas appris
//!   et lève une alerte (il faut une décision pour l'apprendre : effacer l'historique) ; un biais
//!   de site au-delà de [`ReglagesSite::max_plan_m`] ou [`ReglagesSite::max_haut_m`] n'est jamais
//!   retiré ;
//! - tant que la carte n'est pas apprise, le témoin juge comme avant (sur son filtre).
//!
//! L'historique est un fichier CSV : une ligne `jour,…` par jour fermé, et une ligne `case,…`
//! par case de sa carte.

use std::collections::BTreeMap;

use gnss_engine::time::{civil_from_days, days_from_civil, Epoch, DAY_S, GPS_EPOCH_UNIX};

/// Réglages du biais connu du site.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ReglagesSite {
    /// Nombre de jours appris (les plus récents) qui forment la carte connue.
    pub jours: usize,
    /// Jours appris nécessaires avant de retirer quoi que ce soit.
    pub min_jours: usize,
    /// Époques mesurées nécessaires pour qu'un jour compte.
    pub min_epoques: usize,
    /// Taille d'une case de la carte (degrés).
    pub case_az_deg: f64,
    pub case_el_deg: f64,
    /// Mesures nécessaires dans une case, pour un jour.
    pub min_case: usize,
    /// Biais de site (médiane des jours) au-delà duquel rien n'est retiré (m).
    pub max_plan_m: f64,
    pub max_haut_m: f64,
    /// Reste d'un jour, carte retirée, au-delà duquel il n'est pas appris (m).
    pub saut_plan_m: f64,
    pub saut_haut_m: f64,
}

impl Default for ReglagesSite {
    /// Sept jours, trois au moins ; un jour compte à partir de 2 h d'époques à 30 s. Cases de
    /// 15° × 5°, vingt mesures au moins. Jamais plus de 2 cm en plan ni 4 cm en hauteur (sous les
    /// seuils du biais, 3 et 5 cm) ; un jour qui garde plus de 1,5 cm en plan ou 2 cm en hauteur,
    /// carte retirée, est un changement.
    fn default() -> Self {
        ReglagesSite {
            jours: 7,
            min_jours: 3,
            min_epoques: 240,
            case_az_deg: 15.0,
            case_el_deg: 5.0,
            min_case: 20,
            max_plan_m: 0.02,
            max_haut_m: 0.04,
            saut_plan_m: 0.015,
            saut_haut_m: 0.02,
        }
    }
}

/// Case de la carte : rang en azimut, rang en élévation.
pub type Case = (i32, i32);

/// Un jour fermé du témoin.
#[derive(Debug, Clone, PartialEq)]
pub struct JourSite {
    /// Jour (nombre de jours depuis le 1er janvier 1970, temps GPS).
    pub jour: i64,
    pub epoques: usize,
    /// Médiane de la mesure sans filtre brute : est, nord, haut (m).
    pub enu_m: [f64; 3],
    /// Carte du jour : erreur moyenne (m) et nombre de mesures, par case.
    pub carte: BTreeMap<Case, (f64, usize)>,
    /// Le jour entre dans la carte connue (faux : il gardait trop, c'est un changement).
    pub appris: bool,
}

/// Ce que le calage retire, ou pourquoi il ne retire rien.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum EtatSite {
    /// Carte connue, retirée : médiane de `jours` jours, du `premier` au `dernier`. `enu_m` :
    /// médiane de la mesure brute de ces jours (ce que le site fait en moyenne) ; `cases` : cases
    /// de la carte.
    Connu {
        enu_m: [f64; 3],
        cases: usize,
        jours: usize,
        premier: i64,
        dernier: i64,
    },
    /// Pas assez de jours appris : rien n'est retiré, le témoin juge sur son filtre.
    Apprentissage { jours: usize, requis: usize },
    /// Le biais appris dépasse les plafonds : rien n'est retiré, il faut regarder la station.
    TropGrand { enu_m: [f64; 3] },
}

impl EtatSite {
    pub fn connu(&self) -> bool {
        matches!(self, EtatSite::Connu { .. })
    }

    /// Phrase pour les journaux et les alertes.
    pub fn texte(&self) -> String {
        match self {
            EtatSite::Connu {
                enu_m,
                cases,
                jours,
                premier,
                dernier,
            } => format!(
                "biais connu du site : {:+.0} mm en hauteur, {:.0} mm en plan (médiane de {jours} jours, du {} au {}, carte de {cases} directions), retiré de la mesure du témoin",
                enu_m[2] * 1e3,
                enu_m[0].hypot(enu_m[1]) * 1e3,
                aaaa_jjj(*premier),
                aaaa_jjj(*dernier)
            ),
            EtatSite::Apprentissage { jours, requis } => format!(
                "biais du site en apprentissage ({jours} jour(s) appris sur {requis}) : rien n'est retiré"
            ),
            EtatSite::TropGrand { enu_m } => format!(
                "biais du site trop grand pour être retiré ({:+.0} mm en hauteur, {:.0} mm en plan) : à vérifier sur place",
                enu_m[2] * 1e3,
                enu_m[0].hypot(enu_m[1]) * 1e3
            ),
        }
    }
}

/// Le jour fermé et ce qu'il change, pour les journaux.
#[derive(Debug, Clone, PartialEq)]
pub struct Fermeture {
    pub jour: JourSite,
    /// Reste médian du jour, carte retirée (si une carte était connue pendant ce jour).
    pub reste_m: Option<[f64; 3]>,
    /// Le jour gardait trop, carte retirée : changement, à signaler en alerte.
    pub changement: Option<String>,
    /// Le biais connu après ce jour.
    pub etat: EtatSite,
}

/// Une mesure d'un satellite : constellation (lettre), azimut et élévation (degrés), erreur (m).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Mesure {
    pub systeme: char,
    pub az_deg: f64,
    pub el_deg: f64,
    pub e_m: f64,
}

/// Le calage d'un témoin : son historique, sa carte connue et le jour en cours.
#[derive(Debug, Clone)]
pub struct BiaisSite {
    reglages: ReglagesSite,
    historique: Vec<JourSite>,
    carte: BTreeMap<Case, f64>,
    etat: EtatSite,
    jour: Option<i64>,
    brut: Vec<[f64; 3]>,
    reste: Vec<[f64; 3]>,
    cases: BTreeMap<Case, (f64, usize)>,
}

/// Jour d'une époque (jours depuis 1970, temps GPS).
pub fn jour_de(t: Epoch) -> i64 {
    (t.sec + GPS_EPOCH_UNIX).div_euclid(DAY_S)
}

/// `2026-285`.
pub fn aaaa_jjj(jour: i64) -> String {
    let (a, _, _) = civil_from_days(jour);
    format!("{a}-{:03}", jour - days_from_civil(a, 1, 1) + 1)
}

/// `2026-285` → jour depuis 1970.
pub fn lire_jour(s: &str) -> Option<i64> {
    let (a, j) = s.trim().split_once('-')?;
    let a: i64 = a.parse().ok()?;
    let j: i64 = j.parse().ok()?;
    (1..=366)
        .contains(&j)
        .then(|| days_from_civil(a, 1, 1) + j - 1)
}

fn mediane(v: &mut [f64]) -> Option<f64> {
    if v.is_empty() {
        return None;
    }
    v.sort_by(f64::total_cmp);
    let n = v.len();
    Some(if n % 2 == 1 {
        v[n / 2]
    } else {
        0.5 * (v[n / 2 - 1] + v[n / 2])
    })
}

fn mediane_enu(v: &[[f64; 3]]) -> Option<[f64; 3]> {
    let mut r = [0.0; 3];
    for (i, x) in r.iter_mut().enumerate() {
        let mut c: Vec<f64> = v.iter().map(|e| e[i]).collect();
        *x = mediane(&mut c)?;
    }
    Some(r)
}

impl BiaisSite {
    /// Calage avec l'historique déjà connu (jours dans n'importe quel ordre).
    pub fn new(reglages: ReglagesSite, mut historique: Vec<JourSite>) -> Self {
        historique.sort_by_key(|j| j.jour);
        historique.dedup_by_key(|j| j.jour);
        let mut b = BiaisSite {
            reglages,
            historique,
            carte: BTreeMap::new(),
            etat: EtatSite::Apprentissage {
                jours: 0,
                requis: reglages.min_jours.max(1),
            },
            jour: None,
            brut: Vec::new(),
            reste: Vec::new(),
            cases: BTreeMap::new(),
        };
        b.apprendre();
        b
    }

    pub fn etat(&self) -> EtatSite {
        self.etat
    }

    pub fn reglages(&self) -> &ReglagesSite {
        &self.reglages
    }

    pub fn historique(&self) -> &[JourSite] {
        &self.historique
    }

    /// Case d'une direction.
    pub fn case(&self, az_deg: f64, el_deg: f64) -> Case {
        let r = &self.reglages;
        (
            (az_deg.rem_euclid(360.0) / r.case_az_deg.max(1.0)).floor() as i32,
            (el_deg / r.case_el_deg.max(1.0)).floor() as i32,
        )
    }

    /// Recalcule la carte connue à partir des jours appris.
    fn apprendre(&mut self) {
        let r = self.reglages;
        let appris: Vec<&JourSite> = self.historique.iter().filter(|j| j.appris).collect();
        let recents = &appris[appris.len().saturating_sub(r.jours.max(1))..];
        self.carte.clear();
        if recents.len() < r.min_jours.max(1) {
            self.etat = EtatSite::Apprentissage {
                jours: recents.len(),
                requis: r.min_jours.max(1),
            };
            return;
        }
        let v: Vec<[f64; 3]> = recents.iter().map(|j| j.enu_m).collect();
        let Some(enu_m) = mediane_enu(&v) else {
            return;
        };
        if enu_m[0].hypot(enu_m[1]) > r.max_plan_m || enu_m[2].abs() > r.max_haut_m {
            self.etat = EtatSite::TropGrand { enu_m };
            return;
        }
        let mut par_case: BTreeMap<Case, Vec<f64>> = BTreeMap::new();
        for j in recents {
            for (c, (m, n)) in &j.carte {
                if *n >= r.min_case {
                    par_case.entry(*c).or_default().push(*m);
                }
            }
        }
        // Une case vue au moins deux jours.
        for (c, mut v) in par_case {
            if v.len() >= 2 {
                if let Some(m) = mediane(&mut v) {
                    self.carte.insert(c, m);
                }
            }
        }
        self.etat = EtatSite::Connu {
            enu_m,
            cases: self.carte.len(),
            jours: recents.len(),
            premier: recents.first().map_or(0, |j| j.jour),
            dernier: recents.last().map_or(0, |j| j.jour),
        };
    }

    /// L'erreur d'un satellite, carte connue retirée (inchangée sans carte).
    pub fn corriger(&self, m: &Mesure) -> f64 {
        if !self.etat.connu() {
            return m.e_m;
        }
        m.e_m
            - self
                .carte
                .get(&self.case(m.az_deg, m.el_deg))
                .copied()
                .unwrap_or(0.0)
    }

    /// Une époque mesurée : ses satellites (bruts), sa mesure brute et, carte retirée, son
    /// reste. Rend la fermeture du jour précédent, si l'époque en commence un nouveau.
    pub fn noter(
        &mut self,
        t: Epoch,
        mesures: &[Mesure],
        brut: [f64; 3],
        reste: [f64; 3],
    ) -> Option<Fermeture> {
        let jour = jour_de(t);
        let fermeture = match self.jour {
            Some(j) if j != jour => self.fermer(),
            _ => None,
        };
        self.jour = Some(jour);
        self.brut.push(brut);
        if self.etat.connu() {
            self.reste.push(reste);
        }
        // Carte du jour : l'erreur moins la moyenne de sa constellation à cette époque.
        let mut systemes: BTreeMap<char, (f64, usize)> = BTreeMap::new();
        for m in mesures {
            let s = systemes.entry(m.systeme).or_insert((0.0, 0));
            s.0 += m.e_m;
            s.1 += 1;
        }
        for m in mesures {
            let Some(&(somme, n)) = systemes.get(&m.systeme) else {
                continue;
            };
            if n < 3 {
                continue;
            }
            let c = self.case(m.az_deg, m.el_deg);
            let x = self.cases.entry(c).or_insert((0.0, 0));
            x.0 += m.e_m - somme / n as f64;
            x.1 += 1;
        }
        fermeture
    }

    /// Ferme le jour en cours (fin du service ou du jumeau). `None` s'il avait trop peu
    /// d'époques : il n'entre pas dans l'historique.
    pub fn fermer(&mut self) -> Option<Fermeture> {
        let jour = self.jour.take()?;
        let brut = std::mem::take(&mut self.brut);
        let reste = std::mem::take(&mut self.reste);
        let cases = std::mem::take(&mut self.cases);
        let r = self.reglages;
        if brut.len() < r.min_epoques.max(1) {
            return None;
        }
        let enu_m = mediane_enu(&brut)?;
        // Le reste du jour se juge avec la carte qui l'a corrigé, qui ne le contient pas.
        let reste_m = if reste.len() >= r.min_epoques.max(1) {
            mediane_enu(&reste)
        } else {
            None
        };
        let changement = reste_m.and_then(|x| {
            let plan = x[0].hypot(x[1]);
            (plan > r.saut_plan_m || x[2].abs() > r.saut_haut_m).then(|| {
                format!(
                    "le biais du site a changé le {} : il reste {:+.0} mm en hauteur et {:.0} mm en plan une fois le biais connu retiré ; jour non appris, à vérifier",
                    aaaa_jjj(jour),
                    x[2] * 1e3,
                    plan * 1e3
                )
            })
        });
        let carte = cases
            .into_iter()
            .filter(|(_, (_, n))| *n > 0)
            .map(|(c, (s, n))| (c, (s / n as f64, n)))
            .collect();
        let j = JourSite {
            jour,
            epoques: brut.len(),
            enu_m,
            carte,
            appris: changement.is_none(),
        };
        self.historique.retain(|x| x.jour != jour);
        self.historique.push(j.clone());
        self.historique.sort_by_key(|x| x.jour);
        self.apprendre();
        Some(Fermeture {
            jour: j,
            reste_m,
            changement,
            etat: self.etat,
        })
    }
}

/// Lit l'historique. Les lignes illisibles sont ignorées.
pub fn lire_historique(texte: &str) -> Vec<JourSite> {
    let mut jours: BTreeMap<i64, JourSite> = BTreeMap::new();
    let mut cases: Vec<(i64, Case, f64, usize)> = Vec::new();
    for l in texte.lines() {
        let c: Vec<&str> = l.split(',').map(str::trim).collect();
        let mm = |s: &str| s.parse::<f64>().ok().map(|v| v / 1e3);
        match c.as_slice() {
            ["jour", j, n, e, no, h, a] => {
                let (Some(j), Ok(n), Some(e), Some(no), Some(h)) =
                    (lire_jour(j), n.parse::<usize>(), mm(e), mm(no), mm(h))
                else {
                    continue;
                };
                jours.insert(
                    j,
                    JourSite {
                        jour: j,
                        epoques: n,
                        enu_m: [e, no, h],
                        carte: BTreeMap::new(),
                        appris: *a == "1",
                    },
                );
            }
            ["case", j, az, el, m, n] => {
                if let (Some(j), Ok(az), Ok(el), Some(m), Ok(n)) = (
                    lire_jour(j),
                    az.parse::<i32>(),
                    el.parse::<i32>(),
                    mm(m),
                    n.parse::<usize>(),
                ) {
                    cases.push((j, (az, el), m, n));
                }
            }
            _ => {}
        }
    }
    for (j, c, m, n) in cases {
        if let Some(x) = jours.get_mut(&j) {
            x.carte.insert(c, (m, n));
        }
    }
    jours.into_values().collect()
}

/// Écrit l'historique, avec son en-tête.
pub fn ecrire_historique(jours: &[JourSite]) -> String {
    let mut s = String::from(
        "# biais connu du site du témoin : jour,AAAA-JJJ,époques,est_mm,nord_mm,haut_mm,appris ; case,AAAA-JJJ,azimut,élévation,erreur_mm,mesures\n",
    );
    for j in jours {
        let d = aaaa_jjj(j.jour);
        s.push_str(&format!(
            "jour,{d},{},{:.1},{:.1},{:.1},{}\n",
            j.epoques,
            j.enu_m[0] * 1e3,
            j.enu_m[1] * 1e3,
            j.enu_m[2] * 1e3,
            u8::from(j.appris)
        ));
        for ((az, el), (m, n)) in &j.carte {
            s.push_str(&format!("case,{d},{az},{el},{:.1},{n}\n", m * 1e3));
        }
    }
    s
}

#[cfg(test)]
mod tests {
    use super::*;

    const J285: i64 = 20_738; // 2026-285 (12 octobre 2026)

    fn t(jour: i64, s: i64) -> Epoch {
        Epoch::new(jour * DAY_S - GPS_EPOCH_UNIX + s, 0.0)
    }

    /// Un jour appris : carte d'une case à +10 mm (az 0–15°, él. 20–25°), −25 mm en hauteur.
    fn jour(j: i64, haut_mm: f64) -> JourSite {
        let mut carte = BTreeMap::new();
        carte.insert((0, 4), (0.010, 50));
        carte.insert((6, 10), (-0.004, 50));
        JourSite {
            jour: j,
            epoques: 2000,
            enu_m: [0.002, -0.001, haut_mm / 1e3],
            carte,
            appris: true,
        }
    }

    fn mesures(e_haut: f64) -> Vec<Mesure> {
        vec![
            Mesure {
                systeme: 'G',
                az_deg: 5.0,
                el_deg: 22.0,
                e_m: 0.010 + e_haut,
            },
            Mesure {
                systeme: 'G',
                az_deg: 95.0,
                el_deg: 52.0,
                e_m: -0.004 + e_haut,
            },
            Mesure {
                systeme: 'G',
                az_deg: 200.0,
                el_deg: 70.0,
                e_m: e_haut,
            },
        ]
    }

    #[test]
    fn les_jours_et_leur_carte_s_ecrivent_et_se_relisent() {
        assert_eq!(aaaa_jjj(J285), "2026-285");
        assert_eq!(lire_jour("2026-285"), Some(J285));
        assert_eq!(lire_jour("2026-400"), None);
        assert_eq!(jour_de(t(J285, 86_399)), J285);
        assert_eq!(jour_de(t(J285, 86_400)), J285 + 1);
        let h = vec![
            jour(J285, -25.0),
            JourSite {
                appris: false,
                ..jour(J285 + 1, -60.0)
            },
        ];
        let texte = ecrire_historique(&h);
        assert!(
            texte.contains("jour,2026-285,2000,2.0,-1.0,-25.0,1"),
            "{texte}"
        );
        assert!(texte.contains("case,2026-285,0,4,10.0,50"), "{texte}");
        assert_eq!(lire_historique(&texte), h);
    }

    #[test]
    fn la_carte_connue_est_la_mediane_des_derniers_jours_appris() {
        let r = ReglagesSite::default();
        let m = Mesure {
            systeme: 'G',
            az_deg: 5.0,
            el_deg: 22.0,
            e_m: 0.03,
        };
        // Deux jours : en apprentissage, rien n'est retiré.
        let b = BiaisSite::new(r, vec![jour(J285, -25.0), jour(J285 + 1, -30.0)]);
        assert_eq!(
            b.etat(),
            EtatSite::Apprentissage {
                jours: 2,
                requis: 3
            }
        );
        assert_eq!(b.corriger(&m), 0.03);
        // Neuf jours, le dernier non appris : la médiane des sept appris les plus récents.
        let mut h: Vec<JourSite> = (0..9).map(|i| jour(J285 + i, -20.0 - i as f64)).collect();
        h[8].appris = false;
        let b = BiaisSite::new(r, h);
        let EtatSite::Connu {
            enu_m,
            cases,
            jours,
            premier,
            dernier,
        } = b.etat()
        else {
            panic!("{:?}", b.etat());
        };
        assert_eq!((cases, jours, premier, dernier), (2, 7, J285 + 1, J285 + 7));
        assert!((enu_m[2] + 0.024).abs() < 1e-9, "{enu_m:?}");
        // La case (0, 4) retire 10 mm ; une case inconnue ne retire rien.
        assert!((b.corriger(&m) - 0.02).abs() < 1e-12);
        let ailleurs = Mesure { az_deg: 300.0, ..m };
        assert_eq!(b.corriger(&ailleurs), 0.03);
        assert!(b
            .etat()
            .texte()
            .starts_with("biais connu du site : -24 mm en hauteur"));
    }

    #[test]
    fn un_biais_trop_grand_n_est_jamais_retire() {
        let h: Vec<JourSite> = (0..5).map(|i| jour(J285 + i, -45.0)).collect();
        let b = BiaisSite::new(ReglagesSite::default(), h);
        assert!(
            matches!(b.etat(), EtatSite::TropGrand { .. }),
            "{:?}",
            b.etat()
        );
        let m = Mesure {
            systeme: 'G',
            az_deg: 5.0,
            el_deg: 22.0,
            e_m: 0.03,
        };
        assert_eq!(b.corriger(&m), 0.03);
        assert!(b.etat().texte().contains("à vérifier"));
    }

    #[test]
    fn chaque_jour_ferme_donne_sa_carte_et_le_jour_courant_ne_se_corrige_pas_lui_meme() {
        let r = ReglagesSite {
            min_epoques: 10,
            min_case: 5,
            ..ReglagesSite::default()
        };
        let mut b = BiaisSite::new(r, Vec::new());
        // Trois jours d'apprentissage : la carte est vide, rien n'est retiré.
        for d in 0..3 {
            for s in 0..20 {
                let f = b.noter(
                    t(J285 + d, s * 30),
                    &mesures(0.0),
                    [0.0, 0.0, -0.025],
                    [0.0; 3],
                );
                assert!(f.is_none() || d > 0);
                assert!(!b.etat().connu() || d == 3);
            }
        }
        // Le premier époque du quatrième jour ferme le troisième : la carte est connue.
        let f = b.noter(t(J285 + 3, 0), &mesures(0.0), [0.0, 0.0, -0.025], [0.0; 3]);
        let Some(f) = f else {
            panic!("pas de fermeture")
        };
        assert_eq!(f.reste_m, None, "pas de carte pendant ce jour");
        assert!(f.etat.connu(), "{:?}", f.etat);
        // Horloge retirée : la case (0, 4) vaut 10 − 2 = 8 mm.
        let m = Mesure {
            systeme: 'G',
            az_deg: 5.0,
            el_deg: 22.0,
            e_m: 0.0,
        };
        assert!((b.corriger(&m) + 0.008).abs() < 1e-9, "{}", b.corriger(&m));
        assert_eq!(b.historique().len(), 3);
        // Fin du jumeau : le jour en cours n'a qu'une époque, il ne compte pas.
        assert_eq!(b.fermer(), None);
        assert_eq!(b.historique().len(), 3);
    }

    #[test]
    fn un_changement_brusque_n_est_pas_appris_et_reste_visible() {
        let r = ReglagesSite {
            min_epoques: 10,
            ..ReglagesSite::default()
        };
        let mut b = BiaisSite::new(r, (0..7).map(|i| jour(J285 + i, -25.0)).collect());
        let carte_avant = b.corriger(&mesures(0.0)[0]);
        // L'antenne a bougé : il reste −35 mm une fois la carte retirée, dix jours de suite.
        for d in 7..17 {
            for s in 0..20 {
                let _ = b.noter(
                    t(J285 + d, s * 30),
                    &mesures(-0.035),
                    [0.0, 0.0, -0.06],
                    [0.0, 0.0, -0.035],
                );
            }
            let Some(f) = b.fermer() else {
                panic!("jour {d}")
            };
            assert!(!f.jour.appris, "jour {d}");
            assert!(
                f.changement
                    .as_deref()
                    .is_some_and(|x| x.contains("-35 mm")),
                "{f:?}"
            );
        }
        // Rien n'a été appris en silence : la carte et le biais connu n'ont pas bougé.
        assert_eq!(b.corriger(&mesures(0.0)[0]), carte_avant);
        let EtatSite::Connu { enu_m, .. } = b.etat() else {
            panic!()
        };
        assert!((enu_m[2] + 0.025).abs() < 1e-9);
    }
}
