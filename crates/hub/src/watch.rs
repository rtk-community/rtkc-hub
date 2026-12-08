//! Surveillance automatique des bases : diagnostic par règles (mouvement d'antenne, réseau
//! internet, équipement, station muette), actions automatiques (rétrogradation, quarantaine,
//! retour à l'actif) et notification du propriétaire.
//!
//! Signaux lus (rien n'est interrogé sur la station elle-même, voir docs/contrat-api/08) :
//! - PPP temps réel (`base_ppp`) : écart soutenu à la référence → antenne déplacée ;
//! - position RTCM 1005 (`stream_qc.pos_dev_m`) : position déclarée changée ;
//! - sessions source : reconnexions fréquentes, latence → réseau internet ;
//! - QC : erreurs CRC, époques manquantes, chute du nombre de satellites → récepteur, câble, antenne ;
//! - silence prolongé → station hors ligne (micro-ordinateur, alimentation ou accès internet).
//!
//! Le verdict est la cause la plus probable, avec une confiance 0–1 ; le détail des indices est
//! conservé (`evidence`) pour que l'opérateur puisse juger.

use crate::alerts::{self, Level};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use sqlx::PgPool;

#[derive(Debug, Clone, Serialize, Deserialize, sqlx::FromRow)]
pub struct WatchConfig {
    pub enabled: bool,
    pub move_warn_m: f64,
    pub move_crit_m: f64,
    pub sustain_min: i32,
    pub auto_degrade: bool,
    pub auto_quarantine: bool,
    pub auto_restore: bool,
    pub notify_owner: bool,
    /// Corriger la position déclarée (moyenne des solutions fixées) quand l'antenne déplacée est
    /// stable depuis `correct_after_h` heures ; la base revient alors à l'actif.
    pub auto_correct: bool,
    pub correct_after_h: f64,
}

pub async fn config(pool: &PgPool) -> anyhow::Result<WatchConfig> {
    Ok(sqlx::query_as(
        "SELECT enabled, move_warn_m, move_crit_m, sustain_min, auto_degrade, auto_quarantine, auto_restore, notify_owner, auto_correct, correct_after_h FROM watch_config WHERE id = 1",
    )
    .fetch_one(pool)
    .await?)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Verdict {
    Ok,
    Moved,
    Network,
    Equipment,
    Silent,
    Unknown,
}

impl Verdict {
    pub fn as_str(&self) -> &'static str {
        match self {
            Verdict::Ok => "ok",
            Verdict::Moved => "moved",
            Verdict::Network => "network",
            Verdict::Equipment => "equipment",
            Verdict::Silent => "silent",
            Verdict::Unknown => "unknown",
        }
    }
}

/// Indices mesurés sur une base.
#[derive(Debug, Default, Clone, Serialize)]
pub struct Evidence {
    /// Solutions PPP fixées et sûres dans la fenêtre, et médiane des écarts (m).
    pub ppp_n: i64,
    pub ppp_dh_med: Option<f64>,
    pub ppp_du_med: Option<f64>,
    /// Part des solutions de la fenêtre hors seuil (0–1).
    pub ppp_off_ratio: Option<f64>,
    /// Médiane des écarts il y a 24 h (même fenêtre) : saut ou dérive.
    pub ppp_dh_prev: Option<f64>,
    /// Origine des écarts de position retenus : « rtk » (ligne de base depuis une voisine, le plus
    /// précis), « ppp » (corrections SSR) ou vide.
    pub pos_source: String,
    /// Écart de la position 1005 à la référence (m).
    pub pos1005_dev_m: Option<f64>,
    /// Sessions source ouvertes dans l'heure (reconnexions).
    pub reconnects_1h: i64,
    /// Latence moyenne (ms) sur 10 min et sa valeur usuelle sur 24 h.
    pub latency_ms: Option<f64>,
    pub latency_ms_24h: Option<f64>,
    /// Taux d'erreurs CRC (0–1) et part d'époques manquantes sur 10 min.
    pub crc_ratio: Option<f64>,
    pub epoch_gap_ratio: Option<f64>,
    /// Satellites moyens sur 10 min et sur 24 h.
    pub sats: Option<f64>,
    pub sats_24h: Option<f64>,
    /// Secondes depuis la dernière donnée.
    pub silent_s: Option<f64>,
    pub state: String,
    pub origin: String,
}

#[derive(Debug, Clone)]
pub struct Diagnosis {
    pub verdict: Verdict,
    pub confidence: f64,
    pub summary: String,
}

