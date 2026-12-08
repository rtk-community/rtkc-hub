//! Ginan en mode réseau (étape 2 du plan PPP-SSR régional, `docs/ginan-ppp-ssr-regional.md`).
//!
//! Le hub écrit, dans un dossier partagé avec le conteneur de Ginan (`HUB_GINAN_DIR`, monté en
//! lecture seule côté Ginan), la partie de la configuration qui dépend du réseau :
//!
//! - `stations.yaml` : flux lus sur le caster du hub (éphémérides du réseau, orbites SSR de
//!   départ, observations des bases), options de chaque base (identifiant de 4 caractères gardé
//!   d'un jour à l'autre, antenne réelle, ARP en ITRF2020 tiré de la référence validée du hub),
//!   point de montage où Ginan publie son flux SSR ;
//! - `secret.yaml` (0600) : compte de la source Ginan sur le caster du hub (mot de passe généré
//!   par le back-office, jamais rendu par l'API).
//!
//! La partie fixe (modèles, estimation, produits, MongoDB) est `deploy/ginan/reseau.yaml` ; Ginan
//! les lit dans cet ordre (`pea --config reseau.yaml stations.yaml secret.yaml`), la dernière
//! valeur d'une clé l'emporte, et Ginan relit ses fichiers quand ils changent. Ginan ne parle au
//! hub que par NTRIP : il lit les flux comme un rover et publie comme une base.

use crate::ppp;
use gnss_engine::products::Antex;
use gnss_engine::time::Epoch;
use serde::Serialize;
use sqlx::PgPool;
use std::collections::HashSet;
use std::path::Path;

pub const STATIONS_FILE: &str = "stations.yaml";
pub const SECRET_FILE: &str = "secret.yaml";
/// Nom de la source SSR déclarée pour le flux de Ginan (désactivée tant qu'un opérateur ne l'a pas
/// contrôlée).
pub const SOURCE_NAME: &str = "ginan";
/// Alias Ginan des bases du hub : `receiver_options: RTKC:` et
/// `estimation_parameters: receivers: RTKC:` les règlent à part des stations de rattachement.
pub const ALIAS: &str = "RTKC";
/// Utilisateur de la source Ginan dans source.auth.
pub const UPLOAD_USER: &str = "ginan";

/// Messages publiés par Ginan (RTCM SSR standard, lus par RTKLIB-explorer et par `gnss-ssr`) :
/// orbite + horloge combinées toutes les 5 s, biais de code et de phase toutes les 30 s.
pub const MESSAGES: [(u16, u32); 6] = [
    (1060, 5),
    (1059, 30),
    (1265, 30),
    (1243, 5),
    (1242, 30),
    (1267, 30),
];

#[derive(sqlx::FromRow, Clone, Debug)]
pub struct Settings {
    pub ginan_enabled: bool,
    pub ginan_mountpoint: String,
    pub ginan_password: Option<String>,
    /// Flux SSR de départ pour les orbites : NULL = sortie combinée du hub, '' = aucun.
    pub ginan_orbit_mountpoint: Option<String>,
    /// Combinaison SSR du hub (sa sortie sert d'orbites par défaut).
    pub enabled: bool,
    pub output_mountpoint: String,
    pub eph_enabled: bool,
    pub eph_mountpoint: String,
    pub provider_id: i32,
    pub solution_id: i32,
}

pub async fn settings(pool: &PgPool) -> anyhow::Result<Settings> {
    Ok(sqlx::query_as(
        "SELECT ginan_enabled, ginan_mountpoint, ginan_password, ginan_orbit_mountpoint, enabled,
                output_mountpoint, eph_enabled, eph_mountpoint, provider_id, solution_id
           FROM ssr_config WHERE id = 1",
    )
    .fetch_one(pool)
    .await?)
}

impl Settings {
    /// Point de montage SSR dont Ginan tire les orbites ; `None` : éphémérides radiodiffusées
    /// seules (les horloges estimées absorbent alors l'erreur radiale des orbites, ce qui ne vaut
    /// que pour la région du réseau).
    pub fn orbit_mountpoint(&self) -> Option<&str> {
        match self.ginan_orbit_mountpoint.as_deref().map(str::trim) {
            Some("") => None,
            Some(m) => Some(m),
            None => self.enabled.then_some(self.output_mountpoint.as_str()),
        }
    }

    /// Identifiants de solution du flux de Ginan : fournisseur du hub, solution suivante (le
    /// combiné garde la sienne).
    pub fn stream_ids(&self) -> (i32, i32) {
        (
            self.provider_id.clamp(0, 65535),
            (self.solution_id.clamp(0, 15) + 1) % 16,
        )
    }
}

/// Base donnée à Ginan (drapeau `ginan_enabled`).
#[derive(sqlx::FromRow, Clone, Debug, Default)]
pub struct Base {
    pub mountpoint: String,
    pub origin: String,
    pub identifier: String,
    pub ginan_id: Option<String>,
    pub ref_x: Option<f64>,
    pub ref_y: Option<f64>,
    pub ref_z: Option<f64>,
    pub ref_frame: Option<String>,
    pub ref_point: Option<String>,
    /// Antenne annoncée par la base (1033).
    pub announced_antenna: Option<String>,
    /// Antenne réelle (`base_antenna` : antenne réelle saisie, sinon annoncée si non nulle, sinon
    /// métadonnées de la station).
    pub antenna: Option<String>,
    pub antenna_serial: Option<String>,
    pub arp_height_m: Option<f64>,
    pub receiver_type: Option<String>,
}

