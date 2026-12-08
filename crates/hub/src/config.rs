//! Configuration par variables d'environnement (fichier .env chargé par Docker Compose).

use std::path::PathBuf;

#[derive(Debug, Clone)]
pub struct Config {
    pub database_url: String,
    /// Caster local (réseau Docker interne).
    pub caster_host: String,
    pub caster_port: u16,
    /// Port de l'API d'administration du caster (écouteur interne, `no_adm` sur le public) ;
    /// défaut : le port public.
    pub caster_adm_port: u16,
    /// Utilisateur et mot de passe de l'API admin du caster (entrée admin de source.auth).
    pub mapi_user: String,
    pub mapi_password: String,
    /// Dossier partagé avec le caster : sourcetable.dat et source.auth y sont générés.
    pub caster_config_dir: PathBuf,
    /// Mots de passe de source.auth écrits en empreintes SHA-512 crypt (`CASTER_AUTH_HASH`,
    /// « sha512 » par défaut ; « off » pour un caster sans le patch 0007, qui ne lit que du clair).
    pub caster_hashed_auth: bool,
    /// Managed mode reserves Ginan publication for the generation gate.
    pub ginan_managed: bool,
    /// Lignes fixes de la sourcetable (CAS, NET, NEAR…) préfixées à la table générée.
    pub sourcetable_header: PathBuf,
    pub bind: String,
    /// Écoute HTTPS de l'API des stations (document 13), p. ex. `0.0.0.0:8443` ; absente : pas de TLS.
    pub tls_bind: Option<String>,
    /// Autorité de certification du hub et certificat serveur (`ca.pem`, `ca.key`, `server.pem`, `server.key`).
    pub tls_dir: PathBuf,
    /// Adresses IP du certificat serveur (`subjectAltName`), séparées par des virgules.
    pub tls_sans: Vec<String>,
    /// Routes de station en HTTP clair : `loopback` (défaut : boucle locale seulement) ou `any`.
    pub station_plain_http: String,
    /// Mises à jour des stations (contrat 17) servies par le tunnel WireGuard ou la boucle locale
    /// seulement (`required`, défaut) ; `off` pour les essais.
    pub updates_vpn: String,
    /// Administration (comptes, connexion) par l'HTTPS des stations (8443) : `open` (défaut) ou
    /// `vpn` (tunnel WireGuard ou boucle locale seulement ; posé par `install.sh --vps`, Docker
    /// publiant 8443 en contournant le pare-feu de l'hôte).
    pub tls_admin: String,
    pub jwt_secret: String,
    /// `HUB_AUTH=off` : mode sans connexion, choix explicite (défaut : `on`). Une requête venue du
    /// réseau local déclaré (`admin_nets`) est traitée en administrateur ; jamais le tunnel
    /// WireGuard, les réseaux Docker ni un relais non déclaré. Refusé au démarrage avec le
    /// frontal public (F-04). Réservé à un réseau de test isolé (VLAN).
    pub auth_off: bool,
    /// Réseau local déclaré pour l'administration sans connexion (`HUB_ADMIN_NETWORKS`, défaut
    /// RFC 1918), moins le tunnel, les réseaux Docker et les mandataires déclarés.
    pub admin_nets: crate::garde::AdminNets,
    /// Noms d'hôte acceptés dans `Host` en plus des adresses IP, des noms sans point et des noms
    /// en `.local` (`HUB_ALLOWED_HOSTS`, plus les noms publics du hub déjà réglés).
    pub allowed_hosts: Vec<String>,
    /// Origines de navigateur acceptées pour écrire, en plus du hub lui-même (`HUB_ALLOWED_ORIGINS`).
    pub allowed_origins: Vec<String>,
    /// Double authentification (jalon 9) : `optional` (défaut : chaque compte l'active s'il le
    /// veut ; les actions sensibles la demandent alors) ou `required` (actions sensibles refusées
    /// aux comptes qui ne l'ont pas activée).
    pub mfa_policy: String,
    /// Jeton de l'agent serveur `hub-host` (`POST /api/v1/host/report`).
    pub host_agent_token: Option<String>,
    /// Mot de passe du compte admin créé au premier démarrage s'il n'existe pas.
    pub admin_password: Option<String>,
    /// Caster amont (proxy) : pour lire directement les mountpoints non déclarés.
    pub upstream_host: String,
    pub upstream_port: u16,
    /// Banc par défaut : nom et mountpoints « déclarés:non_déclarés ».
    pub bench_name: Option<String>,
    pub bench_mounts_declared: Vec<String>,
    pub bench_mounts_hidden: Vec<String>,
    pub webhook_url: Option<String>,
    pub telegram_token: Option<String>,
    pub telegram_chat_id: Option<String>,
    /// « Demander à l’assistant IA » : clé d’API du fournisseur d’IA (`ANTHROPIC_API_KEY`, ou `ANTHROPIC_API_KEY_FILE`),
    /// adresse de l'API, et prix par million de jetons (entrée, sortie) en euros pour le budget.
    pub anthropic_api_key: Option<String>,
    pub anthropic_api_url: String,
    pub ai_price_in_eur_per_mtok: f64,
    pub ai_price_out_eur_per_mtok: f64,
    /// Courriel : `SMTP_URL` (smtp://utilisateur:motdepasse@hôte:587, smtps://… pour TLS implicite)
    /// et `SMTP_FROM` (expéditeur). Sans eux, pas de courriel.
    pub smtp_url: Option<String>,
    pub smtp_from: Option<String>,
    /// Rétention des séries temporelles (jours).
    pub retention_days: i64,
    /// Seuils d'alerte.
    pub silent_after_s: i64,
    /// Archive RTCM des bases locales pour le post-traitement (contrat des rovers, R9) :
    /// fichiers horaires `<dossier>/<base>/AAAAMMJJ/HH.rtcm3`, gardés `archive_days` jours
    /// (0 : archive désactivée).
    pub archive_dir: PathBuf,
    pub archive_days: i64,
    /// Quota de l'API des stations, par jeton (document 7).
    pub station_quota_per_min: f64,
    pub latency_warn_ms: f64,
    pub position_warn_m: f64,
    pub public_url: Option<String>,
    /// Hôte et port du caster tels que les stations Decipede les joignent (contrat 16) ;
    /// par défaut l'hôte de `public_url` et le port public du caster.
    pub public_caster_host: Option<String>,
    pub public_caster_port: Option<u16>,
    /// Dossier des firmwares Decipede publiés (`firmware.json`, `firmware/<fichier>`).
    pub decipede_dir: PathBuf,
    /// Adresse HTTPS du hub pour les stations Decipede (`https://192.168.1.7:8443`) ; défaut :
    /// première adresse de `HUB_TLS_SANS` hors boucle locale et tunnel, port de `HUB_TLS_BIND`.
    pub decipede_url: Option<String>,
    /// Dépôt des versions de Station de RTK Community (contrat 17) et clé de signature `signing.key`.
    pub updates_dir: PathBuf,
    /// Firmware des récepteurs sur ordre du hub (contrat 18) : `HUB_RECEIVER_FIRMWARE=on` pour
    /// permettre le dépôt et les ordres ; **fermé par défaut**. Fermé, les ordres déjà ouverts ne
    /// sont plus servis aux stations ; liste, annulation et rapports restent possibles.
    pub receiver_firmware: bool,
    /// Blocklist de départ du caster (quotas statiques), complétée par les blocages du hub.
    pub blocklist_base: PathBuf,
    /// Distance à la base servie au-delà de laquelle un rover est signalé hors couverture.
    pub rover_max_distance_km: f64,
    /// Sessions client simultanées depuis une même adresse avant signalement.
    pub rover_max_sessions_per_ip: usize,
    /// Connexions client d'une même adresse en 10 min avant signalement.
    pub rover_max_reconnects: i64,
    /// VBS (millipede-vbs-service) : voir `vbs.rs`.
    pub vbs: VbsConfig,
    /// Liste des bases mises de côté, publiée par le service VRS (`gnss-vrs repetition reseau
    /// --bases-ecartees`) : `VRS_BASES_ECARTEES`, un chemin. Le hub marque ces bases « no-near »
    /// dans la table du caster. Non réglé (défaut) : rien n'est lu.
    pub vrs_set_aside_file: Option<PathBuf>,
}

