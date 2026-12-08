//! Authentification : mots de passe argon2, jetons JWT, rôles.

use crate::error::ApiError;
use crate::state::AppState;
use argon2::password_hash::{
    rand_core::OsRng, PasswordHash, PasswordHasher, PasswordVerifier, SaltString,
};
use argon2::Argon2;
use axum::extract::{ConnectInfo, FromRequestParts};
use axum::http::request::Parts;
use jsonwebtoken::{decode, encode, DecodingKey, EncodingKey, Header, Validation};
use rand::Rng;
use serde::{Deserialize, Serialize};
use std::net::{IpAddr, SocketAddr};

pub fn hash_password(pw: &str) -> anyhow::Result<String> {
    let salt = SaltString::generate(&mut OsRng);
    Argon2::default()
        .hash_password(pw.as_bytes(), &salt)
        .map(|h| h.to_string())
        .map_err(|e| anyhow::anyhow!("argon2 : {e}"))
}

pub fn verify_password(pw: &str, hash: &str) -> bool {
    PasswordHash::new(hash)
        .map(|h| Argon2::default().verify_password(pw.as_bytes(), &h).is_ok())
        .unwrap_or(false)
}

/// Jeton aléatoire alphanumérique (mots de passe générés, jetons d'API).
pub fn random_token(len: usize) -> String {
    const CHARS: &[u8] = b"ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    let mut rng = rand::thread_rng();
    (0..len)
        .map(|_| CHARS[rng.gen_range(0..CHARS.len())] as char)
        .collect()
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Role {
    Viewer,
    Owner,
    Operator,
    Admin,
}

impl Role {
    pub fn parse(s: &str) -> Option<Role> {
        Some(match s {
            "viewer" => Role::Viewer,
            "owner" => Role::Owner,
            "operator" => Role::Operator,
            "admin" => Role::Admin,
            _ => return None,
        })
    }
    pub fn as_str(&self) -> &'static str {
        match self {
            Role::Viewer => "viewer",
            Role::Owner => "owner",
            Role::Operator => "operator",
            Role::Admin => "admin",
        }
    }
}

#[derive(Debug, Serialize, Deserialize)]
pub struct Claims {
    pub sub: i64,
    pub name: String,
    pub role: Role,
    pub exp: usize,
    /// Génération des sessions du compte à la connexion (`users.session_gen`) : un changement
    /// ou une réinitialisation du mot de passe l'augmente et déconnecte toutes les sessions.
    /// Absente des jetons émis avant cette version (12 h au plus).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub gen: Option<i64>,
}

pub fn issue_token(
    secret: &str,
    id: i64,
    name: &str,
    role: Role,
    ttl_hours: i64,
) -> anyhow::Result<String> {
    let exp =
        (horodate::Horodate::now() + horodate::Duration::hours(ttl_hours)).timestamp() as usize;
    let c = Claims {
        sub: id,
        name: name.to_string(),
        role,
        exp,
        gen: None,
    };
    Ok(encode(
        &Header::default(),
        &c,
        &EncodingKey::from_secret(secret.as_bytes()),
    )?)
}

/// Jeton de session d'un compte, lié à sa génération de sessions (`users.session_gen`).
pub fn issue_session_token(
    secret: &str,
    id: i64,
    name: &str,
    role: Role,
    ttl_hours: i64,
    gen: i64,
) -> anyhow::Result<String> {
    let exp =
        (horodate::Horodate::now() + horodate::Duration::hours(ttl_hours)).timestamp() as usize;
    let c = Claims {
        sub: id,
        name: name.to_string(),
        role,
        exp,
        gen: Some(gen),
    };
    Ok(encode(
        &Header::default(),
        &c,
        &EncodingKey::from_secret(secret.as_bytes()),
    )?)
}

