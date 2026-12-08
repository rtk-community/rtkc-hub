//! Combinaison de flux SSR (service `gnss-ssr`) : configuration, sources, états.
//!
//! Les sources sont des mountpoints (caster local par défaut, ou caster externe) portant des
//! corrections SSR (RTCM 1057–1270 ou IGS SSR 4076) ; une source de genre `eph` fournit les
//! éphémérides radiodiffusées auxquelles les corrections se rapportent (un flux de base suffit).
//! Identifiants : propres à la source (`username`/`password`, conservés comme ceux des bases
//! « remote », jamais rendus par l'API), ou `auth_env` nommant une variable d'environnement du
//! service (« utilisateur:motdepasse »).

use crate::config::Config;
use crate::sync::Recover;
use serde::Serialize;
use sqlx::PgPool;

#[derive(sqlx::FromRow, Clone, Debug, Serialize)]
pub struct SsrConfig {
    pub enabled: bool,
    pub output_mountpoint: String,
    #[serde(skip)]
    pub output_password: String,
    pub update_interval_s: f64,
    pub max_clock_dev_m: f64,
    pub max_orbit_dev_m: f64,
    pub min_providers: i32,
    pub phase_bias_from: Option<String>,
    pub provider_id: i32,
    pub solution_id: i32,
    pub ppp_mountpoint: Option<String>,
    pub ppp_interval_s: f64,
    pub ppp_log_interval_s: f64,
    pub ppp_offset_warn_m: f64,
    pub ppp_ar: bool,
    pub atmo_enabled: bool,
    pub ppp_iono_constraint: bool,
    /// Flux d'éphémérides du réseau (gnss-qc → caster).
    pub eph_enabled: bool,
    pub eph_mountpoint: String,
    /// Ginan en mode réseau (module `ginan`) ; mot de passe de sa source jamais rendu.
    pub ginan_enabled: bool,
    pub ginan_mountpoint: String,
    pub ginan_orbit_mountpoint: Option<String>,
}

pub async fn config(pool: &PgPool) -> anyhow::Result<SsrConfig> {
    Ok(sqlx::query_as(
        "SELECT enabled, output_mountpoint, output_password, update_interval_s, max_clock_dev_m, max_orbit_dev_m,
                min_providers, phase_bias_from, provider_id, solution_id, ppp_mountpoint, ppp_interval_s,
                ppp_log_interval_s, ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint,
                eph_enabled, eph_mountpoint, ginan_enabled, ginan_mountpoint, ginan_orbit_mountpoint
           FROM ssr_config WHERE id = 1",
    )
    .fetch_one(pool)
    .await?)
}

impl SsrConfig {
    /// Orbites de départ de Ginan : la sortie combinée du hub quand `ginan_orbit_mountpoint`
    /// est NULL (combinaison active) ou la désigne ; `''` = aucune.
    pub fn ginan_orbit_mountpoint(&self) -> Option<&str> {
        match self.ginan_orbit_mountpoint.as_deref().map(str::trim) {
            Some("") => None,
            Some(m) => Some(m),
            None => self.enabled.then_some(self.output_mountpoint.as_str()),
        }
    }

    /// Source qui renverrait en écho les orbites combinées : Ginan (reconnu par son point de
    /// montage local, ou par son nom) quand il part de la sortie combinée. Elle n'est alors que
    /// comparée (poids 0) au moment de combiner, quels que soient son poids enregistré, son nom
    /// ou l'ordre des réglages : l'API le refuse aussi, mais ce contrôle-là se contournait.
    pub fn ginan_echo(&self, s: &SsrSource) -> bool {
        let local = s.host.as_deref().is_none_or(|h| h.trim().is_empty());
        let is_ginan = s.name == crate::ginan::SOURCE_NAME
            || (local && s.mountpoint.trim() == self.ginan_mountpoint.trim());
        is_ginan && self.ginan_orbit_mountpoint() == Some(self.output_mountpoint.as_str())
    }