/// Station virtuelle (vbsd). Le hub génère ses deux fichiers d'entrée, suit ses sessions et
/// l'interroge (`vbsd --decide`) quand le binaire est disponible.
#[derive(Debug, Clone)]
pub struct VbsConfig {
    pub enabled: bool,
    /// Mountpoint du caster qui aiguille vers vbsd (bloc `vbs:` de caster.yaml).
    pub mountpoint: String,
    /// Dossier partagé avec vbsd : base_cache.json et coordinates.json y sont écrits.
    pub config_dir: PathBuf,
    /// Binaire vbsd pour `--decide` (copié par le conteneur vbsd dans un volume partagé).
    pub vbsd_bin: Option<PathBuf>,
    /// Repère par défaut des coordonnées du cache quand le document n'en nomme pas.
    pub frame: String,
    /// Une base est « live » pour vbsd si vue depuis moins de ce délai.
    pub live_after_s: i64,
    /// Pas de la grille d'échantillonnage de la couverture (km) et marge autour des bases.
    pub coverage_step_km: f64,
    pub coverage_margin_km: f64,
    /// Options passées à vbsd (--tiles) : le hub ne les interprète pas, il les affiche.
    pub tiles: String,
}

fn var(k: &str) -> Option<String> {
    std::env::var(k).ok().filter(|v| !v.trim().is_empty())
}

