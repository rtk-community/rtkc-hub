//! Comptes du hub avec une vraie base PostgreSQL (jetable) : verrouillage progressif, sessions
//! révoquées au changement ou à la réinitialisation du mot de passe, lien « mot de passe oublié »
//! à usage unique, alertes de sécurité.
//!
//! `#[ignore]` : demande un serveur PostgreSQL jetable, par exemple
//! `SECURITE_TEST_DATABASE_URL=postgres://postgres@127.0.0.1:55432/postgres \
//!  cargo test -p rtkc-hub --test securite_comptes -- --ignored`.
//! Chaque essai crée sa propre base. Tout reste sur la boucle locale.

use rtkc_hub::api::station::Transport;
use rtkc_hub::state::AppState;
use serde_json::{json, Value};
use std::net::SocketAddr;
use std::time::Duration;

fn init() {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        for (k, v) in [
            ("JWT_SECRET", "securite-comptes-0123456789abcdef0123456789"),
            ("DATABASE_URL", "postgres://x:y@127.0.0.1:1/aucune"),
            ("MAPI_PASSWORD", "x"),
            // Le client d'essai annonce son adresse par X-Forwarded-For (boucle locale déclarée) :
            // chaque essai a ses propres adresses, les compteurs ne se mélangent pas.
            ("HUB_TRUSTED_PROXIES", "127.0.0.1"),
        ] {
            std::env::set_var(k, v);
        }
    });
}

struct Banc {
    st: AppState,
    addr: SocketAddr,
}

async fn banc(smtp: bool) -> Banc {
    init();
    let server = std::env::var("SECURITE_TEST_DATABASE_URL")
        .expect("SECURITE_TEST_DATABASE_URL : serveur PostgreSQL jetable requis");
    let db = format!("essai_secu_{}", uuid::Uuid::new_v4().simple());
    let root = sqlx::postgres::PgPoolOptions::new()
        .max_connections(1)
        .connect(&server)
        .await
        .unwrap();
    sqlx::query(sqlx::AssertSqlSafe(format!("CREATE DATABASE {db}")))
        .execute(&root)
        .await
        .unwrap();
    root.close().await;
    let (prefix, _) = server.rsplit_once('/').unwrap();
    let pool = sqlx::postgres::PgPoolOptions::new()
        .max_connections(5)
        .connect(&format!("{prefix}/{db}"))
        .await
        .unwrap();
    rtkc_hub::db::migrate(&pool).await.unwrap();
    let mut cfg = rtkc_hub::config::Config::from_env().unwrap();
    cfg.tls_admin = "open".into();
    if smtp {
        // Serveur injoignable : le courriel échoue, mais le lien est créé avant l'envoi.
        cfg.smtp_url = Some("smtp://127.0.0.1:1".into());
        cfg.smtp_from = Some("hub@exemple.invalid".into());
    }
    let (events, _) = tokio::sync::broadcast::channel(16);
    let st = AppState {
        pool,
        mapi: rtkc_hub::mapi::Mapi::new("127.0.0.1", 1, "admin", "x").unwrap(),
        vpn: rtkc_hub::vpn::VpnConfig {
            enabled: false,
            dir: std::env::temp_dir(),
            endpoint: None,
            subnet: "10.88.0".into(),
        },
        cfg: std::sync::Arc::new(cfg),
        events,
        vbs_refresh: Default::default(),
    };
    let app = rtkc_hub::api::router(st.clone()).layer(axum::Extension(Transport::Plain));
    let l = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = l.local_addr().unwrap();
    tokio::spawn(async move {
        let _ = axum::serve(l, app.into_make_service_with_connect_info::<SocketAddr>()).await;
    });
    Banc { st, addr }
}

