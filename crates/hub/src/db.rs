//! Accès PostgreSQL : connexion avec reprise, migrations, initialisation du premier démarrage.

use crate::config::Config;
use sqlx::postgres::{PgPool, PgPoolOptions};
use std::time::Duration;

pub static MIGRATOR: sqlx::migrate::Migrator = sqlx::migrate!("../../c/rtkc-hub/migrations");

/// Connexion avec reprise (la base peut démarrer après le service).
pub async fn connect(url: &str, max_conn: u32) -> anyhow::Result<PgPool> {
    let mut delay = Duration::from_secs(1);
    for attempt in 1..=30 {
        match PgPoolOptions::new()
            .max_connections(max_conn)
            .acquire_timeout(Duration::from_secs(10))
            .connect(url)
            .await
        {
            Ok(pool) => return Ok(pool),
            Err(e) => {
                tracing::warn!("base injoignable (tentative {attempt}/30) : {e}");
                tokio::time::sleep(delay).await;
                delay = (delay * 2).min(Duration::from_secs(10));
            }
        }
    }
    anyhow::bail!("base de données injoignable après 30 tentatives")
}

pub async fn migrate(pool: &PgPool) -> anyhow::Result<()> {
    MIGRATOR.run(pool).await?;
    Ok(())
}

/// Premier démarrage : compte admin, banc par défaut. Idempotent.
pub async fn bootstrap(pool: &PgPool, cfg: &Config) -> anyhow::Result<()> {
    let admins: i64 = sqlx::query_scalar("SELECT count(*) FROM users WHERE role = 'admin'")
        .fetch_one(pool)
        .await?;
    if admins == 0 {
        let (password, generated) = match &cfg.admin_password {
            Some(p) => (p.clone(), false),
            None => (crate::auth::random_token(20), true),
        };
        let hash = crate::auth::hash_password(&password)?;
        sqlx::query(
            "INSERT INTO users (username, password_hash, role) VALUES ('admin', $1, 'admin')",
        )
        .bind(hash)
        .execute(pool)
        .await?;
        if generated {
            // Affiché une seule fois, sur la sortie d'erreur du conteneur, jamais par les traces
            // (elles sont aussi gardées en base, document 15). Perdu : `hubctl reset-password admin`.
            eprintln!(
                "compte « admin » créé ; mot de passe généré, affiché une seule fois : {password}\n(à changer dans « Mon compte » ; oublié : docker compose exec backoffice hubctl reset-password admin)"
            );
            tracing::warn!("compte « admin » créé avec un mot de passe généré (affiché une fois sur la sortie du conteneur)");
        } else {
            tracing::info!("compte « admin » créé avec ADMIN_PASSWORD");
        }
    }

    if let Some(bench) = &cfg.bench_name {
        sqlx::query(
            "INSERT INTO benches (name, description) VALUES ($1, $2) ON CONFLICT (name) DO NOTHING",
        )
        .bind(bench)
        .bind("Récepteurs sur une même antenne (base de référence nulle)")
        .execute(pool)
        .await?;
        // Mountpoints déclarés : visibles via le proxy du caster.
        for m in &cfg.bench_mounts_declared {
            sqlx::query(
                "INSERT INTO bases (mountpoint, origin, bench, qc_enabled) VALUES ($1, 'proxy', $2, true)
                 ON CONFLICT (mountpoint) DO UPDATE SET bench = EXCLUDED.bench, qc_enabled = true",
            )
            .bind(m)
            .bind(bench)
            .execute(pool)
            .await?;
        }
        // Non déclarés : lus directement sur le caster amont.
        for m in &cfg.bench_mounts_hidden {
            sqlx::query(
                "INSERT INTO bases (mountpoint, origin, bench, qc_enabled, remote_host, remote_port)
                 VALUES ($1, 'remote', $2, true, $3, $4)
                 ON CONFLICT (mountpoint) DO UPDATE SET bench = EXCLUDED.bench, qc_enabled = true",
            )
            .bind(m)
            .bind(bench)
            .bind(&cfg.upstream_host)
            .bind(cfg.upstream_port as i32)
            .execute(pool)
            .await?;
        }
    }

    // Configuration SSR (ligne unique) : mot de passe de la source combinée généré ici, comme
    // ceux des relais ; il ne sert qu'entre gnss-ssr et le caster local.
    sqlx::query(
        "INSERT INTO ssr_config (id, output_password, eph_password) VALUES (1, $1, $2) ON CONFLICT (id) DO NOTHING",
    )
    .bind(crate::auth::random_token(16))
    .bind(crate::auth::random_token(16))
    .execute(pool)
    .await?;
    // Flux d'éphémérides (migration 0035) : mot de passe de sa source, généré s'il manque.
    sqlx::query("UPDATE ssr_config SET eph_password = $1 WHERE id = 1 AND eph_password IS NULL")
        .bind(crate::auth::random_token(16))
        .execute(pool)
        .await?;
    // Point de montage de Ginan (migration 0044) : mot de passe de sa source, généré s'il manque.
    sqlx::query(
        "UPDATE ssr_config SET ginan_password = $1 WHERE id = 1 AND ginan_password IS NULL",
    )
    .bind(crate::auth::random_token(16))
    .execute(pool)
    .await?;
    sqlx::query(
        "INSERT INTO ssr_state (id, status) VALUES (1, 'disabled') ON CONFLICT (id) DO NOTHING",
    )
    .execute(pool)
    .await?;
    Ok(())
}

