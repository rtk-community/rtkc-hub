//! Audit « vu de l'extérieur » (novembre 2026) : essais qui montrent les failles relevées dans
//! `docs/securite/audit-exterieur-2026-11.md` (numéros F-n du tableau).
//!
//! Les failles corrigées par la PR « sécurité par défaut » (F-01, F-02, F-04, F-05, F-06) ont
//! leur essai **inversé** : il vérifie désormais le nouveau comportement et échouerait sans la
//! correction. L'autre (F-11) décrit encore l'état actuel ; son essai sera inversé
//! à sa correction. Tout se passe sur la boucle locale, sans PostgreSQL ni machine réelle.

use axum::extract::{ConnectInfo, FromRequestParts};
use rtkc_hub::api::rover_apps::Manager;
use rtkc_hub::api::station::Transport;
use rtkc_hub::auth::{AuthUser, Role, DEV_USER};
use rtkc_hub::state::AppState;
use std::net::SocketAddr;
use std::time::Duration;

fn init() {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        for (k, v) in [
            ("JWT_SECRET", "audit-exterieur-0123456789abcdef0123456789"),
            ("DATABASE_URL", "postgres://x:y@127.0.0.1:1/aucune"),
            ("MAPI_PASSWORD", "x"),
        ] {
            if std::env::var_os(k).is_none() {
                std::env::set_var(k, v);
            }
        }
    });
}

/// État du back-office sans base de données (toute requête SQL échoue en 50 ms).
fn state(auth_off: bool) -> AppState {
    init();
    let mut cfg = rtkc_hub::config::Config::from_env().unwrap();
    cfg.auth_off = auth_off;
    cfg.tls_admin = "open".into();
    // Réseaux Docker d'un conteneur du hub (passerelle 172.17.0.1 ; réseau du frontal), tels que
    // le back-office les lit dans /proc/net/route : ici simulés, l'essai ne tourne pas en conteneur.
    cfg.admin_nets = rtkc_hub::garde::AdminNets::new(
        rtkc_hub::clientip::parse_list(rtkc_hub::garde::DEFAULT_ADMIN_NETWORKS),
        "10.88.0",
        &rtkc_hub::clientip::parse_list("172.17.0.0/16,172.31.254.0/29"),
        &[],
    );
    let (events, _) = tokio::sync::broadcast::channel(4);
    AppState {
        pool: sqlx::postgres::PgPoolOptions::new()
            .acquire_timeout(Duration::from_millis(50))
            .connect_lazy("postgres://x:y@127.0.0.1:1/aucune")
            .unwrap(),
        mapi: rtkc_hub::mapi::Mapi::new("127.0.0.1", 1, "admin", "x").unwrap(),
        vpn: rtkc_hub::vpn::VpnConfig {
            enabled: true,
            dir: std::env::temp_dir(),
            endpoint: None,
            subnet: "10.88.0".into(),
        },
        cfg: std::sync::Arc::new(cfg),
        events,
        vbs_refresh: Default::default(),
    }
}

fn parts(uri: &str, peer: &str, forwarded_for: Option<&str>) -> axum::http::request::Parts {
    let mut b = axum::http::Request::builder().uri(uri);
    if let Some(f) = forwarded_for {
        b = b.header("x-forwarded-for", f);
    }
    let (mut parts, ()) = b.body(()).unwrap().into_parts();
    parts.extensions.insert(Transport::Plain);
    parts
        .extensions
        .insert(ConnectInfo(SocketAddr::new(peer.parse().unwrap(), 40_000)));
    parts
}

/// Lance le vrai routeur du back-office sur la boucle locale ; rend son adresse.
async fn serve(st: AppState) -> SocketAddr {
    let app = rtkc_hub::api::router(st).layer(axum::Extension(Transport::Plain));
    let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = listener.local_addr().unwrap();
    tokio::spawn(async move {
        let _ = axum::serve(
            listener,
            app.into_make_service_with_connect_info::<SocketAddr>(),
        )
        .await;
    });
    addr
}

fn http() -> reqwest::Client {
    reqwest::Client::builder()
        .no_proxy()
        .timeout(Duration::from_secs(20))
        .build()
        .unwrap()
}

