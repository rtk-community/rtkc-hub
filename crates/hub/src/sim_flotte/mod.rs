//! Flotte de rovers simulés (`gnss-sim flotte <fichier>`) : des dizaines à 10 000 clients
//! NTRIP qui se comportent comme de vrais métiers (scénarios de [`crate::sim_scenarios`]), pour
//! éprouver un caster de **test** : connexions, GGA, choix NEAR/VBS et bascules de base,
//! reconnexions, âge des corrections.
//!
//! Conception pour 10 000 rovers : une tâche tokio par rover, sans fil d'exécution dédié ; un
//! client NTRIP allégé (tampon de 1 Kio, décodage des seuls en-têtes RTCM) ; montée en charge
//! au débit réglé ; minuteries GGA déphasées ; contrôle de la limite de descripteurs ;
//! rapport agrégé (centiles), détail par rover facultatif écrit au fil de l'eau ; garde de
//! sécurité qui arrête tout si la machine ou le caster surveillé sature.
//!
//! Aucun calcul RTK : la qualité annoncée dans les GGA est synthétique.

#[cfg(test)]
mod essais;

pub mod client;
pub mod faux_caster;
pub mod garde;
pub mod rapport;

use crate::sim_scenarios::{Alea, Evenement, Scenario, Trajectoire};
use anyhow::{anyhow, bail, Context};
use garde::{Garde, GardeCfg};
use gnss_codec::nmea::{build_gga_full, GgaFields};
use gnss_codec::time::{gps_tow_ms, now_unix_ms};
use rapport::{
    Agregat, Descripteurs, HistoAtomique, PalierRapport, Rapport, RoverRapport, Simulateur,
    StatsRover,
};
use serde::Deserialize;
use std::collections::BTreeMap;
use std::io::Write;
use std::path::Path;
use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::sync::{mpsc, watch, Semaphore};

/// Code de sortie de `gnss-sim flotte` après un arrêt de sécurité.
pub const CODE_ARRET_SECURITE: i32 = 3;
/// Nombre maximal de rovers d'une flotte.
pub const MAX_ROVERS: usize = 100_000;
/// Au-delà de ce nombre de rovers, un caster qui n'est pas local demande l'accord du propriétaire.
pub const MAX_ROVERS_SANS_ACCORD: usize = 50;

fn defaut_utilisateur() -> String {
    "centipede".into()
}
fn un_usize() -> usize {
    1
}
fn cent() -> f64 {
    100.0
}

/// Caster visé.
#[derive(Clone, Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct CasterCfg {
    pub hote: String,
    pub port: u16,
    #[serde(default = "defaut_utilisateur")]
    pub utilisateur: String,
    #[serde(default = "defaut_utilisateur")]
    pub mot_de_passe: String,
    /// NTRIP 1 (`ICY 200`) au lieu de NTRIP 2.
    #[serde(default)]
    pub ntrip1: bool,
    /// User-Agent imposé (sinon `NTRIP gnss-sim-flotte/…`).
    #[serde(default)]
    pub agent: Option<String>,
}

/// Réglages communs de la flotte.
#[derive(Clone, Debug, Deserialize)]
#[serde(deny_unknown_fields, default)]
pub struct ReglagesFlotte {
    pub graine: u64,
    /// Temps accéléré : 10 = dix secondes simulées par seconde réelle (trajectoires, GGA,
    /// coupures). Les corrections du caster, elles, restent au rythme réel.
    pub echelle_temps: f64,
    /// Plafond de la durée d'une séance (secondes simulées).
    pub duree_max_s: Option<f64>,
    /// Montée en charge : nouvelles connexions par seconde (réelle).
    pub connexions_par_s: f64,
    /// Rovers connectés en même temps au plus (défaut : tous).
    pub concurrence_max: Option<usize>,
    /// Paliers de charge (nombre de rovers), tenus chacun `palier_duree_s` secondes réelles.
    pub paliers: Vec<usize>,
    pub palier_duree_s: f64,
    /// Préfixe des fichiers de rapport (`<préfixe>.json` et `<préfixe>.md`).
    pub rapport: Option<String>,
    /// Fichier du détail par rover (une ligne JSON par rover), facultatif.
    pub detail: Option<String>,
    /// Attente avant de se reconnecter après une erreur (secondes simulées).
    pub reconnexion_s: f64,
    /// Silence du caster toléré avant de raccrocher (secondes réelles).
    pub silence_s: f64,
    /// Délai de connexion et d'en-tête (secondes réelles).
    pub delai_connexion_s: f64,
}

impl Default for ReglagesFlotte {
    fn default() -> Self {
        ReglagesFlotte {
            graine: 1,
            echelle_temps: 1.0,
            duree_max_s: None,
            connexions_par_s: 50.0,
            concurrence_max: None,
            paliers: Vec::new(),
            palier_duree_s: 300.0,
            rapport: None,
            detail: None,
            reconnexion_s: 5.0,
            silence_s: 30.0,
            delai_connexion_s: 10.0,
        }
    }
}

/// Groupe de rovers d'un même scénario.
#[derive(Clone, Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Groupe {
    #[serde(default)]
    pub nom: Option<String>,
    pub scenario: String,
    #[serde(default = "un_usize")]
    pub nombre: usize,
    /// Centre de la zone de départ [lat, lon].
    pub centre: [f64; 2],
    /// Rayon de la zone de départ (km).
    #[serde(default)]
    pub rayon_km: f64,
    /// Point de montage : `NEAR`, `VBS` ou une base.
    pub montage: String,
    #[serde(default)]
    pub utilisateur: Option<String>,
    #[serde(default)]
    pub mot_de_passe: Option<String>,
    #[serde(default)]
    pub graine: Option<u64>,
    /// Départ du groupe (secondes réelles après le lancement), puis étalement aléatoire.
    #[serde(default)]
    pub decalage_s: f64,
    #[serde(default)]
    pub etalement_s: f64,
    /// Cadence GGA imposée (Hz), par exemple 5 ou 10 pour un autoguidage.
    #[serde(default)]
    pub gga_hz: Option<f64>,
    /// Altitude du sol (m).
    #[serde(default = "cent")]
    pub sol_m: f64,
}

