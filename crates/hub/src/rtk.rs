//! Contrôle des bases par lignes de base RTK depuis leurs voisines (`gnss_engine::baseline`) et
//! ajustement réseau des positions (`gnss_engine::network`).
//!
//! Chaque base `rtk_enabled` est calculée depuis ses `rtk_neighbours` voisines les plus proches
//! (référence imposée d'abord, bases actives avant les dégradées) : une liaison par paire
//! (`base_rtk_links`), la plus proche étant la liaison principale (`base_rtk_state`, affichée et
//! utilisée à défaut de réseau). Les écarts de toutes les liaisons alimentent l'ajustement réseau,
//! qui dit quelle station a bougé — la base elle-même ou l'une de ses références
//! (`base_network`). Ni corrections SSR ni produits précis : les éphémérides des flux suffisent.

use crate::ppp::RefPoint;
use crate::sync::Recover;
use gnss_engine::frames::RefFrame;
use gnss_engine::models::Geodetic;
use gnss_engine::network::{self, Link, NetworkConfig};
use gnss_engine::ppp::Solution;
use serde::Serialize;
use sqlx::PgPool;
use std::collections::{BTreeMap, HashMap};

/// Liaison (base contrôlée ← référence).
#[derive(sqlx::FromRow, Clone, Debug, PartialEq)]
pub struct RtkTarget {
    pub mountpoint: String,
    pub origin: String,
    pub ref_x: Option<f64>,
    pub ref_y: Option<f64>,
    pub ref_z: Option<f64>,
    /// Référence : mountpoint, position ECEF déclarée et longueur de ligne de base (km).
    pub reference: Option<String>,
    pub reference_x: Option<f64>,
    pub reference_y: Option<f64>,
    pub reference_z: Option<f64>,
    pub baseline_km: Option<f64>,
    /// Rang de la référence (0 : liaison principale).
    pub rank: Option<i64>,
    /// Antennes (1033) de la base et de la référence, pour les corrections ANTEX.
    pub antenna: Option<String>,
    pub antenna_serial: Option<String>,
    pub reference_antenna: Option<String>,
    pub reference_antenna_serial: Option<String>,
    /// Récepteurs (1033, sinon modèle déclaré par Station de RTK Community) de la base et de la
    /// référence : le code GPS L2W d'un UM980 est évité (biais propre à l'unité).
    pub receiver_model: Option<String>,
    pub reference_receiver_model: Option<String>,
    /// Repères des positions déclarées de la base et de la référence (NULL : repère du réseau).
    pub ref_frame: Option<String>,
    pub reference_ref_frame: Option<String>,
    /// Antennes annoncées (1033) et points des positions déclarées (voir `ppp::RefPoint`).
    pub announced_antenna: Option<String>,
    pub reference_announced_antenna: Option<String>,
    pub ref_point: Option<String>,
    pub reference_ref_point: Option<String>,
    pub arp_height_m: Option<f64>,
    pub reference_arp_height_m: Option<f64>,
}

impl RtkTarget {
    pub fn frame(&self) -> RefFrame {
        crate::ppp::frame_of(self.ref_frame.as_deref())
    }
    pub fn reference_frame(&self) -> RefFrame {
        crate::ppp::frame_of(self.reference_ref_frame.as_deref())
    }
    pub fn point(&self) -> RefPoint {
        crate::ppp::ref_point_of(self.ref_point.as_deref(), self.announced_antenna.as_deref())
    }
    pub fn reference_point(&self) -> RefPoint {
        crate::ppp::ref_point_of(
            self.reference_ref_point.as_deref(),
            self.reference_announced_antenna.as_deref(),
        )
    }
    pub fn declared(&self) -> Option<[f64; 3]> {
        Some([self.ref_x?, self.ref_y?, self.ref_z?])
    }
    pub fn reference_pos(&self) -> Option<[f64; 3]> {
        Some([self.reference_x?, self.reference_y?, self.reference_z?])
    }
    pub fn is_primary(&self) -> bool {
        self.rank == Some(0)
    }
}