pub async fn bases(pool: &PgPool) -> anyhow::Result<Vec<Base>> {
    Ok(sqlx::query_as(
        "SELECT mountpoint, origin, identifier, ginan_id, ref_x, ref_y, ref_z, ref_frame, ref_point,
                receiver->>'antenna' AS announced_antenna, base_antenna(mountpoint, receiver) AS antenna,
                receiver->>'antenna_serial' AS antenna_serial, arp_height_m,
                receiver->>'receiver' AS receiver_type
           FROM bases WHERE ginan_enabled AND state <> 'archived' ORDER BY mountpoint",
    )
    .fetch_all(pool)
    .await?)
}

/// Base prête pour Ginan.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Station {
    pub id: String,
    pub mountpoint: String,
    /// Antenne et radôme sur 20 caractères (SINEX, ANTEX).
    pub antenna_type: String,
    pub receiver_type: Option<String>,
    /// ARP en ITRF2020 à l'époque des positions a priori (m).
    pub apriori_itrf2020: [f64; 3],
}

/// Base écartée, et pourquoi.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Skipped {
    pub mountpoint: String,
    pub reason: String,
}

/// Code de station déjà présent dans l'identifiant (4 caractères, ou nom long de 9 caractères
/// comme `ABCD00FRA`), sinon les caractères alphanumériques du point de montage.
fn id_seed(identifier: &str, mountpoint: &str) -> String {
    let id = identifier.trim();
    let b = id.as_bytes();
    let looks_like_code = (b.len() == 4 && b.iter().all(u8::is_ascii_alphanumeric))
        || (b.len() == 9
            && b[..4].iter().all(u8::is_ascii_alphanumeric)
            && b[4..6].iter().all(u8::is_ascii_digit)
            && b[6..].iter().all(u8::is_ascii_alphabetic));
    let src = if looks_like_code { id } else { mountpoint };
    src.chars()
        .filter(char::is_ascii_alphanumeric)
        .map(|c| c.to_ascii_uppercase())
        .take(4)
        .collect()
}

/// Identifiant de récepteur Ginan (4 caractères) libre : la graine complétée de « 0 », puis son
/// dernier caractère remplacé (0–9, A–Z), puis les deux derniers.
pub fn pick_id(identifier: &str, mountpoint: &str, taken: &HashSet<String>) -> Option<String> {
    const ALPH: &[u8] = b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    let mut seed: Vec<u8> = id_seed(identifier, mountpoint).into_bytes();
    while seed.len() < 4 {
        seed.push(b'0');
    }
    let s = String::from_utf8_lossy(&seed).into_owned();
    if !taken.contains(&s) {
        return Some(s);
    }
    for &c in ALPH {
        let mut v = seed.clone();
        v[3] = c;
        let s = String::from_utf8_lossy(&v).into_owned();
        if !taken.contains(&s) {
            return Some(s);
        }
    }
    for &c1 in ALPH {
        for &c2 in ALPH {
            let mut v = seed.clone();
            v[2] = c1;
            v[3] = c2;
            let s = String::from_utf8_lossy(&v).into_owned();
            if !taken.contains(&s) {
                return Some(s);
            }
        }
    }
    None
}

/// Attribue un identifiant aux bases données à Ginan qui n'en ont pas encore ; il ne change plus
/// ensuite (même si la base est retirée puis redonnée).
pub async fn assign_ids(pool: &PgPool) -> anyhow::Result<usize> {
    let mut taken: HashSet<String> =
        sqlx::query_scalar::<_, String>("SELECT ginan_id FROM bases WHERE ginan_id IS NOT NULL")
            .fetch_all(pool)
            .await?
            .into_iter()
            .collect();
    let need: Vec<(String, String)> = sqlx::query_as(
        "SELECT mountpoint, identifier FROM bases
          WHERE ginan_enabled AND ginan_id IS NULL AND state <> 'archived' ORDER BY mountpoint",
    )
    .fetch_all(pool)
    .await?;
    let mut n = 0;
    for (mp, ident) in need {
        let Some(id) = pick_id(&ident, &mp, &taken) else {
            continue;
        };
        let r = sqlx::query(
            "UPDATE bases SET ginan_id = $2 WHERE mountpoint = $1 AND ginan_id IS NULL",
        )
        .bind(&mp)
        .bind(&id)
        .execute(pool)
        .await;
        match r {
            Ok(x) if x.rows_affected() == 1 => {
                n += 1;
                taken.insert(id);
            }
            Ok(_) => {}
            // Identifiant pris entre-temps (contrainte d'unicité) : nouvel essai au tour suivant.
            Err(e) => tracing::warn!("identifiant Ginan de {mp} : {e}"),
        }
    }
    Ok(n)
}

/// Antenne au format SINEX/ANTEX (type sur 16 caractères, radôme sur 4, `NONE` par défaut).
pub fn sinex_antenna(a: &str) -> Option<String> {
    let mut it = a.split_whitespace();
    let t = it.next()?.to_ascii_uppercase();
    let r = it.next().unwrap_or("NONE").to_ascii_uppercase();
    (t.len() <= 16 && r.len() <= 4 && it.next().is_none() && t.is_ascii() && r.is_ascii())
        .then(|| format!("{t:<16}{r:>4}"))
}

