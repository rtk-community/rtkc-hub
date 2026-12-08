//! Connexions et alertes de sécurité (audit extérieur F-05, demande du propriétaire du 12/11/2026).
//!
//! - **Verrouillage progressif** par adresse et par compte : après [`FREE_FAILURES`] échecs, chaque
//!   nouvel échec double l'attente (30 s, 1 min, 2 min… jusqu'à 15 min). Compté avant tout accès à
//!   la base et avant le calcul argon2.
//! - **Alertes** (système d'alertes du hub, et courriel aux administrateurs si le SMTP est réglé) :
//!   rafale d'échecs, identifiant piège essayé, administrateur depuis une adresse jamais vue,
//!   publication d'une version de Station, nouveau pair WireGuard, nouveau jeton d'administration,
//!   démarrage avec l'administration hors du réseau local déclaré. Chaque message dit la cause
//!   probable et quoi faire.

use crate::alerts::Level;
use crate::sync::Recover;
use sqlx::PgPool;
use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};

/// Échecs permis avant la première attente.
pub const FREE_FAILURES: u32 = 5;
const FIRST_LOCK_S: u64 = 30;
const MAX_LOCK_S: u64 = 15 * 60;
/// Un compteur sans échec depuis ce délai repart de zéro.
const FORGET_AFTER: Duration = Duration::from_secs(60 * 60);
const MAX_ENTRIES: usize = 20_000;

/// Identifiants qu'aucun compte du hub ne porte, mais que les robots essaient : un essai donne
/// une alerte immédiate (s'ils ne sont pas de vrais comptes de ce hub).
pub const DECOY_USERNAMES: [&str; 10] = [
    "root",
    "administrator",
    "administrateur",
    "ubnt",
    "pi",
    "guest",
    "support",
    "test",
    "user",
    "postgres",
];

#[derive(Debug, Clone, Copy)]
struct Entry {
    failures: u32,
    last: Instant,
    locked_until: Option<Instant>,
}

/// Compteurs d'échecs de connexion, par clé (`ip:…`, `compte:…`).
#[derive(Default)]
pub struct Lockout {
    map: Mutex<HashMap<String, Entry>>,
}

impl Lockout {
    /// Attente restante (secondes) si la clé est verrouillée.
    pub fn locked(&self, key: &str, now: Instant) -> Option<u64> {
        let g = self.map.recover();
        let e = g.get(key)?;
        let until = e.locked_until?;
        (until > now).then(|| until.duration_since(now).as_secs().max(1))
    }

    /// Note un échec ; rend la durée du verrou s'il en commence un.
    pub fn fail(&self, key: &str, now: Instant) -> Option<u64> {
        let mut g = self.map.recover();
        if g.len() >= MAX_ENTRIES {
            g.retain(|_, e| now.duration_since(e.last) < FORGET_AFTER);
            if g.len() >= MAX_ENTRIES {
                g.clear();
            }
        }
        let e = g.entry(key.to_string()).or_insert(Entry {
            failures: 0,
            last: now,
            locked_until: None,
        });
        if now.duration_since(e.last) >= FORGET_AFTER {
            e.failures = 0;
        }
        e.failures += 1;
        e.last = now;
        if e.failures <= FREE_FAILURES {
            return None;
        }
        let n = (e.failures - FREE_FAILURES - 1).min(10);
        let secs = (FIRST_LOCK_S << n).min(MAX_LOCK_S);
        e.locked_until = Some(now + Duration::from_secs(secs));
        Some(secs)
    }

    /// Connexion réussie : le compteur repart de zéro.
    pub fn success(&self, key: &str) {
        self.map.recover().remove(key);
    }

    /// Nombre d'échecs en cours pour la clé.
    pub fn failures(&self, key: &str) -> u32 {
        self.map.recover().get(key).map(|e| e.failures).unwrap_or(0)
    }
}

/// Compteurs du processus (connexions des comptes du hub).
pub fn logins() -> &'static Lockout {
    static L: OnceLock<Lockout> = OnceLock::new();
    L.get_or_init(Lockout::default)
}

/// Compteurs des demandes « mot de passe oublié » (par adresse et par compte).
pub fn resets() -> &'static Lockout {
    static L: OnceLock<Lockout> = OnceLock::new();
    L.get_or_init(Lockout::default)
}

