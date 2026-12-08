//! VBS (station virtuelle) : le hub prépare ce que `vbsd` (millipede-vbs-service) lit, suit ce
//! qu'il sert et l'interroge.
//!
//! - `base_cache.json` : ce que vbsd sait de chaque base avant d'en voir un octet (récepteur,
//!   firmware, antenne, coordonnées, bandes GPS observées, état « live »), généré depuis la base
//!   de données ;
//! - `coordinates.json` : le document de coordonnées de référence (format vbsd §5.2), importé
//!   tel quel ; une base absente du document est ignorée par vbsd ;
//! - `vbsd --decide LAT LON` : la décision de service pour une position, lue par le même code que
//!   le serveur ; le hub ne reproduit aucune règle, il affiche ce que vbsd répond.
//!
//! Les fichiers ne sont réécrits que s'ils changent ; le conteneur vbsd les surveille et envoie
//! SIGHUP à vbsd.

use crate::config::Config;
use gnss_codec::geo::{ecef_to_llh, haversine_km, llh_to_ecef, Ecef, Llh};
use serde::Serialize;
use serde_json::{json, Value};
use sqlx::PgPool;
use std::collections::BTreeSet;
use std::path::Path;

/// Récepteur et firmware lus dans le champ « generator » d'une ligne STR, tel que RTKBase et les
/// casters l'écrivent (`NTRIP RTKBase Unicore_UM980 2.6.3 R4.10Build11833`,
/// `NTRIP SEPT MOSAIC-X5 4.15.1`, `NTRIP TRIMBLE NETR9 5.56,30/SEP/2`).
pub fn receiver_from_generator(gen: &str) -> (String, String) {
    let mut words: Vec<&str> = gen.split_whitespace().collect();
    if words
        .first()
        .is_some_and(|w| w.eq_ignore_ascii_case("ntrip"))
    {
        words.remove(0);
    }
    let rtkbase = words
        .first()
        .is_some_and(|w| w.eq_ignore_ascii_case("rtkbase"));
    if rtkbase {
        words.remove(0);
    }
    if words.is_empty() {
        return (String::new(), String::new());
    }
    if rtkbase {
        // RTKBase : <récepteur> <version RTKBase> <firmware du récepteur>
        let rec = words[0].replace('_', " ").to_ascii_uppercase();
        let fw = words
            .get(2)
            .filter(|w| **w != "?")
            .map(|w| w.to_string())
            .unwrap_or_default();
        return (rec, fw);
    }
    // Autres : les mots jusqu'au premier qui commence par un chiffre forment le récepteur.
    let n = words
        .iter()
        .position(|w| w.chars().next().is_some_and(|c| c.is_ascii_digit()))
        .unwrap_or(words.len());
    let rec = words[..n].join(" ").replace('_', " ").to_ascii_uppercase();
    let fw = words.get(n).map(|w| w.to_string()).unwrap_or_default();
    (rec, fw)
}

/// Famille telle que vbsd la lit (`vbs_policy.c`) : affichage seulement, la décision est la sienne.
pub fn family(rec: &str) -> &'static str {
    let u = rec.to_ascii_uppercase();
    if u.contains("MOSAIC") {
        "MOSAIC"
    } else if u.contains("UM98") || u.contains("UNICORE") {
        "UM980"
    } else if u.contains("F9P") {
        "F9P"
    } else {
        "OTHER"
    }
}

/// Bandes GPS observées (`L1`, `L2`, `L5` du QC) → chiffres `{1,2,5}` du cache.
pub fn gps_band_digits(bands: &[String]) -> String {
    let mut d: BTreeSet<char> = BTreeSet::new();
    for b in bands {
        match b.as_str() {
            "L1" => {
                d.insert('1');
            }
            "L2" => {
                d.insert('2');
            }
            "L5" => {
                d.insert('5');
            }
            _ => {}
        }
    }
    d.into_iter().collect()
}

#[derive(Debug, Clone, Serialize)]
pub struct CacheEntry {
    pub mp: String,
    pub marker: String,
    pub rec: String,
    pub ant: String,
    pub frame: String,
    pub xyz: [f64; 3],
    #[serde(skip_serializing_if = "Option::is_none")]
    pub gps_bands: Option<String>,
    pub fw: String,
    pub live: bool,
}

/// Une base et la raison pour laquelle elle est, ou n'est pas, dans le cache.
#[derive(Debug, Clone, Serialize)]
pub struct BaseView {
    pub mountpoint: String,
    pub origin: String,
    pub state: String,
    pub included: bool,
    /// Vide si incluse ; sinon pourquoi vbsd ne la voit pas.
    pub excluded_because: Vec<String>,
    pub rec: String,
    pub rec_source: &'static str,
    pub family: &'static str,
    pub fw: String,
    pub ant: String,
    pub gps_bands: Option<String>,
    pub live: bool,
    pub trusted: bool,
    pub coord_quality: Option<String>,
    pub coord_frame: Option<String>,
    /// Écart horizontal (m) entre la référence du hub et le document, quand les deux existent.
    pub coord_shift_m: Option<f64>,
    pub xyz_source: &'static str,
    pub bench: Option<String>,
    /// Exclue à la main par un opérateur (`PATCH /bases/{mp}` avec `vbs_excluded`).
    pub vbs_excluded: bool,
    /// Pour le rendu des fichiers seulement : jamais dans les réponses de l'API.
    #[serde(skip)]
    xyz: Option<[f64; 3]>,
    #[serde(skip)]
    identifier: String,
}

