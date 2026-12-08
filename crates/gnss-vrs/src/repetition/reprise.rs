//! Reprise d'une répétition après une coupure de la machine (Docker, Windows, courant).
//!
//! Le moteur ne sait pas enregistrer son état. La reprise le reconstruit donc en rejouant : au
//! redémarrage, les trois programmes (`rejeu`, `reseau`, `mobile`) repartent ensemble du début
//! de la fenêtre, `--rattrapage` fois plus vite, jusqu'au point de reprise ; ils refont les
//! mêmes calculs sur les mêmes données et retrouvent le même état. Passé ce point, l'horloge
//! reprend son rythme et le passage continue.
//!
//! - **Point de reprise** : chaque programme qui tient un journal écrit régulièrement
//!   `point-ROLE.txt` dans `--points` (heure de données atteinte, heure du PC), après avoir
//!   forcé son journal sur le disque. Le point de reprise commun est le plus ancien des points.
//! - **Générations** : `--reprise DOSSIER` (un volume partagé) porte un fichier `generation-N`
//!   par relance. Un programme qui redémarre alors qu'il avait déjà rejoint la génération en
//!   cours en crée une nouvelle (création atomique : un seul gagne) ; les autres la voient,
//!   s'arrêtent avec le code 75 et sont relancés par Docker (`restart: on-failure`). Tous
//!   lisent ainsi la même horloge.
//! - **Journaux** : les lignes déjà écrites sont gardées. Pendant le rattrapage, chaque ligne
//!   recalculée est comparée à la ligne d'origine et comptée (identique ou différente) dans
//!   `rejoue.csv` ; rien n'est réécrit. `reprises.csv` note chaque coupure.