/// F-01 — corrigée : avec `HUB_AUTH=off`, l'administration sans mot de passe n'est plus donnée
/// qu'au réseau local déclaré (défaut RFC 1918), **jamais** :
/// - `172.17.0.1` : passerelle Docker (ce que voit le conteneur quand `docker-proxy` relaie un
///   client IPv6 ou l'hôte lui-même) ;
/// - `10.88.0.7` : une station du tunnel WireGuard ;
/// - `172.31.254.2` : le frontal public ;
/// - une adresse du réseau local qui porte un en-tête de relais sans être un mandataire déclaré.
///
/// Sans la correction (toute adresse privée administrateur), cet essai échoue.
#[tokio::test]
async fn f01_sans_connexion_seul_le_reseau_local_declare_est_administrateur() {
    let st = state(true);
    for (peer, relay) in [
        ("172.17.0.1", None),
        ("10.88.0.7", None),
        ("172.31.254.2", Some("203.0.113.9")),
        ("172.17.0.1", Some("203.0.113.9")),
        ("10.88.0.7", Some("192.168.1.50")),
        ("192.168.1.50", Some("203.0.113.9")),
    ] {
        let mut p = parts("/updates/releases", peer, relay);
        assert!(
            AuthUser::from_request_parts(&mut p, &st).await.is_err(),
            "{peer} ({relay:?}) est encore administrateur"
        );
    }
    // Le réseau local déclaré, en accès direct : administrateur (le mode reste utilisable).
    let mut p = parts("/updates/releases", "192.168.1.50", None);
    let u = AuthUser::from_request_parts(&mut p, &st)
        .await
        .expect("réseau local");
    assert_eq!((u.name.as_str(), u.role), (DEV_USER, Role::Admin));
    // Une adresse publique reste refusée.
    let mut p = parts("/updates/releases", "203.0.113.9", None);
    assert!(AuthUser::from_request_parts(&mut p, &st).await.is_err());
}

/// F-04 — corrigée : par le frontal public (adresse privée, en-tête de relais), la gestion des
/// appareils de rover n'est plus ouverte à un inconnu en mode sans connexion (401), et le hub
/// refuse de démarrer avec `HUB_AUTH=off` quand le profil `public` est actif.
#[tokio::test]
async fn f04_frontal_public_et_sans_connexion_refuses() {
    let st = state(true);
    let mut p = parts("/rover/devices", "172.31.254.2", Some("203.0.113.9"));
    match Manager::from_request_parts(&mut p, &st).await {
        Ok(_) => panic!("le frontal est encore administrateur des appareils"),
        Err(r) => assert_eq!(r.status(), 401),
    }
    assert!(rtkc_hub::config::auth_off_refusal(true, true).is_err());
    assert!(rtkc_hub::config::auth_off_refusal(false, true).is_ok());
}

/// F-02 — corrigée : plus de CORS ouvert à tous, `Host` attendu, `Origin` du hub exigée pour
/// écrire. Même en mode sans connexion, une page web étrangère ouverte sur un poste du réseau
/// local ne peut plus ni lire les réponses du hub, ni écrire, ni passer par un nom réassocié.
#[tokio::test]
async fn f02_une_page_web_etrangere_ne_pilote_plus_le_hub() {
    let addr = serve(state(true)).await;
    let c = http();
    let etranger = "https://site-quelconque.example";
    // Réassociation DNS : nom étranger dans Host → refus avant toute route.
    let r = c
        .get(format!("http://{addr}/api/v1/me"))
        .header("host", "site-quelconque.example")
        .send()
        .await
        .unwrap();
    assert_eq!(r.status(), 403);
    let v: serde_json::Value = r.json().await.unwrap();
    assert_eq!(v["code"], "host_refused");
    // Lecture demandée par une page étrangère : pas d'en-tête CORS, le navigateur ne la lui
    // montre pas.
    let r = c
        .get(format!("http://{addr}/api/v1/me"))
        .header("origin", etranger)
        .send()
        .await
        .unwrap();
    assert!(r.headers().get("access-control-allow-origin").is_none());
    // Pré-contrôle avant l'envoi d'un binaire de Station : refusé (aucune autorisation CORS).
    let r = c
        .request(
            reqwest::Method::OPTIONS,
            format!("http://{addr}/api/v1/updates/releases/upload"),
        )
        .header("origin", etranger)
        .header("access-control-request-method", "POST")
        .header("access-control-request-headers", "x-version,content-type")
        .send()
        .await
        .unwrap();
    assert!(r.headers().get("access-control-allow-origin").is_none());
    assert!(r.headers().get("access-control-allow-headers").is_none());
    // Écriture d'une page étrangère (formulaire simple, sans pré-contrôle) : refusée.
    for (origin, fetch) in [
        (Some(etranger), None),
        (Some("null"), None),
        (None, Some("cross-site")),
    ] {
        let mut rq = c.post(format!("http://{addr}/api/v1/caster/reload"));
        if let Some(o) = origin {
            rq = rq.header("origin", o);
        }
        if let Some(f) = fetch {
            rq = rq.header("sec-fetch-site", f);
        }
        let r = rq.send().await.unwrap();
        assert_eq!(r.status(), 403, "{origin:?} {fetch:?}");
        let v: serde_json::Value = r.json().await.unwrap();
        assert_eq!(v["code"], "origin_refused");
    }
    // WebSocket ouvert par une page étrangère : refusé aussi.
    let r = c
        .get(format!("http://{addr}/api/v1/ws"))
        .header("origin", etranger)
        .header("upgrade", "websocket")
        .header("connection", "upgrade")
        .header("sec-websocket-version", "13")
        .header("sec-websocket-key", "dGhlIHNhbXBsZSBub25jZQ==")
        .send()
        .await
        .unwrap();
    assert_eq!(r.status(), 403);
    // La page du hub lui-même écrit toujours (même origine).
    let r = c
        .post(format!("http://{addr}/api/v1/auth/login"))
        .header("origin", format!("http://{addr}"))
        .json(&serde_json::json!({ "username": "x", "password": "y" }))
        .send()
        .await
        .unwrap();
    assert_ne!(r.status(), 403);
    // Avec connexion, l'API publique des rovers garde son CORS (applications tierces).
    let addr = serve(state(false)).await;
    let r = c
        .request(
            reqwest::Method::OPTIONS,
            format!("http://{addr}/api/v1/rover/ws-ticket"),
        )
        .header("origin", etranger)
        .header("access-control-request-method", "POST")
        .header("access-control-request-headers", "authorization")
        .send()
        .await
        .unwrap();
    assert!(r.status().is_success(), "{}", r.status());
    assert_eq!(
        r.headers()
            .get("access-control-allow-origin")
            .and_then(|v| v.to_str().ok()),
        Some("*")
    );
}