/// Liaisons voulues : une ligne par (base, référence), ou une ligne sans référence pour une base
/// qui n'a aucune voisine éligible.
pub async fn targets(pool: &PgPool) -> anyhow::Result<Vec<RtkTarget>> {
    Ok(sqlx::query_as(
        r#"SELECT b.mountpoint, b.origin, b.ref_x, b.ref_y, b.ref_z,
                  r.mountpoint AS reference, r.ref_x AS reference_x, r.ref_y AS reference_y, r.ref_z AS reference_z,
                  r.km AS baseline_km, r.rank,
                  base_antenna(b.mountpoint, b.receiver) AS antenna, b.receiver->>'antenna_serial' AS antenna_serial,
                  r.antenna AS reference_antenna, r.antenna_serial AS reference_antenna_serial,
                  COALESCE(NULLIF(trim(b.receiver->>'receiver'), ''),
                           (SELECT m.doc->'receiver'->>'model' FROM station_metadata m WHERE m.mountpoint = b.mountpoint)) AS receiver_model,
                  r.receiver_model AS reference_receiver_model,
                  b.ref_frame, r.ref_frame AS reference_ref_frame,
                  b.receiver->>'antenna' AS announced_antenna, r.announced_antenna AS reference_announced_antenna,
                  b.ref_point, r.ref_point AS reference_ref_point,
                  b.arp_height_m, r.arp_height_m AS reference_arp_height_m
             FROM bases b
             LEFT JOIN LATERAL (
               SELECT c.mountpoint, c.ref_x, c.ref_y, c.ref_z, c.km, c.antenna, c.antenna_serial, c.receiver_model,
                      c.ref_frame, c.announced_antenna, c.ref_point, c.arp_height_m,
                      (row_number() OVER (ORDER BY c.imposed DESC, c.kept DESC, c.stuck, c.active DESC, c.km) - 1) AS rank
                 FROM (SELECT c.mountpoint, c.ref_x, c.ref_y, c.ref_z, (c.state = 'active') AS active,
                              -- Liaison en service et fixée depuis au moins une minute : gardée, une
                              -- voisine qui arrive ne la remplace pas (chaque changement repart de
                              -- zéro et aveugle le contrôle du mouvement rapide).
                              EXISTS (SELECT 1 FROM base_rtk_links l
                                       WHERE l.mountpoint = b.mountpoint AND l.reference = c.mountpoint
                                         AND l.n_fixed >= 60 AND l.updated_at > now() - interval '2 minutes') AS kept,
                              -- Jamais fixée après 5 min (voisine qui bouge, signaux incompatibles) :
                              -- reléguée derrière les autres pendant une heure, puis réessayée.
                              EXISTS (SELECT 1 FROM base_rtk_links l
                                       WHERE l.mountpoint = b.mountpoint AND l.reference = c.mountpoint
                                         AND l.n_epochs >= 300 AND l.n_fixed = 0 AND l.updated_at > now() - interval '1 hour') AS stuck,
                              c.ref_frame, c.receiver->>'antenna' AS announced_antenna, c.ref_point, c.arp_height_m,
                              base_antenna(c.mountpoint, c.receiver) AS antenna, c.receiver->>'antenna_serial' AS antenna_serial,
                              COALESCE(NULLIF(trim(c.receiver->>'receiver'), ''),
                                       (SELECT m.doc->'receiver'->>'model' FROM station_metadata m WHERE m.mountpoint = c.mountpoint)) AS receiver_model,
                              (c.mountpoint = b.rtk_reference) AS imposed,
                              sqrt((c.ref_x - b.ref_x)^2 + (c.ref_y - b.ref_y)^2 + (c.ref_z - b.ref_z)^2) / 1000.0 AS km
                         FROM bases c
                        WHERE c.mountpoint <> b.mountpoint AND c.state IN ('active', 'degraded') AND c.ref_x IS NOT NULL
                          AND c.last_seen_at > now() - interval '5 minutes') c
                WHERE c.imposed OR c.km <= (SELECT rtk_max_km FROM ssr_config WHERE id = 1)
                ORDER BY c.imposed DESC, c.kept DESC, c.stuck, c.active DESC, c.km
                LIMIT (SELECT greatest(1, rtk_neighbours) FROM ssr_config WHERE id = 1)
             ) r ON true
            WHERE b.rtk_enabled AND b.state <> 'archived' ORDER BY b.mountpoint, r.rank"#,
    )
    .fetch_all(pool)
    .await?)
}