#[derive(sqlx::FromRow)]
struct BaseRow {
    mountpoint: String,
    origin: String,
    state: String,
    identifier: String,
    lat: Option<f64>,
    lon: Option<f64>,
    str_line: Option<String>,
    ref_x: Option<f64>,
    ref_y: Option<f64>,
    ref_z: Option<f64>,
    receiver: Option<Value>,
    last_seen_at: Option<horodate::Horodate>,
    bench: Option<String>,
    vbs_excluded: bool,
    is_relay: bool,
    gps_bands: Option<Vec<String>>,
    cx: Option<f64>,
    cy: Option<f64>,
    cz: Option<f64>,
    cframe: Option<String>,
    cquality: Option<String>,
    declared: Option<Value>,
}

/// Les bases vues par vbsd, et celles qu'il ne voit pas avec la raison.
pub async fn bases(pool: &PgPool, cfg: &Config) -> anyhow::Result<Vec<BaseView>> {
    let rows: Vec<BaseRow> = sqlx::query_as(
        "SELECT b.mountpoint, b.origin, b.state, b.identifier, b.lat, b.lon, b.str_line, b.ref_x, b.ref_y, b.ref_z,
                b.receiver, b.last_seen_at, b.bench, b.vbs_excluded,
                EXISTS (SELECT 1 FROM transform_rules t WHERE t.target_mount = b.mountpoint) AS is_relay,
                (SELECT array_agg(DISTINCT x) FROM stream_qc q, jsonb_array_elements_text(q.bands->'G') AS x
                   WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '1 hour') AS gps_bands,
                c.x_m AS cx, c.y_m AS cy, c.z_m AS cz, c.reference_frame AS cframe, c.quality AS cquality,
                (SELECT m.doc FROM station_metadata m WHERE m.mountpoint = b.mountpoint) AS declared
           FROM bases b LEFT JOIN vbs_coordinates c ON c.mountpoint = b.mountpoint
          WHERE b.state <> 'archived' ORDER BY b.mountpoint",
    )
    .fetch_all(pool)
    .await?;
    let bench_reference: Option<&str> = cfg.bench_mounts_declared.first().map(|s| s.as_str());
    let now = horodate::Horodate::now();
    let mut out = Vec::with_capacity(rows.len());
    for r in rows {
        let mut why = Vec::new();
        if r.origin == "remote" {
            why.push("flux lu directement sur un caster externe (non déclaré)".to_string());
        }
        if r.state == "quarantine" {
            why.push("en quarantaine".to_string());
        }
        if r.state == "validation" {
            why.push("en validation".to_string());
        }
        if r.is_relay {
            why.push("relais corrigé (_C) : copie d'une base déjà présente".to_string());
        }
        if r.vbs_excluded {
            why.push("exclue par un opérateur".to_string());
        }
        if let Some(b) = &r.bench {
            if bench_reference.is_some_and(|m| m != r.mountpoint) {
                why.push(format!(
                    "banc {b} : même antenne que {}, seule la première déclarée est servie",
                    bench_reference.unwrap_or("?")
                ));
            }
        }
        if !crate::castercfg::valid_mountpoint(&r.mountpoint) {
            why.push("nom de mountpoint invalide".to_string());
        }
        // Récepteur : 1033 vue par le QC d'abord, puis le récepteur déclaré par la station
        // (document 12, Station de RTK Community), puis le champ « generator » de la sourcetable.
        let (mut rec, mut fw, mut ant, mut rec_source) =
            (String::new(), String::new(), String::new(), "aucun");
        if let Some(info) = &r.receiver {
            rec = info["receiver"].as_str().unwrap_or("").trim().to_string();
            fw = info["firmware"].as_str().unwrap_or("").trim().to_string();
            ant = info["antenna"].as_str().unwrap_or("").trim().to_string();
            if !rec.is_empty() {
                rec_source = "rtcm1033";
            }
        }
        if rec.is_empty() {
            if let Some(d) = r.declared.as_ref().map(|d| &d["receiver"]) {
                let m = d["model"]
                    .as_str()
                    .unwrap_or("")
                    .trim()
                    .to_ascii_uppercase();
                if !m.is_empty() {
                    rec = m;
                    rec_source = "declared";
                    if fw.is_empty() {
                        fw = d["firmware"].as_str().unwrap_or("").trim().to_string();
                    }
                }
            }
        }
        if rec.is_empty() {
            if let Some(g) = r
                .str_line
                .as_deref()
                .and_then(ntrip::parse_str_line)
                .map(|l| l.generator)
            {
                let (gr, gf) = receiver_from_generator(&g);
                if !gr.is_empty() {
                    rec = gr;
                    rec_source = "sourcetable";
                    if fw.is_empty() {
                        fw = gf;
                    }
                }
            }
        }
        // Coordonnées : document de référence, sinon référence du hub, sinon sourcetable.
        let (xyz, xyz_source): (Option<[f64; 3]>, &'static str) = match (r.cx, r.cy, r.cz) {
            (Some(x), Some(y), Some(z)) => (Some([x, y, z]), "document"),
            _ => match (r.ref_x, r.ref_y, r.ref_z) {
                (Some(x), Some(y), Some(z)) => (Some([x, y, z]), "reference"),
                _ => match (r.lat, r.lon) {
                    (Some(lat), Some(lon)) if lat != 0.0 || lon != 0.0 => {
                        let e = llh_to_ecef(Llh { lat, lon, h: 0.0 });
                        (Some([e.x, e.y, e.z]), "sourcetable")
                    }
                    _ => (None, "aucune"),
                },
            },
        };
        if xyz.is_none() {
            why.push("aucune position connue".to_string());
        }
        let coord_shift_m = match ((r.cx, r.cy, r.cz), (r.ref_x, r.ref_y, r.ref_z)) {
            ((Some(x), Some(y), Some(z)), (Some(rx), Some(ry), Some(rz))) => {
                let (e, n, _) = gnss_codec::geo::enu_delta(
                    Ecef {
                        x: rx,
                        y: ry,
                        z: rz,
                    },
                    Ecef { x, y, z },
                );
                Some(((e * e + n * n).sqrt() * 1000.0).round() / 1000.0)
            }
            _ => None,
        };
        let live = r.state != "quarantine"
            && r.last_seen_at
                .is_some_and(|t| (now - t).whole_seconds() <= cfg.vbs.live_after_s);
        let trusted = r.cx.is_some();
        out.push(BaseView {
            mountpoint: r.mountpoint,
            origin: r.origin,
            state: r.state,
            included: why.is_empty() && xyz.is_some(),
            excluded_because: why,
            family: family(&rec),
            rec,
            rec_source,
            fw,
            ant,
            gps_bands: r.gps_bands.as_deref().map(gps_band_digits),
            live,
            trusted,
            coord_quality: r.cquality,
            coord_frame: r.cframe,
            coord_shift_m,
            xyz_source,
            bench: r.bench,
            vbs_excluded: r.vbs_excluded,
            xyz,
            identifier: r.identifier,
        });
    }
    Ok(out)
}

