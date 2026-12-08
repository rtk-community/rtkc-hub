//! Tunnel WireGuard entre les bases (RTKBase) et le caster.
//!
//! Le back-office génère les clés et l'adresse de chaque base, écrit la liste des pairs dans
//! `WG_DIR/peers.conf` ; une unité systemd de l'hôte surveille ce fichier et l'applique à chaud
//! (`wg syncconf`). La clé privée de la base n'est jamais stockée : elle est rendue une seule fois.

use base64::Engine;
use sqlx::PgPool;
use std::path::PathBuf;

#[derive(Debug, Clone)]
pub struct VpnConfig {
    pub enabled: bool,
    pub dir: PathBuf,
    /// Adresse publique du serveur pour les bases (hôte:port UDP).
    pub endpoint: Option<String>,
    /// Trois premiers octets du sous-réseau, ex. « 10.88.0 » ; le caster est en .1.
    pub subnet: String,
}

impl VpnConfig {
    pub fn from_env() -> Self {
        let v = |k: &str| std::env::var(k).ok().filter(|s| !s.trim().is_empty());
        Self {
            enabled: v("WG_ENABLE")
                .map(|s| s == "1" || s == "true")
                .unwrap_or(false),
            dir: PathBuf::from(v("WG_DIR").unwrap_or_else(|| "/var/lib/hub/wireguard".into())),
            endpoint: v("WG_ENDPOINT"),
            subnet: v("WG_SUBNET").unwrap_or_else(|| "10.88.0".into()),
        }
    }

    pub fn server_address(&self) -> String {
        format!("{}.1", self.subnet)
    }

    /// L'adresse IP appartient-elle au tunnel ?
    pub fn contains(&self, ip: &str) -> bool {
        ip.strip_prefix(&format!("{}.", self.subnet))
            .and_then(|h| h.parse::<u8>().ok())
            .is_some()
    }
}

/// Paire de clés WireGuard (Curve25519), encodées en base64 comme `wg genkey | wg pubkey`.
pub fn keypair() -> (String, String) {
    let secret = x25519_dalek::StaticSecret::random_from_rng(rand::rngs::OsRng);
    let public = x25519_dalek::PublicKey::from(&secret);
    let b64 = base64::engine::general_purpose::STANDARD;
    (b64.encode(secret.to_bytes()), b64.encode(public.to_bytes()))
}

pub async fn server_public_key(cfg: &VpnConfig) -> Option<String> {
    tokio::fs::read_to_string(cfg.dir.join("server.pub"))
        .await
        .ok()
        .map(|s| s.trim().to_string())
        .filter(|s| s.len() == 44)
}

/// Première adresse libre du sous-réseau (.2 à .254).
pub async fn allocate(pool: &PgPool, cfg: &VpnConfig) -> anyhow::Result<String> {
    let used: Vec<String> = sqlx::query_scalar("SELECT address FROM vpn_peers")
        .fetch_all(pool)
        .await?;
    (2..=254u16)
        .map(|h| format!("{}.{h}", cfg.subnet))
        .find(|a| !used.contains(a))
        .ok_or_else(|| anyhow::anyhow!("sous-réseau VPN plein (253 bases)"))
}

/// Réécrit la liste des pairs à partir de la base de données.
pub async fn write_peers(pool: &PgPool, cfg: &VpnConfig) -> anyhow::Result<()> {
    let peers: Vec<(String, String, String)> =
        sqlx::query_as("SELECT mountpoint, address, public_key FROM vpn_peers ORDER BY address")
            .fetch_all(pool)
            .await?;
    let mut out =
        String::from("# Généré par le Hub de RTK Community — appliqué par rtkc-hub-wg.path\n");
    for (mp, addr, key) in peers {
        out.push_str(&format!(
            "\n# {mp}\n[Peer]\nPublicKey = {key}\nAllowedIPs = {addr}/32\n"
        ));
    }
    tokio::fs::create_dir_all(&cfg.dir).await?;
    let path = cfg.dir.join("peers.conf");
    let tmp = path.with_extension("tmp");
    tokio::fs::write(&tmp, out).await?;
    tokio::fs::rename(&tmp, &path).await?;
    Ok(())
}

/// Configuration WireGuard à installer sur la base (wg-quick).
pub fn client_config(
    private_key: &str,
    address: &str,
    server_pub: &str,
    endpoint: &str,
    server_addr: &str,
) -> String {
    format!(
        "# Hub de RTK Community — tunnel de la base vers le caster\n\
         # Installation : copier dans /etc/wireguard/hub.conf puis `sudo systemctl enable --now wg-quick@hub`\n\
         [Interface]\nPrivateKey = {private_key}\nAddress = {address}/32\n\n\
         [Peer]\nPublicKey = {server_pub}\nEndpoint = {endpoint}\nAllowedIPs = {server_addr}/32\nPersistentKeepalive = 25\n"
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cles_et_adresses() {
        let (sk, pk) = keypair();
        assert_eq!((sk.len(), pk.len()), (44, 44));
        let cfg = VpnConfig {
            enabled: true,
            dir: "/tmp".into(),
            endpoint: None,
            subnet: "10.88.0".into(),
        };
        assert!(cfg.contains("10.88.0.17"));
        assert!(!cfg.contains("10.88.1.17"));
        assert!(!cfg.contains("10.88.0.999"));
        assert!(!cfg.contains("192.168.1.7"));
        let c = client_config(&sk, "10.88.0.2", &pk, "hub.example.org:51820", "10.88.0.1");
        assert!(c.contains("AllowedIPs = 10.88.0.1/32") && c.contains("Address = 10.88.0.2/32"));
    }
}