/// État d'une liaison sans solution ; la liaison principale met aussi à jour `base_rtk_state`.
pub async fn set_status(pool: &PgPool, t: &RtkTarget, status: &str, detail: Option<&str>) {
    let mp = &t.mountpoint;
    if let Some(reference) = t.reference.as_deref() {
        let _ = sqlx::query(
            "INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status, detail, updated_at)
             VALUES ($1, $2, $3, $4, $5, $6, now())
             ON CONFLICT (mountpoint, reference) DO UPDATE SET is_primary = $3, baseline_km = $4, status = $5, detail = $6, updated_at = now()",
        )
        .bind(mp)
        .bind(reference)
        .bind(t.is_primary())
        .bind(t.baseline_km)
        .bind(status)
        .bind(detail)
        .execute(pool)
        .await;
    }
    if t.reference.is_none() || t.is_primary() {
        let _ = sqlx::query(
            "INSERT INTO base_rtk_state (mountpoint, reference, baseline_km, status, detail, updated_at, since)
             VALUES ($1, $2, $3, $4, $5, now(), now())
             ON CONFLICT (mountpoint) DO UPDATE SET reference = $2, baseline_km = $3, status = $4, detail = $5, updated_at = now(),
               since = CASE WHEN base_rtk_state.status = $4 THEN base_rtk_state.since ELSE now() END",
        )
        .bind(mp)
        .bind(&t.reference)
        .bind(t.baseline_km)
        .bind(status)
        .bind(detail)
        .execute(pool)
        .await;
    }
}

#[derive(Debug, Default, Serialize)]
pub struct RtkCounters {
    pub n_epochs: i64,
    pub n_fixed: i64,
    /// Codes de signal communs retenus (« G1C G2W E1C E5Q »), affichés en détail de la liaison.
    pub signals: String,
}