/// Contenu attendu des deux fichiers de vbsd (cache, coordonnées) et la liste des bases incluses.
pub async fn render(
    pool: &PgPool,
    cfg: &Config,
) -> anyhow::Result<(String, String, Vec<BaseView>)> {
    let views = bases(pool, cfg).await?;
    let mut entries = Vec::new();
    let mut sources = serde_json::Map::new();
    type CoordRow = (String, f64, f64, f64, Option<String>, Option<String>);
    let coords: Vec<CoordRow> = sqlx::query_as(
        "SELECT mountpoint, x_m, y_m, z_m, reference_frame, quality FROM vbs_coordinates ORDER BY mountpoint",
    )
    .fetch_all(pool)
    .await?;
    for v in views.iter().filter(|v| v.included) {
        let p = v.xyz.unwrap_or([0.0; 3]);
        entries.push(CacheEntry {
            mp: v.mountpoint.clone(),
            marker: v.identifier.chars().take(60).collect(),
            rec: v.rec.clone(),
            ant: v.ant.clone(),
            frame: v
                .coord_frame
                .clone()
                .unwrap_or_else(|| cfg.vbs.frame.clone()),
            xyz: [round3(p[0]), round3(p[1]), round3(p[2])],
            gps_bands: v.gps_bands.clone().filter(|b| !b.is_empty()),
            fw: v.fw.clone(),
            live: v.live,
        });
    }
    let included: BTreeSet<&str> = views
        .iter()
        .filter(|v| v.included)
        .map(|v| v.mountpoint.as_str())
        .collect();
    for (mp, x, y, z, frame, quality) in coords {
        if !included.contains(mp.as_str()) {
            continue;
        }
        let mut o = serde_json::Map::new();
        o.insert("x_m".into(), json!(x));
        o.insert("y_m".into(), json!(y));
        o.insert("z_m".into(), json!(z));
        if let Some(f) = frame {
            o.insert("reference_frame".into(), json!(f));
        }
        if let Some(q) = quality {
            o.insert("calculation_quality".into(), json!(q));
        }
        sources.insert(mp, Value::Object(o));
    }
    let cache = json!({
        "version": 1,
        "generated": horodate::Horodate::now().format("%Y-%m-%dT%H:%M:%SZ"),
        "generator": "rtkc-hub",
        "bases": entries,
    });
    let coords_doc = json!({ "generated_by": "rtkc-hub", "sources": Value::Object(sources) });
    Ok((
        serde_json::to_string_pretty(&cache)? + "\n",
        serde_json::to_string_pretty(&coords_doc)? + "\n",
        views,
    ))
}

fn round3(v: f64) -> f64 {
    (v * 1000.0).round() / 1000.0
}

/// Même contenu, à la date de génération près.
fn same_but_date(old: &str, new: &str) -> bool {
    let strip = |s: &str| {
        s.lines()
            .filter(|l| !l.trim_start().starts_with("\"generated\""))
            .collect::<Vec<_>>()
            .join("\n")
    };
    strip(old) == strip(new)
}

async fn write_if_changed(path: &Path, content: &str) -> anyhow::Result<bool> {
    if let Ok(old) = tokio::fs::read_to_string(path).await {
        if same_but_date(&old, content) {
            return Ok(false);
        }
    }
    let tmp = path.with_extension("tmp");
    tokio::fs::write(&tmp, content).await?;
    tokio::fs::rename(&tmp, path).await?;
    Ok(true)
}

/// Régénère les fichiers de vbsd s'ils changent. Retourne vrai si l'un a été réécrit (vbsd est
/// alors rechargé par son conteneur).
pub async fn sync(pool: &PgPool, cfg: &Config) -> anyhow::Result<bool> {
    if !cfg.vbs.enabled {
        return Ok(false);
    }
    let (cache, coords, _) = render(pool, cfg).await?;
    tokio::fs::create_dir_all(&cfg.vbs.config_dir).await?;
    let a = write_if_changed(&cfg.vbs.config_dir.join("base_cache.json"), &cache).await?;
    let b = write_if_changed(&cfg.vbs.config_dir.join("coordinates.json"), &coords).await?;
    if a || b {
        tracing::info!("fichiers de vbsd régénérés (cache : {a}, coordonnées : {b})");
    }
    Ok(a || b)
}

