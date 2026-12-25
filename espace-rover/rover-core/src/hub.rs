//! Événements du hub pour le rover (contrat R7, `GET /api/v1/rover/events`) : la base servie se
//! dégrade, revient, est mise en quarantaine, change de coordonnée de référence, NEAR change de
//! base, le rover sort de la couverture, ou un message de l'opérateur concerne sa zone.
//!
//! Lecture longue (30 s), curseur contigu ; au démarrage, l'historique n'est pas rejoué (seul ce
//! qui arrive ensuite est montré). `409 cursor_ahead`, `410 events_expired` et un changement
//! d'instance du hub repartent du dernier numéro connu du hub. Le jeton d'appareil `rv1.…` vient
//! d'un fichier (jamais de la configuration), n'est jamais journalisé ni rendu par l'API locale.
//!
//! Les alertes en cours (base dégradée ou en quarantaine, hors couverture) sont publiées par
//! `/api/v1/position` et `/api/v1/status` ; un événement est un constat, jamais un ordre : le
//! rover ne change rien de lui-même.

use std::collections::{BTreeMap, VecDeque};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;

use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use serde_json::Value;

use crate::state::Shared;

/// Événements récents gardés pour l'API locale.
const RECENT: usize = 20;
/// Attente d'une lecture longue (s) ; le délai HTTP la dépasse de 15 s.
const WAIT_S: u64 = 30;

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct HubConfig {
    /// `https://hub.example:8443` (ou l'adresse du hub du réseau) ; `http://` seulement sur la
    /// boucle locale (essais).
    pub url: String,
    /// Fichier du jeton d'appareil `rv1.<id>.<secret>` (mode 0600), remis une fois par le hub.
    pub token_file: PathBuf,
    /// AC propre au hub (PEM) ; sans elle, les autorités publiques reconnues.
    #[serde(default)]
    pub ca_file: Option<PathBuf>,
    /// Lecture des événements (R7), activée par défaut.
    #[serde(default = "yes")]
    pub events: bool,
}

fn yes() -> bool {
    true
}

impl HubConfig {
    pub fn validate(&self) -> Result<()> {
        let (tls, _) = check_url(&self.url)?;
        if !tls && self.ca_file.is_some() {
            bail!("hub : ca_file sans https://");
        }
        Ok(())
    }

    pub fn label(&self) -> String {
        format!("hub {}", self.url.trim_end_matches('/'))
    }
}

/// `https://…` partout, `http://` seulement vers la boucle locale. Rend (tls, base sans `/` final).
fn check_url(url: &str) -> Result<(bool, String)> {
    let (tls, rest) = if let Some(r) = url.strip_prefix("https://") {
        (true, r)
    } else if let Some(r) = url.strip_prefix("http://") {
        (false, r)
    } else {
        bail!("hub : l'adresse doit commencer par https://");
    };
    let hostport = rest.split('/').next().unwrap_or("");
    if hostport.is_empty() {
        bail!("hub : adresse sans hôte");
    }
    if !tls {
        let host = if let Some(h) = hostport.strip_prefix('[') {
            h.split(']').next().unwrap_or("")
        } else {
            hostport
                .rsplit_once(':')
                .map(|(h, _)| h)
                .unwrap_or(hostport)
        };
        let loopback = host == "localhost"
            || host
                .parse::<std::net::IpAddr>()
                .is_ok_and(|ip| ip.is_loopback());
        if !loopback {
            bail!("hub : http:// n'est accepté que sur la boucle locale ; utiliser https://");
        }
    }
    Ok((tls, url.trim_end_matches('/').to_string()))
}

/// État de la liaison avec le hub, servi par l'API locale (sans jeton ni adresse du rover).
#[derive(Debug, Clone, Default, Serialize)]
pub struct HubStatus {
    /// `disabled`, `connecting`, `listening`, `waiting` (après une erreur), `refused` (jeton).
    pub state: &'static str,
    pub label: Option<String>,
    pub last_error: Option<String>,
    pub last_seq: Option<u64>,
    pub hub_instance_id: Option<String>,
    /// Alertes en cours, une par base (et `out_of_coverage`).
    pub alerts: Vec<Value>,
    /// Dernier message de l'opérateur.
    pub operator_message: Option<Value>,
    /// Derniers événements reçus, le plus récent en dernier.
    pub recent: VecDeque<Value>,
    pub events_total: u64,
    #[serde(skip)]
    active: BTreeMap<String, Value>,
}