impl Banc {
    async fn user(&self, name: &str, pw: &str, role: &str, email: Option<&str>) -> i64 {
        sqlx::query_scalar(
            "INSERT INTO users (username, password_hash, role, email) VALUES ($1, $2, $3, $4) RETURNING id",
        )
        .bind(name)
        .bind(rtkc_hub::auth::hash_password(pw).unwrap())
        .bind(role)
        .bind(email)
        .fetch_one(&self.st.pool)
        .await
        .unwrap()
    }

    async fn post(&self, path: &str, ip: &str, token: Option<&str>, body: Value) -> (u16, Value) {
        let mut rq = http()
            .post(format!("http://{}/api/v1{path}", self.addr))
            .header("x-forwarded-for", ip)
            .json(&body);
        if let Some(t) = token {
            rq = rq.bearer_auth(t);
        }
        let r = rq.send().await.unwrap();
        (r.status().as_u16(), r.json().await.unwrap_or_default())
    }

    async fn me(&self, token: &str) -> u16 {
        http()
            .get(format!("http://{}/api/v1/me", self.addr))
            .bearer_auth(token)
            .send()
            .await
            .unwrap()
            .status()
            .as_u16()
    }

    async fn login(&self, user: &str, pw: &str, ip: &str) -> (u16, Value) {
        self.post(
            "/auth/login",
            ip,
            None,
            json!({ "username": user, "password": pw }),
        )
        .await
    }

    async fn token(&self, user: &str, pw: &str, ip: &str) -> String {
        let (s, v) = self.login(user, pw, ip).await;
        assert_eq!(s, 200, "{v}");
        v["token"].as_str().unwrap().to_string()
    }

    async fn alert(&self, like: &str) -> Option<String> {
        sqlx::query_scalar("SELECT message FROM alerts WHERE key LIKE $1 ORDER BY id DESC LIMIT 1")
            .bind(like)
            .fetch_optional(&self.st.pool)
            .await
            .unwrap()
    }
}

fn http() -> reqwest::Client {
    reqwest::Client::builder()
        .no_proxy()
        .timeout(Duration::from_secs(20))
        .build()
        .unwrap()
}

/// Verrouillage progressif par compte : cinq échecs permis, puis attente (429) même avec le bon
/// mot de passe et depuis une autre adresse ; alerte de rafale. Par adresse : une adresse qui
/// essaie plusieurs comptes est arrêtée aussi.
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn verrouillage_progressif_par_compte_et_par_adresse() {
    let b = banc(false).await;
    b.user("alice", "mot-de-passe-alice", "operator", None)
        .await;
    for i in 0..5 {
        let (s, _) = b.login("alice", "faux", &format!("198.51.100.{i}")).await;
        assert_eq!(s, 401);
    }
    let (s, _) = b.login("alice", "faux", "198.51.100.9").await;
    assert_eq!(
        s, 401,
        "le sixième échec est compté, puis le verrou commence"
    );
    let (s, v) = b
        .login("alice", "mot-de-passe-alice", "198.51.100.10")
        .await;
    assert_eq!(
        (s, v["code"].as_str()),
        (429, Some("quota_exceeded")),
        "{v}"
    );
    assert!(v["retry_after_s"].as_i64().unwrap() >= 1);
    let m = b
        .alert("securite:connexion:compte:alice")
        .await
        .expect("alerte de rafale");
    assert!(m.contains("Que faire"), "{m}");

    // Par adresse : six comptes différents depuis la même adresse.
    for i in 0..6 {
        let (s, _) = b.login(&format!("inconnu{i}"), "x", "203.0.113.77").await;
        assert_eq!(s, 401);
    }
    b.user("bob", "mot-de-passe-de-bob", "viewer", None).await;
    let (s, _) = b.login("bob", "mot-de-passe-de-bob", "203.0.113.77").await;
    assert_eq!(s, 429, "adresse verrouillée");
    let (s, _) = b.login("bob", "mot-de-passe-de-bob", "203.0.113.78").await;
    assert_eq!(s, 200, "une autre adresse n'est pas touchée");
}