/// Règles de diagnostic. Pure, testable.
pub fn diagnose(e: &Evidence, c: &WatchConfig, silent_after_s: f64) -> Diagnosis {
    let dh = e.ppp_dh_med.unwrap_or(0.0);
    let du = e.ppp_du_med.unwrap_or(0.0);
    let off_ratio = e.ppp_off_ratio.unwrap_or(0.0);
    // 1. Station muette : tout le reste est inobservable.
    if let Some(s) = e.silent_s {
        if s > silent_after_s.max(600.0) {
            let cause = if e.reconnects_1h >= 3 {
                "accès internet instable (reconnexions répétées avant le silence)"
            } else {
                "micro-ordinateur, alimentation ou accès internet"
            };
            return Diagnosis {
                verdict: Verdict::Silent,
                confidence: 0.8,
                summary: format!("station hors ligne depuis {} : {cause}", human_duration(s)),
            };
        }
    }
    // 2. Antenne déplacée : écart PPP soutenu (part des solutions hors seuil ≥ 80 %).
    if e.ppp_n >= 3 && off_ratio >= 0.8 && (dh > c.move_warn_m || du.abs() > c.move_warn_m) {
        let kind = match e.ppp_dh_prev {
            Some(p) if (dh - p).abs() < c.move_warn_m / 2.0 => "déplacement stable",
            Some(p) if dh > p + c.move_warn_m => "déplacement récent (saut)",
            _ => "déplacement",
        };
        let crit = dh > c.move_crit_m || du.abs() > c.move_crit_m;
        return Diagnosis {
            verdict: Verdict::Moved,
            confidence: if crit { 0.95 } else { 0.8 },
            summary: format!(
                "antenne déplacée : {kind} de {:.3} m (horizontal) / {:+.3} m (vertical) par {}",
                dh,
                du,
                source_label(&e.pos_source)
            ),
        };
    }
    if let Some(d) = e.pos1005_dev_m {
        if d > 0.5 && e.ppp_n == 0 {
            return Diagnosis {
                verdict: Verdict::Moved,
                confidence: 0.6,
                summary: format!(
                    "position déclarée (RTCM 1005) à {d:.2} m de la référence : antenne déplacée ou nouvelle coordonnée"
                ),
            };
        }
    }
    // 3. Réseau internet : reconnexions ou latence anormale, sans erreurs de trame.
    let crc = e.crc_ratio.unwrap_or(0.0);
    let lat_bad = match (e.latency_ms, e.latency_ms_24h) {
        (Some(l), Some(u)) => l > 2000.0 || (u > 0.0 && l > 3.0 * u && l > 500.0),
        (Some(l), None) => l > 2000.0,
        _ => false,
    };
    if (e.reconnects_1h >= 4 || lat_bad) && crc < 0.005 {
        let mut parts = Vec::new();
        if e.reconnects_1h >= 4 {
            parts.push(format!("{} reconnexions en une heure", e.reconnects_1h));
        }
        if lat_bad {
            parts.push(format!(
                "latence {:.0} ms (habituellement {:.0} ms)",
                e.latency_ms.unwrap_or(0.0),
                e.latency_ms_24h.unwrap_or(0.0)
            ));
        }
        return Diagnosis {
            verdict: Verdict::Network,
            confidence: if e.reconnects_1h >= 4 && lat_bad {
                0.85
            } else {
                0.65
            },
            summary: format!("accès internet dégradé : {}", parts.join(", ")),
        };
    }
    // 4. Équipement : trames corrompues (câble, port série), époques manquantes (récepteur),
    //    chute des satellites (antenne, câble d'antenne, masque).
    let gaps = e.epoch_gap_ratio.unwrap_or(0.0);
    let sats_drop = match (e.sats, e.sats_24h) {
        (Some(s), Some(u)) => u >= 8.0 && s < 0.6 * u,
        _ => false,
    };
    if crc >= 0.01 || gaps >= 0.2 || sats_drop {
        let mut parts = Vec::new();
        if crc >= 0.01 {
            parts.push(format!(
                "{:.1} % de trames corrompues (câble ou liaison série du récepteur)",
                crc * 100.0
            ));
        }
        if gaps >= 0.2 {
            parts.push(format!(
                "{:.0} % d'époques manquantes (récepteur ou micro-ordinateur saturé)",
                gaps * 100.0
            ));
        }
        if sats_drop {
            parts.push(format!(
                "{:.0} satellites contre {:.0} habituellement (antenne, câble d'antenne ou masque)",
                e.sats.unwrap_or(0.0),
                e.sats_24h.unwrap_or(0.0)
            ));
        }
        return Diagnosis {
            verdict: Verdict::Equipment,
            confidence: if parts.len() > 1 { 0.8 } else { 0.6 },
            summary: format!("équipement : {}", parts.join(", ")),
        };
    }
    if e.silent_s.is_none() && e.ppp_n == 0 && e.sats.is_none() {
        return Diagnosis {
            verdict: Verdict::Unknown,
            confidence: 0.0,
            summary: "pas assez d'observations (QC ou PPP inactifs)".into(),
        };
    }
    Diagnosis {
        verdict: Verdict::Ok,
        confidence: 0.9,
        summary: if e.ppp_n > 0 {
            format!(
                "stable : écart {} {:.3} m (horizontal) / {:+.3} m (vertical)",
                source_short(&e.pos_source),
                dh,
                du
            )
        } else {
            "flux régulier, pas de signe de déplacement".into()
        },
    }
}

