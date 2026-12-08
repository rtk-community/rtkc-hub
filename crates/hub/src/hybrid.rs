//! Couplage RTK + PPP des bases suivies (`gnss_engine::hybrid`, repris du projet un agent), branché
//! dans `gnss-ppp live` : la tâche PPP d'une base et ses tâches RTK (une par liaison) déposent
//! leurs solutions ici ; à chaque solution PPP, la solution RTK de la même époque (tolérance
//! explicite, jamais d'extrapolation) lui est appariée, et le coupleur de la base rend une position
//! couplée ou un refus motivé.
//!
//! Ce que le couplage apporte au hub n'est pas d'abord une position (les deux branches sont déjà
//! au millimètre) : c'est un **contrôle indépendant** entre deux chaînes de calcul (PPP : produits
//! SSR ; RTK : base voisine). Un désaccord persistant (χ² au-delà du seuil pendant dix minutes)
//! signale une base qui bouge, une référence voisine fausse ou un produit SSR défaillant, sans
//! attendre le levé de la nuit. La sortie ne rétroagit sur aucun des filtres.
//!
//! Les deux branches arrivent dans le repère de la base et au point de sa référence (les tâches
//! PPP et RTK les y ramènent déjà) : le coupleur n'a donc ni repère ni excentrement à changer.

use crate::sync::Recover;
use std::collections::{HashMap, VecDeque};
use std::sync::Mutex;

use gnss_engine::frames::RefFrame;
use gnss_engine::hybrid::{sigma_hu, Branch, Coupler, Kind, Mode, Output, Point, Policy, Refusal};
use gnss_engine::ppp::Solution;
use gnss_engine::time::Epoch;
use serde::Serialize;
use sqlx::PgPool;

use crate::alerts::{self, Level};

/// Solutions gardées par base et par branche, pour l'appariement à la même époque : jusqu'à dix
/// minutes (une branche peut prendre du retard sur l'autre, le PPP surtout, qui résout ses
/// ambiguïtés à chaque époque) et au plus ce nombre d'entrées.
const RING: usize = 1_500;
const RING_S: f64 = 600.0;
/// Une époque PPP est couplée dès que les solutions RTK ont dépassé son époque (elles arrivent en
/// ordre, souvent après le PPP, qui n'attend qu'un seul flux) ; sans aucune solution RTK, elle
/// n'est couplée seule qu'une fois les branches avancées de ce délai (s), jamais extrapolée.
const GRACE_S: f64 = 10.0;
/// Écriture de l'état toutes les 5 s, de l'historique toutes les 30 s.
const STATE_EVERY_MS: i64 = 5_000;
const LOG_EVERY_MS: i64 = 30_000;
/// Désaccord persistant au-delà de cette durée : alerte.
pub const INCONSISTENT_ALERT_MS: i64 = 600_000;

#[derive(Debug, Clone, Default, Serialize)]
pub struct Counters {
    pub n_fused: u64,
    pub n_single: u64,
    pub n_inconsistent: u64,
    pub n_refused: u64,
}

struct Slot {
    coupler: Coupler,
    rtk: VecDeque<(String, Branch)>,
    ppp: VecDeque<Branch>,
    /// Époque la plus récente déposée, toutes branches confondues, et côté RTK seul.
    newest: Option<Epoch>,
    newest_rtk: Option<Epoch>,
    /// Dernier couplage rendu : époque, voisine RTK appariée, résultat.
    last: Option<(Epoch, Option<String>, Result<Output, Refusal>)>,
    counters: Counters,
    last_fused_ms: Option<i64>,
    inconsistent_since_ms: Option<i64>,
    last_state_ms: i64,
    last_log_ms: i64,
}

impl Slot {
    fn new(frame: RefFrame) -> Self {
        Slot {
            coupler: Coupler::new(Policy {
                frame,
                point: Point::Arp,
                ..Policy::default()
            }),
            rtk: VecDeque::new(),
            ppp: VecDeque::new(),
            newest: None,
            newest_rtk: None,
            last: None,
            counters: Counters::default(),
            last_fused_ms: None,
            inconsistent_since_ms: None,
            last_state_ms: 0,
            last_log_ms: 0,
        }
    }

    fn seen(&mut self, t: Epoch) {
        if self.newest.is_none_or(|n| t.diff(n) > 0.0) {
            self.newest = Some(t);
        }
    }