    pub fn combine_config(&self, sources: &[SsrSource]) -> gnss_engine::combine::CombineConfig {
        gnss_engine::combine::CombineConfig {
            max_clock_dev_m: self.max_clock_dev_m,
            max_orbit_dev_m: self.max_orbit_dev_m,
            min_providers: self.min_providers.max(1) as usize,
            phase_bias_from: self.phase_bias_from.as_deref().and_then(|name| {
                sources
                    .iter()
                    .filter(|s| s.kind == "ssr")
                    .position(|s| s.name == name)
            }),
            update_interval_s: self.update_interval_s.max(1.0),
            provider_id: self.provider_id as u16,
            solution_id: self.solution_id as u8,
        }
    }
}

#[derive(sqlx::FromRow, Clone, Debug, PartialEq, Serialize)]
pub struct SsrSource {
    pub id: i64,
    pub name: String,
    pub kind: String,
    pub host: Option<String>,
    pub port: Option<i32>,
    pub mountpoint: String,
    pub auth_env: Option<String>,
    /// Identifiants propres à la source (jamais rendus par l'API ni journalisés).
    #[serde(skip)]
    pub username: Option<String>,
    #[serde(skip)]
    pub password: Option<String>,
    pub weight: f64,
    pub enabled: bool,
    /// Groupe de bascule : une seule source active par groupe, la plus prioritaire qui reçoit.
    pub failover_group: Option<String>,
    pub priority: i32,
    /// NTRIP sur TLS (caster externe seulement ; certificat vérifié par les autorités publiques).
    pub tls: bool,
}

pub async fn sources(pool: &PgPool, enabled_only: bool) -> anyhow::Result<Vec<SsrSource>> {
    let q = if enabled_only {
        "SELECT id, name, kind, host, port, mountpoint, auth_env, username, password, weight, enabled, failover_group, priority, tls FROM ssr_sources WHERE enabled ORDER BY id"
    } else {
        "SELECT id, name, kind, host, port, mountpoint, auth_env, username, password, weight, enabled, failover_group, priority, tls FROM ssr_sources ORDER BY id"
    };
    Ok(sqlx::query_as(q).fetch_all(pool).await?)
}

/// Autorité privée ajoutée aux autorités publiques pour les sources SSR en TLS (caster d'un
/// réseau privé, essais) : fichier PEM désigné par `SSR_TLS_CA_FILE`.
pub fn extra_ca() -> Option<Vec<u8>> {
    let p = std::env::var("SSR_TLS_CA_FILE")
        .ok()
        .filter(|p| !p.is_empty())?;
    match std::fs::read(&p) {
        Ok(b) => Some(b),
        Err(e) => {
            tracing::warn!("SSR_TLS_CA_FILE : lecture impossible ({e})");
            None
        }
    }
}

/// Préfixe imposé aux variables d'identifiants (`auth_env`) : une source ne peut nommer que
/// `SSR_AUTH_…`, jamais une autre variable du service (`DATABASE_URL`…), dont la valeur serait
/// envoyée à l'hôte de la source (audit de sécurité de décembre 2026, P-09).
pub const AUTH_ENV_PREFIX: &str = "SSR_AUTH_";

/// Vrai si `v` (déjà sans blancs) peut nommer une variable d'identifiants : `SSR_AUTH_` suivi de
/// lettres ASCII, chiffres et soulignés. Une constante (fermeture), pas une fonction nouvelle :
/// le hub Rust ne reçoit que des corrections.
pub const AUTH_ENV_NAME_OK: fn(&str) -> bool = |v| {
    v.len() > AUTH_ENV_PREFIX.len()
        && v.starts_with(AUTH_ENV_PREFIX)
        && v.chars().all(|c| c.is_ascii_alphanumeric() || c == '_')
};