use std::collections::BTreeMap;
use std::fs::{File, OpenOptions};
use std::io::{ErrorKind, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use gnss_engine::time::Epoch;

use super::{heure_du_pc, sod, Horloge, Options};

/// Code de sortie d'un programme qui s'arrête pour rejoindre une nouvelle génération.
const CODE_RELANCE: i32 = 75;

/// Intervalle minimal entre deux points de reprise (secondes du PC).
const PAS_DU_POINT: Duration = Duration::from_secs(5);

pub(crate) struct Reprise {
    role: String,
    /// Dossier des points de reprise et des comptes rendus (celui des sorties).
    points: Option<PathBuf>,
    /// 0 : premier départ. N : N-ième relance après une coupure.
    pub(crate) generation: u32,
    /// Heure du PC au départ de l'horloge de cette génération.
    depart_mur: f64,
    dernier_point: Option<Instant>,
}

impl Reprise {
    /// Lit l'horloge (`--decalage`, `--depart-mur`, `--vitesse`) et, avec `--reprise`, rejoint
    /// la génération en cours ou en crée une nouvelle. Surveille ensuite l'arrivée de la
    /// suivante : le programme s'arrête alors pour être relancé.
    pub(crate) fn rejoindre(o: &Options) -> Result<(Horloge, Self), String> {
        let (horloge, reprise, suivante) = Self::rejoindre_sans_veille(o)?;
        if let Some(suivante) = suivante {
            let role = reprise.role.clone();
            std::thread::spawn(move || loop {
                std::thread::sleep(Duration::from_secs(1));
                if suivante.exists() {
                    eprintln!("{role} : nouvelle génération après une coupure, relance");
                    std::process::exit(CODE_RELANCE);
                }
            });
        }
        Ok((horloge, reprise))
    }

    /// Comme [`Reprise::rejoindre`], sans le fil de surveillance. Rend aussi le chemin du
    /// fichier de la génération suivante.
    fn rejoindre_sans_veille(o: &Options) -> Result<(Horloge, Self, Option<PathBuf>), String> {
        let base = Horloge::nouvelle(o)?;
        let role = o.texte("role").unwrap_or("programme").to_string();
        let points = o.texte("points").map(PathBuf::from);
        let Some(dossier) = o.texte("reprise").map(PathBuf::from) else {
            let reprise = Reprise {
                role,
                points,
                generation: 0,
                depart_mur: heure_du_pc(),
                dernier_point: None,
            };
            return Ok((base, reprise, None));
        };
        let rattrapage = o.nombre("rattrapage", 20.0)?.max(1.0);
        let marge_s = o.nombre("marge-reprise-s", 60.0)?.max(0.0);
        let generation = loop {
            let g = derniere_generation(&dossier)?;
            let marque = dossier.join(format!("generation-{g}.{role}"));
            match OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&marque)
            {
                Ok(_) => break g,
                // Ce rôle avait déjà rejoint cette génération : il vient d'être relancé.
                Err(e) if e.kind() == ErrorKind::AlreadyExists => creer_generation(
                    &dossier,
                    g + 1,
                    &role,
                    points.as_deref(),
                    &base,
                    rattrapage,
                    marge_s,
                )?,
                Err(e) => return Err(format!("{} : {e}", marque.display())),
            }
        };
        let (horloge, depart_mur) = if generation == 0 {
            (base, heure_du_pc())
        } else {
            let chemin = dossier.join(format!("generation-{generation}"));
            let cles = lire_cles(&chemin)?;
            let nombre = |cle: &str| cles.get(cle).and_then(|v| v.parse::<f64>().ok());
            let depart = nombre("depart_mur")
                .ok_or_else(|| format!("{} : depart_mur illisible", chemin.display()))?;
            let fin = nombre("fin_rattrapage").unwrap_or(f64::NEG_INFINITY);
            let vitesse = nombre("rattrapage").unwrap_or(rattrapage);
            eprintln!(
                "{role} : reprise n° {generation} après une coupure, rattrapage {vitesse:.0} fois plus vite jusqu'à {} s du jour",
                if fin.is_finite() {
                    sod(Epoch::from_unix_utc(fin)).to_string()
                } else {
                    "—".into()
                }
            );
            (base.relancee(depart, vitesse, fin), depart)
        };
        let suivante = dossier.join(format!("generation-{}", generation + 1));
        let reprise = Reprise {
            role,
            points,
            generation,
            depart_mur,
            dernier_point: None,
        };
        Ok((horloge, reprise, Some(suivante)))
    }

    /// Ouvre un journal. Au premier départ : fichier neuf avec son en-tête. À une reprise : le
    /// fichier est gardé (une dernière ligne coupée par l'arrêt est retirée) et ses lignes
    /// complètes sont rendues, sans l'en-tête.
    pub(crate) fn journal(
        &self,
        chemin: &str,
        entete: &str,
    ) -> Result<(File, Vec<String>), String> {
        let erreur = |e: std::io::Error| format!("{chemin} : {e}");
        if self.generation > 0 {
            if let Ok(octets) = std::fs::read(chemin) {
                let garde = octets
                    .iter()
                    .rposition(|o| *o == b'\n')
                    .map_or(0, |i| i + 1);
                let texte = String::from_utf8_lossy(&octets[..garde]);
                let mut lignes = texte.lines();
                if lignes.next() == Some(entete) {
                    let anciennes: Vec<String> = lignes.map(str::to_string).collect();
                    let f = OpenOptions::new()
                        .write(true)
                        .open(chemin)
                        .map_err(erreur)?;
                    f.set_len(garde as u64).map_err(erreur)?;
                    drop(f);
                    let f = OpenOptions::new()
                        .append(true)
                        .open(chemin)
                        .map_err(erreur)?;
                    return Ok((f, anciennes));
                }
            }
        }
        let mut f = File::create(chemin).map_err(erreur)?;
        writeln!(f, "{entete}").map_err(erreur)?;
        Ok((f, Vec::new()))
    }

    /// Écrit le point de reprise de ce rôle : l'époque `t` est faite et son journal est sur le
    /// disque. Au plus un point toutes les [`PAS_DU_POINT`].
    pub(crate) fn point(&mut self, t: Epoch, journal: Option<&mut File>) {
        let Some(dossier) = self.points.as_ref() else {
            return;
        };
        if self
            .dernier_point
            .is_some_and(|d| d.elapsed() < PAS_DU_POINT)
        {
            return;
        }
        self.dernier_point = Some(Instant::now());
        if let Some(j) = journal {
            let _ = j.sync_data();
        }
        let texte = format!(
            "sod={}\nsimule={:.3}\nmur={:.3}\ngeneration={}\n",
            sod(t),
            t.to_unix_utc(),
            heure_du_pc(),
            self.generation
        );
        let provisoire = dossier.join(format!("point-{}.tmp", self.role));
        if std::fs::write(&provisoire, texte).is_ok() {
            let _ = std::fs::rename(
                &provisoire,
                dossier.join(format!("point-{}.txt", self.role)),
            );
        }
    }

    /// Note la fin du rattrapage de ce rôle : lignes rejouées, identiques ou non aux lignes
    /// d'origine.
    pub(crate) fn rattrape(&self, rejouees: u64, identiques: u64, differentes: u64) {
        eprintln!(
            "{} : rattrapage fini, {rejouees} lignes rejouées, {identiques} identiques, {differentes} différentes",
            self.role
        );
        let Some(dossier) = self.points.as_ref() else {
            return;
        };
        let maintenant = heure_du_pc();
        ajouter(
            &dossier.join("rejoue.csv"),
            "generation,role,fin_utc,duree_s,lignes_rejouees,identiques,differentes",
            &format!(
                "{},{},{},{:.0},{rejouees},{identiques},{differentes}",
                self.generation,
                self.role,
                iso(maintenant),
                maintenant - self.depart_mur
            ),
        );
    }
}