/// Plafond de `ROVER_TRACK_HOURS` (un an) : au-delà, l'addition de la marge débordait côté SQL.
const TRACK_MAX_HOURS: i32 = 24 * 366;

/// Plafond de la rétention envoyée à PostgreSQL (cent ans) : au-delà, rien n'est jamais purgé.
const RETENTION_MAX_DAYS: i64 = 36_500;

/// Jours de rétention envoyés à PostgreSQL pour `days` × `factor`, ou `None` si la rétention n'est
/// pas d'au moins un jour. Une rétention nulle ou négative (`RETENTION_DAYS=0`, lu comme « pas de
/// purge » par analogie avec `HUB_ARCHIVE_DAYS=0`) donnait une date limite dans le futur : tout
/// était effacé à chaque passage. Une valeur énorme débordait en 32 bits (999999999 × 4 devenait
/// négatif), avec le même effet sur les sessions et les alertes.
pub fn retention_interval_days(days: i64, factor: i64) -> Option<i32> {
    if days < 1 || factor < 1 {
        return None;
    }
    i32::try_from(days.saturating_mul(factor).min(RETENTION_MAX_DAYS)).ok()
}

/// Purge des séries temporelles au-delà de la rétention.
pub async fn purge(pool: &PgPool, retention_days: i64) -> anyhow::Result<u64> {
    let mut n = 0;
    // Traces GGA des rovers (vie privée, contrat des rovers R10) : gardées ROVER_TRACK_HOURS heures
    // (24 par défaut) pour la modération de l'équipe, puis effacées.
    let track_h: i32 = std::env::var("ROVER_TRACK_HOURS")
        .ok()
        .and_then(|v| v.parse().ok())
        .unwrap_or(24);
    n += sqlx::query("DELETE FROM gga_points WHERE at < now() - make_interval(hours => $1)")
        .bind(track_h.clamp(1, TRACK_MAX_HOURS))
        .execute(pool)
        .await?
        .rows_affected();
    // Clés d'idempotence des stations : 7 jours (au moins 24 h annoncées).
    n +=
        sqlx::query("DELETE FROM station_idempotency WHERE created_at < now() - interval '7 days'")
            .execute(pool)
            .await?
            .rows_affected();
    // Le reste dépend de la rétention générale : refusé si elle n'est pas valable (les traces
    // GGA ci-dessus, elles, sont toujours effacées).
    let (Some(days), Some(days_long)) = (
        retention_interval_days(retention_days, 1),
        retention_interval_days(retention_days, 4),
    ) else {
        anyhow::bail!(
            "RETENTION_DAYS={retention_days} : au moins 1 jour attendu, séries et sessions non purgées"
        );
    };
    for (table, col) in [
        ("stream_qc", "at"),
        ("error_reports", "last_at"),
        ("traffic", "minute"),
        ("telemetry", "at"),
        ("base_ppp", "at"),
        ("base_rtk", "at"),
        ("base_hybrid", "at"),
        ("base_network_history", "at"),
        ("stream_sky", "at"),
        ("host_metrics", "at"),
        ("station_events", "at"),
        ("service_probe_results", "at"),
    ] {
        let q = format!("DELETE FROM {table} WHERE {col} < now() - make_interval(days => $1)");
        n += sqlx::query(sqlx::AssertSqlSafe(q))
            .bind(days)
            .execute(pool)
            .await?
            .rows_affected();
    }
    // Sessions des rovers (clients) : rétention générale (R10, 30 jours par défaut). Sessions des
    // sources et alertes closes : rétention 4× plus longue (historique d'exploitation).
    n += sqlx::query(
        "DELETE FROM sessions WHERE kind = 'client' AND ended_at < now() - make_interval(days => $1)",
    )
    .bind(days)
    .execute(pool)
    .await?
    .rows_affected();
    n += sqlx::query("DELETE FROM sessions WHERE ended_at < now() - make_interval(days => $1)")
        .bind(days_long)
        .execute(pool)
        .await?
        .rows_affected();
    n += sqlx::query("DELETE FROM alerts WHERE resolved_at < now() - make_interval(days => $1)")
        .bind(days_long)
        .execute(pool)
        .await?
        .rows_affected();
    n += sqlx::query("DELETE FROM rover_flags WHERE closed_at < now() - make_interval(days => $1)")
        .bind(days_long)
        .execute(pool)
        .await?
        .rows_affected();
    Ok(n)
}