impl SsrSource {
    /// Point de connexion : caster externe (host) ou caster local ; identifiants lus dans
    /// l'environnement du service si `auth_env` est renseigné.
    /// Identifiant NTRIP que la source utiliserait (saisi, ou tiré de `auth_env`).
    pub fn effective_username(&self) -> Option<String> {
        if self.password.as_deref().is_some_and(|p| !p.is_empty()) {
            return self.username.clone().filter(|u| !u.trim().is_empty());
        }
        // Une ancienne ligne qui nomme une autre variable que SSR_AUTH_… n'est jamais lue.
        let var = self
            .auth_env
            .as_deref()
            .map(str::trim)
            .filter(|v| AUTH_ENV_NAME_OK(v))?;
        let v = std::env::var(var).ok()?;
        v.split_once(':').map(|(u, _)| u.to_string())
    }

    /// Vrai si la source se connecterait avec un compte réservé (`SSR_RESERVED_ACCOUNTS`).
    pub fn uses_reserved_account(&self) -> bool {
        self.effective_username().is_some_and(|u| {
            is_reserved_account(&u, self.host.as_deref().unwrap_or(""), &reserved_accounts())
        })
    }

    pub fn endpoint(&self, cfg: &Config) -> ntrip::Endpoint {
        let mut ep = match &self.host {
            Some(h) if !h.trim().is_empty() => {
                let port = self.port.unwrap_or(if self.tls { 443 } else { 2101 }) as u16;
                let ep = ntrip::Endpoint::new(h.trim(), port);
                if self.tls {
                    ep.with_tls(extra_ca())
                } else {
                    ep
                }
            }
            _ => ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port),
        };
        if let Some(v) = self
            .auth_env
            .as_deref()
            .map(str::trim)
            .filter(|v| !v.is_empty() && !AUTH_ENV_NAME_OK(v))
        {
            tracing::warn!(
                "source SSR {} : variable {v} ignorée (seules les variables {AUTH_ENV_PREFIX}… sont lues)",
                self.name
            );
        }
        if let Some(pw) = self.password.as_deref().filter(|p| !p.is_empty()) {
            ep = ep.with_auth(self.username.clone().unwrap_or_default(), pw);
        } else if let Some(var) = self
            .auth_env
            .as_deref()
            .map(str::trim)
            .filter(|v| AUTH_ENV_NAME_OK(v))
        {
            if let Ok(v) = std::env::var(var) {
                if let Some((u, p)) = v.split_once(':') {
                    ep = ep.with_auth(u, p);
                }
            } else {
                tracing::warn!(
                    "source SSR {} : variable {var} absente de l'environnement",
                    self.name
                );
            }
        }
        ep.internal()
    }

    /// Groupe de bascule effectif (une source sans groupe est seule dans le sien).
    pub fn group(&self) -> String {
        self.failover_group
            .as_deref()
            .map(str::trim)
            .filter(|g| !g.is_empty())
            .map(str::to_string)
            .unwrap_or_else(|| format!("#{}", self.id))
    }

    /// Les identifiants sont-ils disponibles (sans en révéler le contenu) ?
    pub fn auth_present(&self) -> Option<bool> {
        if self.password.as_deref().is_some_and(|p| !p.is_empty()) {
            return Some(true);
        }
        let var = self
            .auth_env
            .as_deref()
            .map(str::trim)
            .filter(|v| !v.is_empty())?;
        // Nom hors de SSR_AUTH_… (ancienne ligne) : jamais lu, donc jamais présent.
        Some(AUTH_ENV_NAME_OK(var) && std::env::var(var).is_ok())
    }
}

/// Statistiques d'une source, écrites périodiquement.
#[derive(Debug, Clone, Default, Serialize)]
pub struct SourceStats {
    pub bytes: u64,
    pub frames: u64,
    pub messages: u64,
    pub msg_counts: std::collections::BTreeMap<u16, u64>,
    pub n_sats: usize,
    pub n_orbit: usize,
    pub n_clock: usize,
    pub n_code_bias: usize,
    pub n_phase_bias: usize,
    pub n_eph: usize,
    pub age_orbit_s: Option<f64>,
    pub age_clock_s: Option<f64>,
    pub provider_id: Option<u16>,
    pub solution_id: Option<u8>,
    pub last_rx_ms: i64,
    /// Repère annoncé par la source (RTCM 1300/1302), s'il en émet.
    pub crs_announced: Option<String>,
    /// « ok » (IGS20/ITRF2020, attendu), « different » ou « inconnu ».
    pub crs_check: Option<&'static str>,
    /// Paquets refusés car déjà périmés à leur arrivée.
    pub stale_rejected: u64,
    /// Entrées ignorées car plus anciennes que la correction connue.
    pub older_ignored: u64,
}

