//! Cœur commun de **Rover de RTK Community** : un seul cœur Rust pour les applications Android, iPhone,
//! HarmonyOS, ordinateur et web. Voir `docs/station/PLAN.md` (« Rover de RTK Community ») et
//! `docs/api-developpeurs/PLAN.md` (« API locale du rover »).
//!
//! Chaîne : liaison avec le récepteur ([`transport`], fournie par la plateforme) → démultiplexage
//! ([`demux`]) → lecture NMEA ([`nmea`]) → solution ([`fix`]) ; corrections NTRIP ([`corrections`])
//! → trames RTCM valides écrites vers le récepteur ([`link`]) ; redistribution du NMEA en TCP et UDP
//! ([`outputs`]) et au protocole de gpsd ([`gpsd`]) ; API locale ([`api`]).
//!
//! Les modules [`nmea`], [`demux`] et [`fix`] sont de la logique pure, sans entrée-sortie ; le reste
//! tourne sur tokio. Aucune commande de configuration n'est envoyée au récepteur : on ne lui écrit
//! que les corrections.

pub mod api;
pub mod backoff;
pub mod config;
pub mod corrections;
pub mod demux;
pub mod fix;
pub mod gpsd;
pub mod hub;
pub mod link;
pub mod local_ntrip;
pub mod mavlink;
pub mod nmea;
pub mod outputs;
pub mod secret;
pub mod source;
pub mod state;
pub mod transport;

use std::net::SocketAddr;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;

use anyhow::{Context, Result};
use bytes::Bytes;
use tokio::sync::{broadcast, mpsc};
use tokio::task::JoinHandle;

use config::{Config, NmeaOutput};
use state::{CorrectionStatus, OutputStatus, Shared};
use transport::Connector;

pub use fix::{Fix, Quality};

/// Corrections en attente d'écriture vers le récepteur (au-delà, elles sont perdues).
const RTCM_QUEUE: usize = 64;
/// Phrases NMEA en attente pour chaque sortie (au-delà, le client lent est coupé).
const NMEA_QUEUE: usize = 512;
/// Morceaux en attente pour le serveur NTRIP (au-delà, les plus anciens sont perdus).
const SOURCE_QUEUE: usize = 256;

/// Rover en marche. Arrêté (toutes ses tâches) à la destruction.
pub struct RoverHandle {
    pub shared: Arc<Shared>,
    /// Adresse réelle de l'API locale.
    pub api_addr: Option<SocketAddr>,
    /// Adresses réelles des serveurs NMEA TCP et gpsd, dans l'ordre de la configuration.
    pub nmea_tcp_addrs: Vec<SocketAddr>,
    nmea_tx: broadcast::Sender<Bytes>,
    tasks: Vec<JoinHandle<()>>,
}

impl RoverHandle {
    /// Corps de `/api/v1/position`.
    pub fn position(&self) -> serde_json::Value {
        self.shared.position()
    }

    /// Corps de `/api/v1/status`.
    pub fn status(&self) -> serde_json::Value {
        self.shared.status()
    }

    /// Phrases NMEA du récepteur, inchangées (`$…*hh\r\n`), pour une sortie propre à la plateforme
    /// (position fictive d'Android, gpsd…).
    pub fn subscribe_nmea(&self) -> broadcast::Receiver<Bytes> {
        self.nmea_tx.subscribe()
    }

    /// Réveillé à chaque nouvelle position (GGA).
    pub fn subscribe_epochs(&self) -> tokio::sync::watch::Receiver<u64> {
        self.shared.epoch.subscribe()
    }

    pub fn shutdown(self) {}
}

impl Drop for RoverHandle {
    fn drop(&mut self) {
        for t in &self.tasks {
            t.abort();
        }
    }
}

/// Démarre le rover décrit par `cfg` ; `base` résout les chemins relatifs (fichier de secret).
pub async fn start(cfg: Config, base: &Path) -> Result<RoverHandle> {
    let connector = transport::from_config(&cfg.receiver);
    start_with_connector(cfg, base, connector).await
}