/// Import d'un document de coordonnées au format vbsd. Retourne (appliquées, inconnues du hub,
/// refusées pour qualité exploratoire). Les coordonnées ne sont jamais journalisées.
pub async fn import_coordinates(
    pool: &PgPool,
    doc: &Value,
    name: &str,
    by: Option<i64>,
) -> anyhow::Result<(usize, Vec<String>, Vec<String>)> {
    let Some(sources) = doc.get("sources").and_then(|s| s.as_object()) else {
        anyhow::bail!("le document n'a pas d'objet « sources »");
    };
    let known: BTreeSet<String> = sqlx::query_scalar::<_, String>("SELECT mountpoint FROM bases")
        .fetch_all(pool)
        .await?
        .into_iter()
        .collect();
    let (mut applied, mut unknown, mut refused) = (0usize, Vec::new(), Vec::new());
    let mut tx = pool.begin().await?;
    for (mp, m) in sources {
        let (Some(x), Some(y), Some(z)) = (
            m.get("x_m").and_then(Value::as_f64),
            m.get("y_m").and_then(Value::as_f64),
            m.get("z_m").and_then(Value::as_f64),
        ) else {
            refused.push(mp.clone());
            continue;
        };
        let r = (x * x + y * y + z * z).sqrt();
        if !(6_300_000.0..=6_400_000.0).contains(&r) {
            refused.push(mp.clone());
            continue;
        }
        let quality = m.get("calculation_quality").and_then(Value::as_str);
        if quality == Some("EXPLORATORY_GLOBAL_BASELINE") {
            refused.push(mp.clone());
            continue;
        }
        if !known.contains(mp) {
            unknown.push(mp.clone());
        }
        sqlx::query(
            "INSERT INTO vbs_coordinates (mountpoint, x_m, y_m, z_m, reference_frame, quality, document, imported_at, imported_by)
             VALUES ($1, $2, $3, $4, $5, $6, $7, now(), $8)
             ON CONFLICT (mountpoint) DO UPDATE SET x_m = EXCLUDED.x_m, y_m = EXCLUDED.y_m, z_m = EXCLUDED.z_m,
               reference_frame = EXCLUDED.reference_frame, quality = EXCLUDED.quality, document = EXCLUDED.document,
               imported_at = now(), imported_by = EXCLUDED.imported_by",
        )
        .bind(mp)
        .bind(x)
        .bind(y)
        .bind(z)
        .bind(m.get("reference_frame").and_then(Value::as_str))
        .bind(quality)
        .bind(name)
        .bind(by)
        .execute(&mut *tx)
        .await?;
        applied += 1;
    }
    tx.commit().await?;
    Ok((applied, unknown, refused))
}

// ---------------------------------------------------------------------------------------------
// vbsd --decide

#[derive(Debug, Clone, Default, Serialize, PartialEq)]
pub struct DecideBase {
    pub mp: String,
    pub frame: String,
    pub rec: String,
    pub role: String,
}

#[derive(Debug, Clone, Default, Serialize, PartialEq)]
pub struct Decision {
    pub tile: String,
    pub staid: Option<i64>,
    pub centre_lat: Option<f64>,
    pub centre_lon: Option<f64>,
    pub h: Option<f64>,
    pub rule: String,
    pub served: bool,
    pub reason: String,
    pub nearest_km: Option<f64>,
    pub bases: Vec<DecideBase>,
    pub master: Option<String>,
    pub naux: Option<i64>,
    pub longest_km: Option<f64>,
    pub inside_hull: Option<bool>,
    pub recipe: Option<String>,
    pub extrapolation_km: Option<f64>,
    pub leverage: Option<f64>,
    pub master_km: Option<f64>,
    pub backup: Option<String>,
    pub test: Option<String>,
    pub raw: String,
}

/// « UNICORE UM980            backup (2 + 1) » → (« UNICORE UM980 », « backup (2 + 1) »).
fn split_rec_role(tail: &str) -> (String, String) {
    const ROLES: [&str; 5] = ["master", "aux", "unused", "usable", "candidate"];
    if let Some(i) = tail.find(" GATED: ") {
        return (tail[..i].trim().to_string(), tail[i..].trim().to_string());
    }
    if let Some(i) = tail.find(" backup (") {
        return (tail[..i].trim().to_string(), tail[i..].trim().to_string());
    }
    for r in ROLES {
        if let Some(head) = tail.strip_suffix(r) {
            if head.ends_with(' ') {
                return (head.trim().to_string(), r.to_string());
            }
        }
    }
    (tail.trim().to_string(), String::new())
}

