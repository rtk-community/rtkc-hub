//! Alertes : ouverture idempotente par clé, résolution, notification (webhook, Telegram).
//!
//! Tout processus (back-office, QC, relais) ouvre ou résout des alertes en base ; le back-office
//! seul les notifie, ce qui évite les doublons d'envoi.

use crate::config::Config;
use crate::sync::Recover;
use serde_json::json;
use sqlx::PgPool;

pub const CHANNEL: &str = "hub_events";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Level {
    Info,
    Warning,
    Critical,
}

impl Level {
    pub fn as_str(&self) -> &'static str {
        match self {
            Level::Info => "info",
            Level::Warning => "warning",
            Level::Critical => "critical",
        }
    }
}

/// Publie un événement temps réel (relayé par le back-office vers les WebSocket).
pub async fn notify_event(pool: &PgPool, event: serde_json::Value) {
    let payload = event.to_string();
    // NOTIFY limite la charge utile à 8000 octets.
    if payload.len() < 7900 {
        let _ = sqlx::query("SELECT pg_notify($1, $2)")
            .bind(CHANNEL)
            .bind(payload)
            .execute(pool)
            .await;
    }
}

/// Ouvre une alerte si aucune n'est déjà ouverte avec cette clé. Retourne vrai si elle est nouvelle.
pub async fn raise(
    pool: &PgPool,
    key: &str,
    level: Level,
    source: &str,
    mountpoint: Option<&str>,
    message: &str,
    data: Option<serde_json::Value>,
) -> bool {
    let r = sqlx::query(
        "INSERT INTO alerts (key, level, source, mountpoint, message, data) VALUES ($1, $2, $3, $4, $5, $6)
         ON CONFLICT (key) WHERE resolved_at IS NULL DO NOTHING",
    )
    .bind(key)
    .bind(level.as_str())
    .bind(source)
    .bind(mountpoint)
    .bind(message)
    .bind(&data)
    .execute(pool)
    .await;
    match r {
        Ok(res) if res.rows_affected() == 1 => {
            tracing::warn!(
                "[alerte {}] {source} {} : {message}",
                level.as_str(),
                mountpoint.unwrap_or("-")
            );
            notify_event(pool, json!({"type": "alert", "key": key, "level": level.as_str(), "source": source, "mountpoint": mountpoint, "message": message})).await;
            true
        }
        Ok(_) => {
            // Déjà ouverte à un niveau plus bas (échéance qui approche, fin d'un mode commun) :
            // elle monte au niveau demandé et repart aux destinataires (audit du 8/11 : une alerte
            // abaissée ou levée tôt restait sinon à son premier niveau, jamais envoyée).
            if escalate(pool, key, level, message).await {
                tracing::warn!(
                    "[alerte relevée à {}] {source} {} : {message}",
                    level.as_str(),
                    mountpoint.unwrap_or("-")
                );
                notify_event(pool, json!({"type": "alert", "key": key, "level": level.as_str(), "source": source, "mountpoint": mountpoint, "message": message})).await;
            }
            false
        }
        Err(e) => {
            tracing::error!("enregistrement d'alerte impossible : {e}");
            false
        }
    }
}

const LEVEL_RANK: &str = "CASE level WHEN 'critical' THEN 3 WHEN 'warning' THEN 2 ELSE 1 END";

fn level_rank(level: Level) -> i32 {
    match level.as_str() {
        "critical" => 3,
        "warning" => 2,
        _ => 1,
    }
}

/// Relève l'alerte ouverte de cette clé au niveau donné (jamais ne l'abaisse) et remplace son
/// message ; les envois sont réarmés. `true` si elle a changé.
pub async fn escalate(pool: &PgPool, key: &str, level: Level, message: &str) -> bool {
    let r = sqlx::query(sqlx::AssertSqlSafe(format!(
        "UPDATE alerts SET level = $2, message = $3, notified_at = NULL, owner_notified_at = NULL
          WHERE key = $1 AND resolved_at IS NULL AND {LEVEL_RANK} < $4"
    )))
    .bind(key)
    .bind(level.as_str())
    .bind(message)
    .bind(level_rank(level))
    .execute(pool)
    .await;
    matches!(r, Ok(x) if x.rows_affected() > 0)
}

