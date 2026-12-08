//! Levé absolu d'une base : enregistrement de son flux (24 h par défaut), téléchargement des
//! produits IGS précis (orbites, horloges, biais), PPP statique en post-traitement, puis expression
//! du résultat en ITRF2020 (époque de la mesure) et en ETRF2000 (RGF93 v2b), pour l'ARP, le
//! repère au sol (si la hauteur d'ARP est connue) et le centre de phase L1.
//!
//! Tourne dans le service `gnss-ppp live`. Le résultat reste dans la base de données du hub :
//! il n'est ni journalisé ni envoyé ailleurs.
//!
//! Produits : finaux d'abord (≈ 2 semaines après), sinon rapides (≈ le lendemain) ; un levé
//! calculé avec les rapides est recalculé automatiquement quand les finaux paraissent.

use crate::config::Config;
use crate::streams;
use gnss_engine::frames::RefFrame;
use gnss_engine::models::{add, Geodetic, V3};
use gnss_engine::time::Epoch;
use serde_json::{json, Value};
use sqlx::PgPool;
use std::collections::HashMap;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::Duration;
use tokio::task::JoinHandle;

/// Dossier des enregistrements et des produits (`SURVEY_DIR`).
pub fn dir() -> PathBuf {
    PathBuf::from(std::env::var("SURVEY_DIR").unwrap_or_else(|_| "/var/lib/hub/surveys".into()))
}

/// Jeu de produits d'un centre d'analyse pour un jour : modèles d'URL (`{yyyy}`, `{ddd}`,
/// `{wwww}`), essayés aussi avec `.gz`.
struct Family {
    name: &'static str,
    kind: &'static str,
    orbit: &'static [&'static str],
    clock: &'static [&'static str],
    bias: &'static [&'static str],
}

const FAMILIES: &[Family] = &[
    Family {
        name: "CODE final",
        kind: "final",
        orbit: &["https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_05M_ORB.SP3"],
        clock: &[
            "https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_30S_CLK.CLK",
            "https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_05S_CLK.CLK",
        ],
        bias: &["https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_01D_OSB.BIA"],
    },
    Family {
        name: "IGS final (IGN)",
        kind: "final",
        orbit: &["https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_15M_ORB.SP3"],
        clock: &["https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_30S_CLK.CLK"],
        bias: &[],
    },
    Family {
        name: "IGS final (BKG)",
        kind: "final",
        orbit: &["https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_15M_ORB.SP3"],
        clock: &["https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_30S_CLK.CLK"],
        bias: &[],
    },
    Family {
        name: "CODE rapide",
        kind: "rapid",
        orbit: &["https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_05M_ORB.SP3"],
        clock: &[
            "https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_30S_CLK.CLK",
            "https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_05S_CLK.CLK",
        ],
        bias: &["https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_01D_OSB.BIA"],
    },
    Family {
        name: "IGS rapide (IGN)",
        kind: "rapid",
        orbit: &["https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_15M_ORB.SP3"],
        clock: &["https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_05M_CLK.CLK"],
        bias: &[],
    },
    Family {
        name: "IGS rapide (BKG)",
        kind: "rapid",
        orbit: &["https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_15M_ORB.SP3"],
        clock: &["https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_05M_CLK.CLK"],
        bias: &[],
    },
];

/// Jour civil UTC : année, jour de l'année, semaine GPS de son début.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Day {
    pub year: i32,
    pub doy: u32,
    pub week: i64,
}

impl Day {
    pub fn of(t: horodate::Horodate) -> Day {
        Day::of_date(t.date())
    }

    /// Jour civil `d` : la semaine GPS est celle de son minuit UTC.
    fn of_date(d: horodate::Date) -> Day {
        let midnight = d.midnight().assume_utc().unix_timestamp();
        let e = Epoch::from_unix_utc(midnight as f64);
        Day {
            year: d.year(),
            doy: u32::from(d.ordinal()),
            week: e.to_gps().0,
        }
    }

    fn fill(&self, tpl: &str) -> String {
        tpl.replace("{yyyy}", &format!("{:04}", self.year))
            .replace("{ddd}", &format!("{:03}", self.doy))
            .replace("{wwww}", &format!("{:04}", self.week))
    }
}

/// Jours UTC couverts par [a, b].
pub fn days(a: horodate::Horodate, b: horodate::Horodate) -> Vec<Day> {
    let mut out = Vec::new();
    let mut d = a.date();
    while d <= b.date() {
        out.push(Day::of_date(d));
        let Some(next) = d.next_day() else {
            break;
        };
        d = next;
    }
    out
}