pub async fn set_source_status(pool: &PgPool, id: i64, status: &str, detail: Option<&str>) {
    let _ = sqlx::query(
        "INSERT INTO ssr_source_state (source_id, status, detail, updated_at, since)
         VALUES ($1, $2, $3, now(), now())
         ON CONFLICT (source_id) DO UPDATE SET
            status = EXCLUDED.status, detail = EXCLUDED.detail, updated_at = now(),
            since = CASE WHEN ssr_source_state.status = EXCLUDED.status THEN ssr_source_state.since ELSE now() END",
    )
    .bind(id)
    .bind(status)
    .bind(detail)
    .execute(pool)
    .await
    .map_err(|e| tracing::warn!("état de la source {id} : {e}"));
}

pub async fn store_source_stats(
    pool: &PgPool,
    src: &SsrSource,
    status: &str,
    s: &SourceStats,
) -> anyhow::Result<()> {
    let last_rx =
        (s.last_rx_ms > 0).then(|| horodate::Horodate::from_timestamp_millis(s.last_rx_ms));
    sqlx::query(
        "INSERT INTO ssr_source_state (source_id, status, detail, updated_at, since, last_rx_at, bytes, frames, messages,
            msg_counts, n_sats, n_orbit, n_clock, n_code_bias, n_phase_bias, n_eph, age_orbit_s, age_clock_s, provider_id, solution_id,
            auth_present, crs_announced, crs_check, stale_rejected, older_ignored)
         VALUES ($1, $2, NULL, now(), now(), $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21, $22)
         ON CONFLICT (source_id) DO UPDATE SET
            status = EXCLUDED.status, detail = NULL, updated_at = now(),
            since = CASE WHEN ssr_source_state.status = EXCLUDED.status THEN ssr_source_state.since ELSE now() END,
            last_rx_at = EXCLUDED.last_rx_at, bytes = EXCLUDED.bytes, frames = EXCLUDED.frames, messages = EXCLUDED.messages,
            msg_counts = EXCLUDED.msg_counts, n_sats = EXCLUDED.n_sats, n_orbit = EXCLUDED.n_orbit, n_clock = EXCLUDED.n_clock,
            n_code_bias = EXCLUDED.n_code_bias, n_phase_bias = EXCLUDED.n_phase_bias, n_eph = EXCLUDED.n_eph,
            age_orbit_s = EXCLUDED.age_orbit_s, age_clock_s = EXCLUDED.age_clock_s,
            provider_id = EXCLUDED.provider_id, solution_id = EXCLUDED.solution_id, auth_present = EXCLUDED.auth_present,
            crs_announced = EXCLUDED.crs_announced, crs_check = EXCLUDED.crs_check,
            stale_rejected = EXCLUDED.stale_rejected, older_ignored = EXCLUDED.older_ignored",
    )
    .bind(src.id)
    .bind(status)
    .bind(last_rx.flatten())
    .bind(s.bytes as i64)
    .bind(s.frames as i64)
    .bind(s.messages as i64)
    .bind(serde_json::json!(s.msg_counts))
    .bind(s.n_sats as i32)
    .bind(s.n_orbit as i32)
    .bind(s.n_clock as i32)
    .bind(s.n_code_bias as i32)
    .bind(s.n_phase_bias as i32)
    .bind(s.n_eph as i32)
    .bind(s.age_orbit_s)
    .bind(s.age_clock_s)
    .bind(s.provider_id.map(|v| v as i32))
    .bind(s.solution_id.map(|v| v as i32))
    .bind(src.auth_present())
    .bind(s.crs_announced.as_deref())
    .bind(s.crs_check)
    .bind(s.stale_rejected as i64)
    .bind(s.older_ignored as i64)
    .execute(pool)
    .await?;
    Ok(())
}