impl HubStatus {
    pub(crate) fn nouvelle_session(&mut self) {
        self.active.clear();
        self.alerts.clear();
    }

    pub fn disabled() -> Self {
        Self {
            state: "disabled",
            ..Default::default()
        }
    }

    /// Applique un événement : alertes en cours, message de l'opérateur, historique récent.
    pub fn apply(&mut self, ev: &Value) {
        let kind = ev["type"].as_str().unwrap_or("");
        let mp = ev["mountpoint"].as_str().unwrap_or("").to_string();
        match kind {
            "base_degraded" | "base_quarantined" => {
                self.active.insert(mp, ev.clone());
            }
            "base_restored" => {
                self.active.remove(&mp);
            }
            "base_switched" => {
                // La base quittée n'est plus servie : son alerte ne concerne plus le rover.
                if let Some(from) = ev["from"].as_str() {
                    self.active.remove(from);
                }
                self.active.remove("@coverage");
            }
            "out_of_coverage" => {
                self.active.insert("@coverage".into(), ev.clone());
            }
            "operator_message" => self.operator_message = Some(ev.clone()),
            _ => {}
        }
        self.alerts = self.active.values().cloned().collect();
        if let Some(s) = ev["seq"].as_u64() {
            self.last_seq = Some(self.last_seq.map_or(s, |l| l.max(s)));
        }
        self.recent.push_back(ev.clone());
        while self.recent.len() > RECENT {
            self.recent.pop_front();
        }
        self.events_total += 1;
    }
}

/// Client des événements : jeton d'appareil, AC éventuelle.
struct Client {
    http: reqwest::Client,
    base: String,
    token: String,
}

impl Client {
    fn new(cfg: &HubConfig, base_dir: &Path) -> Result<Self> {
        let (tls, base) = check_url(&cfg.url)?;
        let resolve = |p: &PathBuf| {
            if p.is_absolute() {
                p.clone()
            } else {
                base_dir.join(p)
            }
        };
        let token = station_core::config::Secret {
            password_file: Some(resolve(&cfg.token_file)),
            password_env: None,
        }
        .load(base_dir)?
        .unwrap_or_default();
        if !token.starts_with("rv1.") || token.split('.').count() != 3 {
            bail!("jeton du hub : forme rv1.<identifiant>.<secret> attendue");
        }
        let mut b = reqwest::Client::builder()
            .user_agent(concat!("RtkcRover/", env!("CARGO_PKG_VERSION")))
            .connect_timeout(Duration::from_secs(10))
            .redirect(reqwest::redirect::Policy::none())
            .https_only(tls)
            .use_rustls_tls();
        if let Some(ca) = &cfg.ca_file {
            let pem = std::fs::read(resolve(ca)).context("lecture de l'AC du hub")?;
            let cert = reqwest::Certificate::from_pem(&pem).context("AC du hub illisible")?;
            b = b.tls_built_in_root_certs(false).add_root_certificate(cert);
        }
        Ok(Self {
            http: b.build()?,
            base: format!("{base}/api/v1"),
            token,
        })
    }

    /// `(statut HTTP, corps, Retry-After)` ; `Err` : réseau (message sans l'URL).
    async fn events(&self, after: u64, wait_s: u64) -> Result<(u16, Value, Option<u64>), String> {
        let r = self
            .http
            .get(format!("{}/rover/events", self.base))
            .query(&[("after", after), ("wait_s", wait_s)])
            .bearer_auth(&self.token)
            .header("Accept", "application/json")
            .timeout(Duration::from_secs(wait_s + 15))
            .send()
            .await
            .map_err(|e| e.without_url().to_string())?;
        let status = r.status().as_u16();
        let retry = r
            .headers()
            .get("retry-after")
            .and_then(|v| v.to_str().ok())
            .and_then(|v| v.parse::<u64>().ok());
        let text = r.text().await.unwrap_or_default();
        Ok((
            status,
            serde_json::from_str(&text).unwrap_or(Value::Null),
            retry,
        ))
    }
}

fn set<F: FnOnce(&mut HubStatus)>(shared: &Shared, f: F) {
    f(&mut shared.hub.lock().unwrap());
}