/// Base → station Ginan : antenne réelle exigée, référence ramenée à l'ARP (centre de phase L1
/// des bases Centipède moins le PCO L1, repère au sol plus la hauteur), puis en ITRF2020 à
/// l'époque `t`. Les positions de la 1005 (centre de phase en RGF93 pour une base Centipède, à
/// près d'un mètre de l'ITRF2020 en 2026) ne conviennent pas à un réseau.
pub fn station(b: &Base, atx: Option<&Antex>, t: Epoch) -> Result<Station, String> {
    if b.origin == "remote" {
        return Err(
            "flux lu sur un caster externe : il n'est pas servi par le caster du hub".into(),
        );
    }
    let id = b
        .ginan_id
        .clone()
        .ok_or_else(|| "identifiant Ginan pas encore attribué".to_string())?;
    let real = b
        .antenna
        .as_deref()
        .map(str::trim)
        .filter(|a| !a.is_empty() && !crate::ppp::is_null_antenna(Some(a)))
        .ok_or_else(|| {
            "antenne réelle inconnue (antenne nulle annoncée) : renseigner l'antenne réelle de la base"
                .to_string()
        })?;
    let antenna_type =
        sinex_antenna(real).ok_or_else(|| format!("nom d'antenne illisible : « {real} »"))?;
    let reference = match (b.ref_x, b.ref_y, b.ref_z) {
        (Some(x), Some(y), Some(z)) => [x, y, z],
        _ => return Err("position de référence inconnue".into()),
    };
    let point = ppp::ref_point_of(b.ref_point.as_deref(), b.announced_antenna.as_deref());
    let model =
        atx.and_then(|a| a.receiver(&antenna_type, b.antenna_serial.as_deref().unwrap_or("")));
    let d = ppp::arp_to_point_enu(point, model, b.arp_height_m).ok_or_else(|| match point {
        ppp::RefPoint::ApcL1 if atx.is_none() => {
            "référence au centre de phase L1 et ANTEX absent (PPP_ANTEX) : ARP inconnu".to_string()
        }
        ppp::RefPoint::ApcL1 => format!(
            "référence au centre de phase L1 et PCO L1 de « {} » absent de l'ANTEX : ARP inconnu",
            antenna_type.trim_end()
        ),
        _ => "référence au repère au sol et hauteur d'antenne inconnue : ARP inconnu".to_string(),
    })?;
    let arp = ppp::shift_enu(&reference, &[-d[0], -d[1], -d[2]]);
    let itrf = ppp::frame_of(b.ref_frame.as_deref()).to_itrf2020(&arp, t);
    Ok(Station {
        id,
        mountpoint: b.mountpoint.clone(),
        antenna_type,
        receiver_type: b
            .receiver_type
            .as_deref()
            .map(str::trim)
            .filter(|r| !r.is_empty())
            .map(|r| r.chars().take(20).collect()),
        apriori_itrf2020: itrf,
    })
}

/// Chaîne YAML entre guillemets doubles.
fn q(s: &str) -> String {
    let mut o = String::with_capacity(s.len() + 2);
    o.push('"');
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            c if (c as u32) < 0x20 => o.push_str(&format!("\\x{:02x}", c as u32)),
            c => o.push(c),
        }
    }
    o.push('"');
    o
}

/// Une ligne de commentaire (sans saut de ligne parasite).
fn comment(s: &str) -> String {
    s.replace(['\n', '\r'], " ")
}

