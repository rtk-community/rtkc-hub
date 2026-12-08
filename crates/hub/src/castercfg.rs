//! Génération des fichiers du caster (sourcetable.dat, source.auth, blocklist) depuis la base de
//! données, puis rechargement à chaud par l'API admin. Les fichiers ne sont réécrits que s'ils
//! changent.

use crate::config::Config;
use crate::mapi::Mapi;
use sqlx::PgPool;
use std::path::Path;

#[derive(sqlx::FromRow)]
struct LocalBase {
    mountpoint: String,
    identifier: String,
    country: String,
    network: String,
    lat: Option<f64>,
    lon: Option<f64>,
    str_line: Option<String>,
    source_user: Option<String>,
    source_password: Option<String>,
}

#[derive(sqlx::FromRow)]
struct Target {
    source_mount: String,
    target_mount: String,
    target_password: String,
    name: String,
}

/// Les caractères interdits dans un nom de mountpoint ou une entrée source.auth.
pub fn valid_mountpoint(m: &str) -> bool {
    !m.is_empty()
        && m.len() <= 100
        && m.chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.'))
}

fn clean(s: &str) -> String {
    s.replace([';', '\r', '\n', ':'], " ")
}

pub fn str_line(
    mp: &str,
    identifier: &str,
    network: &str,
    country: &str,
    lat: f64,
    lon: f64,
) -> String {
    format!(
        "STR;{mp};{};RTCM 3.3;;2;GPS+GLO+GAL+BDS;{};{};{lat:.4};{lon:.4};0;0;RtkcHub;none;B;N;;",
        clean(identifier),
        if network.is_empty() {
            "RTKC-HUB".to_string()
        } else {
            clean(network)
        },
        if country.is_empty() {
            "FRA".to_string()
        } else {
            clean(country)
        },
    )
}

/// Marque une ligne STR comme flux SSR (format « RTCM 3 SSR ») si son format ne le dit pas déjà.
pub fn mark_ssr(line: &str) -> String {
    let mut f: Vec<&str> = line.split(';').collect();
    if f.len() > 3 && !f[3].to_ascii_uppercase().contains("SSR") {
        f[3] = "RTCM 3 SSR";
    }
    f.join(";")
}

/// Marque une ligne STR « no-near » (champ divers, le dernier) : le caster (patch 0006) ne la
/// propose jamais comme base la plus proche (NEAR, repli du VBS). Sert aux relais corrigés, à la
/// même position que leur base d'origine : sans marque, NEAR choisirait l'un ou l'autre au hasard.
pub fn mark_no_near(line: &str) -> String {
    let mut f: Vec<String> = line.split(';').map(String::from).collect();
    while f.len() < 19 {
        f.push(String::new());
    }
    let misc = &mut f[18];
    if !misc.to_ascii_lowercase().contains("no-near") {
        *misc = if misc.trim().is_empty() {
            "no-near".to_string()
        } else {
            format!("{} no-near", misc.trim())
        };
    }
    f.join(";")
}

/// Noms des bases que le service VRS a mises de côté (antenne déplacée, vue par ses voisines) :
/// le fichier qu'il publie (`gnss-vrs repetition reseau --bases-ecartees`), un nom par ligne,
/// `#` pour un commentaire. Fichier absent ou illisible : aucune.
pub fn parse_set_aside(text: &str) -> std::collections::HashSet<String> {
    text.lines()
        .map(str::trim)
        .filter(|l| !l.is_empty() && !l.starts_with('#') && valid_mountpoint(l))
        .map(String::from)
        .collect()
}

/// Marque « no-near » les lignes STR des bases mises de côté par le service VRS : tant qu'une
/// base est de côté, le caster ne la sert plus comme base la plus proche (NEAR, repli de la
/// station virtuelle). Elle reste listée, et servie à qui la demande par son nom.
pub fn mark_set_aside(sourcetable: &str, set_aside: &std::collections::HashSet<String>) -> String {
    if set_aside.is_empty() {
        return sourcetable.to_string();
    }
    let mut out = String::with_capacity(sourcetable.len() + 16);
    for line in sourcetable.split_inclusive('\n') {
        let body = line.strip_suffix('\n').unwrap_or(line);
        let mount = body.strip_prefix("STR;").and_then(|r| r.split(';').next());
        match mount {
            Some(m) if set_aside.contains(m) => {
                out.push_str(&mark_no_near(body));
                out.push_str(&line[body.len()..]);
            }
            _ => out.push_str(line),
        }
    }
    out
}