/// Session encore valable : compte actif et même génération (sinon le mot de passe a changé, ou
/// le compte a été désactivé, depuis la connexion). Le rôle est relu en base.
async fn session_current(state: &AppState, c: &Claims, gen: i64) -> Result<Role, ApiError> {
    let row: Option<(String, bool, i64)> =
        sqlx::query_as("SELECT role, disabled, session_gen FROM users WHERE id = $1")
            .bind(c.sub)
            .fetch_optional(&state.pool)
            .await
            .map_err(|_| ApiError::Unauthorized)?;
    match row {
        Some((role, false, g)) if g == gen => Role::parse(&role).ok_or(ApiError::Unauthorized),
        _ => Err(ApiError::Unauthorized),
    }
}

pub fn check_token(secret: &str, token: &str) -> Option<Claims> {
    decode::<Claims>(
        token,
        &DecodingKey::from_secret(secret.as_bytes()),
        &Validation::default(),
    )
    .ok()
    .map(|d| d.claims)
}

/// Utilisateur authentifié : `Authorization: Bearer <jwt>` (scripts), cookie de session du
/// navigateur (`sessions`), ou `?token=` pour le WebSocket.
#[derive(Debug, Clone)]
pub struct AuthUser {
    pub id: i64,
    pub name: String,
    pub role: Role,
    /// Compte IA (jeton `ai1`) : lecture seule, plus ses propositions.
    pub agent: bool,
}

impl AuthUser {
    /// Données à l'échelle du réseau (sessions, IP, carte, statistiques) : interdites au rôle
    /// « propriétaire », qui ne voit que ses bases.
    pub fn require_staff(&self) -> Result<(), ApiError> {
        if self.role == Role::Owner {
            Err(ApiError::Forbidden)
        } else {
            Ok(())
        }
    }

    pub fn require(&self, min: Role) -> Result<(), ApiError> {
        if self.role >= min {
            Ok(())
        } else {
            Err(ApiError::Forbidden)
        }
    }
}

/// Adresse privée ou locale : RFC 1918, boucle locale, lien local, ULA IPv6 (fc00::/7),
/// et leurs équivalents IPv4 projetés en IPv6.
pub fn is_private_ip(ip: IpAddr) -> bool {
    match ip {
        IpAddr::V4(v4) => v4.is_private() || v4.is_loopback() || v4.is_link_local(),
        IpAddr::V6(v6) => {
            if let Some(v4) = v6.to_ipv4_mapped() {
                return is_private_ip(IpAddr::V4(v4));
            }
            v6.is_loopback()
                || (v6.segments()[0] & 0xfe00) == 0xfc00
                || (v6.segments()[0] & 0xffc0) == 0xfe80
        }
    }
}

/// Utilisateur implicite du mode développement (`HUB_AUTH=off`).
pub const DEV_USER: &str = "développement";

/// `HUB_TLS_ADMIN=vpn` : une requête arrivée par l'HTTPS des stations (8443, publié sur internet
/// en serveur loué) n'ouvre aucun compte hors du tunnel WireGuard ou de la boucle locale. Les
/// stations (jetons `st1.`) et les routes publiques ne passent pas par ici.
pub(crate) fn tls_admin_allowed(parts: &Parts, state: &AppState) -> bool {
    if state.cfg.tls_admin != "vpn"
        || parts.extensions.get::<crate::api::station::Transport>()
            != Some(&crate::api::station::Transport::Tls)
    {
        return true;
    }
    let peer = parts
        .extensions
        .get::<ConnectInfo<SocketAddr>>()
        .map(|c| c.0.ip());
    crate::api::station::vpn_allowed(peer, &state.vpn, "required")
}

/// Couche des routes de connexion : même règle que [`tls_admin_allowed`].
pub async fn tls_admin_guard(
    axum::extract::State(st): axum::extract::State<AppState>,
    req: axum::extract::Request,
    next: axum::middleware::Next,
) -> axum::response::Response {
    use axum::response::IntoResponse;
    let (parts, body) = req.into_parts();
    if !tls_admin_allowed(&parts, &st) {
        return ApiError::Forbidden.into_response();
    }
    next.run(axum::extract::Request::from_parts(parts, body))
        .await
}

impl FromRequestParts<AppState> for AuthUser {
    type Rejection = ApiError;