/// Ouvre une alerte de sécurité (source `securite`) et l'envoie par courriel aux
/// administrateurs qui ont une adresse, si le SMTP est réglé. `cle` : clé idempotente.
pub async fn alerte(
    pool: &PgPool,
    cfg: &crate::config::Config,
    cle: &str,
    level: Level,
    message: &str,
) {
    let key = format!("securite:{cle}");
    let new = crate::alerts::raise(pool, &key, level, "securite", None, message, None).await;
    if !new || cfg.smtp_url.is_none() || cfg.smtp_from.is_none() {
        return;
    }
    let to: Vec<String> = sqlx::query_scalar(
        "SELECT email FROM users WHERE role = 'admin' AND NOT disabled AND kind = 'human' AND email IS NOT NULL AND email <> ''",
    )
    .fetch_all(pool)
    .await
    .unwrap_or_default();
    for addr in to {
        if let Err(e) = crate::alerts::send_mail(
            cfg,
            &addr,
            "Hub de RTK Community : alerte de sécurité",
            message,
        )
        .await
        {
            tracing::warn!("alerte de sécurité non envoyée par courriel : {e:#}");
        }
    }
}

/// Réinitialisation sur la machine (`hubctl reset-password`, `hubctl user passwd`) : nouveau
/// mot de passe, compte réactivé, **toutes ses sessions déconnectées**, liens de courriel encore
/// ouverts annulés, action journalisée et signalée par une alerte.
pub async fn reset_password_local(
    pool: &PgPool,
    cfg: &crate::config::Config,
    name: &str,
    password: &str,
) -> anyhow::Result<i64> {
    anyhow::ensure!(password.chars().count() >= 10, "10 caractères minimum");
    let hash = crate::auth::hash_password(password)?;
    let id: Option<i64> = sqlx::query_scalar(
        "UPDATE users SET password_hash = $2, disabled = false, session_gen = session_gen + 1
          WHERE username = $1 AND kind = 'human' RETURNING id",
    )
    .bind(name)
    .bind(hash)
    .fetch_optional(pool)
    .await?;
    let id = id.ok_or_else(|| anyhow::anyhow!("compte {name} introuvable"))?;
    crate::sessions::revoke_all(pool, id).await?;
    sqlx::query(
        "UPDATE password_resets SET used_at = now() WHERE user_id = $1 AND used_at IS NULL",
    )
    .bind(id)
    .execute(pool)
    .await?;
    logins().success(&format!("compte:{}", name.to_lowercase()));
    tracing::warn!("compte {name} : mot de passe réinitialisé sur la machine, toutes ses sessions déconnectées");
    alerte(
        pool,
        cfg,
        &format!("reinitialisation-locale:{id}:{}", horodate::Horodate::now().timestamp()),
        Level::Warning,
        &format!(
            "Mot de passe du compte « {name} » réinitialisé sur la machine du hub ; toutes ses sessions sont déconnectées. \
Cause probable : mot de passe oublié. Que faire : si personne ne l'a fait, quelqu'un a la main sur la machine elle-même (SSH, console) : changez les accès SSH."
        ),
    )
    .await;
    Ok(id)
}

/// Événement sensible (publication d'une version de Station, pair WireGuard, compte
/// administrateur) : alerte à reconnaître, avec ce qu'il faut vérifier.
pub async fn evenement(st: &crate::state::AppState, quoi: &str, detail: &str) {
    let message = format!(
        "{detail} Cause probable : une action d'un administrateur. Que faire : si personne ne l'a faite, \
traitez-la comme une intrusion : changez les mots de passe administrateur (hubctl reset-password), \
annulez ce qui n'est pas de vous (versions et déploiements, pairs, comptes) et lisez docs/securite/audit-exterieur-2026-11.md § 5.4."
    );
    alerte(
        &st.pool,
        &st.cfg,
        &format!("{quoi}:{}", horodate::Horodate::now().timestamp_millis()),
        Level::Warning,
        &message,
    )
    .await;
}