/// Résultat de comparaison d'une source au combiné.
/// Seuils d'« écarts faibles » d'une source au combiné (RMS après alignement, m) : radial,
/// tangentiel, normal, horloge. Les mêmes que la page Moteur.
pub const COMPARE_LIMITS_M: [f64; 4] = [0.05, 0.10, 0.10, 0.10];

/// Écarts sous les seuils [`COMPARE_LIMITS_M`].
pub fn compare_ok(rms: &[f64; 4]) -> bool {
    rms.iter()
        .zip(COMPARE_LIMITS_M.iter())
        .all(|(v, l)| v.is_finite() && v.abs() <= *l)
}

/// Dernière minute relevée par source (relevé quotidien : un par minute au plus).
static DAILY_LAST: std::sync::LazyLock<std::sync::Mutex<std::collections::HashMap<i64, i64>>> =
    std::sync::LazyLock::new(Default::default);

/// Relevé de la minute dans `ssr_source_daily` (jour UTC) : nombre, relevés sous les seuils,
/// sommes et maximums des RMS.
/// `n_compared` : satellites comparés au combiné. Une source de poids 0 (Ginan observatrice)
/// n'est jamais « utilisée » mais bien comparée : c'est pour elle que ce relevé existe (audit du
/// 8/11 : `n_used` l'écartait toujours). Sans satellite commun, les RMS valent 0 : écartés aussi.
async fn store_daily(pool: &PgPool, id: i64, rms: &[f64; 4], n_compared: usize) {
    if n_compared == 0 || !rms.iter().all(|v| v.is_finite()) {
        return;
    }
    let minute = horodate::Horodate::now().timestamp() / 60;
    {
        let mut last = DAILY_LAST.recover();
        if last.get(&id) == Some(&minute) {
            return;
        }
        last.insert(id, minute);
    }
    let ok = compare_ok(rms) as i32;
    let v: Vec<f64> = rms.to_vec();
    let res = sqlx::query(
        "INSERT INTO ssr_source_daily (source_id, day, samples, ok_samples, rms_sum, rms_max, updated_at)
         VALUES ($1, (now() AT TIME ZONE 'UTC')::date, 1, $2, $3, $3, now())
         ON CONFLICT (source_id, day) DO UPDATE SET
            samples = ssr_source_daily.samples + 1,
            ok_samples = ssr_source_daily.ok_samples + EXCLUDED.ok_samples,
            rms_sum = ARRAY(SELECT a + b FROM unnest(ssr_source_daily.rms_sum, EXCLUDED.rms_sum) AS t(a, b)),
            rms_max = ARRAY(SELECT greatest(a, b) FROM unnest(ssr_source_daily.rms_max, EXCLUDED.rms_max) AS t(a, b)),
            updated_at = now()",
    )
    .bind(id)
    .bind(ok)
    .bind(&v)
    .execute(pool)
    .await;
    if let Err(e) = res {
        tracing::warn!("relevé quotidien de la source {id} : {e}");
    }
}

/// Derniers jours de comparaison d'une source au combiné (du plus récent au plus ancien).
pub async fn daily_comparison(
    pool: &PgPool,
    days: i32,
) -> sqlx::Result<Vec<(i64, serde_json::Value)>> {
    sqlx::query_as(
        "SELECT source_id, json_build_object('day', day, 'samples', samples, 'ok_samples', ok_samples,
                'rms_mean', ARRAY(SELECT x / greatest(samples, 1) FROM unnest(rms_sum) AS x), 'rms_max', rms_max)
           FROM ssr_source_daily
          WHERE day > (now() AT TIME ZONE 'UTC')::date - $1
          ORDER BY source_id, day DESC",
    )
    .bind(days)
    .fetch_all(pool)
    .await
}

