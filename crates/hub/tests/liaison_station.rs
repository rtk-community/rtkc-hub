//! Sécurité de la liaison Station ↔ Hub, sans matériel : le vrai code de la Station
//! (`station-core` : appairage, client du hub, chaînes et sorties) face au vrai certificat du hub
//! (`tls::ensure`) et au vrai routeur du back-office.
//!
//! Trois familles :
//! - **sans base de données** (lancées par `cargo test`) : garde `HUB_TLS_ADMIN=vpn`, AC épinglée
//!   par la Station, appairage face à un hub scripté (bon code, mauvais code, certificat étranger,
//!   AC échangée), coupure et retour du tunnel ;
//! - **avec PostgreSQL** (`#[ignore]`, base jetable donnée par `PAIRING_TEST_DATABASE_URL`) :
//!   appairage complet des deux côtés, refus, expiration, rejeu, état de la Station vu du hub ;
//!   lancées par `cargo test -p rtkc-hub --test liaison_station -- --ignored`.
//!
//! Tout reste sur `127.0.0.1` ; aucun récepteur, aucun caster réel.

use std::net::{IpAddr, SocketAddr};
use std::path::Path;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use axum::extract::{ConnectInfo, Path as UrlPath, Request, State};
use axum::http::{HeaderMap, StatusCode};
use axum::middleware::Next;
use axum::response::{IntoResponse, Response};
use axum::routing::{get, post};
use axum::{Extension, Json, Router};
use base64::Engine;
use rtkc_hub::api::station::Transport;
use rtkc_hub::auth::Role;
use rtkc_hub::config::Config;
use rtkc_hub::state::AppState;
use rtkc_hub::{pairing_proof, tls};
use serde_json::{json, Value};
use station_core::hub::{Client as LienHub, HubConfig, HubHandle};
use station_core::pairing::Session;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpListener;

const B64: base64::engine::GeneralPurpose = base64::engine::general_purpose::STANDARD;
const SECRET_JWT: &str = "essai-liaison-station-0123456789abcdef0123";
const JETON: &str = "st1.essai0000001.0123456789abcdefghijklmnopqrstuv";

// ---------------------------------------------------------------------------------------------
// Outils communs

fn init() {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        // `Config::from_env` lit l'environnement : posé une fois, avant tout essai.
        for (k, v) in [
            ("JWT_SECRET", SECRET_JWT),
            ("DATABASE_URL", "postgres://x:y@127.0.0.1:1/aucune"),
            ("MAPI_PASSWORD", "x"),
        ] {
            if std::env::var_os(k).is_none() {
                std::env::set_var(k, v);
            }
        }
        let _ = rustls::crypto::ring::default_provider().install_default();
    });
}

fn ips(v: &[&str]) -> Vec<String> {
    v.iter().map(|s| s.to_string()).collect()
}

/// Client HTTP d'essai (jamais de mandataire : tout est sur la boucle locale).
fn http() -> reqwest::Client {
    reqwest::Client::builder()
        .no_proxy()
        // Large : l'essai tourne aussi dans le bout en bout, à côté de toute la pile (runner chargé).
        .timeout(Duration::from_secs(30))
        .build()
        .unwrap()
}