/// Partie « réseau » de la configuration de Ginan. `caster` : adresse du caster du hub vue du
/// conteneur de Ginan (`hôte:port`) ; `epoch` : date des positions a priori.
pub fn render_stations(
    s: &Settings,
    caster: &str,
    stations: &[Station],
    skipped: &[Skipped],
    epoch: &str,
) -> String {
    let root = format!("http://{caster}/");
    let mut o = String::new();
    o.push_str("# Généré par le Hub de RTK Community (gnss-ssr) — ne pas modifier : réécrit quand les bases ou les\n");
    o.push_str("# réglages changent. Partie « réseau » de la configuration de Ginan, lue après reseau.yaml et\n");
    o.push_str("# avant secret.yaml : pea --config reseau.yaml stations.yaml secret.yaml\n");
    o.push_str(&format!(
        "# Positions a priori : ARP en ITRF2020 au {epoch} (référence validée du hub, antenne réelle).\n"
    ));
    o.push_str(&format!("# {} base(s) donnée(s) à Ginan", stations.len()));
    if skipped.is_empty() {
        o.push_str(".\n");
    } else {
        o.push_str(" ; écartées :\n");
        for k in skipped {
            o.push_str(&format!(
                "#   - {} : {}\n",
                comment(&k.mountpoint),
                comment(&k.reason)
            ));
        }
    }
    let mut sat_inputs: Vec<&str> = Vec::new();
    if s.eph_enabled {
        sat_inputs.push(s.eph_mountpoint.as_str());
    }
    let orbit = s.orbit_mountpoint();
    if let Some(m) = orbit {
        sat_inputs.push(m);
    }
    o.push_str("inputs:\n  satellite_data:\n");
    o.push_str(&format!("    satellite_data_root: {}\n", q(&root)));
    o.push_str("    rtcm_inputs:\n      ssr_antenna_offset: APC\n");
    if sat_inputs.is_empty() {
        // Éphémérides prises dans les flux des bases.
        o.push_str("      rtcm_inputs: []\n");
    } else {
        o.push_str("      rtcm_inputs:\n");
        for m in &sat_inputs {
            o.push_str(&format!("        - {}\n", q(m)));
        }
    }
    o.push_str("  gnss_observations:\n");
    o.push_str(&format!("    gnss_observations_root: {}\n", q(&root)));
    if stations.is_empty() {
        o.push_str("    rtcm_inputs: {}\n");
    } else {
        o.push_str("    rtcm_inputs:\n");
        for st in stations {
            o.push_str(&format!("      {}: [{}]\n", st.id, q(&st.mountpoint)));
        }
    }
    let pos_sources = if orbit.is_some() {
        "[SSR, BROADCAST]"
    } else {
        "[BROADCAST]"
    };
    o.push_str("satellite_options:\n  global:\n    models:\n      pos:\n");
    o.push_str(&format!("        sources: {pos_sources}\n"));
    if !stations.is_empty() {
        o.push_str("receiver_options:\n");
        for st in stations {
            o.push_str(&format!("  {}:\n", st.id));
            o.push_str(&format!("    aliases: [{ALIAS}]\n"));
            o.push_str(&format!("    antenna_type: {}\n", q(&st.antenna_type)));
            if let Some(r) = &st.receiver_type {
                o.push_str(&format!("    receiver_type: {}\n", q(r)));
            }
            let p = st.apriori_itrf2020;
            o.push_str(&format!(
                "    apriori_position: [{:.4}, {:.4}, {:.4}]\n",
                p[0], p[1], p[2]
            ));
            o.push_str("    models:\n      eccentricity:\n        enable: true\n        offset: [0.0, 0.0, 0.0]\n");
        }
    }
    let (provider, solution) = s.stream_ids();
    let label = &s.ginan_mountpoint;
    o.push_str("outputs:\n  ssr_outputs:\n");
    o.push_str(&format!(
        "    ephemeris_sources: [{}]\n",
        if orbit.is_some() { "SSR" } else { "BROADCAST" }
    ));
    o.push_str("  streams:\n");
    o.push_str(&format!("    labels: [{}]\n", q(label)));
    o.push_str(&format!("    {label}:\n"));
    o.push_str(&format!(
        "      url: {}\n",
        q(&format!("http://<USER>:<PASS>@{caster}/{label}"))
    ));
    o.push_str(&format!(
        "      provider_id: {provider}\n      solution_id: {solution}\n"
    ));
    o.push_str("      messages:\n");
    for (m, udi) in MESSAGES {
        o.push_str(&format!("        rtcm_{m}: {{ udi: {udi} }}\n"));
    }
    o
}

/// Compte de la source Ginan (remplace `<USER>` et `<PASS>` de l'adresse de publication).
pub fn render_secret(password: &str) -> String {
    format!(
        "# Généré par le Hub de RTK Community — secret : compte de la source Ginan sur le caster du hub.\n\
         outputs:\n  metadata:\n    user: {}\n    pass: {}\n",
        q(UPLOAD_USER),
        q(password)
    )
}

/// Écrit `content` dans `path` s'il diffère (fichier temporaire du même dossier, droits `mode`,
/// puis renommage : Ginan ne lit jamais un fichier à moitié écrit). Vrai si le fichier a changé.
pub fn write_if_changed(path: &Path, content: &str, mode: u32) -> std::io::Result<bool> {
    use std::io::Write;
    use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
    if let Ok(old) = std::fs::read_to_string(path) {
        let same_mode = std::fs::metadata(path)
            .map(|m| m.permissions().mode() & 0o777 == mode)
            .unwrap_or(false);
        if old == content && same_mode {
            return Ok(false);
        }
    }
    let dir = path.parent().unwrap_or(Path::new("."));
    let tmp = dir.join(format!(
        ".{}.tmp",
        path.file_name().and_then(|n| n.to_str()).unwrap_or("ginan")
    ));
    let _ = std::fs::remove_file(&tmp);
    let mut f = std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(mode)
        .open(&tmp)?;
    f.write_all(content.as_bytes())?;
    f.sync_all()?;
    drop(f);
    std::fs::set_permissions(&tmp, std::fs::Permissions::from_mode(mode))?;
    std::fs::rename(&tmp, path)?;
    Ok(true)
}

/// Époque des positions a priori : premier jour du mois (UTC). Les positions ne bougent ainsi
/// qu'une fois par mois (≈ 2 mm de dérive des plaques), sans recharger Ginan à chaque passage.
pub fn apriori_epoch(now_unix_s: f64) -> (Epoch, String) {
    let now = horodate::Horodate::from_timestamp(now_unix_s as i64, 0)
        .unwrap_or_else(horodate::Horodate::now);
    let first =
        horodate::Horodate::from_ymd_hms(now.year(), now.month(), 1, 0, 0, 0).unwrap_or(now);
    (
        Epoch::from_unix_utc(first.timestamp() as f64),
        first.format("%Y-%m-%d"),
    )
}