/// F-05 — corrigée : la connexion a un quota par adresse (10 par minute), compté avant la base
/// et avant argon2, et un verrouillage progressif par adresse et par compte (essai unitaire de
/// `securite::Lockout`, et essai avec PostgreSQL dans `securite_comptes.rs`).
///
/// Sans base de données, chaque essai échoue en 500 ; ce qui compte est le 429, bien avant 60.
#[tokio::test]
async fn f05_connexion_avec_quota() {
    let addr = serve(state(false)).await;
    let c = http();
    let mut codes = Vec::new();
    for i in 0..15 {
        let r = c
            .post(format!("http://{addr}/api/v1/auth/login"))
            .json(&serde_json::json!({ "username": "admin", "password": format!("essai-{i}") }))
            .send()
            .await
            .unwrap();
        codes.push(r.status().as_u16());
    }
    let first = codes.iter().position(|c| *c == 429);
    assert!(
        first.is_some_and(|i| i <= 11),
        "pas de quota de connexion : {codes:?}"
    );

    // Point de comparaison : /register refuse à la onzième demande de la même adresse.
    let mut dernier = 0;
    for i in 0..11 {
        let r = c
            .post(format!("http://{addr}/api/v1/register"))
            .json(
                &serde_json::json!({ "mountpoint": format!("AUDIT{i}"), "lat": 45.0, "lon": 5.0 }),
            )
            .send()
            .await
            .unwrap();
        dernier = r.status().as_u16();
    }
    assert_eq!(dernier, 429);
}

/// F-06 — étape 1 corrigée : le journal de rover est décodé avec ses bornes (20 Hz, 6 h,
/// 432 000 époques), vérifiées **pendant** le décodage ; un seul calcul à la fois et une durée
/// maximale (`rover_ppk::run_job`). Le décodeur brut (`ppk::decode`, utilisé pour l'archive de la
/// base) garde toutes les époques, ce que montre la seconde moitié de l'essai.
///
/// Un journal forgé de moins de 1 Mio annonce 20 000 époques espacées de 2 ms (500 Hz) : il est
/// refusé. Sans la correction (pas de `decode_bounded`), il passait en entier.
#[test]
fn f06_journal_ppk_forge_refuse() {
    use gnss_engine::obs::{EpochObs, ObsSignal, SatObs};
    use gnss_engine::sat::{Sat, Signal, Sys};
    use gnss_engine::time::Epoch;

    let t0 = Epoch::from_gps_civil(2026, 11, 5, 12, 0, 0.0);
    let mut log = Vec::new();
    let n = 20_000;
    for i in 0..n {
        let e = EpochObs {
            t: t0.add_secs(i as f64 * 0.002),
            station_id: 1,
            sats: vec![SatObs {
                sat: Sat::new(Sys::Gps, 5),
                glo_channel: None,
                signals: vec![ObsSignal {
                    sig: Signal::new(1, 'C'),
                    code: Some(21_000_000.0),
                    phase: Some(21_000_000.0 / 0.19),
                    doppler: None,
                    cnr: Some(44.0),
                    lock_ms: Some(1000),
                    slip: false,
                    half_cycle: false,
                }],
            }],
        };
        for p in gnss_engine::obs::encode_msm7(&e, 1) {
            log.extend_from_slice(&gnss_codec::encode_frame(&p));
        }
    }
    assert!(log.len() < 1024 * 1024, "{} octets", log.len());
    let refus = rtkc_hub::ppk::decode_bounded(&log, Some(t0.to_unix_utc()))
        .err()
        .expect("journal à 500 Hz accepté");
    assert!(refus.contains("cadence"), "{refus}");
    let d = rtkc_hub::ppk::decode(&log, Some(t0.to_unix_utc()));
    let span = d.epochs.last().unwrap().t.diff(d.epochs[0].t);
    println!(
        "{} octets -> {} époques sur {span:.1} s ; à 32 Mio : {} époques",
        log.len(),
        d.epochs.len(),
        d.epochs.len() * (32 * 1024 * 1024 / log.len())
    );
    assert!(d.epochs.len() >= n - 1, "{} époques", d.epochs.len());
    assert!(span < 60.0);
}

