//! Configuration `rover.toml` du programme `rtkc-rover` (et des applications qui la reprennent).
//!
//! Comme pour la station, le mot de passe NTRIP ne figure jamais dans ce fichier : seulement le
//! **chemin** d'un fichier de secret (mode 0600 conseillé) ou le nom d'une variable d'environnement
//! ([`station_core::config::Secret`]). Il n'est ni journalisé ni rendu par l'API locale.

use std::net::SocketAddr;
use std::path::{Path, PathBuf};

use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use station_core::config::Secret;

/// Version du format de `rover.toml`.
pub const CONFIG_VERSION: u32 = 1;
/// Port NMEA sur TCP conventionnel (IANA « nmea-0183 »).
pub const NMEA_PORT: u16 = 10110;

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Config {
    #[serde(default = "default_version")]
    pub version: u32,
    /// Liaison avec le récepteur.
    pub receiver: Receiver,
    /// Corrections : client NTRIP (facultatif).
    #[serde(default)]
    pub ntrip: Option<NtripConfig>,
    /// Redistribution du NMEA. Absent : un serveur TCP sur `127.0.0.1:10110` ; `nmea = []` : aucune.
    #[serde(default = "default_nmea")]
    pub nmea: Vec<NmeaOutput>,
    #[serde(default)]
    pub api: ApiConfig,
    /// Hub du réseau (facultatif) : événements de la base servie et messages de l'opérateur (R7).
    #[serde(default)]
    pub hub: Option<crate::hub::HubConfig>,
    /// Envoi vers un caster de ce que produit le récepteur (facultatif) : récepteur et appareil
    /// servent alors de base, comme la sortie « NTRIP Server » de GNSS Master.
    #[serde(default)]
    pub ntrip_server: Option<NtripServerConfig>,
    /// Redistribution, sur le réseau local, des corrections déjà reçues. Absent : rien n'écoute.
    #[serde(default)]
    pub ntrip_local: Option<NtripLocalConfig>,
}

fn default_version() -> u32 {
    CONFIG_VERSION
}

fn default_nmea() -> Vec<NmeaOutput> {
    vec![NmeaOutput::TcpServer {
        listen: default_nmea_listen(),
        max_clients: default_max_clients(),
    }]
}

/// Liaison avec le récepteur. Sur ordinateur, un module Bluetooth classique appairé (HC-05, HC-06,
/// ESP32) apparaît comme un port série (`/dev/rfcomm0`, `COM5`…).
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case", deny_unknown_fields)]
pub enum Receiver {
    /// Port série : USB natif du ZED-F9P, adaptateur CP210x/CH34x/FTDI, Bluetooth SPP.
    Serial {
        device: String,
        #[serde(default = "default_baud")]
        baud: u32,
    },
    /// Récepteur ou passerelle joignable en TCP (ESP32 en Wi-Fi, ser2net…).
    Tcp { address: String },
    /// Pilote automatique en MAVLink (ArduPilot, PX4) : les corrections lui sont poussées en
    /// `GPS_RTCM_DATA`, sa position (`GPS_RAW_INT`) tient lieu de NMEA. `device` : port série
    /// (télémétrie ou USB du pilote) **ou** `address` : `hôte:port` TCP (mavlink-router,
    /// `mavproxy --out tcpin:…`). Le cœur n'envoie jamais de commande de vol.
    Mavlink {
        #[serde(default)]
        device: Option<String>,
        #[serde(default = "default_mavlink_baud")]
        baud: u32,
        #[serde(default)]
        address: Option<String>,
        /// Identifiants MAVLink du compagnon (défaut 255 / 191, ordinateur de bord).
        #[serde(default = "default_mav_system_id")]
        system_id: u8,
        #[serde(default = "default_mav_component_id")]
        component_id: u8,
        /// Système cible pour les demandes de cadence (défaut 1 : le pilote automatique).
        #[serde(default = "default_mav_target")]
        target_system: u8,
        /// Deuxième récepteur du pilote (`GPS2_RAW`) plutôt que le premier.
        #[serde(default)]
        second_gps: bool,
    },
}

