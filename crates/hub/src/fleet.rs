//! Agent réseau du hub (6/11 ; « IA interne avec plusieurs agents pour le contrôle et le suivi,
//! sans IA externe payante, en corrélation avec le hub »).
//!
//! Chaque Station de RTK Community fait tourner ses propres agents (signal, flux, matériel, position,
//! enregistrements, coordinateur) et rend leurs diagnostics dans la télémétrie (champ `agents` :
//! classes, familles, niveaux, confiance ; ni texte libre, ni adresse, ni coordonnée). Le hub,
//! lui, juge chaque base par ses propres mesures (`watch` : PPP, RTK, QC, sessions).
//!
//! L'agent réseau rapproche les deux, d'une base à l'autre : une même **famille** de constat vue au
//! même moment sur au moins deux bases et au moins 30 % des bases suivies est un **mode commun**,
//! dont la cause est extérieure aux stations (constellation, ionosphère, caster central, réseau
//! du hub, corrections PPP). Trois effets :
//!
//! 1. chaque station reçoit le contexte (`GET /station/fleet-context`, sans le nom des autres
//!    bases) : ses agents disent alors « commun à N bases, rien à faire ici » au lieu d'accuser
//!    l'antenne ;
//! 2. la surveillance automatique (`watch`) ne prend aucune action automatique (rétrogradation,
//!    quarantaine, correction de position) sur un verdict en mode commun, et ses alertes par base
//!    passent au niveau information (sauf « antenne déplacée », gardée mais annotée) ;
//! 3. une alerte du hub `fleet:<famille>` est levée pour les opérateurs, résolue d'elle-même.
//!
//! Tout est calculé en base de données, sans modèle externe ni clé ; les opérateurs voient le
//! détail (`GET /api/v1/fleet/agents`), les comptes IA aussi (dans le résumé de situation).

use crate::sync::Recover;
use std::collections::{BTreeMap, BTreeSet};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use horodate::Horodate;
use serde::Serialize;
use serde_json::{json, Value};
use sqlx::{PgPool, Row};

use crate::alerts::{self, Level};

/// Part minimale des bases touchées pour parler de mode commun (au moins deux bases).
pub const COMMON_RATIO: f64 = 0.3;
const CACHE: Duration = Duration::from_secs(30);

#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct Event {
    pub family: String,
    pub label: String,
    pub cause: String,
    pub level: &'static str,
    pub count: u32,
    pub total: u32,
    /// Bases touchées (pour les opérateurs seulement ; jamais rendues à une station).
    pub mountpoints: Vec<String>,
    /// D'où vient le constat : `stations` (leurs agents), `hub` (ses mesures), ou les deux.
    pub sources: Vec<&'static str>,
}

#[derive(Debug, Clone, Serialize, Default)]
pub struct StationAgents {
    pub mountpoint: String,
    pub at_utc: Option<String>,
    pub diagnoses: Vec<Value>,
    pub learning_ratio: Option<f64>,
}

#[derive(Debug, Clone, Serialize, Default)]
pub struct Fleet {
    pub at_utc: String,
    /// Bases jugées par la surveillance du hub (5 dernières minutes).
    pub watched: u32,
    /// Stations qui rendent leurs agents (15 dernières minutes).
    pub reporting: u32,
    pub events: Vec<Event>,
    pub stations: Vec<StationAgents>,
}

/// Verdicts de `watch` en mode commun : (bases touchées, bases suivies, note).
#[derive(Debug, Clone, Default)]
pub struct CommonMode {
    pub verdicts: BTreeMap<String, (u32, u32, String)>,
}

impl CommonMode {
    pub fn note(&self, verdict: &str) -> Option<&str> {
        self.verdicts.get(verdict).map(|(_, _, n)| n.as_str())
    }
}

/// Famille d'un verdict de la surveillance du hub.
pub fn verdict_family(v: &str) -> Option<&'static str> {
    match v {
        "moved" => Some("position"),
        "network" => Some("flux.latency"),
        "equipment" => Some("materiel.equipment"),
        "silent" => Some("hub.silent"),
        _ => None,
    }
}

fn sys_name(s: &str) -> &str {
    match s {
        "G" => "GPS",
        "R" => "GLONASS",
        "E" => "Galileo",
        "C" => "BeiDou",
        "J" => "QZSS",
        "S" => "SBAS",
        "I" => "NavIC",
        x => x,
    }
}

