//! Où lire le flux d'un mountpoint : caster local (bases locales et proxy) ou caster externe (bases remote).

use crate::config::Config;
use crate::error::ApiError;
use sqlx::PgPool;

#[derive(sqlx::FromRow)]
struct Remote {
    origin: String,
    remote_host: Option<String>,
    remote_port: Option<i32>,
    remote_user: Option<String>,
    remote_password: Option<String>,
}

pub async fn endpoint_for(
    pool: &PgPool,
    cfg: &Config,
    mp: &str,
) -> Result<ntrip::Endpoint, ApiError> {
    let r: Option<Remote> = sqlx::query_as("SELECT origin, remote_host, remote_port, remote_user, remote_password FROM bases WHERE mountpoint = $1")
        .bind(mp)
        .fetch_optional(pool)
        .await?;
    let ep = match r {
        Some(Remote {
            origin,
            remote_host: Some(h),
            remote_port,
            remote_user,
            remote_password,
        }) if origin == "remote" => {
            let mut ep = ntrip::Endpoint::new(h, remote_port.unwrap_or(2101) as u16);
            if let Some(pw) = remote_password {
                ep = ep.with_auth(remote_user.unwrap_or_default(), pw);
            }
            ep
        }
        _ => ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port),
    };
    Ok(ep.internal())
}

/// Délai de reprise des clients internes du hub (document 7) : gigue uniforme dans [0,5 ; 1,0]
/// du recul, jamais moins de 2 s, pour que les services ne se reconnectent pas tous ensemble
/// après un redémarrage du caster.
pub fn jitter(backoff: std::time::Duration) -> std::time::Duration {
    use rand::Rng;
    let f: f64 = rand::thread_rng().gen_range(0.5..=1.0);
    backoff.mul_f64(f).max(std::time::Duration::from_secs(2))
}