/// Lit la sortie de `vbsd --decide` (tools/vbsd.c, mode decide_only).
pub fn parse_decide(out: &str) -> Decision {
    let mut d = Decision {
        raw: out.to_string(),
        ..Default::default()
    };
    let num = |s: &str| s.trim().parse::<f64>().ok();
    for line in out.lines() {
        let l = line.trim_end();
        if let Some(rest) = l.strip_prefix("tile ") {
            // tile H0123C0456 staid 1234 centre 46.01234 3.01234 h 250 m
            let w: Vec<&str> = rest.split_whitespace().collect();
            d.tile = w.first().unwrap_or(&"").to_string();
            for (i, x) in w.iter().enumerate() {
                match *x {
                    "staid" => d.staid = w.get(i + 1).and_then(|v| v.parse().ok()),
                    "centre" => {
                        d.centre_lat = w.get(i + 1).and_then(|v| num(v));
                        d.centre_lon = w.get(i + 2).and_then(|v| num(v));
                    }
                    "h" => d.h = w.get(i + 1).and_then(|v| num(v)),
                    _ => {}
                }
            }
        } else if let Some(rest) = l.strip_prefix("  ").filter(|r| !r.starts_with(' ')) {
            // "  %-8s %-10s %-24s %s" : mountpoint, repère, récepteur (peut contenir des
            // espaces), rôle (idem : « backup (2 + 1) », « GATED: … »).
            let mut toks = rest.split_whitespace();
            let (mp, frame) = (toks.next().unwrap_or(""), toks.next().unwrap_or(""));
            let after_frame = rest
                .find(frame)
                .map(|i| i + frame.len())
                .unwrap_or(rest.len());
            let tail = rest[after_frame..].trim();
            let (rec, role) = split_rec_role(tail);
            if !mp.is_empty() && !frame.is_empty() {
                d.bases.push(DecideBase {
                    mp: mp.to_string(),
                    frame: frame.to_string(),
                    rec,
                    role,
                });
            }
        } else if let Some(rest) = l.strip_prefix("cluster: master ") {
            // cluster: master STN, 3 auxiliaries, longest baseline 41.2 km, inside hull
            let parts: Vec<&str> = rest.split(", ").collect();
            d.master = parts.first().map(|s| s.to_string());
            d.naux = parts
                .get(1)
                .and_then(|s| s.split_whitespace().next())
                .and_then(|s| s.parse().ok());
            d.longest_km = parts
                .get(2)
                .and_then(|s| s.strip_prefix("longest baseline "))
                .and_then(|s| s.split_whitespace().next())
                .and_then(num);
            d.inside_hull = parts.get(3).map(|s| s.trim() == "inside hull");
        } else if let Some(rest) = l.strip_prefix("recipe: ") {
            d.recipe = Some(rest.to_string());
        } else if let Some(rest) = l.strip_prefix("geometry: ") {
            // geometry: extrapolation 1.2 km, leverage 0.31, master 24.0 km
            for part in rest.split(", ") {
                let w: Vec<&str> = part.split_whitespace().collect();
                match w.first() {
                    Some(&"extrapolation") => d.extrapolation_km = w.get(1).and_then(|v| num(v)),
                    Some(&"leverage") => d.leverage = w.get(1).and_then(|v| num(v)),
                    Some(&"master") => d.master_km = w.get(1).and_then(|v| num(v)),
                    _ => {}
                }
            }
        } else if let Some(rest) = l.strip_prefix("backup: ") {
            d.backup = Some(rest.to_string());
        } else if let Some(rest) = l.strip_prefix("test: ") {
            d.test = Some(rest.to_string());
        } else if l.starts_with('R') && (l.contains(" SERVE: ") || l.contains(" 404: ")) {
            // R2 SERVE: homogeneous UM980 cluster … (nearest base 24.0 km)
            let (rule, rest) = l.split_once(' ').unwrap_or((l, ""));
            d.rule = rule.to_string();
            d.served = rest.starts_with("SERVE");
            let reason = rest.split_once(": ").map(|(_, r)| r).unwrap_or("");
            if let Some(i) = reason.rfind(" (nearest base ") {
                d.reason = reason[..i].to_string();
                d.nearest_km = reason[i + 15..].split_whitespace().next().and_then(num);
            } else {
                d.reason = reason.to_string();
            }
            // « nearest base 0.0 km » = aucune base vue : rien à afficher.
            if d.reason == "no bases in range" || d.nearest_km == Some(0.0) {
                d.nearest_km = None;
            }
        }
    }
    d
}

/// `vbsd --cache … --coords … --decide LAT LON`. Erreur si le binaire ou les fichiers manquent.
pub async fn decide(cfg: &Config, lat: f64, lon: f64) -> anyhow::Result<Decision> {
    let Some(bin) = &cfg.vbs.vbsd_bin else {
        anyhow::bail!("vbsd n'est pas disponible dans ce conteneur (VBSD_BIN)");
    };
    if !bin.exists() {
        anyhow::bail!("vbsd absent : {}", bin.display());
    }
    let cache = cfg.vbs.config_dir.join("base_cache.json");
    let coords = cfg.vbs.config_dir.join("coordinates.json");
    if !cache.exists() || !coords.exists() {
        anyhow::bail!("fichiers de vbsd non encore générés");
    }
    let mut cmd = tokio::process::Command::new(bin);
    cmd.arg("--cache")
        .arg(&cache)
        .arg("--coords")
        .arg(&coords)
        .arg("--tiles")
        .arg(&cfg.vbs.tiles)
        .arg("--decide")
        .arg(format!("{lat:.6}"))
        .arg(format!("{lon:.6}"))
        .stdin(std::process::Stdio::null())
        .kill_on_drop(true);
    let out = tokio::time::timeout(std::time::Duration::from_secs(20), cmd.output()).await??;
    let stdout = String::from_utf8_lossy(&out.stdout);
    if stdout.trim().is_empty() {
        anyhow::bail!(
            "vbsd --decide sans réponse (code {:?}) : {}",
            out.status.code(),
            String::from_utf8_lossy(&out.stderr)
                .lines()
                .last()
                .unwrap_or("")
        );
    }
    Ok(parse_decide(&stdout))
}

/// Distance (km) entre la position d'une 1005 reçue et la référence d'une base connue, pour dire
/// si un flux VBS est une base physique (pass-through ou NEAR) ou une synthèse.
pub fn nearest_known_base(pos: Ecef, bases: &[(String, f64, f64, f64)]) -> Option<(String, f64)> {
    let p = ecef_to_llh(pos);
    bases
        .iter()
        .map(|(mp, x, y, z)| {
            let b = ecef_to_llh(Ecef {
                x: *x,
                y: *y,
                z: *z,
            });
            (mp.clone(), haversine_km(p.lat, p.lon, b.lat, b.lon))
        })
        .min_by(|a, b| a.1.total_cmp(&b.1))
}

