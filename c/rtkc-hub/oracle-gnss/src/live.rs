//! Commandes live_* de l'oracle (étape 8 de la migration, docs/migration-c/inventaire.md) : le
//! VRAI service `gnss-ppp live` de `crates/hub/src/bin/gnss_ppp.rs` et la boucle des levés de
//! `crates/hub/src/survey.rs`.
//!
//! Les fonctions privées (follow, run, ssr_reader, StreamHub, stream_reader, rtk_follow, record,
//! process) sont appelées sans changement ; seuls les corps des trois boucles (`live`,
//! `rtk_supervisor`, `survey::run`) sont recopiés, un tour par commande (live_boucle.rs et
//! leve.rs). Exécuteur à plusieurs fils, comme le service (`heavy` = block_in_place) : les tâches
//! lancées tournent entre les commandes, pendant que le banc livre les flux.

use crate::leve::cli::boucle;
use crate::leve::survey;
use crate::{fix_now, hz};
use rtkc_hub::config::Config;
use serde_json::Value;
use std::cell::RefCell;

struct Service {
    rt: tokio::runtime::Runtime,
    l: boucle::Live,
    s: survey::Leve,
}

thread_local! {
    static SERVICE: RefCell<Option<Service>> = const { RefCell::new(None) };
}

fn set_envs(j: &Value) -> Option<()> {
    if let Some(env) = j["env"].as_object() {
        for (k, v) in env {
            crate::set_env(k, crate::opt_s(v)?.as_deref());
        }
    }
    Some(())
}

/// Début d'un scénario : variables d'environnement données, Config::from_env, réserve de 5
/// connexions, boucles neuves (ANTEX chargé comme `live`).
pub(crate) fn debut(j: &Value) -> Option<String> {
    set_envs(j)?;
    fin();
    let rt = tokio::runtime::Builder::new_multi_thread()
        .worker_threads(4)
        .enable_all()
        .build()
        .ok()?;
    let cfg = std::sync::Arc::new(Config::from_env().ok()?);
    let pool = rt
        .block_on(rtkc_hub::db::connect(&cfg.database_url, 5))
        .ok()?;
    let l = boucle::Live::new(pool.clone(), cfg.clone());
    let s = survey::Leve::new(pool, cfg);
    SERVICE.with(|sv| *sv.borrow_mut() = Some(Service { rt, l, s }));
    Some("ok".into())
}

/// Fin d'un scénario : tâches arrêtées, réserve fermée.
pub(crate) fn fin() -> String {
    SERVICE.with(|sv| {
        if let Some(mut x) = sv.borrow_mut().take() {
            boucle::arreter(&mut x.l);
            survey::arreter(&mut x.s);
            let pool = x.l.pool();
            let noms: Vec<String> = x.rt.block_on(async {
                tokio::time::sleep(std::time::Duration::from_millis(50)).await;
                let noms = sqlx::query_scalar("SELECT mountpoint FROM bases")
                    .fetch_all(&pool)
                    .await
                    .unwrap_or_default();
                pool.close().await;
                noms
            });
            x.rt.shutdown_timeout(std::time::Duration::from_secs(5));
            // Le dépôt des branches du couplage est un `static` du programme : en service, un
            // processus = un `live` ; ici, un scénario = un `live` (comme `mh_live_new` du C).
            boucle::oublier_hybride(&noms);
        }
    });
    fix_now(None);
    "ok".into()
}

/// Une suite d'opérations : heure (fixe l'heure), ppp, rtk, leve (un tour de chaque boucle),
/// etat (état en mémoire).
pub(crate) fn phase(j: &Value) -> Option<String> {
    let ops = j["ops"].as_array()?.clone();
    SERVICE.with(|sv| {
        let mut g = sv.borrow_mut();
        let x = g.as_mut()?;
        let mut out = Vec::new();
        for op in &ops {
            let r: Option<String> = match op["op"].as_str()? {
                "heure" => {
                    fix_now(Some(op["ms"].as_i64()?));
                    Some("ok".into())
                }
                "ppp" => {
                    x.rt.block_on(boucle::pas_ppp(&mut x.l));
                    Some("ok".into())
                }
                "rtk" => {
                    x.rt.block_on(boucle::pas_rtk(&mut x.l));
                    Some("ok".into())
                }
                "leve" => {
                    x.rt.block_on(survey::pas_leve(&mut x.s));
                    Some("ok".into())
                }
                "etat" => Some(format!(
                    "ok {} # leves {}",
                    boucle::vue(&x.l),
                    survey::vue(&x.s)
                )),
                _ => None,
            };
            out.push(hz(r.unwrap_or_else(|| "skip".into()).as_bytes()));
        }
        Some(format!("ok {}", out.join(" ")))
    })
}