/// Numéro de la dernière génération créée (0 s'il n'y en a pas).
fn derniere_generation(dossier: &Path) -> Result<u32, String> {
    let liste = std::fs::read_dir(dossier).map_err(|e| format!("{} : {e}", dossier.display()))?;
    Ok(liste
        .filter_map(|e| e.ok())
        .filter_map(|e| {
            e.file_name()
                .to_str()
                .and_then(|n| n.strip_prefix("generation-"))
                .and_then(|n| n.parse::<u32>().ok())
        })
        .max()
        .unwrap_or(0))
}

/// Crée la génération `g` si personne ne l'a encore fait. L'horloge repart `marge_s` plus tard,
/// le temps que tous les conteneurs soient revenus.
fn creer_generation(
    dossier: &Path,
    g: u32,
    role: &str,
    points: Option<&Path>,
    base: &Horloge,
    rattrapage: f64,
    marge_s: f64,
) -> Result<(), String> {
    let maintenant = heure_du_pc();
    // Le point commun est le plus ancien : chaque journal a alors au moins toutes ses lignes
    // jusque-là. Le dernier signe de vie est le point le plus récent.
    let mut fin: Option<f64> = None;
    let mut dernier_signe: Option<f64> = None;
    if let Some(p) = points {
        for entree in std::fs::read_dir(p).into_iter().flatten().flatten() {
            let nom = entree.file_name();
            let Some(nom) = nom.to_str() else { continue };
            if !nom.starts_with("point-") || !nom.ends_with(".txt") {
                continue;
            }
            let Ok(cles) = lire_cles(&entree.path()) else {
                continue;
            };
            let nombre = |cle: &str| cles.get(cle).and_then(|v| v.parse::<f64>().ok());
            if let (Some(simule), Some(mur)) = (nombre("simule"), nombre("mur")) {
                fin = Some(fin.map_or(simule, |f| f.min(simule)));
                dernier_signe = Some(dernier_signe.map_or(mur, |d| d.max(mur)));
            }
        }
    }
    let depart = maintenant + marge_s;
    let mut texte = format!(
        "depart_mur={depart:.3}\nrattrapage={rattrapage}\ncreee_mur={maintenant:.3}\npar={role}\n"
    );
    if let Some(f) = fin {
        texte.push_str(&format!("fin_rattrapage={f:.3}\n"));
    }
    let chemin = dossier.join(format!("generation-{g}"));
    let provisoire = dossier.join(format!("generation-{g}.tmp-{role}"));
    std::fs::write(&provisoire, texte).map_err(|e| format!("{} : {e}", provisoire.display()))?;
    // Un lien échoue si le fichier existe déjà : un seul rôle crée la génération.
    let cree = std::fs::hard_link(&provisoire, &chemin);
    let _ = std::fs::remove_file(&provisoire);
    match cree {
        Ok(()) => {}
        Err(e) if e.kind() == ErrorKind::AlreadyExists => return Ok(()),
        Err(e) => return Err(format!("{} : {e}", chemin.display())),
    }
    eprintln!("{role} : coupure constatée, génération {g} créée");
    if let Some(p) = points {
        let vide = String::new();
        ajouter(
            &p.join("reprises.csv"),
            "generation,constatee_utc,dernier_point_utc,arret_s,reprise_sod,rejoue_s,depart_utc,constatee_par",
            &format!(
                "{g},{},{},{},{},{},{},{role}",
                iso(maintenant),
                dernier_signe.map_or(vide.clone(), iso),
                dernier_signe.map_or(vide.clone(), |d| format!("{:.0}", maintenant - d)),
                fin.map_or(vide.clone(), |f| sod(Epoch::from_unix_utc(f)).to_string()),
                fin.map_or(vide, |f| format!("{:.0}", (f - base.debut_simule()).max(0.0))),
                iso(depart),
            ),
        );
    }
    Ok(())
}