// ---------------------------------------------------------------------------------------------
// Couverture : la décision de vbsd par tuile, sur l'emprise des bases de confiance

/// Points d'échantillonnage : grille régulière de `step_km` sur l'emprise des bases incluses et
/// de confiance, élargie de `margin_km`. Chaque tuile (≈ 10 km) est touchée au moins une fois.
pub fn coverage_grid(points: &[(f64, f64)], step_km: f64, margin_km: f64) -> Vec<(f64, f64)> {
    if points.is_empty() {
        return Vec::new();
    }
    let (mut lat0, mut lat1, mut lon0, mut lon1) = (90.0f64, -90.0f64, 180.0f64, -180.0f64);
    for (la, lo) in points {
        lat0 = lat0.min(*la);
        lat1 = lat1.max(*la);
        lon0 = lon0.min(*lo);
        lon1 = lon1.max(*lo);
    }
    let dlat = margin_km / 111.2;
    let (lat0, lat1) = ((lat0 - dlat).max(-85.0), (lat1 + dlat).min(85.0));
    let mid = ((lat0 + lat1) / 2.0).to_radians().cos().max(0.1);
    let dlon = margin_km / (111.2 * mid);
    let (lon0, lon1) = (lon0 - dlon, lon1 + dlon);
    let step_lat = step_km / 111.2;
    let mut out = Vec::new();
    let mut la = lat0;
    while la <= lat1 {
        let step_lon = step_km / (111.2 * la.to_radians().cos().max(0.1));
        let mut lo = lon0;
        while lo <= lon1 {
            out.push(((la * 1e5).round() / 1e5, (lo * 1e5).round() / 1e5));
            lo += step_lon;
        }
        la += step_lat;
    }
    out
}

/// Calcule la couverture et la range dans `vbs_coverage`. Retourne (tuiles, servies).
pub async fn compute_coverage(st: &crate::state::AppState) -> anyhow::Result<(usize, usize)> {
    let cfg = &st.cfg;
    let views = bases(&st.pool, cfg).await?;
    let pts: Vec<(f64, f64)> = views
        .iter()
        .filter(|v| v.included && v.trusted)
        .filter_map(|v| v.xyz)
        .map(|p| {
            let l = ecef_to_llh(Ecef {
                x: p[0],
                y: p[1],
                z: p[2],
            });
            (l.lat, l.lon)
        })
        .collect();
    let grid = coverage_grid(&pts, cfg.vbs.coverage_step_km, cfg.vbs.coverage_margin_km);
    let started = horodate::Horodate::now();
    let mut seen: BTreeSet<String> = BTreeSet::new();
    let (mut n, mut served) = (0usize, 0usize);
    for (lat, lon) in grid {
        let d = match decide(cfg, lat, lon).await {
            Ok(d) => d,
            Err(e) => {
                tracing::warn!("couverture VBS interrompue : {e:#}");
                break;
            }
        };
        if d.tile.is_empty() || !seen.insert(d.tile.clone()) {
            continue;
        }
        n += 1;
        if d.served {
            served += 1;
        }
        let family = d
            .bases
            .iter()
            .find(|b| b.role == "master")
            .map(|b| family(&b.rec).to_string());
        sqlx::query(
            "INSERT INTO vbs_coverage (tile, clat, clon, h, staid, served, rule, reason, nearest_km, family, master, naux,
                                       longest_km, inside_hull, cluster, computed_at)
             VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, now())
             ON CONFLICT (tile) DO UPDATE SET clat = EXCLUDED.clat, clon = EXCLUDED.clon, h = EXCLUDED.h, staid = EXCLUDED.staid,
               served = EXCLUDED.served, rule = EXCLUDED.rule, reason = EXCLUDED.reason, nearest_km = EXCLUDED.nearest_km,
               family = EXCLUDED.family, master = EXCLUDED.master, naux = EXCLUDED.naux, longest_km = EXCLUDED.longest_km,
               inside_hull = EXCLUDED.inside_hull, cluster = EXCLUDED.cluster, computed_at = now()",
        )
        .bind(&d.tile)
        .bind(d.centre_lat.unwrap_or(lat))
        .bind(d.centre_lon.unwrap_or(lon))
        .bind(d.h)
        .bind(d.staid.map(|v| v as i32))
        .bind(d.served)
        .bind(&d.rule)
        .bind(&d.reason)
        .bind(d.nearest_km)
        .bind(family)
        .bind(&d.master)
        .bind(d.naux.map(|v| v as i32))
        .bind(d.longest_km)
        .bind(d.inside_hull)
        .bind(serde_json::to_value(&d.bases)?)
        .execute(&st.pool)
        .await?;
        // Un appel à la fois, et le Pi reste disponible pour le reste.
        tokio::time::sleep(std::time::Duration::from_millis(15)).await;
    }
    sqlx::query("DELETE FROM vbs_coverage WHERE computed_at < $1")
        .bind(started)
        .execute(&st.pool)
        .await?;
    let _ = st.events.send(
        json!({"type": "vbs_coverage", "tiles": n, "served": served, "at": horodate::Horodate::now().to_rfc3339()})
            .to_string(),
    );
    Ok((n, served))
}