/// Écrit une solution de ligne de base : état de la liaison, état principal si c'est la liaison
/// principale, et, si `log`, historique (avec positions absolues pour l'ajustement réseau).
pub async fn store_solution(
    pool: &PgPool,
    t: &RtkTarget,
    s: &Solution,
    reference_used: [f64; 3],
    mean: &crate::ppp::Mean,
    counters: &RtkCounters,
    log: bool,
) -> anyhow::Result<()> {
    let mp = &t.mountpoint;
    let reference = t.reference.as_deref().unwrap_or("");
    let km = t.baseline_km.unwrap_or(0.0);
    let d = t.declared().map(|r| crate::ppp::offset_enu(&s.pos, &r));
    let status = crate::ppp::status_of(s);
    let at = horodate::Horodate::from_timestamp(s.t.to_unix_utc() as i64, 0);
    sqlx::query(
        "INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status, detail, updated_at, at, de, dn, du,
            sigma_u, n_sat, fixed, n_epochs, n_fixed)
         VALUES ($1, $2, $3, $4, $5, $15, now(), $6, $7, $8, $9, $10, $11, $12, $13, $14)
         ON CONFLICT (mountpoint, reference) DO UPDATE SET is_primary = $3, baseline_km = $4, status = $5, detail = $15,
           updated_at = now(), at = $6, de = $7, dn = $8, du = $9, sigma_u = $10, n_sat = $11, fixed = $12, n_epochs = $13, n_fixed = $14",
    )
    .bind(mp)
    .bind(reference)
    .bind(t.is_primary())
    .bind(km)
    .bind(status)
    .bind(at)
    .bind(d.map(|d| d[0]))
    .bind(d.map(|d| d[1]))
    .bind(d.map(|d| d[2]))
    .bind(s.sigma_enu[2])
    .bind(s.n_sat as i32)
    .bind(s.fixed)
    .bind(counters.n_epochs)
    .bind(counters.n_fixed)
    .bind((!counters.signals.is_empty()).then(|| format!("signaux communs : {}", counters.signals)))
    .execute(pool)
    .await?;
    if t.is_primary() {
        let m = mean.value();
        sqlx::query(
            "INSERT INTO base_rtk_state (mountpoint, reference, baseline_km, status, detail, updated_at, since, at, x, y, z, de, dn, du,
                sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, n_epochs, n_fixed, mean_x, mean_y, mean_z, mean_n, ar)
             VALUES ($1, $2, $3, $4, NULL, now(), now(), $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21, $22, $23, $24)
             ON CONFLICT (mountpoint) DO UPDATE SET reference = $2, baseline_km = $3, status = $4, detail = NULL, updated_at = now(),
               since = CASE WHEN base_rtk_state.status = $4 THEN base_rtk_state.since ELSE now() END,
               at = $5, x = $6, y = $7, z = $8, de = $9, dn = $10, du = $11, sigma_e = $12, sigma_n = $13, sigma_u = $14,
               n_sat = $15, fixed = $16, ratio = $17, n_epochs = $18, n_fixed = $19, mean_x = $20, mean_y = $21, mean_z = $22, mean_n = $23,
               ar = $24",
        )
        .bind(mp)
        .bind(reference)
        .bind(km)
        .bind(status)
        .bind(at)
        .bind(s.pos[0])
        .bind(s.pos[1])
        .bind(s.pos[2])
        .bind(d.map(|d| d[0]))
        .bind(d.map(|d| d[1]))
        .bind(d.map(|d| d[2]))
        .bind(s.sigma_enu[0])
        .bind(s.sigma_enu[1])
        .bind(s.sigma_enu[2])
        .bind(s.n_sat as i32)
        .bind(s.fixed)
        .bind(s.ratio)
        .bind(counters.n_epochs)
        .bind(counters.n_fixed)
        .bind(m.map(|v| v[0]))
        .bind(m.map(|v| v[1]))
        .bind(m.map(|v| v[2]))
        .bind(mean.n as i32)
        .bind(s.ar.as_ref().map(|a| serde_json::json!(a)))
        .execute(pool)
        .await?;
    }
    if log {
        sqlx::query(
            "INSERT INTO base_rtk (mountpoint, reference, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, x, y, z, ref_x, ref_y, ref_z)
             VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17)",
        )
        .bind(mp)
        .bind(reference)
        .bind(d.map(|d| d[0]))
        .bind(d.map(|d| d[1]))
        .bind(d.map(|d| d[2]))
        .bind(s.sigma_enu[0])
        .bind(s.sigma_enu[1])
        .bind(s.sigma_enu[2])
        .bind(s.n_sat as i32)
        .bind(s.fixed)
        .bind(s.ratio)
        .bind(s.pos[0])
        .bind(s.pos[1])
        .bind(s.pos[2])
        .bind(reference_used[0])
        .bind(reference_used[1])
        .bind(reference_used[2])
        .execute(pool)
        .await?;
    }
    Ok(())
}

/// Note sur les antennes d'une liaison (corrigées par ANTEX ou non), affichée avec la liaison.
pub async fn set_antennas(pool: &PgPool, t: &RtkTarget, note: &str) {
    if let Some(reference) = t.reference.as_deref() {
        let _ = sqlx::query(
            "INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status, antennas)
             VALUES ($1, $2, $3, $4, 'waiting', $5)
             ON CONFLICT (mountpoint, reference) DO UPDATE SET antennas = $5",
        )
        .bind(&t.mountpoint)
        .bind(reference)
        .bind(t.is_primary())
        .bind(t.baseline_km)
        .bind(note)
        .execute(pool)
        .await;
    }
}