/// Démarre le rover avec une liaison fournie par la plateforme (Bluetooth, USB OTG…) ; la section
/// `[receiver]` de la configuration est alors ignorée.
pub async fn start_with_connector(
    cfg: Config,
    base: &Path,
    connector: Arc<dyn Connector>,
) -> Result<RoverHandle> {
    cfg.validate()?;
    let ntrip = match &cfg.ntrip {
        None => None,
        Some(n) => {
            let mut ep = ntrip::Endpoint::new(n.host.clone(), n.port);
            if n.tls {
                ep = ep.with_tls(None);
            }
            if let Some(pw) = n.secret().load(base)? {
                ep = ep.with_auth(n.user.clone().unwrap_or_default(), pw);
            }
            ep.agent = Some(corrections::agent());
            Some(corrections::NtripParams {
                endpoint: ep,
                mountpoint: n.mountpoint.clone(),
                version: if n.version == 1 {
                    ntrip::Version::V1
                } else {
                    ntrip::Version::V2
                },
                send_gga: n.send_gga,
                gga_interval: Duration::from_secs(n.gga_interval_s),
                wait_position: Duration::from_secs(n.wait_position_s),
            })
        }
    };
    let source = match &cfg.ntrip_server {
        None => None,
        Some(n) => {
            let mut ep = ntrip::Endpoint::new(n.host.clone(), n.port);
            if n.tls {
                ep = ep.with_tls(None);
            }
            let pw = n
                .secret()
                .load(base)?
                .context("serveur ntrip : mot de passe de la source introuvable")?;
            ep = ep.with_auth(n.user.clone().unwrap_or_default(), pw);
            ep.agent = Some(corrections::agent());
            Some((
                source::SourceParams {
                    endpoint: ep,
                    mountpoint: n.mountpoint.clone(),
                    version: if n.version == 1 {
                        ntrip::Version::V1
                    } else {
                        ntrip::Version::V2
                    },
                },
                n.raw,
                n.label(),
            ))
        }
    };
    let shared = Arc::new(Shared::new(
        connector.label(),
        CorrectionStatus::new(
            cfg.ntrip.as_ref().map(|n| n.label()),
            cfg.ntrip.as_ref().map(|n| n.mountpoint.clone()),
        ),
        cfg.nmea
            .iter()
            .map(|o| OutputStatus::new(o.label()))
            .collect(),
    ));
    let (nmea_tx, _) = broadcast::channel::<Bytes>(NMEA_QUEUE);
    let (rtcm_tx, rtcm_rx) = mpsc::channel(RTCM_QUEUE);
    let mut tasks = Vec::new();
    let mut nmea_tcp_addrs = Vec::new();

    // Toutes les écoutes sont ouvertes avant de lancer quoi que ce soit : une erreur d'adresse
    // arrête le démarrage.
    for (i, o) in cfg.nmea.iter().enumerate() {
        match o {
            NmeaOutput::TcpServer {
                listen,
                max_clients,
            } => {
                let l = tokio::net::TcpListener::bind(listen)
                    .await
                    .with_context(|| format!("écoute NMEA TCP sur {listen}"))?;
                let addr = l.local_addr()?;
                nmea_tcp_addrs.push(addr);
                shared.outputs.lock().unwrap()[i].address = Some(addr.to_string());
                tasks.push(tokio::spawn(outputs::tcp_server(
                    i,
                    l,
                    *max_clients,
                    nmea_tx.clone(),
                    shared.clone(),
                )));
            }
            NmeaOutput::Gpsd {
                listen,
                max_clients,
            } => {
                let l = tokio::net::TcpListener::bind(listen)
                    .await
                    .with_context(|| format!("écoute gpsd sur {listen}"))?;
                let addr = l.local_addr()?;
                nmea_tcp_addrs.push(addr);
                shared.outputs.lock().unwrap()[i].address = Some(addr.to_string());
                tasks.push(tokio::spawn(gpsd::server(
                    i,
                    l,
                    *max_clients,
                    nmea_tx.clone(),
                    shared.clone(),
                )));
            }
            NmeaOutput::TcpClient { address } => {
                shared.outputs.lock().unwrap()[i].state = "connecting";
                tasks.push(tokio::spawn(outputs::tcp_client(
                    i,
                    address.clone(),
                    nmea_tx.clone(),
                    shared.clone(),
                )));
            }
            NmeaOutput::Udp { target, bind } => {
                let target: SocketAddr = target.parse()?;
                let bind = bind.clone().unwrap_or_else(|| {
                    if target.ip().is_loopback() {
                        "127.0.0.1:0".into()
                    } else if target.is_ipv6() {
                        "[::]:0".into()
                    } else {
                        "0.0.0.0:0".into()
                    }
                });
                let sock = tokio::net::UdpSocket::bind(&bind)
                    .await
                    .with_context(|| format!("socket UDP sur {bind}"))?;
                // Diffusion sur le réseau local (x.x.x.255) : choix explicite de la configuration.
                if matches!(target.ip(), std::net::IpAddr::V4(v) if v.octets()[3] == 255) {
                    let _ = sock.set_broadcast(true);
                }
                shared.outputs.lock().unwrap()[i].address = Some(sock.local_addr()?.to_string());
                tasks.push(tokio::spawn(outputs::udp_sender(
                    i,
                    sock,
                    target,
                    nmea_tx.clone(),
                    shared.clone(),
                )));
            }
        }
    }
    let mut api_addr = None;
    if cfg.api.enabled {
        let l = tokio::net::TcpListener::bind(&cfg.api.listen)
            .await
            .with_context(|| format!("écoute de l'API locale sur {}", cfg.api.listen))?;
        api_addr = Some(l.local_addr()?);
        let router = api::router(shared.clone(), cfg.api.allowed_origins.clone());
        tasks.push(tokio::spawn(async move {
            if let Err(e) = axum::serve(l, router).await {
                tracing::error!("API locale arrêtée : {e}");
            }
        }));
    }
    let tap = match source {
        None => None,
        Some((params, raw, label)) => {
            *shared.source.lock().unwrap() =
                state::SourceStatus::new(Some(label), Some(params.mountpoint.clone()));
            let (tx, rx) = broadcast::channel::<Bytes>(SOURCE_QUEUE);
            tasks.push(tokio::spawn(source::run(params, shared.clone(), rx)));
            Some(link::SourceTap { tx, raw })
        }
    };
    tasks.push(tokio::spawn(link::run_with(
        connector,
        shared.clone(),
        rtcm_rx,
        nmea_tx.clone(),
        tap,
        cfg.receiver.mavlink(),
    )));
    let mut relay_tx = None;
    if let Some(n) = cfg.ntrip_local.clone() {
        let l = tokio::net::TcpListener::bind(&n.listen)
            .await
            .with_context(|| format!("écoute NTRIP locale sur {}", n.listen))?;
        if let Ok(addr) = l.local_addr() {
            tracing::info!("ntrip local : {addr} point {}", n.mountpoint);
        }
        let (tx, _) = broadcast::channel::<Bytes>(64);
        relay_tx = Some(tx.clone());
        let password = n.secret().load(base)?;
        let max_clients = n.max_clients;
        let mount = n.mountpoint.clone();
        tasks.push(tokio::spawn(local_ntrip::serve(
            l,
            mount,
            tx,
            max_clients,
            password,
        )));
    }
    if let Some(p) = ntrip {
        tasks.push(tokio::spawn(corrections::run(
            p,
            shared.clone(),
            rtcm_tx,
            relay_tx,
        )));
    }
    if let Some(h) = cfg.hub.clone().filter(|h| h.events) {
        {
            let mut st = shared.hub.lock().unwrap();
            st.state = "connecting";
            st.label = Some(h.label());
        }
        tasks.push(tokio::spawn(hub::run(
            h,
            base.to_path_buf(),
            shared.clone(),
        )));
    }
    Ok(RoverHandle {
        shared,
        api_addr,
        nmea_tcp_addrs,
        nmea_tx,
        tasks,
    })
}

/// Lance le rover décrit par un fichier `rover.toml` et tourne jusqu'à Ctrl-C.
pub async fn run(config_path: &Path) -> Result<()> {
    let cfg = Config::load(config_path)?;
    cfg.validate()?;
    let base = config_path
        .parent()
        .map(Path::to_path_buf)
        .unwrap_or_else(|| PathBuf::from("."));
    for open in cfg.open_to_network() {
        tracing::warn!("{open} : ouvert au réseau local (choix explicite de la configuration)");
    }
    let h = start(cfg.clone(), &base).await?;
    tracing::info!(
        "Rover de RTK Community {} : récepteur {}",
        env!("CARGO_PKG_VERSION"),
        cfg.receiver.label()
    );
    if let Some(n) = &cfg.ntrip {
        tracing::info!("corrections : {}", n.label());
    }
    for a in &h.nmea_tcp_addrs {
        tracing::info!("NMEA TCP sur {a}");
    }
    if let Some(a) = h.api_addr {
        tracing::info!("API locale sur http://{a}/api/v1/position");
    }
    tokio::signal::ctrl_c().await?;
    tracing::info!("arrêt");
    h.shutdown();
    Ok(())
}