/// Boucle de fond : recalcul de la couverture quand les fichiers de vbsd changent, sur demande
/// (`refresh`), et au plus tard toutes les 6 h.
pub fn spawn_coverage(st: crate::state::AppState) {
    tokio::spawn(async move {
        let cfg = st.cfg.clone();
        if !cfg.vbs.enabled {
            return;
        }
        let mut last_sig = String::new();
        let mut last_run: Option<std::time::Instant> = None;
        let mut tick = tokio::time::interval(std::time::Duration::from_secs(30));
        loop {
            tick.tick().await;
            let bin_ok = cfg.vbs.vbsd_bin.as_ref().is_some_and(|b| b.exists());
            if !bin_ok {
                continue;
            }
            let sig = {
                let a = tokio::fs::read_to_string(cfg.vbs.config_dir.join("base_cache.json"))
                    .await
                    .unwrap_or_default();
                let b = tokio::fs::read_to_string(cfg.vbs.config_dir.join("coordinates.json"))
                    .await
                    .unwrap_or_default();
                let strip = |s: String| {
                    s.lines()
                        .filter(|l| !l.trim_start().starts_with("\"generated\""))
                        .collect::<Vec<_>>()
                        .join("\n")
                };
                format!("{}\n{}", strip(a), strip(b))
            };
            let asked = st
                .vbs_refresh
                .swap(false, std::sync::atomic::Ordering::Relaxed);
            let stale = last_run.is_none_or(|t| t.elapsed().as_secs() > 6 * 3600);
            if !asked && !stale && sig == last_sig {
                continue;
            }
            last_sig = sig;
            last_run = Some(std::time::Instant::now());
            match compute_coverage(&st).await {
                Ok((n, s)) => tracing::info!("couverture VBS : {n} tuiles, {s} servies"),
                Err(e) => tracing::warn!("couverture VBS : {e:#}"),
            }
        }
    });
}

// ---------------------------------------------------------------------------------------------
// Sondes : la session de chaque sonde vue par le caster (vbs.active du patch 0003)