/// Fichier de flotte complet.
#[derive(Clone, Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct FichierFlotte {
    pub caster: CasterCfg,
    #[serde(default)]
    pub flotte: ReglagesFlotte,
    #[serde(default)]
    pub garde: GardeCfg,
    #[serde(rename = "groupe", default)]
    pub groupes: Vec<Groupe>,
}

/// Le caster est-il sur la machine ou sur un réseau privé (banc de test) ?
pub fn hote_local(h: &str) -> bool {
    let h = h.trim().trim_start_matches('[').trim_end_matches(']');
    if h == "localhost" || h == "::1" || !h.contains('.') && !h.contains(':') {
        // Nom sans point : service Docker (« caster ») ou machine du réseau local.
        return true;
    }
    match h.parse::<std::net::Ipv4Addr>() {
        Ok(ip) => ip.is_loopback() || ip.is_private(),
        Err(_) => false,
    }
}

/// Caster qui n'appartient pas au propriétaire : jamais visé.
pub fn hote_interdit(h: &str) -> bool {
    let h = h.trim().trim_end_matches('.').to_ascii_lowercase();
    h == "crtk.net" || h.ends_with(".crtk.net")
}

impl FichierFlotte {
    pub fn depuis_toml(s: &str) -> anyhow::Result<Self> {
        toml::from_str(s).context("fichier de flotte TOML illisible")
    }

    pub fn depuis_json(s: &str) -> anyhow::Result<Self> {
        serde_json::from_str(s).context("fichier de flotte JSON illisible")
    }

    pub fn lire(chemin: &Path) -> anyhow::Result<Self> {
        let s = std::fs::read_to_string(chemin)
            .with_context(|| format!("lecture de {}", chemin.display()))?;
        if chemin.extension().is_some_and(|e| e == "json") {
            Self::depuis_json(&s)
        } else {
            Self::depuis_toml(&s)
        }
    }

    pub fn nombre_rovers(&self) -> usize {
        self.groupes.iter().map(|g| g.nombre).sum()
    }

    /// Contrôle du fichier. `accord` : le propriétaire a donné son accord pour un caster qui
    /// n'est pas local.
    pub fn valider(&self, accord: bool) -> anyhow::Result<()> {
        if hote_interdit(&self.caster.hote) {
            bail!("caster refusé : {} n'appartient pas au propriétaire, la flotte ne s'y connecte jamais", self.caster.hote);
        }
        let n = self.nombre_rovers();
        if n == 0 {
            bail!("aucun rover : ajoutez au moins un [[groupe]]");
        }
        if n > MAX_ROVERS {
            bail!("{n} rovers : au plus {MAX_ROVERS}");
        }
        if !hote_local(&self.caster.hote) && n > MAX_ROVERS_SANS_ACCORD && !accord {
            bail!(
                "{n} rovers vers {} : c'est un essai de charge sur un caster qui n'est pas local ; \
                 il faut l'accord explicite du propriétaire (option --accord-proprietaire)",
                self.caster.hote
            );
        }
        let f = &self.flotte;
        if !(f.echelle_temps.is_finite() && f.echelle_temps > 0.0 && f.echelle_temps <= 10_000.0) {
            bail!("echelle_temps doit être dans ]0, 10 000]");
        }
        if !(f.connexions_par_s.is_finite() && f.connexions_par_s > 0.0) {
            bail!("connexions_par_s doit être positif");
        }
        if f.concurrence_max == Some(0) {
            bail!("concurrence_max doit être positif");
        }
        for g in &self.groupes {
            if Scenario::parse(&g.scenario).is_none() {
                let noms: Vec<&str> = Scenario::TOUS.iter().map(|s| s.nom()).collect();
                bail!(
                    "scénario inconnu : {} (connus : {})",
                    g.scenario,
                    noms.join(", ")
                );
            }
            if !(-90.0..=90.0).contains(&g.centre[0]) || !(-180.0..=180.0).contains(&g.centre[1]) {
                bail!("centre hors limites : {:?}", g.centre);
            }
            if !(g.rayon_km.is_finite() && g.rayon_km >= 0.0) {
                bail!("rayon_km invalide");
            }
            if g.montage.is_empty() || g.montage.bytes().any(|b| b <= 0x20 || b == 0x7f) {
                bail!("point de montage invalide : {:?}", g.montage);
            }
        }
        Ok(())
    }

    /// Applique les options de la ligne de commande ; rend `true` si `--accord-proprietaire`.
    pub fn appliquer_options(&mut self, args: &[String]) -> anyhow::Result<bool> {
        let mut accord = false;
        let mut i = 0;
        while i < args.len() {
            let a = args[i].as_str();
            let val = |i: usize| -> anyhow::Result<&str> {
                args.get(i + 1)
                    .map(|s| s.as_str())
                    .ok_or_else(|| anyhow!("{a} attend une valeur"))
            };
            let nombre = |i: usize| -> anyhow::Result<f64> {
                val(i)?
                    .parse::<f64>()
                    .map_err(|_| anyhow!("{a} attend un nombre"))
            };
            let mut pris = 2;
            match a {
                "--max-cpu" => self.garde.max_cpu_pct = nombre(i)?,
                "--fenetre-cpu" => self.garde.fenetre_cpu_s = nombre(i)?,
                "--max-mem" => self.garde.min_mem_disponible_pct = nombre(i)?,
                "--cible-pid" => {
                    self.garde.cible_pid = Some(
                        val(i)?
                            .parse()
                            .map_err(|_| anyhow!("--cible-pid : numéro attendu"))?,
                    )
                }
                "--cible-nom" => self.garde.cible_nom = Some(val(i)?.to_string()),
                "--cible-rss-max-mo" => self.garde.cible_rss_max_mo = Some(nombre(i)?),
                "--cible-cpu-max" => self.garde.cible_cpu_max_pct = Some(nombre(i)?),
                "--echelle" => self.flotte.echelle_temps = nombre(i)?,
                "--duree-max" => self.flotte.duree_max_s = Some(nombre(i)?),
                "--rapport" => self.flotte.rapport = Some(val(i)?.to_string()),
                "--detail" => self.flotte.detail = Some(val(i)?.to_string()),
                "--connexions-par-s" => self.flotte.connexions_par_s = nombre(i)?,
                "--sans-garde" => {
                    self.garde.actif = false;
                    pris = 1;
                }
                "--accord-proprietaire" => {
                    accord = true;
                    pris = 1;
                }
                _ => bail!("option inconnue : {a}"),
            }
            i += pris;
        }
        Ok(accord)
    }
}