fn human_duration(s: f64) -> String {
    if s < 3600.0 {
        format!("{:.0} min", s / 60.0)
    } else if s < 86400.0 {
        format!("{:.1} h", s / 3600.0)
    } else {
        format!("{:.1} j", s / 86400.0)
    }
}

#[derive(sqlx::FromRow)]
struct BaseRow {
    mountpoint: String,
    state: String,
    origin: String,
    owner_id: Option<i64>,
    silent_s: Option<f64>,
    reconnects_1h: i64,
    pos1005_dev_m: Option<f64>,
    latency_ms: Option<f64>,
    latency_ms_24h: Option<f64>,
    crc_ratio: Option<f64>,
    epoch_gap_ratio: Option<f64>,
    sats: Option<f64>,
    sats_24h: Option<f64>,
    ppp_n: i64,
    ppp_dh_med: Option<f64>,
    ppp_du_med: Option<f64>,
    ppp_off_ratio: Option<f64>,
    ppp_dh_prev: Option<f64>,
    rtk_n: i64,
    rtk_dh_med: Option<f64>,
    rtk_du_med: Option<f64>,
    rtk_off_ratio: Option<f64>,
    rtk_dh_prev: Option<f64>,
    net_verdict: Option<String>,
    net_de: Option<f64>,
    net_dn: Option<f64>,
    net_du: Option<f64>,
    net_n: Option<i32>,
    net_identifiable: Option<bool>,
    rtk_links: i64,
}

fn source_label(s: &str) -> &'static str {
    match s {
        "rtk" => "ligne de base RTK",
        "réseau" => "ajustement du réseau de lignes de base",
        _ => "PPP",
    }
}

fn source_short(s: &str) -> &'static str {
    match s {
        "rtk" => "RTK",
        "réseau" => "réseau",
        _ => "PPP",
    }
}

