//! Rover de RTK Community pour ordinateur : relie le récepteur du rover (série, USB, Bluetooth appairé, TCP)
//! aux corrections NTRIP, redistribue le NMEA pour QGIS, QField, SW Maps, et sert l'API locale.

use std::path::{Path, PathBuf};

use rover_core::config::{Config, NmeaOutput};

const USAGE: &str = "usage : rtkc-rover [--config <rover.toml>] [--check]
  --config   fichier de configuration (défaut : $ROVER_CONFIG, sinon ./rover.toml)
  --check    vérifie la configuration (et la lecture du mot de passe, sans l'afficher) et s'arrête";

fn main() -> anyhow::Result<()> {
    tracing_subscriber::fmt()
        .with_env_filter(
            tracing_subscriber::EnvFilter::try_from_default_env().unwrap_or_else(|_| "info".into()),
        )
        .init();
    let mut config = std::env::var_os("ROVER_CONFIG")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("rover.toml"));
    let mut check = false;
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        match a.as_str() {
            "--config" | "-c" => {
                config = args
                    .next()
                    .map(PathBuf::from)
                    .ok_or_else(|| anyhow::anyhow!("--config attend un chemin"))?
            }
            "--check" => check = true,
            "--version" | "-V" => {
                println!("Rover de RTK Community {}", env!("CARGO_PKG_VERSION"));
                return Ok(());
            }
            _ => {
                eprintln!("{USAGE}");
                std::process::exit(2);
            }
        }
    }
    if check {
        return check_config(&config);
    }
    tokio::runtime::Runtime::new()?.block_on(rover_core::run(&config))
}

fn check_config(path: &Path) -> anyhow::Result<()> {
    let c = Config::load(path)?;
    c.validate()?;
    let base = path.parent().unwrap_or(Path::new("."));
    println!("{} : configuration valide", path.display());
    println!("  récepteur  {}", c.receiver.label());
    match &c.ntrip {
        None => println!("  corrections  aucune"),
        Some(n) => {
            println!("  corrections  {}", n.label());
            let secret = n.secret();
            if secret.is_set() {
                // La valeur n'est jamais affichée ; l'erreur ne la contient pas.
                secret.load(base)?;
                println!("    mot de passe lisible");
            }
            if n.send_gga {
                println!(
                    "    position envoyée au caster toutes les {} s (attente d'une position : {} s au plus)",
                    n.gga_interval_s, n.wait_position_s
                );
            } else {
                println!("    position jamais envoyée au caster");
            }
        }
    }
    for o in &c.nmea {
        match o {
            NmeaOutput::TcpServer { max_clients, .. } => {
                println!("  sortie  {} ({max_clients} clients au plus)", o.label())
            }
            NmeaOutput::Gpsd { max_clients, .. } => {
                println!("  sortie  {} ({max_clients} clients au plus)", o.label())
            }
            NmeaOutput::Udp { .. } | NmeaOutput::TcpClient { .. } => {
                println!("  sortie  {}", o.label())
            }
        }
    }
    if let Some(n) = &c.ntrip_server {
        println!(
            "  sortie  {}{}",
            n.label(),
            if n.tls { ", TLS" } else { "" }
        );
        // La valeur n'est jamais affichée ; l'erreur ne la contient pas.
        n.secret().load(base)?;
        println!("    mot de passe de la source lisible");
    }
    if c.api.enabled {
        println!("  api  http://{}/api/v1/position", c.api.listen);
    }
    if let Some(h) = &c.hub {
        println!(
            "  {}  événements {}",
            h.label(),
            if h.events { "suivis" } else { "désactivés" }
        );
    }
    for open in c.open_to_network() {
        println!("  attention : {open} ouvert au réseau local");
    }
    Ok(())
}