fn log_event(ev: &Value) {
    let msg = ev["message"].as_str().unwrap_or("");
    let kind = ev["type"].as_str().unwrap_or("?");
    match ev["severity"].as_str() {
        Some("critical") | Some("warning") => tracing::warn!("hub : {kind} : {msg}"),
        _ => tracing::info!("hub : {kind} : {msg}"),
    }
}

/// Suit les événements du hub jusqu'à l'arrêt du rover.
pub async fn run(cfg: HubConfig, base_dir: PathBuf, shared: Arc<Shared>) {
    let client = match Client::new(&cfg, &base_dir) {
        Ok(c) => c,
        Err(e) => {
            set(&shared, |h| {
                h.state = "refused";
                h.last_error = Some(e.to_string());
            });
            tracing::error!("hub : {e}");
            return;
        }
    };
    let mut backoff = station_core::backoff::Backoff::new();
    // Curseur : `None` tant que le dernier numéro du hub n'est pas connu (pas d'historique rejoué).
    let mut cursor: Option<u64> = None;
    let mut instance: Option<String> = None;
    loop {
        set(&shared, |h| {
            if h.state != "listening" {
                h.state = "connecting";
            }
        });
        let (after, wait) = match cursor {
            Some(c) => (c, WAIT_S),
            None => (0, 0),
        };
        let wait_err = match client.events(after, wait).await {
            Err(e) => Some((e, station_core::backoff::Cause::Disconnect, None)),
            Ok((200, body, _)) => {
                backoff.session_ended(station_core::backoff::STABLE_AFTER);
                let id = body["hub_instance_id"].as_str().map(str::to_string);
                let last = body["last_seq"].as_u64().unwrap_or(0);
                if instance.is_some() && id != instance {
                    // Nouveau hub (base réinitialisée) : on repart de son dernier numéro.
                    tracing::warn!("hub : nouvelle instance, reprise des événements à {last}");
                    cursor = None;
                    set(&shared, |h| {
                        h.active.clear();
                        h.alerts.clear();
                        h.last_seq = cursor;
                    });
                }
                instance = id.clone();
                match cursor {
                    None => cursor = Some(last),
                    Some(_) => {
                        for ev in body["events"].as_array().into_iter().flatten() {
                            log_event(ev);
                            set(&shared, |h| h.apply(ev));
                            if let Some(s) = ev["seq"].as_u64() {
                                cursor = Some(cursor.map_or(s, |c| c.max(s)));
                            }
                        }
                    }
                }
                set(&shared, |h| {
                    h.state = "listening";
                    h.last_error = None;
                    h.hub_instance_id = id;
                    h.last_seq = Some(h.last_seq.unwrap_or(0).max(last));
                });
                None
            }
            Ok((409 | 410, body, _)) => {
                // Curseur en avance ou événements purgés : resynchronisation explicite.
                let last = body["last_seq"].as_u64();
                tracing::warn!(
                    "hub : {} ; reprise au dernier événement du hub",
                    body["code"].as_str().unwrap_or("resynchronisation")
                );
                cursor = last;
                set(&shared, |h| {
                    h.active.clear();
                    h.alerts.clear();
                    h.last_seq = cursor;
                });
                instance = body["hub_instance_id"].as_str().map(str::to_string);
                None
            }
            Ok((401 | 403, body, _)) => Some((
                format!(
                    "jeton refusé par le hub ({})",
                    body["code"].as_str().unwrap_or("unauthorized")
                ),
                station_core::backoff::Cause::Unauthorized,
                None,
            )),
            Ok((status, body, retry)) => Some((
                format!(
                    "réponse {status} ({})",
                    body["code"].as_str().unwrap_or("http_error")
                ),
                station_core::backoff::Cause::Disconnect,
                retry.or(body["retry_after_s"].as_u64()),
            )),
        };
        if let Some((msg, cause, retry_after)) = wait_err {
            let d = backoff.next(cause, station_core::backoff::jitter());
            let wait = retry_after
                .map(Duration::from_secs)
                .map_or(d.wait, |r| r.max(d.wait));
            set(&shared, |h| {
                h.state = if cause == station_core::backoff::Cause::Unauthorized {
                    "refused"
                } else {
                    "waiting"
                };
                h.last_error = Some(msg.clone());
            });
            tracing::warn!("hub : {msg} ; nouvel essai dans {} s", wait.as_secs());
            tokio::time::sleep(wait).await;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::{CorrectionStatus, OutputStatus};
    use axum::extract::{Query, State};
    use axum::http::{HeaderMap, StatusCode};
    use axum::routing::get;
    use axum::{Json, Router};
    use serde_json::json;
    use std::sync::Mutex;

    #[test]
    fn reprise_des_corrections() {
        let mut h = HubStatus::default();
        h.apply(
            &json!({"seq": 8, "type": "base_degraded", "mountpoint": "CT01",
                        "severity": "warning", "message": "CT01 dégradée"}),
        );
        assert_eq!(h.alerts.len(), 1);
        let avant = h.recent.clone();
        h.nouvelle_session();
        assert!(h.active.is_empty() && h.alerts.is_empty());
        assert_eq!(h.last_seq, Some(8));
        assert_eq!(h.recent, avant);
    }

    #[test]
    fn alertes_en_cours() {
        let mut h = HubStatus::default();
        let ev = |seq: u64, t: &str, mp: &str| json!({"seq": seq, "type": t, "mountpoint": mp, "severity": "warning", "message": t});
        h.apply(&ev(1, "base_degraded", "CT01"));
        h.apply(&ev(2, "base_quarantined", "CT02"));
        assert_eq!(h.alerts.len(), 2);
        h.apply(&ev(3, "base_restored", "CT01"));
        assert_eq!(h.alerts.len(), 1);
        assert_eq!(h.alerts[0]["mountpoint"], "CT02");
        // NEAR quitte CT02 : son alerte ne concerne plus le rover.
        h.apply(
            &json!({"seq": 4, "type": "base_switched", "from": "CT02", "to": "CT03",
                        "mountpoint": "CT03", "severity": "info", "message": "x"}),
        );
        assert!(h.alerts.is_empty());
        h.apply(
            &json!({"seq": 5, "type": "operator_message", "mountpoint": null,
                        "severity": "info", "message": "maintenance à 14 h"}),
        );
        assert_eq!(
            h.operator_message.as_ref().unwrap()["message"],
            "maintenance à 14 h"
        );
        assert_eq!(h.last_seq, Some(5));
        assert_eq!(h.recent.len(), 5);
        for i in 0..30 {
            h.apply(&ev(6 + i, "reference_changed", "CT03"));
        }
        assert_eq!(h.recent.len(), RECENT);
        assert_eq!(h.events_total, 35);
    }

    #[test]
    fn adresses() {
        assert!(check_url("https://hub.example:8443/").is_ok());
        assert!(check_url("http://127.0.0.1:18080").is_ok());
        assert!(check_url("http://192.168.1.7").is_err());
        assert!(check_url("hub.example").is_err());
    }

    /// Faux hub : un premier appel sans curseur (dernier numéro 7), puis deux événements, puis
    /// rien. Le jeton est vérifié ; l'historique (seq ≤ 7) n'est jamais rejoué.
    #[derive(Default)]
    struct Fake {
        panne: bool,
        calls: Vec<(u64, u64)>,
    }

    async fn events(
        State(f): State<Arc<Mutex<Fake>>>,
        headers: HeaderMap,
        Query(q): Query<std::collections::HashMap<String, u64>>,
    ) -> (StatusCode, Json<Value>) {
        if headers.get("authorization").and_then(|v| v.to_str().ok())
            != Some("Bearer rv1.abcdefabcdef.secret")
        {
            return (
                StatusCode::UNAUTHORIZED,
                Json(json!({"code": "unauthorized"})),
            );
        }
        let (after, wait) = (q["after"], q["wait_s"]);
        {
            let mut serveur = f.lock().unwrap();
            serveur.calls.push((after, wait));
            if serveur.panne && serveur.calls.len() == 3 {
                return (StatusCode::SERVICE_UNAVAILABLE, Json(json!({})));
            }
        }
        let env = |last: u64, evs: Value| {
            Json(
                json!({"hub_instance_id": "h1", "device_id": "d", "oldest_available_seq": 1,
                        "last_seq": last, "retention_days": 7, "events": evs}),
            )
        };
        if after < 7 {
            return (StatusCode::OK, env(7, json!([])));
        }
        if after == 7 {
            return (
                StatusCode::OK,
                env(
                    9,
                    json!([
                        {"seq": 8, "type": "base_degraded", "mountpoint": "CT01",
                         "severity": "warning", "message": "CT01 dégradée"},
                        {"seq": 9, "type": "operator_message", "mountpoint": null,
                         "severity": "info", "message": "bonjour"}
                    ]),
                ),
            );
        }
        tokio::time::sleep(Duration::from_millis(200)).await;
        (StatusCode::OK, env(9, json!([])))
    }

    #[tokio::test]
    async fn suit_les_evenements_du_hub() {
        exercice_evenements(false).await;
    }

    #[tokio::test]
    async fn garde_les_alertes_apres_une_panne_passagere() {
        exercice_evenements(true).await;
    }

    async fn exercice_evenements(panne: bool) {
        let fake = Arc::new(Mutex::new(Fake {
            panne,
            ..Default::default()
        }));
        let app = Router::new()
            .route("/api/v1/rover/events", get(events))
            .with_state(fake.clone());
        let l = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = l.local_addr().unwrap();
        tokio::spawn(async move { axum::serve(l, app).await.unwrap() });
        let dir = tempfile::tempdir().unwrap();
        let tok = dir.path().join("token");
        std::fs::write(&tok, "rv1.abcdefabcdef.secret").unwrap();
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(&tok, std::fs::Permissions::from_mode(0o600)).unwrap();
        }
        let sh = Arc::new(Shared::new(
            "essai".into(),
            CorrectionStatus::new(None, None),
            vec![OutputStatus::new("x".into())],
        ));
        let cfg = HubConfig {
            url: format!("http://{addr}"),
            token_file: tok,
            ca_file: None,
            events: true,
        };
        let task = tokio::spawn(run(cfg, dir.path().to_path_buf(), sh.clone()));
        for _ in 0..100 {
            if sh.hub.lock().unwrap().events_total == 2 {
                break;
            }
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        if panne {
            // Le cinquième appel prouve que le 200 vide après le 503 a été traité.
            tokio::time::timeout(Duration::from_secs(15), async {
                while fake.lock().unwrap().calls.len() < 5 {
                    tokio::time::sleep(Duration::from_millis(20)).await;
                }
            })
            .await
            .expect("reprise après le 503");
        }
        let h = sh.hub.lock().unwrap().clone();
        task.abort();
        assert_eq!(h.state, "listening", "{h:?}");
        assert_eq!(h.alerts.len(), 1);
        assert_eq!(h.alerts[0]["message"], "CT01 dégradée");
        assert_eq!(h.operator_message.as_ref().unwrap()["message"], "bonjour");
        assert_eq!(h.last_seq, Some(9));
        let calls = fake.lock().unwrap().calls.clone();
        assert_eq!(calls[0], (0, 0), "premier appel sans attente ni historique");
        assert_eq!(calls[1], (7, WAIT_S));
        assert!(calls[2..].iter().all(|c| c.0 == 9), "{calls:?}");
        // Les alertes passent par les réponses de l'API locale ; le jeton jamais.
        let status = sh.status().to_string();
        assert!(
            status.contains("CT01 dégradée") && !status.contains("rv1."),
            "{status}"
        );
        assert!(sh.position()["hub_alerts"][0]["mountpoint"] == "CT01");
    }

    #[tokio::test]
    async fn jeton_mal_forme_refuse() {
        let dir = tempfile::tempdir().unwrap();
        let tok = dir.path().join("token");
        std::fs::write(&tok, "st1.abc.def").unwrap();
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(&tok, std::fs::Permissions::from_mode(0o600)).unwrap();
        }
        let sh = Arc::new(Shared::new(
            "essai".into(),
            CorrectionStatus::new(None, None),
            vec![],
        ));
        let cfg = HubConfig {
            url: "http://127.0.0.1:9".into(),
            token_file: tok,
            ca_file: None,
            events: true,
        };
        run(cfg, dir.path().to_path_buf(), sh.clone()).await;
        let h = sh.hub.lock().unwrap().clone();
        assert_eq!(h.state, "refused");
        assert!(h.last_error.unwrap().contains("rv1."));
    }
}
