//! Commandes survey_* de l'oracle (étape 6 de la migration, docs/migration-c/inventaire.md) : le
//! VRAI code de `crates/hub/src/survey.rs` et de `crates/hub/src/bin/gnss_ppp.rs`.
//!
//! build.rs recopie les deux fichiers dans OUT_DIR (voir son en-tête : les URL des produits y
//! pointent vers le miroir local http://127.0.0.1:18573/<hôte>/…). Le module `survey` inclut
//! survey.rs tel quel et ajoute des fonctions d'appel à ses fonctions privées (fetch,
//! manual_products, assemble) ; le module `cli` inclut gnss_ppp.rs, dont l'oracle lance le vrai
//! `main` quand il est appelé comme `gnss-ppp` (`hub-gnss-oracle post …`, `… survey …`) : c'est
//! aussi ce que fait `survey::compute`, qui relance le programme courant pour `post`.

use serde_json::{json, Value};

pub(crate) mod survey {
    include!(concat!(env!("OUT_DIR"), "/survey.rs"));

    pub(crate) fn fetch_once(url: &str, dest: &str) -> Result<bool, String> {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .map_err(|e| e.to_string())?;
        rt.block_on(async {
            let http = reqwest::Client::builder()
                .timeout(Duration::from_secs(300))
                .user_agent("RtkcHub-survey")
                .build()
                .map_err(|e| e.to_string())?;
            fetch(&http, url, Path::new(dest)).await
        })
    }

    pub(crate) fn find(days: &[Day], final_only: bool) -> Result<Option<Products>, String> {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .map_err(|e| e.to_string())?;
        rt.block_on(find_products(days, final_only))
    }

    pub(crate) fn manual(d: &str, days: &[Day]) -> Option<Products> {
        manual_products(Path::new(d), days)
    }

    pub(crate) fn assemble_of(sum: &Value, j: &SurveyInput, p: &Products) -> Option<Value> {
        assemble(sum, j, p)
    }

    pub(crate) fn fill_of(d: &Day) -> Vec<String> {
        let mut v = Vec::new();
        for f in FAMILIES {
            for tpl in f.orbit.iter().chain(f.clock).chain(f.bias) {
                v.push(d.fill(tpl));
            }
        }
        v
    }

    pub(crate) fn family_names() -> Vec<(&'static str, &'static str)> {
        FAMILIES.iter().map(|f| (f.name, f.kind)).collect()
    }

    /// État de la boucle de `run` (levés en cours d'enregistrement), gardé d'une commande à
    /// l'autre.
    pub(crate) struct Leve {
        pool: PgPool,
        cfg: std::sync::Arc<Config>,
        recorders: HashMap<i64, JoinHandle<()>>,
    }

    impl Leve {
        pub(crate) fn new(pool: PgPool, cfg: std::sync::Arc<Config>) -> Self {
            Leve {
                pool,
                cfg,
                recorders: HashMap::new(),
            }
        }
    }

    /// Enregistrements arrêtés.
    pub(crate) fn arreter(b: &mut Leve) {
        for (_, h) in b.recorders.drain() {
            h.abort();
        }
    }

    /// Un tour de la boucle de `run` (30 s) : corps recopié mot pour mot, `continue` devenu
    /// `return`.
    pub(crate) async fn pas_leve(b: &mut Leve) {
        let Leve {
            pool,
            cfg,
            recorders,
        } = b;
        let pool = pool.clone();
        let jobs: Vec<Job> = match sqlx::query_as(
            "SELECT id, mountpoint, starts_at, ends_at, status, file, antenna, arp_height_m, products
               FROM abs_surveys
              WHERE status = 'recording'
                 OR (status IN ('waiting_products', 'done') AND next_try_at IS NOT NULL AND next_try_at <= now())
              ORDER BY id",
        )
        .fetch_all(&pool)
        .await
        {
            Ok(v) => v,
            Err(e) => {
                tracing::debug!("levés : {e}");
                return;
            }
        };
        recorders.retain(|_, h| !h.is_finished());
        for j in jobs {
            if j.status == "recording" {
                recorders
                    .entry(j.id)
                    .or_insert_with(|| tokio::spawn(record(pool.clone(), cfg.clone(), j.clone())));
                continue;
            }
            // Produits puis calcul, un levé à la fois.
            if let Err(e) = process(&pool, &j).await {
                tracing::warn!("levé {} ({}) : {e}", j.id, j.mountpoint);
                let _ = sqlx::query(
                    "UPDATE abs_surveys SET status = 'failed', detail = $2, next_try_at = NULL, updated_at = now() WHERE id = $1",
                )
                .bind(j.id)
                .bind(e)
                .execute(&pool)
                .await;
            }
        }
    }

    /// Levés en cours d'enregistrement (identifiants triés).
    pub(crate) fn vue(b: &Leve) -> String {
        let mut v: Vec<i64> = b.recorders.keys().copied().collect();
        v.sort();
        if v.is_empty() {
            "-".into()
        } else {
            v.iter().map(|x| x.to_string()).collect::<Vec<_>>().join(",")
        }
    }
}