/// Efface les liaisons qui ne sont plus suivies.
pub async fn prune_links(pool: &PgPool, keep: &[(String, String)]) {
    let keys: Vec<String> = keep.iter().map(|(m, r)| format!("{m}\u{1}{r}")).collect();
    let _ = sqlx::query(
        "DELETE FROM base_rtk_links WHERE NOT (mountpoint || chr(1) || reference = ANY($1))",
    )
    .bind(&keys)
    .execute(pool)
    .await;
    let _ = sqlx::query("DELETE FROM base_rtk_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE rtk_enabled)")
        .execute(pool)
        .await;
}

// ---------------------------------------------------------------------------------------------
// Ajustement réseau

#[derive(sqlx::FromRow)]
struct Row {
    mountpoint: String,
    reference: String,
    x: f64,
    y: f64,
    z: f64,
    ref_x: f64,
    ref_y: f64,
    ref_z: f64,
}

/// Fenêtre des solutions utilisées par l'ajustement (minutes).
pub const NETWORK_WINDOW_MIN: i32 = 30;

/// Écart toléré entre une époque et la seconde ronde la plus proche pour l'apparier (s).
pub const PAIR_TOLERANCE_S: f64 = 0.02;

// ------------------------------------------------------------------------------------------
// Mouvement rapide (comme le « Rapid Motion Engine » de Trimble Pivot) : chaque liaison suit ses
// solutions fixées seconde par seconde (`gnss_engine::motion::Track`, même règle que la Station :
// trois solutions d'affilée à plus de 3 cm de la minute précédente). Le coupable est déduit des
// liaisons qui voient le même mouvement : la base, vue depuis deux références ; la référence, vue
// depuis deux bases ; sinon l'une ou l'autre. L'ajustement réseau (30 min) confirme ensuite.
// ------------------------------------------------------------------------------------------

/// Mouvements vus à moins de cet écart (ms) l'un de l'autre : le même événement.
pub const MOTION_TOL_MS: i64 = 120_000;

/// Mouvements brusques vus par les liaisons de ce processus (base, référence, instant, saut).
static JUMPS: std::sync::LazyLock<std::sync::Mutex<Vec<gnss_engine::motion::Jump>>> =
    std::sync::LazyLock::new(Default::default);

fn fmt_cm(v: f64) -> String {
    format!("{:+.1}", v * 100.0).replace('.', ",")
}

/// Clé et message de l'alerte d'un mouvement brusque, selon le coupable.
pub fn motion_message(
    c: &gnss_engine::motion::Culprit,
    link: (&str, &str),
    jump: [f64; 3],
) -> (String, String) {
    use gnss_engine::motion::Culprit;
    let (base, reference) = link;
    let d = format!(
        "est {} cm, nord {} cm, haut {} cm",
        fmt_cm(jump[0]),
        fmt_cm(jump[1]),
        fmt_cm(jump[2])
    );
    match c {
        Culprit::Base(b) => (
            b.clone(),
            format!("mouvement brusque de l'antenne de {b}, vu depuis deux voisines ({d} depuis {reference}) : vérifier son support"),
        ),
        Culprit::Reference(r) => (
            r.clone(),
            format!("mouvement brusque de l'antenne de {r}, vu depuis deux bases qui la prennent pour référence ({d} vu par {base}) : vérifier son support"),
        ),
        Culprit::Either { base, reference } => (
            base.clone(),
            format!("saut sur la ligne de base {base} ← {reference} ({d}), vu par cette seule liaison : antenne de l'une des deux stations déplacée, ou mauvaise fixation ; à confirmer par une autre liaison ou l'ajustement réseau"),
        ),
    }
}