/// Alphabet des sels crypt(3).
const CRYPT_ALPHABET: &[u8; 64] =
    b"./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

/// Mot de passe tel qu'écrit dans source.auth : empreinte SHA-512 crypt (`$6$…`, vérifiée par le
/// caster, patch 0007) si `hashed`, sinon le clair nettoyé. Le sel dérive de l'entrée (point de
/// montage et utilisateur), jamais du mot de passe : le fichier reste identique d'une génération
/// à l'autre (pas de rechargement inutile du caster) sans offrir de raccourci aux essais de mots
/// de passe. Une valeur déjà sous forme d'empreinte passe telle quelle.
pub fn auth_secret(hashed: bool, key: &str, user: &str, clear: &str) -> String {
    let clear = clean(clear);
    if !hashed || clear.starts_with("$6$") {
        return clear;
    }
    let d = ring::digest::digest(
        &ring::digest::SHA256,
        format!("rtkc-hub source.auth\0{key}\0{user}").as_bytes(),
    );
    let salt: String = d.as_ref()[..16]
        .iter()
        .map(|b| CRYPT_ALPHABET[(b & 63) as usize] as char)
        .collect();
    // Impossible d'échouer avec le nombre de tours par défaut et un sel de 16 caractères de
    // l'alphabet ; le clair reste accepté par le caster, et rien ne panique.
    let hashed = sha_crypt::Sha512Params::new(sha_crypt::ROUNDS_DEFAULT)
        .ok()
        .and_then(|p| sha_crypt::sha512_crypt_b64(clear.as_bytes(), salt.as_bytes(), &p).ok());
    match hashed {
        Some(h) => format!("$6${salt}${h}"),
        None => clear,
    }
}

/// Managed jobs never inherit the legacy worker's direct caster credential.
/// The generation gate has a separately provisioned identity, not this password.
fn ginan_upload_auth(managed: bool, hashed: bool, mount: &str, password: &str) -> Option<String> {
    if managed || !valid_mountpoint(mount) {
        return None;
    }
    let user = crate::ginan::UPLOAD_USER;
    Some(format!(
        "{mount}:{user}:{}\n",
        auth_secret(hashed, mount, user, password)
    ))
}