/// F-06 (suite) — un journal ordinaire passe les bornes : 1 Hz pendant 10 min, et 20 Hz
/// (la cadence maximale) pendant 30 s ; 7 h à 1 Hz est refusé (plus de 6 h).
#[test]
fn f06_journal_ordinaire_accepte_et_trop_long_refuse() {
    use gnss_engine::obs::{EpochObs, ObsSignal, SatObs};
    use gnss_engine::sat::{Sat, Signal, Sys};
    use gnss_engine::time::Epoch;
    let t0 = Epoch::from_gps_civil(2026, 11, 5, 12, 0, 0.0);
    let log = |n: usize, dt: f64| {
        let mut log = Vec::new();
        for i in 0..n {
            let e = EpochObs {
                t: t0.add_secs(i as f64 * dt),
                station_id: 1,
                sats: vec![SatObs {
                    sat: Sat::new(Sys::Gps, 5),
                    glo_channel: None,
                    signals: vec![ObsSignal {
                        sig: Signal::new(1, 'C'),
                        code: Some(21_000_000.0),
                        phase: Some(21_000_000.0 / 0.19),
                        doppler: None,
                        cnr: Some(44.0),
                        lock_ms: Some(1000),
                        slip: false,
                        half_cycle: false,
                    }],
                }],
            };
            for p in gnss_engine::obs::encode_msm7(&e, 1) {
                log.extend_from_slice(&gnss_codec::encode_frame(&p));
            }
        }
        log
    };
    let near = Some(t0.to_unix_utc());
    let d = rtkc_hub::ppk::decode_bounded(&log(600, 1.0), near).expect("1 Hz");
    assert!(d.epochs.len() >= 599);
    let d = rtkc_hub::ppk::decode_bounded(&log(600, 0.05), near).expect("20 Hz");
    assert!(d.epochs.len() >= 599);
    let e = rtkc_hub::ppk::decode_bounded(&log(7 * 3600 / 30, 30.0), near)
        .err()
        .expect("7 h acceptées");
    assert!(e.contains("6 h"), "{e}");
}

/// F-11 — Le jeton de session d'un compte (12 h, tous les droits du compte) est accepté dans
/// l'adresse (`?token=`) sur **toutes** les routes, pas seulement sur le WebSocket qui en a
/// besoin : il peut alors rester dans l'historique du navigateur, un marque-page, un journal de
/// mandataire. De plus le rôle est lu dans le jeton, sans retour à la base : un compte désactivé,
/// supprimé ou rétrogradé garde ses droits jusqu'à 12 h.
///
/// Après correction (`?token=` réservé à `/ws`, ou ticket à usage unique comme pour les rovers),
/// la première requête doit être refusée (401).
#[tokio::test]
async fn f11_jeton_de_session_accepte_dans_l_adresse() {
    let st = state(false);
    // Compte n° 424242 : il n'existe dans aucune base, son jeton suffit pourtant.
    let jeton =
        rtkc_hub::auth::issue_token(&st.cfg.jwt_secret, 424_242, "fantome", Role::Admin, 12)
            .unwrap();
    let addr = serve(st).await;
    let r = http()
        .get(format!("http://{addr}/api/v1/me?token={jeton}"))
        .send()
        .await
        .unwrap();
    assert_eq!(r.status(), 200);
    let me: serde_json::Value = r.json().await.unwrap();
    assert_eq!(me["role"], "admin");
    // Sans jeton : refus, comme attendu.
    let r = http()
        .get(format!("http://{addr}/api/v1/me"))
        .send()
        .await
        .unwrap();
    assert_eq!(r.status(), 401);
}