/// Fichier de lignes `cle=valeur`.
fn lire_cles(chemin: &Path) -> Result<BTreeMap<String, String>, String> {
    let texte =
        std::fs::read_to_string(chemin).map_err(|e| format!("{} : {e}", chemin.display()))?;
    Ok(texte
        .lines()
        .filter_map(|l| l.split_once('='))
        .map(|(c, v)| (c.trim().to_string(), v.trim().to_string()))
        .collect())
}

/// Ajoute une ligne à un fichier CSV, avec son en-tête s'il est neuf.
fn ajouter(chemin: &Path, entete: &str, ligne: &str) {
    let neuf = !chemin.is_file();
    let Ok(mut f) = OpenOptions::new().append(true).create(true).open(chemin) else {
        eprintln!("{} : écriture impossible", chemin.display());
        return;
    };
    let texte = if neuf {
        format!("{entete}\n{ligne}\n")
    } else {
        format!("{ligne}\n")
    };
    let _ = f.write_all(texte.as_bytes());
    let _ = f.sync_data();
}

/// Heure UTC lisible d'une heure Unix.
fn iso(unix: f64) -> String {
    let (a, m, j, h, min, s) = Epoch::from_unix_utc(unix).to_utc();
    format!(
        "{a:04}-{m:02}-{j:02}T{h:02}:{min:02}:{:02}Z",
        s.floor() as u32
    )
}

