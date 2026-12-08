//! Relais transformateur : lit un mountpoint, applique ses règles trame par trame et republie
//! le résultat comme source sous le mountpoint cible. Le caster n'est jamais modifié.
//!
//! Option par relais `coordinate_transformation` (désactivée par défaut) : ajoute les messages
//! RTCM de transformation 1021/1026 (+1023 avec la grille de géoïde `RTCM_TRANSFO_GEOIDE`, fichier
//! MGRD ou texte `lat lon N`). Voir `docs/rtcm-transformation.md`.
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use gnss_codec::time::now_unix_ms;
use gnss_codec::Framer;
use gnss_engine::frames::rtcm::{GrilleGeoide, GrilleReguliere};
use rtkc_hub::alerts::{self, Level};
use rtkc_hub::config::{self, Config};
use rtkc_hub::transform::{Rules, TransfoBase, Transformer};
use rtkc_hub::{db, streams};
use sqlx::PgPool;
use std::collections::HashMap;
use std::sync::Arc;
use std::time::Duration;
use tokio::task::JoinHandle;

#[derive(sqlx::FromRow, Clone, PartialEq)]
struct Rule {
    id: i64,
    source_mount: String,
    target_mount: String,
    rules: serde_json::Value,
    target_password: String,
}

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    config::init_tracing();
    let cfg = Arc::new(Config::from_env()?);
    let pool = db::connect(&cfg.database_url, 3).await?;
    rtkc_hub::reports::spawn_writer(pool.clone(), "gnss-transform");
    loop {
        if sqlx::query("SELECT 1 FROM transform_rules LIMIT 1")
            .execute(&pool)
            .await
            .is_ok()
        {
            break;
        }
        tokio::time::sleep(Duration::from_secs(5)).await;
    }
    let geoid = geoid_grid();
    let mut tasks: HashMap<i64, (Rule, JoinHandle<()>)> = HashMap::new();
    let mut tick = tokio::time::interval(Duration::from_secs(15));
    loop {
        tick.tick().await;
        let wanted: Vec<Rule> = match sqlx::query_as("SELECT id, source_mount, target_mount, rules, target_password FROM transform_rules WHERE enabled")
            .fetch_all(&pool)
            .await
        {
            Ok(v) => v,
            Err(e) => {
                tracing::warn!("lecture des règles : {e}");
                continue;
            }
        };
        let wanted: HashMap<i64, Rule> = wanted.into_iter().map(|r| (r.id, r)).collect();
        tasks.retain(|id, (r, h)| {
            let keep = wanted.get(id) == Some(r) && !h.is_finished();
            if !keep {
                h.abort();
            }
            keep
        });
        for (id, r) in wanted {
            if tasks.contains_key(&id) {
                continue;
            }
            tracing::info!("relais {} → {}", r.source_mount, r.target_mount);
            let h = tokio::spawn(relay(pool.clone(), cfg.clone(), r.clone(), geoid.clone()));
            tasks.insert(id, (r, h));
        }
    }
}

/// Grille du géoïde pour les altitudes NGF (1023), lue une fois au démarrage.
fn geoid_grid() -> Option<Arc<dyn GrilleGeoide>> {
    let path = std::env::var("RTCM_TRANSFO_GEOIDE").ok()?;
    match GrilleReguliere::charger(std::path::Path::new(&path)) {
        Ok(g) => {
            tracing::info!("grille du géoïde {path} chargée");
            Some(Arc::new(g))
        }
        Err(e) => {
            tracing::warn!("grille du géoïde {path} illisible : {e}");
            None
        }
    }
}

async fn status(pool: &PgPool, id: i64, s: &str) {
    let _ = sqlx::query("UPDATE transform_rules SET status = $2, status_at = now() WHERE id = $1")
        .bind(id)
        .bind(s)
        .execute(pool)
        .await;
}