/// Un passage de surveillance sur toutes les bases suivies. Rend les changements d'état
/// automatiques (mountpoint, nouvel état) pour que l'appelant resynchronise le caster.
/// `common` : verdicts en mode commun sur le réseau (agent réseau, `fleet`) : ni action
/// automatique, ni alerte au-delà de l'information (sauf « déplacée », annotée).
pub async fn run_once(
    pool: &PgPool,
    silent_after_s: f64,
    common: &crate::fleet::CommonMode,
) -> anyhow::Result<Vec<(String, String)>> {
    let c = config(pool).await?;
    let mut changes = Vec::new();
    if !c.enabled {
        return Ok(changes);
    }
    let rows: Vec<BaseRow> = sqlx::query_as(
        r#"SELECT b.mountpoint, b.state, b.origin, b.owner_id,
           CASE WHEN b.last_seen_at IS NULL THEN NULL ELSE extract(epoch FROM now() - b.last_seen_at)::float8 END AS silent_s,
           (SELECT count(*) FROM sessions s WHERE s.kind = 'source' AND s.mountpoint = b.mountpoint AND s.started_at > now() - interval '1 hour') ::bigint AS reconnects_1h,
           (SELECT q.pos_dev_m FROM stream_qc q WHERE q.mountpoint = b.mountpoint ORDER BY q.at DESC LIMIT 1) AS pos1005_dev_m,
           (SELECT avg(latency_ms_avg) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes') ::float8 AS latency_ms,
           (SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY latency_ms_avg) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '24 hours' AND q.at < now() - interval '1 hour') ::float8 AS latency_ms_24h,
           (SELECT CASE WHEN sum(frames) > 0 THEN sum(crc_errors)::float8 / sum(frames) END FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes') ::float8 AS crc_ratio,
           (SELECT CASE WHEN sum(window_s) > 0 AND EXISTS (SELECT 1 FROM stream_qc o WHERE o.mountpoint = b.mountpoint AND o.at > now() - interval '24 hours' AND o.epochs > 0)
                THEN greatest(0, 1 - sum(epochs)::float8 / sum(window_s)) END FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes' AND q.frames > 0) ::float8 AS epoch_gap_ratio,
           (SELECT avg((SELECT sum(v::text::float8) FROM jsonb_each(q.sats) kv(k, v))) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes' AND q.frames > 0) ::float8 AS sats,
           (SELECT avg((SELECT sum(v::text::float8) FROM jsonb_each(q.sats) kv(k, v))) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '24 hours' AND q.at < now() - interval '1 hour' AND q.frames > 0) ::float8 AS sats_24h,
           p.n AS ppp_n, p.dh_med AS ppp_dh_med, p.du_med AS ppp_du_med, p.off_ratio AS ppp_off_ratio, pp.dh_prev AS ppp_dh_prev,
           k.n AS rtk_n, k.dh_med AS rtk_dh_med, k.du_med AS rtk_du_med, k.off_ratio AS rtk_off_ratio, kp.dh_prev AS rtk_dh_prev,
           (SELECT count(*) FROM base_rtk_links l WHERE l.mountpoint = b.mountpoint)::bigint AS rtk_links,
           nw.verdict AS net_verdict, nw.de AS net_de, nw.dn AS net_dn, nw.du AS net_du, nw.n_obs AS net_n, nw.identifiable AS net_identifiable
         FROM bases b
         LEFT JOIN base_network nw ON nw.mountpoint = b.mountpoint AND nw.updated_at > now() - interval '5 minutes'
         LEFT JOIN LATERAL (
           SELECT count(*)::bigint AS n,
                  percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn)) ::float8 AS dh_med,
                  percentile_cont(0.5) WITHIN GROUP (ORDER BY du) ::float8 AS du_med,
                  avg(CASE WHEN sqrt(de*de + dn*dn) > $2 OR abs(du) > $2 THEN 1.0 ELSE 0.0 END)::float8 AS off_ratio
             FROM base_ppp x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
              AND x.sigma_u IS NOT NULL AND x.sigma_u < 0.05 AND x.at > now() - make_interval(mins => $1)
         ) p ON true
         LEFT JOIN LATERAL (
           SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn)) ::float8 AS dh_prev
             FROM base_ppp x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
              AND x.at BETWEEN now() - interval '24 hours' - make_interval(mins => $1) AND now() - interval '24 hours'
         ) pp ON true
         LEFT JOIN LATERAL (
           SELECT count(*)::bigint AS n,
                  percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn))::float8 AS dh_med,
                  percentile_cont(0.5) WITHIN GROUP (ORDER BY du)::float8 AS du_med,
                  avg(CASE WHEN sqrt(de*de + dn*dn) > $2 OR abs(du) > $2 THEN 1.0 ELSE 0.0 END)::float8 AS off_ratio
             FROM base_rtk x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
              AND x.reference = (SELECT reference FROM base_rtk_state s WHERE s.mountpoint = b.mountpoint)
              AND x.sigma_u IS NOT NULL AND x.sigma_u < 0.03 AND x.at > now() - make_interval(mins => $1)
         ) k ON true
         LEFT JOIN LATERAL (
           SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn))::float8 AS dh_prev
             FROM base_rtk x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
              AND x.reference = (SELECT reference FROM base_rtk_state s WHERE s.mountpoint = b.mountpoint)
              AND x.at BETWEEN now() - interval '24 hours' - make_interval(mins => $1) AND now() - interval '24 hours'
         ) kp ON true
         WHERE b.state IN ('active', 'degraded', 'quarantine') AND (b.origin = 'local' OR b.qc_enabled OR b.ppp_enabled OR b.rtk_enabled)"#,
    )
    .bind(c.sustain_min)
    .bind(c.move_warn_m)
    .fetch_all(pool)
    .await?;
    for r in rows {
        // Position : l'ajustement réseau (plusieurs voisines, station déplacée identifiée) prime ;
        // à défaut la liaison RTK principale, puis le PPP.
        let use_net = r.net_identifiable == Some(true) && r.net_n.unwrap_or(0) >= 3;
        // Liaison principale seule : seulement si la base n'a qu'une voisine. Avec plusieurs
        // liaisons, une référence fausse ferait conclure à tort ; on attend l'ajustement réseau.
        let use_rtk = r.rtk_n >= 3 && r.rtk_n >= r.ppp_n / 4 && r.rtk_links <= 1;
        let mut e = Evidence {
            ppp_n: if use_rtk { r.rtk_n } else { r.ppp_n },
            ppp_dh_med: if use_rtk { r.rtk_dh_med } else { r.ppp_dh_med },
            ppp_du_med: if use_rtk { r.rtk_du_med } else { r.ppp_du_med },
            ppp_off_ratio: if use_rtk {
                r.rtk_off_ratio
            } else {
                r.ppp_off_ratio
            },
            ppp_dh_prev: if use_rtk {
                r.rtk_dh_prev
            } else {
                r.ppp_dh_prev
            },
            pos_source: if use_rtk {
                "rtk".into()
            } else if r.ppp_n > 0 {
                "ppp".into()
            } else {
                String::new()
            },
            pos1005_dev_m: r.pos1005_dev_m,
            reconnects_1h: r.reconnects_1h,
            latency_ms: r.latency_ms,
            latency_ms_24h: r.latency_ms_24h,
            crc_ratio: r.crc_ratio,
            epoch_gap_ratio: r.epoch_gap_ratio,
            sats: r.sats,
            sats_24h: r.sats_24h,
            silent_s: r.silent_s,
            state: r.state.clone(),
            origin: r.origin.clone(),
        };
        if use_net {
            let (de, dn, du) = (
                r.net_de.unwrap_or(0.0),
                r.net_dn.unwrap_or(0.0),
                r.net_du.unwrap_or(0.0),
            );
            e.ppp_n = r.net_n.unwrap_or(0) as i64;
            e.ppp_dh_med = Some(de.hypot(dn));
            e.ppp_du_med = Some(du);
            e.ppp_off_ratio = Some(if r.net_verdict.as_deref() == Some("moved") {
                1.0
            } else {
                0.0
            });
            e.ppp_dh_prev = None;
            e.pos_source = "réseau".into();
        }
        let d = diagnose(&e, &c, silent_after_s);
        let note = common.note(d.verdict.as_str());
        if let Some(st) = apply(pool, &c, &r.mountpoint, &r.state, r.owner_id, &e, &d, note).await?
        {
            changes.push((r.mountpoint.clone(), st));
        }
    }
    Ok(changes)
}