/// Résultat d'une génération.
#[derive(Debug, Clone, Serialize, Default)]
pub struct Report {
    pub status: String,
    pub detail: Option<String>,
    pub stations: Vec<Station>,
    pub skipped: Vec<Skipped>,
    pub written: bool,
    pub stream: Option<Stream>,
}

/// Flux publié par Ginan, vu par le caster (sessions de source relevées par le back-office).
#[derive(Debug, Clone, Serialize, Default, PartialEq)]
pub struct Stream {
    pub live: bool,
    /// Début de la session de source en cours.
    pub since: Option<horodate::Horodate>,
    pub received_bytes: Option<i64>,
    /// Dernière fois qu'une source a été vue sur le point de montage (en cours ou terminée).
    pub last_seen: Option<horodate::Horodate>,
}

/// Délai sans publication de Ginan avant l'alerte `ginan:silent` (s) : laisse le temps au premier
/// démarrage (tables, convergence du filtre).
pub const SILENT_AFTER_S: i64 = 1800;

async fn stream(pool: &PgPool, mountpoint: &str) -> Stream {
    let cur: Option<(horodate::Horodate, i64)> = sqlx::query_as(
        "SELECT started_at, received_bytes FROM sessions
          WHERE ended_at IS NULL AND kind = 'source' AND mountpoint = $1
          ORDER BY started_at DESC LIMIT 1",
    )
    .bind(mountpoint)
    .fetch_optional(pool)
    .await
    .ok()
    .flatten();
    let last: Option<horodate::Horodate> = sqlx::query_scalar(
        "SELECT max(COALESCE(ended_at, last_seen_at)) FROM sessions WHERE kind = 'source' AND mountpoint = $1",
    )
    .bind(mountpoint)
    .fetch_one(pool)
    .await
    .ok()
    .flatten();
    Stream {
        live: cur.is_some(),
        since: cur.map(|c| c.0),
        received_bytes: cur.map(|c| c.1),
        last_seen: last,
    }
}

/// Faut-il signaler que Ginan ne publie pas ? Fichiers écrits depuis plus de `SILENT_AFTER_S`, des
/// bases à calculer, aucune source sur le point de montage depuis au moins autant.
pub fn silent(
    st: &Stream,
    first_written: Option<horodate::Horodate>,
    n_stations: usize,
    now: horodate::Horodate,
) -> bool {
    if st.live || n_stations == 0 {
        return false;
    }
    let old = |t: Option<horodate::Horodate>| {
        t.is_some_and(|t| (now - t).whole_seconds() >= SILENT_AFTER_S)
    };
    old(first_written) && (st.last_seen.is_none() || old(st.last_seen))
}

/// Déclare la source SSR du flux de Ginan, désactivée et de poids 0 : activée, elle est comparée au
/// combiné (observateur, `gnss_engine::combine`) sans y entrer ; un poids > 0 la mêle. Suit le
/// point de montage s'il change.
async fn declare_source(pool: &PgPool, mountpoint: &str) -> anyhow::Result<()> {
    sqlx::query(
        "INSERT INTO ssr_sources (name, kind, mountpoint, weight, enabled, notes)
         VALUES ($1, 'ssr', $2, 0, false, 'Flux SSR de Ginan (mode réseau, caster du hub). Poids 0 : une fois activée, comparée au combiné sans y entrer ; poids > 0 pour la mêler (pas si Ginan part des orbites combinées)')
         ON CONFLICT (name) DO NOTHING",
    )
    .bind(SOURCE_NAME)
    .bind(mountpoint)
    .execute(pool)
    .await?;
    sqlx::query(
        "UPDATE ssr_sources SET mountpoint = $2
          WHERE name = $1 AND (host IS NULL OR btrim(host) = '') AND mountpoint <> $2",
    )
    .bind(SOURCE_NAME)
    .bind(mountpoint)
    .execute(pool)
    .await?;
    Ok(())
}

async fn store(pool: &PgPool, r: &Report) {
    let res = sqlx::query(
        "INSERT INTO ginan_state (id, status, detail, stations, skipped, stream, written_at, updated_at)
         VALUES (1, $1, $2, $3, $4, $6, CASE WHEN $5 THEN now() END, now())
         ON CONFLICT (id) DO UPDATE SET status = EXCLUDED.status, detail = EXCLUDED.detail,
            stations = EXCLUDED.stations, skipped = EXCLUDED.skipped, stream = EXCLUDED.stream,
            written_at = COALESCE(EXCLUDED.written_at, ginan_state.written_at), updated_at = now()",
    )
    .bind(&r.status)
    .bind(&r.detail)
    .bind(serde_json::to_value(&r.stations).unwrap_or_default())
    .bind(serde_json::to_value(&r.skipped).unwrap_or_default())
    .bind(r.written)
    .bind(r.stream.as_ref().and_then(|x| serde_json::to_value(x).ok()))
    .execute(pool)
    .await;
    if let Err(e) = res {
        tracing::warn!("état Ginan : {e}");
    }
}