/// Vérification automatique de la vie privée des rovers (R10), après chaque purge : aucune GGA
/// au-delà de `ROVER_TRACK_HOURS` (+ 2 h de marge), aucune session de rover terminée avec une
/// position plus fine que 0,1°, ni plus vieille que la rétention. Rend la liste des écarts.
pub async fn privacy_check(pool: &PgPool, retention_days: i64) -> anyhow::Result<Vec<String>> {
    let Some(days) = retention_interval_days(retention_days, 1) else {
        return Ok(vec![format!(
            "RETENTION_DAYS={retention_days} invalide (au moins 1 jour) : purge suspendue"
        )]);
    };
    let track_h: i32 = std::env::var("ROVER_TRACK_HOURS")
        .ok()
        .and_then(|v| v.parse().ok())
        .unwrap_or(24);
    let (gga, fine, old): (i64, i64, i64) = sqlx::query_as(
        "SELECT (SELECT count(*) FROM gga_points WHERE at < now() - make_interval(hours => $1 + 2)),
                (SELECT count(*) FROM sessions WHERE kind = 'client' AND ended_at IS NOT NULL AND lat IS NOT NULL
                    AND (lat <> round(lat::numeric, 1)::float8 OR lon <> round(lon::numeric, 1)::float8)),
                (SELECT count(*) FROM sessions WHERE kind = 'client'
                    AND ended_at < now() - make_interval(days => $2 + 1))",
    )
    .bind(track_h.clamp(1, TRACK_MAX_HOURS))
    .bind(days)
    .fetch_one(pool)
    .await?;
    let mut v = Vec::new();
    if gga > 0 {
        v.push(format!("{gga} GGA de rover gardées au-delà de {track_h} h"));
    }
    if fine > 0 {
        v.push(format!(
            "{fine} sessions de rover terminées avec une position plus fine que 0,1°"
        ));
    }
    if old > 0 {
        v.push(format!(
            "{old} sessions de rover gardées au-delà de {retention_days} jours"
        ));
    }
    Ok(v)
}

#[cfg(test)]
mod tests {
    use super::retention_interval_days;

    #[test]
    fn retention_jamais_nulle_ni_debordee() {
        assert_eq!(retention_interval_days(30, 1), Some(30));
        assert_eq!(retention_interval_days(30, 4), Some(120));
        // Nulle ou négative : pas de purge (la date limite serait dans le futur).
        assert_eq!(retention_interval_days(0, 1), None);
        assert_eq!(retention_interval_days(-5, 4), None);
        // Énorme : plafonnée, jamais négative après conversion en 32 bits.
        assert_eq!(retention_interval_days(999_999_999, 4), Some(36_500));
        assert_eq!(retention_interval_days(i64::MAX, 4), Some(36_500));
        assert_eq!(retention_interval_days(5_000_000_000, 1), Some(36_500));
    }
}