/// `rlim_t` vaut u64 sur les Linux 64 bits, u32 sur les 32 bits.
fn en_u64<T: TryInto<u64>>(v: T) -> u64 {
    v.try_into().unwrap_or(u64::MAX)
}

/// Limite de descripteurs : relevée jusqu'à la limite dure si besoin ; erreur claire si la
/// flotte ne tient pas.
pub fn verifier_descripteurs(besoin: u64) -> Result<Descripteurs, String> {
    let mut rl = libc::rlimit {
        rlim_cur: 0,
        rlim_max: 0,
    };
    // SAFETY : getrlimit remplit la structure passée, qui vit sur la pile.
    if unsafe { libc::getrlimit(libc::RLIMIT_NOFILE, &mut rl) } != 0 {
        return Err("lecture de la limite de descripteurs (RLIMIT_NOFILE) impossible".into());
    }
    let avant = en_u64(rl.rlim_cur);
    if en_u64(rl.rlim_cur) < besoin && rl.rlim_cur < rl.rlim_max {
        let nouveau = libc::rlimit {
            rlim_cur: rl.rlim_max,
            rlim_max: rl.rlim_max,
        };
        // SAFETY : setrlimit lit la structure passée ; on ne relève que la limite souple.
        if unsafe { libc::setrlimit(libc::RLIMIT_NOFILE, &nouveau) } == 0 {
            rl.rlim_cur = rl.rlim_max;
        }
    }
    let d = Descripteurs {
        souple_avant: avant,
        souple: en_u64(rl.rlim_cur),
        dur: en_u64(rl.rlim_max),
        besoin,
    };
    if d.souple < besoin {
        return Err(format!(
            "la flotte demande {besoin} descripteurs de fichier, la limite est {} (dure : {}). \
             Réduisez le nombre de rovers ou concurrence_max, ou relevez la limite \
             (ulimit -n {besoin}, LimitNOFILE= pour un service systemd).",
            d.souple, d.dur
        ));
    }
    Ok(d)
}

/// Mémoire du processus (VmRSS, VmHWM) en Mo et temps processeur (s), lus dans /proc/self.
fn mesure_soi() -> (Option<f64>, Option<f64>, Option<f64>) {
    let status = std::fs::read_to_string("/proc/self/status").ok();
    let rss = status
        .as_deref()
        .and_then(|s| garde::lire_champ_kio(s, "VmRSS:"))
        .map(|k| k as f64 / 1024.0);
    let hwm = status
        .as_deref()
        .and_then(|s| garde::lire_champ_kio(s, "VmHWM:"))
        .map(|k| k as f64 / 1024.0);
    let cpu = std::fs::read_to_string("/proc/self/stat")
        .ok()
        .as_deref()
        .and_then(garde::lire_pid_stat)
        .map(|t| t as f64 / garde::tics_par_s());
    (rss, hwm, cpu)
}

/// Rover prévu.
#[derive(Clone, Copy, Debug)]
struct Plan {
    id: u32,
    groupe: usize,
    scenario: Scenario,
    lat0: f64,
    lon0: f64,
    graine: u64,
    depart_s: f64,
}

fn planifier(f: &FichierFlotte) -> Vec<Plan> {
    let mut v = Vec::with_capacity(f.nombre_rovers());
    let mut id = 0u32;
    for (gi, g) in f.groupes.iter().enumerate() {
        let Some(scenario) = Scenario::parse(&g.scenario) else {
            continue;
        };
        let graine_g = g
            .graine
            .unwrap_or_else(|| Alea::derivee(f.flotte.graine, 1_000_003 * gi as u64 + 17));
        for k in 0..g.nombre {
            let graine = Alea::derivee(graine_g, k as u64);
            let mut a = Alea::new(graine ^ 0x5EED);
            let r = g.rayon_km * 1000.0 * a.f64().sqrt();
            let ang = a.f64() * 2.0 * std::f64::consts::PI;
            let (de, dn) = (r * ang.sin(), r * ang.cos());
            let lat0 = (g.centre[0] + dn / 111_195.0).clamp(-89.9, 89.9);
            let c = lat0.to_radians().cos().abs().max(0.01);
            let lon0 = g.centre[1] + de / (111_195.0 * c);
            v.push(Plan {
                id,
                groupe: gi,
                scenario,
                lat0,
                lon0,
                graine,
                depart_s: g.decalage_s.max(0.0) + a.f64() * g.etalement_s.max(0.0),
            });
            id += 1;
        }
    }
    v.sort_by(|a, b| a.depart_s.total_cmp(&b.depart_s).then(a.id.cmp(&b.id)));
    v
}

#[derive(Default)]
struct MesuresPalier {
    connexion: HistoAtomique,
    premier: HistoAtomique,
    age: HistoAtomique,
    erreurs: AtomicU64,
}

/// Mesures partagées (atomiques), pour les paliers et la garde.
struct Mesures {
    palier: AtomicUsize,
    paliers: Vec<MesuresPalier>,
    actifs: AtomicUsize,
    actifs_max: AtomicUsize,
    /// Rovers connectés au moment où l'arrêt est décidé (capacité mesurée).
    actifs_a_l_arret: AtomicUsize,
    octets: AtomicU64,
}

impl Mesures {
    fn courant(&self) -> &MesuresPalier {
        let i = self.palier.load(Ordering::Relaxed);
        &self.paliers[i.min(self.paliers.len().saturating_sub(1))]
    }
}

fn noter_arret(m: &Mesures) {
    let n = m.actifs.load(Ordering::Relaxed);
    let _ =
        m.actifs_a_l_arret
            .compare_exchange(usize::MAX, n, Ordering::Relaxed, Ordering::Relaxed);
}