/// Une génération : identifiants, stations, fichiers, état. `dir` : `HUB_GINAN_DIR` (None : rien
/// n'est écrit) ; `caster` : adresse du caster vue de Ginan.
pub async fn sync(
    pool: &PgPool,
    dir: Option<&Path>,
    caster: &str,
    atx: Option<&Antex>,
    now_unix_s: f64,
    managed: bool,
) -> anyhow::Result<Report> {
    if managed {
        let r = Report {
            status: "managed".into(),
            detail: Some("Configuration et publication réservées au superviseur de génération ; aucune écriture legacy.".into()),
            ..Default::default()
        };
        store(pool, &r).await;
        return Ok(r);
    }
    let s = settings(pool).await?;
    if !s.ginan_enabled {
        let r = Report {
            status: "disabled".into(),
            ..Default::default()
        };
        store(pool, &r).await;
        crate::alerts::resolve(pool, SILENT_ALERT).await;
        return Ok(r);
    }
    declare_source(pool, &s.ginan_mountpoint).await?;
    assign_ids(pool).await?;
    let (t, label) = apriori_epoch(now_unix_s);
    let mut r = Report::default();
    for b in bases(pool).await? {
        match station(&b, atx, t) {
            Ok(st) => r.stations.push(st),
            Err(reason) => r.skipped.push(Skipped {
                mountpoint: b.mountpoint.clone(),
                reason,
            }),
        }
    }
    let mut notes: Vec<String> = Vec::new();
    // Ginan part des orbites combinées : si sa source entre dans la combinaison (poids > 0), ces
    // orbites y reviennent en écho (comptées deux fois, avec quelques secondes de retard). Avec un
    // poids 0, elle n'est que comparée.
    if s.orbit_mountpoint() == Some(s.output_mountpoint.as_str()) {
        let in_combination: bool = sqlx::query_scalar(
            "SELECT EXISTS (SELECT 1 FROM ssr_sources WHERE name = $1 AND enabled AND weight > 0)",
        )
        .bind(SOURCE_NAME)
        .fetch_one(pool)
        .await
        .unwrap_or(false);
        if in_combination {
            notes.push(format!(
                "la source « {SOURCE_NAME} » est dans la combinaison (poids > 0) alors que Ginan part des orbites combinées ({}) : orbites comptées deux fois ; poids 0 (comparée seulement), ou un autre flux d'orbites pour Ginan",
                s.output_mountpoint
            ));
        }
    }
    if s.orbit_mountpoint().is_none() {
        notes.push(
            "aucun flux SSR d'orbites : Ginan part des éphémérides radiodiffusées seules".into(),
        );
    }
    let Some(dir) = dir else {
        r.status = "no_dir".into();
        notes.insert(0, "HUB_GINAN_DIR non défini : aucun fichier écrit".into());
        r.detail = Some(notes.join(" ; "));
        store(pool, &r).await;
        return Ok(r);
    };
    let Some(pw) = s.ginan_password.as_deref().filter(|p| !p.is_empty()) else {
        r.status = "error".into();
        r.detail =
            Some("mot de passe de la source Ginan absent (redémarrer le back-office)".into());
        store(pool, &r).await;
        return Ok(r);
    };
    let stations = render_stations(&s, caster, &r.stations, &r.skipped, &label);
    let secret = render_secret(pw);
    let w = (|| -> std::io::Result<bool> {
        std::fs::create_dir_all(dir)?;
        let a = write_if_changed(&dir.join(STATIONS_FILE), &stations, 0o644)?;
        let b = write_if_changed(&dir.join(SECRET_FILE), &secret, 0o600)?;
        Ok(a || b)
    })();
    match w {
        Ok(changed) => {
            r.written = changed;
            r.status = if changed { "written" } else { "unchanged" }.into();
        }
        Err(e) => {
            r.status = "error".into();
            notes.insert(0, format!("écriture dans {} : {e}", dir.display()));
        }
    }
    // Ginan publie-t-il ? Alerte si les fichiers sont prêts depuis longtemps et que rien n'arrive.
    let st = stream(pool, &s.ginan_mountpoint).await;
    let first_written: Option<horodate::Horodate> =
        sqlx::query_scalar("SELECT written_at FROM ginan_state WHERE id = 1")
            .fetch_optional(pool)
            .await
            .ok()
            .flatten()
            .flatten();
    let first_written = if r.written && first_written.is_none() {
        Some(horodate::Horodate::now())
    } else {
        first_written
    };
    if silent(
        &st,
        first_written,
        r.stations.len(),
        horodate::Horodate::now(),
    ) {
        crate::alerts::raise(
            pool,
            SILENT_ALERT,
            crate::alerts::Level::Warning,
            "ginan",
            Some(&s.ginan_mountpoint),
            &format!(
                "Ginan ne publie pas sur {} : conteneur ginan démarré (profil compose « ginan ») ? journal : docker compose logs ginan",
                s.ginan_mountpoint
            ),
            None,
        )
        .await;
    } else if st.live {
        crate::alerts::resolve(pool, SILENT_ALERT).await;
    }
    r.stream = Some(st);
    r.detail = (!notes.is_empty()).then(|| notes.join(" ; "));
    store(pool, &r).await;
    Ok(r)
}

/// Clé de l'alerte « Ginan ne publie pas ».
pub const SILENT_ALERT: &str = "ginan:silent";

#[cfg(test)]
mod tests {
    use super::*;

    fn settings_for_test() -> Settings {
        Settings {
            ginan_enabled: true,
            ginan_mountpoint: "GINAN0".into(),
            ginan_password: Some("pw".into()),
            ginan_orbit_mountpoint: None,
            enabled: true,
            output_mountpoint: "SSRA00RTK0".into(),
            eph_enabled: true,
            eph_mountpoint: "EPH".into(),
            provider_id: 7,
            solution_id: 15,
        }
    }