/// Contenu attendu des deux fichiers.
pub async fn render(pool: &PgPool, cfg: &Config) -> anyhow::Result<(String, String)> {
    let header = tokio::fs::read_to_string(&cfg.sourcetable_header)
        .await
        .unwrap_or_default();
    let bases: Vec<LocalBase> = sqlx::query_as(
        "SELECT mountpoint, identifier, country, network, lat, lon, str_line, source_user, source_password
           FROM bases WHERE origin = 'local' AND state IN ('validation', 'active', 'degraded') ORDER BY mountpoint",
    )
    .fetch_all(pool)
    .await?;
    // Flux locaux sans observations (SSR seul) : leur ligne STR porte un format « SSR », que le
    // caster (patch 0004) écarte du choix de la base la plus proche (NEAR).
    let ssr_only: std::collections::HashSet<String> = sqlx::query_scalar(
        "SELECT q.mountpoint FROM (
           SELECT DISTINCT ON (mountpoint) mountpoint, msg_counts FROM stream_qc
            WHERE at > now() - interval '1 hour' ORDER BY mountpoint, at DESC) q
          WHERE q.msg_counts <> '{}'::jsonb
            AND NOT EXISTS (SELECT 1 FROM jsonb_object_keys(q.msg_counts) k
                             WHERE k ~ '^[0-9]+$' AND (k::int BETWEEN 1001 AND 1012 OR k::int BETWEEN 1071 AND 1137))",
    )
    .fetch_all(pool)
    .await
    .unwrap_or_default()
    .into_iter()
    .collect();
    let targets: Vec<Target> = sqlx::query_as(
        "SELECT source_mount, target_mount, target_password, name FROM transform_rules WHERE enabled ORDER BY target_mount",
    )
    .fetch_all(pool)
    .await?;
    let positions: std::collections::HashMap<String, (f64, f64)> =
        sqlx::query_as::<_, (String, Option<f64>, Option<f64>)>(
            "SELECT mountpoint, lat, lon FROM bases",
        )
        .fetch_all(pool)
        .await?
        .into_iter()
        .filter_map(|(m, la, lo)| Some((m, (la?, lo?))))
        .collect();

    let mut st = String::new();
    st.push_str(
        "# Fichier généré par le Hub de RTK Community — ne pas éditer (voir sourcetable.header)\n",
    );
    st.push_str(header.trim_end());
    st.push('\n');
    if cfg.vbs.enabled && valid_mountpoint(&cfg.vbs.mountpoint) {
        // Le mountpoint VBS : virtuel (NMEA requis), aiguillé vers vbsd par le bloc « vbs: » du
        // caster ; le caster le sert même absent de la sourcetable, mais les rovers doivent le voir.
        st.push_str(&format!(
            "STR;{};VBS (station virtuelle);RTCM 3.3;1005(10),1033(10),1230(10),1077(1),1087(1),1097(1),1127(1);2;GPS+GLO+GAL+BDS;RTKC-HUB;FRA;46.000;2.000;1;0;RTK Community-VBS;none;B;N;;\n",
            cfg.vbs.mountpoint
        ));
    }
    let mut auth = String::new();
    auth.push_str("# Fichier généré par le Hub de RTK Community — ne pas éditer\n");
    let h = cfg.caster_hashed_auth;
    auth.push_str(&format!(
        "{}:{}:{}\n",
        cfg.mapi_user,
        cfg.mapi_user,
        auth_secret(h, &cfg.mapi_user, &cfg.mapi_user, &cfg.mapi_password)
    ));

    for b in &bases {
        if !valid_mountpoint(&b.mountpoint) {
            continue;
        }
        let line = match &b.str_line {
            Some(l) if l.starts_with(&format!("STR;{};", b.mountpoint)) => l.clone(),
            _ => str_line(
                &b.mountpoint,
                &b.identifier,
                &b.network,
                &b.country,
                b.lat.unwrap_or(0.0),
                b.lon.unwrap_or(0.0),
            ),
        };
        let line = if ssr_only.contains(&b.mountpoint) {
            mark_ssr(&line)
        } else {
            line
        };
        st.push_str(&line);
        st.push('\n');
        if let Some(pw) = &b.source_password {
            let user = b
                .source_user
                .clone()
                .unwrap_or_else(|| b.mountpoint.clone());
            auth.push_str(&format!(
                "{}:{}:{}\n",
                b.mountpoint,
                clean(&user),
                auth_secret(h, &b.mountpoint, &clean(&user), pw)
            ));
        }
    }
    // Sortie SSR combinée (gnss-ssr) : source du hub, mot de passe généré au premier démarrage.
    if let Ok(Some((mp, pw))) = sqlx::query_as::<_, (String, String)>(
        "SELECT output_mountpoint, output_password FROM ssr_config WHERE id = 1 AND enabled",
    )
    .fetch_optional(pool)
    .await
    {
        if valid_mountpoint(&mp) {
            st.push_str(&format!(
                "STR;{mp};SSR combiné (Hub de RTK Community);IGS SSR;4076(5);0;GPS+GAL+BDS;RTKC-HUB;FRA;46.000;2.000;0;0;RTK Community-Hub;none;B;N;;\n"
            ));
            auth.push_str(&format!("{mp}:hub:{}\n", auth_secret(h, &mp, "hub", &pw)));
        }
    }
    // Flux SSR de Ginan (mode réseau) : Ginan publie en NTRIP 2 (POST, compte « ginan »), les
    // rovers le lisent comme un flux SSR (jamais choisi par NEAR).
    if let Ok(Some((mp, pw))) = sqlx::query_as::<_, (String, String)>(
        "SELECT ginan_mountpoint, ginan_password FROM ssr_config WHERE id = 1 AND ginan_enabled AND ginan_password IS NOT NULL",
    )
    .fetch_optional(pool)
    .await
    {
        if valid_mountpoint(&mp) {
            st.push_str(&format!(
                "STR;{mp};SSR regional Ginan (Hub de RTK Community);RTCM 3 SSR;1059(30),1060(5),1242(30),1243(5),1265(30),1267(30);0;GPS+GAL;RTKC-HUB;FRA;46.000;2.000;0;0;Ginan;none;B;N;;\n"
            ));
            if let Some(line) = ginan_upload_auth(cfg.ginan_managed, h, &mp, &pw) {
                auth.push_str(&line);
            }
        }
    }
    // Flux d'éphémérides du réseau (gnss-qc) : aucun type d'observation dans les détails, donc
    // jamais choisi par NEAR (caster, patch 0009).
    if let Ok(Some((mp, pw))) = sqlx::query_as::<_, (String, String)>(
        "SELECT eph_mountpoint, eph_password FROM ssr_config WHERE id = 1 AND eph_enabled AND eph_password IS NOT NULL",
    )
    .fetch_optional(pool)
    .await
    {
        if valid_mountpoint(&mp) {
            st.push_str(&format!(
                "STR;{mp};Ephemerides du reseau (Hub de RTK Community);RTCM 3.3;1019(30),1020(30),1042(30),1044(30),1045(30),1046(30);0;GPS+GLO+GAL+BDS+QZS;RTKC-HUB;FRA;46.000;2.000;0;0;RTK Community-Hub;none;B;N;;\n"
            ));
            auth.push_str(&format!("{mp}:hub:{}\n", auth_secret(h, &mp, "hub", &pw)));
        }
    }
    for t in &targets {
        if !valid_mountpoint(&t.target_mount) {
            continue;
        }
        let (lat, lon) = positions
            .get(&t.source_mount)
            .copied()
            .unwrap_or((0.0, 0.0));
        // Relais : jamais choisi par NEAR, qui sert la base d'origine (toujours en ligne quand le
        // relais l'est), comme vbsd qui ne reçoit pas les relais.
        st.push_str(&mark_no_near(&str_line(
            &t.target_mount,
            &format!("{} (corrigé)", t.name),
            "RTKC-HUB",
            "FRA",
            lat,
            lon,
        )));
        st.push('\n');
        auth.push_str(&format!(
            "{}:hub:{}\n",
            t.target_mount,
            auth_secret(h, &t.target_mount, "hub", &t.target_password)
        ));
    }
    // Bases mises de côté par le service VRS : plus jamais « la plus proche » tant qu'elles le
    // sont. Relu à chaque tour du poller (une minute).
    if let Some(path) = &cfg.vrs_set_aside_file {
        let set_aside = parse_set_aside(&tokio::fs::read_to_string(path).await.unwrap_or_default());
        st = mark_set_aside(&st, &set_aside);
    }
    Ok((st, auth))
}