fn default_baud() -> u32 {
    115_200
}
fn default_mavlink_baud() -> u32 {
    57_600
}
fn default_mav_system_id() -> u8 {
    crate::mavlink::DEFAULT_SYSTEM_ID
}
fn default_mav_component_id() -> u8 {
    crate::mavlink::DEFAULT_COMPONENT_ID
}
fn default_mav_target() -> u8 {
    1
}

impl Receiver {
    /// Libellé pour l'interface et les journaux.
    pub fn label(&self) -> String {
        match self {
            Receiver::Serial { device, baud } => format!("série {device} à {baud} bauds"),
            Receiver::Tcp { address } => format!("tcp {address}"),
            Receiver::Mavlink {
                device: Some(d),
                baud,
                ..
            } => format!("mavlink série {d} à {baud} bauds"),
            Receiver::Mavlink { address, .. } => {
                format!("mavlink tcp {}", address.as_deref().unwrap_or("?"))
            }
        }
    }

    /// Réglages MAVLink, si la liaison est un pilote automatique.
    pub fn mavlink(&self) -> Option<crate::link::MavlinkSettings> {
        match self {
            Receiver::Mavlink {
                system_id,
                component_id,
                target_system,
                second_gps,
                ..
            } => Some(crate::link::MavlinkSettings {
                system_id: *system_id,
                component_id: *component_id,
                target_system: *target_system,
                second_gps: *second_gps,
            }),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct NtripConfig {
    pub host: String,
    #[serde(default = "default_ntrip_port")]
    pub port: u16,
    pub mountpoint: String,
    /// 1 ou 2 (défaut 2).
    #[serde(default = "default_ntrip_version")]
    pub version: u8,
    #[serde(default)]
    pub user: Option<String>,
    /// Fichier contenant le mot de passe (conseillé, mode 0600).
    #[serde(default)]
    pub password_file: Option<PathBuf>,
    /// Ou variable d'environnement contenant le mot de passe.
    #[serde(default)]
    pub password_env: Option<String>,
    /// Envoie la position du rover au caster (GGA), pour NEAR et les bases virtuelles. Une position
    /// de rover est une donnée personnelle : `false` pour ne jamais l'envoyer.
    #[serde(default = "yes")]
    pub send_gga: bool,
    /// Cadence de la GGA envoyée au caster (s).
    #[serde(default = "default_gga_interval")]
    pub gga_interval_s: u64,
    /// Attente maximale d'une position avant de se connecter sans GGA (s).
    #[serde(default = "default_wait_position")]
    pub wait_position_s: u64,
    /// NTRIP sur TLS (certificat du caster vérifié par les autorités publiques).
    #[serde(default)]
    pub tls: bool,
}

/// Écoute locale : un autre appareil redemande les corrections que celui-ci a déjà reçues.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct NtripLocalConfig {
    /// `ip:port`. `0.0.0.0` ouvre le réseau local ; `127.0.0.1` reste sur l'appareil.
    pub listen: String,
    /// Point de montage annoncé (`GET /ce-nom`).
    #[serde(default = "default_local_mount")]
    pub mountpoint: String,
    /// Clients simultanés. Au-delà, la connexion est fermée.
    #[serde(default = "default_local_clients")]
    pub max_clients: usize,
    /// Mot de passe facultatif (fichier ou variable). Absent : pas d'authentification.
    #[serde(default)]
    pub password_file: Option<PathBuf>,
    #[serde(default)]
    pub password_env: Option<String>,
}

impl NtripLocalConfig {
    pub fn secret(&self) -> Secret {
        Secret {
            password_file: self.password_file.clone(),
            password_env: self.password_env.clone(),
        }
    }
}

fn default_local_mount() -> String {
    "ROVER".into()
}

fn default_local_clients() -> usize {
    4
}

/// Sortie « serveur NTRIP » : le flux du récepteur poussé vers un caster sous un point de montage.
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct NtripServerConfig {
    pub host: String,
    #[serde(default = "default_ntrip_port")]
    pub port: u16,
    pub mountpoint: String,
    /// 1 : `SOURCE <mot de passe> /point` ; 2 : `POST /point` avec utilisateur et mot de passe.
    #[serde(default = "default_ntrip_version")]
    pub version: u8,
    /// Utilisateur (NTRIP 2 seulement).
    #[serde(default)]
    pub user: Option<String>,
    /// Mot de passe de la source : fichier (relatif au fichier de configuration) ou variable.
    #[serde(default)]
    pub password_file: Option<PathBuf>,
    #[serde(default)]
    pub password_env: Option<String>,
    #[serde(default)]
    pub tls: bool,
    /// Tout le flux du récepteur plutôt que ses seules trames RTCM 3 valides.
    #[serde(default)]
    pub raw: bool,
}

impl NtripServerConfig {
    pub fn secret(&self) -> Secret {
        Secret {
            password_file: self.password_file.clone(),
            password_env: self.password_env.clone(),
        }
    }

    /// Libellé sans identifiant ni secret.
    pub fn label(&self) -> String {
        format!(
            "serveur ntrip v{} {}:{}/{}{}",
            self.version,
            self.host,
            self.port,
            self.mountpoint,
            if self.raw { " (flux brut)" } else { "" }
        )
    }
}

fn default_ntrip_port() -> u16 {
    2101
}
fn default_ntrip_version() -> u8 {
    2
}
fn default_gga_interval() -> u64 {
    10
}
fn default_wait_position() -> u64 {
    30
}
fn yes() -> bool {
    true
}

impl NtripConfig {
    pub fn secret(&self) -> Secret {
        Secret {
            password_file: self.password_file.clone(),
            password_env: self.password_env.clone(),
        }
    }

    /// Libellé sans identifiant ni secret.
    pub fn label(&self) -> String {
        format!(
            "ntrip v{} {}:{}/{}",
            self.version, self.host, self.port, self.mountpoint
        )
    }
}

/// Sortie NMEA pour SW Maps, QField, QGIS…
#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case", deny_unknown_fields)]
pub enum NmeaOutput {
    /// Serveur TCP, plusieurs clients.
    TcpServer {
        #[serde(default = "default_nmea_listen")]
        listen: String,
        #[serde(default = "default_max_clients")]
        max_clients: usize,
    },
    /// Serveur au protocole de gpsd (QGIS de bureau, clients gpsd) : JSON (TPV, SKY) ou NMEA brut
    /// selon ce que le client demande par `?WATCH`.
    Gpsd {
        #[serde(default = "default_gpsd_listen")]
        listen: String,
        #[serde(default = "default_max_clients")]
        max_clients: usize,
    },
    /// Client TCP : le NMEA est envoyé à un serveur distant (`hôte:port`), reconnexion de 2 à 30 s
    /// (sortie « TCP Client » de GNSS Master).
    TcpClient { address: String },
    /// Envoi UDP vers une adresse (une phrase par datagramme).
    Udp {
        #[serde(default = "default_nmea_listen")]
        target: String,
        /// Adresse locale d'émission (défaut : `127.0.0.1:0` vers une cible locale, sinon `0.0.0.0:0`).
        #[serde(default)]
        bind: Option<String>,
    },
}

fn default_nmea_listen() -> String {
    format!("127.0.0.1:{NMEA_PORT}")
}
/// Port habituel de gpsd ; réservé à l'appareil par défaut.
fn default_gpsd_listen() -> String {
    "127.0.0.1:2947".into()
}
fn default_max_clients() -> usize {
    8
}

impl NmeaOutput {
    pub fn label(&self) -> String {
        match self {
            NmeaOutput::TcpServer { listen, .. } => format!("serveur nmea tcp {listen}"),
            NmeaOutput::Gpsd { listen, .. } => format!("serveur gpsd {listen}"),
            NmeaOutput::Udp { target, .. } => format!("nmea udp vers {target}"),
            NmeaOutput::TcpClient { address } => format!("client nmea tcp vers {address}"),
        }
    }
}

#[derive(Debug, Clone, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct ApiConfig {
    #[serde(default = "yes")]
    pub enabled: bool,
    /// Réservée à l'appareil par défaut ; l'ouverture au réseau local est un choix explicite.
    #[serde(default = "default_api_listen")]
    pub listen: String,
    /// Origines web admises en plus de l'appareil lui-même (ex. `https://hub.example`).
    #[serde(default)]
    pub allowed_origins: Vec<String>,
}

impl Default for ApiConfig {
    fn default() -> Self {
        Self {
            enabled: true,
            listen: default_api_listen(),
            allowed_origins: Vec::new(),
        }
    }
}

fn default_api_listen() -> String {
    "127.0.0.1:8090".into()
}

fn socket(what: &str, s: &str) -> Result<SocketAddr> {
    s.parse()
        .with_context(|| format!("{what} : adresse invalide {s:?} (attendu ip:port)"))
}

impl Config {
    pub fn load(path: &Path) -> Result<Self> {
        let text = std::fs::read_to_string(path)
            .with_context(|| format!("lecture de {}", path.display()))?;
        Self::parse(&text)
    }