async fn relay(pool: PgPool, cfg: Arc<Config>, r: Rule, geoid: Option<Arc<dyn GrilleGeoide>>) {
    let rules: Rules = match serde_json::from_value(r.rules.clone()) {
        Ok(v) => v,
        Err(e) => {
            status(&pool, r.id, &format!("règles invalides : {e}")).await;
            return;
        }
    };
    let key = format!("transform:{}", r.target_mount);
    let mut backoff = Duration::from_secs(2);
    loop {
        let row = sqlx::query_as::<_, (Option<f64>, Option<f64>, Option<f64>, Option<String>)>(
            "SELECT ref_x, ref_y, ref_z, ref_frame FROM bases WHERE mountpoint = $1",
        )
        .bind(&r.source_mount)
        .fetch_optional(&pool)
        .await
        .ok()
        .flatten();
        let reference: Option<[f64; 3]> = row.as_ref().and_then(|&(x, y, z, _)| Some([x?, y?, z?]));
        let needs_reference =
            rules.position_from_reference || rules.coordinate_transformation.is_some();
        if needs_reference && reference.is_none() {
            status(
                &pool,
                r.id,
                "en attente : la base source n'a pas encore de position de référence",
            )
            .await;
            tokio::time::sleep(Duration::from_secs(15)).await;
            continue;
        }
        let mut transformer = Transformer::new(rules.clone(), reference);
        if let Some([x, y, z]) = reference {
            let llh = gnss_codec::geo::ecef_to_llh(gnss_codec::geo::Ecef { x, y, z });
            let base = TransfoBase {
                // Repère des coordonnées déclarées de la base (NULL : repère du réseau).
                frame: rtkc_hub::ppp::frame_of(row.as_ref().and_then(|r| r.3.as_deref())),
                lat: llh.lat,
                lon: llh.lon,
                geoid: geoid.clone(),
            };
            transformer = match transformer.with_transformation(&base) {
                Ok(t) => {
                    if let Some(ecart) = t.ecart_grille_m() {
                        // Géométrie de la grille du 1023 non tranchée : erreur d'altitude
                        // possible de l'ordre de cet écart (voir docs/rtcm-transformation.md).
                        let niveau = if ecart > 0.02 { "à vérifier" } else { "ok" };
                        tracing::info!(
                            "relais {} : grille du 1023, écart crête à crête de −N {:.3} m ({niveau})",
                            r.target_mount,
                            ecart
                        );
                    }
                    t
                }
                Err(e) => {
                    status(
                        &pool,
                        r.id,
                        &format!("transformation RTCM impossible : {e}"),
                    )
                    .await;
                    tokio::time::sleep(Duration::from_secs(60)).await;
                    continue;
                }
            };
        }
        match run(&pool, &cfg, &r, transformer).await {
            Ok(()) => {}
            Err(e) => {
                tracing::warn!("relais {} : {e:#}", r.target_mount);
                status(&pool, r.id, &format!("erreur : {e}")).await;
                alerts::raise(
                    &pool,
                    &key,
                    Level::Warning,
                    "relais",
                    Some(&r.target_mount),
                    &format!("relais interrompu : {e}"),
                    None,
                )
                .await;
            }
        }
        tokio::time::sleep(rtkc_hub::streams::jitter(backoff)).await;
        backoff = (backoff * 2).min(Duration::from_secs(60));
    }
}

async fn run(pool: &PgPool, cfg: &Config, r: &Rule, mut t: Transformer) -> anyhow::Result<()> {
    let src_ep = streams::endpoint_for(pool, cfg, &r.source_mount)
        .await
        .map_err(|e| anyhow::anyhow!("{e}"))?;
    let mut input =
        ntrip::Client::connect(&src_ep, &r.source_mount, ntrip::Version::V2, None).await?;
    let dst_ep = ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port)
        .with_auth("hub", r.target_password.clone())
        .internal();
    let mut output = ntrip::Source::connect(&dst_ep, &r.target_mount, ntrip::Version::V2).await?;
    status(pool, r.id, "actif").await;
    alerts::resolve(pool, &format!("transform:{}", r.target_mount)).await;
    let mut framer = Framer::new();
    let mut buf = vec![0u8; 16 * 1024];
    let mut last_status = now_unix_ms();
    loop {
        let n = tokio::time::timeout(
            Duration::from_secs(cfg.silent_after_s.max(10) as u64),
            input.read(&mut buf),
        )
        .await
        .map_err(|_| anyhow::anyhow!("source muette"))??;
        if n == 0 {
            anyhow::bail!("fin du flux source");
        }
        framer.push(&buf[..n]);
        let now = now_unix_ms();
        let mut out = Vec::with_capacity(n + 64);
        for f in framer.drain_frames() {
            if let Some(b) = t.apply(&f, now) {
                out.extend_from_slice(&b);
            }
        }
        match t.transformation_frames(now) {
            Ok(b) => out.extend_from_slice(&b),
            // Paramètres hors des champs RTCM : signalé, le flux continue sans eux.
            Err(e) => tracing::warn!("relais {} : transformation RTCM : {e}", r.target_mount),
        }
        if !out.is_empty() {
            output.send(&out).await?;
        }
        if now - last_status > 60_000 {
            last_status = now;
            status(
                pool,
                r.id,
                &format!(
                    "actif — {} trames relayées, {} filtrées, {} réécrites, {} jeux de transformation",
                    t.passed, t.dropped, t.rewritten, t.transfo_sent
                ),
            )
            .await;
        }
    }
}