/// Contrôles du démarrage (alerte d) : rend les messages à lever. `published` : adresses où
/// Docker publie l'administration (`HUB_PUBLISHED_ADMIN`, posé par docker-compose.yml).
pub fn verifier_demarrage(auth_off: bool, published: &[String]) -> Vec<(String, String)> {
    let mut out = Vec::new();
    if auth_off {
        out.push((
            "demarrage:sans-connexion".into(),
            "Le hub a démarré avec HUB_AUTH=off : l'administration est ouverte sans mot de passe à tout le réseau local déclaré (HUB_ADMIN_NETWORKS). \
Cause probable : un réglage d'essai resté en place. Que faire : retirer HUB_AUTH=off de .env (docs/exploitation/securite-par-defaut.md), puis docker compose up -d backoffice."
                .into(),
        ));
    }
    for p in published {
        let host = p.rsplit_once(':').map(|(h, _)| h).unwrap_or(p);
        let host = host.trim_matches(['[', ']']);
        let ok = match host.parse::<std::net::IpAddr>() {
            Ok(ip) => crate::auth::is_private_ip(ip) && !ip.is_unspecified(),
            Err(_) => false,
        };
        if !ok && !host.is_empty() {
            out.push((
                format!("demarrage:publication:{p}"),
                format!(
                    "L'administration du hub est publiée sur « {p} », hors du réseau local déclaré (toutes les interfaces, ou une adresse publique). \
Cause probable : un ancien réglage HUB_HTTP_BIND, HUB_LAN_ADDR ou HUB_TLS_BIND. Que faire : publier sur l'adresse locale de la machine (HUB_LAN_ADDR), puis docker compose up -d backoffice."
                ),
            ));
        }
    }
    out
}

/// Message de la rafale d'échecs de connexion.
pub fn message_rafale(sujet: &str, secs: u64) -> String {
    format!(
        "Rafale d'échecs de connexion ({sujet}) : connexion suspendue {secs} s, puis attente doublée à chaque nouvel échec. \
Cause probable : quelqu'un essaie des mots de passe, ou un mot de passe oublié. \
Que faire : si ce n'est pas vous, vérifiez que l'administration n'est pas joignable d'internet (redirections de la box, UPnP, IPv6), \
gardez HUB_AUTH=on et activez la double authentification ; si c'est vous, attendez la fin du délai ou réinitialisez le mot de passe sur la machine."
    )
}

/// Message de l'identifiant piège.
pub fn message_leurre(user: &str, ip: &str) -> String {
    format!(
        "Identifiant piège « {user} » essayé depuis {ip}. Aucun compte ne porte ce nom : c'est la signature d'un robot qui essaie des mots de passe. \
Cause probable : l'administration est joignable par quelqu'un qui ne devrait pas la voir (internet, ou un appareil compromis du réseau local). \
Que faire : vérifiez les redirections de la box, l'UPnP et l'IPv6 ; si l'adresse est du réseau local, un appareil de votre réseau est peut-être compromis : identifiez-le et isolez-le."
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn verrouillage_progressif() {
        let l = Lockout::default();
        let t0 = Instant::now();
        for _ in 0..FREE_FAILURES {
            assert_eq!(l.fail("compte:admin", t0), None);
        }
        assert_eq!(l.locked("compte:admin", t0), None);
        assert_eq!(l.fail("compte:admin", t0), Some(30));
        assert!(l.locked("compte:admin", t0).is_some());
        assert_eq!(l.fail("compte:admin", t0), Some(60));
        assert_eq!(l.fail("compte:admin", t0), Some(120));
        for _ in 0..20 {
            l.fail("compte:admin", t0);
        }
        assert_eq!(l.fail("compte:admin", t0), Some(MAX_LOCK_S));
        // Une autre clé n'est pas touchée ; un succès remet à zéro.
        assert_eq!(l.locked("ip:192.168.1.9", t0), None);
        l.success("compte:admin");
        assert_eq!(l.locked("compte:admin", t0), None);
        assert_eq!(l.failures("compte:admin"), 0);
        // Le verrou s'achève.
        for _ in 0..=FREE_FAILURES {
            l.fail("ip:x", t0);
        }
        assert_eq!(l.locked("ip:x", t0 + Duration::from_secs(31)), None);
    }

    #[test]
    fn demarrage_hors_reseau_local_ou_sans_connexion() {
        let ok = verifier_demarrage(false, &["127.0.0.1:80".into(), "192.168.1.7:80".into()]);
        assert!(ok.is_empty(), "{ok:?}");
        let ko = verifier_demarrage(
            true,
            &[
                "0.0.0.0:80".into(),
                "203.0.113.4:8443".into(),
                "[::]:80".into(),
            ],
        );
        assert_eq!(ko.len(), 4, "{ko:?}");
        assert!(ko.iter().all(|(_, m)| m.contains("Que faire")));
    }

    #[test]
    fn messages_disent_cause_et_quoi_faire() {
        for m in [
            message_rafale("compte admin", 30),
            message_leurre("root", "192.168.1.66"),
        ] {
            assert!(
                m.contains("Cause probable") && m.contains("Que faire"),
                "{m}"
            );
        }
    }
}