pub async fn store_source_comparison(
    pool: &PgPool,
    id: i64,
    clock_offset: &[(gnss_engine::sat::Sys, f64)],
    rms: &[f64; 4],
    n_used: usize,
    n_rejected: usize,
    n_compared: usize,
) {
    store_daily(pool, id, rms, n_compared).await;
    let offsets: Vec<serde_json::Value> = clock_offset
        .iter()
        .map(|(s, v)| serde_json::json!({"sys": format!("{s:?}"), "m": v}))
        .collect();
    let _ = sqlx::query(
        "UPDATE ssr_source_state SET clock_offset = $2, rms = $3, n_used = $4, n_rejected = $5 WHERE source_id = $1",
    )
    .bind(id)
    .bind(serde_json::json!(offsets))
    .bind(serde_json::json!(rms))
    .bind(n_used as i32)
    .bind(n_rejected as i32)
    .execute(pool)
    .await;
}

/// État du combiné.
#[derive(Debug, Clone, Default, Serialize)]
pub struct CombinedState {
    pub n_sats: usize,
    pub n_providers: usize,
    pub n_eph: usize,
    pub spread_orbit_m: f64,
    pub spread_clock_m: f64,
    pub messages_sent: u64,
    pub bytes_sent: u64,
    pub iod_ssr: u8,
    pub sats: Vec<serde_json::Value>,
    /// Champ atmosphérique régional publié (None : désactivé ou sans base).
    pub atmo: Option<serde_json::Value>,
}

pub async fn set_state(
    pool: &PgPool,
    status: &str,
    detail: Option<&str>,
    st: Option<&CombinedState>,
) {
    // La ligne existe depuis le premier démarrage (db::bootstrap) ; sans état combiné, les
    // compteurs sont conservés.
    let _ = sqlx::query(
        "UPDATE ssr_state SET
            since = CASE WHEN status = $1 THEN since ELSE now() END,
            status = $1, detail = $2, updated_at = now(),
            last_combined_at = CASE WHEN $3 THEN now() ELSE last_combined_at END,
            n_sats = COALESCE($4, n_sats), n_providers = COALESCE($5, n_providers), n_eph = COALESCE($6, n_eph),
            spread_orbit_m = COALESCE($7, spread_orbit_m), spread_clock_m = COALESCE($8, spread_clock_m),
            messages_sent = COALESCE($9, messages_sent), bytes_sent = COALESCE($10, bytes_sent),
            iod_ssr = COALESCE($11, iod_ssr), sats = COALESCE($12, sats), atmo = COALESCE($13, atmo)
          WHERE id = 1",
    )
    .bind(status)
    .bind(detail)
    .bind(st.is_some())
    .bind(st.map(|s| s.n_sats as i32))
    .bind(st.map(|s| s.n_providers as i32))
    .bind(st.map(|s| s.n_eph as i32))
    .bind(st.map(|s| s.spread_orbit_m))
    .bind(st.map(|s| s.spread_clock_m))
    .bind(st.map(|s| s.messages_sent as i64))
    .bind(st.map(|s| s.bytes_sent as i64))
    .bind(st.map(|s| s.iod_ssr as i32))
    .bind(st.map(|s| serde_json::json!(s.sats)))
    .bind(st.and_then(|s| s.atmo.clone()))
    .execute(pool)
    .await
    .map_err(|e| tracing::warn!("état SSR : {e}"));
}