    /// Couple, dans l'ordre des époques, chaque solution PPP qui a sa solution RTK (la mieux
    /// déterminée s'il y en a plusieurs) ou qui a assez attendu ; jamais d'extrapolation.
    fn settle(&mut self, now_ms: i64) {
        let tol = self.coupler.policy.epoch_tol_s;
        while let Some(p) = self.ppp.front() {
            let t = p.t;
            let rtk = self
                .rtk
                .iter()
                .filter(|(_, r)| (r.t.diff(t)).abs() <= tol)
                .min_by(|(_, x), (_, y)| {
                    let tr = |c: &[[f64; 3]; 3]| c[0][0] + c[1][1] + c[2][2];
                    tr(&x.cov).total_cmp(&tr(&y.cov))
                })
                .cloned();
            // Les solutions RTK ont dépassé cette époque : ce qui devait arriver est arrivé.
            let rtk_passed = self.newest_rtk.is_some_and(|n| n.diff(t) > tol);
            let aged = self.newest.is_some_and(|n| n.diff(t) >= GRACE_S);
            if !rtk_passed && !aged {
                break;
            }
            let Some(p) = self.ppp.pop_front() else {
                break;
            };
            self.rtk.retain(|(_, r)| r.t.diff(t) > tol);
            let result = self
                .coupler
                .step(t, rtk.as_ref().map(|(_, r)| r), Some(&p), None);
            match &result {
                Ok(o) if o.mode == Mode::Fused => {
                    self.counters.n_fused += 1;
                    self.last_fused_ms = Some(now_ms);
                    self.inconsistent_since_ms = None;
                }
                Ok(_) => self.counters.n_single += 1,
                Err(Refusal::Inconsistent { .. }) => {
                    self.counters.n_inconsistent += 1;
                    self.inconsistent_since_ms.get_or_insert(now_ms);
                }
                Err(_) => self.counters.n_refused += 1,
            }
            self.last = Some((t, rtk.map(|(r, _)| r), result));
        }
    }
}

/// Une époque de couplage à écrire.
#[derive(Debug, Clone)]
pub struct Step {
    pub mountpoint: String,
    pub t: Epoch,
    pub rtk_reference: Option<String>,
    pub result: Result<Output, Refusal>,
    pub counters: Counters,
    pub last_fused_ms: Option<i64>,
    pub inconsistent_since_ms: Option<i64>,
    /// Écrire aussi l'historique.
    pub log: bool,
}

impl Step {
    pub fn mode(&self) -> &'static str {
        match &self.result {
            Ok(o) => match o.mode {
                Mode::Fused => "fused",
                Mode::RtkOnly => "rtk_only",
                Mode::PppOnly => "ppp_only",
            },
            Err(Refusal::Inconsistent { .. }) => "inconsistent",
            Err(_) => "refused",
        }
    }

    /// Branches écartées ou motif du refus, en clair.
    pub fn detail(&self) -> String {
        match &self.result {
            Ok(o) => o
                .dropped
                .iter()
                .map(|(k, r)| format!("{} écarté : {r}", kind_name(*k)))
                .collect::<Vec<_>>()
                .join(" ; "),
            Err(e) => e.to_string(),
        }
    }
}

fn kind_name(k: Kind) -> &'static str {
    match k {
        Kind::Rtk => "RTK",
        Kind::Ppp => "PPP",
    }
}

/// Dépôt des branches de toutes les bases du service.
#[derive(Default)]
pub struct HybridHub {
    slots: Mutex<HashMap<String, Slot>>,
}

impl HybridHub {
    /// Branche à partir d'une solution du moteur, déjà dans `frame` et au point de la référence.
    /// « Fixation partielle » au sens du coupleur : moins de la moitié des ambiguïtés candidates
    /// fixées (le moteur fixe couramment le plus grand bloc sûr, un ou deux satellites restant
    /// flottants ; la covariance en rend compte, et le critère de solidité suit).
    pub fn branch(kind: Kind, s: &Solution, frame: RefFrame) -> Branch {
        let partial =
            s.ar.as_ref()
                .is_some_and(|a| a.fixed && a.n_fixed * 2 < a.n_candidates);
        Branch {
            kind,
            t: s.t,
            pos: s.pos,
            cov: s.cov,
            frame,
            point: Point::Arp,
            fixed: s.fixed,
            partial,
            generation: 0,
        }
    }