/// Une liaison vient de voir un mouvement brusque. Vu par deux liaisons indépendantes (la liaison
/// inverse ne compte pas), le coupable est désigné : alerte critique. Vu par une seule, ce peut
/// être une mauvaise fixation : avertissement, précisé et relevé en critique si une seconde
/// liaison le confirme.
pub async fn motion_detected(
    pool: &PgPool,
    base: &str,
    reference: &str,
    jump: [f64; 3],
    now_ms: i64,
) {
    use gnss_engine::motion::{culprit, Culprit};
    let (c, others) = {
        let mut j = JUMPS.recover();
        j.retain(|(_, _, t, _)| now_ms - t < 15 * 60_000);
        j.push((base.to_string(), reference.to_string(), now_ms, jump));
        let c = culprit(&j, (base, reference), now_ms, jump, MOTION_TOL_MS);
        // Bases dont la liaison avec la référence coupable a vu le même mouvement.
        let others: Vec<String> = match &c {
            Culprit::Reference(r) => j
                .iter()
                .filter(|(_, rr, t, v)| {
                    rr == r
                        && (t - now_ms).abs() <= MOTION_TOL_MS
                        && gnss_engine::motion::same_jump(v, &jump)
                })
                .map(|(b, _, _, _)| b.clone())
                .collect(),
            _ => Vec::new(),
        };
        (c, others)
    };
    let (who, msg) = motion_message(&c, (base, reference), jump);
    let key = format!("rtk:motion:{who}");
    let data = serde_json::json!({
        "link": format!("{base} <- {reference}"), "jump_enu_m": jump,
        "culprit": match &c { Culprit::Base(_) => "base", Culprit::Reference(_) => "reference", Culprit::Either { .. } => "either" },
    });
    let level = if matches!(c, Culprit::Either { .. }) {
        crate::alerts::Level::Warning
    } else {
        crate::alerts::Level::Critical
    };
    let opened = crate::alerts::raise(
        pool,
        &key,
        level,
        "gnss-ppp",
        Some(&who),
        &msg,
        Some(data.clone()),
    )
    .await;
    if !opened && level == crate::alerts::Level::Critical {
        // Déjà ouverte (par une première liaison, sans coupable) : précisée et relevée.
        let _ = sqlx::query(
            "UPDATE alerts SET message = $2, data = $3, level = 'critical'
              WHERE key = $1 AND resolved_at IS NULL",
        )
        .bind(&key)
        .bind(&msg)
        .bind(&data)
        .execute(pool)
        .await;
    }
    for b in others.iter().filter(|b| *b != &who) {
        crate::alerts::resolve(pool, &format!("rtk:motion:{b}")).await;
    }
    tracing::warn!("RTK {base} ← {reference} : {msg}");
}

/// Le mouvement n'est plus récent (10 min) : alertes de la liaison résolues.
pub async fn motion_cleared(pool: &PgPool, base: &str, reference: &str) {
    for who in [base, reference] {
        crate::alerts::resolve(pool, &format!("rtk:motion:{who}")).await;
    }
}

/// Seconde GPS ronde la plus proche d'une époque, si l'époque en est à moins de
/// `PAIR_TOLERANCE_S` ; `None` pour les époques intermédiaires (flux à 2 Hz et plus).
///
/// Certains récepteurs datent leurs mesures sur leur propre horloge, non asservie : un X20P
/// converti par RTKBase donne des époques à N,999 s. Apparier deux époques à quelques
/// millisecondes d'écart reste exact : chaque station est modélisée à son propre instant.
pub fn pair_key(t: &gnss_engine::time::Epoch) -> Option<i64> {
    if t.frac <= PAIR_TOLERANCE_S {
        Some(t.sec)
    } else if t.frac >= 1.0 - PAIR_TOLERANCE_S {
        Some(t.sec + 1)
    } else {
        None
    }
}

#[derive(Debug, Clone, Serialize)]
pub struct NetworkSummary {
    pub stations: usize,
    pub links: usize,
    pub moved: Vec<String>,
    pub ambiguous: Vec<String>,
}