/// Atmosphère des bases (lignes `base_atmo` fraîches), prête pour `gnss_engine::atmo::fit`.
pub async fn fresh_station_atmo(
    pool: &PgPool,
    max_age_s: f64,
) -> anyhow::Result<Vec<gnss_engine::atmo::StationAtmo>> {
    use gnss_engine::atmo::{SlantIono, StationAtmo};
    use gnss_engine::models::Geodetic;
    use gnss_engine::time::Epoch;
    type Row = (String, f64, f64, f64, f64, f64, f64, f64, serde_json::Value);
    let rows: Vec<Row> = sqlx::query_as(
        "SELECT mountpoint, t_gps_s, lat, lon, h, zhd, zwd, zwd_sigma, slants FROM base_atmo
          WHERE at > now() - make_interval(secs => $1) ORDER BY mountpoint",
    )
    .bind(max_age_s)
    .fetch_all(pool)
    .await?;
    Ok(rows
        .into_iter()
        .map(
            |(mp, t, lat, lon, h, zhd, zwd, zwd_sigma, slants)| StationAtmo {
                station: mp,
                pos: Geodetic {
                    lat: lat.to_radians(),
                    lon: lon.to_radians(),
                    h,
                },
                t: Epoch::new(t.floor() as i64, t.fract()),
                zhd,
                zwd,
                zwd_sigma,
                slants: serde_json::from_value::<Vec<SlantIono>>(slants).unwrap_or_default(),
            },
        )
        .collect())
}

/// Marque les sources retenues pour la combinaison (bascule).
pub async fn set_active(pool: &PgPool, active_ids: &[i64]) {
    let _ = sqlx::query("UPDATE ssr_source_state SET active = (source_id = ANY($1))")
        .bind(active_ids)
        .execute(pool)
        .await;
}

/// Comptes NTRIP externes réservés à d'autres machines (`SSR_RESERVED_ACCOUNTS`, séparés par des
/// virgules ou des espaces) : `utilisateur` (tout caster) ou `utilisateur@hôte`. Un compte des
/// casters IGS/EUREF n'accepte en général qu'une connexion : une seconde coupe la première, comme
/// le 2/11 où le hub a interrompu le PPP-SSR de la campagne du poste d’essai (60 h perdues).
pub fn reserved_accounts() -> Vec<String> {
    std::env::var("SSR_RESERVED_ACCOUNTS")
        .unwrap_or_default()
        .split(|c: char| c == ',' || c.is_whitespace())
        .map(|s| s.trim().to_ascii_lowercase())
        .filter(|s| !s.is_empty())
        .collect()
}

/// `user` est-il réservé pour le caster `host` ?
pub fn is_reserved_account(user: &str, host: &str, reserved: &[String]) -> bool {
    let user = user.trim().to_ascii_lowercase();
    let host = host.trim().to_ascii_lowercase();
    !user.is_empty()
        && reserved.iter().any(|r| match r.split_once('@') {
            Some((u, h)) => u == user && (h == host || host.ends_with(&format!(".{h}"))),
            None => *r == user,
        })
}

#[cfg(test)]
mod reserved_tests {
    use super::*;

    #[test]
    fn comptes_reserves() {
        let r = vec!["basegnss".to_string(), "club@euref-ip.net".to_string()];
        assert!(is_reserved_account("BaseGNSS", "products.igs-ip.net", &r));
        assert!(is_reserved_account("club", "euref-ip.net", &r));
        assert!(!is_reserved_account("club", "products.igs-ip.net", &r));
        assert!(!is_reserved_account("hub", "products.igs-ip.net", &r));
        assert!(!is_reserved_account("", "x", &r));
    }
}

#[cfg(test)]
mod compare_tests {
    use super::*;