/// Préfixe IP canonique (« 192.0.2.7 », « 192.0.2.0/24 », « 2001:db8::/32 »), ou None si invalide.
pub fn normalize_prefix(p: &str) -> Option<String> {
    let (ip, len) = match p.trim().split_once('/') {
        Some((ip, len)) => (ip, Some(len.parse::<u8>().ok()?)),
        None => (p.trim(), None),
    };
    let ip: std::net::IpAddr = ip.parse().ok()?;
    let max = if ip.is_ipv4() { 32 } else { 128 };
    match len {
        Some(l) if l > max || l == 0 => None,
        Some(l) if l < max => Some(format!("{ip}/{l}")),
        _ => Some(ip.to_string()),
    }
}

/// L'adresse `ip` appartient-elle au préfixe (déjà normalisé ou non) ?
pub fn prefix_contains(prefix: &str, ip: &str) -> bool {
    let Some(p) = normalize_prefix(prefix) else {
        return false;
    };
    let (net, len) = match p.split_once('/') {
        Some((n, l)) => (n.to_string(), l.parse::<u32>().unwrap_or(0)),
        None => (p.clone(), if p.contains(':') { 128 } else { 32 }),
    };
    match (
        net.parse::<std::net::IpAddr>(),
        ip.trim().parse::<std::net::IpAddr>(),
    ) {
        (Ok(std::net::IpAddr::V4(n)), Ok(std::net::IpAddr::V4(a))) => {
            let mask = if len == 0 { 0 } else { u32::MAX << (32 - len) };
            u32::from(n) & mask == u32::from(a) & mask
        }
        (Ok(std::net::IpAddr::V6(n)), Ok(std::net::IpAddr::V6(a))) => {
            let mask = if len == 0 {
                0
            } else {
                u128::MAX << (128 - len)
            };
            u128::from(n) & mask == u128::from(a) & mask
        }
        _ => false,
    }
}