fn var_or(k: &str, d: &str) -> String {
    var(k).unwrap_or_else(|| d.to_string())
}

pub fn ginan_managed_mode(value: &str) -> anyhow::Result<bool> {
    match value {
        "legacy" => Ok(false),
        "managed" => Ok(true),
        _ => anyhow::bail!("HUB_GINAN_MODE must be legacy or managed"),
    }
}

/// Interrupteur `on`/`off` (aussi `1`/`0`, `yes`/`no`, `true`/`false`) ; toute autre valeur est
/// refusée au démarrage plutôt que lue comme l'un ou l'autre.
fn on_off(k: &str, v: &str) -> anyhow::Result<bool> {
    match v.trim().to_ascii_lowercase().as_str() {
        "on" | "1" | "yes" | "true" => Ok(true),
        "off" | "0" | "no" | "false" => Ok(false),
        o => anyhow::bail!("{k} : « {o} » inconnu (on ou off)"),
    }
}

fn list(k: &str) -> Vec<String> {
    var(k)
        .map(|v| {
            v.split(',')
                .map(|s| s.trim().to_string())
                .filter(|s| !s.is_empty())
                .collect()
        })
        .unwrap_or_default()
}

impl Config {
    pub fn from_env() -> anyhow::Result<Self> {
        let jwt_secret =
            var("JWT_SECRET").ok_or_else(|| anyhow::anyhow!("JWT_SECRET manquant (voir .env)"))?;
        if jwt_secret.len() < 32 {
            anyhow::bail!("JWT_SECRET doit faire au moins 32 caractères");
        }
        // Mode sans connexion : choix explicite ; une valeur inconnue est refusée (jamais lue « off »).
        let auth_off = !on_off("HUB_AUTH", &var_or("HUB_AUTH", "on"))?;
        let public_profile = list("COMPOSE_PROFILES").iter().any(|p| p == "public")
            || var("HUB_FRONTAL_CHECK").is_some();
        auth_off_refusal(auth_off, public_profile)?;
        let networks = var_or("HUB_ADMIN_NETWORKS", crate::garde::DEFAULT_ADMIN_NETWORKS);
        let allow = crate::clientip::parse_list(&networks);
        if allow.len() != networks.split(',').filter(|x| !x.trim().is_empty()).count() {
            anyhow::bail!("HUB_ADMIN_NETWORKS : « {networks} » illisible (réseaux CIDR séparés par des virgules)");
        }
        let admin_nets = crate::garde::AdminNets::new(
            allow,
            &var_or("WG_SUBNET", "10.88.0"),
            &crate::garde::docker_networks(),
            crate::clientip::trusted(),
        );
        let mut allowed_hosts = list("HUB_ALLOWED_HOSTS");
        for k in [
            "PUBLIC_API_NAME",
            "PUBLIC_NTRIP_NAME",
            "HUB_PUBLIC_CASTER_HOST",
        ] {
            allowed_hosts.extend(var(k));
        }
        for k in ["HUB_PUBLIC_URL", "HUB_DECIPEDE_URL"] {
            if let Some(u) = var(k).and_then(|u| reqwest::Url::parse(&u).ok()) {
                allowed_hosts.extend(u.host_str().map(str::to_string));
            }
        }
        Ok(Self {
            database_url: var("DATABASE_URL")
                .ok_or_else(|| anyhow::anyhow!("DATABASE_URL manquant"))?,
            caster_host: var_or("CASTER_HOST", "caster"),
            caster_port: var_or("CASTER_PORT", "2101").parse()?,
            caster_adm_port: var("CASTER_ADM_PORT")
                .map(|v| v.parse())
                .transpose()?
                .unwrap_or(var_or("CASTER_PORT", "2101").parse()?),
            mapi_user: var_or("MAPI_USER", "admin"),
            mapi_password: var("MAPI_PASSWORD")
                .ok_or_else(|| anyhow::anyhow!("MAPI_PASSWORD manquant (voir .env)"))?,
            caster_config_dir: PathBuf::from(var_or("CASTER_CONFIG_DIR", "/etc/rtkc")),
            ginan_managed: ginan_managed_mode(&var_or("HUB_GINAN_MODE", "legacy"))?,
            caster_hashed_auth: match var_or("CASTER_AUTH_HASH", "sha512")
                .to_ascii_lowercase()
                .as_str()
            {
                "sha512" | "on" | "1" | "yes" => true,
                "off" | "clear" | "0" | "no" => false,
                o => anyhow::bail!("CASTER_AUTH_HASH : « {o} » inconnu (sha512 ou off)"),
            },
            sourcetable_header: PathBuf::from(var_or(
                "SOURCETABLE_HEADER",
                "/etc/rtkc/sourcetable.header",
            )),
            bind: var_or("HUB_BIND", "0.0.0.0:8080"),
            tls_bind: var("HUB_TLS_BIND"),
            tls_dir: PathBuf::from(var_or("HUB_TLS_DIR", "/var/lib/hub/tls")),
            tls_sans: var_or("HUB_TLS_SANS", "127.0.0.1,10.88.0.1")
                .split(',')
                .map(|v| v.trim().to_string())
                .filter(|v| !v.is_empty())
                .collect(),
            station_plain_http: var_or("HUB_STATION_HTTP", "loopback"),
            updates_vpn: var_or("HUB_UPDATES_VPN", "required"),
            tls_admin: var_or("HUB_TLS_ADMIN", "open"),
            jwt_secret,
            host_agent_token: var("HOST_AGENT_TOKEN").filter(|t| !t.trim().is_empty()),
            auth_off,
            admin_nets,
            allowed_hosts,
            allowed_origins: list("HUB_ALLOWED_ORIGINS"),
            mfa_policy: var_or("HUB_MFA", "optional").to_ascii_lowercase(),
            admin_password: var("ADMIN_PASSWORD"),
            upstream_host: var_or("UPSTREAM_HOST", ""),
            upstream_port: var_or("UPSTREAM_PORT", "2101").parse()?,
            bench_name: var("BENCH_NAME"),
            bench_mounts_declared: list("BENCH_MOUNTS_DECLARED"),
            bench_mounts_hidden: list("BENCH_MOUNTS_HIDDEN"),
            webhook_url: var("ALERT_WEBHOOK_URL"),
            telegram_token: var("TELEGRAM_BOT_TOKEN"),
            anthropic_api_key: var("ANTHROPIC_API_KEY").or_else(|| {
                var("ANTHROPIC_API_KEY_FILE").and_then(|f| {
                    std::fs::read_to_string(f)
                        .ok()
                        .map(|s| s.trim().to_string())
                        .filter(|s| !s.is_empty())
                })
            }),
            anthropic_api_url: var_or("ANTHROPIC_API_URL", "https://api.anthropic.com"),
            ai_price_in_eur_per_mtok: var_or("AI_PRICE_IN_EUR_PER_MTOK", "3").parse()?,
            ai_price_out_eur_per_mtok: var_or("AI_PRICE_OUT_EUR_PER_MTOK", "15").parse()?,
            smtp_url: var("SMTP_URL"),
            smtp_from: var("SMTP_FROM"),
            telegram_chat_id: var("TELEGRAM_CHAT_ID"),
            retention_days: var_or("RETENTION_DAYS", "30").parse()?,
            silent_after_s: var_or("ALERT_SILENT_AFTER_S", "60").parse()?,
            archive_dir: PathBuf::from(var_or("HUB_ARCHIVE_DIR", "/var/lib/hub/archive")),
            archive_days: var_or("HUB_ARCHIVE_DAYS", "0").parse()?,
            station_quota_per_min: var_or("HUB_STATION_QUOTA_PER_MIN", "30").parse()?,
            latency_warn_ms: var_or("ALERT_LATENCY_MS", "2000").parse()?,
            position_warn_m: var_or("ALERT_POSITION_M", "0.05").parse()?,
            public_url: var("HUB_PUBLIC_URL"),
            public_caster_host: var("HUB_PUBLIC_CASTER_HOST"),
            public_caster_port: var("HUB_PUBLIC_CASTER_PORT")
                .map(|v| v.parse())
                .transpose()?,
            decipede_dir: PathBuf::from(var_or("HUB_DECIPEDE_DIR", "/var/lib/hub/decipede")),
            decipede_url: var("HUB_DECIPEDE_URL"),
            updates_dir: PathBuf::from(var_or("HUB_UPDATES_DIR", "/var/lib/hub/updates")),
            receiver_firmware: on_off(
                "HUB_RECEIVER_FIRMWARE",
                &var_or("HUB_RECEIVER_FIRMWARE", "off"),
            )?,
            blocklist_base: PathBuf::from(var_or("BLOCKLIST_BASE", "/etc/rtkc/blocklist")),
            rover_max_distance_km: var_or("ROVER_MAX_DISTANCE_KM", "50").parse()?,
            rover_max_sessions_per_ip: var_or("ROVER_MAX_SESSIONS_PER_IP", "10").parse()?,
            rover_max_reconnects: var_or("ROVER_MAX_RECONNECTS_10MIN", "30").parse()?,
            vbs: VbsConfig {
                enabled: var_or("VBS_ENABLE", "0") == "1",
                mountpoint: var_or("VBS_MOUNTPOINT", "VBS"),
                config_dir: PathBuf::from(var_or("VBS_CONFIG_DIR", "/etc/vbs")),
                vbsd_bin: var("VBSD_BIN").map(PathBuf::from),
                frame: var_or("VBS_FRAME", "ETRF2000"),
                live_after_s: var_or("VBS_LIVE_AFTER_S", "180").parse()?,
                coverage_step_km: var_or("VBS_COVERAGE_STEP_KM", "9").parse()?,
                coverage_margin_km: var_or("VBS_COVERAGE_MARGIN_KM", "70").parse()?,
                tiles: var_or("VBS_TILES", "hex"),
            },
            vrs_set_aside_file: var("VRS_BASES_ECARTEES").map(PathBuf::from),
        })
    }
}