struct Actif<'a>(&'a Mesures);
impl<'a> Actif<'a> {
    fn new(m: &'a Mesures) -> Self {
        let n = m.actifs.fetch_add(1, Ordering::Relaxed) + 1;
        m.actifs_max.fetch_max(n, Ordering::Relaxed);
        Actif(m)
    }
}
impl Drop for Actif<'_> {
    fn drop(&mut self) {
        self.0.actifs.fetch_sub(1, Ordering::Relaxed);
    }
}

struct GroupeResolu {
    nom: String,
    montage: String,
    utilisateur: String,
    mot_de_passe: String,
    gga_hz: Option<f64>,
    sol_m: f64,
}

struct Contexte {
    hote: String,
    port: u16,
    ntrip1: bool,
    agent: Option<String>,
    echelle: f64,
    duree_max_s: f64,
    reconnexion_s: f64,
    silence: Duration,
    delai: Duration,
    sessions_illimitees: bool,
    groupes: Vec<GroupeResolu>,
    mesures: Mesures,
}

fn gga(traj: &Trajectoire, p: &Plan) -> String {
    let e = traj.echantillon();
    let (lat, lon) = traj.position(p.lat0, p.lon0);
    let now = horodate::Horodate::now();
    build_gga_full(&GgaFields {
        lat,
        lon,
        alt_m: e.alt_m,
        utc_hms: (
            now.hour(),
            now.minute(),
            now.second() as f64 + now.nanosecond() as f64 / 1e9,
        ),
        // Dans un tunnel, le récepteur n'a plus de position : la GGA part avec la dernière
        // position et la qualité 0 seulement à la connexion (NEAR en a besoin).
        quality: e.qualite,
        nsats: e.nsats,
        hdop: e.hdop,
        diff_age_s: (e.qualite >= 4).then_some(1.0),
    })
}

/// Pourquoi une connexion se termine.
enum Fin {
    Arret,
    Session,
    /// Se reconnecter après tant de temps réel.
    Reconnecter(Duration),
}