/// Résout l'alerte ouverte portant cette clé, s'il y en a une.
pub async fn resolve(pool: &PgPool, key: &str) -> bool {
    // Au plus une alerte ouverte par clé (index unique partiel). La base concernée accompagne
    // l'événement : le temps réel d'un propriétaire est filtré par base.
    let r: Result<Option<Option<String>>, sqlx::Error> = sqlx::query_scalar(
        "UPDATE alerts SET resolved_at = now() WHERE key = $1 AND resolved_at IS NULL RETURNING mountpoint",
    )
    .bind(key)
    .fetch_optional(pool)
    .await;
    match r {
        Ok(Some(mountpoint)) => {
            tracing::info!("[alerte résolue] {key}");
            notify_event(
                pool,
                json!({"type": "alert_resolved", "key": key, "mountpoint": mountpoint}),
            )
            .await;
            true
        }
        _ => false,
    }
}

/// Abaisse l'alerte ouverte de cette clé au niveau donné (jamais ne la relève) et remplace son
/// message ; `true` si elle a changé. Sert au mode commun reconnu après coup : seulement une alerte
/// ouverte depuis peu (une base déjà muette avant la panne commune reste à son niveau), et
/// `raise` la relève dès que le mode commun cesse.
pub async fn demote(pool: &PgPool, key: &str, level: Level, message: &str) -> bool {
    let r = sqlx::query(sqlx::AssertSqlSafe(format!(
        "UPDATE alerts SET level = $2, message = $3
          WHERE key = $1 AND resolved_at IS NULL AND {LEVEL_RANK} > $4
            AND opened_at > now() - interval '20 minutes'"
    )))
    .bind(key)
    .bind(level.as_str())
    .bind(message)
    .bind(level_rank(level))
    .execute(pool)
    .await;
    matches!(r, Ok(x) if x.rows_affected() > 0)
}

/// Ouvre ou résout selon une condition.
#[allow(clippy::too_many_arguments)]
pub async fn set(
    pool: &PgPool,
    active: bool,
    key: &str,
    level: Level,
    source: &str,
    mp: Option<&str>,
    msg: &str,
    data: Option<serde_json::Value>,
) {
    if active {
        raise(pool, key, level, source, mp, msg, data).await;
    } else {
        resolve(pool, key).await;
    }
}

/// Canaux d'une notification.
const CH_WEBHOOK: u8 = 1;
const CH_TELEGRAM: u8 = 2;
const CH_MAIL: u8 = 4;

/// Mémoire des envois en cours (en mémoire du back-office, seul à notifier).
///
/// Sans elle, une alerte dont un canal échoue (webhook en panne) repartait toutes les dix secondes
/// par les canaux qui marchent (Telegram, courriel), indéfiniment ; et le webhook en panne d'un
/// seul propriétaire arrêtait la file de tous les autres, la même alerte revenant toujours en tête.
#[derive(Default)]
struct Deliveries {
    /// (notification de propriétaire ?, alerte, résolution ?) → canaux déjà servis.
    done: std::collections::HashMap<(bool, i64, bool), u8>,
    /// Propriétaire dont un canal échoue → (échecs de suite, prochain essai).
    backoff: std::collections::HashMap<i64, (u32, std::time::Instant)>,
}

impl Deliveries {
    /// Le canal reste-t-il à servir pour cette notification ?
    fn pending(&self, key: (bool, i64, bool), channel: u8) -> bool {
        self.done.get(&key).copied().unwrap_or(0) & channel == 0
    }

    fn sent(&mut self, key: (bool, i64, bool), channel: u8) {
        // Borne de sûreté : la table est vidée au fil des envois réussis.
        if self.done.len() > 10_000 {
            self.done.clear();
        }
        *self.done.entry(key).or_insert(0) |= channel;
    }

    fn forget(&mut self, key: (bool, i64, bool)) {
        self.done.remove(&key);
    }

    /// Échec chez ce propriétaire : nouvel essai après 10 s, 20 s, 40 s… jusqu'à 10 min.
    fn failed(&mut self, owner: i64, now: std::time::Instant) {
        let n = self.backoff.get(&owner).map_or(0, |(n, _)| *n);
        let wait = 10u64.saturating_mul(1u64 << n.min(6)).min(600);
        self.backoff.insert(
            owner,
            (
                n.saturating_add(1),
                now + std::time::Duration::from_secs(wait),
            ),
        );
    }