pub(crate) mod cli {
    include!(concat!(env!("OUT_DIR"), "/gnss_ppp.rs"));

    /// Boucles de `live` et de `rtk_supervisor`, tour par tour (étape 8, src/live.rs).
    pub(crate) mod boucle {
        use super::*;
        include!("live_boucle.rs");
    }

    /// Le vrai `main` de gnss-ppp ; une erreur s'affiche comme le fait Rust pour un `main` qui rend
    /// `Err` (« Error: {e:?} », code 1).
    pub(crate) fn lancer() -> ! {
        match main() {
            Ok(()) => std::process::exit(0),
            Err(e) => {
                eprintln!("Error: {e:?}");
                std::process::exit(1)
            }
        }
    }
}

fn hd(v: &Value) -> Option<horodate::Horodate> {
    horodate::Horodate::from_timestamp(v[0].as_i64()?, u32::try_from(v[1].as_u64()?).ok()?)
}

fn paths(v: &[std::path::PathBuf]) -> Value {
    json!(v
        .iter()
        .map(|p| p.to_string_lossy().to_string())
        .collect::<Vec<_>>())
}

fn products_json(p: &survey::Products) -> Value {
    json!({"family": p.family, "kind": p.kind, "sp3": paths(&p.sp3), "clk": paths(&p.clk), "bia": paths(&p.bia)})
}

/// `{"a":[s,ns],"b":[s,ns]}` : jours couverts, chacun avec toutes les URL de ses familles, et le
/// jour de `a` (Day::of).
pub(crate) fn days(j: &Value) -> Option<String> {
    let a = hd(&j["a"])?;
    let ds = survey::days(a, hd(&j["b"])?);
    let d = survey::Day::of(a);
    let v: Vec<Value> = ds
        .iter()
        .map(|d| json!({"year": d.year, "doy": d.doy, "week": d.week, "urls": survey::fill_of(d)}))
        .collect();
    Some(
        json!({"days": v, "families": survey::family_names(), "of_a": [d.year, d.doy, d.week]})
            .to_string(),
    )
}

/// `{"url":…,"dest":…}`.
pub(crate) fn fetch(j: &Value) -> Option<String> {
    Some(
        match survey::fetch_once(j["url"].as_str()?, j["dest"].as_str()?) {
            Ok(b) => json!({"ok": b}),
            Err(e) => json!({"err": e}),
        }
        .to_string(),
    )
}

fn days_of(j: &Value) -> Option<Vec<survey::Day>> {
    Some(survey::days(hd(&j["a"])?, hd(&j["b"])?))
}

/// `{"dir":…,"a":…,"b":…,"final_only":…}` : SURVEY_DIR puis find_products.
pub(crate) fn find(j: &Value) -> Option<String> {
    crate::set_env("SURVEY_DIR", j["dir"].as_str());
    crate::set_env("SURVEY_DOWNLOAD", j["download"].as_str());
    let ds = days_of(j)?;
    Some(
        match survey::find(&ds, j["final_only"].as_bool()?) {
            Ok(Some(p)) => products_json(&p),
            Ok(None) => Value::Null,
            Err(e) => json!({"err": e}),
        }
        .to_string(),
    )
}

/// `{"dir":…,"a":…,"b":…}` : manual_products.
pub(crate) fn manual(j: &Value) -> Option<String> {
    let ds = days_of(j)?;
    Some(
        match survey::manual(j["dir"].as_str()?, &ds) {
            Some(p) => products_json(&p),
            None => Value::Null,
        }
        .to_string(),
    )
}

/// `{"sum":…,"a":…,"b":…,"antenna":…,"arp":bits|null,"kind":…,"family":…,"bia":n}` : assemble.
pub(crate) fn assemble(j: &Value) -> Option<String> {
    let inp = survey::SurveyInput {
        tag: "x".into(),
        source: vec![],
        starts_at: hd(&j["a"])?,
        ends_at: hd(&j["b"])?,
        antenna: crate::opt_s(&j["antenna"])?,
        arp_height_m: crate::f64_of(&j["arp"])?,
    };
    let kind: &'static str = if j["kind"].as_str()? == "rapid" {
        "rapid"
    } else {
        "final"
    };
    let p = survey::Products {
        family: "famille d'essai",
        kind,
        sp3: vec![],
        clk: vec![],
        bia: (0..j["bia"].as_u64()?)
            .map(|i| format!("b{i}").into())
            .collect(),
    };
    Some(match survey::assemble_of(&j["sum"], &inp, &p) {
        Some(v) => v.to_string(),
        None => "null".into(),
    })
}

/// Le simulateur gnss-sim (jeux d'essai de `post` et `survey` : `hub-gnss-oracle gnss-sim files …`).
pub(crate) mod sim {
    include!(concat!(env!("OUT_DIR"), "/gnss_sim.rs"));

    /// Le vrai `main` de gnss-sim, arguments décalés d'un cran (`gnss-sim` retiré).
    pub(crate) fn lancer() -> ! {
        match main() {
            Ok(()) => std::process::exit(0),
            Err(e) => {
                eprintln!("Error: {e:?}");
                std::process::exit(1)
            }
        }
    }
}