/// Blocklist du caster : la blocklist de départ, puis les blocages et quotas actifs du hub.
pub async fn render_blocklist(pool: &PgPool, cfg: &Config) -> anyhow::Result<String> {
    let base = tokio::fs::read_to_string(&cfg.blocklist_base)
        .await
        .unwrap_or_else(|_| "127.0.0.1 -1\n::1 -1\n".into());
    let blocks: Vec<(i64, String, i32, String)> = sqlx::query_as(
        "SELECT id, prefix, quota, reason FROM ip_blocks
          WHERE lifted_at IS NULL AND (expires_at IS NULL OR expires_at > now()) ORDER BY id",
    )
    .fetch_all(pool)
    .await?;
    let mut out = String::from(
        "# Fichier généré par le Hub de RTK Community — ne pas éditer (voir blocklist de départ)\n",
    );
    out.push_str(base.trim_end());
    out.push('\n');
    if !blocks.is_empty() {
        out.push_str("\n# Blocages et quotas posés depuis le back-office (0 = bloqué)\n");
    }
    for (id, prefix, quota, reason) in blocks {
        let Some(p) = normalize_prefix(&prefix) else {
            continue;
        };
        out.push_str(&format!(
            "# {id} : {}\n{p} {quota}\n",
            clean(&reason).replace('#', " ")
        ));
    }
    Ok(out)
}

async fn write_if_changed(path: &Path, content: &str) -> anyhow::Result<bool> {
    if tokio::fs::read_to_string(path).await.ok().as_deref() == Some(content) {
        return Ok(false);
    }
    // Nom propre à chaque écriture et droits posés à la création : source.auth (mots de passe)
    // n'est jamais lisible par tous, même un instant (audit du 8/11).
    static SEQ: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
    let n = SEQ.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    let tmp = path.with_extension(format!("tmp-{}-{n}", std::process::id()));
    let mut o = tokio::fs::OpenOptions::new();
    o.write(true).create_new(true);
    #[cfg(unix)]
    o.mode(0o640);
    let written = async {
        use tokio::io::AsyncWriteExt;
        let mut f = o.open(&tmp).await?;
        f.write_all(content.as_bytes()).await?;
        f.sync_all().await?;
        tokio::fs::rename(&tmp, path).await
    }
    .await;
    if let Err(e) = written {
        let _ = tokio::fs::remove_file(&tmp).await;
        return Err(e.into());
    }
    Ok(true)
}

/// Rechargement dû : fichiers réécrits mais pas encore acceptés par le caster. Vrai au démarrage
/// (le caster peut tourner avec d'anciens fichiers) ; un rechargement en échec reste dû et sera
/// retenté au tour suivant du poller (audit du 8/11 : il ne l'était jamais, les fichiers étant
/// déjà à jour).
static RELOAD_PENDING: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(true);
/// Une seule génération à la fois (poller et API).
static SYNC_LOCK: tokio::sync::Mutex<()> = tokio::sync::Mutex::const_new(());