    fn delivered(&mut self, owner: i64) {
        self.backoff.remove(&owner);
    }

    /// Propriétaires à laisser de côté pour l'instant.
    fn waiting(&self, now: std::time::Instant) -> Vec<i64> {
        self.backoff
            .iter()
            .filter(|(_, (_, at))| *at > now)
            .map(|(id, _)| *id)
            .collect()
    }
}

fn deliveries() -> &'static std::sync::Mutex<Deliveries> {
    static D: std::sync::OnceLock<std::sync::Mutex<Deliveries>> = std::sync::OnceLock::new();
    D.get_or_init(Default::default)
}

#[derive(sqlx::FromRow)]
struct OwnerPending {
    id: i64,
    owner_id: i64,
    level: String,
    mountpoint: Option<String>,
    message: String,
    resolved: bool,
    telegram_chat_id: Option<String>,
    webhook_url: Option<String>,
    email: Option<String>,
}

/// Envoi d'un courriel par SMTP (`SMTP_URL`, `SMTP_FROM`) ; `Ok(false)` si non configuré.
pub async fn send_mail(cfg: &Config, to: &str, subject: &str, body: &str) -> anyhow::Result<bool> {
    use lettre::{AsyncSmtpTransport, AsyncTransport, Message, Tokio1Executor};
    let (Some(url), Some(from)) = (cfg.smtp_url.as_deref(), cfg.smtp_from.as_deref()) else {
        return Ok(false);
    };
    let mailer: AsyncSmtpTransport<Tokio1Executor> =
        AsyncSmtpTransport::<Tokio1Executor>::from_url(url)?.build();
    let msg = Message::builder()
        .from(from.parse()?)
        .to(to.parse()?)
        .subject(subject)
        .body(body.to_string())?;
    mailer.send(msg).await?;
    Ok(true)
}