    #[test]
    fn identifiants_uniques_et_stables() {
        let mut taken = HashSet::new();
        assert_eq!(pick_id("", "SIM0", &taken).as_deref(), Some("SIM0"));
        assert_eq!(
            pick_id("monde simule", "ab", &taken).as_deref(),
            Some("AB00")
        );
        // Code de station dans l'identifiant (4 ou 9 caractères).
        assert_eq!(pick_id("lyon", "MP-1", &taken).as_deref(), Some("LYON"));
        assert_eq!(
            pick_id("LYON00FRA", "MP-1", &taken).as_deref(),
            Some("LYON")
        );
        assert_eq!(
            pick_id("Ma base", "BASE-34", &taken).as_deref(),
            Some("BASE")
        );
        taken.insert("BASE".to_string());
        assert_eq!(pick_id("", "BASE-35", &taken).as_deref(), Some("BAS0"));
        taken.insert("BAS0".to_string());
        assert_eq!(pick_id("", "BASE-36", &taken).as_deref(), Some("BAS1"));
        for c in b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ" {
            taken.insert(format!("BAS{}", *c as char));
        }
        assert_eq!(pick_id("", "BASE-99", &taken).as_deref(), Some("BA00"));
    }

    #[test]
    fn antenne_sinex() {
        assert_eq!(
            sinex_antenna("TRM59800.00 NONE").as_deref(),
            Some("TRM59800.00     NONE")
        );
        assert_eq!(
            sinex_antenna("  hxcgnss_a     ").as_deref(),
            Some("HXCGNSS_A       NONE")
        );
        assert_eq!(sinex_antenna("A B C"), None);
        assert_eq!(sinex_antenna(""), None);
        assert_eq!(sinex_antenna("UNNOMDANTENNEBIENTROPLONG NONE"), None);
    }

    fn base() -> Base {
        Base {
            mountpoint: "SIM1".into(),
            origin: "local".into(),
            ginan_id: Some("SIM1".into()),
            // ≈ 45° N, 3° E.
            ref_x: Some(4_510_023.0),
            ref_y: Some(236_351.0),
            ref_z: Some(4_487_348.0),
            ref_frame: Some("ITRF2020".into()),
            ref_point: Some("arp".into()),
            antenna: Some("TRM59800.00 NONE".into()),
            announced_antenna: Some("TRM59800.00 NONE".into()),
            receiver_type: Some("SEPT MOSAIC-X5".into()),
            ..Default::default()
        }
    }

    #[test]
    fn station_ramenee_a_l_arp_en_itrf2020() {
        let (t, _) = apriori_epoch(1_793_000_000.0);
        let b = base();
        let st = station(&b, None, t).unwrap();
        assert_eq!(st.antenna_type, "TRM59800.00     NONE");
        // ARP en ITRF2020 : la référence elle-même.
        assert_eq!(st.apriori_itrf2020, [4_510_023.0, 236_351.0, 4_487_348.0]);
        // Repère au sol : ARP = repère + hauteur (le long de la verticale).
        let mut m = b.clone();
        m.ref_point = Some("marker".into());
        m.arp_height_m = Some(1.5);
        let s2 = station(&m, None, t).unwrap();
        let d = gnss_engine::models::norm(&gnss_engine::models::sub(
            &s2.apriori_itrf2020,
            &st.apriori_itrf2020,
        ));
        assert!((d - 1.5).abs() < 1e-6, "{d}");
        // ETRF2000 → ITRF2020 : près d'un mètre en 2026.
        let mut e = b.clone();
        e.ref_frame = Some("ETRF2000".into());
        let s3 = station(&e, None, t).unwrap();
        let d = gnss_engine::models::norm(&gnss_engine::models::sub(
            &s3.apriori_itrf2020,
            &st.apriori_itrf2020,
        ));
        assert!(d > 0.5 && d < 1.5, "{d}");
    }

    #[test]
    fn bases_ecartees_et_raisons() {
        let (t, _) = apriori_epoch(1_793_000_000.0);
        let mut b = base();
        b.antenna = Some("ADVNULLANTENNA NONE".into());
        assert!(station(&b, None, t).unwrap_err().contains("antenne réelle"));
        let mut b = base();
        b.ref_x = None;
        assert!(station(&b, None, t)
            .unwrap_err()
            .contains("référence inconnue"));
        // Base Centipède : centre de phase L1 annoncé, sans ANTEX → ARP inconnu.
        let mut b = base();
        b.ref_point = None;
        b.announced_antenna = Some("ADVNULLANTENNA".into());
        assert!(station(&b, None, t).unwrap_err().contains("ANTEX"));
        let mut b = base();
        b.ref_point = Some("marker".into());
        assert!(station(&b, None, t).unwrap_err().contains("hauteur"));
        let mut b = base();
        b.origin = "remote".into();
        assert!(station(&b, None, t).unwrap_err().contains("externe"));
        let mut b = base();
        b.ginan_id = None;
        assert!(station(&b, None, t).is_err());
    }

    #[test]
    fn fichier_des_stations() {
        let s = settings_for_test();
        let st = vec![Station {
            id: "SIM1".into(),
            mountpoint: "SIM1".into(),
            antenna_type: "TRM59800.00     NONE".into(),
            receiver_type: Some("SEPT \"X5\"".into()),
            apriori_itrf2020: [4_510_023.123_46, 236_351.0, 4_487_348.0],
        }];
        let sk = vec![Skipped {
            mountpoint: "SIM0".into(),
            reason: "position de référence inconnue\nsur deux lignes".into(),
        }];
        let y = render_stations(&s, "caster:2101", &st, &sk, "2026-11-01");
        assert!(
            y.contains("    satellite_data_root: \"http://caster:2101/\"\n"),
            "{y}"
        );
        assert!(
            y.contains("        - \"EPH\"\n        - \"SSRA00RTK0\"\n"),
            "{y}"
        );
        assert!(y.contains("      SIM1: [\"SIM1\"]\n"), "{y}");
        assert!(
            y.contains("    apriori_position: [4510023.1235, 236351.0000, 4487348.0000]\n"),
            "{y}"
        );
        assert!(
            y.contains("    receiver_type: \"SEPT \\\"X5\\\"\"\n"),
            "{y}"
        );
        assert!(
            y.contains("#   - SIM0 : position de référence inconnue sur deux lignes\n"),
            "{y}"
        );
        assert!(y.contains("        sources: [SSR, BROADCAST]\n"), "{y}");
        assert!(y.contains("    ephemeris_sources: [SSR]\n"), "{y}");
        assert!(
            y.contains("      url: \"http://<USER>:<PASS>@caster:2101/GINAN0\"\n"),
            "{y}"
        );
        // Solution suivante de celle du combiné (15 → 0), même fournisseur.
        assert!(
            y.contains("      provider_id: 7\n      solution_id: 0\n"),
            "{y}"
        );
        assert!(y.contains("        rtcm_1060: { udi: 5 }\n"), "{y}");
        // Aucun secret dans le fichier des stations.
        assert!(!y.contains("pw"), "{y}");
        // Sans flux d'orbites : éphémérides radiodiffusées seules.
        let mut b = s.clone();
        b.ginan_orbit_mountpoint = Some(String::new());
        b.eph_enabled = false;
        let y = render_stations(&b, "caster:2101", &[], &[], "2026-11-01");
        assert!(y.contains("      rtcm_inputs: []\n"), "{y}");
        assert!(y.contains("    rtcm_inputs: {}\n"), "{y}");
        assert!(y.contains("        sources: [BROADCAST]\n"), "{y}");
        assert!(y.contains("    ephemeris_sources: [BROADCAST]\n"), "{y}");
        assert!(!y.contains("receiver_options"), "{y}");
        // Combinaison désactivée et aucun flux choisi : pas d'orbites SSR.
        let mut c = s.clone();
        c.enabled = false;
        assert_eq!(c.orbit_mountpoint(), None);
        c.ginan_orbit_mountpoint = Some(" SSRA00CNE0 ".into());
        assert_eq!(c.orbit_mountpoint(), Some("SSRA00CNE0"));
    }

    #[test]
    fn secret_et_ecriture_atomique() {
        let y = render_secret("a\"b");
        assert!(
            y.contains("    user: \"ginan\"\n    pass: \"a\\\"b\"\n"),
            "{y}"
        );
        let d = tempfile::tempdir().unwrap();
        let p = d.path().join(SECRET_FILE);
        assert!(write_if_changed(&p, &y, 0o600).unwrap());
        assert!(!write_if_changed(&p, &y, 0o600).unwrap());
        use std::os::unix::fs::PermissionsExt;
        assert_eq!(
            std::fs::metadata(&p).unwrap().permissions().mode() & 0o777,
            0o600
        );
        assert!(write_if_changed(&p, "autre", 0o600).unwrap());
        assert_eq!(std::fs::read_to_string(&p).unwrap(), "autre");
        // Aucun fichier temporaire laissé.
        assert_eq!(std::fs::read_dir(d.path()).unwrap().count(), 1);
    }

    #[test]
    fn ginan_muet() {
        let now = horodate::Horodate::now();
        let ago = |s: i64| Some(now - horodate::Duration::seconds(s));
        let off = Stream::default();
        // Fichiers récents : on attend.
        assert!(!silent(&off, ago(600), 3, now));
        // Prêts depuis une heure, jamais de source : alerte.
        assert!(silent(&off, ago(3600), 3, now));
        // Aucune base : rien à publier.
        assert!(!silent(&off, ago(3600), 0, now));
        // Source vue il y a 5 min (redémarrage de Ginan) : pas encore.
        let gone = Stream {
            last_seen: ago(300),
            ..Default::default()
        };
        assert!(!silent(&gone, ago(86400), 3, now));
        let gone_long = Stream {
            last_seen: ago(7200),
            ..Default::default()
        };
        assert!(silent(&gone_long, ago(86400), 3, now));
        let live = Stream {
            live: true,
            ..Default::default()
        };
        assert!(!silent(&live, ago(86400), 3, now));
    }

    #[test]
    fn epoque_premier_du_mois() {
        // 2026-11-07 12:00 UTC → 2026-11-01.
        let (_, l) = apriori_epoch(1_794_052_800.0);
        assert_eq!(l, "2026-11-01");
    }
}