    async fn from_request_parts(
        parts: &mut Parts,
        state: &AppState,
    ) -> Result<Self, Self::Rejection> {
        // Avant tout, mode développement compris : par l'HTTPS des stations, `HUB_TLS_ADMIN=vpn`
        // n'ouvre aucun compte hors du tunnel (une adresse du réseau local y est hors tunnel).
        if !tls_admin_allowed(parts, state) {
            return Err(ApiError::Forbidden);
        }
        if state.cfg.auth_off {
            // Mode sans connexion (choix explicite) : administrateur depuis le réseau local
            // déclaré seulement ; jamais le tunnel WireGuard (F-01), les réseaux Docker, ni un
            // relais non déclaré (F-04).
            let peer = parts
                .extensions
                .get::<ConnectInfo<SocketAddr>>()
                .map(|c| c.0.ip());
            let who = crate::garde::dev_admin(
                peer,
                &parts.headers,
                &state.cfg.admin_nets,
                crate::clientip::trusted(),
            );
            return match who {
                Some(_) => Ok(AuthUser {
                    id: 0,
                    name: DEV_USER.to_string(),
                    role: Role::Admin,
                    agent: false,
                }),
                None => Err(ApiError::Unauthorized),
            };
        }
        let header = parts
            .headers
            .get(axum::http::header::AUTHORIZATION)
            .and_then(|v| v.to_str().ok());
        // Navigateur : cookie de session (jusqu'à « Se déconnecter », `sessions`). Les scripts
        // gardent le jeton JWT en en-tête `Authorization`.
        if header.is_none() {
            if let Some(c) = crate::sessions::cookie_token(&parts.headers) {
                return crate::sessions::lookup(&state.pool, &c)
                    .await
                    .map(|(u, _)| u);
            }
        }
        let token = match header.and_then(|h| h.strip_prefix("Bearer ")) {
            Some(t) => t.to_string(),
            None => parts
                .uri
                .query()
                .and_then(|q| q.split('&').find_map(|kv| kv.strip_prefix("token=")))
                .map(|t| {
                    urlencoding::decode(t)
                        .map(|c| c.into_owned())
                        .unwrap_or_default()
                })
                .ok_or(ApiError::Unauthorized)?,
        };
        if token.starts_with("ai1.") {
            // Compte IA : jamais dans l'URL ; lecture seule, hors traces et modération des rovers.
            if header.is_none() {
                return Err(ApiError::Unauthorized);
            }
            // Chemin complet : sous un routeur imbriqué (`/api/v1`), `parts.uri` a perdu son préfixe.
            let path = parts
                .extensions
                .get::<axum::extract::OriginalUri>()
                .map(|u| u.0.path().to_string())
                .unwrap_or_else(|| parts.uri.path().to_string());
            crate::api::agent::check_scope(&parts.method, &path)?;
            return crate::api::agent::authenticate(state, &token).await;
        }
        let c = check_token(&state.cfg.jwt_secret, &token).ok_or(ApiError::Unauthorized)?;
        let role = match c.gen {
            Some(gen) => session_current(state, &c, gen).await?,
            None => c.role,
        };
        Ok(AuthUser {
            id: c.sub,
            name: c.name,
            role,
            agent: false,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mots_de_passe_et_jetons() {
        let h = hash_password("s3cret!").unwrap();
        assert!(verify_password("s3cret!", &h));
        assert!(!verify_password("autre", &h));
        let secret = "x".repeat(40);
        let t = issue_token(&secret, 7, "alice", Role::Operator, 1).unwrap();
        let c = check_token(&secret, &t).unwrap();
        assert_eq!((c.sub, c.role), (7, Role::Operator));
        assert!(check_token(&"y".repeat(40), &t).is_none());
        assert!(Role::Admin > Role::Operator && Role::Operator > Role::Viewer);
        assert_eq!(random_token(24).len(), 24);
    }

    /// État minimal, sans base de données : la garde se décide avant toute requête SQL.
    fn state(tls_admin: &str, auth_off: bool) -> AppState {
        for (k, v) in [
            ("JWT_SECRET", "0123456789abcdef0123456789abcdef0123"),
            ("DATABASE_URL", "postgres://x:y@127.0.0.1/none"),
            ("MAPI_PASSWORD", "x"),
        ] {
            if std::env::var_os(k).is_none() {
                std::env::set_var(k, v);
            }
        }
        let mut cfg = crate::config::Config::from_env().unwrap();
        cfg.tls_admin = tls_admin.into();
        cfg.auth_off = auth_off;
        let (events, _) = tokio::sync::broadcast::channel(4);
        AppState {
            pool: sqlx::postgres::PgPoolOptions::new()
                .connect_lazy("postgres://x:y@127.0.0.1:1/none")
                .unwrap(),
            mapi: crate::mapi::Mapi::new("127.0.0.1", 1, "admin", "x").unwrap(),
            vpn: crate::vpn::VpnConfig {
                enabled: true,
                dir: "/tmp".into(),
                endpoint: None,
                subnet: "10.88.0".into(),
            },
            cfg: std::sync::Arc::new(cfg),
            events,
            vbs_refresh: Default::default(),
        }
    }

    async fn user(
        st: &AppState,
        transport: crate::api::station::Transport,
        peer: &str,
    ) -> Result<AuthUser, ApiError> {
        let (mut parts, ()) = axum::http::Request::builder()
            .uri("/bases")
            .body(())
            .unwrap()
            .into_parts();
        parts.extensions.insert(transport);
        parts
            .extensions
            .insert(ConnectInfo(SocketAddr::new(peer.parse().unwrap(), 40_000)));
        AuthUser::from_request_parts(&mut parts, st).await
    }

    /// `HUB_AUTH=off` rend administrateur le réseau local déclaré ; par l'HTTPS des stations, avec
    /// `HUB_TLS_ADMIN=vpn`, une adresse du réseau local reste pourtant hors tunnel : refus.
    #[tokio::test]
    async fn garde_du_tunnel_avant_le_mode_developpement() {
        use crate::api::station::Transport::{Plain, Tls};
        let dev = state("vpn", true);
        assert!(matches!(
            user(&dev, Tls, "192.168.1.64").await,
            Err(ApiError::Forbidden)
        ));
        assert!(matches!(
            user(&dev, Tls, "203.0.113.7").await,
            Err(ApiError::Forbidden)
        ));
        // Boucle locale : administrateur. Tunnel WireGuard : la garde de 8443 le laisse passer,
        // mais le mode sans connexion ne donne jamais l'administration à un pair du tunnel (F-01).
        let u = user(&dev, Tls, "127.0.0.1").await.expect("boucle locale");
        assert_eq!((u.name.as_str(), u.role), (DEV_USER, Role::Admin));
        for tunnel in ["10.88.0.5", "::ffff:10.88.0.9"] {
            assert!(
                matches!(user(&dev, Tls, tunnel).await, Err(ApiError::Unauthorized)),
                "{tunnel}"
            );
        }
        // L'écouteur HTTP n'est pas concerné, ni un hub laissé en `open`.
        assert!(user(&dev, Plain, "192.168.1.64").await.is_ok());
        assert!(user(&state("open", true), Tls, "192.168.1.64")
            .await
            .is_ok());
        // Hors mode développement : même refus, avant même de regarder le jeton.
        let prod = state("vpn", false);
        assert!(matches!(
            user(&prod, Tls, "192.168.1.64").await,
            Err(ApiError::Forbidden)
        ));
        assert!(matches!(
            user(&prod, Tls, "10.88.0.5").await,
            Err(ApiError::Unauthorized)
        ));
    }

    #[test]
    fn adresses_privees() {
        for ok in [
            "127.0.0.1",
            "10.1.2.3",
            "172.16.5.5",
            "192.168.1.7",
            "169.254.1.1",
            "::1",
            "fd00::1",
            "fe80::1",
            "::ffff:192.168.0.2",
        ] {
            assert!(is_private_ip(ok.parse().unwrap()), "{ok}");
        }
        for ko in ["8.8.8.8", "172.32.0.1", "2001:db8::1", "::ffff:1.2.3.4"] {
            assert!(!is_private_ip(ko.parse().unwrap()), "{ko}");
        }
    }
}