/// Notification du propriétaire d'une base (ses propres canaux : courriel, Telegram, webhook) :
/// alertes de la surveillance automatique (`surveillance`), silence et état de ses bases.
/// Indépendant des canaux globaux.
async fn notify_owners(pool: &PgPool, cfg: &Config, http: &reqwest::Client) -> anyhow::Result<()> {
    let mail_ok = cfg.smtp_url.is_some() && cfg.smtp_from.is_some();
    let waiting = deliveries().recover().waiting(std::time::Instant::now());
    let rows: Vec<OwnerPending> = sqlx::query_as(
        "SELECT a.id, u.id AS owner_id, a.level, a.mountpoint, a.message, (a.resolved_at IS NOT NULL) AS resolved, u.telegram_chat_id, u.webhook_url, u.email
           FROM alerts a JOIN bases b ON b.mountpoint = a.mountpoint JOIN users u ON u.id = b.owner_id
          WHERE a.owner_notified_at IS NULL AND a.level <> 'info'
            AND a.source IN ('surveillance', 'base', 'ppp', 'qc')
            AND (u.telegram_chat_id IS NOT NULL OR u.webhook_url IS NOT NULL OR (u.email IS NOT NULL AND $1))
            AND (SELECT notify_owner FROM watch_config WHERE id = 1)
            AND NOT (u.id = ANY($2))
          ORDER BY a.id LIMIT 50",
    )
    .bind(mail_ok)
    .bind(waiting)
    .fetch_all(pool)
    .await?;
    // Propriétaires en échec pendant ce passage : leurs autres alertes attendent, pas celles des
    // autres propriétaires.
    let mut failing: std::collections::HashSet<i64> = std::collections::HashSet::new();
    for a in rows {
        if failing.contains(&a.owner_id) {
            continue;
        }
        let key = (true, a.id, a.resolved);
        let todo = |ch: u8| deliveries().recover().pending(key, ch);
        let sent = |ch: u8| deliveries().recover().sent(key, ch);
        let mp = a.mountpoint.as_deref().unwrap_or("?");
        let text = format!(
            "{} Votre base {mp} — {}{}",
            match (a.resolved, a.level.as_str()) {
                (true, _) => "✅",
                (_, "critical") => "🔴",
                _ => "🟠",
            },
            if a.resolved { "résolu — " } else { "" },
            a.message
        );
        let mut ok = true;
        if let Some(url) = a
            .webhook_url
            .as_deref()
            .filter(|u| !u.trim().is_empty() && todo(CH_WEBHOOK))
        {
            let body = json!({"text": text, "level": a.level, "mountpoint": a.mountpoint, "resolved": a.resolved, "message": a.message});
            if http
                .post(url)
                .json(&body)
                .send()
                .await
                .map(|r| r.status().is_success())
                .unwrap_or(false)
            {
                sent(CH_WEBHOOK);
            } else {
                ok = false;
            }
        }
        if let (Some(tok), Some(chat)) = (
            &cfg.telegram_token,
            a.telegram_chat_id
                .as_deref()
                .filter(|c| !c.trim().is_empty() && todo(CH_TELEGRAM)),
        ) {
            let url = format!("https://api.telegram.org/bot{tok}/sendMessage");
            if http
                .post(url)
                .json(&json!({"chat_id": chat, "text": text}))
                .send()
                .await
                .map(|r| r.status().is_success())
                .unwrap_or(false)
            {
                sent(CH_TELEGRAM);
            } else {
                ok = false;
            }
        }
        if let Some(to) = a
            .email
            .as_deref()
            .filter(|e| e.contains('@') && mail_ok && todo(CH_MAIL))
        {
            let subject = format!(
                "[Hub de RTK Community] base {mp} : {}",
                if a.resolved {
                    "résolu"
                } else if a.level == "critical" {
                    "alerte critique"
                } else {
                    "avertissement"
                }
            );
            let body = format!(
                "{text}\n\nCe message vous est envoyé parce que vous êtes propriétaire de cette base dans le Hub de RTK Community.\nDétail et historique : {}\n",
                cfg.public_url.as_deref().unwrap_or("(adresse du hub)")
            );
            match send_mail(cfg, to, &subject, &body).await {
                Ok(_) => sent(CH_MAIL),
                Err(e) => {
                    // Sans l'adresse du propriétaire (donnée personnelle) : ce message est aussi
                    // gardé en base avec les rapports d'erreur.
                    tracing::warn!("courriel au propriétaire de {mp} : {e}");
                    ok = false;
                }
            }
        }
        if !ok {
            tracing::warn!(
                "notification au propriétaire de {mp} non délivrée (nouvel essai plus tard, les autres propriétaires ne sont pas retardés)"
            );
            failing.insert(a.owner_id);
            deliveries()
                .recover()
                .failed(a.owner_id, std::time::Instant::now());
            continue;
        }
        sqlx::query("UPDATE alerts SET owner_notified_at = now() WHERE id = $1")
            .bind(a.id)
            .execute(pool)
            .await?;
        {
            let mut d = deliveries().recover();
            d.forget(key);
            d.delivered(a.owner_id);
        }
    }
    Ok(())
}

#[derive(sqlx::FromRow)]
struct Pending {
    id: i64,
    level: String,
    source: String,
    mountpoint: Option<String>,
    message: String,
    resolved: bool,
}