/// Enregistre le verdict, gère alertes et actions automatiques ; rend le nouvel état s'il a changé.
#[allow(clippy::too_many_arguments)]
async fn apply(
    pool: &PgPool,
    c: &WatchConfig,
    mp: &str,
    state: &str,
    owner_id: Option<i64>,
    e: &Evidence,
    d: &Diagnosis,
    common: Option<&str>,
) -> anyhow::Result<Option<String>> {
    // Mode commun sur le réseau : le verdict est gardé, annoté ; aucune action automatique.
    let annotated;
    let d = match common {
        Some(n) => {
            annotated = Diagnosis {
                summary: format!("{} — {n}", d.summary),
                ..d.clone()
            };
            &annotated
        }
        None => d,
    };
    let mut new_state = None;
    let prev: Option<(String, Option<String>, Option<String>, f64)> = sqlx::query_as(
        "SELECT verdict, last_action, prior_state, extract(epoch FROM now() - since)::float8 FROM base_watch WHERE mountpoint = $1",
    )
    .bind(mp)
    .fetch_optional(pool)
    .await?;
    let prev_verdict = prev.as_ref().map(|p| p.0.as_str()).unwrap_or("unknown");
    let last_action = prev.as_ref().and_then(|p| p.1.clone());
    let prior_state = prev.as_ref().and_then(|p| p.2.clone());
    let verdict_age_s = prev.as_ref().map(|p| p.3).unwrap_or(0.0);
    let changed = prev_verdict != d.verdict.as_str();
    let evidence = serde_json::to_value(e).unwrap_or(Value::Null);
    sqlx::query(
        "INSERT INTO base_watch (mountpoint, verdict, confidence, summary, evidence, since, updated_at)
         VALUES ($1, $2, $3, $4, $5, now(), now())
         ON CONFLICT (mountpoint) DO UPDATE SET verdict = $2, confidence = $3, summary = $4, evidence = $5, updated_at = now(),
           since = CASE WHEN base_watch.verdict = $2 THEN base_watch.since ELSE now() END",
    )
    .bind(mp)
    .bind(d.verdict.as_str())
    .bind(d.confidence)
    .bind(&d.summary)
    .bind(&evidence)
    .execute(pool)
    .await?;

    // Changement de référence déclaré par la station (document 9) dans les 7 derniers jours :
    // l'écart est attendu, il ne donne ni alerte « antenne déplacée » ni action automatique.
    let declared: Option<(horodate::Horodate, String)> = if d.verdict == Verdict::Moved {
        sqlx::query_as(
            "SELECT effective_at, reason FROM station_reference_declarations
              WHERE mountpoint = $1 AND effective_at > now() - interval '7 days'
                AND effective_at < now() + interval '1 hour'
              ORDER BY effective_at DESC LIMIT 1",
        )
        .bind(mp)
        .fetch_optional(pool)
        .await?
    } else {
        None
    };
    let expected_move = declared.is_some();

    // Alerte par verdict (une clé par base ; la clé change avec le verdict).
    let owner = json!({ "owner_id": owner_id, "verdict": d.verdict.as_str(), "confidence": d.confidence, "notify_owner": c.notify_owner });
    for v in [
        Verdict::Moved,
        Verdict::Network,
        Verdict::Equipment,
        Verdict::Silent,
    ] {
        let key = format!("watch:{}:{mp}", v.as_str());
        if d.verdict == v && v == Verdict::Moved && expected_move {
            let (at, reason) = declared.clone().unwrap_or_default();
            alerts::resolve(pool, &key).await;
            alerts::raise(
                pool,
                &format!("watch:declared:{mp}"),
                Level::Info,
                "surveillance",
                Some(mp),
                &format!(
                    "écart attendu : changement de référence déclaré par la station ({reason}, effectif le {}) ; {}",
                    at.format("%d/%m/%Y %H:%M UTC"),
                    d.summary
                ),
                Some(owner.clone()),
            )
            .await;
            continue;
        }
        if v == Verdict::Moved {
            alerts::resolve(pool, &format!("watch:declared:{mp}")).await;
        }
        // Station muette : l'agent réseau (`fleet`) lit les verdicts du passage précédent, donc
        // voit un mode commun une minute après ; sans ce délai, une panne du hub ou du caster
        // levait une alerte critique par base avant d'être reconnue (et les envoyait toutes).
        if d.verdict == v && v == Verdict::Silent && common.is_none() && prev_verdict != "silent" {
            continue;
        }
        if d.verdict == v {
            let level = if common.is_some() {
                if v == Verdict::Moved {
                    Level::Warning
                } else {
                    Level::Info
                }
            } else if v == Verdict::Moved && d.confidence >= 0.9 || v == Verdict::Silent {
                Level::Critical
            } else {
                Level::Warning
            };
            alerts::raise(
                pool,
                &key,
                level,
                "surveillance",
                Some(mp),
                &d.summary,
                Some(owner.clone()),
            )
            .await;
            // Mode commun reconnu après l'ouverture : l'alerte de la base redescend à son niveau.
            if common.is_some() {
                alerts::demote(pool, &key, level, &d.summary).await;
            }
        } else {
            alerts::resolve(pool, &key).await;
        }
    }

    // Actions automatiques : seulement pour un déplacement d'antenne avéré par PPP ou RTK.
    let moved_sure = d.verdict == Verdict::Moved
        && d.confidence >= 0.8
        && e.ppp_n >= 3
        && !expected_move
        && common.is_none();
    // Correction : antenne déplacée, écart stable depuis `correct_after_h` (même verdict, même
    // écart qu'il y a 24 h ou verdict assez ancien), base rétrogradée par nous → la moyenne des
    // solutions fixées devient la position déclarée, la base revient à l'actif.
    let stable = match e.ppp_dh_prev {
        Some(p) => (e.ppp_dh_med.unwrap_or(0.0) - p).abs() < c.move_warn_m / 2.0,
        None => verdict_age_s >= c.correct_after_h * 3600.0,
    };
    if c.auto_correct
        && moved_sure
        && prev_verdict == "moved"
        && stable
        && verdict_age_s >= c.correct_after_h * 3600.0
        && matches!(
            last_action.as_deref(),
            Some("degraded") | Some("quarantine")
        )
    {
        if let Some((pos, n, src)) = corrected_position(pool, mp, &e.pos_source).await? {
            let mut tx = pool.begin().await?;
            sqlx::query("SELECT set_config('hub.actor', 'watch', true), set_config('hub.reason', 'corrected', true)")
                .execute(&mut *tx)
                .await?;
            sqlx::query("UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = $5, state = 'active', updated_at = now() WHERE mountpoint = $1")
                .bind(mp)
                .bind(pos[0])
                .bind(pos[1])
                .bind(pos[2])
                .bind(format!("auto-{src}"))
                .execute(&mut *tx)
                .await?;
            tx.commit().await?;
            sqlx::query("UPDATE base_watch SET last_action = 'corrected', action_at = now(), prior_state = NULL WHERE mountpoint = $1")
                .bind(mp)
                .execute(pool)
                .await?;
            for key in [format!("watch:moved:{mp}"), format!("ppp:offset:{mp}")] {
                alerts::resolve(pool, &key).await;
            }
            alerts::raise(
                pool,
                &format!("watch:action:{mp}:{}", horodate::Horodate::now().timestamp()),
                Level::Warning,
                "surveillance",
                Some(mp),
                &format!(
                    "position déclarée corrigée automatiquement de {:.3} m (horizontal) / {:+.3} m (vertical) d'après {n} solutions {src} fixées ; base rétablie",
                    e.ppp_dh_med.unwrap_or(0.0),
                    e.ppp_du_med.unwrap_or(0.0)
                ),
                Some(owner.clone()),
            )
            .await;
            tracing::warn!(
                mountpoint = mp,
                "surveillance : position corrigée automatiquement ({src}, {n} solutions)"
            );
            return Ok(Some("active".into()));
        }
    }
    if moved_sure && state == "active" {
        let crit = d.confidence >= 0.95;
        let target = if crit && c.auto_quarantine {
            Some("quarantine")
        } else if c.auto_degrade {
            Some("degraded")
        } else {
            None
        };
        if let Some(t) = target {
            set_state(pool, mp, t, "moved").await?;
            new_state = Some(t.to_string());
            sqlx::query("UPDATE base_watch SET last_action = $2, action_at = now(), prior_state = $3 WHERE mountpoint = $1")
                .bind(mp)
                .bind(t)
                .bind(state)
                .execute(pool)
                .await?;
            alerts::raise(
                pool,
                &format!(
                    "watch:action:{mp}:{}",
                    horodate::Horodate::now().timestamp()
                ),
                Level::Warning,
                "surveillance",
                Some(mp),
                &format!(
                    "base passée automatiquement en « {} » : {}",
                    if t == "quarantine" {
                        "quarantaine"
                    } else {
                        "dégradée"
                    },
                    d.summary
                ),
                Some(owner.clone()),
            )
            .await;
            tracing::warn!(mountpoint = mp, etat = t, "surveillance : {}", d.summary);
        }
    } else if moved_sure
        && state == "degraded"
        && c.auto_quarantine
        && d.confidence >= 0.95
        && last_action.as_deref() == Some("degraded")
    {
        set_state(pool, mp, "quarantine", "moved").await?;
        new_state = Some("quarantine".into());
        sqlx::query("UPDATE base_watch SET last_action = 'quarantine', action_at = now() WHERE mountpoint = $1")
            .bind(mp)
            .execute(pool)
            .await?;
    } else if d.verdict == Verdict::Ok
        && c.auto_restore
        && matches!(
            last_action.as_deref(),
            Some("degraded") | Some("quarantine")
        )
        && state != "active"
        && prior_state.as_deref() == Some("active")
        && e.ppp_n >= 3
    {
        set_state(pool, mp, "active", "restored").await?;
        new_state = Some("active".into());
        sqlx::query("UPDATE base_watch SET last_action = 'restored', action_at = now(), prior_state = NULL WHERE mountpoint = $1")
            .bind(mp)
            .execute(pool)
            .await?;
        alerts::raise(
            pool,
            &format!(
                "watch:action:{mp}:{}",
                horodate::Horodate::now().timestamp()
            ),
            Level::Info,
            "surveillance",
            Some(mp),
            "base rétablie automatiquement : position de nouveau conforme à la référence",
            Some(owner),
        )
        .await;
        tracing::info!(mountpoint = mp, "surveillance : base rétablie");
    }
    if changed {
        tracing::info!(
            mountpoint = mp,
            verdict = d.verdict.as_str(),
            "surveillance : {}",
            d.summary
        );
    }
    Ok(new_state)
}