async fn rover(
    ctx: Arc<Contexte>,
    plan: Plan,
    mut arret: watch::Receiver<Option<String>>,
) -> RoverRapport {
    let g = &ctx.groupes[plan.groupe];
    let mut traj = Trajectoire::new(plan.scenario, plan.graine, g.sol_m);
    if let Some(hz) = g.gga_hz {
        traj.imposer_gga_hz(hz);
    }
    let fin_sim = if ctx.sessions_illimitees {
        f64::INFINITY
    } else {
        traj.session_s().min(ctx.duree_max_s)
    };
    let agent = match (&ctx.agent, traj.parametres().mavlink) {
        (Some(a), _) => a.as_str(),
        (None, true) => "NTRIP gnss-sim-flotte/0.1 (MAVLink GPS_RTCM_DATA)",
        (None, false) => "NTRIP gnss-sim-flotte/0.1",
    };
    let mut jitter = Alea::new(plan.graine ^ 0xA5A5_5A5A);
    let periode = Duration::from_secs_f64((traj.gga_periode_s() / ctx.echelle).max(0.05));
    // Après une erreur : au moins 1 s réelle, doublée à chaque échec de suite jusqu'à 30 s
    // (comme un récepteur raisonnable ; 10 000 rovers qui insistent écrouleraient le caster).
    let attente_base = Duration::from_secs_f64((ctx.reconnexion_s / ctx.echelle).max(1.0));
    let mut echecs_de_suite: u32 = 0;
    let debut = Instant::now();
    let mut st = StatsRover::default();
    let mut buf = [0u8; 1024];
    let mut attente: Option<Duration> = None;
    let mut deja_connecte = false;
    let mut reconnexion_depuis: Option<Instant> = None;
    let mut arrete = false;
    'session: loop {
        if arret.borrow().is_some() {
            arrete = true;
            break;
        }
        if let Some(d) = attente.take() {
            tokio::select! {
                _ = tokio::time::sleep(d) => {}
                _ = arret.changed() => { arrete = true; break 'session; }
            }
        }
        // Jamais au-delà de la fin de séance : le rejeu d'une graine est exact.
        let cible = (debut.elapsed().as_secs_f64() * ctx.echelle).min(fin_sim);
        if traj.avancer_jusqu_a(cible).contains(&Evenement::FinSession) && !ctx.sessions_illimitees
            || cible >= fin_sim
        {
            break;
        }
        if deja_connecte && reconnexion_depuis.is_none() {
            reconnexion_depuis = Some(Instant::now());
        }
        let texte = gga(&traj, &plan);
        let ouv = client::Ouverture {
            hote: &ctx.hote,
            port: ctx.port,
            montage: &g.montage,
            utilisateur: &g.utilisateur,
            mot_de_passe: &g.mot_de_passe,
            agent,
            gga: &texte,
            ntrip1: ctx.ntrip1,
            delai: ctx.delai,
        };
        let t0 = Instant::now();
        let res = tokio::select! {
            r = client::ouvrir(&ouv) => r,
            _ = arret.changed() => { arrete = true; break 'session; }
        };
        let mut conn = match res {
            Ok(c) => c,
            Err(genre) => {
                st.erreur(genre);
                ctx.mesures
                    .courant()
                    .erreurs
                    .fetch_add(1, Ordering::Relaxed);
                let facteur = 2u32.saturating_pow(echecs_de_suite.min(5));
                attente = Some((attente_base * facteur).min(Duration::from_secs(30)));
                echecs_de_suite += 1;
                continue;
            }
        };
        echecs_de_suite = 0;
        let ms = t0.elapsed().as_secs_f64() * 1000.0;
        st.connexions += 1;
        st.gga += 1;
        deja_connecte = true;
        if st.connexion_ms.is_none() {
            st.connexion_ms = Some(ms);
        }
        ctx.mesures.courant().connexion.ajouter(ms);
        let _actif = Actif::new(&ctx.mesures);
        let mut premiere = true;
        let mut prochain = tokio::time::Instant::now() + periode.mul_f64(jitter.f64());
        let mut dernier_octet = tokio::time::Instant::now();
        let traiter = |data: &[u8], dec: &mut client::Decodeur, st: &mut StatsRover| {
            st.octets += data.len() as u64;
            ctx.mesures
                .octets
                .fetch_add(data.len() as u64, Ordering::Relaxed);
            let maintenant = gps_tow_ms(now_unix_ms());
            let mut trame_vue = false;
            dec.pousser(data, &mut |v| match v {
                client::Vu::CrcFaux => st.crc_faux += 1,
                client::Vu::Trame(t) => {
                    trame_vue = true;
                    st.trame(t.type_msg);
                    if t.type_msg == 1005 || t.type_msg == 1006 {
                        st.station_vue(t.station, t.arp);
                    }
                    if let Some(ep) = t.epoque_gps_ms {
                        if st.derniere_epoque != Some(ep) {
                            st.derniere_epoque = Some(ep);
                            let age = client::age_ms(ep, maintenant) as f64;
                            st.age(age);
                            ctx.mesures.courant().age.ajouter(age);
                        }
                    }
                }
            });
            trame_vue
        };
        let debut_flux = std::mem::take(&mut conn.debut);
        let mut vu = traiter(&debut_flux, &mut conn.decodeur, &mut st);
        let fin = loop {
            if vu && premiere {
                premiere = false;
                let ms = t0.elapsed().as_secs_f64() * 1000.0;
                if st.premier_rtcm_ms.is_none() {
                    st.premier_rtcm_ms = Some(ms);
                }
                ctx.mesures.courant().premier.ajouter(ms);
                if let Some(t) = reconnexion_depuis.take() {
                    st.reconnexion(t.elapsed().as_secs_f64() * 1000.0);
                }
            }
            vu = false;
            tokio::select! {
                biased;
                _ = arret.changed() => break Fin::Arret,
                r = conn.flux.read(&mut buf) => match r {
                    Ok(0) => {
                        st.erreur("fin_flux");
                        break Fin::Reconnecter(attente_base);
                    }
                    Ok(n) => {
                        dernier_octet = tokio::time::Instant::now();
                        vu = traiter(&buf[..n], &mut conn.decodeur, &mut st);
                        if conn.decodeur.termine() {
                            st.erreur("fin_flux");
                            break Fin::Reconnecter(attente_base);
                        }
                    }
                    Err(_) => {
                        st.erreur("lecture");
                        break Fin::Reconnecter(attente_base);
                    }
                },
                _ = tokio::time::sleep_until(prochain) => {
                    let maintenant = tokio::time::Instant::now();
                    prochain += periode;
                    if prochain < maintenant {
                        prochain = maintenant + periode;
                    }
                    let cible = (debut.elapsed().as_secs_f64() * ctx.echelle).min(fin_sim);
                    let mut decision = None;
                    for ev in traj.avancer_jusqu_a(cible) {
                        match ev {
                            Evenement::FinSession if !ctx.sessions_illimitees => {
                                decision = Some(Fin::Session)
                            }
                            Evenement::FinSession => {}
                            Evenement::CoupureReseau { duree_s } => {
                                decision.get_or_insert(Fin::Reconnecter(
                                    Duration::from_secs_f64((duree_s / ctx.echelle).max(0.0)),
                                ));
                            }
                            Evenement::Reconnexion => {
                                decision.get_or_insert(Fin::Reconnecter(Duration::ZERO));
                            }
                        }
                    }
                    if cible >= fin_sim {
                        decision = Some(Fin::Session);
                    }
                    if let Some(d) = decision {
                        break d;
                    }
                    if traj.echantillon().qualite > 0 {
                        let texte = gga(&traj, &plan);
                        if conn.flux.write_all(texte.as_bytes()).await.is_err() {
                            st.erreur("ecriture");
                            break Fin::Reconnecter(attente_base);
                        }
                        st.gga += 1;
                    }
                }
                _ = tokio::time::sleep_until(dernier_octet + ctx.silence) => {
                    st.erreur("silence");
                    break Fin::Reconnecter(attente_base);
                }
            }
        };
        let _ = conn.flux.shutdown().await;
        drop(conn);
        match fin {
            Fin::Arret => {
                arrete = true;
                break;
            }
            Fin::Session => break,
            Fin::Reconnecter(d) => attente = Some(d),
        }
    }
    let age_n = st.age.nombre();
    let c = traj.compteurs;
    RoverRapport {
        id: plan.id,
        groupe: g.nom.clone(),
        scenario: plan.scenario.nom().into(),
        montage: g.montage.clone(),
        graine: plan.graine,
        lat0: plan.lat0,
        lon0: plan.lon0,
        session_s: traj.session_s(),
        duree_reelle_s: debut.elapsed().as_secs_f64(),
        temps_simule_s: traj.temps_s(),
        distance_km: c.distance_m / 1000.0,
        connexions: st.connexions,
        connexion_ms: st.connexion_ms,
        premier_rtcm_ms: st.premier_rtcm_ms,
        octets: st.octets,
        trames: st.trames.iter().copied().collect(),
        crc_faux: st.crc_faux,
        age_moyen_ms: (age_n > 0).then_some(st.age_somme_ms / age_n as f64),
        age_max_ms: (age_n > 0).then_some(st.age_max_ms),
        ages: age_n,
        stations: st.stations.clone(),
        changements_base: st.changements_base,
        changements_position_base: st.changements_arp,
        masques: c.masques,
        coupures: c.coupures,
        coupures_reseau: c.coupures_reseau,
        reconnexions: st.reconnexions,
        reconnexion_ms_max: st.reconnexion_ms.iter().copied().reduce(f64::max),
        gga_envoyees: st.gga,
        erreurs: st
            .erreurs
            .iter()
            .map(|(k, v)| (k.to_string(), *v))
            .collect(),
        interrompu: arrete,
        age_classes: st.age.classes(),
        reconnexion_ms: st.reconnexion_ms,
    }
}

/// Lance la flotte et rend le rapport. `accord` : accord du propriétaire pour un caster qui
/// n'est pas local.
pub async fn executer(f: FichierFlotte, accord: bool) -> anyhow::Result<Rapport> {
    f.valider(accord)?;
    let total = f.nombre_rovers();
    let concurrence = f.flotte.concurrence_max.unwrap_or(total).min(total).max(1);
    let descripteurs = verifier_descripteurs(concurrence as u64 + 64).map_err(|e| anyhow!(e))?;
    let plans = planifier(&f);
    let mode_paliers = !f.flotte.paliers.is_empty();
    let mut paliers: Vec<usize> = f
        .flotte
        .paliers
        .iter()
        .map(|&p| p.min(total))
        .filter(|&p| p > 0)
        .collect();
    paliers.sort_unstable();
    paliers.dedup();
    if paliers.is_empty() {
        paliers.push(total);
    }
    let groupes = f
        .groupes
        .iter()
        .enumerate()
        .map(|(i, g)| GroupeResolu {
            nom: g
                .nom
                .clone()
                .unwrap_or_else(|| format!("{}-{}", g.scenario, i + 1)),
            montage: g.montage.clone(),
            utilisateur: g
                .utilisateur
                .clone()
                .unwrap_or_else(|| f.caster.utilisateur.clone()),
            mot_de_passe: g
                .mot_de_passe
                .clone()
                .unwrap_or_else(|| f.caster.mot_de_passe.clone()),
            gga_hz: g.gga_hz,
            sol_m: g.sol_m,
        })
        .collect();
    let ctx = Arc::new(Contexte {
        hote: f.caster.hote.clone(),
        port: f.caster.port,
        ntrip1: f.caster.ntrip1,
        agent: f.caster.agent.clone(),
        echelle: f.flotte.echelle_temps,
        duree_max_s: f.flotte.duree_max_s.unwrap_or(f64::INFINITY),
        reconnexion_s: f.flotte.reconnexion_s.max(0.0),
        silence: Duration::from_secs_f64(f.flotte.silence_s.max(1.0)),
        delai: Duration::from_secs_f64(f.flotte.delai_connexion_s.max(0.5)),
        sessions_illimitees: mode_paliers,
        groupes,
        mesures: Mesures {
            palier: AtomicUsize::new(0),
            paliers: (0..paliers.len())
                .map(|_| MesuresPalier::default())
                .collect(),
            actifs: AtomicUsize::new(0),
            actifs_max: AtomicUsize::new(0),
            actifs_a_l_arret: AtomicUsize::new(usize::MAX),
            octets: AtomicU64::new(0),
        },
    });
    let (rss0, _, cpu0) = mesure_soi();
    let debut_txt = horodate::Horodate::now().to_rfc3339();
    let t_depart = Instant::now();
    let (tx_arret, rx_arret) = watch::channel::<Option<String>>(None);
    let tx_arret = Arc::new(tx_arret);

    // Garde de sécurité (et relevé des mesures de la machine pour les paliers).
    let releve: Arc<Mutex<(Option<f64>, Option<f64>)>> = Arc::new(Mutex::new((None, None)));
    let tache_garde = {
        let cfg = f.garde.clone();
        let tx = tx_arret.clone();
        let releve = releve.clone();
        let ctx = ctx.clone();
        tokio::spawn(async move {
            let mut g = Garde::new(cfg.clone(), garde::tics_par_s());
            let mut pid = cfg.cible_pid;
            let periode = Duration::from_secs_f64(cfg.periode_s.clamp(0.1, 60.0));
            let t0 = Instant::now();
            loop {
                if pid.is_none() {
                    pid = cfg.cible_nom.as_deref().and_then(garde::chercher_pid);
                }
                let l = garde::lire_proc(t0.elapsed().as_secs_f64(), pid);
                let r = g.observer(&l);
                if let Ok(mut m) = releve.lock() {
                    *m = (g.cpu_moyen_fenetre(), g.mem_disponible_pct);
                }
                if cfg.actif {
                    if let Some(raison) = r {
                        tracing::warn!("{raison}");
                        noter_arret(&ctx.mesures);
                        let _ = tx.send(Some(raison));
                        break;
                    }
                }
                tokio::time::sleep(periode).await;
            }
        })
    };

    // Collecte des rapports de rovers : agrégats et détail au fil de l'eau.
    let (tx_res, mut rx_res) = mpsc::channel::<RoverRapport>(4096);
    let detail = match &f.flotte.detail {
        Some(p) => Some(std::io::BufWriter::new(
            std::fs::File::create(p).with_context(|| format!("création de {p}"))?,
        )),
        None => None,
    };
    let collecte = tokio::spawn(async move {
        let mut detail = detail;
        let mut global = Agregat::default();
        let mut par_scenario: BTreeMap<String, Agregat> = BTreeMap::new();
        let mut recus = 0usize;
        while let Some(r) = rx_res.recv().await {
            recus += 1;
            global.ajouter(&r);
            par_scenario
                .entry(r.scenario.clone())
                .or_default()
                .ajouter(&r);
            if let Some(w) = detail.as_mut() {
                if let Ok(l) = serde_json::to_string(&r) {
                    let _ = writeln!(w, "{l}");
                }
            }
        }
        if let Some(mut w) = detail {
            let _ = w.flush();
        }
        (global, par_scenario, recus)
    });

    let sem = Arc::new(Semaphore::new(concurrence));
    let mut set = tokio::task::JoinSet::new();
    let mut arret = rx_arret.clone();
    let intervalle = Duration::from_secs_f64(1.0 / f.flotte.connexions_par_s);
    let mut rythme = tokio::time::interval(intervalle);
    rythme.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);
    let mut lances = 0usize;
    let mut rapports_paliers = Vec::new();
    'paliers: for (k, &cible) in paliers.iter().enumerate() {
        ctx.mesures.palier.store(k, Ordering::Relaxed);
        let debut_palier = Instant::now();
        let octets0 = ctx.mesures.octets.load(Ordering::Relaxed);
        while lances < cible {
            let Some(&plan) = plans.get(lances) else {
                break;
            };
            if !mode_paliers {
                let quand = t_depart + Duration::from_secs_f64(plan.depart_s);
                tokio::select! {
                    _ = tokio::time::sleep_until(quand.into()) => {}
                    _ = arret.changed() => break 'paliers,
                }
            }
            tokio::select! {
                _ = rythme.tick() => {}
                _ = arret.changed() => break 'paliers,
            }
            let permis = tokio::select! {
                p = sem.clone().acquire_owned() => match p { Ok(p) => p, Err(_) => break 'paliers },
                _ = arret.changed() => break 'paliers,
            };
            let (ctx, rx, tx) = (ctx.clone(), rx_arret.clone(), tx_res.clone());
            set.spawn(async move {
                let r = rover(ctx, plan, rx).await;
                drop(permis);
                let _ = tx.send(r).await;
            });
            lances += 1;
            // Les tâches finies sont ramassées au passage (pas d'accumulation).
            while set.try_join_next().is_some() {}
        }
        if mode_paliers {
            tokio::select! {
                _ = tokio::time::sleep(Duration::from_secs_f64(f.flotte.palier_duree_s.max(0.0))) => {}
                _ = arret.changed() => {}
            }
            let m = &ctx.mesures.paliers[k];
            let duree = debut_palier.elapsed().as_secs_f64();
            let (cpu, mem) = releve.lock().map(|g| *g).unwrap_or((None, None));
            rapports_paliers.push(PalierRapport {
                cible,
                lances,
                // Arrêt (garde) pendant le palier : les rovers connectés quand il a été décidé,
                // pas ceux qui restent pendant la fermeture.
                connectes: match ctx.mesures.actifs_a_l_arret.load(Ordering::Relaxed) {
                    usize::MAX => ctx.mesures.actifs.load(Ordering::Relaxed),
                    n => n,
                },
                duree_s: duree,
                connexion_ms: m.connexion.centiles(),
                premier_rtcm_ms: m.premier.centiles(),
                age_correction_ms: m.age.centiles(),
                erreurs: m.erreurs.load(Ordering::Relaxed),
                octets_par_s: (ctx.mesures.octets.load(Ordering::Relaxed) - octets0) as f64
                    / duree.max(1e-3),
                cpu_machine_pct: cpu,
                mem_disponible_pct: mem,
                rss_simulateur_mo: mesure_soi().0,
            });
            if arret.borrow().is_some() {
                break 'paliers;
            }
        }
    }
    if mode_paliers && arret.borrow().is_none() {
        noter_arret(&ctx.mesures);
        let _ = tx_arret.send(Some("fin des paliers".into()));
    }
    // Attente de la fin des rovers (ou de l'arrêt).
    if arret.borrow().is_none() {
        loop {
            tokio::select! {
                r = set.join_next() => if r.is_none() { break },
                _ = arret.changed() => break,
            }
        }
    }
    let connectes_a_l_arret = match ctx.mesures.actifs_a_l_arret.load(Ordering::Relaxed) {
        usize::MAX => ctx.mesures.actifs.load(Ordering::Relaxed),
        n => n,
    };
    let raison = arret.borrow().clone();
    if raison.is_some() {
        // Fermeture propre en quelques secondes, puis abandon des retardataires.
        let _ = tokio::time::timeout(Duration::from_secs(5), async {
            while set.join_next().await.is_some() {}
        })
        .await;
        set.abort_all();
        while set.join_next().await.is_some() {}
    }
    tache_garde.abort();
    drop(tx_res);
    let (mut global, mut par_scenario, _recus) = collecte.await?;
    let (rss_fin, hwm, cpu1) = mesure_soi();
    let duree_s = t_depart.elapsed().as_secs_f64();
    let connectes_max = ctx.mesures.actifs_max.load(Ordering::Relaxed);
    let cpu_s = cpu1.zip(cpu0).map(|(a, b)| a - b);
    let arret_securite = raison
        .clone()
        .filter(|r| r.starts_with("arrêt de sécurité"));
    let fin = match &raison {
        None => "normale : toutes les séances sont finies".to_string(),
        Some(r) => r.clone(),
    };
    Ok(Rapport {
        caster: format!("{}:{}", f.caster.hote, f.caster.port),
        debut: debut_txt,
        duree_s,
        echelle_temps: f.flotte.echelle_temps,
        fin,
        arret_securite,
        rovers_prevus: total,
        rovers_lances: lances,
        connectes_max,
        connectes_a_l_arret,
        descripteurs: Some(descripteurs),
        simulateur: Simulateur {
            rss_fin_mo: rss_fin,
            rss_max_mo: hwm,
            cpu_s,
            cpu_moyen_pct: cpu_s.map(|c| 100.0 * c / duree_s.max(1e-3)),
            kio_par_rover: hwm
                .zip(rss0)
                .filter(|_| connectes_max > 0)
                .map(|(h, r)| (h - r).max(0.0) * 1024.0 / connectes_max as f64),
        },
        global: global.rapport(),
        scenarios: par_scenario
            .iter_mut()
            .map(|(k, v)| (k.clone(), v.rapport()))
            .collect(),
        paliers: rapports_paliers,
    })
}