    /// Seuils d'« écarts faibles » d'une source au combiné (radial 5 cm ; le reste 10 cm).
    #[test]
    fn ecarts_faibles() {
        assert!(compare_ok(&[0.03, 0.08, 0.05, 0.09]));
        assert!(compare_ok(&[-0.05, 0.10, 0.10, -0.10]));
        assert!(!compare_ok(&[0.06, 0.01, 0.01, 0.01]));
        assert!(!compare_ok(&[0.01, 0.01, 0.01, 0.2]));
        assert!(!compare_ok(&[f64::NAN, 0.0, 0.0, 0.0]));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cfg(orbit: Option<&str>) -> SsrConfig {
        SsrConfig {
            enabled: true,
            output_mountpoint: "SSR".into(),
            output_password: String::new(),
            update_interval_s: 5.0,
            max_clock_dev_m: 0.3,
            max_orbit_dev_m: 0.3,
            min_providers: 1,
            phase_bias_from: None,
            provider_id: 0,
            solution_id: 0,
            ppp_mountpoint: None,
            ppp_interval_s: 1.0,
            ppp_log_interval_s: 60.0,
            ppp_offset_warn_m: 0.1,
            ppp_ar: false,
            atmo_enabled: false,
            ppp_iono_constraint: false,
            eph_enabled: false,
            eph_mountpoint: "EPH".into(),
            ginan_enabled: true,
            ginan_mountpoint: "GINAN".into(),
            ginan_orbit_mountpoint: orbit.map(str::to_string),
        }
    }

    fn src(name: &str, host: Option<&str>, mp: &str) -> SsrSource {
        SsrSource {
            id: 1,
            name: name.into(),
            kind: "ssr".into(),
            host: host.map(str::to_string),
            port: None,
            mountpoint: mp.into(),
            auth_env: None,
            username: None,
            password: None,
            weight: 1.0,
            enabled: true,
            failover_group: None,
            priority: 0,
            tls: false,
        }
    }

    /// P-09 : seule une variable SSR_AUTH_… est lue ; une autre (DATABASE_URL…) ne l'est jamais,
    /// même dans une ancienne ligne de la base.
    #[test]
    fn variable_d_identifiants_prefixee() {
        assert!(AUTH_ENV_NAME_OK("SSR_AUTH_IGS"));
        assert!(AUTH_ENV_NAME_OK("SSR_AUTH_club_2"));
        for v in [
            "",
            "SSR_AUTH_",
            "DATABASE_URL",
            "JWT_SECRET",
            "ssr_auth_igs",
            "SSR_AUTH_A-B",
            "SSR_AUTH_É",
            "XSSR_AUTH_A",
        ] {
            assert!(!AUTH_ENV_NAME_OK(v), "{v}");
        }
        // Variables propres à cet essai (aucune autre ne les lit).
        std::env::set_var("SSR_AUTH_ESSAI_P09", "club:secret");
        std::env::set_var("ESSAI_P09_HORS_PREFIXE", "base:motdepasse");
        let mut s = src("igs", Some("products.igs-ip.net"), "SSRA00IGS0");
        s.auth_env = Some(" SSR_AUTH_ESSAI_P09 ".into());
        assert_eq!(s.auth_present(), Some(true));
        assert_eq!(s.effective_username().as_deref(), Some("club"));
        s.auth_env = Some("ESSAI_P09_HORS_PREFIXE".into());
        assert_eq!(s.auth_present(), Some(false));
        assert_eq!(s.effective_username(), None);
        s.auth_env = None;
        assert_eq!(s.auth_present(), None);
    }

    #[test]
    fn ginan_en_echo_par_point_de_montage() {
        // Orbites de départ = sortie combinée (NULL avec combinaison active, ou désignée).
        for c in [cfg(None), cfg(Some("SSR"))] {
            assert!(c.ginan_echo(&src("ginan", None, "GINAN")));
            // Renommée : toujours reconnue par son point de montage local.
            assert!(c.ginan_echo(&src("autre-nom", Some(" "), "GINAN")));
            // Même nom de point de montage sur un caster externe : pas Ginan.
            assert!(!c.ginan_echo(&src("cnes", Some("ppp.example"), "GINAN")));
            assert!(!c.ginan_echo(&src("cnes", None, "CLK93")));
        }
        // Autres orbites, ou aucune : Ginan peut être mêlé.
        assert!(!cfg(Some("CLK93")).ginan_echo(&src("ginan", None, "GINAN")));
        assert!(!cfg(Some("")).ginan_echo(&src("ginan", None, "GINAN")));
        let mut off = cfg(None);
        off.enabled = false;
        assert!(!off.ginan_echo(&src("ginan", None, "GINAN")));
    }
}