/// F-04 : le mode sans connexion est refusé au démarrage avec le frontal public (profil
/// `public` ou `HUB_FRONTAL_CHECK`) : par lui, un inconnu d'internet arriverait au hub.
pub fn auth_off_refusal(auth_off: bool, public_profile: bool) -> anyhow::Result<()> {
    if auth_off && public_profile {
        anyhow::bail!(
            "HUB_AUTH=off refusé : le frontal public (profil « public ») est actif. Le mode sans connexion n'est permis que sur un réseau local isolé ; retirer HUB_AUTH=off de .env (connexion par compte), puis relancer."
        );
    }
    Ok(())
}

/// Initialise les journaux (niveau via RUST_LOG, défaut info).
pub fn init_tracing() {
    let filter = tracing_subscriber::EnvFilter::try_from_default_env()
        .unwrap_or_else(|_| tracing_subscriber::EnvFilter::new("info,sqlx=warn,tower_http=info"));
    use tracing_subscriber::layer::SubscriberExt;
    use tracing_subscriber::util::SubscriberInitExt;
    // Erreurs et avertissements du hub gardés aussi en base pour correction (document 15) :
    // chaque service lance `reports::spawn_writer` une fois sa base ouverte.
    tracing_subscriber::registry()
        .with(filter)
        .with(tracing_subscriber::fmt::layer().with_target(false))
        .with(crate::reports::ReportLayer)
        .init();
}

#[cfg(test)]
mod tests {
    use super::{auth_off_refusal, on_off};

    #[test]
    fn sans_connexion_refuse_avec_le_frontal_public() {
        assert!(auth_off_refusal(true, true).is_err());
        assert!(auth_off_refusal(true, false).is_ok());
        assert!(auth_off_refusal(false, true).is_ok());
    }

    #[test]
    fn interrupteur_ferme_ou_refuse() {
        for v in ["on", "ON", " 1 ", "yes", "true"] {
            assert!(on_off("X", v).unwrap(), "{v}");
        }
        for v in ["off", "0", "no", "False"] {
            assert!(!on_off("X", v).unwrap(), "{v}");
        }
        for v in ["", "oui", "2", "enabled"] {
            assert!(on_off("X", v).is_err(), "{v}");
        }
    }
}