    /// Solution RTK d'une liaison (`reference` : base voisine). Couple au passage les solutions
    /// PPP en attente de cette époque.
    pub fn on_rtk(&self, mp: &str, reference: &str, b: Branch) {
        let now_ms = horodate::Horodate::now().timestamp_millis();
        let mut slots = self.slots.recover();
        let slot = slots
            .entry(mp.to_string())
            .or_insert_with(|| Slot::new(b.frame));
        if slot.coupler.policy.frame != b.frame {
            *slot = Slot::new(b.frame);
        }
        slot.seen(b.t);
        if slot.newest_rtk.is_none_or(|n| b.t.diff(n) > 0.0) {
            slot.newest_rtk = Some(b.t);
        }
        slot.rtk.push_back((reference.to_string(), b));
        while slot.rtk.len() > RING {
            slot.rtk.pop_front();
        }
        if let Some(n) = slot.newest_rtk {
            while slot.rtk.front().is_some_and(|(_, r)| n.diff(r.t) > RING_S) {
                slot.rtk.pop_front();
            }
        }
        slot.settle(now_ms);
    }

    /// Référence ou repère de la base changés : coupleur neuf (rien de l'ancien n'est comparable).
    pub fn reset(&self, mp: &str) {
        self.slots.recover().remove(mp);
    }

    /// Solution PPP : déposée puis couplée à la solution RTK de la même époque (ou seule, après
    /// le délai de grâce). `Some` quand l'état est à écrire (toutes les 5 s, dernier couplage
    /// rendu) ; `None` aussi tant qu'aucune solution RTK n'est jamais arrivée pour la base.
    pub fn on_ppp(&self, mp: &str, b: Branch, now_ms: i64) -> Option<Step> {
        let mut slots = self.slots.recover();
        let slot = slots
            .entry(mp.to_string())
            .or_insert_with(|| Slot::new(b.frame));
        if slot.coupler.policy.frame != b.frame {
            *slot = Slot::new(b.frame);
        }
        // Base sans liaison RTK (ou pas encore) : rien à coupler, rien à écrire.
        if slot.rtk.is_empty() && slot.last.is_none() {
            return None;
        }
        slot.seen(b.t);
        slot.ppp.push_back(b);
        while slot.ppp.len() > RING {
            slot.ppp.pop_front();
        }
        slot.settle(now_ms);
        let (t, rtk_reference, result) = slot.last.clone()?;
        if now_ms - slot.last_state_ms < STATE_EVERY_MS {
            return None;
        }
        slot.last_state_ms = now_ms;
        let log = now_ms - slot.last_log_ms >= LOG_EVERY_MS;
        if log {
            slot.last_log_ms = now_ms;
        }
        Some(Step {
            mountpoint: mp.to_string(),
            t,
            rtk_reference,
            result,
            counters: slot.counters.clone(),
            last_fused_ms: slot.last_fused_ms,
            inconsistent_since_ms: slot.inconsistent_since_ms,
            log,
        })
    }
}