/// Position corrigée : moyenne des solutions fixées de la ligne de base RTK (si c'est la source
/// retenue) ou du PPP, avec au moins 30 solutions.
async fn corrected_position(
    pool: &PgPool,
    mp: &str,
    source: &str,
) -> anyhow::Result<Option<([f64; 3], i32, &'static str)>> {
    type Row = (Option<f64>, Option<f64>, Option<f64>, Option<i32>);
    if source == "réseau" {
        let r: Option<Row> = sqlx::query_as(
            "SELECT x, y, z, n_obs FROM base_network WHERE mountpoint = $1 AND identifiable AND verdict = 'moved'",
        )
        .bind(mp)
        .fetch_optional(pool)
        .await?;
        return Ok(match r {
            Some((Some(x), Some(y), Some(z), Some(n))) if n >= 20 => Some(([x, y, z], n, "réseau")),
            _ => None,
        });
    }
    let (table, label) = if source == "rtk" {
        ("base_rtk_state", "RTK")
    } else {
        ("base_ppp_state", "PPP")
    };
    let r: Option<Row> = sqlx::query_as(sqlx::AssertSqlSafe(format!(
        "SELECT mean_x, mean_y, mean_z, mean_n FROM {table} WHERE mountpoint = $1"
    )))
    .bind(mp)
    .fetch_optional(pool)
    .await?;
    Ok(match r {
        Some((Some(x), Some(y), Some(z), Some(n))) if n >= 30 => Some(([x, y, z], n, label)),
        _ => None,
    })
}