/// Télécharge `url` (ou `url.gz`, décompressé) dans `dest` ; vrai si obtenu.
async fn fetch(http: &reqwest::Client, url: &str, dest: &Path) -> Result<bool, String> {
    if dest.exists() {
        return Ok(true);
    }
    for (u, gz) in [(format!("{url}.gz"), true), (url.to_string(), false)] {
        let r = match http.get(&u).send().await {
            Ok(r) => r,
            Err(e) => {
                tracing::debug!("levé : {u} : {}", e.without_url());
                continue;
            }
        };
        if !r.status().is_success() {
            continue;
        }
        let body = r.bytes().await.map_err(|e| e.without_url().to_string())?;
        let data = if gz || body.starts_with(&[0x1f, 0x8b]) {
            let mut out = Vec::new();
            use std::io::Read;
            flate2::read::MultiGzDecoder::new(&body[..])
                .read_to_end(&mut out)
                .map_err(|e| format!("{u} : décompression : {e}"))?;
            out
        } else {
            body.to_vec()
        };
        // Une page d'erreur HTML servie en 200 n'est pas un produit.
        if data.len() < 200 || data.starts_with(b"<") {
            continue;
        }
        let tmp = dest.with_extension("part");
        std::fs::write(&tmp, &data).map_err(|e| e.to_string())?;
        std::fs::rename(&tmp, dest).map_err(|e| e.to_string())?;
        tracing::info!("levé : produit {}", dest.display());
        return Ok(true);
    }
    Ok(false)
}

/// Produits obtenus pour tous les jours : fichiers et nom du jeu.
pub struct Products {
    pub family: &'static str,
    pub kind: &'static str,
    pub sp3: Vec<PathBuf>,
    pub clk: Vec<PathBuf>,
    pub bia: Vec<PathBuf>,
}

/// Premier jeu complet (orbites et horloges de chaque jour), finaux avant rapides.
pub async fn find_products(
    days: &[Day],
    want_final_only: bool,
) -> Result<Option<Products>, String> {
    let pdir = dir().join("products");
    std::fs::create_dir_all(&pdir).map_err(|e| e.to_string())?;
    let http = reqwest::Client::builder()
        .timeout(Duration::from_secs(300))
        .user_agent("RtkcHub-survey")
        .build()
        .map_err(|e| e.to_string())?;
    // Dépôt manuel (`products/manuel/`, n'importe quel centre d'analyse) : prioritaire, pour les
    // installations sans accès aux serveurs de produits ou pour un essai.
    if let Some(p) = manual_products(&pdir.join("manuel"), days) {
        return Ok(Some(p));
    }
    if std::env::var("SURVEY_DOWNLOAD").is_ok_and(|v| v == "0") {
        return Ok(None);
    }
    'fam: for f in FAMILIES {
        if want_final_only && f.kind != "final" {
            continue;
        }
        let mut p = Products {
            family: f.name,
            kind: f.kind,
            sp3: vec![],
            clk: vec![],
            bia: vec![],
        };
        for d in days {
            for (list, out, required) in [
                (f.orbit, &mut p.sp3, true),
                (f.clock, &mut p.clk, true),
                (f.bias, &mut p.bia, false),
            ] {
                let mut got = false;
                for tpl in list {
                    let url = d.fill(tpl);
                    let name = url.rsplit('/').next().unwrap_or("produit");
                    let dest = pdir.join(name);
                    if fetch(&http, &url, &dest).await? {
                        out.push(dest);
                        got = true;
                        break;
                    }
                }
                if required && !got {
                    continue 'fam;
                }
            }
        }
        return Ok(Some(p));
    }
    Ok(None)
}

/// Produits déposés à la main : pour chaque jour, un `*{yyyy}{ddd}*ORB.SP3` et un `*CLK.CLK`
/// (biais `*.BIA` facultatifs), décompressés.
fn manual_products(d: &Path, days: &[Day]) -> Option<Products> {
    let names: Vec<PathBuf> = std::fs::read_dir(d)
        .ok()?
        .flatten()
        .map(|e| e.path())
        .collect();
    let mut p = Products {
        family: "dépôt manuel",
        kind: "final",
        sp3: vec![],
        clk: vec![],
        bia: vec![],
    };
    for day in days {
        let tag = format!("{:04}{:03}", day.year, day.doy);
        let pick = |suffix: &str| {
            let mut v: Vec<&PathBuf> = names
                .iter()
                .filter(|f| {
                    let n = f
                        .file_name()
                        .map(|n| n.to_string_lossy().to_ascii_uppercase())
                        .unwrap_or_default();
                    n.contains(&tag) && n.ends_with(suffix)
                })
                .collect();
            v.sort();
            v.first().map(|f| (*f).clone())
        };
        p.sp3.push(pick("ORB.SP3")?);
        p.clk.push(pick("CLK.CLK")?);
        if let Some(b) = pick(".BIA") {
            p.bia.push(b);
        }
    }
    Some(p)
}

