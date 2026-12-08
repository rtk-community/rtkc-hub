//! Adresse du client pour les quotas (contrat R11) et l'empreinte des rapports anonymes
//! (document 15). Par défaut, l'adresse de la connexion TCP. Derrière un mandataire inverse de
//! confiance (`HUB_TRUSTED_PROXIES` : adresses ou réseaux CIDR séparés par des virgules), l'adresse
//! est prise dans `X-Forwarded-For`, de droite à gauche, en sautant les mandataires de confiance.
//! Un en-tête venu d'une adresse qui n'est pas de confiance est ignoré (pas d'usurpation possible).
//!
//! Les contrôles de sécurité (mode sans authentification, HTTPS obligatoire) restent fondés sur
//! l'adresse de la connexion, jamais sur cet en-tête.

use axum::http::{Extensions, HeaderMap};
use std::net::{IpAddr, SocketAddr};
use std::sync::OnceLock;

#[derive(Debug, Clone, PartialEq)]
pub struct Net {
    addr: IpAddr,
    prefix: u8,
}

impl Net {
    pub fn parse(s: &str) -> Option<Net> {
        let s = s.trim();
        let (a, p) = match s.split_once('/') {
            Some((a, p)) => (a, Some(p.parse::<u8>().ok()?)),
            None => (s, None),
        };
        let addr: IpAddr = a.parse().ok()?;
        let max = if addr.is_ipv4() { 32 } else { 128 };
        let prefix = p.unwrap_or(max);
        (prefix <= max).then_some(Net { addr, prefix })
    }

    pub fn contains(&self, ip: IpAddr) -> bool {
        let ip = canonical(ip);
        match (self.addr, ip) {
            (IpAddr::V4(n), IpAddr::V4(i)) => {
                let m = if self.prefix == 0 {
                    0
                } else {
                    u32::MAX << (32 - self.prefix)
                };
                (u32::from(n) & m) == (u32::from(i) & m)
            }
            (IpAddr::V6(n), IpAddr::V6(i)) => {
                let m = if self.prefix == 0 {
                    0
                } else {
                    u128::MAX << (128 - self.prefix)
                };
                (u128::from(n) & m) == (u128::from(i) & m)
            }
            _ => false,
        }
    }
}

/// IPv4 vue en IPv6 (`::ffff:a.b.c.d`) ramenée à IPv4.
fn canonical(ip: IpAddr) -> IpAddr {
    match ip {
        IpAddr::V6(v6) => v6.to_ipv4_mapped().map(IpAddr::V4).unwrap_or(ip),
        v4 => v4,
    }
}

pub fn parse_list(s: &str) -> Vec<Net> {
    s.split(',')
        .filter(|x| !x.trim().is_empty())
        .filter_map(|x| {
            let n = Net::parse(x);
            if n.is_none() {
                tracing::warn!("HUB_TRUSTED_PROXIES : « {} » ignoré", x.trim());
            }
            n
        })
        .collect()
}

/// Mandataires inverses déclarés (`HUB_TRUSTED_PROXIES`).
pub fn trusted() -> &'static [Net] {
    static T: OnceLock<Vec<Net>> = OnceLock::new();
    T.get_or_init(|| parse_list(&std::env::var("HUB_TRUSTED_PROXIES").unwrap_or_default()))
}

/// Adresse retenue pour `peer` et les en-têtes donnés, avec la liste de confiance `trusted`.
pub fn resolve(peer: Option<IpAddr>, headers: &HeaderMap, trusted: &[Net]) -> Option<IpAddr> {
    let peer = canonical(peer?);
    if !trusted.iter().any(|n| n.contains(peer)) {
        return Some(peer);
    }
    let chain: Vec<IpAddr> = headers
        .get_all("x-forwarded-for")
        .iter()
        .filter_map(|v| v.to_str().ok())
        .flat_map(|v| v.split(','))
        .map(|x| x.trim().parse::<IpAddr>().ok().map(canonical))
        .collect::<Option<Vec<_>>>()
        .unwrap_or_default();
    // De droite à gauche : la première adresse qui n'est pas un mandataire de confiance.
    chain
        .iter()
        .rev()
        .find(|ip| !trusted.iter().any(|n| n.contains(**ip)))
        .copied()
        .or(Some(peer))
}

/// Adresse du client d'une requête (quotas, empreinte des rapports anonymes).
pub fn client_ip(ext: &Extensions, headers: &HeaderMap) -> Option<IpAddr> {
    let peer = ext
        .get::<axum::extract::ConnectInfo<SocketAddr>>()
        .map(|c| c.0.ip());
    resolve(peer, headers, trusted())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn h(v: &str) -> HeaderMap {
        let mut m = HeaderMap::new();
        m.insert("x-forwarded-for", v.parse().unwrap());
        m
    }

    #[test]
    fn mandataires() {
        let t = parse_list("127.0.0.1, 172.16.0.0/12,  bad, ::1");
        assert_eq!(t.len(), 3);
        let ip = |s: &str| s.parse::<IpAddr>().ok();
        // Connexion directe : l'en-tête est ignoré (usurpation impossible).
        assert_eq!(
            resolve(ip("203.0.113.9"), &h("1.2.3.4"), &t),
            ip("203.0.113.9")
        );
        // Derrière le mandataire de Docker : adresse réelle prise dans l'en-tête.
        assert_eq!(
            resolve(ip("172.18.0.1"), &h("198.51.100.7"), &t),
            ip("198.51.100.7")
        );
        // Une adresse forgée par le client à gauche n'est pas retenue.
        assert_eq!(
            resolve(ip("127.0.0.1"), &h("1.2.3.4, 198.51.100.7, 172.18.0.5"), &t),
            ip("198.51.100.7")
        );
        // En-tête absent ou illisible : l'adresse du mandataire.
        assert_eq!(
            resolve(ip("127.0.0.1"), &HeaderMap::new(), &t),
            ip("127.0.0.1")
        );
        assert_eq!(
            resolve(ip("127.0.0.1"), &h("pas-une-adresse"), &t),
            ip("127.0.0.1")
        );
        // IPv4 vue en IPv6.
        assert_eq!(
            resolve(ip("::ffff:172.18.0.1"), &h("198.51.100.7"), &t),
            ip("198.51.100.7")
        );
        assert!(Net::parse("10.0.0.0/33").is_none());
    }
}