/// Écrit `<préfixe>.json` et `<préfixe>.md`.
pub fn ecrire_rapport(r: &Rapport, prefixe: &str) -> anyhow::Result<()> {
    std::fs::write(format!("{prefixe}.json"), serde_json::to_string_pretty(r)?)
        .with_context(|| format!("écriture de {prefixe}.json"))?;
    std::fs::write(format!("{prefixe}.md"), r.markdown())
        .with_context(|| format!("écriture de {prefixe}.md"))?;
    Ok(())
}

/// `gnss-sim flotte <fichier> [options]` : rend le code de sortie.
pub async fn commande(args: &[String]) -> anyhow::Result<i32> {
    let Some(chemin) = args.first() else {
        bail!("usage : gnss-sim flotte <fichier.toml|.json> [--max-cpu P] [--fenetre-cpu S] [--max-mem P] [--cible-pid N | --cible-nom NOM] [--cible-rss-max-mo N] [--cible-cpu-max P] [--sans-garde] [--echelle X] [--duree-max S] [--connexions-par-s N] [--rapport PRÉFIXE] [--detail FICHIER] [--accord-proprietaire]");
    };
    let mut f = FichierFlotte::lire(Path::new(chemin))?;
    let accord = f.appliquer_options(&args[1..])?;
    let prefixe = f
        .flotte
        .rapport
        .clone()
        .unwrap_or_else(|| "rapport-flotte".into());
    eprintln!(
        "flotte : {} rovers vers {}:{} (temps ×{}, {} connexions/s)",
        f.nombre_rovers(),
        f.caster.hote,
        f.caster.port,
        f.flotte.echelle_temps,
        f.flotte.connexions_par_s
    );
    let r = executer(f, accord).await?;
    ecrire_rapport(&r, &prefixe)?;
    println!("{}", r.markdown());
    eprintln!("rapport : {prefixe}.json, {prefixe}.md");
    Ok(if r.arret_securite.is_some() {
        CODE_ARRET_SECURITE
    } else {
        0
    })
}

