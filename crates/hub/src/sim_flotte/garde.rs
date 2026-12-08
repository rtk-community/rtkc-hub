//! Garde de sécurité des essais de charge : arrête la flotte si la machine (ou le caster
//! surveillé) sature. Lectures de /proc sous Linux ; la logique est séparée des lectures pour
//! être essayée avec de fausses valeurs.

use serde::{Deserialize, Serialize};
use std::collections::VecDeque;

/// Réglages de la garde (section `[garde]` du fichier de flotte, ou options en ligne de commande).
#[derive(Clone, Debug, Deserialize, Serialize, PartialEq)]
#[serde(deny_unknown_fields, default)]
pub struct GardeCfg {
    pub actif: bool,
    /// Arrêt si le processeur de la machine dépasse ce pourcentage…
    pub max_cpu_pct: f64,
    /// … pendant au moins tant de secondes.
    pub fenetre_cpu_s: f64,
    /// Arrêt si la mémoire disponible (MemAvailable) passe sous ce pourcentage.
    pub min_mem_disponible_pct: f64,
    /// Processus surveillé (le caster, par exemple) : par numéro…
    pub cible_pid: Option<u32>,
    /// … ou par nom (`/proc/<pid>/comm`).
    pub cible_nom: Option<String>,
    /// Arrêt si la mémoire du processus surveillé dépasse ce nombre de Mo.
    pub cible_rss_max_mo: Option<f64>,
    /// Arrêt si le processus surveillé dépasse ce pourcentage d'un cœur pendant la fenêtre.
    pub cible_cpu_max_pct: Option<f64>,
    /// Période de lecture (s).
    pub periode_s: f64,
}

impl Default for GardeCfg {
    fn default() -> Self {
        GardeCfg {
            actif: true,
            max_cpu_pct: 85.0,
            fenetre_cpu_s: 30.0,
            min_mem_disponible_pct: 15.0,
            cible_pid: None,
            cible_nom: None,
            cible_rss_max_mo: None,
            cible_cpu_max_pct: None,
            periode_s: 1.0,
        }
    }
}

/// Temps processeur cumulé de la machine (première ligne de /proc/stat), en tics.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct CpuStat {
    pub total: u64,
    pub inactif: u64,
}

pub fn lire_proc_stat(texte: &str) -> Option<CpuStat> {
    let ligne = texte.lines().find(|l| l.starts_with("cpu "))?;
    let v: Vec<u64> = ligne
        .split_whitespace()
        .skip(1)
        .take(8)
        .filter_map(|x| x.parse().ok())
        .collect();
    if v.len() < 4 {
        return None;
    }
    // user nice system idle iowait irq softirq steal
    let inactif = v[3] + v.get(4).copied().unwrap_or(0);
    Some(CpuStat {
        total: v.iter().sum(),
        inactif,
    })
}

/// (MemTotal, MemAvailable) en Kio.
pub fn lire_meminfo(texte: &str) -> Option<(u64, u64)> {
    let champ = |nom: &str| -> Option<u64> {
        texte
            .lines()
            .find(|l| l.starts_with(nom))?
            .split_whitespace()
            .nth(1)?
            .parse()
            .ok()
    };
    Some((champ("MemTotal:")?, champ("MemAvailable:")?))
}

/// utime + stime d'un processus (/proc/<pid>/stat), en tics. Le nom entre parenthèses peut
/// contenir des espaces : on repart de la dernière parenthèse.
pub fn lire_pid_stat(texte: &str) -> Option<u64> {
    let apres = &texte[texte.rfind(')')? + 1..];
    let v: Vec<&str> = apres.split_whitespace().collect();
    // Champ 3 (état) en v[0] ; utime = champ 14, stime = champ 15.
    let utime: u64 = v.get(11)?.parse().ok()?;
    let stime: u64 = v.get(12)?.parse().ok()?;
    Some(utime + stime)
}

/// VmRSS d'un processus (/proc/<pid>/status), en Kio.
pub fn lire_vmrss_kio(texte: &str) -> Option<u64> {
    lire_champ_kio(texte, "VmRSS:")
}