    pub fn parse(text: &str) -> Result<Self> {
        toml::from_str(text).context("rover.toml invalide")
    }

    pub fn validate(&self) -> Result<()> {
        if self.version != CONFIG_VERSION {
            bail!(
                "rover.toml version {} non prise en charge (attendu {CONFIG_VERSION})",
                self.version
            );
        }
        match &self.receiver {
            Receiver::Serial { device, baud } => {
                if device.trim().is_empty() {
                    bail!("récepteur : `device` vide");
                }
                if *baud == 0 {
                    bail!("récepteur : débit nul");
                }
            }
            Receiver::Mavlink {
                device, address, ..
            } => match (device, address) {
                (Some(d), None) if !d.trim().is_empty() => {}
                (None, Some(a)) if a.contains(':') => {}
                (Some(_), Some(_)) => {
                    bail!("récepteur mavlink : `device` ou `address`, pas les deux")
                }
                _ => bail!(
                    "récepteur mavlink : `device` (port série) ou `address` (hôte:port) requis"
                ),
            },
            Receiver::Tcp { address } => {
                if !address.contains(':') {
                    bail!("récepteur : adresse TCP invalide {address:?} (attendu hôte:port)");
                }
            }
        }
        if let Some(n) = &self.ntrip {
            if n.host.trim().is_empty() {
                bail!("ntrip : `host` vide");
            }
            if n.version != 1 && n.version != 2 {
                bail!("ntrip : version {} inconnue (1 ou 2)", n.version);
            }
            if n.mountpoint.is_empty()
                || n.mountpoint.contains(['/', ' ', '\r', '\n'])
                || !n.mountpoint.is_ascii()
            {
                bail!("ntrip : point de montage invalide");
            }
            if n.password_file.is_some() && n.password_env.is_some() {
                bail!("ntrip : donner `password_file` ou `password_env`, pas les deux");
            }
            if n.user.is_some() && !n.secret().is_set() {
                bail!("ntrip : utilisateur sans mot de passe (password_file ou password_env)");
            }
            if !(1..=600).contains(&n.gga_interval_s) {
                bail!("ntrip : gga_interval_s hors de 1 à 600 s");
            }
            if n.wait_position_s > 600 {
                bail!("ntrip : wait_position_s au-delà de 600 s");
            }
        }
        if let Some(n) = &self.ntrip_server {
            if n.host.trim().is_empty() {
                bail!("ntrip_server : `host` vide");
            }
            if n.version != 1 && n.version != 2 {
                bail!("ntrip_server : version {} inconnue (1 ou 2)", n.version);
            }
            if n.mountpoint.is_empty()
                || n.mountpoint.contains(['/', ' ', '\r', '\n'])
                || !n.mountpoint.is_ascii()
            {
                bail!("ntrip_server : point de montage invalide");
            }
            if n.password_file.is_some() && n.password_env.is_some() {
                bail!("ntrip_server : donner `password_file` ou `password_env`, pas les deux");
            }
            if !n.secret().is_set() {
                bail!("ntrip_server : mot de passe de la source requis (password_file ou password_env)");
            }
            if n.version == 2 && n.user.as_deref().is_none_or(|u| u.trim().is_empty()) {
                bail!("ntrip_server : utilisateur requis en NTRIP 2");
            }
        }
        let mut listens = Vec::new();
        for o in &self.nmea {
            match o {
                NmeaOutput::TcpServer {
                    listen,
                    max_clients,
                } => {
                    listens.push(socket("nmea tcp_server", listen)?);
                    if *max_clients == 0 {
                        bail!("nmea tcp_server {listen} : max_clients nul");
                    }
                }
                NmeaOutput::Gpsd {
                    listen,
                    max_clients,
                } => {
                    listens.push(socket("nmea gpsd", listen)?);
                    if *max_clients == 0 {
                        bail!("nmea gpsd {listen} : max_clients nul");
                    }
                }
                NmeaOutput::Udp { target, bind } => {
                    socket("nmea udp", target)?;
                    if let Some(b) = bind {
                        socket("nmea udp bind", b)?;
                    }
                }
                NmeaOutput::TcpClient { address } => {
                    // Nom d'hôte permis (résolu à chaque connexion) : seulement hôte:port.
                    let ok = address.rsplit_once(':').is_some_and(|(h, p)| {
                        !h.is_empty() && p.parse::<u16>().is_ok_and(|p| p > 0)
                    });
                    if !ok {
                        bail!("nmea tcp_client : adresse {address:?} invalide (attendu hôte:port)");
                    }
                }
            }
        }
        if self.api.enabled {
            listens.push(socket("api", &self.api.listen)?);
        }
        if let Some(n) = &self.ntrip_local {
            listens.push(socket("ntrip_local", &n.listen)?);
            if n.mountpoint.is_empty()
                || !n
                    .mountpoint
                    .chars()
                    .all(|c| c.is_ascii_alphanumeric() || c == '_')
            {
                bail!("ntrip_local : point de montage invalide ({})", n.mountpoint);
            }
            if n.max_clients == 0 {
                bail!("ntrip_local : max_clients nul");
            }
            if n.password_file.is_some() && n.password_env.is_some() {
                bail!("ntrip_local : donner password_file ou password_env, pas les deux");
            }
        }
        if let Some(h) = &self.hub {
            h.validate()?;
        }
        for (i, a) in listens.iter().enumerate() {
            if a.port() != 0 && listens[..i].contains(a) {
                bail!("adresse d'écoute en double : {a}");
            }
        }
        Ok(())
    }