/// `gnss-sim rover … <scénario>` : un seul rover d'un scénario de métier, pendant `secs`
/// secondes, avec une ligne de résumé compatible avec l'ancien format.
pub async fn rover_seul(
    hote: &str,
    port: u16,
    montage: &str,
    lat: f64,
    lon: f64,
    secs: f64,
    scenario: Scenario,
) -> anyhow::Result<()> {
    let f = FichierFlotte {
        caster: CasterCfg {
            hote: hote.into(),
            port,
            utilisateur: defaut_utilisateur(),
            mot_de_passe: defaut_utilisateur(),
            ntrip1: false,
            agent: std::env::var("GNSS_SIM_UA").ok(),
        },
        flotte: ReglagesFlotte {
            duree_max_s: Some(secs),
            ..Default::default()
        },
        garde: GardeCfg {
            actif: false,
            ..Default::default()
        },
        groupes: vec![Groupe {
            nom: None,
            scenario: scenario.nom().into(),
            nombre: 1,
            centre: [lat, lon],
            rayon_km: 0.0,
            montage: montage.into(),
            utilisateur: None,
            mot_de_passe: None,
            graine: None,
            decalage_s: 0.0,
            etalement_s: 0.0,
            gga_hz: None,
            sol_m: 100.0,
        }],
    };
    let r = executer(f, true).await?;
    let g = &r.global;
    println!(
        "rover {montage} ({}) : {} octets reçus en {:.0} s ; {} bascules de base, {} reconnexions, erreurs {:?}",
        scenario.nom(),
        g.octets,
        r.duree_s,
        g.changements_base,
        g.reconnexions,
        g.erreurs
    );
    if g.octets == 0 {
        bail!("aucune correction reçue");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    const EXEMPLE: &str = include_str!("../../../../deploy/demo/flotte-exemple.toml");

    #[test]
    fn fichier_exemple_valide() {
        let f = FichierFlotte::depuis_toml(EXEMPLE).unwrap();
        f.valider(false).unwrap();
        let noms: std::collections::BTreeSet<_> =
            f.groupes.iter().map(|g| g.scenario.as_str()).collect();
        for s in [
            "geometre",
            "tracteur",
            "moissonneuse",
            "voiture",
            "drone",
            "avion",
        ] {
            assert!(noms.contains(s), "{s} manque dans l'exemple");
        }
        assert!(hote_local(&f.caster.hote));
    }

    #[test]
    fn refus_crtk_et_accord_pour_un_caster_distant() {
        let mut f = FichierFlotte::depuis_toml(EXEMPLE).unwrap();
        f.caster.hote = "caster.crtk.net".into();
        assert!(f.valider(true).is_err());
        f.caster.hote = "CRTK.NET.".into();
        assert!(f.valider(true).is_err());
        f.caster.hote = "caster.exemple.org".into();
        assert!(f.nombre_rovers() > MAX_ROVERS_SANS_ACCORD);
        assert!(f.valider(false).is_err());
        assert!(f.valider(true).is_ok());
        for h in [
            "127.0.0.1",
            "localhost",
            "caster",
            "192.168.1.7",
            "10.0.0.2",
            "::1",
        ] {
            assert!(hote_local(h), "{h}");
        }
        assert!(!hote_local("8.8.8.8"));
    }

    #[test]
    fn options_de_garde_en_ligne_de_commande() {
        let mut f = FichierFlotte::depuis_toml(EXEMPLE).unwrap();
        let a: Vec<String> = [
            "--max-cpu",
            "70",
            "--max-mem",
            "20",
            "--cible-nom",
            "caster",
            "--sans-garde",
            "--accord-proprietaire",
        ]
        .iter()
        .map(|s| s.to_string())
        .collect();
        assert!(f.appliquer_options(&a).unwrap());
        assert_eq!(f.garde.max_cpu_pct, 70.0);
        assert_eq!(f.garde.min_mem_disponible_pct, 20.0);
        assert_eq!(f.garde.cible_nom.as_deref(), Some("caster"));
        assert!(!f.garde.actif);
        assert!(f.appliquer_options(&["--inconnue".into()]).is_err());
        assert!(f.appliquer_options(&["--max-cpu".into()]).is_err());
    }

    #[test]
    fn plans_reproductibles_et_dans_la_zone() {
        let f = FichierFlotte::depuis_toml(EXEMPLE).unwrap();
        let a = planifier(&f);
        let b = planifier(&f);
        assert_eq!(a.len(), f.nombre_rovers());
        for (x, y) in a.iter().zip(&b) {
            assert_eq!(
                (x.id, x.graine, x.lat0, x.lon0),
                (y.id, y.graine, y.lat0, y.lon0)
            );
            let g = &f.groupes[x.groupe];
            let d = gnss_codec::geo::haversine_km(x.lat0, x.lon0, g.centre[0], g.centre[1]);
            assert!(d <= g.rayon_km + 0.01, "{d} > {}", g.rayon_km);
        }
        assert!(a.windows(2).all(|w| w[0].depart_s <= w[1].depart_s));
    }

    #[test]
    fn limite_de_descripteurs() {
        let d = verifier_descripteurs(16).unwrap();
        assert!(d.souple >= 16 && d.dur >= d.souple);
        let e = verifier_descripteurs(u64::MAX).unwrap_err();
        assert!(e.contains("descripteurs"), "{e}");
    }
}