/// Ajuste le réseau des lignes de base des `NETWORK_WINDOW_MIN` dernières minutes et écrit
/// `base_network`. `warn_m` : seuil de déplacement (horizontal ou vertical).
pub async fn run_network(pool: &PgPool, warn_m: f64) -> anyhow::Result<NetworkSummary> {
    let rows: Vec<Row> = sqlx::query_as(
        "SELECT mountpoint, reference, x, y, z, ref_x, ref_y, ref_z FROM base_rtk
          WHERE at > now() - make_interval(mins => $1) AND fixed AND sigma_u < 0.03
            AND x IS NOT NULL AND ref_x IS NOT NULL AND reference IS NOT NULL",
    )
    .bind(NETWORK_WINDOW_MIN)
    .fetch_all(pool)
    .await?;
    // Positions déclarées actuelles des stations concernées.
    let names: Vec<String> = {
        let mut v: Vec<String> = rows
            .iter()
            .flat_map(|r| [r.mountpoint.clone(), r.reference.clone()])
            .collect();
        v.sort();
        v.dedup();
        v
    };
    // Positions déclarées : dans leur repère (pour écrire position + déplacement) et ramenées au
    // repère du réseau (pour comparer des vecteurs entre bases déclarées dans des repères
    // différents, ≈ 1 m d'écart ITRF2020/ETRF2000 en 2026).
    let now = gnss_engine::time::Epoch::from_unix_utc(horodate::Horodate::now().timestamp() as f64);
    let net_frame = crate::ppp::network_frame();
    let mut own: HashMap<String, [f64; 3]> = HashMap::new();
    let declared: HashMap<String, [f64; 3]> =
        sqlx::query_as::<_, (String, f64, f64, f64, Option<String>)>(
            "SELECT mountpoint, ref_x, ref_y, ref_z, ref_frame FROM bases WHERE mountpoint = ANY($1) AND ref_x IS NOT NULL",
        )
        .bind(&names)
        .fetch_all(pool)
        .await?
        .into_iter()
        .map(|(m, x, y, z, f)| {
            own.insert(m.clone(), [x, y, z]);
            let p = crate::ppp::change_frame(
                &[x, y, z],
                crate::ppp::frame_of(f.as_deref()),
                net_frame,
                now,
            );
            (m, p)
        })
        .collect();
    let index: HashMap<&str, usize> = names
        .iter()
        .filter(|n| declared.contains_key(*n))
        .enumerate()
        .map(|(i, n)| (n.as_str(), i))
        .collect();
    let stations: Vec<&str> = {
        let mut v: Vec<(&str, usize)> = index.iter().map(|(n, i)| (*n, *i)).collect();
        v.sort_by_key(|x| x.1);
        v.into_iter().map(|x| x.0).collect()
    };
    // Une observation par liaison : médiane des écarts, recalculés sur les positions déclarées
    // actuelles ; écart-type robuste (MAD), plancher dans l'ajustement.
    let mut per_link: BTreeMap<(String, String), Vec<[f64; 3]>> = BTreeMap::new();
    for r in &rows {
        let (Some(pb), Some(pa)) = (declared.get(&r.mountpoint), declared.get(&r.reference)) else {
            continue;
        };
        let v = [
            (r.x - r.ref_x) - (pb[0] - pa[0]),
            (r.y - r.ref_y) - (pb[1] - pa[1]),
            (r.z - r.ref_z) - (pb[2] - pa[2]),
        ];
        per_link
            .entry((r.mountpoint.clone(), r.reference.clone()))
            .or_default()
            .push(v);
    }
    let mut links = Vec::new();
    let mut n_obs = vec![0usize; stations.len()];
    for ((to, from), vs) in &per_link {
        if vs.len() < 3 {
            continue;
        }
        let (Some(&ti), Some(&fi)) = (index.get(to.as_str()), index.get(from.as_str())) else {
            continue;
        };
        let mut l = [0.0; 3];
        let mut mad: f64 = 0.0;
        for k in 0..3 {
            let mut c: Vec<f64> = vs.iter().map(|v| v[k]).collect();
            l[k] = median(&mut c);
            let mut dev: Vec<f64> = vs.iter().map(|v| (v[k] - l[k]).abs()).collect();
            mad = mad.max(1.4826 * median(&mut dev));
        }
        n_obs[ti] += vs.len();
        n_obs[fi] += vs.len();
        links.push(Link {
            from: fi,
            to: ti,
            l,
            sigma: mad,
        });
    }
    let res = network::adjust(stations.len(), &links, &NetworkConfig::default());
    let mut summary = NetworkSummary {
        stations: 0,
        links: links.len(),
        moved: vec![],
        ambiguous: vec![],
    };
    let mut max_res = vec![0.0f64; stations.len()];
    for (l, r) in links.iter().zip(&res.link_residuals) {
        max_res[l.to] = max_res[l.to].max(*r);
        max_res[l.from] = max_res[l.from].max(*r);
    }
    let mut kept: Vec<String> = Vec::new();
    for (i, name) in stations.iter().enumerate() {
        let st = &res.stations[i];
        if st.n_links == 0 {
            continue;
        }
        let p = own[*name];
        let enu = Geodetic::from_ecef(&p).to_enu(&st.u);
        let off = enu[0].hypot(enu[1]) > warn_m || enu[2].abs() > warn_m;
        let verdict = match (off, st.identifiable, st.prior_weight < 0.5) {
            (true, true, true) => "moved",
            (true, false, _) => "ambiguous",
            _ => "stable",
        };
        match verdict {
            "moved" => summary.moved.push(name.to_string()),
            "ambiguous" => summary.ambiguous.push(name.to_string()),
            _ => {}
        }
        sqlx::query(
            "INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs, component_size, identifiable, max_link_residual)
             VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14)
             ON CONFLICT (mountpoint) DO UPDATE SET updated_at = now(), verdict = $2, de = $3, dn = $4, du = $5, x = $6, y = $7, z = $8,
               prior_weight = $9, n_links = $10, n_obs = $11, component_size = $12, identifiable = $13, max_link_residual = $14",
        )
        .bind(*name)
        .bind(verdict)
        .bind(enu[0])
        .bind(enu[1])
        .bind(enu[2])
        .bind(p[0] + st.u[0])
        .bind(p[1] + st.u[1])
        .bind(p[2] + st.u[2])
        .bind(st.prior_weight)
        .bind(st.n_links as i32)
        .bind(n_obs[i] as i32)
        .bind(st.component_size as i32)
        .bind(st.identifiable)
        .bind(max_res[i])
        .execute(pool)
        .await?;
        // Historique : un point toutes les 10 minutes.
        sqlx::query(
            "INSERT INTO base_network_history (mountpoint, verdict, de, dn, du, prior_weight)
             SELECT $1, $2, $3, $4, $5, $6
              WHERE NOT EXISTS (SELECT 1 FROM base_network_history WHERE mountpoint = $1 AND at > now() - interval '10 minutes')",
        )
        .bind(*name)
        .bind(verdict)
        .bind(enu[0])
        .bind(enu[1])
        .bind(enu[2])
        .bind(st.prior_weight)
        .execute(pool)
        .await?;
        kept.push(name.to_string());
    }
    summary.stations = kept.len();
    sqlx::query("DELETE FROM base_network WHERE NOT (mountpoint = ANY($1))")
        .bind(&kept)
        .execute(pool)
        .await?;
    Ok(summary)
}

fn median(v: &mut [f64]) -> f64 {
    v.sort_by(|a, b| a.total_cmp(b));
    let n = v.len();
    if n == 0 {
        return 0.0;
    }
    if n % 2 == 1 {
        v[n / 2]
    } else {
        (v[n / 2 - 1] + v[n / 2]) / 2.0
    }
}

#[cfg(test)]
mod pair_tests {
    use super::*;
    use gnss_engine::time::Epoch;

    #[test]
    fn appariement_a_la_seconde_la_plus_proche() {
        let e = |sec, frac| Epoch { sec, frac };
        assert_eq!(pair_key(&e(100, 0.0)), Some(100));
        assert_eq!(pair_key(&e(100, 0.001)), Some(100));
        assert_eq!(pair_key(&e(99, 0.999)), Some(100));
        assert_eq!(pair_key(&e(100, 0.5)), None);
        assert_eq!(pair_key(&e(100, 0.2)), None);
    }
}