#[derive(sqlx::FromRow, Clone, Debug)]
struct Job {
    id: i64,
    mountpoint: String,
    starts_at: horodate::Horodate,
    ends_at: horodate::Horodate,
    status: String,
    file: Option<String>,
    antenna: Option<String>,
    arp_height_m: Option<f64>,
    products: Option<String>,
}

async fn set(pool: &PgPool, id: i64, status: &str, detail: Option<&str>) {
    let _ = sqlx::query(
        "UPDATE abs_surveys SET status = $2, detail = $3, updated_at = now() WHERE id = $1",
    )
    .bind(id)
    .bind(status)
    .bind(detail)
    .execute(pool)
    .await;
}

/// Boucle du service : enregistrements en cours, produits et calculs.
pub async fn run(pool: PgPool, cfg: std::sync::Arc<Config>) {
    let mut recorders: HashMap<i64, JoinHandle<()>> = HashMap::new();
    let mut tick = tokio::time::interval(Duration::from_secs(30));
    loop {
        tick.tick().await;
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
                continue;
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
}

/// Enregistre le flux jusqu'à `ends_at` (reconnexion automatique, ajout au fichier).
async fn record(pool: PgPool, cfg: std::sync::Arc<Config>, j: Job) {
    let path = dir().join(format!("leve-{}-{}.rtcm", j.id, j.mountpoint));
    if let Err(e) = std::fs::create_dir_all(dir()) {
        set(
            &pool,
            j.id,
            "failed",
            Some(&format!("dossier {} : {e}", dir().display())),
        )
        .await;
        return;
    }
    let _ = sqlx::query("UPDATE abs_surveys SET file = $2 WHERE id = $1")
        .bind(j.id)
        .bind(path.to_string_lossy().to_string())
        .execute(&pool)
        .await;
    let mut backoff = Duration::from_secs(2);
    loop {
        let left = std::time::Duration::try_from(j.ends_at - horodate::Horodate::now())
            .unwrap_or_default();
        if left.is_zero() {
            break;
        }
        // Annulé entre-temps ?
        let st: Option<String> = sqlx::query_scalar("SELECT status FROM abs_surveys WHERE id = $1")
            .bind(j.id)
            .fetch_optional(&pool)
            .await
            .ok()
            .flatten();
        if st.as_deref() != Some("recording") {
            return;
        }
        let res: anyhow::Result<()> = async {
            let ep = streams::endpoint_for(&pool, &cfg, &j.mountpoint)
                .await
                .map_err(|e| anyhow::anyhow!("{e}"))?;
            let mut client =
                ntrip::Client::connect(&ep, &j.mountpoint, ntrip::Version::V2, None).await?;
            backoff = Duration::from_secs(2);
            let mut f = std::io::BufWriter::new(
                std::fs::OpenOptions::new().create(true).append(true).open(&path)?,
            );
            let mut buf = vec![0u8; 16 * 1024];
            let mut since_update = 0u64;
            let mut last_update = std::time::Instant::now();
            loop {
                let left = std::time::Duration::try_from(j.ends_at - horodate::Horodate::now())
                    .unwrap_or_default();
                if left.is_zero() {
                    f.flush()?;
                    return Ok(());
                }
                let n = match tokio::time::timeout(
                    left.min(Duration::from_secs(60)),
                    client.read(&mut buf),
                )
                .await
                {
                    Ok(Ok(0)) => anyhow::bail!("fin de flux"),
                    Ok(Ok(n)) => n,
                    Ok(Err(e)) => return Err(e.into()),
                    Err(_) => anyhow::bail!("flux muet depuis 60 s"),
                };
                f.write_all(&buf[..n])?;
                since_update += n as u64;
                if last_update.elapsed() >= Duration::from_secs(30) {
                    f.flush()?;
                    let _ = sqlx::query(
                        "UPDATE abs_surveys SET bytes = bytes + $2, detail = NULL, updated_at = now()
                          WHERE id = $1 AND status = 'recording'",
                    )
                    .bind(j.id)
                    .bind(since_update as i64)
                    .execute(&pool)
                    .await;
                    since_update = 0;
                    last_update = std::time::Instant::now();
                }
            }
        }
        .await;
        if let Err(e) = res {
            let _ = sqlx::query(
                "UPDATE abs_surveys SET detail = $2, updated_at = now() WHERE id = $1 AND status = 'recording'",
            )
            .bind(j.id)
            .bind(format!("enregistrement interrompu ({e}), reprise"))
            .execute(&pool)
            .await;
            tokio::time::sleep(crate::streams::jitter(backoff)).await;
            backoff = (backoff * 2).min(Duration::from_secs(60));
        }
    }
    let size = std::fs::metadata(&path).map(|m| m.len()).unwrap_or(0) as i64;
    let _ = sqlx::query(
        "UPDATE abs_surveys SET status = 'waiting_products', bytes = $2, next_try_at = now(),
                detail = 'enregistrement terminé : en attente des produits IGS', updated_at = now()
          WHERE id = $1 AND status = 'recording'",
    )
    .bind(j.id)
    .bind(size)
    .execute(&pool)
    .await;
}

/// Cherche les produits ; s'ils sont là, calcule.
async fn process(pool: &PgPool, j: &Job) -> Result<(), String> {
    let file = j
        .file
        .clone()
        .filter(|f| Path::new(f).exists())
        .ok_or("enregistrement introuvable")?;
    let ds = days(j.starts_at, j.ends_at);
    // Déjà calculé avec les rapides : seuls les finaux justifient un nouveau calcul.
    let final_only = j.status == "done" && j.products.as_deref() == Some("rapid");
    let p = find_products(&ds, final_only).await?;
    let Some(p) = p else {
        let (detail, retry) = if final_only {
            (
                "produits finaux pas encore publiés (résultat rapide affiché)",
                12,
            )
        } else {
            (
                "produits IGS du jour pas encore publiés (rapides : environ un jour après)",
                1,
            )
        };
        let _ = sqlx::query(
            "UPDATE abs_surveys SET detail = $2, next_try_at = now() + make_interval(hours => $3), updated_at = now()
              WHERE id = $1",
        )
        .bind(j.id)
        .bind(if final_only { None } else { Some(detail) })
        .bind(retry)
        .execute(pool)
        .await;
        if final_only {
            tracing::debug!("levé {} : {detail}", j.id);
        } else {
            set(pool, j.id, "waiting_products", Some(detail)).await;
        }
        return Ok(());
    };
    if !final_only {
        set(
            pool,
            j.id,
            "computing",
            Some(&format!("calcul PPP statique ({})", p.family)),
        )
        .await;
    }
    let inp = SurveyInput {
        tag: j.id.to_string(),
        source: vec![
            "--rtcm".into(),
            file,
            "--near".into(),
            format!("{}", j.starts_at.timestamp()),
        ],
        starts_at: j.starts_at,
        ends_at: j.ends_at,
        antenna: j.antenna.clone(),
        arp_height_m: j.arp_height_m,
    };
    let (result, primary) = compute(&inp, &p).await?;
    let doc_solutions = primary["solutions"].as_i64().unwrap_or(0);
    let next: Option<horodate::Horodate> =
        (p.kind == "rapid").then(|| j.ends_at + horodate::Duration::days(13));
    sqlx::query(
        "UPDATE abs_surveys SET status = 'done', detail = NULL, products = $2, product_files = $3,
                result = $4, computed_at = now(), next_try_at = $5, epochs = $6, updated_at = now()
          WHERE id = $1",
    )
    .bind(j.id)
    .bind(p.kind)
    .bind(json!({
        "family": p.family,
        "files": p.sp3.iter().chain(&p.clk).chain(&p.bia)
            .filter_map(|f| f.file_name().map(|n| n.to_string_lossy().to_string())).collect::<Vec<_>>(),
    }))
    .bind(&result)
    .bind(next)
    .bind(doc_solutions)
    .execute(pool)
    .await
    .map_err(|e| e.to_string())?;
    tracing::info!("levé {} ({}) calculé ({})", j.id, j.mountpoint, p.family);
    Ok(())
}

/// Entrée d'un levé : enregistrement RTCM (`--rtcm f --near t`) ou RINEX (`--obs f [--nav f]`),
/// période couverte, antenne réelle et hauteur d'ARP.
#[derive(Debug, Clone)]
pub struct SurveyInput {
    /// Étiquette des fichiers temporaires.
    pub tag: String,
    /// Arguments de `gnss-ppp post` qui désignent les observations.
    pub source: Vec<String>,
    pub starts_at: horodate::Horodate,
    pub ends_at: horodate::Horodate,
    pub antenna: Option<String>,
    pub arp_height_m: Option<f64>,
}

/// Calcul d'un levé avec un jeu de produits : deux PPP statiques (GPS + Galileo, GPS seul),
/// résultat dans les repères ITRF2020 et ETRF2000. Rend le résultat et le résumé principal.
pub async fn compute(inp: &SurveyInput, p: &Products) -> Result<(Value, Value), String> {
    let mut base: Vec<String> = vec!["post".into()];
    base.extend(inp.source.iter().cloned());
    base.extend([
        "--mode".into(),
        "static".into(),
        "--decimate".into(),
        "30".into(),
        "--quiet".into(),
    ]);
    for (flag, list) in [("--sp3", &p.sp3), ("--clk", &p.clk), ("--bia", &p.bia)] {
        for f in list {
            base.push(flag.into());
            base.push(f.to_string_lossy().to_string());
        }
    }
    for a in antex_files() {
        base.push("--atx".into());
        base.push(a.to_string_lossy().to_string());
    }
    if let Some(a) = inp.antenna.as_deref().filter(|a| !a.trim().is_empty()) {
        if !is_null_antenna(a) {
            base.push("--antenna".into());
            base.push(a.trim().to_string());
        }
    }
    if let Some(h) = inp.arp_height_m {
        base.push("--arp-height".into());
        base.push(format!("{h}"));
    }
    // Deux calculs : GPS + Galileo, et GPS seul. Une antenne calibrée sur L1/L2 seulement n'a pas
    // de modèle pour E5a (1176 MHz) : le calcul GPS seul est alors la référence, et l'écart entre
    // les deux mesure ce que coûte l'emprunt de la bande voisine.
    let ge = run_post(&inp.tag, "G,E", &base).await?;
    let g = run_post(&inp.tag, "G", &base).await?;
    let pco = ge["antenna"]["pco_neu"].as_object();
    let band5 = pco.is_some_and(|m| m.contains_key("G5") || m.contains_key("E5"));
    let gps_only = pco.is_some() && !band5;
    let primary = if gps_only { &g } else { &ge };
    let mut result = assemble(primary, inp, p).ok_or("calcul sans solution")?;
    let pos = |sm: &Value| -> Option<V3> {
        let l = &sm["last"];
        Some([l["x"].as_f64()?, l["y"].as_f64()?, l["z"].as_f64()?])
    };
    if let (Some(a), Some(b)) = (pos(&ge), pos(&g)) {
        let geo = Geodetic::from_ecef(&b);
        let d = geo.to_enu(&gnss_engine::models::sub(&a, &b));
        result["systems"] = json!(if gps_only { "GPS" } else { "GPS + Galileo" });
        result["check_ge_minus_g_enu"] = json!(d);
        let mut w = Vec::new();
        if gps_only {
            w.push(json!("calibration d'antenne sans L5/E5a : position calculée en GPS seul (L1/L2), Galileo servant de contrôle"));
        }
        if (d[0] * d[0] + d[1] * d[1]).sqrt() > 0.01 || d[2].abs() > 0.02 {
            w.push(json!(format!(
                "écart GPS+Galileo / GPS seul : E {:+.3} N {:+.3} U {:+.3} m (au-delà de 1 cm en plan ou 2 cm en hauteur : à examiner)",
                d[0], d[1], d[2]
            )));
        }
        match result["warnings"].as_array_mut() {
            Some(a) => a.extend(w),
            None => result["warnings"] = Value::Array(w),
        }
    }
    Ok((result, primary.clone()))
}

/// Lance `gnss-ppp post` (ce binaire) pour les constellations `systems` ; rend le résumé.
async fn run_post(tag: &str, systems: &str, base: &[String]) -> Result<Value, String> {
    let _ = std::fs::create_dir_all(dir());
    let out = dir().join(format!("leve-{tag}-{}.json", systems.replace(',', "")));
    let mut args = base.to_vec();
    args.extend([
        "--systems".into(),
        systems.into(),
        "--json".into(),
        out.to_string_lossy().to_string(),
    ]);
    let exe = std::env::current_exe().map_err(|e| e.to_string())?;
    let output = tokio::process::Command::new(exe)
        .args(&args)
        .kill_on_drop(true)
        .output()
        .await
        .map_err(|e| e.to_string())?;
    if !output.status.success() {
        let err = String::from_utf8_lossy(&output.stderr);
        return Err(format!(
            "calcul {systems} en échec : {}",
            err.lines().last().unwrap_or("erreur inconnue")
        ));
    }
    let doc: Value = serde_json::from_slice(&std::fs::read(&out).map_err(|e| e.to_string())?)
        .map_err(|e| e.to_string())?;
    let _ = std::fs::remove_file(&out);
    Ok(doc["summary"].clone())
}

/// Fichiers ANTEX : `PPP_ANTEX` d'abord (antennes satellites), puis les autres `.atx` du dossier.
fn antex_files() -> Vec<PathBuf> {
    let Some(main) = std::env::var("PPP_ANTEX")
        .ok()
        .filter(|p| !p.trim().is_empty())
    else {
        return vec![];
    };
    let main = PathBuf::from(main.trim());
    let mut v = vec![];
    if main.exists() {
        v.push(main.clone());
    }
    if let Some(d) = main.parent() {
        let mut extra: Vec<PathBuf> = std::fs::read_dir(d)
            .into_iter()
            .flatten()
            .flatten()
            .map(|e| e.path())
            .filter(|p| p != &main && p.extension().is_some_and(|x| x.eq_ignore_ascii_case("atx")))
            .collect();
        extra.sort();
        v.extend(extra);
    }
    v
}

/// Nom d'antenne sans modèle (Centipède : ADVNULLANTENNA).
pub fn is_null_antenna(a: &str) -> bool {
    matches!(
        a.split_whitespace()
            .next()
            .unwrap_or("")
            .to_ascii_uppercase()
            .as_str(),
        "" | "ADVNULLANTENNA" | "NONE" | "UNKNOWN"
    )
}

fn v3(v: &Value) -> Option<V3> {
    let a = v.as_array()?;
    Some([
        a.first()?.as_f64()?,
        a.get(1)?.as_f64()?,
        a.get(2)?.as_f64()?,
    ])
}

fn llh(p: &V3) -> Value {
    let g = Geodetic::from_ecef(p);
    json!([g.lat.to_degrees(), g.lon.to_degrees(), g.h])
}

/// Résultat publié : points ITRF2020 et ETRF2000 (RGF93 v2b), qualité, avertissements.
fn assemble(sum: &Value, j: &SurveyInput, p: &Products) -> Option<Value> {
    let last = &sum["last"];
    let static_pos = [
        last["x"].as_f64()?,
        last["y"].as_f64()?,
        last["z"].as_f64()?,
    ];
    let n_sol = sum["solutions"].as_f64().unwrap_or(0.0);
    let n_fix = sum["fixed"].as_f64().unwrap_or(0.0);
    // Ambiguïtés fixées sur l'essentiel de la session : moyenne des solutions fixées ; sinon
    // l'estimation statique finale (flottante), plus robuste qu'une moyenne de quelques fixes.
    let (solution, pos) = match v3(&sum["fixed_mean_ecef"]) {
        Some(m) if n_sol > 0.0 && n_fix / n_sol >= 0.5 => {
            ("fixée (moyenne des solutions fixées)", m)
        }
        _ => ("flottante (estimation statique finale)", static_pos),
    };
    let sigma = [
        last["sigma_e"].as_f64().unwrap_or(f64::NAN),
        last["sigma_n"].as_f64().unwrap_or(f64::NAN),
        last["sigma_u"].as_f64().unwrap_or(f64::NAN),
    ];
    let geo = Geodetic::from_ecef(&pos);
    // Avec une hauteur d'ARP, la solution est le repère au sol ; sinon c'est l'ARP.
    let (marker, arp) = match j.arp_height_m {
        Some(h) => (Some(pos), add(&pos, &geo.from_enu(&[0.0, 0.0, h]))),
        None => (None, pos),
    };
    let mut warnings: Vec<String> = Vec::new();
    // Centre de phase L1 (GPS) : ARP + PCO (N, E, U → E, N, U).
    let pco_l1 = v3(&sum["antenna"]["pco_neu"]["G1"]);
    let l1 = pco_l1.map(|n| add(&arp, &geo.from_enu(&[n[1], n[0], n[2]])));
    match (&sum["antenna"]["name"], j.antenna.as_deref()) {
        (Value::String(_), _) => {}
        (_, Some(a)) if !is_null_antenna(a) => warnings.push(format!(
            "antenne « {a} » absente des fichiers ANTEX : position du centre de phase, hauteur incertaine de plusieurs centimètres"
        )),
        _ => warnings.push(
            "aucun modèle d'antenne (ADVNULLANTENNA) : la position est celle du centre de phase sans ionosphère, pas de l'ARP ; déclarer l'antenne réelle".into(),
        ),
    }
    // Calibration incomplète : la combinaison sans ionosphère (L1/L2, E1/E5a) emprunte alors la
    // bande voisine, et l'écart réel entre centres de phase passe ×1,5 environ dans la hauteur.
    if let Some(pco) = sum["antenna"]["pco_neu"].as_object() {
        let missing: Vec<&str> = ["G1", "G2"]
            .into_iter()
            .filter(|k| !pco.contains_key(*k))
            .collect();
        if !missing.is_empty() {
            warnings.push(format!(
                "calibration d'antenne sans {} : valeurs de la bande voisine utilisées, hauteur incertaine de 1 à 3 cm",
                missing.join(" ni ")
            ));
        }
    }
    if p.kind == "rapid" {
        warnings.push("produits rapides : recalcul automatique avec les produits finaux (environ deux semaines après)".into());
    }
    if p.bia.is_empty() {
        warnings.push("sans biais de phase (OSB) : ambiguïtés flottantes".into());
    }
    let hours = (j.ends_at - j.starts_at).whole_minutes() as f64 / 60.0;
    if hours < 23.0 {
        warnings.push(format!(
            "session de {hours:.1} h : 24 h recommandées pour le centimètre en hauteur"
        ));
    }
    // Époque moyenne de la session.
    let mid = j.starts_at + (j.ends_at - j.starts_at) / 2;
    let t = Epoch::from_unix_utc(mid.timestamp() as f64);
    let year = gnss_engine::frames::decimal_year(t);
    let in_frame = |f: RefFrame, x: &V3| f.from_itrf2020(x, t);
    let pts = |f: RefFrame| {
        json!({
            "arp": in_frame(f, &arp), "arp_llh": llh(&in_frame(f, &arp)),
            "marker": marker.map(|m| in_frame(f, &m)), "marker_llh": marker.map(|m| llh(&in_frame(f, &m))),
            "l1_pc": l1.map(|m| in_frame(f, &m)), "l1_pc_llh": l1.map(|m| llh(&in_frame(f, &m))),
        })
    };
    Some(json!({
        "epoch_year": year,
        "itrf2020": pts(RefFrame::Itrf2020),
        "etrf2000": pts(RefFrame::Etrf2000),
        "sigma_enu": sigma,
        "solution": solution,
        "solutions": n_sol, "fixed": n_fix,
        "products": p.family, "products_kind": p.kind,
        "antenna": sum["antenna"].clone(),
        "arp_height_m": j.arp_height_m,
        "hours": hours,
        "warnings": warnings,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Audit « vu de l'extérieur » (F-13) : un produit téléchargé est lu et décompressé sans
    /// aucune borne. Ici, un serveur local rend 16 Ko de gzip qui deviennent 16 Mio sur le
    /// disque (rapport 1000) ; rien n'empêcherait 16 Mo de devenir 16 Go. Les serveurs de produits
    /// sont en HTTPS et de confiance : le risque est faible, mais la borne manque.
    ///
    /// L'essai décrit l'état actuel ; après correction (taille maximale du corps et du contenu
    /// décompressé), `fetch` doit refuser ce fichier.
    #[tokio::test]
    async fn constat_f13_produit_gzip_decompresse_sans_borne() {
        use std::io::Write;
        use tokio::io::{AsyncReadExt, AsyncWriteExt};
        let mut e = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::best());
        e.write_all(&vec![b'0'; 16 << 20]).unwrap();
        let gz = e.finish().unwrap();
        assert!(gz.len() < 32 * 1024, "{} octets", gz.len());
        let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        tokio::spawn(async move {
            while let Ok((mut s, _)) = listener.accept().await {
                let mut buf = [0u8; 2048];
                let _ = s.read(&mut buf).await;
                let head = format!(
                    "HTTP/1.1 200 OK\r\ncontent-length: {}\r\nconnection: close\r\n\r\n",
                    gz.len()
                );
                let _ = s.write_all(head.as_bytes()).await;
                let _ = s.write_all(&gz).await;
            }
        });
        let dir = tempfile::tempdir().unwrap();
        let dest = dir.path().join("PRODUIT.SP3");
        let http = reqwest::Client::builder().no_proxy().build().unwrap();
        let ok = fetch(&http, &format!("http://{addr}/PRODUIT.SP3"), &dest)
            .await
            .unwrap();
        assert!(ok);
        assert_eq!(std::fs::metadata(&dest).unwrap().len(), 16 << 20);
    }

    #[test]
    fn jours_et_modeles() {
        let a = horodate::Horodate::from_ymd_hms(2026, 11, 2, 15, 0, 0).unwrap();
        let b = a + horodate::Duration::hours(24);
        let d = days(a, b);
        assert_eq!(d.len(), 2);
        assert_eq!((d[0].year, d[0].doy), (2026, 306));
        assert_eq!((d[1].year, d[1].doy), (2026, 307));
        // 2 novembre 2026 : semaine GPS 2443 (dimanche 1er novembre).
        assert_eq!(d[0].week, 2443);
        assert_eq!(
            d[0].fill("x/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_15M_ORB.SP3"),
            "x/2443/IGS0OPSRAP_20263060000_01D_15M_ORB.SP3"
        );
    }

    #[test]
    fn antenne_nulle() {
        assert!(is_null_antenna("ADVNULLANTENNA  NONE"));
        assert!(is_null_antenna(""));
        assert!(!is_null_antenna("ASANT3BCAL01    NONE"));
    }

    #[test]
    fn resultat_assemble() {
        // Point fictif (45° N, 4° E), solution statique flottante, hauteur d'ARP 1,5 m, antenne avec
        // un PCO L1 de 6 cm vers le haut.
        let p = [4506727.331382301, 315141.0745822487, 4487489.830222157];
        let sum = json!({
            "solutions": 2880, "fixed": 0,
            "last": { "x": p[0], "y": p[1], "z": p[2], "sigma_e": 0.004, "sigma_n": 0.005, "sigma_u": 0.012 },
            "antenna": { "name": "TEST", "pco_neu": { "G1": [0.0, 0.0, 0.06] } },
        });
        let a = horodate::Horodate::from_ymd_hms(2026, 11, 2, 0, 0, 0).unwrap();
        let j = SurveyInput {
            tag: "1".into(),
            source: vec![],
            starts_at: a,
            ends_at: a + horodate::Duration::hours(24),
            antenna: Some("TEST".into()),
            arp_height_m: Some(1.5),
        };
        let prod = Products {
            family: "essai",
            kind: "final",
            sp3: vec![],
            clk: vec![],
            bia: vec![],
        };
        let r = assemble(&sum, &j, &prod).unwrap();
        let h = |k: &str| r["itrf2020"][k][2].as_f64().unwrap();
        // Hauteurs : repère (solution), ARP = +1,5 m, centre de phase L1 = +1,56 m.
        assert!(
            (r["itrf2020"]["marker_llh"][2].as_f64().unwrap() + 1.5
                - r["itrf2020"]["arp_llh"][2].as_f64().unwrap())
            .abs()
                < 1e-6
        );
        assert!(
            (r["itrf2020"]["l1_pc_llh"][2].as_f64().unwrap()
                - r["itrf2020"]["arp_llh"][2].as_f64().unwrap()
                - 0.06)
                .abs()
                < 1e-6
        );
        // ETRF2000 : environ un mètre de l'ITRF2020 en 2026.
        let d = ((r["etrf2000"]["arp"][0].as_f64().unwrap()
            - r["itrf2020"]["arp"][0].as_f64().unwrap())
        .powi(2)
            + (r["etrf2000"]["arp"][1].as_f64().unwrap()
                - r["itrf2020"]["arp"][1].as_f64().unwrap())
            .powi(2)
            + (r["etrf2000"]["arp"][2].as_f64().unwrap()
                - r["itrf2020"]["arp"][2].as_f64().unwrap())
            .powi(2))
        .sqrt();
        assert!(d > 0.9 && d < 1.1, "{d}");
        assert_eq!(r["solution"], "flottante (estimation statique finale)");
        assert!(r["warnings"]
            .as_array()
            .unwrap()
            .iter()
            .any(|w| w.as_str().unwrap().contains("OSB")));
        let _ = h;
    }
}