/// Changer son mot de passe (ancien + nouveau) déconnecte les autres sessions du compte ; la
/// session qui a fait le changement reçoit un nouveau jeton.
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn changer_son_mot_de_passe_deconnecte_les_autres_sessions() {
    let b = banc(false).await;
    b.user("carole", "ancien-mot-de-passe", "operator", None)
        .await;
    let a = b.token("carole", "ancien-mot-de-passe", "192.0.2.1").await;
    let autre = b.token("carole", "ancien-mot-de-passe", "192.0.2.2").await;
    assert_eq!((b.me(&a).await, b.me(&autre).await), (200, 200));
    let (s, v) = b
        .post(
            "/me/password",
            "192.0.2.1",
            Some(&a),
            json!({ "current": "faux", "new": "nouveau-mot-de-passe" }),
        )
        .await;
    assert_eq!(s, 400, "ancien mot de passe exigé : {v}");
    let (s, v) = b
        .post(
            "/me/password",
            "192.0.2.1",
            Some(&a),
            json!({ "current": "ancien-mot-de-passe", "new": "nouveau-mot-de-passe" }),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    let neuf = v["token"].as_str().unwrap();
    assert_eq!(b.me(&autre).await, 401, "autre appareil déconnecté");
    assert_eq!(b.me(&a).await, 401, "ancien jeton de cet appareil aussi");
    assert_eq!(b.me(neuf).await, 200);
    assert_eq!(
        b.login("carole", "ancien-mot-de-passe", "192.0.2.3")
            .await
            .0,
        401
    );
    assert_eq!(
        b.login("carole", "nouveau-mot-de-passe", "192.0.2.3")
            .await
            .0,
        200
    );
    // Un compte désactivé perd ses sessions aussitôt (rôle et état relus en base).
    sqlx::query("UPDATE users SET disabled = true WHERE username = 'carole'")
        .execute(&b.st.pool)
        .await
        .unwrap();
    assert_eq!(b.me(neuf).await, 401);
}

/// Réinitialisation sur la machine (`hubctl reset-password`) : nouveau mot de passe, toutes les
/// sessions déconnectées, liens de courriel annulés, action journalisée par une alerte.
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn reinitialisation_locale() {
    let b = banc(false).await;
    let id = b.user("admin", "mot-de-passe-oublie", "admin", None).await;
    let t = b.token("admin", "mot-de-passe-oublie", "192.0.2.10").await;
    sqlx::query("INSERT INTO password_resets (user_id, token_hash, expires_at) VALUES ($1, 'x', now() + interval '10 minutes')")
        .bind(id)
        .execute(&b.st.pool)
        .await
        .unwrap();
    assert!(
        rtkc_hub::securite::reset_password_local(&b.st.pool, &b.st.cfg, "admin", "court")
            .await
            .is_err()
    );
    assert!(rtkc_hub::securite::reset_password_local(
        &b.st.pool,
        &b.st.cfg,
        "personne",
        "assez-long-pour-passer"
    )
    .await
    .is_err());
    rtkc_hub::securite::reset_password_local(
        &b.st.pool,
        &b.st.cfg,
        "admin",
        "choisi-sur-la-machine",
    )
    .await
    .unwrap();
    assert_eq!(b.me(&t).await, 401, "session ouverte révoquée");
    assert_eq!(
        b.login("admin", "mot-de-passe-oublie", "192.0.2.11")
            .await
            .0,
        401
    );
    assert_eq!(
        b.login("admin", "choisi-sur-la-machine", "192.0.2.11")
            .await
            .0,
        200
    );
    let open: i64 =
        sqlx::query_scalar("SELECT count(*) FROM password_resets WHERE used_at IS NULL")
            .fetch_one(&b.st.pool)
            .await
            .unwrap();
    assert_eq!(open, 0, "liens encore ouverts annulés");
    assert!(b
        .alert("securite:reinitialisation-locale:%")
        .await
        .is_some());
}

/// Lien « mot de passe oublié » : valable une fois, refusé expiré, refusé rejoué ; il déconnecte
/// les sessions du compte.
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn lien_a_usage_unique_expire_rejoue() {
    let b = banc(true).await;
    let id = b
        .user(
            "denis",
            "mot-de-passe-denis",
            "operator",
            Some("denis@exemple.invalid"),
        )
        .await;
    let t = b.token("denis", "mot-de-passe-denis", "192.0.2.20").await;
    let hash = rtkc_hub::api::password::token_hash;
    for (tok, when) in [
        ("jeton-valable-0123456789", "10 minutes"),
        ("jeton-expire-0123456789", "-1 minutes"),
    ] {
        sqlx::query(sqlx::AssertSqlSafe(format!(
            "INSERT INTO password_resets (user_id, token_hash, expires_at) VALUES ($1, $2, now() + interval '{when}')"
        )))
        .bind(id)
        .bind(hash(tok))
        .execute(&b.st.pool)
        .await
        .unwrap();
    }
    let reset = |tok: &'static str, pw: &'static str| {
        b.post(
            "/auth/reset",
            "192.0.2.21",
            None,
            json!({ "token": tok, "password": pw }),
        )
    };
    let (s, v) = reset("jeton-expire-0123456789", "nouveau-mot-de-passe").await;
    assert_eq!(s, 400, "expiré : {v}");
    let (s, v) = reset("jeton-invente-0000000000", "nouveau-mot-de-passe").await;
    assert_eq!(s, 400, "inconnu : {v}");
    let (s, v) = reset("jeton-valable-0123456789", "nouveau-mot-de-passe").await;
    assert_eq!(s, 200, "{v}");
    let (s, v) = reset("jeton-valable-0123456789", "encore-un-autre-mdp").await;
    assert_eq!(s, 400, "rejoué : {v}");
    assert_eq!(b.me(&t).await, 401, "sessions révoquées");
    assert_eq!(
        b.login("denis", "nouveau-mot-de-passe", "192.0.2.22")
            .await
            .0,
        200
    );
    assert!(b.alert("securite:reinitialisation:%").await.is_some());
}

/// Demande « mot de passe oublié » : même réponse pour un compte connu ou non ; un lien (en
/// empreinte, 30 min) n'est créé que pour le compte connu qui a une adresse ; quota par adresse
/// (429) et par compte (silencieux).
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn oubli_reponse_identique_et_quota() {
    let b = banc(true).await;
    let id = b
        .user(
            "emma",
            "mot-de-passe-emma",
            "viewer",
            Some("emma@exemple.invalid"),
        )
        .await;
    let (s1, known) = b
        .post(
            "/auth/forgot",
            "192.0.2.30",
            None,
            json!({ "login": "emma" }),
        )
        .await;
    let (s2, unknown) = b
        .post(
            "/auth/forgot",
            "192.0.2.31",
            None,
            json!({ "login": "personne@exemple.invalid" }),
        )
        .await;
    assert_eq!((s1, s2), (200, 200));
    assert_eq!(known, unknown, "réponse identique");
    let rows: Vec<(i64, String, bool)> = sqlx::query_as(
        "SELECT user_id, token_hash, expires_at BETWEEN now() + interval '29 minutes' AND now() + interval '31 minutes' FROM password_resets",
    )
    .fetch_all(&b.st.pool)
    .await
    .unwrap();
    assert_eq!(rows.len(), 1);
    assert_eq!(rows[0].0, id);
    assert_eq!(rows[0].1.len(), 64, "empreinte SHA-256, jamais le jeton");
    assert!(rows[0].2, "valable 30 minutes");
    // Quota par adresse : 429 après quelques demandes.
    let mut codes = Vec::new();
    for i in 0..8 {
        codes.push(
            b.post(
                "/auth/forgot",
                "192.0.2.40",
                None,
                json!({ "login": format!("x{i}") }),
            )
            .await
            .0,
        );
    }
    assert!(codes.contains(&429), "{codes:?}");
    // Quota par compte : au-delà de cinq demandes, plus aucun lien, mais même réponse.
    for i in 0..8 {
        let (s, v) = b
            .post(
                "/auth/forgot",
                &format!("198.18.0.{i}"),
                None,
                json!({ "login": "EMMA" }),
            )
            .await;
        assert_eq!((s, &v), (200, &known));
    }
    let n: i64 = sqlx::query_scalar("SELECT count(*) FROM password_resets WHERE user_id = $1")
        .bind(id)
        .fetch_one(&b.st.pool)
        .await
        .unwrap();
    assert!(n <= 5, "{n} liens pour un seul compte");
    // Sans SMTP, la page propose la voie locale seulement.
    let v: Value = http()
        .get(format!("http://{}/api/v1/auth/forgot", b.addr))
        .send()
        .await
        .unwrap()
        .json()
        .await
        .unwrap();
    assert_eq!(v["email"], true);
    let sans = banc(false).await;
    let v: Value = http()
        .get(format!("http://{}/api/v1/auth/forgot", sans.addr))
        .send()
        .await
        .unwrap()
        .json()
        .await
        .unwrap();
    assert_eq!(v["email"], false);
    assert!(v["local"].as_str().unwrap().contains("reset-password"));
}

/// Alertes : administrateur depuis une adresse jamais vue (pas à la toute première connexion),
/// identifiant piège essayé.
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn alertes_adresse_nouvelle_et_identifiant_piege() {
    let b = banc(false).await;
    b.user("chef", "mot-de-passe-du-chef", "admin", None).await;
    b.token("chef", "mot-de-passe-du-chef", "192.168.1.10")
        .await;
    assert!(
        b.alert("securite:admin-nouvelle-adresse:%").await.is_none(),
        "première connexion : pas d'alerte"
    );
    b.token("chef", "mot-de-passe-du-chef", "192.168.1.10")
        .await;
    assert!(b.alert("securite:admin-nouvelle-adresse:%").await.is_none());
    b.token("chef", "mot-de-passe-du-chef", "192.168.1.66")
        .await;
    let m = b
        .alert("securite:admin-nouvelle-adresse:%")
        .await
        .expect("alerte");
    assert!(m.contains("192.168.1.66") && m.contains("Que faire"), "{m}");
    let (s, _) = b.login("root", "123456", "192.168.1.99").await;
    assert_eq!(s, 401);
    let m = b
        .alert("securite:leurre:%")
        .await
        .expect("alerte du leurre");
    assert!(m.contains("root") && m.contains("192.168.1.99"), "{m}");
}

impl Banc {
    /// Connexion depuis un navigateur : rend le cookie de session (`nom=valeur`) et l'en-tête
    /// `Set-Cookie` complet.
    async fn cookie(&self, user: &str, pw: &str, ip: &str) -> (String, String) {
        let r = http()
            .post(format!("http://{}/api/v1/auth/login", self.addr))
            .header("x-forwarded-for", ip)
            .header("user-agent", format!("Essai {ip}"))
            .json(&json!({ "username": user, "password": pw }))
            .send()
            .await
            .unwrap();
        assert_eq!(r.status(), 200);
        let set = r
            .headers()
            .get_all("set-cookie")
            .iter()
            .filter_map(|v| v.to_str().ok())
            .find(|v| v.starts_with("rtkc_hub_session="))
            .expect("cookie de session")
            .to_string();
        (set.split(';').next().unwrap().to_string(), set)
    }

    async fn with_cookie(
        &self,
        method: reqwest::Method,
        path: &str,
        cookie: &str,
        body: Option<Value>,
    ) -> (u16, Value, Option<String>) {
        let mut rq = http()
            .request(method, format!("http://{}/api/v1{path}", self.addr))
            .header("cookie", cookie)
            .header("origin", format!("http://{}", self.addr));
        if let Some(b) = body {
            rq = rq.json(&b);
        }
        let r = rq.send().await.unwrap();
        let set = r
            .headers()
            .get_all("set-cookie")
            .iter()
            .filter_map(|v| v.to_str().ok())
            .find(|v| v.starts_with("rtkc_hub_session="))
            .map(|v| v.split(';').next().unwrap().to_string());
        (r.status().as_u16(), r.json().await.unwrap_or_default(), set)
    }

    async fn me_cookie(&self, cookie: &str) -> u16 {
        self.with_cookie(reqwest::Method::GET, "/me", cookie, None)
            .await
            .0
    }
}

/// Session du navigateur jusqu'à « Se déconnecter » (décision du propriétaire, 12/11/2026) :
/// cookie HttpOnly, SameSite=Strict, un an, renouvelé à l'usage ; toujours valable après des
/// semaines d'activité (au-delà des 12 h du jeton des scripts), plus après un an sans activité.
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn session_du_navigateur_jusqu_a_se_deconnecter() {
    let b = banc(false).await;
    b.user("fanny", "mot-de-passe-fanny", "admin", None).await;
    let (c, set) = b.cookie("fanny", "mot-de-passe-fanny", "192.0.2.50").await;
    assert!(
        set.contains("HttpOnly") && set.contains("SameSite=Strict"),
        "{set}"
    );
    assert!(set.contains("Max-Age=31536000"), "{set}");
    assert_eq!(b.me_cookie(&c).await, 200);
    // Trois semaines sans venir : la session vit toujours et son activité est renouvelée.
    sqlx::query("UPDATE user_sessions SET created_at = now() - interval '21 days', last_seen = now() - interval '21 days'")
        .execute(&b.st.pool)
        .await
        .unwrap();
    assert_eq!(b.me_cookie(&c).await, 200, "pas d'expiration à 12 h");
    let fresh: bool = sqlx::query_scalar(
        "SELECT bool_and(last_seen > now() - interval '1 minute') FROM user_sessions",
    )
    .fetch_one(&b.st.pool)
    .await
    .unwrap();
    assert!(fresh, "renouvellement glissant");
    // Un an et un jour sans activité : plus valable.
    sqlx::query("UPDATE user_sessions SET last_seen = now() - interval '366 days'")
        .execute(&b.st.pool)
        .await
        .unwrap();
    assert_eq!(b.me_cookie(&c).await, 401);
    // « Se déconnecter » : révoquée côté hub, cookie effacé.
    let (c2, _) = b.cookie("fanny", "mot-de-passe-fanny", "192.0.2.51").await;
    let (s, _, set) = b
        .with_cookie(reqwest::Method::POST, "/auth/logout", &c2, None)
        .await;
    assert_eq!(s, 200);
    assert_eq!(
        set.as_deref(),
        Some("rtkc_hub_session="),
        "cookie effacé"
    );
    assert_eq!(
        b.me_cookie(&c2).await,
        401,
        "session révoquée, même si le navigateur la garde"
    );
    // Une page d'un autre site ne peut pas se servir du cookie pour écrire.
    let (c3, _) = b.cookie("fanny", "mot-de-passe-fanny", "192.0.2.52").await;
    let r = http()
        .post(format!("http://{}/api/v1/me/sessions/revoke-all", b.addr))
        .header("cookie", &c3)
        .header("origin", "https://site.example")
        .send()
        .await
        .unwrap();
    assert_eq!(r.status(), 403);
    assert_eq!(b.me_cookie(&c3).await, 200);
}

/// Mon compte : liste des sessions (appareil, adresse, activité), fermeture d'une session,
/// « Déconnecter tous les appareils » (jetons des scripts compris) ; changement et
/// réinitialisation du mot de passe révoquent les sessions du navigateur.
#[tokio::test]
#[ignore = "demande un PostgreSQL jetable : SECURITE_TEST_DATABASE_URL"]
async fn sessions_listees_fermees_et_revoquees() {
    let b = banc(false).await;
    b.user("gael", "mot-de-passe-gael", "admin", None).await;
    let (pc, _) = b.cookie("gael", "mot-de-passe-gael", "192.0.2.60").await;
    let (tel, _) = b.cookie("gael", "mot-de-passe-gael", "192.0.2.61").await;
    let (s, v, _) = b
        .with_cookie(reqwest::Method::GET, "/me/sessions", &pc, None)
        .await;
    assert_eq!(s, 200, "{v}");
    let list = v["sessions"].as_array().unwrap();
    assert_eq!(list.len(), 2);
    let tel_row = list.iter().find(|x| x["ip"] == "192.0.2.61").unwrap();
    assert_eq!(tel_row["current"], false);
    assert_eq!(tel_row["user_agent"], "Essai 192.0.2.61");
    assert!(list
        .iter()
        .any(|x| x["current"] == true && x["ip"] == "192.0.2.60"));
    // Fermer la session du téléphone depuis le PC.
    let id = tel_row["id"].as_str().unwrap();
    let (s, _, _) = b
        .with_cookie(
            reqwest::Method::DELETE,
            &format!("/me/sessions/{id}"),
            &pc,
            None,
        )
        .await;
    assert_eq!(s, 200);
    assert_eq!(b.me_cookie(&tel).await, 401);
    assert_eq!(b.me_cookie(&pc).await, 200);

    // Changement du mot de passe : les autres navigateurs tombent, celui-ci reçoit une nouvelle session.
    let (autre, _) = b.cookie("gael", "mot-de-passe-gael", "192.0.2.62").await;
    let (s, v, nouveau) = b
        .with_cookie(
            reqwest::Method::POST,
            "/me/password",
            &pc,
            Some(json!({ "current": "mot-de-passe-gael", "new": "nouveau-mot-de-passe-gael" })),
        )
        .await;
    assert_eq!(s, 200, "{v}");
    let nouveau = nouveau.expect("nouvelle session pour ce navigateur");
    assert_eq!(b.me_cookie(&autre).await, 401);
    assert_eq!(
        b.me_cookie(&pc).await,
        401,
        "ancienne session de ce navigateur révoquée aussi"
    );
    assert_eq!(b.me_cookie(&nouveau).await, 200);

    // « Déconnecter tous les appareils » : sessions et jetons des scripts.
    let jeton = b
        .token("gael", "nouveau-mot-de-passe-gael", "192.0.2.63")
        .await;
    let (deux, _) = b
        .cookie("gael", "nouveau-mot-de-passe-gael", "192.0.2.64")
        .await;
    let (s, v, efface) = b
        .with_cookie(
            reqwest::Method::POST,
            "/me/sessions/revoke-all",
            &nouveau,
            None,
        )
        .await;
    assert_eq!(s, 200, "{v}");
    assert_eq!(efface.as_deref(), Some("rtkc_hub_session="));
    for c in [&nouveau, &deux] {
        assert_eq!(b.me_cookie(c).await, 401);
    }
    assert_eq!(b.me(&jeton).await, 401, "jeton des scripts révoqué aussi");

    // Réinitialisation sur la machine : sessions du navigateur révoquées.
    let (c, _) = b
        .cookie("gael", "nouveau-mot-de-passe-gael", "192.0.2.65")
        .await;
    rtkc_hub::securite::reset_password_local(
        &b.st.pool,
        &b.st.cfg,
        "gael",
        "remis-sur-la-machine",
    )
    .await
    .unwrap();
    assert_eq!(b.me_cookie(&c).await, 401);
    // Compte désactivé : session refusée aussitôt.
    let (c, _) = b.cookie("gael", "remis-sur-la-machine", "192.0.2.66").await;
    sqlx::query("UPDATE users SET disabled = true WHERE username = 'gael'")
        .execute(&b.st.pool)
        .await
        .unwrap();
    assert_eq!(b.me_cookie(&c).await, 401);
}