/// Libellé, cause probable et niveau d'un mode commun.
pub fn describe(family: &str) -> (String, String, &'static str) {
    let (head, arg) = family
        .split_once(':')
        .map_or((family, None), |(h, a)| (h, Some(a)));
    let (l, c, lv): (String, &str, &'static str) = match head {
        "signal.cn0" => ("C/N0 en baisse".into(), "ionosphère (scintillation), météo spatiale, ou neige et pluie verglaçante sur une région", "info"),
        "signal.sats" => ("moins de satellites que d'habitude".into(), "constellation réduite (satellites en maintenance), ionosphère, ou corrections de flux retirées", "info"),
        "signal.sys" => (format!("{} absent", sys_name(arg.unwrap_or("?"))), "constellation indisponible ou en maintenance (avis NANU, NAGU, CSNO), ou mise à jour commune de firmware", "warning"),
        "signal.band" => (format!("bande {} affaiblie", arg.unwrap_or("?")), "brouillage régional ou signal retiré par la constellation", "warning"),
        "flux.caster" => ("caster injoignable".into(), "caster central ou son accès réseau en panne", "critical"),
        "flux.caster_refused" => ("refus du caster".into(), "comptes ou points de montage du caster central modifiés", "critical"),
        "flux.internet" => ("accès internet coupé".into(), "panne d'un fournisseur d'accès commun ou du réseau électrique local", "warning"),
        "flux.receiver" => ("récepteurs muets ou qui décrochent".into(), "mise à jour commune (firmware, système) ou panne électrique", "warning"),
        "flux.latency" => ("latence ou réseau dégradé".into(), "réseau entre les bases et le hub (fournisseur, tunnel, serveur du hub)", "warning"),
        "materiel.power" => ("alimentation".into(), "réseau électrique local (micro-coupures)", "warning"),
        "materiel.temp" => ("chaleur".into(), "épisode de forte chaleur", "info"),
        "materiel.equipment" => ("équipement (QC)".into(), "cause commune côté flux : décodage du hub, corrections ou caster", "warning"),
        "position" => ("antennes déplacées".into(), "corrections PPP/SSR fausses, référence du réseau ou repère changé : ce ne sont pas les antennes", "critical"),
        "hub.silent" => ("bases muettes".into(), "côté hub ou caster (service arrêté, pare-feu, certificat) : les stations ne sont pas en cause", "critical"),
        h => (h.to_string(), "cause commune à plusieurs bases", "info"),
    };
    (l, c.to_string(), lv)
}

fn is_common(count: usize, total: usize) -> bool {
    count >= 2 && total >= 2 && count as f64 >= COMMON_RATIO * total as f64
}