pub fn lire_champ_kio(texte: &str, nom: &str) -> Option<u64> {
    texte
        .lines()
        .find(|l| l.starts_with(nom))?
        .split_whitespace()
        .nth(1)?
        .parse()
        .ok()
}

/// Une lecture brute (contenus de fichiers de /proc), datée.
#[derive(Clone, Debug, Default)]
pub struct Lecture {
    pub t_s: f64,
    pub stat: Option<String>,
    pub meminfo: Option<String>,
    pub cible_stat: Option<String>,
    pub cible_status: Option<String>,
}

/// État de la garde.
#[derive(Clone, Debug)]
pub struct Garde {
    cfg: GardeCfg,
    tics_par_s: f64,
    cpu_prec: Option<CpuStat>,
    cpu_haut_depuis: Option<f64>,
    cible_prec: Option<(f64, u64)>,
    cible_haut_depuis: Option<f64>,
    historique: VecDeque<(f64, f64)>,
    pub cpu_pct: Option<f64>,
    pub mem_disponible_pct: Option<f64>,
    pub cible_rss_mo: Option<f64>,
    pub cible_cpu_pct: Option<f64>,
}

impl Garde {
    pub fn new(cfg: GardeCfg, tics_par_s: f64) -> Self {
        Garde {
            cfg,
            tics_par_s: if tics_par_s > 0.0 { tics_par_s } else { 100.0 },
            cpu_prec: None,
            cpu_haut_depuis: None,
            cible_prec: None,
            cible_haut_depuis: None,
            historique: VecDeque::new(),
            cpu_pct: None,
            mem_disponible_pct: None,
            cible_rss_mo: None,
            cible_cpu_pct: None,
        }
    }

    pub fn cfg(&self) -> &GardeCfg {
        &self.cfg
    }

    /// Processeur moyen de la machine sur la fenêtre glissante (%).
    pub fn cpu_moyen_fenetre(&self) -> Option<f64> {
        if self.historique.is_empty() {
            return None;
        }
        Some(self.historique.iter().map(|x| x.1).sum::<f64>() / self.historique.len() as f64)
    }

    /// Analyse une lecture ; rend la raison de l'arrêt si un seuil est franchi.
    pub fn observer(&mut self, l: &Lecture) -> Option<String> {
        let t = l.t_s;
        if let Some(c) = l.stat.as_deref().and_then(lire_proc_stat) {
            if let Some(p) = self.cpu_prec {
                let dt = c.total.saturating_sub(p.total);
                if dt > 0 {
                    let occupe = dt.saturating_sub(c.inactif.saturating_sub(p.inactif));
                    let pct = 100.0 * occupe as f64 / dt as f64;
                    self.cpu_pct = Some(pct);
                    self.historique.push_back((t, pct));
                    while self
                        .historique
                        .front()
                        .is_some_and(|x| x.0 < t - self.cfg.fenetre_cpu_s)
                    {
                        self.historique.pop_front();
                    }
                    if pct > self.cfg.max_cpu_pct {
                        let depuis = *self.cpu_haut_depuis.get_or_insert(t);
                        if t - depuis >= self.cfg.fenetre_cpu_s {
                            return Some(format!(
                                "arrêt de sécurité : processeur de la machine à {pct:.0} % depuis {:.0} s (seuil {:.0} %)",
                                t - depuis,
                                self.cfg.max_cpu_pct
                            ));
                        }
                    } else {
                        self.cpu_haut_depuis = None;
                    }
                }
            }
            self.cpu_prec = Some(c);
        }
        if let Some((total, dispo)) = l.meminfo.as_deref().and_then(lire_meminfo) {
            if total > 0 {
                let pct = 100.0 * dispo as f64 / total as f64;
                self.mem_disponible_pct = Some(pct);
                if pct < self.cfg.min_mem_disponible_pct {
                    return Some(format!(
                        "arrêt de sécurité : mémoire disponible à {pct:.1} % (plancher {:.0} %)",
                        self.cfg.min_mem_disponible_pct
                    ));
                }
            }
        }
        if let Some(kio) = l.cible_status.as_deref().and_then(lire_vmrss_kio) {
            let mo = kio as f64 / 1024.0;
            self.cible_rss_mo = Some(mo);
            if let Some(max) = self.cfg.cible_rss_max_mo {
                if mo > max {
                    return Some(format!(
                        "arrêt de sécurité : le processus surveillé occupe {mo:.0} Mo (plafond {max:.0} Mo)"
                    ));
                }
            }
        }
        if let Some(tics) = l.cible_stat.as_deref().and_then(lire_pid_stat) {
            if let Some((t0, tics0)) = self.cible_prec {
                if t > t0 {
                    let pct =
                        100.0 * tics.saturating_sub(tics0) as f64 / self.tics_par_s / (t - t0);
                    self.cible_cpu_pct = Some(pct);
                    if let Some(max) = self.cfg.cible_cpu_max_pct {
                        if pct > max {
                            let depuis = *self.cible_haut_depuis.get_or_insert(t);
                            if t - depuis >= self.cfg.fenetre_cpu_s {
                                return Some(format!(
                                    "arrêt de sécurité : le processus surveillé à {pct:.0} % d'un cœur depuis {:.0} s (seuil {max:.0} %)",
                                    t - depuis
                                ));
                            }
                        } else {
                            self.cible_haut_depuis = None;
                        }
                    }
                }
            }
            self.cible_prec = Some((t, tics));
        }
        None
    }
}