/// Envoie les notifications en attente. À appeler périodiquement par le back-office.
pub async fn dispatch(pool: &PgPool, cfg: &Config, http: &reqwest::Client) -> anyhow::Result<()> {
    notify_owners(pool, cfg, http).await?;
    if cfg.webhook_url.is_none() && cfg.telegram_token.is_none() {
        // Aucun canal : on marque comme notifié pour ne pas accumuler.
        sqlx::query("UPDATE alerts SET notified_at = now() WHERE notified_at IS NULL")
            .execute(pool)
            .await?;
        sqlx::query("UPDATE alerts SET resolve_notified_at = now() WHERE resolved_at IS NOT NULL AND resolve_notified_at IS NULL").execute(pool).await?;
        return Ok(());
    }
    let rows: Vec<Pending> = sqlx::query_as(
        "SELECT id, level, source, mountpoint, message, false AS resolved FROM alerts
           WHERE notified_at IS NULL AND level <> 'info'
         UNION ALL
         SELECT id, level, source, mountpoint, message, true AS resolved FROM alerts
           WHERE resolved_at IS NOT NULL AND notified_at IS NOT NULL AND resolve_notified_at IS NULL AND level <> 'info'
         ORDER BY id LIMIT 50",
    )
    .fetch_all(pool)
    .await?;
    for a in rows {
        let icon = match (a.resolved, a.level.as_str()) {
            (true, _) => "✅",
            (_, "critical") => "🔴",
            _ => "🟠",
        };
        let text = format!(
            "{icon} Hub de RTK Community — {}{} : {}{}",
            a.source,
            a.mountpoint
                .as_deref()
                .map(|m| format!(" [{m}]"))
                .unwrap_or_default(),
            if a.resolved { "résolu — " } else { "" },
            a.message
        );
        let mut ok = true;
        // Un canal déjà servi pour cette alerte n'est pas rejoué pendant que l'autre échoue.
        let key = (false, a.id, a.resolved);
        if let Some(url) = cfg
            .webhook_url
            .as_ref()
            .filter(|_| deliveries().recover().pending(key, CH_WEBHOOK))
        {
            let body = json!({"text": text, "level": a.level, "source": a.source, "mountpoint": a.mountpoint, "resolved": a.resolved, "message": a.message});
            if http
                .post(url)
                .json(&body)
                .send()
                .await
                .map(|r| r.status().is_success())
                .unwrap_or(false)
            {
                deliveries().recover().sent(key, CH_WEBHOOK);
            } else {
                ok = false;
            }
        }
        if let (Some(tok), Some(chat)) = (
            cfg.telegram_token
                .as_ref()
                .filter(|_| deliveries().recover().pending(key, CH_TELEGRAM)),
            &cfg.telegram_chat_id,
        ) {
            let url = format!("https://api.telegram.org/bot{tok}/sendMessage");
            if http
                .post(url)
                .json(&json!({"chat_id": chat, "text": text}))
                .send()
                .await
                .map(|r| r.status().is_success())
                .unwrap_or(false)
            {
                deliveries().recover().sent(key, CH_TELEGRAM);
            } else {
                ok = false;
            }
        }
        if !ok {
            tracing::warn!("notification d'alerte non délivrée (nouvel essai au prochain cycle)");
            break;
        }
        deliveries().recover().forget(key);
        let col = if a.resolved {
            "resolve_notified_at"
        } else {
            "notified_at"
        };
        sqlx::query(sqlx::AssertSqlSafe(format!(
            "UPDATE alerts SET {col} = now() WHERE id = $1"
        )))
        .bind(a.id)
        .execute(pool)
        .await?;
    }
    // Les alertes « info » ne sont pas poussées.
    sqlx::query(
        "UPDATE alerts SET notified_at = now() WHERE notified_at IS NULL AND level = 'info'",
    )
    .execute(pool)
    .await?;
    sqlx::query("UPDATE alerts SET resolve_notified_at = now() WHERE resolved_at IS NOT NULL AND resolve_notified_at IS NULL AND level = 'info'")
        .execute(pool)
        .await?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{Duration, Instant};

    #[test]
    fn un_canal_servi_n_est_pas_rejoue() {
        let mut d = Deliveries::default();
        let key = (true, 7, false);
        assert!(d.pending(key, CH_WEBHOOK) && d.pending(key, CH_TELEGRAM));
        // Telegram est parti, le webhook a échoué : seul le webhook reste à servir.
        d.sent(key, CH_TELEGRAM);
        assert!(d.pending(key, CH_WEBHOOK));
        assert!(!d.pending(key, CH_TELEGRAM));
        // La résolution de la même alerte, et l'envoi global, sont des notifications distinctes.
        assert!(d.pending((true, 7, true), CH_TELEGRAM));
        assert!(d.pending((false, 7, false), CH_TELEGRAM));
        d.forget(key);
        assert!(d.pending(key, CH_TELEGRAM));
    }

    #[test]
    fn un_proprietaire_en_echec_attend_sans_bloquer_les_autres() {
        let mut d = Deliveries::default();
        let t0 = Instant::now();
        assert!(d.waiting(t0).is_empty());
        d.failed(3, t0);
        // Mis de côté 10 s : les alertes des autres propriétaires passent.
        assert_eq!(d.waiting(t0 + Duration::from_secs(5)), vec![3]);
        assert!(d.waiting(t0 + Duration::from_secs(11)).is_empty());
        // Échecs répétés : l'attente double, plafonnée à 10 min.
        for _ in 0..20 {
            d.failed(3, t0);
        }
        assert_eq!(d.waiting(t0 + Duration::from_secs(599)), vec![3]);
        assert!(d.waiting(t0 + Duration::from_secs(601)).is_empty());
        d.delivered(3);
        assert!(d.waiting(t0).is_empty());
    }
}