/// Compare deux lignes d'un journal en ignorant les colonnes `ignorees` (les temps mesurés, qui
/// changent d'un passage à l'autre).
pub(crate) fn memes_colonnes(a: &str, b: &str, ignorees: &[usize]) -> bool {
    let (mut ca, mut cb) = (a.split(','), b.split(','));
    let mut i = 0;
    loop {
        match (ca.next(), cb.next()) {
            (None, None) => return true,
            (Some(x), Some(y)) => {
                if x != y && !ignorees.contains(&i) {
                    return false;
                }
            }
            _ => return false,
        }
        i += 1;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn options(paires: &[(&str, &str)]) -> Options {
        let mut args = Vec::new();
        for (c, v) in paires {
            args.push(format!("--{c}"));
            args.push(v.to_string());
        }
        Options::lire(&args).expect("options")
    }

    fn dossier(nom: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("gnss-vrs-reprise-{nom}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).expect("dossier");
        d
    }

    fn rejoindre(d: &Path, role: &str) -> (Horloge, Reprise) {
        let chemin = d.to_str().expect("chemin");
        let o = options(&[
            ("reprise", chemin),
            ("points", chemin),
            ("role", role),
            ("decalage", "1000"),
            ("depart-mur", "5000"),
            ("rattrapage", "20"),
            ("marge-reprise-s", "30"),
        ]);
        let (h, r, _) = Reprise::rejoindre_sans_veille(&o).expect("rejoindre");
        (h, r)
    }

    #[test]
    fn une_relance_cree_une_generation_que_les_autres_rejoignent() {
        let d = dossier("generations");
        // Premier départ : tout le monde est à la génération 0, avec l'horloge du pilote.
        let (h, mut mobile) = rejoindre(&d, "mobile");
        let (_, mut reseau) = rejoindre(&d, "reseau");
        let (_, rejeu) = rejoindre(&d, "rejeu");
        assert_eq!(
            (mobile.generation, reseau.generation, rejeu.generation),
            (0, 0, 0)
        );
        assert!((h.debut_simule() - 4000.0).abs() < 1e-9);
        // Le réseau a fait l'époque 4630, le mobile 4600 : le point commun est 4600.
        reseau.point(Epoch::from_unix_utc(4630.0), None);
        mobile.point(Epoch::from_unix_utc(4600.0), None);
        // Coupure : chacun redémarre. Le premier crée la génération 1, les autres la rejoignent.
        let avant = heure_du_pc();
        let (h1, mobile) = rejoindre(&d, "mobile");
        let (h2, reseau) = rejoindre(&d, "reseau");
        let (_, rejeu) = rejoindre(&d, "rejeu");
        assert_eq!(
            (mobile.generation, reseau.generation, rejeu.generation),
            (1, 1, 1)
        );
        assert!(d.join("generation-1").is_file() && !d.join("generation-2").exists());
        // Même horloge pour tous : elle repart du début de la fenêtre 30 s plus tard, rattrape
        // 600 s de données en 30 s, puis reprend le rythme normal.
        let depart = mobile.depart_mur;
        assert!(depart > avant + 29.9 && depart < avant + 40.0);
        assert!((reseau.depart_mur - depart).abs() < 1e-9);
        for h in [h1, h2] {
            assert!((h.debut_simule() - 4000.0).abs() < 1e-6);
            assert!((h.simule(depart + 15.0) - 4300.0).abs() < 1e-6);
            assert!((h.simule(depart + 40.0) - 4610.0).abs() < 1e-6);
        }
        // La coupure est notée, avec le point de reprise (4600 s) et ce qui est rejoué (600 s).
        let note = std::fs::read_to_string(d.join("reprises.csv")).expect("reprises.csv");
        let ligne: Vec<&str> = note.lines().nth(1).expect("une ligne").split(',').collect();
        assert_eq!(
            (ligne[0], ligne[4], ligne[5], ligne[7]),
            ("1", "4600", "600", "mobile")
        );
        // Une seconde coupure crée la génération 2.
        let (_, reseau) = rejoindre(&d, "reseau");
        assert_eq!(reseau.generation, 2);
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn le_journal_est_garde_a_la_reprise_sans_sa_ligne_coupee() {
        let d = dossier("journal");
        let chemin = d.join("j.csv");
        let chemin = chemin.to_str().expect("chemin");
        let (_, r) = rejoindre(&d, "mobile");
        let (mut f, anciennes) = r.journal(chemin, "sod,etat").expect("journal");
        assert!(anciennes.is_empty());
        write!(f, "10,fixe\n40,fixe\n70,flot").expect("écriture");
        drop(f);
        let (_, r) = rejoindre(&d, "mobile");
        let (mut f, anciennes) = r.journal(chemin, "sod,etat").expect("journal");
        assert_eq!(anciennes, vec!["10,fixe", "40,fixe"]);
        writeln!(f, "70,flottant").expect("écriture");
        drop(f);
        let texte = std::fs::read_to_string(chemin).expect("lecture");
        assert_eq!(texte, "sod,etat\n10,fixe\n40,fixe\n70,flottant\n");
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn les_temps_mesures_ne_comptent_pas_dans_la_comparaison() {
        assert!(memes_colonnes("fixe,0.412,7,12.0", "fixe,3.9,7,12.0", &[1]));
        assert!(!memes_colonnes(
            "fixe,0.412,7,12.0",
            "flottant,0.412,7,12.0",
            &[1]
        ));
        assert!(!memes_colonnes("fixe,0.412,7", "fixe,0.412,7,12.0", &[1]));
    }
}