/// Rapprochement, pur et testable. `watch` : (base, verdict, indices) des 5 dernières minutes ;
/// `stations` : (base, champ `agents` de la télémétrie, date) des 15 dernières minutes.
pub fn correlate(
    watch: &[(String, String, Value)],
    stations: &[(String, Value, Option<Horodate>)],
) -> (Vec<Event>, Vec<StationAgents>) {
    let mut fam: BTreeMap<String, (BTreeSet<String>, BTreeSet<&'static str>)> = BTreeMap::new();
    let watched: BTreeSet<String> = watch.iter().map(|w| w.0.clone()).collect();
    let reporting: BTreeSet<String> = stations.iter().map(|s| s.0.clone()).collect();
    let mut hub_fams: BTreeSet<String> = BTreeSet::new();
    let mut st_fams: BTreeSet<String> = BTreeSet::new();
    for (mp, verdict, ev) in watch {
        if let Some(f) = verdict_family(verdict) {
            let e = fam.entry(f.to_string()).or_default();
            e.0.insert(mp.clone());
            e.1.insert("hub");
            hub_fams.insert(f.to_string());
        }
        // Chute du nombre de satellites mesurée par le hub, quel que soit le verdict.
        if let (Some(s), Some(s24)) = (ev["sats"].as_f64(), ev["sats_24h"].as_f64()) {
            if s24 >= 8.0 && s < 0.7 * s24 {
                let e = fam.entry("signal.sats".into()).or_default();
                e.0.insert(mp.clone());
                e.1.insert("hub");
                hub_fams.insert("signal.sats".into());
            }
        }
    }
    let mut per = Vec::new();
    for (mp, a, at) in stations {
        let diags: Vec<Value> = a["diagnoses"].as_array().cloned().unwrap_or_default();
        for d in &diags {
            if let Some(f) = d["family"]
                .as_str()
                .filter(|f| !f.is_empty() && f.len() <= 64)
            {
                let e = fam.entry(f.to_string()).or_default();
                e.0.insert(mp.clone());
                e.1.insert("stations");
                st_fams.insert(f.to_string());
            }
        }
        per.push(StationAgents {
            mountpoint: mp.clone(),
            at_utc: at.map(|t| t.to_rfc3339_secs()),
            diagnoses: diags,
            learning_ratio: a["learning_ratio"].as_f64(),
        });
    }
    let mut events = Vec::new();
    for (f, (mps, srcs)) in fam {
        let mut base: BTreeSet<&String> = BTreeSet::new();
        if hub_fams.contains(&f) {
            base.extend(watched.iter());
        }
        if st_fams.contains(&f) {
            base.extend(reporting.iter());
        }
        let total = base.len();
        if !is_common(mps.len(), total) {
            continue;
        }
        let (label, cause, level) = describe(&f);
        events.push(Event {
            family: f,
            label,
            cause,
            level,
            count: mps.len() as u32,
            total: total as u32,
            mountpoints: mps.into_iter().collect(),
            sources: srcs.into_iter().collect(),
        });
    }
    events.sort_by(|a, b| b.count.cmp(&a.count).then(a.family.cmp(&b.family)));
    (events, per)
}

/// Modes communs qui concernent les verdicts de `watch`.
pub fn common_mode(f: &Fleet) -> CommonMode {
    let mut c = CommonMode::default();
    for v in ["moved", "network", "equipment", "silent"] {
        let Some(fam) = verdict_family(v) else {
            continue;
        };
        if let Some(e) = f.events.iter().find(|e| e.family == fam) {
            c.verdicts.insert(
                v.to_string(),
                (
                    e.count,
                    e.total,
                    format!(
                        "mode commun : {} bases sur {} au même moment ({}) ; cause probable : {}",
                        e.count, e.total, e.label, e.cause
                    ),
                ),
            );
        }
    }
    c
}

static CACHED: Mutex<Option<(Instant, Fleet)>> = Mutex::new(None);

/// Calcul complet (base de données), gardé 30 s.
pub async fn compute(pool: &PgPool) -> anyhow::Result<Fleet> {
    if let Some((t, f)) = CACHED.recover().as_ref() {
        if t.elapsed() < CACHE {
            return Ok(f.clone());
        }
    }
    let f = compute_fresh(pool).await?;
    *CACHED.recover() = Some((Instant::now(), f.clone()));
    Ok(f)
}

pub async fn compute_fresh(pool: &PgPool) -> anyhow::Result<Fleet> {
    let w = sqlx::query(
        "SELECT w.mountpoint, w.verdict, w.evidence FROM base_watch w JOIN bases b USING (mountpoint)
          WHERE w.updated_at > now() - interval '5 minutes'
            AND b.state IN ('active', 'degraded', 'quarantine')",
    )
    .fetch_all(pool)
    .await?;
    let watch: Vec<(String, String, Value)> = w
        .iter()
        .map(|r| {
            (
                r.get("mountpoint"),
                r.get("verdict"),
                r.get::<Option<Value>, _>("evidence").unwrap_or(Value::Null),
            )
        })
        .collect();
    let s = sqlx::query(
        // Par base, la dernière télémétrie du quart d'heure : lue par l'index (base, date). L'ancien
        // `DISTINCT ON` sur toute la table parcourait tout l'historique de la télémétrie.
        "SELECT b.mountpoint, t.at, t.agents FROM bases b
          CROSS JOIN LATERAL (
            SELECT at, data->'agents' AS agents FROM telemetry
             WHERE mountpoint = b.mountpoint AND at > now() - interval '15 minutes' AND data ? 'agents'
             ORDER BY at DESC LIMIT 1) t
          ORDER BY b.mountpoint",
    )
    .fetch_all(pool)
    .await?;
    let stations: Vec<(String, Value, Option<Horodate>)> = s
        .iter()
        .map(|r| {
            (
                r.get("mountpoint"),
                r.get::<Option<Value>, _>("agents").unwrap_or(Value::Null),
                Some(r.get("at")),
            )
        })
        .collect();
    let (events, per) = correlate(&watch, &stations);
    Ok(Fleet {
        at_utc: Horodate::now().to_rfc3339_secs(),
        watched: watch.len() as u32,
        reporting: stations.len() as u32,
        events,
        stations: per,
    })
}

/// Un passage (boucle du back-office, avant `watch`) : alertes `fleet:*` levées ou résolues,
/// modes communs rendus à la surveillance.
pub async fn tick(pool: &PgPool) -> anyhow::Result<CommonMode> {
    let f = compute_fresh(pool).await?;
    *CACHED.recover() = Some((Instant::now(), f.clone()));
    let open: Vec<String> = sqlx::query_scalar(
        "SELECT key FROM alerts WHERE key LIKE 'fleet:%' AND resolved_at IS NULL",
    )
    .fetch_all(pool)
    .await?;
    let mut now_keys = BTreeSet::new();
    for e in &f.events {
        let key = format!("fleet:{}", e.family);
        now_keys.insert(key.clone());
        let level = match e.level {
            "critical" => Level::Critical,
            "warning" => Level::Warning,
            _ => Level::Info,
        };
        if alerts::raise(
            pool,
            &key,
            level,
            "agents",
            None,
            &format!(
                "mode commun sur le réseau : {} sur {} bases sur {} ; cause probable : {}",
                e.label, e.count, e.total, e.cause
            ),
            Some(
                json!({"family": e.family, "count": e.count, "total": e.total,
                        "mountpoints": e.mountpoints, "sources": e.sources}),
            ),
        )
        .await
        {
            tracing::warn!(famille = %e.family, bases = e.count, "agent réseau : mode commun ({})", e.label);
        }
    }
    for k in open.iter().filter(|k| !now_keys.contains(*k)) {
        alerts::resolve(pool, k).await;
        tracing::info!("agent réseau : mode commun résolu ({k})");
    }
    Ok(common_mode(&f))
}

/// Contexte rendu à une station : familles en mode commun, sans le nom des autres bases.
pub fn station_context(f: &Fleet, mp: &str) -> Value {
    json!({
        "reporting": f.reporting,
        "watched": f.watched,
        "events": f.events.iter().map(|e| json!({
            "family": e.family, "label": e.label, "cause": e.cause, "level": e.level,
            "count": e.count, "total": e.total, "sources": e.sources,
            "includes_you": e.mountpoints.iter().any(|m| m == mp),
        })).collect::<Vec<_>>(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn st(mp: &str, fams: &[&str]) -> (String, Value, Option<Horodate>) {
        (
            mp.into(),
            json!({"v": 1, "diagnoses": fams.iter().map(|f| json!({"class": "x", "family": f, "level": "warning"})).collect::<Vec<_>>()}),
            None,
        )
    }

    #[test]
    fn mode_commun_des_stations() {
        // GLONASS absent sur 4 stations sur 6 : mode commun ; antenne d'une seule : local.
        let s = vec![
            st("A", &["signal.sys:R"]),
            st("B", &["signal.sys:R", "signal.cn0"]),
            st("C", &["signal.sys:R"]),
            st("D", &["signal.sys:R"]),
            st("E", &[]),
            st("F", &[]),
        ];
        let (ev, per) = correlate(&[], &s);
        assert_eq!(per.len(), 6);
        assert_eq!(ev.len(), 1, "{ev:?}");
        assert_eq!(ev[0].family, "signal.sys:R");
        assert_eq!((ev[0].count, ev[0].total), (4, 6));
        assert!(ev[0].label.contains("GLONASS"));
        let f = Fleet {
            reporting: 6,
            events: ev,
            ..Default::default()
        };
        let c = station_context(&f, "E");
        assert_eq!(c["events"][0]["includes_you"], false);
        assert!(!c.to_string().contains("\"A\""), "pas de nom d'autre base");
    }

    #[test]
    fn verdicts_du_hub_et_actions_suspendues() {
        // 3 bases « déplacées » sur 5 en même temps : ce sont les corrections, pas les antennes.
        let w: Vec<(String, String, Value)> = ["A", "B", "C", "D", "E"]
            .iter()
            .enumerate()
            .map(|(i, m)| {
                (
                    m.to_string(),
                    if i < 3 { "moved" } else { "ok" }.to_string(),
                    Value::Null,
                )
            })
            .collect();
        let (ev, _) = correlate(&w, &[]);
        assert_eq!(ev[0].family, "position");
        let f = Fleet {
            watched: 5,
            events: ev,
            ..Default::default()
        };
        let c = common_mode(&f);
        assert!(c.note("moved").unwrap().contains("3 bases sur 5"));
        assert!(c.note("silent").is_none());
        // Une seule base déplacée : rien de commun.
        let w1: Vec<(String, String, Value)> = vec![
            ("A".into(), "moved".into(), Value::Null),
            ("B".into(), "ok".into(), Value::Null),
            ("C".into(), "ok".into(), Value::Null),
        ];
        assert!(correlate(&w1, &[]).0.is_empty());
    }

    #[test]
    fn sources_croisees() {
        // Le hub mesure moins de satellites sur A et B ; la station C le dit elle-même.
        let w = vec![
            (
                "A".to_string(),
                "ok".to_string(),
                json!({"sats": 12.0, "sats_24h": 24.0}),
            ),
            (
                "B".to_string(),
                "ok".to_string(),
                json!({"sats": 13.0, "sats_24h": 23.0}),
            ),
            (
                "C".to_string(),
                "ok".to_string(),
                json!({"sats": 22.0, "sats_24h": 23.0}),
            ),
            (
                "D".to_string(),
                "ok".to_string(),
                json!({"sats": 22.0, "sats_24h": 22.0}),
            ),
        ];
        let s = vec![st("C", &["signal.sats"])];
        let (ev, _) = correlate(&w, &s);
        let e = ev.iter().find(|e| e.family == "signal.sats").unwrap();
        assert_eq!((e.count, e.total), (3, 4));
        assert_eq!(e.sources, vec!["hub", "stations"]);
    }
}