async fn set_state(pool: &PgPool, mp: &str, state: &str, reason: &str) -> anyhow::Result<()> {
    // Auteur et motif lus par le déclencheur de l'événement state_changed (document 11).
    let mut tx = pool.begin().await?;
    sqlx::query(
        "SELECT set_config('hub.actor', 'watch', true), set_config('hub.reason', $1, true)",
    )
    .bind(reason)
    .execute(&mut *tx)
    .await?;
    sqlx::query("UPDATE bases SET state = $2, updated_at = now() WHERE mountpoint = $1")
        .bind(mp)
        .bind(state)
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    let key = format!(
        "base:state:{mp}:{state}:{}",
        horodate::Horodate::now().timestamp()
    );
    alerts::raise(
        pool,
        &key,
        Level::Info,
        "base",
        Some(mp),
        &format!("état → {state} (surveillance automatique)"),
        None,
    )
    .await;
    alerts::resolve(pool, &key).await;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cfg() -> WatchConfig {
        WatchConfig {
            enabled: true,
            move_warn_m: 0.05,
            move_crit_m: 0.20,
            sustain_min: 10,
            auto_degrade: true,
            auto_quarantine: false,
            auto_restore: true,
            notify_owner: true,
            auto_correct: false,
            correct_after_h: 6.0,
        }
    }

    #[test]
    fn deplacement_par_ppp() {
        let e = Evidence {
            ppp_n: 20,
            ppp_dh_med: Some(0.12),
            ppp_du_med: Some(0.01),
            ppp_off_ratio: Some(0.95),
            ppp_dh_prev: Some(0.004),
            ..Default::default()
        };
        let d = diagnose(&e, &cfg(), 60.0);
        assert_eq!(d.verdict, Verdict::Moved);
        assert!(d.summary.contains("saut"), "{}", d.summary);
        let e2 = Evidence {
            ppp_dh_med: Some(0.30),
            ..e.clone()
        };
        assert!(diagnose(&e2, &cfg(), 60.0).confidence >= 0.95);
        // Écart ponctuel (20 % des solutions) : pas un déplacement.
        let e3 = Evidence {
            ppp_off_ratio: Some(0.2),
            ppp_dh_med: Some(0.01),
            ..e
        };
        assert_eq!(diagnose(&e3, &cfg(), 60.0).verdict, Verdict::Ok);
    }

    #[test]
    fn reseau_equipement_silence() {
        let net = Evidence {
            reconnects_1h: 6,
            latency_ms: Some(300.0),
            latency_ms_24h: Some(250.0),
            crc_ratio: Some(0.0),
            sats: Some(20.0),
            ..Default::default()
        };
        assert_eq!(diagnose(&net, &cfg(), 60.0).verdict, Verdict::Network);
        let eq = Evidence {
            crc_ratio: Some(0.03),
            sats: Some(20.0),
            ..Default::default()
        };
        assert_eq!(diagnose(&eq, &cfg(), 60.0).verdict, Verdict::Equipment);
        let ant = Evidence {
            sats: Some(5.0),
            sats_24h: Some(22.0),
            crc_ratio: Some(0.0),
            ..Default::default()
        };
        let d = diagnose(&ant, &cfg(), 60.0);
        assert_eq!(d.verdict, Verdict::Equipment);
        assert!(d.summary.contains("antenne"));
        let silent = Evidence {
            silent_s: Some(4000.0),
            reconnects_1h: 5,
            ..Default::default()
        };
        let d = diagnose(&silent, &cfg(), 60.0);
        assert_eq!(d.verdict, Verdict::Silent);
        assert!(d.summary.contains("instable"));
        let none = Evidence::default();
        assert_eq!(diagnose(&none, &cfg(), 60.0).verdict, Verdict::Unknown);
    }
}