/// Régénère les fichiers et recharge le caster si nécessaire. Retourne vrai si rechargé.
pub async fn sync(pool: &PgPool, cfg: &Config, mapi: &Mapi) -> anyhow::Result<bool> {
    use std::sync::atomic::Ordering;
    let _g = SYNC_LOCK.lock().await;
    let (st, auth) = render(pool, cfg).await?;
    tokio::fs::create_dir_all(&cfg.caster_config_dir).await?;
    let a = write_if_changed(&cfg.caster_config_dir.join("sourcetable.dat"), &st).await?;
    let b = write_if_changed(&cfg.caster_config_dir.join("source.auth"), &auth).await?;
    let bl = render_blocklist(pool, cfg).await?;
    let c = write_if_changed(&cfg.caster_config_dir.join("blocklist"), &bl).await?;
    if let Err(e) = crate::vbs::sync(pool, cfg).await {
        tracing::warn!("fichiers de vbsd : {e:#}");
    }
    if a || b || c {
        RELOAD_PENDING.store(true, Ordering::SeqCst);
    }
    if RELOAD_PENDING.load(Ordering::SeqCst) {
        let r = mapi.reload().await?;
        RELOAD_PENDING.store(false, Ordering::SeqCst);
        tracing::info!("configuration du caster régénérée et rechargée ({r})");
        return Ok(true);
    }
    Ok(false)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn managed_ginan_never_exports_legacy_upload_credential() {
        for hashed in [false, true] {
            assert_eq!(
                ginan_upload_auth(true, hashed, "SSR_GINAN", "fixture-only"),
                None
            );
        }
        assert_eq!(
            ginan_upload_auth(false, false, "SSR_GINAN", "fixture-only"),
            Some("SSR_GINAN:ginan:fixture-only\n".into())
        );
        assert_eq!(
            ginan_upload_auth(false, false, "bad\nmount", "fixture-only"),
            None
        );
    }

    #[test]
    fn managed_ginan_mode_typo_cannot_fall_back_to_legacy() {
        assert!(crate::config::ginan_managed_mode("managed").unwrap());
        assert!(!crate::config::ginan_managed_mode("legacy").unwrap());
        for invalid in ["", "true", "manage", "Managed", "managed "] {
            assert!(crate::config::ginan_managed_mode(invalid).is_err());
        }
    }

    /// Une base mise de côté par le service VRS ne doit plus servir de base la plus proche : sa
    /// ligne porte « no-near » (le caster l'écarte, patch 0006) ; les autres lignes ne bougent pas.
    #[test]
    fn base_mise_de_cote_par_le_vrs_marquee_no_near() {
        let table = format!(
            "# en-tête\n{}\n{}\nSTR;VRS;VBS;RTCM 3.3;;2;GPS;N;FRA;46.000;2.000;1;0;g;none;B;N;;\n",
            str_line("AGDE", "Agde", "", "", 43.3, 3.47),
            str_line("MARS", "Marseille", "", "", 43.28, 5.35),
        );
        let liste = parse_set_aside("# Bases mises de côté\nAGDE\n\n  \nnom invalide\n");
        assert_eq!(liste.len(), 1);
        let m = mark_set_aside(&table, &liste);
        let lignes: Vec<&str> = m.lines().collect();
        assert_eq!(lignes.len(), 4);
        assert_eq!(lignes[1].split(';').nth(18), Some("no-near"), "{m}");
        assert_eq!(lignes[0], "# en-tête");
        assert_eq!(lignes[2], table.lines().nth(2).unwrap_or_default());
        assert!(!lignes[3].contains("no-near"));
        assert!(m.ends_with('\n'));
        // Liste vide (base réintégrée, ou fichier absent) : la table est rendue telle quelle.
        assert_eq!(mark_set_aside(&table, &parse_set_aside("")), table);
        // Un nom qui n'est que le début d'un autre ne le marque pas.
        let agd = parse_set_aside("AGD\n");
        assert_eq!(mark_set_aside(&table, &agd), table);
    }

    #[test]
    fn ligne_str_marquee_ssr() {
        let l = str_line("SSR1", "corrections", "", "", 45.0, 3.0);
        let m = mark_ssr(&l);
        assert_eq!(m.split(';').nth(3), Some("RTCM 3 SSR"));
        assert_eq!(m.split(';').count(), l.split(';').count());
        assert_eq!(mark_ssr(&m), m);
    }

    #[test]
    fn noms_et_lignes() {
        assert!(valid_mountpoint("STN3"));
        assert!(!valid_mountpoint("bad name"));
        assert!(!valid_mountpoint("x:y"));
        let l = str_line("CT01", "Ferme; test", "", "", 43.95, 4.81);
        assert!(l.starts_with("STR;CT01;Ferme  test;RTCM 3.3;"));
        assert!(l.contains(";FRA;43.9500;4.8100;0;"));
        assert_eq!(ntrip::parse_str_line(&l).unwrap().mountpoint, "CT01");
    }

    #[test]
    fn prefixes() {
        assert_eq!(normalize_prefix("192.0.2.7").as_deref(), Some("192.0.2.7"));
        assert_eq!(
            normalize_prefix(" 192.0.2.0/24 ").as_deref(),
            Some("192.0.2.0/24")
        );
        assert_eq!(
            normalize_prefix("192.0.2.7/32").as_deref(),
            Some("192.0.2.7")
        );
        assert_eq!(
            normalize_prefix("2001:db8::/32").as_deref(),
            Some("2001:db8::/32")
        );
        assert_eq!(normalize_prefix("192.0.2.0/33"), None);
        assert_eq!(normalize_prefix("0.0.0.0/0"), None);
        assert_eq!(normalize_prefix("host.example"), None);
        assert!(prefix_contains("192.0.2.0/24", "192.0.2.77"));
        assert!(!prefix_contains("192.0.2.0/24", "192.0.3.1"));
        assert!(prefix_contains("192.0.2.7", "192.0.2.7"));
        assert!(prefix_contains("2001:db8::/32", "2001:db8:1::5"));
        assert!(!prefix_contains("2001:db8::/32", "192.0.2.7"));
    }

    #[test]
    fn relais_marque_no_near() {
        let l = str_line("CT01_C", "Ferme (corrigé)", "", "", 43.95, 4.81);
        let m = mark_no_near(&l);
        let f: Vec<&str> = m.split(';').collect();
        assert_eq!(f.len(), 19, "{m}");
        assert_eq!(f[18], "no-near");
        assert_eq!(mark_no_near(&m), m, "idempotent");
        let autre = mark_no_near("STR;X;id;RTCM 3.3;;2;GPS;N;FRA;1;2;0;0;g;none;B;N;9600;relais");
        assert!(autre.ends_with(";9600;relais no-near"), "{autre}");
    }

    #[test]
    fn mot_de_passe_en_empreinte() {
        // Même entrée, même empreinte (fichier stable) ; forme crypt(3) SHA-512.
        let a = auth_secret(true, "CT01", "CT01", "secret");
        assert_eq!(a, auth_secret(true, "CT01", "CT01", "secret"));
        assert!(a.starts_with("$6$") && a.matches('$').count() == 3, "{a}");
        assert!(sha_crypt::sha512_check("secret", &a).is_ok());
        assert!(sha_crypt::sha512_check("secreT", &a).is_err());
        // Le sel dépend de l'entrée, pas du mot de passe.
        let salt = |h: &str| h.split('$').nth(2).unwrap().to_string();
        assert_eq!(salt(&a), salt(&auth_secret(true, "CT01", "CT01", "autre")));
        assert_ne!(salt(&a), salt(&auth_secret(true, "CT02", "CT02", "secret")));
        // Désactivé : le clair nettoyé, comme avant ; une empreinte passe telle quelle.
        assert_eq!(auth_secret(false, "CT01", "CT01", "se:cret"), "se cret");
        assert_eq!(auth_secret(true, "X", "X", &a), a);
        // Référence de la spécification crypt(3), produite par le même calcul.
        let p = sha_crypt::Sha512Params::new(5000).unwrap();
        assert_eq!(
            sha_crypt::sha512_crypt_b64(b"Hello world!", b"saltstring", &p).unwrap(),
            "svn8UoSVapNtMuq1ukKS4tPQd8iKwSMHWjl/O817G3uBnIFNjnQJuesI68u4OTLiBFdcbYEdFCoEOfaS35inz1"
        );
    }
}