fn sha256_hex(bytes: &[u8]) -> String {
    ring::digest::digest(&ring::digest::SHA256, bytes)
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

/// Code du § 20.2, recalculé ici sans le code partagé (`rtkc-pairing`) : même formule,
/// autre écriture. Sert de troisième avis entre la Station et le hub.
fn code_independant(
    ca_pem: &str,
    station_pub: &str,
    station_nonce: &str,
    hub_nonce: &str,
) -> String {
    let der = pem::parse(ca_pem).unwrap().into_contents();
    let fp = sha256_hex(&der);
    let d = ring::digest::digest(
        &ring::digest::SHA256,
        format!("rtkc-pairing-v1\n{fp}\n{station_pub}\n{station_nonce}\n{hub_nonce}").as_bytes(),
    );
    let n = d.as_ref()[..5]
        .iter()
        .fold(0u64, |acc, b| (acc << 8) | *b as u64);
    let alphabet: Vec<char> = "0123456789ABCDEFGHJKMNPQRSTVWXYZ".chars().collect();
    let s: String = (0..8)
        .map(|i| alphabet[((n >> (35 - 5 * i)) & 31) as usize])
        .collect();
    format!("{}-{}", &s[..4], &s[4..])
}

/// Serveur HTTPS d'essai sur un port donné (0 : libre), avec le certificat `m`.
struct Https {
    addr: SocketAddr,
    handle: axum_server::Handle<SocketAddr>,
}

impl Https {
    async fn start(app: Router, m: &tls::Material, port: u16) -> Self {
        init();
        let rc = axum_server::tls_rustls::RustlsConfig::from_pem(
            m.server_cert_pem.clone().into_bytes(),
            m.server_key_pem.clone().into_bytes(),
        )
        .await
        .unwrap();
        // Après une « coupure », le port peut rester pris un instant.
        let mut listener = None;
        for _ in 0..50 {
            match std::net::TcpListener::bind(("127.0.0.1", port)) {
                Ok(l) => {
                    listener = Some(l);
                    break;
                }
                Err(_) => tokio::time::sleep(Duration::from_millis(100)).await,
            }
        }
        let listener = listener.expect("port d'essai libre");
        listener.set_nonblocking(true).unwrap();
        let addr = listener.local_addr().unwrap();
        let handle = axum_server::Handle::new();
        let h = handle.clone();
        tokio::spawn(async move {
            let _ = axum_server::from_tcp_rustls(listener, rc)
                .unwrap()
                .handle(h)
                .serve(app.into_make_service_with_connect_info::<SocketAddr>())
                .await;
        });
        Self { addr, handle }
    }

    fn url(&self) -> String {
        format!("https://{}", self.addr)
    }

    /// Coupe le serveur comme une coupure du tunnel : plus rien n'écoute sur l'adresse.
    async fn cut(&self) {
        self.handle.shutdown();
        for _ in 0..50 {
            if tokio::net::TcpStream::connect(self.addr).await.is_err() {
                return;
            }
            tokio::time::sleep(Duration::from_millis(50)).await;
        }
        panic!("le serveur d'essai écoute encore après la coupure");
    }
}

async fn wait_for<F: FnMut() -> bool>(what: &str, timeout: Duration, mut ok: F) {
    let t0 = Instant::now();
    while !ok() {
        assert!(t0.elapsed() < timeout, "délai dépassé : {what}");
        tokio::time::sleep(Duration::from_millis(100)).await;
    }
}

// ---------------------------------------------------------------------------------------------
// Hub scripté : le contrat 20 et les lectures de l'API des stations, en mémoire, avec les mêmes
// preuves que le vrai hub (`pairing_proof`). Sert aux cas qu'un vrai hub ne produit pas.

#[derive(Default)]
struct Script {
    /// AC annoncée à l'ouverture (celle du certificat servi, sauf attaque simulée).
    ca_pem: String,
    /// Le hub rend un code qui n'est pas celui de cette Station (demande d'une autre machine).
    wrong_code: bool,
    /// AC rendue avec la liaison, si elle diffère de celle de l'ouverture.
    ca_on_accept: Option<String>,
    accepted: bool,
    state_override: Option<&'static str>,
    station_pub: String,
    commit: String,
    hub_nonce: String,
    station_nonce: Option<String>,
    code: Option<String>,
    /// Requêtes reçues (« MÉTHODE chemin »), dans l'ordre.
    calls: Vec<String>,
    /// En-têtes `Authorization` reçus (pour vérifier qu'un jeton n'est jamais parti).
    bearer_seen: usize,
    telemetry: Vec<Value>,
    /// Statut rendu à l'ouverture à la place de `201` (bornes du hub atteintes : `429`).
    open_status: Option<StatusCode>,
    /// La Station a annulé sa demande (`POST …/withdraw` signée).
    cancelled: bool,
}

type Faux = Arc<Mutex<Script>>;

fn script_error(status: StatusCode, code: &str) -> Response {
    (
        status,
        Json(json!({"error": code, "code": code, "retryable": false})),
    )
        .into_response()
}

fn signed(s: &Script, method: &str, path: &str, body: &[u8], h: &HeaderMap) -> bool {
    pairing_proof::parse_pub(&s.station_pub).is_some_and(|pk| {
        pairing_proof::verify_request(
            &pk,
            method,
            path,
            body,
            h,
            horodate::Horodate::now().timestamp(),
        )
        .is_ok()
    })
}

async fn faux_open(State(f): State<Faux>, Json(b): Json<Value>) -> Response {
    let mut s = f.lock().unwrap();
    s.calls.push("POST /api/v1/pairing".into());
    if let Some(status) = s.open_status {
        return script_error(status, "too_many_requests");
    }
    s.station_pub = b["station_pub"].as_str().unwrap_or_default().to_string();
    s.commit = b["commit"].as_str().unwrap_or_default().to_string();
    s.hub_nonce = B64.encode([7u8; 16]);
    let fp = tls::fingerprint(&s.ca_pem).unwrap();
    (
        StatusCode::CREATED,
        Json(json!({
            "id": "pr1.essai0000001", "hub_nonce": s.hub_nonce, "ca_pem": s.ca_pem,
            "ca_fingerprint_sha256": fp, "poll_s": 3,
        })),
    )
        .into_response()
}

async fn faux_reveal(
    State(f): State<Faux>,
    UrlPath(id): UrlPath<String>,
    h: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let mut s = f.lock().unwrap();
    let path = format!("/api/v1/pairing/{id}/reveal");
    s.calls.push(format!("POST {path}"));
    if !signed(&s, "POST", &path, &body, &h) {
        return script_error(StatusCode::UNAUTHORIZED, "bad_signature");
    }
    let v: Value = serde_json::from_slice(&body).unwrap_or_default();
    let nonce = v["station_nonce"].as_str().unwrap_or_default().to_string();
    let raw = B64.decode(&nonce).unwrap_or_default();
    if sha256_hex(&raw) != s.commit {
        return script_error(StatusCode::BAD_REQUEST, "commit_mismatch");
    }
    let fp = tls::fingerprint(&s.ca_pem).unwrap();
    let mut code = pairing_proof::code(&fp, &s.station_pub, &nonce, &s.hub_nonce).unwrap();
    if s.wrong_code {
        // Le code d'une autre demande : même forme, autre valeur.
        code = if code == "0000-0000" {
            "0000-0001".into()
        } else {
            "0000-0000".into()
        };
    }
    s.station_nonce = Some(nonce);
    s.code = Some(code.clone());
    Json(json!({"code": code, "state": "pending"})).into_response()
}

async fn faux_poll(State(f): State<Faux>, UrlPath(id): UrlPath<String>, h: HeaderMap) -> Response {
    let mut s = f.lock().unwrap();
    let path = format!("/api/v1/pairing/{id}");
    s.calls.push(format!("GET {path}"));
    if !signed(&s, "GET", &path, b"", &h) {
        return script_error(StatusCode::UNAUTHORIZED, "bad_signature");
    }
    if let Some(state) = s.state_override {
        return Json(json!({"state": state, "code": s.code})).into_response();
    }
    if !s.accepted {
        return Json(json!({"state": "pending", "code": s.code})).into_response();
    }
    let ca = s.ca_on_accept.clone().unwrap_or_else(|| s.ca_pem.clone());
    Json(json!({
        "state": "accepted", "code": s.code,
        "hub": {
            "mountpoint": "ESSAI54", "token": JETON, "scopes": ["status:read", "telemetry:write"],
            "ca_pem": ca, "update_signing_key": format!("ed25519:{}", B64.encode([3u8; 32])),
        },
    }))
    .into_response()
}

async fn faux_confirm(
    State(f): State<Faux>,
    UrlPath(id): UrlPath<String>,
    h: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let mut s = f.lock().unwrap();
    let path = format!("/api/v1/pairing/{id}/confirm");
    s.calls.push(format!("POST {path}"));
    if !signed(&s, "POST", &path, &body, &h) {
        return script_error(StatusCode::UNAUTHORIZED, "bad_signature");
    }
    Json(json!({"state": "done"})).into_response()
}

async fn faux_cancel(
    State(f): State<Faux>,
    UrlPath(id): UrlPath<String>,
    h: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let mut s = f.lock().unwrap();
    let path = format!("/api/v1/pairing/{id}/withdraw");
    s.calls.push(format!("POST {path}"));
    if !signed(&s, "POST", &path, &body, &h) {
        return script_error(StatusCode::UNAUTHORIZED, "bad_signature");
    }
    s.cancelled = true;
    Json(json!({"state": "cancelled"})).into_response()
}

/// Lectures de l'API des stations : toute ressource rend un document minimal.
async fn faux_station(State(f): State<Faux>, req: Request) -> Response {
    let path = req.uri().path().to_string();
    let method = req.method().clone();
    let bearer = req
        .headers()
        .get("authorization")
        .and_then(|v| v.to_str().ok())
        .map(str::to_string);
    let body = axum::body::to_bytes(req.into_body(), 1 << 20)
        .await
        .unwrap_or_default();
    let mut s = f.lock().unwrap();
    s.calls.push(format!("{method} {path}"));
    if bearer.is_some() {
        s.bearer_seen += 1;
    }
    if bearer.as_deref() != Some(&format!("Bearer {JETON}")) && path != "/api/v1/meta" {
        return script_error(StatusCode::UNAUTHORIZED, "token_unknown");
    }
    if method == axum::http::Method::POST && path == "/api/v1/station/telemetry" {
        s.telemetry
            .push(serde_json::from_slice(&body).unwrap_or_default());
        return (StatusCode::ACCEPTED, Json(json!({"accepted": true}))).into_response();
    }
    Json(json!({
        "api_version": "1.0", "hub_instance_id": "essai-instance", "mountpoint": "ESSAI54",
        "time_scale": "UTC", "stale_after_s": 60, "source_generation": 1,
        "source": {"source_generation": 1}, "features": [],
    }))
    .into_response()
}

fn faux_hub(ca_pem: &str) -> (Router, Faux) {
    let f: Faux = Arc::new(Mutex::new(Script {
        ca_pem: ca_pem.to_string(),
        ..Default::default()
    }));
    let app = Router::new()
        // Annonce du hub (#139) : la Station vérifie qu'un hub répond avant d'ouvrir la demande.
        .route(
            "/.well-known/rtkc-hub",
            get(|| async { axum::Json(json!({"service": "rtkc-hub", "name": "faux hub"})) }),
        )
        .route("/api/v1/pairing", post(faux_open))
        .route("/api/v1/pairing/{id}", get(faux_poll))
        .route("/api/v1/pairing/{id}/reveal", post(faux_reveal))
        .route("/api/v1/pairing/{id}/confirm", post(faux_confirm))
        .route("/api/v1/pairing/{id}/withdraw", post(faux_cancel))
        .fallback(faux_station)
        .with_state(f.clone());
    (app, f)
}

/// Dossier d'une Station d'essai : AC et jeton de la liaison, comme après un appairage.
fn station_dir(ca_pem: &str) -> tempfile::TempDir {
    let d = tempfile::tempdir().unwrap();
    std::fs::create_dir_all(d.path().join("secrets")).unwrap();
    std::fs::write(d.path().join("secrets/hub-ca.pem"), ca_pem).unwrap();
    std::fs::write(d.path().join("secrets/jeton"), JETON).unwrap();
    std::fs::write(d.path().join("secrets/source"), "mot-de-passe-d-essai").unwrap();
    d
}

fn hub_config(url: &str, telemetry: bool) -> HubConfig {
    serde_json::from_value(json!({
        "url": url, "ca_file": "secrets/hub-ca.pem", "token_file": "secrets/jeton",
        "telemetry": telemetry, "events": false, "reports": false, "metadata": false,
        "update": false,
    }))
    .unwrap()
}

// ---------------------------------------------------------------------------------------------
// 1. AC du hub épinglée par la Station (TLS réel, certificats réels du hub)

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn la_station_refuse_un_certificat_etranger_a_l_ac_enregistree() {
    init();
    let (hub_a, hub_b) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
    let a = tls::ensure(hub_a.path(), &ips(&["127.0.0.1"])).unwrap();
    let b = tls::ensure(hub_b.path(), &ips(&["127.0.0.1"])).unwrap();
    assert_ne!(a.ca_fingerprint_sha256, b.ca_fingerprint_sha256);

    // La Station a enregistré l'AC du hub A ; c'est bien A qui répond : lecture acceptée.
    let station = station_dir(&a.ca_pem);
    let (app, vu) = faux_hub(&a.ca_pem);
    let bon = Https::start(app, &a, 0).await;
    let lien = LienHub::new(&hub_config(&bon.url(), false), station.path()).unwrap();
    let meta = lien.get("/api/v1/meta").await.expect("AC du hub : accepté");
    assert_eq!(meta["hub_instance_id"], "essai-instance");
    assert_eq!(vu.lock().unwrap().bearer_seen, 1);

    // Une autre machine présente le certificat d'une autre AC (hub B) : refus à la poignée de
    // main, raison dite, et le jeton n'est jamais parti.
    let (app, vu) = faux_hub(&b.ca_pem);
    let intrus = Https::start(app, &b, 0).await;
    let lien = LienHub::new(&hub_config(&intrus.url(), false), station.path()).unwrap();
    let e = lien.get("/api/v1/station/status").await.unwrap_err();
    assert_eq!((e.http, e.code.as_str()), (None, "certificate"), "{e}");
    assert!(
        e.message.contains("autorité de certification enregistrée"),
        "{e}"
    );
    assert!(
        e.retryable,
        "nouvel essai avec recul : le vrai hub peut revenir"
    );
    assert_eq!(station_core::hub::link_state(&e), "error");
    let vu = vu.lock().unwrap();
    assert_eq!(
        vu.bearer_seen, 0,
        "aucun jeton envoyé à un certificat refusé"
    );
    assert!(
        vu.calls.is_empty(),
        "aucune requête HTTP n'a abouti : {:?}",
        vu.calls
    );
    // Le journal des échanges (onglet Hub) le dit aussi, sans le jeton.
    let journal = station_core::hub::exchanges(400);
    let ligne = journal
        .iter()
        .rev()
        .find(|x| x["hub"] == intrus.url() && x["code"] == "certificate")
        .expect("échange refusé au journal");
    assert!(!ligne.to_string().contains(JETON));
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn la_station_refuse_un_certificat_sans_l_adresse_du_hub_et_accepte_son_renouvellement() {
    init();
    let dir = tempfile::tempdir().unwrap();
    // Certificat du bon hub, mais émis pour l'adresse du tunnel seulement.
    let tunnel = tls::ensure(dir.path(), &ips(&["10.88.0.1"])).unwrap();
    let station = station_dir(&tunnel.ca_pem);
    let (app, vu) = faux_hub(&tunnel.ca_pem);
    let s = Https::start(app, &tunnel, 0).await;
    let lien = LienHub::new(&hub_config(&s.url(), false), station.path()).unwrap();
    let e = lien.get("/api/v1/meta").await.unwrap_err();
    assert_eq!(e.code, "certificate", "{e}");
    assert!(e.message.contains("adresse utilisée"), "{e}");
    assert!(vu.lock().unwrap().calls.is_empty());
    s.cut().await;

    // Le hub réémet son certificat serveur (autres adresses, échéance) avec la même AC : la
    // Station, qui n'a enregistré que l'AC, continue sans intervention.
    let renouvele = tls::ensure(dir.path(), &ips(&["127.0.0.1", "10.88.0.1"])).unwrap();
    assert!(renouvele.renewed);
    assert_ne!(renouvele.server_cert_pem, tunnel.server_cert_pem);
    assert_eq!(renouvele.ca_pem, tunnel.ca_pem);
    let (app, _) = faux_hub(&renouvele.ca_pem);
    let s = Https::start(app, &renouvele, 0).await;
    let lien = LienHub::new(&hub_config(&s.url(), false), station.path()).unwrap();
    lien.get("/api/v1/meta")
        .await
        .expect("certificat renouvelé par la même AC : accepté");
}

// ---------------------------------------------------------------------------------------------
// 2. Appairage vu de la Station (hub scripté, TLS réel)

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn appairage_nominal_meme_code_des_deux_cotes() {
    init();
    let dir = tempfile::tempdir().unwrap();
    let m = tls::ensure(dir.path(), &ips(&["127.0.0.1"])).unwrap();
    let (app, hub) = faux_hub(&m.ca_pem);
    let s = Https::start(app, &m, 0).await;

    let session = Session::start(&s.url(), "Station d'essai").await.unwrap();
    // Trois calculs, un seul code : la Station, le hub (code partagé) et la formule du contrat
    // réécrite ici.
    {
        let h = hub.lock().unwrap();
        assert_eq!(h.code.as_deref(), Some(session.code.as_str()));
        assert_eq!(
            code_independant(
                &m.ca_pem,
                &h.station_pub,
                h.station_nonce.as_deref().unwrap(),
                &h.hub_nonce
            ),
            session.code
        );
    }
    let ok = session.code.len() == 9
        && session.code.as_bytes()[4] == b'-'
        && session
            .code
            .bytes()
            .all(|c| c == b'-' || b"0123456789ABCDEFGHJKMNPQRSTVWXYZ".contains(&c));
    assert!(ok, "forme XXXX-XXXX de Crockford : {}", session.code);

    // Tant que l'opérateur n'a pas accepté : aucune liaison.
    let (state, binding) = session.poll().await.unwrap();
    assert_eq!(state, "pending");
    assert!(binding.is_none());

    hub.lock().unwrap().accepted = true;
    let (state, binding) = session.poll().await.unwrap();
    let b = binding.expect("liaison remise après acceptation");
    assert_eq!(state, "accepted");
    assert_eq!(
        b.url,
        s.url(),
        "l'adresse est celle que la Station a contactée"
    );
    assert_eq!(
        (b.mountpoint.as_str(), b.token.as_str()),
        ("ESSAI54", JETON)
    );
    assert_eq!(b.ca_pem, m.ca_pem);
    session.confirm().await.unwrap();
    let calls = hub.lock().unwrap().calls.clone();
    assert_eq!(
        calls.first().map(String::as_str),
        Some("POST /api/v1/pairing")
    );
    assert!(calls.last().unwrap().ends_with("/confirm"), "{calls:?}");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn la_station_abandonne_si_le_code_du_hub_n_est_pas_le_sien() {
    init();
    let dir = tempfile::tempdir().unwrap();
    let m = tls::ensure(dir.path(), &ips(&["127.0.0.1"])).unwrap();
    let (app, hub) = faux_hub(&m.ca_pem);
    hub.lock().unwrap().wrong_code = true;
    let s = Https::start(app, &m, 0).await;

    let e = Session::start(&s.url(), "Station d'essai")
        .await
        .err()
        .expect("code différent : appairage abandonné");
    assert!(
        e.to_string().contains("code du hub ne correspond pas"),
        "{e:#}"
    );
    // Rien ne suit : ni suivi, ni demande de jeton, ni confirmation.
    let calls = hub.lock().unwrap().calls.clone();
    assert_eq!(
        calls,
        vec![
            "POST /api/v1/pairing".to_string(),
            "POST /api/v1/pairing/pr1.essai0000001/reveal".to_string()
        ]
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn la_station_ne_revele_rien_a_une_machine_intercalee() {
    init();
    let (vrai, intrus) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
    let vrai_hub = tls::ensure(vrai.path(), &ips(&["127.0.0.1"])).unwrap();
    let machine = tls::ensure(intrus.path(), &ips(&["127.0.0.1"])).unwrap();
    // La machine intercalée présente son propre certificat et relaie l'AC du vrai hub.
    let (app, hub) = faux_hub(&vrai_hub.ca_pem);
    let s = Https::start(app, &machine, 0).await;

    let e = Session::start(&s.url(), "Station d'essai")
        .await
        .err()
        .expect("certificat étranger à l'AC annoncée : refus");
    assert!(
        e.to_string().contains("ne correspond pas à son AC"),
        "{e:#}"
    );
    // L'aléa de la Station n'a pas été révélé : pas de code, pas de suite.
    let h = hub.lock().unwrap();
    assert_eq!(h.calls, vec!["POST /api/v1/pairing".to_string()]);
    assert!(h.station_nonce.is_none() && h.code.is_none());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn la_station_refuse_une_ac_ou_un_code_changes_en_cours_de_route() {
    init();
    let (d1, d2) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
    let m = tls::ensure(d1.path(), &ips(&["127.0.0.1"])).unwrap();
    let autre = tls::ensure(d2.path(), &ips(&["127.0.0.1"])).unwrap();

    // AC différente rendue avec la liaison : pas de liaison.
    let (app, hub) = faux_hub(&m.ca_pem);
    let s = Https::start(app, &m, 0).await;
    let session = Session::start(&s.url(), "Station d'essai").await.unwrap();
    {
        let mut h = hub.lock().unwrap();
        h.accepted = true;
        h.ca_on_accept = Some(autre.ca_pem.clone());
    }
    let e = session.poll().await.err().expect("AC modifiée : refus");
    assert!(e.to_string().contains("AC modifiée"), "{e:#}");

    // Code différent rendu avec la liaison : pas de liaison non plus.
    let (app, hub) = faux_hub(&m.ca_pem);
    let s = Https::start(app, &m, 0).await;
    let session = Session::start(&s.url(), "Station d'essai").await.unwrap();
    {
        let mut h = hub.lock().unwrap();
        h.accepted = true;
        h.code = Some("0000-0000".into());
    }
    let e = session.poll().await.err().expect("code modifié : refus");
    assert!(e.to_string().contains("code d'appairage modifié"), "{e:#}");

    // Refus et expiration annoncés par le hub : états rendus tels quels, sans liaison.
    for state in ["refused", "expired"] {
        let (app, hub) = faux_hub(&m.ca_pem);
        let s = Https::start(app, &m, 0).await;
        let session = Session::start(&s.url(), "Station d'essai").await.unwrap();
        hub.lock().unwrap().state_override = Some(state);
        let (got, binding) = session.poll().await.unwrap();
        assert_eq!(got, state);
        assert!(binding.is_none());
    }

    // Le certificat change après l'ouverture (autre AC) : la suite est refusée, raison dite.
    let (app, _) = faux_hub(&m.ca_pem);
    let s = Https::start(app, &m, 0).await;
    let session = Session::start(&s.url(), "Station d'essai").await.unwrap();
    let port = s.addr.port();
    s.cut().await;
    let (app, vu) = faux_hub(&autre.ca_pem);
    let _intrus = Https::start(app, &autre, port).await;
    let e = session
        .poll()
        .await
        .err()
        .expect("autre certificat : refus");
    assert!(e.to_string().contains("certificat du hub refusé"), "{e:#}");
    assert!(vu.lock().unwrap().calls.is_empty());
}

/// Tunnel d'essai devant un serveur : relaie les octets tels quels. Sert à couper « en silence »,
/// comme un hub arrêté derrière un tunnel ou un routeur : la Station n'apprend rien de la coupure,
/// ses connexions restent ouvertes de son côté, et le premier octet qu'elle y envoie ensuite
/// reçoit une fin brutale (RST, « connection reset »).
struct Tunnel {
    port: u16,
    ecoute: tokio::task::JoinHandle<()>,
    coupe: tokio::sync::watch::Sender<bool>,
    /// Connexions ouvertes par la Station à travers ce tunnel.
    connexions: Arc<std::sync::atomic::AtomicUsize>,
}

impl Tunnel {
    async fn start(port: u16, vers: SocketAddr) -> Self {
        let ecoute = TcpListener::bind(("127.0.0.1", port)).await.unwrap();
        let port = ecoute.local_addr().unwrap().port();
        let (coupe, _) = tokio::sync::watch::channel(false);
        let connexions = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let (signal, compte) = (coupe.clone(), connexions.clone());
        let ecoute = tokio::spawn(async move {
            loop {
                let Ok((mut client, _)) = ecoute.accept().await else {
                    return;
                };
                compte.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                let mut coupe = signal.subscribe();
                tokio::spawn(async move {
                    let Ok(mut serveur) = tokio::net::TcpStream::connect(vers).await else {
                        return;
                    };
                    tokio::select! {
                        _ = tokio::io::copy_bidirectional(&mut client, &mut serveur) => return,
                        _ = coupe.wait_for(|c| *c) => {}
                    }
                    // Coupé : le serveur est lâché, la Station n'en sait rien. Au premier octet
                    // qu'elle envoie, fin brutale.
                    drop(serveur);
                    let mut octet = [0u8; 1];
                    if matches!(client.read(&mut octet).await, Ok(n) if n > 0) {
                        let _ = client.set_zero_linger();
                    }
                });
            }
        });
        Self {
            port,
            ecoute,
            coupe,
            connexions,
        }
    }

    fn url(&self) -> String {
        format!("https://127.0.0.1:{}", self.port)
    }

    fn connexions(&self) -> usize {
        self.connexions.load(std::sync::atomic::Ordering::SeqCst)
    }

    /// Plus rien n'écoute sur le port, et les connexions déjà ouvertes meurent sans prévenir.
    async fn couper_en_silence(&self) {
        self.ecoute.abort();
        let _ = self.coupe.send(true);
        for _ in 0..50 {
            if tokio::net::TcpStream::connect(("127.0.0.1", self.port))
                .await
                .is_err()
            {
                return;
            }
            tokio::time::sleep(Duration::from_millis(50)).await;
        }
        panic!("le tunnel d'essai écoute encore après la coupure");
    }
}

/// Défaut vu en CI le 30/11/2026 : après une coupure du hub, la Station réutilisait la connexion
/// gardée ouverte et rendait « connection reset » au lieu d'en ouvrir une neuve. Ici le hub est
/// coupé en silence puis relancé à la même adresse entre deux requêtes : la requête suivante doit
/// aboutir, sur une connexion neuve, et n'arriver qu'une fois au hub.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn hub_coupe_puis_relance_la_station_ouvre_une_connexion_neuve() {
    init();
    let d = tempfile::tempdir().unwrap();
    let m = tls::ensure(d.path(), &ips(&["127.0.0.1"])).unwrap();
    let (app, hub) = faux_hub(&m.ca_pem);
    let s = Https::start(app, &m, 0).await;

    // 1. Appairage en cours : la demande est ouverte, le hub est coupé puis relancé, la Station
    //    redemande où en est sa demande.
    let t1 = Tunnel::start(0, s.addr).await;
    let session = Session::start(&t1.url(), "Station d'essai").await.unwrap();
    let (etat, _) = session.poll().await.unwrap();
    assert_eq!(etat, "pending");
    t1.couper_en_silence().await;
    let t2 = Tunnel::start(t1.port, s.addr).await;
    let avant = hub.lock().unwrap().calls.len();
    let (etat, _) = session
        .poll()
        .await
        .expect("hub relancé : la demande est relue sur une connexion neuve");
    assert_eq!(etat, "pending");
    assert_eq!(
        t2.connexions(),
        1,
        "une connexion neuve vers le hub relancé"
    );
    assert_eq!(
        hub.lock().unwrap().calls.len(),
        avant + 1,
        "la requête n'arrive qu'une fois au hub"
    );
    // Une requête qui ne se rejoue pas (confirmation, POST) part elle aussi sur une connexion
    // neuve après une nouvelle coupure, une seule fois.
    hub.lock().unwrap().accepted = true;
    t2.couper_en_silence().await;
    let t3 = Tunnel::start(t1.port, s.addr).await;
    let avant = hub.lock().unwrap().calls.len();
    session
        .confirm()
        .await
        .expect("hub relancé : la confirmation part sur une connexion neuve");
    assert_eq!(t3.connexions(), 1);
    assert_eq!(hub.lock().unwrap().calls.len(), avant + 1);

    // 2. Station reliée (client de l'API des stations, jeton) : même coupure entre deux lectures,
    //    puis avant un envoi (POST de télémétrie).
    let station = station_dir(&m.ca_pem);
    let t4 = Tunnel::start(0, s.addr).await;
    let lien = LienHub::new(&hub_config(&t4.url(), false), station.path()).unwrap();
    lien.get("/api/v1/meta").await.expect("première lecture");
    t4.couper_en_silence().await;
    let t5 = Tunnel::start(t4.port, s.addr).await;
    let avant = hub.lock().unwrap().calls.len();
    let meta = lien
        .get("/api/v1/meta")
        .await
        .expect("hub relancé : lecture sur une connexion neuve");
    assert_eq!(meta["hub_instance_id"], "essai-instance");
    assert_eq!(t5.connexions(), 1);
    assert_eq!(hub.lock().unwrap().calls.len(), avant + 1);
    t5.couper_en_silence().await;
    let t6 = Tunnel::start(t4.port, s.addr).await;
    lien.post_json("/api/v1/station/telemetry", &json!({"essai": true}))
        .await
        .expect("hub relancé : envoi sur une connexion neuve");
    assert_eq!(t6.connexions(), 1);
    assert_eq!(
        hub.lock().unwrap().telemetry.len(),
        1,
        "la télémétrie n'arrive qu'une fois au hub"
    );

    // 3. Hub coupé et pas relancé : l'échec est dit tel quel (« hub injoignable »), sans attendre.
    t6.couper_en_silence().await;
    let e = lien.get("/api/v1/meta").await.unwrap_err();
    assert_eq!((e.http, e.code.as_str()), (None, "network"), "{e}");
    assert!(e.retryable);
}

/// Station réelle (routeur de `station-core`, page « Relier au hub ») sur la boucle locale, en
/// HTTP comme sur le Raspberry Pi. Rend son adresse ; `dir` garde sa configuration.
async fn station_locale(dir: &Path) -> String {
    let path = dir.join("station.toml");
    let text = "[[pipeline]]\nid = \"base\"\nenabled = false\n[[pipeline.input]]\nkind = \"tcp\"\naddress = \"127.0.0.1:1\"\n";
    std::fs::write(&path, text).unwrap();
    let cfg = station_core::config::Config::load(&path).unwrap();
    let shared = Arc::new(station_core::state::Shared {
        edition: station_core::Edition::Station,
        name: "Station d'essai".into(),
        started_ms: 0,
        pipelines: vec![],
        hub: vec![],
        corrections: vec![],
        advice_applied: vec![],
    });
    let app = station_core::api::router(shared, cfg, path);
    let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = listener.local_addr().unwrap();
    tokio::spawn(async move {
        let _ = axum::serve(
            listener,
            app.into_make_service_with_connect_info::<SocketAddr>(),
        )
        .await;
    });
    let url = format!("http://{addr}");
    assert_eq!(
        http()
            .post(format!("{url}/api/login/setup"))
            .json(&json!({"password": TEST_PASSWORD}))
            .send()
            .await
            .unwrap()
            .status(),
        200
    );
    url
}

const TEST_PASSWORD: &str = "mot de passe du banc local";

/// Requête de la page « Relier au hub » à sa Station.
async fn page(station: &str, action: &str, body: Value) -> (u16, Value) {
    let r = http()
        .post(format!("{station}/api/pairing/{action}"))
        .basic_auth("banc", Some(TEST_PASSWORD))
        .json(&body)
        .send()
        .await
        .unwrap();
    let status = r.status().as_u16();
    (status, r.json().await.unwrap_or_default())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn annuler_sur_la_station_previent_le_hub() {
    init();
    let dir = tempfile::tempdir().unwrap();
    let m = tls::ensure(&dir.path().join("tls"), &ips(&["127.0.0.1"])).unwrap();
    let (app, hub) = faux_hub(&m.ca_pem);
    let s = Https::start(app, &m, 0).await;
    let station = station_locale(dir.path()).await;
    let demande = json!({"url": s.url(), "pipeline": "base"});

    let (st, v) = page(&station, "start", demande.clone()).await;
    assert_eq!((st, v["state"].as_str()), (200, Some("pending")), "{v}");
    let (st, v) = page(&station, "cancel", json!({})).await;
    assert_eq!((st, v["state"].as_str()), (200, Some("cancelled")), "{v}");
    {
        let h = hub.lock().unwrap();
        assert!(h.cancelled, "annulation signée reçue par le hub");
        assert_eq!(
            h.calls.last().map(String::as_str),
            Some("POST /api/v1/pairing/pr1.essai0000001/withdraw"),
            "{:?}",
            h.calls
        );
    }
    // Plus rien côté Station : une nouvelle demande est possible tout de suite.
    let (st, v) = page(&station, "poll", json!({})).await;
    assert_eq!((st, v["code"].as_str()), (404, Some("no_pairing")), "{v}");

    // Hub injoignable au moment d'annuler : l'annulation locale a lieu quand même, vite.
    let (st, v) = page(&station, "start", demande.clone()).await;
    assert_eq!(st, 200, "{v}");
    s.cut().await;
    let t0 = Instant::now();
    let (st, v) = page(&station, "cancel", json!({})).await;
    assert_eq!((st, v["state"].as_str()), (200, Some("cancelled")), "{v}");
    assert!(t0.elapsed() < Duration::from_secs(8), "{:?}", t0.elapsed());
    let (st, v) = page(&station, "poll", json!({})).await;
    assert_eq!((st, v["code"].as_str()), (404, Some("no_pairing")), "{v}");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn hub_sature_la_station_dit_quoi_faire() {
    init();
    let dir = tempfile::tempdir().unwrap();
    let m = tls::ensure(&dir.path().join("tls"), &ips(&["127.0.0.1"])).unwrap();
    let (app, hub) = faux_hub(&m.ca_pem);
    hub.lock().unwrap().open_status = Some(StatusCode::TOO_MANY_REQUESTS);
    let s = Https::start(app, &m, 0).await;
    let station = station_locale(dir.path()).await;
    let (st, v) = page(
        &station,
        "start",
        json!({"url": s.url(), "pipeline": "base"}),
    )
    .await;
    assert_eq!((st, v["code"].as_str()), (429, Some("hub_busy")), "{v}");
    let msg = v["error"].as_str().unwrap();
    assert!(
        msg.contains("trop de demandes en attente sur le hub")
            && msg.contains("refuser par l'opérateur"),
        "{msg}"
    );
}

// ---------------------------------------------------------------------------------------------
// 3. Coupure et retour du tunnel : la Station continue de diffuser et se relie seule

/// Faux récepteur : une 1005 et une MSM7 minimale toutes les 200 ms.
async fn faux_recepteur() -> String {
    use gnss_codec::station::{encode_1005, StationPosition};
    let p = StationPosition {
        msg_type: 1005,
        station_id: 7,
        gps: true,
        galileo: true,
        x: 4_202_000.0,
        y: 171_000.0,
        z: 4_780_000.0,
        ..Default::default()
    };
    let mut frames = gnss_codec::encode_frame(&encode_1005(&p));
    frames.extend(gnss_codec::encode_frame(&[
        0x43, 0x50, 0x05, 0x06, 0x07, 0x08,
    ]));
    let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = l.local_addr().unwrap().to_string();
    tokio::spawn(async move {
        loop {
            let Ok((mut s, _)) = l.accept().await else {
                return;
            };
            let frames = frames.clone();
            tokio::spawn(async move {
                while s.write_all(&frames).await.is_ok() {
                    tokio::time::sleep(Duration::from_millis(200)).await;
                }
            });
        }
    });
    addr
}

/// Faux caster : accepte toute source NTRIP, compte les octets reçus ; peut être coupé puis remis
/// sur le même port.
struct Caster {
    port: u16,
    bytes: Arc<std::sync::atomic::AtomicU64>,
    sessions: Arc<std::sync::atomic::AtomicU64>,
    tasks: Arc<Mutex<Vec<tokio::task::JoinHandle<()>>>>,
}

impl Caster {
    async fn start(port: u16) -> Self {
        let mut l = None;
        for _ in 0..50 {
            match TcpListener::bind(("127.0.0.1", port)).await {
                Ok(x) => {
                    l = Some(x);
                    break;
                }
                Err(_) => tokio::time::sleep(Duration::from_millis(100)).await,
            }
        }
        let l = l.expect("port du faux caster libre");
        let c = Self {
            port: l.local_addr().unwrap().port(),
            bytes: Arc::default(),
            sessions: Arc::default(),
            tasks: Arc::default(),
        };
        let (bytes, sessions, tasks) = (c.bytes.clone(), c.sessions.clone(), c.tasks.clone());
        let conns = tasks.clone();
        let accept = tokio::spawn(async move {
            loop {
                let Ok((mut s, _)) = l.accept().await else {
                    return;
                };
                let (bytes, sessions) = (bytes.clone(), sessions.clone());
                let t = tokio::spawn(async move {
                    use std::sync::atomic::Ordering::Relaxed;
                    let mut head = Vec::new();
                    let mut buf = [0u8; 4096];
                    let mut answered = false;
                    loop {
                        let n = match s.read(&mut buf).await {
                            Ok(0) | Err(_) => return,
                            Ok(n) => n,
                        };
                        if answered {
                            bytes.fetch_add(n as u64, Relaxed);
                            continue;
                        }
                        head.extend_from_slice(&buf[..n]);
                        if head.windows(4).any(|w| w == b"\r\n\r\n") {
                            answered = true;
                            sessions.fetch_add(1, Relaxed);
                            let reply: &[u8] = if head.starts_with(b"POST ") {
                                b"HTTP/1.1 200 OK\r\n\r\n"
                            } else {
                                b"ICY 200 OK\r\n\r\n"
                            };
                            if s.write_all(reply).await.is_err() {
                                return;
                            }
                        }
                    }
                });
                conns.lock().unwrap().push(t);
            }
        });
        tasks.lock().unwrap().push(accept);
        c
    }

    fn bytes(&self) -> u64 {
        self.bytes.load(std::sync::atomic::Ordering::Relaxed)
    }

    fn sessions(&self) -> u64 {
        self.sessions.load(std::sync::atomic::Ordering::Relaxed)
    }

    /// Coupe l'écoute et toutes les sessions (le caster du hub derrière un tunnel tombé).
    async fn cut(&self) {
        for t in self.tasks.lock().unwrap().drain(..) {
            t.abort();
        }
        for _ in 0..50 {
            if tokio::net::TcpStream::connect(("127.0.0.1", self.port))
                .await
                .is_err()
            {
                return;
            }
            tokio::time::sleep(Duration::from_millis(50)).await;
        }
        panic!("le faux caster écoute encore après la coupure");
    }
}

fn output_state(shared: &station_core::state::Shared, name: &str) -> Value {
    shared.snapshot()["pipelines"][0]["outputs"]
        .as_array()
        .and_then(|o| o.iter().find(|x| x["name"] == name).cloned())
        .unwrap_or_default()
}

fn link(h: &HubHandle) -> (String, Option<String>, Option<String>) {
    let s = h.lock().unwrap();
    (
        s.state.to_string(),
        s.last_error_code.clone(),
        s.last_error.clone(),
    )
}

/// Station complète en mémoire : une chaîne (faux récepteur), une sortie vers le caster du hub
/// (par le « tunnel ») et une vers un autre caster, la liaison au hub en HTTPS épinglé.
async fn station_reliee(
    id: &str,
    ca_pem: &str,
    hub_url: &str,
    caster_hub: u16,
    caster_autre: u16,
) -> (
    tempfile::TempDir,
    Arc<station_core::state::Shared>,
    HubHandle,
) {
    let rx = faux_recepteur().await;
    let dir = station_dir(ca_pem);
    let config = dir.path().join("station.toml");
    std::fs::write(
        &config,
        format!(
            r#"[station]
name = "Station d'essai"
[api]
listen = "127.0.0.1:0"
[[pipeline]]
id = "{id}"
[[pipeline.input]]
kind = "tcp"
address = "{rx}"
[[pipeline.output]]
kind = "ntrip"
name = "hub"
host = "127.0.0.1"
port = {caster_hub}
mountpoint = "ESSAI54"
version = 1
password_file = "secrets/source"
[[pipeline.output]]
kind = "ntrip"
name = "autre"
host = "127.0.0.1"
port = {caster_autre}
mountpoint = "AUTRE"
version = 1
password_file = "secrets/source"
[[hub]]
url = "{hub_url}"
pipeline = "{id}"
ca_file = "secrets/hub-ca.pem"
token_file = "secrets/jeton"
telemetry = true
events = false
reports = false
metadata = false
update = false
"#
        ),
    )
    .unwrap();
    let cfg = station_core::config::Config::load(&config).expect("configuration d'essai valide");
    let fingerprint = station_core::pairing::config_fingerprint(&cfg).unwrap();
    let hub_cfg = cfg.hub[0].clone();
    let shared = station_core::start(
        station_core::Edition::Station,
        cfg,
        dir.path().to_path_buf(),
    )
    .unwrap();
    let handle = shared.hub[0].handle.clone();
    tokio::spawn(station_core::hub::run(
        hub_cfg,
        dir.path().to_path_buf(),
        shared.clone(),
        handle.clone(),
        station_core::Edition::Station,
        None,
        None,
        false,
        config,
        fingerprint,
    ));
    (dir, shared, handle)
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
async fn tunnel_coupe_la_station_diffuse_toujours_puis_se_relie_seule() {
    init();
    let dir = tempfile::tempdir().unwrap();
    let m = tls::ensure(dir.path(), &ips(&["127.0.0.1"])).unwrap();
    let (app, _vu) = faux_hub(&m.ca_pem);
    let hub = Https::start(app, &m, 0).await;
    let caster_hub = Caster::start(0).await;
    let caster_autre = Caster::start(0).await;
    let (_station, shared, liaison) = station_reliee(
        "essai-tunnel",
        &m.ca_pem,
        &hub.url(),
        caster_hub.port,
        caster_autre.port,
    )
    .await;

    // Régime établi : liaison « ok », les deux casters alimentés.
    wait_for("liaison au hub établie", Duration::from_secs(20), || {
        link(&liaison).0 == "ok"
    })
    .await;
    wait_for("deux casters alimentés", Duration::from_secs(20), || {
        caster_hub.bytes() > 0 && caster_autre.bytes() > 0
    })
    .await;
    assert_eq!(caster_autre.sessions(), 1);

    // Coupure du tunnel : ni l'API du hub ni son caster ne répondent plus.
    hub.cut().await;
    caster_hub.cut().await;
    let avant = caster_autre.bytes();
    wait_for(
        "coupure vue par la liaison",
        Duration::from_secs(20),
        || link(&liaison).0 == "retry",
    )
    .await;
    let (_, code, message) = link(&liaison);
    assert_eq!(code.as_deref(), Some("network"), "{message:?}");
    wait_for(
        "coupure vue par la sortie du hub",
        Duration::from_secs(20),
        || output_state(&shared, "hub")["state"] != "connected",
    )
    .await;
    // Pendant la coupure, l'autre caster reçoit toujours, sans nouvelle session.
    tokio::time::sleep(Duration::from_secs(2)).await;
    assert!(
        caster_autre.bytes() > avant + 100,
        "l'autre caster doit rester alimenté pendant la coupure ({} → {})",
        avant,
        caster_autre.bytes()
    );
    assert_eq!(output_state(&shared, "autre")["state"], "connected");
    assert_eq!(caster_autre.sessions(), 1, "sortie restée connectée");

    // Retour du tunnel sur les mêmes adresses : reprise sans intervention.
    let (app, vu) = faux_hub(&m.ca_pem);
    let _hub = Https::start(app, &m, hub.addr.port()).await;
    let caster_hub2 = Caster::start(caster_hub.port).await;
    wait_for("liaison au hub rétablie", Duration::from_secs(30), || {
        link(&liaison).0 == "ok"
    })
    .await;
    wait_for(
        "caster du hub de nouveau alimenté",
        Duration::from_secs(30),
        || caster_hub2.bytes() > 0,
    )
    .await;
    assert_eq!(output_state(&shared, "hub")["state"], "connected");
    assert_eq!(
        caster_autre.sessions(),
        1,
        "aucune reconnexion de l'autre caster"
    );
    assert!(
        vu.lock().unwrap().bearer_seen > 0,
        "le hub revenu est de nouveau lu"
    );
    let (_, code, message) = link(&liaison);
    assert_eq!((code, message), (None, None), "erreur effacée au retour");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
async fn liaison_signale_un_certificat_etranger_sans_cesser_de_diffuser() {
    init();
    let (d1, d2) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
    let m = tls::ensure(d1.path(), &ips(&["127.0.0.1"])).unwrap();
    let autre = tls::ensure(d2.path(), &ips(&["127.0.0.1"])).unwrap();
    // À l'adresse du hub répond une machine qui présente le certificat d'une autre AC.
    let (app, vu) = faux_hub(&autre.ca_pem);
    let intrus = Https::start(app, &autre, 0).await;
    let caster_hub = Caster::start(0).await;
    let caster_autre = Caster::start(0).await;
    let (_station, shared, liaison) = station_reliee(
        "essai-certificat",
        &m.ca_pem,
        &intrus.url(),
        caster_hub.port,
        caster_autre.port,
    )
    .await;

    wait_for(
        "certificat refusé signalé",
        Duration::from_secs(20),
        || link(&liaison).0 == "error",
    )
    .await;
    let (_, code, message) = link(&liaison);
    assert_eq!(code.as_deref(), Some("certificate"));
    assert!(message.unwrap().contains("certificat du hub refusé"));
    // La page d'état le dit (voyant en avertissement), et la diffusion continue.
    let snap = shared.snapshot();
    assert_eq!(snap["hub"]["state"], "error");
    wait_for("casters alimentés", Duration::from_secs(20), || {
        caster_hub.bytes() > 0 && caster_autre.bytes() > 0
    })
    .await;
    // Plusieurs essais plus tard : toujours aucun jeton ni requête partis vers l'intrus.
    tokio::time::sleep(Duration::from_secs(5)).await;
    let vu = vu.lock().unwrap();
    assert_eq!((vu.bearer_seen, vu.calls.len()), (0, 0));
}

// ---------------------------------------------------------------------------------------------
// 4. `HUB_TLS_ADMIN=vpn` : par l'HTTPS des stations, les comptes ne passent que par le tunnel

/// Adresse de connexion simulée (en-tête d'essai) : la garde se fonde sur l'adresse réellement
/// connectée, que seul le serveur connaît ; ici tout arrive de la boucle locale.
async fn pair_simule(mut req: Request, next: Next) -> Response {
    let ip = req
        .headers()
        .get("x-essai-pair")
        .and_then(|v| v.to_str().ok())
        .and_then(|v| v.parse::<IpAddr>().ok());
    if let Some(ip) = ip {
        req.extensions_mut()
            .insert(ConnectInfo(SocketAddr::new(ip, 40_000)));
    }
    next.run(req).await
}

fn config(tls_dir: &Path, updates_dir: &Path, tls_admin: &str) -> Config {
    init();
    let mut cfg = Config::from_env().unwrap();
    cfg.jwt_secret = SECRET_JWT.into();
    cfg.auth_off = false;
    cfg.mfa_policy = "optional".into();
    cfg.tls_admin = tls_admin.into();
    cfg.tls_bind = Some("127.0.0.1:8443".into());
    cfg.tls_dir = tls_dir.to_path_buf();
    cfg.tls_sans = ips(&["127.0.0.1"]);
    cfg.updates_dir = updates_dir.to_path_buf();
    cfg.station_plain_http = "loopback".into();
    cfg.updates_vpn = "required".into();
    cfg
}

fn state(cfg: Config, pool: sqlx::PgPool) -> AppState {
    let (events, _) = tokio::sync::broadcast::channel::<String>(16);
    AppState {
        pool,
        mapi: rtkc_hub::mapi::Mapi::new("127.0.0.1", 1, "admin", "x").unwrap(),
        vpn: rtkc_hub::vpn::VpnConfig {
            enabled: true,
            dir: cfg.tls_dir.join("wg"),
            endpoint: None,
            subnet: "10.88.0".into(),
        },
        cfg: Arc::new(cfg),
        events,
        vbs_refresh: Arc::new(std::sync::atomic::AtomicBool::new(false)),
    }
}

/// Base injoignable : toute route qui en a besoin échoue vite (500), sans jamais être prise pour
/// un refus de la garde (403).
fn sans_base() -> sqlx::PgPool {
    sqlx::postgres::PgPoolOptions::new()
        .acquire_timeout(Duration::from_millis(300))
        .connect_lazy("postgres://x:y@127.0.0.1:1/aucune")
        .unwrap()
}

/// Sert le routeur du hub comme le fait le back-office : `transport` dit par quel écouteur la
/// requête est arrivée (8443 : `Tls`, 8080 : `Plain`).
async fn serve_hub(st: AppState, transport: Transport) -> SocketAddr {
    let app = rtkc_hub::api::router(st)
        .layer(Extension(transport))
        .layer(axum::middleware::from_fn(pair_simule));
    let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = l.local_addr().unwrap();
    tokio::spawn(async move {
        let _ = axum::serve(l, app.into_make_service_with_connect_info::<SocketAddr>()).await;
    });
    addr
}

fn jeton_admin() -> String {
    rtkc_hub::auth::issue_token(SECRET_JWT, 0, "essai", Role::Admin, 1).unwrap()
}

async fn status_of(
    addr: SocketAddr,
    method: reqwest::Method,
    path: &str,
    peer: &str,
    bearer: Option<&str>,
) -> (u16, Value) {
    let mut rq = http()
        .request(method.clone(), format!("http://{addr}/api/v1{path}"))
        .header("x-essai-pair", peer);
    if let Some(b) = bearer {
        rq = rq.bearer_auth(b);
    }
    if method == reqwest::Method::POST {
        rq = rq.json(&json!({"username": "admin", "password": "faux"}));
    }
    let r = rq.send().await.unwrap();
    let status = r.status().as_u16();
    (status, r.json().await.unwrap_or_default())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn administration_par_8443_reservee_au_tunnel() {
    let dir = tempfile::tempdir().unwrap();
    let admin = jeton_admin();
    let (get, post) = (reqwest::Method::GET, reqwest::Method::POST);
    let tls_vpn = serve_hub(
        state(config(dir.path(), dir.path(), "vpn"), sans_base()),
        Transport::Tls,
    )
    .await;

    // Hors tunnel (internet, réseau local, autre sous-réseau) : aucun compte, aucune connexion.
    for peer in ["203.0.113.7", "192.168.1.64", "10.88.1.5", "2001:db8::7"] {
        for (m, path, bearer) in [
            (post.clone(), "/auth/login", None),
            (get.clone(), "/auth/totp", Some(admin.as_str())),
            (get.clone(), "/station-ca", Some(admin.as_str())),
            (get.clone(), "/pairing", Some(admin.as_str())),
            (get.clone(), "/bases", Some(admin.as_str())),
            (get.clone(), "/vpn", Some(admin.as_str())),
        ] {
            let (s, b) = status_of(tls_vpn, m, path, peer, bearer).await;
            assert_eq!(
                (s, b["code"].as_str()),
                (403, Some("forbidden")),
                "{peer} {path} : {b}"
            );
        }
    }
    // Par le tunnel WireGuard (IPv4 ou IPv4 projetée) et la boucle locale : l'administration
    // répond (ici une route sans base de données).
    for peer in [
        "10.88.0.5",
        "10.88.0.254",
        "::ffff:10.88.0.9",
        "127.0.0.1",
        "::1",
    ] {
        let (s, b) = status_of(tls_vpn, get.clone(), "/station-ca", peer, Some(&admin)).await;
        assert_eq!(s, 200, "{peer} : {b}");
        // La connexion n'est plus refusée par la garde (elle échoue ensuite sur la base absente).
        let (s, _) = status_of(tls_vpn, post.clone(), "/auth/login", peer, None).await;
        assert_ne!(s, 403, "{peer} : connexion admise par la garde");
    }
    // Sans jeton, même par le tunnel : 401 (la garde ne remplace pas l'authentification).
    let (s, _) = status_of(tls_vpn, get.clone(), "/station-ca", "10.88.0.5", None).await;
    assert_eq!(s, 401);

    // Les stations, elles, passent de partout : l'appairage et l'API des stations ne sont pas des
    // comptes. (503 : ce hub d'essai n'a pas d'AC ; 401 : jeton absent ; jamais 403 de la garde.)
    let (s, b) = status_of(tls_vpn, post.clone(), "/pairing", "203.0.113.7", None).await;
    assert_ne!(s, 403, "appairage ouvert aux stations : {b}");
    let (s, b) = status_of(tls_vpn, get.clone(), "/station/status", "203.0.113.7", None).await;
    assert_eq!((s, b["code"].as_str()), (401, Some("token_missing")), "{b}");

    // `open` (défaut, hub sur réseau local) : pas de garde.
    let tls_open = serve_hub(
        state(config(dir.path(), dir.path(), "open"), sans_base()),
        Transport::Tls,
    )
    .await;
    let (s, _) = status_of(
        tls_open,
        get.clone(),
        "/station-ca",
        "203.0.113.7",
        Some(&admin),
    )
    .await;
    assert_eq!(s, 200);

    // L'écouteur HTTP (8080) n'est pas concerné : il se protège par son adresse d'écoute.
    let plain = serve_hub(
        state(config(dir.path(), dir.path(), "vpn"), sans_base()),
        Transport::Plain,
    )
    .await;
    let (s, _) = status_of(
        plain,
        get.clone(),
        "/station-ca",
        "192.168.1.20",
        Some(&admin),
    )
    .await;
    assert_eq!(s, 200);
    // … mais il n'ouvre jamais l'appairage, qui exige HTTPS.
    let (s, b) = status_of(plain, post.clone(), "/pairing", "192.168.1.64", None).await;
    assert_eq!((s, b["error"].as_str()), (403, Some("tls_required")), "{b}");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn garde_du_tunnel_meme_en_mode_developpement() {
    // `HUB_AUTH=off` (administrateur sans jeton depuis une adresse privée) ne doit pas lever
    // `HUB_TLS_ADMIN=vpn` : par 8443, une adresse du réseau local reste hors tunnel.
    let dir = tempfile::tempdir().unwrap();
    let mut cfg = config(dir.path(), dir.path(), "vpn");
    cfg.auth_off = true;
    let tls = serve_hub(state(cfg, sans_base()), Transport::Tls).await;
    let get = reqwest::Method::GET;
    let (s, b) = status_of(tls, get.clone(), "/station-ca", "192.168.1.64", None).await;
    assert_eq!(s, 403, "réseau local par 8443, hors tunnel : {b}");
    // Le tunnel passe la garde de 8443, mais le mode sans connexion ne fait jamais d'un pair du
    // tunnel un administrateur (audit extérieur F-01) : il lui faut un compte.
    let (s, b) = status_of(tls, get.clone(), "/station-ca", "10.88.0.5", None).await;
    assert_eq!(s, 401, "tunnel sans compte : {b}");
    let (s, b) = status_of(tls, get.clone(), "/station-ca", "127.0.0.1", None).await;
    assert_eq!(s, 200, "boucle locale : {b}");
}

// ---------------------------------------------------------------------------------------------
// 5. Avec PostgreSQL : le vrai hub et la vraie Station, de bout en bout

/// Hub complet sur une base jetable : HTTPS des stations (certificat réel) et HTTP de
/// l'administration.
struct Banc {
    pool: sqlx::PgPool,
    material: tls::Material,
    tls: Https,
    admin: SocketAddr,
    jwt: String,
    _dir: tempfile::TempDir,
    database: String,
    server_url: String,
}

impl Banc {
    async fn start() -> Self {
        init();
        let server_url = std::env::var("PAIRING_TEST_DATABASE_URL")
            .expect("PAIRING_TEST_DATABASE_URL : serveur PostgreSQL jetable requis");
        let database = format!("essai_liaison_{}", uuid::Uuid::new_v4().simple());
        let root = sqlx::postgres::PgPoolOptions::new()
            .max_connections(1)
            .connect(&server_url)
            .await
            .expect("connexion au serveur PostgreSQL d'essai");
        // Nom tiré au hasard ici (uuid), pas de donnée extérieure.
        sqlx::query(sqlx::AssertSqlSafe(format!("CREATE DATABASE {database}")))
            .execute(&root)
            .await
            .expect("création de la base d'essai");
        root.close().await;
        // Même serveur, base de l'essai : `postgres://…/base?options` → `…/essai_liaison_…?options`.
        let (address, options) = match server_url.split_once('?') {
            Some((a, o)) => (a, format!("?{o}")),
            None => (server_url.as_str(), String::new()),
        };
        let (prefix, _) = address.rsplit_once('/').expect("URL avec base");
        let pool = sqlx::postgres::PgPoolOptions::new()
            .max_connections(5)
            .connect(&format!("{prefix}/{database}{options}"))
            .await
            .unwrap();
        rtkc_hub::db::migrate(&pool).await.unwrap();
        sqlx::query("INSERT INTO bases (mountpoint, origin) VALUES ('ESSAI54', 'local')")
            .execute(&pool)
            .await
            .unwrap();
        let dir = tempfile::tempdir().unwrap();
        let (tls_dir, updates) = (dir.path().join("tls"), dir.path().join("updates"));
        std::fs::create_dir_all(&updates).unwrap();
        let material = tls::ensure(&tls_dir, &ips(&["127.0.0.1"])).unwrap();
        let st = state(config(&tls_dir, &updates, "open"), pool.clone());
        let app = rtkc_hub::api::router(st.clone());
        let tls = Https::start(app.layer(Extension(Transport::Tls)), &material, 0).await;
        let admin = serve_hub(st, Transport::Plain).await;
        Self {
            pool,
            material,
            tls,
            admin,
            jwt: jeton_admin(),
            _dir: dir,
            database,
            server_url,
        }
    }

    /// Requête d'un opérateur (interface d'administration).
    async fn operator(
        &self,
        method: reqwest::Method,
        path: &str,
        body: Option<Value>,
    ) -> (u16, Value) {
        let mut rq = http()
            .request(method, format!("http://{}/api/v1{path}", self.admin))
            .bearer_auth(&self.jwt);
        if let Some(b) = body {
            rq = rq.json(&b);
        }
        let r = rq
            .send()
            .await
            .unwrap_or_else(|e| panic!("requête opérateur {path} : {e:?}"));
        let status = r.status().as_u16();
        (status, r.json().await.unwrap_or_default())
    }

    /// Demande en attente portant ce nom de Station, telle que l'opérateur la voit.
    async fn pending(&self, name: &str) -> Value {
        let (s, v) = self.operator(reqwest::Method::GET, "/pairing", None).await;
        assert_eq!(s, 200, "{v}");
        v["requests"]
            .as_array()
            .unwrap()
            .iter()
            .find(|r| r["name"] == name)
            .cloned()
            .unwrap_or_else(|| panic!("demande « {name} » absente : {v}"))
    }

    /// Code d'une demande, tel que l'opérateur le lit sur la Station (le hub ne le montre pas).
    async fn code_of(&self, id: &str) -> String {
        sqlx::query_scalar("SELECT code FROM pairing_requests WHERE id = $1")
            .bind(id)
            .fetch_one(&self.pool)
            .await
            .unwrap()
    }

    async fn scalar(&self, sql: &'static str) -> i64 {
        sqlx::query_scalar(sql).fetch_one(&self.pool).await.unwrap()
    }

    /// Arrête le hub d'essai et supprime sa base (quelques essais : une connexion peut traîner).
    async fn stop(self) {
        self.tls.handle.shutdown();
        self.pool.close().await;
        let drop = format!("DROP DATABASE IF EXISTS {} WITH (FORCE)", self.database);
        let mut last = String::new();
        for _ in 0..5 {
            let root = sqlx::postgres::PgPoolOptions::new()
                .max_connections(1)
                .connect(&self.server_url)
                .await;
            match root {
                Ok(root) => match sqlx::query(sqlx::AssertSqlSafe(drop.clone()))
                    .execute(&root)
                    .await
                {
                    Ok(_) => return,
                    Err(e) => last = e.to_string(),
                },
                Err(e) => last = e.to_string(),
            }
            tokio::time::sleep(Duration::from_millis(500)).await;
        }
        panic!("base d'essai {} non supprimée : {last}", self.database);
    }
}

/// Station « nue » parlant le contrat 20 à la main : pour les cas que le vrai client ne produit
/// pas (révélation tardive, rejeu, mauvaise clé).
struct Brute {
    key: ring::signature::Ed25519KeyPair,
    public: String,
    nonce: [u8; 16],
    client: reqwest::Client,
    base: String,
}

impl Brute {
    fn new(b: &Banc) -> Self {
        use ring::signature::KeyPair;
        let rng = ring::rand::SystemRandom::new();
        let doc = ring::signature::Ed25519KeyPair::generate_pkcs8(&rng).unwrap();
        let key = ring::signature::Ed25519KeyPair::from_pkcs8(doc.as_ref()).unwrap();
        let client = reqwest::Client::builder()
            .no_proxy()
            .tls_built_in_root_certs(false)
            .add_root_certificate(
                reqwest::Certificate::from_pem(b.material.ca_pem.as_bytes()).unwrap(),
            )
            .build()
            .unwrap();
        Self {
            public: format!("ed25519:{}", B64.encode(key.public_key().as_ref())),
            key,
            nonce: rand::random(),
            client,
            base: b.tls.url(),
        }
    }

    async fn open(&self, name: &str) -> (u16, Value) {
        let r = self
            .client
            .post(format!("{}/api/v1/pairing", self.base))
            .json(&json!({"station_pub": self.public, "commit": sha256_hex(&self.nonce), "name": name}))
            .send()
            .await
            .unwrap();
        (r.status().as_u16(), r.json().await.unwrap_or_default())
    }

    /// Requête signée ; `age_s` vieillit l'horodatage (rejeu d'une requête captée).
    async fn signed(
        &self,
        key: &ring::signature::Ed25519KeyPair,
        method: &str,
        path: &str,
        body: Option<Value>,
        age_s: i64,
    ) -> (u16, Value) {
        let bytes = body.map(|b| b.to_string().into_bytes()).unwrap_or_default();
        let t = horodate::Horodate::now().timestamp() - age_s;
        let msg = format!("rtkc-pairing-v1 {method} {path} {t} {}", sha256_hex(&bytes));
        let r = self
            .client
            .request(method.parse().unwrap(), format!("{}{path}", self.base))
            .header("X-Pairing-Time", t.to_string())
            .header(
                "X-Pairing-Signature",
                B64.encode(key.sign(msg.as_bytes()).as_ref()),
            )
            .header("Content-Type", "application/json")
            .body(bytes)
            .send()
            .await
            .unwrap();
        (r.status().as_u16(), r.json().await.unwrap_or_default())
    }

    /// Demande avec ce que la Station dit d'elle (nom de base, position approchée, récepteurs).
    async fn open_with(&self, extra: Value) -> (u16, Value) {
        let mut body = json!({"station_pub": self.public, "commit": sha256_hex(&self.nonce)});
        for (k, v) in extra.as_object().unwrap() {
            body[k] = v.clone();
        }
        let r = self
            .client
            .post(format!("{}/api/v1/pairing", self.base))
            .json(&body)
            .send()
            .await
            .unwrap();
        (r.status().as_u16(), r.json().await.unwrap_or_default())
    }

    /// Ouvre, révèle et renvoie (identifiant, réponse de la révélation).
    async fn open_reveal(&self, extra: Value) -> (String, Value) {
        let (s, opened) = self.open_with(extra).await;
        assert_eq!(s, 201, "{opened}");
        let id = opened["id"].as_str().unwrap().to_string();
        let (s, v) = self
            .signed(
                &self.key,
                "POST",
                &format!("/api/v1/pairing/{id}/reveal"),
                Some(self.reveal_body()),
                0,
            )
            .await;
        assert_eq!(s, 200, "{v}");
        (id, v)
    }

    async fn poll(&self, id: &str) -> Value {
        let (s, v) = self
            .signed(&self.key, "GET", &format!("/api/v1/pairing/{id}"), None, 0)
            .await;
        assert_eq!(s, 200, "{v}");
        v
    }

    fn reveal_body(&self) -> Value {
        json!({"station_nonce": B64.encode(self.nonce)})
    }
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn appairage_complet_puis_etat_de_la_station_vu_du_hub() {
    let b = Banc::start().await;
    let (get, post) = (reqwest::Method::GET, reqwest::Method::POST);

    // 1. La Station demande : le hub montre le même code à l'opérateur.
    let session = Session::start(&b.tls.url(), "Station du poste d’essai")
        .await
        .unwrap();
    let vue = b.pending("Station du poste d’essai").await;
    assert_eq!(vue["state"], "pending");
    // Le code n'est pas montré à l'opérateur : il tape celui de la Station.
    assert!(vue.get("code").is_none(), "{vue}");
    let code_hub: String = sqlx::query_scalar("SELECT code FROM pairing_requests WHERE id = $1")
        .bind(vue["id"].as_str().unwrap())
        .fetch_one(&b.pool)
        .await
        .unwrap();
    assert_eq!(code_hub, session.code, "même code des deux côtés");
    let (pubkey, sn, hn): (String, String, String) = sqlx::query_as(
        "SELECT station_pub, station_nonce, hub_nonce FROM pairing_requests WHERE id = $1",
    )
    .bind(vue["id"].as_str().unwrap())
    .fetch_one(&b.pool)
    .await
    .unwrap();
    assert_eq!(
        code_independant(&b.material.ca_pem, &pubkey, &sn, &hn),
        session.code,
        "formule du contrat 20.2"
    );
    // Rien n'est émis avant l'acceptation.
    assert_eq!(session.poll().await.unwrap().0, "pending");
    assert_eq!(b.scalar("SELECT count(*) FROM station_tokens").await, 0);

    // 2. L'opérateur se trompe de base : refus, la demande reste en attente.
    let id = vue["id"].as_str().unwrap().to_string();
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "INCONNUE", "code": session.code})),
        )
        .await;
    assert_eq!(s, 404, "{v}");
    assert_eq!(b.scalar("SELECT count(*) FROM station_tokens").await, 0);
    // Sans le code lu sur la Station : refus, rien n'est émis.
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54"})),
        )
        .await;
    assert_eq!(s, 400, "{v}");
    assert_eq!(b.scalar("SELECT count(*) FROM station_tokens").await, 0);
    // Code saisi différent de celui de la demande : refus, rien n'est émis.
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54", "code": "0000-0000"})),
        )
        .await;
    assert_eq!((s, v["code"].as_str()), (409, Some("conflict")), "{v}");
    assert_eq!(b.scalar("SELECT count(*) FROM station_tokens").await, 0);
    assert_eq!(session.poll().await.unwrap().0, "pending");

    // 3. Acceptation avec le bon code (saisi en minuscules, espaces autour) : la Station reçoit
    //    sa liaison, une fois.
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54", "code": format!(" {} ", session.code.to_lowercase())})),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    let (state, binding) = session.poll().await.unwrap();
    let liaison = binding.expect("liaison remise");
    assert_eq!(state, "accepted");
    assert_eq!(liaison.mountpoint, "ESSAI54");
    assert_eq!(liaison.ca_pem, b.material.ca_pem);
    assert!(liaison.update_signing_key.starts_with("ed25519:"));
    session.confirm().await.unwrap();

    // 4. Rejeux : la demande close ne rend plus rien, une seconde acceptation n'émet rien.
    let (state, binding) = session.poll().await.unwrap();
    assert_eq!(state, "done");
    assert!(binding.is_none(), "jeton jamais rendu après confirmation");
    session
        .confirm()
        .await
        .expect("confirmation répétée admise");
    let (s, _) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54"})),
        )
        .await;
    assert_eq!(s, 409);
    assert_eq!(b.scalar("SELECT count(*) FROM station_tokens").await, 1);
    assert_eq!(
        b.scalar("SELECT count(*) FROM pairing_requests WHERE state = 'done' AND token IS NULL")
            .await,
        1,
        "jeton en clair effacé du hub"
    );

    // 5. La Station enregistre sa liaison et lit le hub en HTTPS épinglé.
    let dir = tempfile::tempdir().unwrap();
    std::fs::create_dir_all(dir.path().join("secrets")).unwrap();
    std::fs::write(dir.path().join("secrets/hub-ca.pem"), &liaison.ca_pem).unwrap();
    std::fs::write(dir.path().join("secrets/jeton"), &liaison.token).unwrap();
    let lien = LienHub::new(&hub_config(&liaison.url, true), dir.path()).unwrap();
    let gen = lien.get("/api/v1/station/generations").await.unwrap();
    assert_eq!(gen["mountpoint"], "ESSAI54");
    let source_generation = gen["source_generation"].as_i64().unwrap();

    // 6. État de la Station vu du hub : jeton utilisé, puis télémétrie de la Station.
    let (s, v) = b
        .operator(get.clone(), "/bases/ESSAI54/station-tokens", None)
        .await;
    assert_eq!(s, 200, "{v}");
    let tokens = v["tokens"].as_array().unwrap();
    assert_eq!(tokens.len(), 1);
    assert!(
        tokens[0]["last_used_at"].is_string(),
        "dernier usage visible : {v}"
    );
    assert!(liaison
        .token
        .contains(tokens[0]["token_id"].as_str().unwrap()));

    let config = dir.path().join("station.toml");
    std::fs::write(
        &config,
        "[station]\nname = \"Station du poste d’essai\"\n[[pipeline]]\nid = \"essai-etat\"\nenabled = false\n\
         [[pipeline.input]]\nkind = \"tcp\"\naddress = \"127.0.0.1:1\"\n",
    )
    .unwrap();
    let cfg = station_core::config::Config::load(&config).unwrap();
    let shared = station_core::start(
        station_core::Edition::Station,
        cfg,
        dir.path().to_path_buf(),
    )
    .unwrap();
    let sample = uuid::Uuid::new_v4();
    let mut body = station_core::hub::telemetry_body(&shared, 0, &sample.to_string());
    body["mountpoint"] = json!("ESSAI54");
    let accepted = lien
        .post_idempotent(
            "/api/v1/station/telemetry",
            &body,
            source_generation,
            sample,
        )
        .await
        .expect("télémétrie de la Station acceptée par le hub");
    assert_eq!(accepted["accepted"], true);
    let (s, v) = b
        .operator(get.clone(), "/bases/ESSAI54/receiver", None)
        .await;
    assert_eq!(s, 200, "{v}");
    assert!(
        v["telemetry_at"].is_string(),
        "télémétrie visible dans la fiche : {v}"
    );
    // Même échantillon rejoué : accepté sans doublon.
    lien.post_idempotent(
        "/api/v1/station/telemetry",
        &body,
        source_generation,
        sample,
    )
    .await
    .expect("rejeu idempotent");
    assert_eq!(
        b.scalar("SELECT count(*) FROM telemetry WHERE mountpoint = 'ESSAI54'")
            .await,
        1
    );

    // 7. Jeton révoqué par l'opérateur : la Station est refusée.
    let token_id = tokens[0]["token_id"].as_str().unwrap();
    let (s, _) = b
        .operator(
            reqwest::Method::DELETE,
            &format!("/station-tokens/{token_id}"),
            None,
        )
        .await;
    assert_eq!(s, 200);
    let e = lien.get("/api/v1/station/generations").await.unwrap_err();
    assert_eq!((e.http, e.code.as_str()), (Some(401), "token_revoked"));
    assert_eq!(station_core::hub::link_state(&e), "refused");
    b.stop().await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn appairage_refuse_ou_expire_rien_n_est_emis() {
    let b = Banc::start().await;
    let post = reqwest::Method::POST;

    // Refus de l'opérateur.
    let session = Session::start(&b.tls.url(), "Station refusée")
        .await
        .unwrap();
    let id = b.pending("Station refusée").await["id"]
        .as_str()
        .unwrap()
        .to_string();
    let (s, _) = b
        .operator(post.clone(), &format!("/pairing/{id}/refuse"), None)
        .await;
    assert_eq!(s, 200);
    let (state, binding) = session.poll().await.unwrap();
    assert_eq!(state, "refused");
    assert!(binding.is_none());
    let (s, _) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54"})),
        )
        .await;
    assert_eq!(s, 409, "une demande refusée ne s'accepte plus");

    // Demande restée sans réponse : expirée, puis inacceptable.
    let session = Session::start(&b.tls.url(), "Station oubliée")
        .await
        .unwrap();
    let id = b.pending("Station oubliée").await["id"]
        .as_str()
        .unwrap()
        .to_string();
    sqlx::query(
        "UPDATE pairing_requests SET expires_at = now() - interval '1 second' WHERE id = $1",
    )
    .bind(&id)
    .execute(&b.pool)
    .await
    .unwrap();
    assert_eq!(session.poll().await.unwrap().0, "expired");
    let (s, _) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54"})),
        )
        .await;
    assert_eq!(s, 409, "une demande expirée ne s'accepte plus");

    // Demande acceptée, mais la Station ne vient pas chercher sa liaison à temps : le jeton en
    // clair est effacé et n'est jamais rendu.
    let session = Session::start(&b.tls.url(), "Station en retard")
        .await
        .unwrap();
    let id = b.pending("Station en retard").await["id"]
        .as_str()
        .unwrap()
        .to_string();
    let code = b.code_of(&id).await;
    let (s, _) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54", "code": code})),
        )
        .await;
    assert_eq!(s, 200);
    sqlx::query(
        "UPDATE pairing_requests SET expires_at = now() - interval '1 second' WHERE id = $1",
    )
    .bind(&id)
    .execute(&b.pool)
    .await
    .unwrap();
    let (state, binding) = session.poll().await.unwrap();
    assert_eq!(state, "expired");
    assert!(binding.is_none());
    assert!(
        session.confirm().await.is_err(),
        "confirmation d'une demande expirée refusée"
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM pairing_requests WHERE token IS NOT NULL")
            .await,
        0,
        "aucun jeton en clair ne reste sur le hub"
    );
    b.stop().await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn annulation_par_la_station_libere_la_place() {
    let b = Banc::start().await;
    let post = reqwest::Method::POST;
    let alerte_ouverte = |id: &str| {
        format!("SELECT count(*) FROM alerts WHERE key = 'pairing:{id}' AND resolved_at IS NULL")
    };

    // Trois demandes depuis la même adresse : la borne (3 par adresse) est atteinte, une
    // quatrième est refusée en 429, que la Station sait reconnaître.
    let mut sessions = Vec::new();
    for n in 0..3 {
        sessions.push(
            Session::start(&b.tls.url(), &format!("Station {n}"))
                .await
                .unwrap(),
        );
    }
    let e = Session::start(&b.tls.url(), "Station de trop")
        .await
        .err()
        .expect("borne de 3 demandes par adresse");
    assert!(
        e.downcast_ref::<station_core::pairing::HubBusy>().is_some(),
        "{e:#}"
    );

    // « Annuler / recommencer » trois fois : chaque carte disparaît chez l'opérateur, l'alerte est
    // levée, rien n'est émis.
    for (n, session) in sessions.iter().enumerate() {
        let id = b.pending(&format!("Station {n}")).await["id"]
            .as_str()
            .unwrap()
            .to_string();
        assert_eq!(
            sqlx::query_scalar::<_, i64>(sqlx::AssertSqlSafe(alerte_ouverte(&id)))
                .fetch_one(&b.pool)
                .await
                .unwrap(),
            1
        );
        assert_eq!(session.cancel().await.unwrap(), "cancelled");
        let vue = b.pending(&format!("Station {n}")).await;
        assert_eq!(
            (vue["state"].as_str(), vue["decided_by"].as_str()),
            (Some("cancelled"), Some("station")),
            "{vue}"
        );
        assert_eq!(
            sqlx::query_scalar::<_, i64>(sqlx::AssertSqlSafe(alerte_ouverte(&id)))
                .fetch_one(&b.pool)
                .await
                .unwrap(),
            0,
            "alerte levée"
        );
        // Annulation rejouée : sans effet et sans erreur.
        assert_eq!(session.cancel().await.unwrap(), "cancelled");
        assert_eq!(session.poll().await.unwrap().0, "cancelled");
        let (s, _) = b
            .operator(
                post.clone(),
                &format!("/pairing/{id}/accept"),
                Some(json!({"mountpoint": "ESSAI54"})),
            )
            .await;
        assert_eq!(s, 409, "une demande annulée ne s'accepte plus");
    }
    assert_eq!(
        b.scalar("SELECT count(*) FROM pairing_requests WHERE state = 'pending'")
            .await,
        0,
        "aucune carte en attente chez l'opérateur"
    );

    // La place est rendue tout de suite : une quatrième demande passe.
    let session = Session::start(&b.tls.url(), "Station acceptée")
        .await
        .unwrap();
    // Demande acceptée : l'annulation est refusée (la liaison a peut-être été remise) et rien
    // ne change sur le hub.
    let id = b.pending("Station acceptée").await["id"]
        .as_str()
        .unwrap()
        .to_string();
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54", "code": session.code})),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    let e = session
        .cancel()
        .await
        .expect_err("annulation d'une demande acceptée refusée");
    assert!(e.to_string().contains("409"), "{e:#}");
    let (state, binding) = session.poll().await.unwrap();
    assert_eq!(state, "accepted");
    assert!(binding.is_some(), "la liaison reste remise");
    session.confirm().await.unwrap();
    assert!(session.cancel().await.is_err(), "ni après confirmation");

    // Une demande refusée par l'opérateur puis annulée : sans erreur, reste refusée.
    let session = Session::start(&b.tls.url(), "Station refusée")
        .await
        .unwrap();
    let id = b.pending("Station refusée").await["id"]
        .as_str()
        .unwrap()
        .to_string();
    let (s, _) = b
        .operator(post.clone(), &format!("/pairing/{id}/refuse"), None)
        .await;
    assert_eq!(s, 200);
    assert_eq!(session.cancel().await.unwrap(), "refused");
    assert_eq!(b.pending("Station refusée").await["decided_by"], "essai");

    // Annulation non signée par la clé de la demande : refusée, la demande reste en attente.
    let brute = Brute::new(&b);
    let (s, v) = brute.open("Station brute").await;
    assert_eq!(s, 201, "{v}");
    let id = v["id"].as_str().unwrap().to_string();
    let path = format!("/api/v1/pairing/{id}");
    let (s, _) = brute
        .signed(
            &brute.key,
            "POST",
            &format!("{path}/reveal"),
            Some(brute.reveal_body()),
            0,
        )
        .await;
    assert_eq!(s, 200);
    let autre = {
        let rng = ring::rand::SystemRandom::new();
        let doc = ring::signature::Ed25519KeyPair::generate_pkcs8(&rng).unwrap();
        ring::signature::Ed25519KeyPair::from_pkcs8(doc.as_ref()).unwrap()
    };
    let (s, _) = brute
        .signed(
            &autre,
            "POST",
            &format!("{path}/withdraw"),
            Some(json!({})),
            0,
        )
        .await;
    assert_eq!(s, 401, "mauvaise clé");
    let (s, _) = brute
        .signed(
            &brute.key,
            "POST",
            &format!("{path}/withdraw"),
            Some(json!({})),
            600,
        )
        .await;
    assert_eq!(s, 401, "requête rejouée trop tard");
    assert_eq!(b.pending("Station brute").await["state"], "pending");
    b.stop().await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn rejeux_et_preuves_fausses_refuses_par_le_hub() {
    let b = Banc::start().await;
    use ring::signature::Ed25519KeyPair;
    let other = {
        let rng = ring::rand::SystemRandom::new();
        let doc = Ed25519KeyPair::generate_pkcs8(&rng).unwrap();
        Ed25519KeyPair::from_pkcs8(doc.as_ref()).unwrap()
    };

    // Révélation trop tardive (plus de 2 min après l'ouverture).
    let st = Brute::new(&b);
    let (s, opened) = st.open("Brute tardive").await;
    assert_eq!(s, 201, "{opened}");
    let id = opened["id"].as_str().unwrap().to_string();
    let reveal = format!("/api/v1/pairing/{id}/reveal");
    sqlx::query(
        "UPDATE pairing_requests SET reveal_before = now() - interval '1 second' WHERE id = $1",
    )
    .bind(&id)
    .execute(&b.pool)
    .await
    .unwrap();
    let (s, v) = st
        .signed(&st.key, "POST", &reveal, Some(st.reveal_body()), 0)
        .await;
    assert_eq!((s, v["error"].as_str()), (409, Some("too_late")), "{v}");

    // Preuves fausses : sans signature, mauvaise clé, horodatage périmé, aléa hors engagement.
    let st = Brute::new(&b);
    let (_, opened) = st.open("Brute").await;
    let id = opened["id"].as_str().unwrap().to_string();
    let (reveal, poll) = (
        format!("/api/v1/pairing/{id}/reveal"),
        format!("/api/v1/pairing/{id}"),
    );
    let r = st
        .client
        .get(format!("{}{poll}", st.base))
        .send()
        .await
        .unwrap();
    assert_eq!(r.status().as_u16(), 401, "suivi sans signature");
    let (s, v) = st
        .signed(&other, "POST", &reveal, Some(st.reveal_body()), 0)
        .await;
    assert_eq!(
        (s, v["error"].as_str()),
        (401, Some("bad_signature")),
        "autre clé : {v}"
    );
    let (s, v) = st
        .signed(&st.key, "POST", &reveal, Some(st.reveal_body()), 300)
        .await;
    assert_eq!(
        (s, v["error"].as_str()),
        (401, Some("bad_signature")),
        "requête vieille de 5 min : {v}"
    );
    let (s, v) = st
        .signed(
            &st.key,
            "POST",
            &reveal,
            Some(json!({"station_nonce": B64.encode([9u8; 16])})),
            0,
        )
        .await;
    assert_eq!(
        (s, v["error"].as_str()),
        (400, Some("commit_mismatch")),
        "{v}"
    );
    // Rien de tout cela n'a prévenu l'opérateur : la demande n'est pas encore révélée.
    let (_, v) = b.operator(reqwest::Method::GET, "/pairing", None).await;
    assert!(
        v["requests"]
            .as_array()
            .unwrap()
            .iter()
            .all(|r| r["name"] != "Brute"),
        "{v}"
    );

    // Révélation juste, puis rejouée : la seconde est refusée, le code ne change pas.
    let (s, v) = st
        .signed(&st.key, "POST", &reveal, Some(st.reveal_body()), 0)
        .await;
    assert_eq!(s, 200, "{v}");
    let code = v["code"].as_str().unwrap().to_string();
    assert_eq!(
        code,
        code_independant(
            &b.material.ca_pem,
            &st.public,
            &B64.encode(st.nonce),
            opened["hub_nonce"].as_str().unwrap()
        )
    );
    let (s, v) = st
        .signed(&st.key, "POST", &reveal, Some(st.reveal_body()), 0)
        .await;
    assert_eq!((s, v["error"].as_str()), (409, Some("bad_state")), "{v}");
    let code_hub: String =
        sqlx::query_scalar("SELECT code FROM pairing_requests WHERE name = 'Brute'")
            .fetch_one(&b.pool)
            .await
            .unwrap();
    assert_eq!(code_hub, code);

    // Confirmation avant acceptation : refusée. Suivi signé par une autre clé après acceptation :
    // le jeton ne sort pas.
    let confirm = format!("/api/v1/pairing/{id}/confirm");
    let (s, _) = st
        .signed(&st.key, "POST", &confirm, Some(json!({})), 0)
        .await;
    assert_eq!(s, 409);
    let code_lu = b.code_of(&id).await;
    let (s, _) = b
        .operator(
            reqwest::Method::POST,
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoint": "ESSAI54", "code": code_lu})),
        )
        .await;
    assert_eq!(s, 200);
    let (s, v) = st.signed(&other, "GET", &poll, None, 0).await;
    assert_eq!(s, 401);
    assert!(v.get("hub").is_none());
    let (s, v) = st.signed(&st.key, "GET", &poll, None, 0).await;
    assert_eq!(s, 200);
    assert!(
        v["hub"]["token"]
            .as_str()
            .is_some_and(|t| t.starts_with("st1.")),
        "{v}"
    );
    b.stop().await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn base_tout_juste_reliee_sans_flux_analyse_la_station_se_dit_reliee() {
    // Le vrai hub répond `409 no_observation` à `status` tant que le contrôle qualité n'a pas vu
    // le flux de la base : la Station doit dire « reliée », pas « hub injoignable ».
    let b = Banc::start().await;
    let (s, v) = b
        .operator(
            reqwest::Method::POST,
            "/bases/ESSAI54/station-tokens",
            Some(json!({"scopes": ["status:read"], "expires_days": 1})),
        )
        .await;
    assert!(matches!(s, 200 | 201), "{s} {v}");
    let dir = station_dir(&b.material.ca_pem);
    std::fs::write(
        dir.path().join("secrets/jeton"),
        v["token"].as_str().unwrap(),
    )
    .unwrap();
    let config = dir.path().join("station.toml");
    std::fs::write(
        &config,
        format!(
            "[station]\nname = \"Station sans flux\"\n[[pipeline]]\nid = \"essai-sans-flux\"\n\
             enabled = false\n[[pipeline.input]]\nkind = \"tcp\"\naddress = \"127.0.0.1:1\"\n\
             [[hub]]\nurl = \"{}\"\npipeline = \"essai-sans-flux\"\n\
             ca_file = \"secrets/hub-ca.pem\"\ntoken_file = \"secrets/jeton\"\n\
             reports = false\nmetadata = false\nupdate = false\n",
            b.tls.url()
        ),
    )
    .unwrap();
    let cfg = station_core::config::Config::load(&config).unwrap();
    let fingerprint = station_core::pairing::config_fingerprint(&cfg).unwrap();
    let hub_cfg = cfg.hub[0].clone();
    let shared = station_core::start(
        station_core::Edition::Station,
        cfg,
        dir.path().to_path_buf(),
    )
    .unwrap();
    let liaison = shared.hub[0].handle.clone();
    tokio::spawn(station_core::hub::run(
        hub_cfg,
        dir.path().to_path_buf(),
        shared.clone(),
        liaison.clone(),
        station_core::Edition::Station,
        None,
        None,
        false,
        config,
        fingerprint,
    ));
    wait_for(
        "lecture de status refusée faute d'analyse",
        Duration::from_secs(20),
        || link(&liaison).1.as_deref() == Some("no_observation"),
    )
    .await;
    let (state, _, message) = link(&liaison);
    assert_eq!(
        state, "ok",
        "liaison établie, flux pas encore analysé : {message:?}"
    );
    assert!(liaison.lock().unwrap().resources.contains_key("meta"));
    let reason = shared.snapshot()["health_reason"].to_string();
    assert!(
        !reason.contains("hub"),
        "pas d'avertissement sur la liaison : {reason}"
    );
    b.stop().await;
}

/// Appairage d'une nouvelle base sans humain (demande du 11/11/2026) : validation automatique
/// désactivée par défaut ; active, elle accepte une nouvelle base qui tient tous les critères,
/// laisse les autres à l'administrateur avec le critère manqué, journalise, alerte, et s'annule.
/// La Station lit l'état en clair (`message`, `decided_by`, `reason`).
#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn appairage_valide_automatiquement_selon_les_criteres() {
    let b = Banc::start().await;
    let (get, post, put) = (
        reqwest::Method::GET,
        reqwest::Method::POST,
        reqwest::Method::PUT,
    );
    let ici = json!({"lat": 44.6123, "lon": 4.4712});

    // 0. Par défaut : désactivée, la demande attend l'administrateur.
    let (s, v) = b.operator(get.clone(), "/pairing/auto", None).await;
    assert_eq!((s, &v["policy"]["enabled"]), (200, &json!(false)), "{v}");
    let st = Brute::new(&b);
    let (id, v) = st
        .open_reveal(
            json!({"name": "Sans robot", "mountpoints": ["NOUVELLE0"], "lat": 44.61, "lon": 4.47}),
        )
        .await;
    assert_eq!(v["state"], "pending", "{v}");
    let v = st.poll(&id).await;
    assert_eq!(
        v["message"],
        "en attente de validation par l'administrateur"
    );
    assert!(v["decided_by"].is_null());
    let (s, _) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/refuse"),
            Some(json!({"reason": "essai : pas de robot"})),
        )
        .await;
    assert_eq!(s, 200);
    let v = st.poll(&id).await;
    assert_eq!(
        (v["state"].as_str(), v["message"].as_str()),
        (Some("refused"), Some("refusée : essai : pas de robot"))
    );
    assert_eq!(v["reason"], "essai : pas de robot");

    // 1. Réglage par l'administrateur (bornes vérifiées), journalisé.
    let (s, v) = b
        .operator(
            put.clone(),
            "/pairing/auto",
            Some(json!({"enabled": true, "max_per_day": 0})),
        )
        .await;
    assert_eq!(s, 400, "{v}");
    let policy = json!({"enabled": true, "max_per_day": 5, "max_per_ip_per_day": 5,
        "zone": {"lat": 44.7, "lon": 4.6, "radius_km": 50.0}, "exclusions": ["exclue", " "]});
    let (s, v) = b.operator(put.clone(), "/pairing/auto", Some(policy)).await;
    assert_eq!(s, 200, "{v}");
    assert_eq!(v["policy"]["exclusions"], json!(["exclue"]));
    assert_eq!(
        b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'pairing_auto_settings'")
            .await,
        1
    );

    // 2. Nouvelle base dans la zone : acceptée sans humain, base créée en validation, liaison remise.
    let st = Brute::new(&b);
    let mut extra = json!({"name": "Station de Lussas", "mountpoints": ["LUSSAS"], "receivers": ["UM980", "Mosaic-X5"]});
    extra["lat"] = ici["lat"].clone();
    extra["lon"] = ici["lon"].clone();
    let (auto_id, v) = st.open_reveal(extra).await;
    assert_eq!(
        (v["state"].as_str(), v["decided_by"].as_str()),
        (Some("accepted"), Some("auto")),
        "{v}"
    );
    let v = st.poll(&auto_id).await;
    assert_eq!(v["message"], "validée automatiquement");
    assert_eq!(v["hub"]["mountpoint"], "LUSSAS", "liaison remise : {v}");
    let (state, lat): (String, Option<f64>) =
        sqlx::query_as("SELECT state, lat FROM bases WHERE mountpoint = 'LUSSAS'")
            .fetch_one(&b.pool)
            .await
            .unwrap();
    assert_eq!(
        (state.as_str(), lat),
        ("validation", Some(44.61)),
        "position arrondie au centième"
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'pairing_auto_accepted' AND target = 'LUSSAS'").await,
        1,
        "journal"
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM alerts WHERE key LIKE 'pairing-auto:%' AND resolved_at IS NULL AND level = 'warning'").await,
        1,
        "l'administrateur est prévenu"
    );
    let vue = b.pending("Station de Lussas").await;
    assert_eq!(
        (vue["decided_how"].as_str(), vue["receivers"][0].as_str()),
        (Some("auto"), Some("UM980"))
    );

    // 3. Annulation par l'administrateur : jeton révoqué, base archivée, la Station lit le motif.
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{auto_id}/cancel"),
            Some(json!({"reason": "station inconnue du réseau"})),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    let v = st.poll(&auto_id).await;
    assert_eq!(
        (v["state"].as_str(), v["message"].as_str()),
        (
            Some("refused"),
            Some("refusée : station inconnue du réseau")
        )
    );
    assert!(v.get("hub").is_none());
    assert_eq!(
        b.scalar("SELECT count(*) FROM station_tokens WHERE revoked_at IS NULL")
            .await,
        0
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM bases WHERE mountpoint = 'LUSSAS' AND state = 'archived'")
            .await,
        1
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'pairing_auto_cancelled'")
            .await,
        1
    );
    let (s, _) = b
        .operator(post.clone(), &format!("/pairing/{auto_id}/cancel"), None)
        .await;
    assert_eq!(s, 409, "déjà annulée");

    // 4. Hors critères : la demande attend l'administrateur, avec le critère manqué.
    for (name, mut extra, why) in [
        (
            "Hors zone",
            json!({"mountpoints": ["PARIS1"], "lat": 48.85, "lon": 2.35}),
            "hors de la zone",
        ),
        (
            "Sans position",
            json!({"mountpoints": ["NOPOS"]}),
            "position approchée absente",
        ),
        (
            "Base existante",
            json!({"mountpoints": ["ESSAI54"]}),
            "déjà pris",
        ),
        (
            "Station exclue",
            json!({"mountpoints": ["NOUVELLE2"]}),
            "exclue par la règle",
        ),
        ("Sans nom de base", json!({}), "nom de base"),
    ] {
        extra["name"] = json!(name);
        if extra.get("lat").is_none() && name != "Sans position" {
            extra["lat"] = ici["lat"].clone();
            extra["lon"] = ici["lon"].clone();
        }
        let st = Brute::new(&b);
        let (id, v) = st.open_reveal(extra).await;
        assert_eq!(v["state"], "pending", "{name} : {v}");
        let vue = b.pending(name).await;
        let reasons = vue["auto_checks"]["reasons"].to_string();
        assert!(reasons.contains(why), "{name} : {reasons}");
        let (s, _) = b
            .operator(post.clone(), &format!("/pairing/{id}/refuse"), None)
            .await;
        assert_eq!(s, 200);
        assert_eq!(st.poll(&id).await["message"], "refusée : sans motif donné");
    }

    // 5. Plafond du jour : la validation annulée compte toujours.
    let (s, _) = b
        .operator(
            put.clone(),
            "/pairing/auto",
            Some(json!({"enabled": true, "max_per_day": 1, "max_per_ip_per_day": 5})),
        )
        .await;
    assert_eq!(s, 200);
    let st = Brute::new(&b);
    let mut extra = json!({"name": "Au-delà du plafond", "mountpoints": ["NOUVELLE3"]});
    extra["lat"] = ici["lat"].clone();
    extra["lon"] = ici["lon"].clone();
    let (_, v) = st.open_reveal(extra).await;
    assert_eq!(v["state"], "pending", "{v}");
    assert!(
        b.pending("Au-delà du plafond").await["auto_checks"]["reasons"]
            .to_string()
            .contains("plafond du jour")
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM station_tokens").await,
        1,
        "un seul jeton émis en tout"
    );
    b.stop().await;
}

// ---------------------------------------------------------------------------------------------
// 11/11 : le hub s'annonce, la Station le trouve sans connaître le port ; plusieurs récepteurs
// d'une seule démarche, identifiants de source générés par le hub (rien à saisir).

/// Port libre de la boucle locale (rendu aussitôt : le hub d'essai le reprend).
fn port_libre() -> u16 {
    std::net::TcpListener::bind("127.0.0.1:0")
        .unwrap()
        .local_addr()
        .unwrap()
        .port()
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
async fn la_station_trouve_le_hub_sans_connaitre_le_port() {
    init();
    let dir = tempfile::tempdir().unwrap();
    let (tls_dir, updates) = (dir.path().join("tls"), dir.path().join("updates"));
    std::fs::create_dir_all(&updates).unwrap();
    let material = tls::ensure(&tls_dir, &ips(&["127.0.0.1"])).unwrap();
    let port = port_libre();
    let mut cfg = config(&tls_dir, &updates, "open");
    cfg.tls_bind = Some(format!("0.0.0.0:{port}"));
    cfg.decipede_url = Some(format!("https://127.0.0.1:{port}"));
    let st = state(cfg.clone(), sans_base());
    let tls = Https::start(
        rtkc_hub::api::router(st.clone()).layer(Extension(Transport::Tls)),
        &material,
        port,
    )
    .await;
    let plain = serve_hub(st, Transport::Plain).await;

    // L'annonce publique : nom affiché et adresse d'appairage, sur les deux écouteurs.
    let avec_ac = reqwest::Client::builder()
        .no_proxy()
        .add_root_certificate(reqwest::Certificate::from_pem(material.ca_pem.as_bytes()).unwrap())
        .build()
        .unwrap();
    for origin in [format!("http://{plain}"), tls.url()] {
        let v: Value = avec_ac
            .get(format!("{origin}/.well-known/rtkc-hub"))
            .send()
            .await
            .unwrap()
            .json()
            .await
            .unwrap();
        assert_eq!(v["service"], "rtkc-hub", "{v}");
        assert_eq!(v["pairing_url"], format!("https://127.0.0.1:{port}"), "{v}");
        assert!(
            v["name"]
                .as_str()
                .unwrap()
                .starts_with("Hub de RTK Community"),
            "{v}"
        );
    }
    // Ce qu'un utilisateur tape ou colle : l'adresse IP du back-office, avec http://, l'adresse
    // copiée du navigateur, l'adresse HTTPS exacte. Toujours la même adresse d'appairage, vérifiée.
    for typed in [
        format!("{plain}"),
        format!("http://{plain}"),
        format!("http://{plain}/#/bases/appairages"),
        format!("https://127.0.0.1:{port}"),
        format!("https://127.0.0.1:{port}/"),
    ] {
        let f = station_core::pairing::resolve(&typed)
            .await
            .unwrap_or_else(|e| panic!("{typed} : {e}"));
        assert_eq!(f.url, format!("https://127.0.0.1:{port}"), "{typed}");
        assert!(f.name.starts_with("Hub de RTK Community"), "{typed}");
    }
    // Rien n'écoute : refus en clair, sans technique.
    let e = station_core::pairing::resolve(&format!("127.0.0.1:{}", port_libre()))
        .await
        .unwrap_err();
    assert!(e.starts_with("aucun Hub de RTK Community ne répond"), "{e}");
    // Découverte sur le réseau local (ici : la boucle locale, sur le port du back-office).
    let found =
        station_core::pairing::discover_in(&["127.0.0.1".to_string()], &[("http", plain.port())])
            .await;
    assert_eq!(found.len(), 1, "{found:?}");
    assert_eq!(found[0].url, format!("https://127.0.0.1:{port}"));
    assert_eq!(found[0].host, "127.0.0.1");
    tls.handle.shutdown();

    // Annonce sans adresse utilisable (adresse par défaut du hub) : la Station retombe sur l'hôte
    // joint avec le port annoncé.
    let port2 = port_libre();
    cfg.tls_bind = Some(format!("0.0.0.0:{port2}"));
    cfg.decipede_url = None;
    cfg.public_url = Some("https://hub.invalid".into());
    let st = state(cfg, sans_base());
    let tls = Https::start(
        rtkc_hub::api::router(st.clone()).layer(Extension(Transport::Tls)),
        &material,
        port2,
    )
    .await;
    let plain = serve_hub(st, Transport::Plain).await;
    let f = station_core::pairing::resolve(&plain.to_string())
        .await
        .unwrap();
    assert_eq!(f.url, format!("https://127.0.0.1:{port2}"));
    tls.handle.shutdown();
}

/// Station de trois récepteurs, chacun déjà diffusé sur Centipède sous son nom.
fn station_trois_recepteurs() -> (tempfile::TempDir, std::path::PathBuf) {
    let d = tempfile::tempdir().unwrap();
    std::fs::create_dir_all(d.path().join("secrets")).unwrap();
    let mut text = String::from("[station]\nname = \"Station du poste d’essai\"\n");
    for (id, port, mp) in [
        ("septentrio-mosaic-x5", 5015, "STN"),
        ("stn3-um980", 5016, "STN2"),
        ("x20p", 5017, "STN4"),
    ] {
        std::fs::write(d.path().join(format!("secrets/c-{mp}")), "pw\n").unwrap();
        text += &format!(
            "[[pipeline]]\nid = \"{id}\"\nenabled = false\n[[pipeline.input]]\nkind = \"tcp\"\naddress = \"127.0.0.1:{port}\"\n\
             [pipeline.station]\nreceiver = \"{id}\"\nllh = [44.61, 4.47, 300.0]\n\
             [[pipeline.output]]\nkind = \"ntrip\"\nhost = \"caster.centipede.fr\"\nmountpoint = \"{mp}\"\npassword_file = \"secrets/c-{mp}\"\n"
        );
    }
    let path = d.path().join("station.toml");
    std::fs::write(&path, text).unwrap();
    (d, path)
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn trois_recepteurs_une_demarche_trois_bases_sans_saisie() {
    use station_core::pairing::{
        config_fingerprint, paired_change, proposed_mountpoint, request_extra,
    };
    let b = Banc::start().await;
    let post = reqwest::Method::POST;
    let (_d, path) = station_trois_recepteurs();
    let cfg = station_core::config::Config::load(&path).unwrap();
    let ids: Vec<String> = cfg.pipelines.iter().map(|p| p.id.clone()).collect();
    let mounts: Vec<String> = cfg.pipelines.iter().map(proposed_mountpoint).collect();
    assert_eq!(
        mounts,
        ["STN", "STN2", "STN4"],
        "noms repris des casters de la Station"
    );

    // 1. Une seule demande pour les trois récepteurs, un seul code (corps réel de la Station :
    //    position, modèles des récepteurs, noms proposés, récepteurs).
    let extra = request_extra(&cfg, &ids);
    assert_eq!(extra["mountpoints"], json!(mounts));
    let session = Session::start_with(&b.tls.url(), "Station du poste d’essai", &extra)
        .await
        .unwrap();
    let vue = b.pending("Station du poste d’essai").await;
    assert!(vue.get("code").is_none());
    assert_eq!(vue["proposed"], json!(["STN", "STN2", "STN4"]));
    assert_eq!(vue["pipelines"], json!(ids));
    assert_eq!(
        vue["receivers"],
        json!(ids),
        "modèles des récepteurs lus par le hub"
    );
    let id = vue["id"].as_str().unwrap().to_string();

    // 2. L'administrateur accepte tel quel (noms pré-remplis), sans mot de passe à saisir.
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/accept"),
            Some(json!({"mountpoints": mounts, "code": session.code, "create": true})),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    assert_eq!(v["mountpoints"], json!(["STN", "STN2", "STN4"]));
    assert_eq!(
        b.scalar("SELECT count(*) FROM bases WHERE mountpoint IN ('STN','STN2','STN4') AND state = 'validation' AND source_password IS NOT NULL").await,
        3
    );
    assert_eq!(b.scalar("SELECT count(*) FROM station_tokens").await, 3);

    // 3. La Station reçoit les trois bases, leurs jetons et leurs identifiants de source.
    let (state, binding) = session.poll().await.unwrap();
    assert_eq!(state, "accepted");
    let binding = binding.expect("liaison remise");
    assert_eq!(binding.bases.len(), 3);
    for (l, (want_id, want_mp)) in binding.bases.iter().zip(ids.iter().zip(&mounts)) {
        assert_eq!(l.pipeline.as_deref(), Some(want_id.as_str()));
        assert_eq!(&l.mountpoint, want_mp);
        let pw: String =
            sqlx::query_scalar("SELECT source_password FROM bases WHERE mountpoint = $1")
                .bind(want_mp)
                .fetch_one(&b.pool)
                .await
                .unwrap();
        assert_eq!(l.source.as_ref().map(|s| s.1.as_str()), Some(pw.as_str()));
        assert_eq!(
            l.source.as_ref().map(|s| s.0.as_str()),
            Some(want_mp.as_str())
        );
    }
    assert_eq!(binding.caster_port, 2101);
    let jeton_b = binding.bases[1].token.clone();

    // 4. La Station s'enregistre seule : trois liaisons, trois sorties vers le caster du hub.
    let change = paired_change(
        &cfg,
        station_core::Edition::Station,
        &ids,
        false,
        &config_fingerprint(&cfg).unwrap(),
        binding,
    )
    .expect("changement");
    station_core::settings::rewrite(&path, station_core::Edition::Station, &change).unwrap();
    let new = station_core::config::Config::load(&path).unwrap();
    assert_eq!(new.hub.len(), 3);
    // Clé de publication épinglée par l'appairage ; mises à jour à distance refusées tant que le
    // propriétaire ne les autorise pas.
    assert!(new
        .hub
        .iter()
        .all(|h| h.update_signing_key.is_some() && !h.update));
    for (p, mp) in new.pipelines.iter().zip(&mounts) {
        assert!(new
            .hub
            .iter()
            .any(|h| h.pipeline.as_deref() == Some(p.id.as_str()) && h.url == b.tls.url()));
        let out = p
            .outputs
            .iter()
            .find_map(|o| match o {
                station_core::config::Output::Ntrip {
                    host,
                    port,
                    mountpoint,
                    user,
                    secret,
                    ..
                } if host == "127.0.0.1" && *port == 2101 && mountpoint == mp => {
                    Some((user.clone(), secret.clone()))
                }
                _ => None,
            })
            .unwrap_or_else(|| panic!("{} : sortie hub absente", p.id));
        assert_eq!(out.0.as_deref(), Some(mp.as_str()));
        let pw: String =
            sqlx::query_scalar("SELECT source_password FROM bases WHERE mountpoint = $1")
                .bind(mp)
                .fetch_one(&b.pool)
                .await
                .unwrap();
        let file = path
            .parent()
            .unwrap()
            .join(out.1.password_file.clone().unwrap());
        assert_eq!(std::fs::read_to_string(file).unwrap().trim(), pw);
        // La sortie Centipède d'origine reste en place.
        assert!(p.outputs.iter().any(|o| matches!(o, station_core::config::Output::Ntrip { host, .. } if host == "caster.centipede.fr")));
    }
    session.confirm().await.unwrap();
    assert_eq!(
        b.scalar("SELECT count(*) FROM pairing_requests, jsonb_array_elements(links) l WHERE l ? 'token'").await,
        0,
        "jetons en clair effacés après confirmation"
    );
    assert!(session.poll().await.unwrap().1.is_none());

    // 5. Mode base SSR déclaré par la Station (récepteur B) : la base est donnée à Ginan d'office,
    //    sans case à cocher ; le hub dit à la Station ce que Ginan fait de cette base.
    let c = reqwest::Client::builder()
        .no_proxy()
        .add_root_certificate(reqwest::Certificate::from_pem(b.material.ca_pem.as_bytes()).unwrap())
        .build()
        .unwrap();
    let get = |path: &'static str| {
        let (c, url, tok) = (c.clone(), b.tls.url(), jeton_b.clone());
        async move {
            let r = c
                .get(format!("{url}/api/v1{path}"))
                .bearer_auth(tok)
                .send()
                .await
                .unwrap();
            (
                r.status().as_u16(),
                r.json::<Value>().await.unwrap_or_default(),
            )
        }
    };
    let (s, meta) = get("/meta").await;
    assert_eq!(s, 200, "{meta}");
    assert_eq!(meta["station_features"], json!(["ssr_mode"]));
    let (s, g) = get("/station/generations").await;
    assert_eq!(s, 200, "{g}");
    assert_eq!(g["base_state"], "validation");
    assert_eq!(g["ginan"]["base_enabled"], false);
    assert_eq!(
        g["ginan"]["running"], false,
        "Ginan pas en marche sur ce hub"
    );
    let gen = g["source_generation"].as_i64().unwrap();
    let r = c
        .put(format!("{}/api/v1/station/metadata", b.tls.url()))
        .bearer_auth(&jeton_b)
        .header("Idempotency-Key", uuid::Uuid::new_v4().to_string())
        .header("If-Match", gen.to_string())
        .json(
            &json!({"api_version": "1.0", "mountpoint": "STN2", "generation": gen,
            "antenna": {"igs_type": "TRM59800.00", "radome": "SCIS"}, "ssr_mode": true}),
        )
        .send()
        .await
        .unwrap();
    let st = r.status().as_u16();
    assert_eq!(st, 200, "{}", r.text().await.unwrap_or_default());
    assert_eq!(
        b.scalar("SELECT count(*) FROM bases WHERE mountpoint = 'STN2' AND ginan_enabled")
            .await,
        1
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'ginan_auto_enabled' AND target = 'STN2'").await,
        1
    );
    let (_, g) = get("/station/generations").await;
    assert_eq!(g["ginan"]["base_enabled"], true);
    b.stop().await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "demande un PostgreSQL jetable : PAIRING_TEST_DATABASE_URL"]
async fn plusieurs_recepteurs_validation_automatique_ou_refus() {
    let b = Banc::start().await;
    let (post, put) = (reqwest::Method::POST, reqwest::Method::PUT);
    // Refus : rien n'est émis, aucune base créée.
    let s1 = Session::start_with(
        &b.tls.url(),
        "Refusee",
        &json!({"pipelines": ["a", "b"], "mountpoints": ["REF1", "REF2"]}),
    )
    .await
    .unwrap();
    let id = b.pending("Refusee").await["id"]
        .as_str()
        .unwrap()
        .to_string();
    let (s, _) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id}/refuse"),
            Some(json!({"reason": "essai"})),
        )
        .await;
    assert_eq!(s, 200);
    let (state, binding, meta) = s1.poll_meta().await.unwrap();
    assert_eq!((state.as_str(), binding.is_none()), ("refused", true));
    assert_eq!(meta["message"], "refusée : essai");
    assert_eq!(
        b.scalar("SELECT count(*) FROM bases WHERE mountpoint LIKE 'REF%'")
            .await,
        0
    );
    assert_eq!(b.scalar("SELECT count(*) FROM station_tokens").await, 0);

    // Station d'avant (récepteurs en objets {id, model}) : demande admise, modèles lus.
    let _old = Session::start_with(
        &b.tls.url(),
        "Ancienne",
        &json!({"receivers": [{"id": "a", "model": "UM980"}, {"id": "b", "model": null}], "mountpoints": ["OLD1"]}),
    )
    .await
    .expect("corps des Stations d'avant admis");
    assert_eq!(
        b.pending("Ancienne").await["receivers"],
        json!(["UM980", "b"])
    );
    // Validation automatique : les deux noms libres → deux bases, deux jetons, sans humain.
    let (s, v) = b
        .operator(
            put.clone(),
            "/pairing/auto",
            Some(json!({"enabled": true, "max_per_day": 5, "max_per_ip_per_day": 5})),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    let s2 = Session::start_with(
        &b.tls.url(),
        "Auto",
        &json!({"pipelines": ["a", "b"], "mountpoints": ["AUTO1", "AUTO2"]}),
    )
    .await
    .unwrap_or_else(|e| panic!("demande d'appairage (validation automatique) : {e:?}"));
    let (state, binding, meta) = s2.poll_meta().await.unwrap();
    assert_eq!(state, "accepted");
    assert_eq!(meta["decided_by"], "auto");
    let binding = binding.unwrap();
    assert_eq!(
        binding
            .bases
            .iter()
            .map(|l| l.mountpoint.as_str())
            .collect::<Vec<_>>(),
        ["AUTO1", "AUTO2"]
    );
    assert!(binding.bases.iter().all(|l| l.source.is_some()));
    s2.confirm().await.unwrap();
    // Un des noms est pris (ESSAI54 existe) : la demande attend l'administrateur.
    let _s3 = Session::start_with(
        &b.tls.url(),
        "Nom pris",
        &json!({"pipelines": ["a", "b"], "mountpoints": ["AUTO3", "ESSAI54"]}),
    )
    .await
    .unwrap();
    let v = b.pending("Nom pris").await;
    assert_eq!(v["state"], "pending", "{v}");
    // Annulation de la validation automatique : les deux jetons révoqués, les deux bases archivées.
    let id2: String = sqlx::query_scalar("SELECT id FROM pairing_requests WHERE name = 'Auto'")
        .fetch_one(&b.pool)
        .await
        .unwrap();
    let (s, v) = b
        .operator(
            post.clone(),
            &format!("/pairing/{id2}/cancel"),
            Some(json!({})),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    assert_eq!(
        b.scalar("SELECT count(*) FROM bases WHERE mountpoint IN ('AUTO1','AUTO2') AND state = 'archived'").await,
        2
    );
    assert_eq!(
        b.scalar("SELECT count(*) FROM station_tokens WHERE revoked_at IS NULL")
            .await,
        0
    );
    b.stop().await;
}