/// Lit /proc pour la garde (Linux) ; sur un autre système, la lecture est vide et la garde ne
/// déclenche rien.
pub fn lire_proc(t_s: f64, cible: Option<u32>) -> Lecture {
    let lire = |p: String| std::fs::read_to_string(p).ok();
    Lecture {
        t_s,
        stat: lire("/proc/stat".into()),
        meminfo: lire("/proc/meminfo".into()),
        cible_stat: cible.and_then(|p| lire(format!("/proc/{p}/stat"))),
        cible_status: cible.and_then(|p| lire(format!("/proc/{p}/status"))),
    }
}

/// Cherche un processus par nom (`/proc/<pid>/comm`).
pub fn chercher_pid(nom: &str) -> Option<u32> {
    let rd = std::fs::read_dir("/proc").ok()?;
    let mut trouves: Vec<u32> = rd
        .filter_map(|e| e.ok())
        .filter_map(|e| e.file_name().to_str()?.parse::<u32>().ok())
        .filter(|pid| {
            std::fs::read_to_string(format!("/proc/{pid}/comm"))
                .is_ok_and(|c| c.trim() == nom.trim())
        })
        .collect();
    trouves.sort_unstable();
    trouves.first().copied()
}

/// Tics d'horloge par seconde (`sysconf(_SC_CLK_TCK)`).
pub fn tics_par_s() -> f64 {
    // SAFETY : sysconf ne lit qu'une constante du système, sans pointeur.
    let v = unsafe { libc::sysconf(libc::_SC_CLK_TCK) };
    if v > 0 {
        v as f64
    } else {
        100.0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn stat(occupe: u64, inactif: u64) -> String {
        format!("cpu  {occupe} 0 0 {inactif} 0 0 0 0 0 0\ncpu0 1 2 3 4\nintr 5\n")
    }

    fn meminfo(total: u64, dispo: u64) -> String {
        format!(
            "MemTotal:       {total} kB\nMemFree:          100 kB\nMemAvailable:   {dispo} kB\n"
        )
    }

    fn lecture(t: f64, occupe: u64, inactif: u64) -> Lecture {
        Lecture {
            t_s: t,
            stat: Some(stat(occupe, inactif)),
            meminfo: Some(meminfo(1000, 500)),
            ..Default::default()
        }
    }

    #[test]
    fn lectures_de_proc() {
        assert_eq!(
            lire_proc_stat(&stat(30, 70)),
            Some(CpuStat {
                total: 100,
                inactif: 70
            })
        );
        assert_eq!(lire_meminfo(&meminfo(16, 4)), Some((16, 4)));
        let s = "1234 (mon (caster)) S 1 2 3 4 5 6 7 8 9 10 250 50 0 0 20 0 1 0";
        assert_eq!(lire_pid_stat(s), Some(300));
        assert_eq!(lire_vmrss_kio("Name:\tx\nVmRSS:\t  2048 kB\n"), Some(2048));
        assert_eq!(lire_proc_stat("rien"), None);
    }

    #[test]
    fn processeur_haut_pendant_la_fenetre_arrete() {
        let cfg = GardeCfg {
            fenetre_cpu_s: 30.0,
            max_cpu_pct: 85.0,
            ..Default::default()
        };
        let mut g = Garde::new(cfg, 100.0);
        let (mut occ, mut ina) = (0u64, 0u64);
        assert!(g.observer(&lecture(0.0, occ, ina)).is_none());
        // 20 s à 90 %, puis une seconde à 50 % : la fenêtre repart.
        for t in 1..=20 {
            occ += 90;
            ina += 10;
            assert!(g.observer(&lecture(t as f64, occ, ina)).is_none());
        }
        occ += 50;
        ina += 50;
        assert!(g.observer(&lecture(21.0, occ, ina)).is_none());
        let mut arret = None;
        for t in 22..=60 {
            occ += 95;
            ina += 5;
            if let Some(r) = g.observer(&lecture(t as f64, occ, ina)) {
                arret = Some((t, r));
                break;
            }
        }
        let (t, r) = arret.expect("doit s'arrêter");
        assert_eq!(t, 52, "30 s après le début de la surcharge (22)");
        assert!(r.starts_with("arrêt de sécurité : processeur"), "{r}");
        assert!(g.cpu_moyen_fenetre().is_some_and(|c| c > 90.0));
    }

    #[test]
    fn memoire_basse_arrete_tout_de_suite() {
        let mut g = Garde::new(GardeCfg::default(), 100.0);
        let mut l = lecture(0.0, 0, 0);
        l.meminfo = Some(meminfo(1000, 200));
        assert!(g.observer(&l).is_none());
        l.meminfo = Some(meminfo(1000, 140));
        let r = g.observer(&l).expect("arrêt");
        assert!(r.contains("mémoire disponible à 14.0 %"), "{r}");
    }

    #[test]
    fn processus_surveille_memoire_et_processeur() {
        let cfg = GardeCfg {
            cible_rss_max_mo: Some(100.0),
            cible_cpu_max_pct: Some(150.0),
            fenetre_cpu_s: 5.0,
            ..Default::default()
        };
        let mut g = Garde::new(cfg, 100.0);
        let pid_stat = |tics: u64| format!("9 (caster) R 1 1 1 0 0 0 0 0 0 0 {tics} 0 0 0");
        let mut l = Lecture {
            t_s: 0.0,
            cible_stat: Some(pid_stat(0)),
            cible_status: Some("VmRSS: 51200 kB\n".into()),
            ..Default::default()
        };
        assert!(g.observer(&l).is_none());
        assert_eq!(g.cible_rss_mo, Some(50.0));
        // 2 cœurs pleins (200 tics par seconde) pendant 5 s.
        let mut res = None;
        for t in 1..=10 {
            l.t_s = t as f64;
            l.cible_stat = Some(pid_stat(200 * t));
            if let Some(r) = g.observer(&l) {
                res = Some((t, r));
                break;
            }
        }
        let (t, r) = res.expect("arrêt");
        assert_eq!(t, 6);
        assert!(r.contains("200 % d'un cœur"), "{r}");
        l.cible_status = Some("VmRSS: 204800 kB\n".into());
        let r = g.observer(&l).expect("arrêt mémoire");
        assert!(r.contains("200 Mo"), "{r}");
    }

    #[test]
    fn garde_sans_lecture_ne_fait_rien() {
        let mut g = Garde::new(GardeCfg::default(), 0.0);
        assert!(g.observer(&Lecture::default()).is_none());
    }
}