/// Écrit l'état (et l'historique) du couplage d'une base ; lève ou résout l'alerte de désaccord.
/// `declared` : référence déclarée de la base dans son repère, pour l'écart ENU.
pub async fn store(pool: &PgPool, step: &Step, declared: Option<[f64; 3]>) -> anyhow::Result<()> {
    let mp = &step.mountpoint;
    let at = horodate::Horodate::from_timestamp(step.t.to_unix_utc() as i64, 0);
    let ms_to_ts = |ms: Option<i64>| ms.and_then(horodate::Horodate::from_timestamp_millis);
    let (pos, cov, omega, score, threshold, frame) = match &step.result {
        Ok(o) => (
            Some(o.pos),
            Some(o.cov),
            o.omega_rtk,
            o.score,
            Some(o.threshold),
            Some(o.frame),
        ),
        Err(Refusal::Inconsistent { score, threshold }) => {
            (None, None, None, Some(*score), Some(*threshold), None)
        }
        Err(_) => (None, None, None, None, None, None),
    };
    let (sh, su) = match (&pos, &cov) {
        (Some(p), Some(c)) => {
            let (h, u) = sigma_hu(p, c);
            (Some(h), Some(u))
        }
        _ => (None, None),
    };
    let d = match (&pos, declared) {
        (Some(p), Some(r)) => Some(crate::ppp::offset_enu(p, &r)),
        _ => None,
    };
    let mode = step.mode();
    let detail = step.detail();
    sqlx::query(
        "INSERT INTO base_hybrid_state (mountpoint, updated_at, at, mode, detail, frame, x, y, z, sigma_h, sigma_u,
            omega_rtk, score, threshold, rtk_reference, de, dn, du, n_fused, n_single, n_inconsistent, n_refused,
            last_fused_at, inconsistent_since)
         VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21, $22, $23)
         ON CONFLICT (mountpoint) DO UPDATE SET updated_at = now(), at = $2, mode = $3, detail = $4, frame = $5,
            x = $6, y = $7, z = $8, sigma_h = $9, sigma_u = $10, omega_rtk = $11, score = $12, threshold = $13,
            rtk_reference = $14, de = $15, dn = $16, du = $17, n_fused = $18, n_single = $19, n_inconsistent = $20,
            n_refused = $21, last_fused_at = $22, inconsistent_since = $23",
    )
    .bind(mp)
    .bind(at)
    .bind(mode)
    .bind(&detail)
    .bind(frame)
    .bind(pos.map(|p| p[0]))
    .bind(pos.map(|p| p[1]))
    .bind(pos.map(|p| p[2]))
    .bind(sh)
    .bind(su)
    .bind(omega)
    .bind(score)
    .bind(threshold)
    .bind(&step.rtk_reference)
    .bind(d.map(|d| d[0]))
    .bind(d.map(|d| d[1]))
    .bind(d.map(|d| d[2]))
    .bind(step.counters.n_fused as i64)
    .bind(step.counters.n_single as i64)
    .bind(step.counters.n_inconsistent as i64)
    .bind(step.counters.n_refused as i64)
    .bind(ms_to_ts(step.last_fused_ms))
    .bind(ms_to_ts(step.inconsistent_since_ms))
    .execute(pool)
    .await?;
    if step.log {
        sqlx::query(
            "INSERT INTO base_hybrid (mountpoint, at, mode, detail, de, dn, du, sigma_h, sigma_u, score, omega_rtk)
             VALUES ($1, $2, $3, $11, $4, $5, $6, $7, $8, $9, $10)",
        )
        .bind(mp)
        .bind(at)
        .bind(mode)
        .bind(d.map(|d| d[0]))
        .bind(d.map(|d| d[1]))
        .bind(d.map(|d| d[2]))
        .bind(sh)
        .bind(su)
        .bind(score)
        .bind(omega)
        .bind(&detail)
        .execute(pool)
        .await?;
    }
    let key = format!("hybrid:inconsistent:{mp}");
    match step.inconsistent_since_ms {
        Some(since) if step.last_fused_ms.is_none_or(|f| f < since) => {
            let now_ms = horodate::Horodate::now().timestamp_millis();
            if now_ms - since >= INCONSISTENT_ALERT_MS {
                alerts::raise(
                    pool,
                    &key,
                    Level::Warning,
                    "gnss-ppp",
                    Some(mp),
                    &format!(
                        "RTK et PPP en désaccord depuis {} min ({detail}) : base déplacée, référence voisine ou produits SSR à vérifier",
                        (now_ms - since) / 60_000
                    ),
                    Some(serde_json::json!({ "score": score, "threshold": threshold,
                        "rtk_reference": step.rtk_reference })),
                )
                .await;
            }
        }
        _ => {
            alerts::resolve(pool, &key).await;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_engine::models::Geodetic;

    fn sol(t: f64, pos: [f64; 3], sigma: f64, fixed: bool) -> Solution {
        let mut s = Solution {
            t: Epoch::from_unix_utc(t),
            pos,
            cov: [[0.0; 3]; 3],
            sigma_enu: [sigma, sigma, sigma * 1.5],
            ztd_wet: 0.1,
            ztd_sigma: 0.01,
            zhd: 2.3,
            clk: vec![],
            n_sat: 12,
            n_obs: 40,
            n_rejected: 0,
            rms_code: 0.3,
            rms_phase: 0.003,
            epochs: 600,
            fixed,
            ratio: 5.0,
            sats: vec![],
            ar: None,
        };
        for (i, ligne) in s.cov.iter_mut().enumerate().take(3) {
            ligne[i] = sigma * sigma;
        }
        s
    }

    #[test]
    fn appariement_par_epoque_et_desaccord() {
        let hub = HybridHub::default();
        let g = Geodetic {
            lat: 45f64.to_radians(),
            lon: 3f64.to_radians(),
            h: 400.0,
        };
        let p = g.to_ecef();
        let f = RefFrame::Etrf2000;
        let t0 = 1_800_000_000.0;
        let ppp = |t: f64, pos: [f64; 3], fixed: bool| {
            HybridHub::branch(Kind::Ppp, &sol(t0 + t, pos, 0.005, fixed), f)
        };
        let rtk = |t: f64, pos: [f64; 3], sigma: f64| {
            HybridHub::branch(Kind::Rtk, &sol(t0 + t, pos, sigma, true), f)
        };
        // Sans liaison RTK : rien.
        assert!(hub.on_ppp("B", ppp(0.0, p, true), 1_000).is_none());
        // RTK à 1 Hz depuis deux voisines (la seconde mieux déterminée) ; le PPP de l'époque 4
        // est couplé dès que le RTK a dépassé cette époque.
        for k in 0..6 {
            hub.on_rtk("B", "A", rtk(k as f64, p, 0.004));
            hub.on_rtk("B", "C", rtk(k as f64, p, 0.003));
        }
        let step = hub
            .on_ppp("B", ppp(4.0, p, true), 10_000)
            .expect("première écriture");
        assert_eq!(step.mode(), "fused", "{step:?}");
        assert_eq!(step.rtk_reference.as_deref(), Some("C"));
        assert_eq!(step.counters.n_fused, 1);
        assert_eq!(step.t, Epoch::from_unix_utc(t0 + 4.0));
        // PPP avant le RTK de son époque : en attente (l'état réécrit porte encore l'époque 4),
        // puis couplé quand le RTK a dépassé l'époque.
        let step = hub.on_ppp("B", ppp(10.0, p, true), 20_000).unwrap();
        assert_eq!(step.t, Epoch::from_unix_utc(t0 + 4.0));
        assert_eq!(step.counters.n_fused, 1);
        hub.on_rtk("B", "A", rtk(10.0, p, 0.004));
        hub.on_rtk("B", "A", rtk(11.0, p, 0.004));
        let step = hub.on_ppp("B", ppp(11.0, p, true), 26_000).unwrap();
        assert_eq!(step.counters.n_fused, 2, "{step:?}");
        assert_eq!(step.t, Epoch::from_unix_utc(t0 + 10.0));
        // Sans RTK à son époque (le RTK est passé à 14) : couplé seul, jamais extrapolé.
        hub.on_rtk("B", "A", rtk(14.0, p, 0.004));
        let step = hub.on_ppp("B", ppp(12.0, p, true), 32_000).unwrap();
        assert_eq!(step.mode(), "ppp_only", "{step:?}");
        assert!(step.rtk_reference.is_none());
        assert_eq!(step.counters.n_fused, 3, "{step:?}");
        assert_eq!(step.counters.n_single, 1, "{step:?}");
        // PPP flottant : écarté (le coupleur n'admet que des branches solides), RTK seul.
        hub.on_rtk("B", "A", rtk(20.0, p, 0.004));
        hub.on_rtk("B", "A", rtk(21.0, p, 0.004));
        let step = hub.on_ppp("B", ppp(20.0, p, false), 40_000).unwrap();
        assert_eq!(step.mode(), "rtk_only");
        assert!(step.detail().starts_with("PPP écarté"), "{}", step.detail());
        // Désaccord de 10 cm en hauteur entre RTK et PPP : incohérent, daté.
        let mut q = p;
        let up = g.enu_axes().2;
        for i in 0..3 {
            q[i] += 0.10 * up[i];
        }
        hub.on_rtk("B", "A", rtk(30.0, q, 0.004));
        hub.on_rtk("B", "A", rtk(31.0, q, 0.004));
        let step = hub.on_ppp("B", ppp(30.0, p, true), 50_000).unwrap();
        assert_eq!(step.mode(), "inconsistent", "{step:?}");
        assert_eq!(step.inconsistent_since_ms, Some(50_000));
        assert!(step.detail().contains("χ²"), "{}", step.detail());
        // Une écriture au plus toutes les 5 s.
        hub.on_rtk("B", "A", rtk(32.0, q, 0.004));
        assert!(hub.on_ppp("B", ppp(31.0, p, true), 51_000).is_none());
        // Référence changée : coupleur neuf, compteurs remis à zéro.
        hub.reset("B");
        hub.on_rtk("B", "A", rtk(40.0, p, 0.004));
        hub.on_rtk("B", "A", rtk(41.0, p, 0.004));
        let step = hub.on_ppp("B", ppp(40.0, p, true), 60_000).unwrap();
        assert_eq!(step.counters.n_inconsistent, 0);
        assert_eq!(step.mode(), "fused");
        // Sans aucune solution RTK depuis longtemps : couplage seul après le délai de grâce.
        for k in 0..12 {
            hub.on_ppp("B", ppp(50.0 + k as f64, p, true), 70_000 + k * 10_000);
        }
        let step = hub.on_ppp("B", ppp(62.0, p, true), 200_000).unwrap();
        assert_eq!(step.mode(), "ppp_only", "{step:?}");
        assert!(step.t.diff(Epoch::from_unix_utc(t0 + 50.0)) >= 0.0);
    }
}