    /// Adresses d'écoute ouvertes au-delà de l'appareil (pour l'avertir).
    pub fn open_to_network(&self) -> Vec<String> {
        let mut v = Vec::new();
        let mut check = |label: String, s: &str| {
            if let Ok(a) = s.parse::<SocketAddr>() {
                if !a.ip().is_loopback() {
                    v.push(label);
                }
            }
        };
        for o in &self.nmea {
            if let NmeaOutput::TcpServer { listen, .. } | NmeaOutput::Gpsd { listen, .. } = o {
                check(o.label(), listen);
            }
        }
        if self.api.enabled {
            check(format!("api {}", self.api.listen), &self.api.listen);
        }
        if let Some(n) = &self.ntrip_local {
            check(format!("ntrip local {}", n.listen), &n.listen);
        }
        v
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const EXEMPLE: &str = include_str!("../../rover/rover.example.toml");

    #[test]
    fn exemple_valide() {
        let c = Config::parse(EXEMPLE).unwrap();
        c.validate().unwrap();
        let n = c.ntrip.as_ref().unwrap();
        assert_eq!((n.port, n.version, n.gga_interval_s), (2101, 2, 10));
        assert!(c.open_to_network().is_empty());
    }

    #[test]
    fn minimal_avec_valeurs_par_defaut() {
        let c =
            Config::parse("[receiver]\nkind = \"serial\"\ndevice = \"/dev/ttyACM0\"\n").unwrap();
        c.validate().unwrap();
        assert!(c.ntrip.is_none());
        assert_eq!(c.api.listen, "127.0.0.1:8090");
        match &c.nmea[..] {
            [NmeaOutput::TcpServer { listen, .. }] => assert_eq!(listen, "127.0.0.1:10110"),
            o => panic!("{o:?}"),
        }
        match &c.receiver {
            Receiver::Serial { baud, .. } => assert_eq!(*baud, 115_200),
            r => panic!("{r:?}"),
        }
        let c =
            Config::parse("nmea = []\n[receiver]\nkind = \"tcp\"\naddress = \"127.0.0.1:5017\"\n")
                .unwrap();
        assert!(c.nmea.is_empty());
    }

    #[test]
    fn champs_inconnus_refuses() {
        for t in [
            "[receiver]\nkind = \"tcp\"\naddress = \"h:1\"\nbaud = 9600\n",
            "[receiver]\nkind = \"tcp\"\naddress = \"h:1\"\n[ntrip]\nhost = \"h\"\nmountpoint = \"M\"\npassword = \"en clair\"\n",
            "[receiver]\nkind = \"tcp\"\naddress = \"h:1\"\n[api]\nport = 1\n",
            "nom = 1\n[receiver]\nkind = \"tcp\"\naddress = \"h:1\"\n",
        ] {
            assert!(Config::parse(t).is_err(), "{t}");
        }
    }

    #[test]
    fn erreurs_de_validation() {
        let base = "[receiver]\nkind = \"tcp\"\naddress = \"127.0.0.1:5017\"\n";
        let cas = [
            (
                "[ntrip]\nhost = \"h\"\nmountpoint = \"A/B\"\n",
                "point de montage",
            ),
            (
                "[ntrip]\nhost = \"h\"\nmountpoint = \"M\"\nuser = \"u\"\n",
                "sans mot de passe",
            ),
            (
                "[ntrip]\nhost = \"h\"\nmountpoint = \"M\"\nversion = 3\n",
                "version",
            ),
            (
                "[ntrip]\nhost = \"h\"\nmountpoint = \"M\"\ngga_interval_s = 0\n",
                "gga_interval_s",
            ),
            (
                "[ntrip_server]\nhost = \"h\"\nmountpoint = \"BASE\"\nversion = 1\n",
                "mot de passe de la source",
            ),
            (
                "[ntrip_server]\nhost = \"h\"\nmountpoint = \"BASE\"\npassword_env = \"X\"\n",
                "utilisateur requis",
            ),
            (
                "[ntrip_server]\nhost = \"h\"\nmountpoint = \"BA SE\"\nversion = 1\npassword_env = \"X\"\n",
                "point de montage",
            ),
            ("[api]\nlisten = \"127.0.0.1:10110\"\n", "double"),
            ("[api]\nlisten = \"localhost\"\n", "adresse invalide"),
        ];
        for (extra, attendu) in cas {
            let c = Config::parse(&format!("{base}{extra}")).unwrap();
            let e = format!("{:#}", c.validate().unwrap_err());
            assert!(e.contains(attendu), "{extra} : {e}");
        }
        let c = Config::parse(&format!("{base}[api]\nlisten = \"0.0.0.0:8090\"\n")).unwrap();
        c.validate().unwrap();
        assert_eq!(c.open_to_network().len(), 1);
        // Serveur NTRIP 1 (mot de passe seul) et client sur TLS : acceptés.
        let c = Config::parse(&format!(
            "{base}[ntrip]\nhost = \"h\"\nmountpoint = \"NEAR\"\ntls = true\n\n[ntrip_server]\nhost = \"h\"\nmountpoint = \"BASE\"\nversion = 1\npassword_file = \"source\"\nraw = true\n"
        ))
        .unwrap();
        c.validate().unwrap();
        assert!(c.ntrip.as_ref().unwrap().tls);
        let ns = c.ntrip_server.as_ref().unwrap();
        assert_eq!(ns.label(), "serveur ntrip v1 h:2101/BASE (flux brut)");
    }
}