/// Rapproche les sessions internes sur le mountpoint VBS des sondes (même position à 20 m près)
/// et note si vbsd les sert.
pub async fn track_probes(
    pool: &PgPool,
    cfg: &Config,
    sessions: &[crate::mapi::NetSession],
) -> anyhow::Result<()> {
    if !cfg.vbs.enabled {
        return Ok(());
    }
    let probes: Vec<(i64, f64, f64)> =
        sqlx::query_as("SELECT id, lat, lon FROM vbs_probes WHERE enabled")
            .fetch_all(pool)
            .await?;
    if probes.is_empty() {
        return Ok(());
    }
    for (id, lat, lon) in probes {
        let s = sessions.iter().find(|s| {
            s.kind == "client"
                && s.mountpoint.as_deref() == Some(cfg.vbs.mountpoint.as_str())
                && s.user_agent
                    .as_deref()
                    .is_some_and(|u| u.starts_with("NTRIP RtkcHub-internal"))
                && s.position
                    .is_some_and(|p| haversine_km(p.lat, p.lon, lat, lon) < 0.02)
        });
        let (active, served_by): (Option<bool>, Option<String>) = match s {
            None => (None, None),
            Some(s) => {
                let active = s.vbs.as_ref().map(|v| v.active).unwrap_or(false);
                let served_by = if active {
                    None
                } else {
                    s.virtual_mountpoint.clone()
                };
                (Some(active), served_by)
            }
        };
        sqlx::query(
            "UPDATE vbs_probes SET vbs_active = $2,
                    served_by = CASE WHEN $3::text IS NOT NULL THEN $3 ELSE served_by END,
                    since = CASE WHEN vbs_active IS DISTINCT FROM $2 THEN now() ELSE since END
              WHERE id = $1",
        )
        .bind(id)
        .bind(active)
        .bind(served_by)
        .execute(pool)
        .await?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn generator_rtkbase_et_autres() {
        assert_eq!(
            receiver_from_generator("NTRIP RTKBase Unicore_UM980 2.6.3 R4.10Build11833"),
            ("UNICORE UM980".into(), "R4.10Build11833".into())
        );
        assert_eq!(
            receiver_from_generator("NTRIP RTKBase septentrio_mosaic-X5 2.7.0 4.14.4"),
            ("SEPTENTRIO MOSAIC-X5".into(), "4.14.4".into())
        );
        assert_eq!(
            receiver_from_generator("NTRIP RTKBase Unicore_UM982 2.6.3 ?"),
            ("UNICORE UM982".into(), "".into())
        );
        assert_eq!(
            receiver_from_generator("NTRIP SEPT MOSAIC-X5 4.15.1"),
            ("SEPT MOSAIC-X5".into(), "4.15.1".into())
        );
        assert_eq!(
            receiver_from_generator("NTRIP TRIMBLE NETR9 5.56,30/SEP/2"),
            ("TRIMBLE NETR9".into(), "5.56,30/SEP/2".into())
        );
        assert_eq!(receiver_from_generator("NTRIP"), ("".into(), "".into()));
        assert_eq!(
            receiver_from_generator("Ublox_ZED-F9P  "),
            ("UBLOX ZED-F9P".into(), "".into())
        );
        assert_eq!(family("UNICORE UM982"), "UM980");
        assert_eq!(family("SEPT MOSAIC-X5"), "MOSAIC");
        assert_eq!(family("U-BLOX ZED-F9P"), "F9P");
        assert_eq!(family("TRIMBLE NETR9"), "OTHER");
    }

    #[test]
    fn bandes_gps() {
        assert_eq!(
            gps_band_digits(&["L5".into(), "L1".into(), "L2".into()]),
            "125"
        );
        assert_eq!(gps_band_digits(&["L1".into()]), "1");
        assert_eq!(gps_band_digits(&[]), "");
    }

    #[test]
    fn lecture_decide_servi() {
        let out = [
            "tile H0587C1823 staid 2311 centre 45.98765 3.01234 h 412 m",
            "R2 SERVE: homogeneous UM980 cluster, nearest station 24.0 km inside the 13-40 km envelope (nearest base 24.0 km)",
            "  AACE     ETRF2000   UNICORE UM980            master",
            "  BRDA     ETRF2000   UNICORE UM980            aux",
            "  AHOA     ETRF2000   UNICORE UM980            aux",
            "  X123     ETRF2000   UNICORE UM980            aux",
            "  Y456     ETRF2000   UNICORE UM980            backup (2 + 1)",
            "  Z789     RGF93      UNICORE UM980            GATED: frame differs from the cluster",
            "cluster: master AACE, 3 auxiliaries, longest baseline 41.2 km, inside hull",
            "recipe: dispersive on (Galileo+BeiDou), L2C not preferred, GLONASS on",
            "geometry: extrapolation 1.2 km, leverage 0.31, master 24.0 km",
            "backup: Y456, 48.0 km from the VBS, 60.1 km from the master -- held in reserve, fitted only when a satellite's primaries fall short",
        ]
        .join("\n");
        let out = out.as_str();
        let d = parse_decide(out);
        assert_eq!(d.tile, "H0587C1823");
        assert_eq!(d.staid, Some(2311));
        assert_eq!(d.centre_lat, Some(45.98765));
        assert_eq!(d.h, Some(412.0));
        assert!(d.served);
        assert_eq!(d.rule, "R2");
        assert_eq!(d.nearest_km, Some(24.0));
        assert!(d.reason.starts_with("homogeneous UM980 cluster"));
        assert_eq!(d.bases.len(), 6);
        assert_eq!(d.bases[0].role, "master");
        assert_eq!(d.bases[0].rec, "UNICORE UM980");
        assert_eq!(d.bases[4].role, "backup (2 + 1)");
        assert_eq!(d.bases[4].rec, "UNICORE UM980");
        assert_eq!(d.bases[5].role, "GATED: frame differs from the cluster");
        assert_eq!(d.master.as_deref(), Some("AACE"));
        assert_eq!(d.naux, Some(3));
        assert_eq!(d.longest_km, Some(41.2));
        assert_eq!(d.inside_hull, Some(true));
        assert_eq!(d.leverage, Some(0.31));
        assert_eq!(d.master_km, Some(24.0));
        assert!(d.backup.as_deref().unwrap().starts_with("Y456"));
    }

    #[test]
    fn lecture_decide_refuse() {
        let out = [
            "tile T0100C0200 staid 77 centre 48.10000 2.30000 h 0 m",
            "R0 404: 2 live trusted bases within 120 km, 4 needed (nearest base 55.3 km)",
            "  ABCD     ETRF2000   U-BLOX ZED-F9P           usable",
            "  EFGH     ETRF2000   TRIMBLE NETR9            candidate",
            "  LONGMOUNTPT ETRF2000 SEPTENTRIO MOSAIC-X5 PLUS candidate",
        ]
        .join("\n");
        let out = out.as_str();
        let d = parse_decide(out);
        assert!(!d.served);
        assert_eq!(d.rule, "R0");
        assert_eq!(d.nearest_km, Some(55.3));
        assert_eq!(d.bases.len(), 3);
        assert_eq!(d.bases[1].rec, "TRIMBLE NETR9");
        assert_eq!(d.bases[1].role, "candidate");
        assert_eq!(d.bases[2].mp, "LONGMOUNTPT");
        assert_eq!(d.bases[2].rec, "SEPTENTRIO MOSAIC-X5 PLUS");
        assert!(d.master.is_none());
    }

    #[test]
    fn fichiers_identiques_a_la_date_pres() {
        let a = "{\n  \"generated\": \"2026-10-31T10:00:00Z\",\n  \"bases\": []\n}\n";
        let b = "{\n  \"generated\": \"2026-10-31T11:00:00Z\",\n  \"bases\": []\n}\n";
        let c = "{\n  \"generated\": \"2026-10-31T11:00:00Z\",\n  \"bases\": [1]\n}\n";
        assert!(same_but_date(a, b));
        assert!(!same_but_date(a, c));
    }

    #[test]
    fn base_connue_la_plus_proche() {
        let b = llh_to_ecef(Llh {
            lat: 45.0,
            lon: 3.0,
            h: 300.0,
        });
        let bases = vec![("AAAA".to_string(), b.x, b.y, b.z)];
        let p = llh_to_ecef(Llh {
            lat: 45.0,
            lon: 3.0127,
            h: 300.0,
        });
        let (mp, km) = nearest_known_base(p, &bases).unwrap();
        assert_eq!(mp, "AAAA");
        assert!((km - 1.0).abs() < 0.05, "{km}");
    }

    #[test]
    fn grille_de_couverture() {
        let g = coverage_grid(&[(45.0, 3.0), (45.5, 3.5)], 9.0, 70.0);
        assert!(!g.is_empty());
        let (la0, la1) = g
            .iter()
            .fold((90.0f64, -90.0f64), |(a, b), p| (a.min(p.0), b.max(p.0)));
        assert!(la0 < 44.4 && la1 > 46.0, "{la0} {la1}");
        // ≈ (0.5° + 2 × 0.63°) / 0.081° lignes ≈ 22, colonnes ≈ (0.5 + 2 × 0.89) / 0.115 ≈ 20
        assert!(g.len() > 300 && g.len() < 700, "{}", g.len());
        assert!(coverage_grid(&[], 9.0, 70.0).is_empty());
    }
}
