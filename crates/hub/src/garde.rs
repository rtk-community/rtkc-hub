//! Sécurité par défaut (audit extérieur de novembre 2026, F-01 à F-04).
//!
//! - **Réseau local déclaré** (`HUB_ADMIN_NETWORKS`, défaut : les réseaux privés RFC 1918) : seul
//!   endroit d'où le mode sans connexion (`HUB_AUTH=off`) donne l'administration. En sont toujours
//!   retirés : le tunnel WireGuard (`WG_SUBNET`.0/24), les réseaux Docker du conteneur (dont sa
//!   passerelle, que voit le hub quand `docker-proxy` relaie un client IPv6 ou l'hôte lui-même) et
//!   les mandataires inverses déclarés.
//! - **Mandataire inverse** : une requête qui porte un en-tête de relais n'est crue que si elle
//!   vient d'un mandataire déclaré (`HUB_TRUSTED_PROXIES`) ; sinon, pas d'administration implicite.
//! - **Navigateur** (F-02) : `Host` attendu (contre la réassociation DNS) et, pour toute écriture
//!   ou ouverture de WebSocket, `Origin` du hub lui-même ou d'une liste déclarée
//!   (`HUB_ALLOWED_ORIGINS`). Le CORS n'est plus ouvert qu'à l'API publique des rovers, et jamais
//!   en mode sans connexion.

use crate::clientip::Net;
use axum::http::{HeaderMap, Method};
use std::net::{IpAddr, Ipv4Addr};

/// Réseau local déclaré par défaut : les trois plages privées IPv4 (RFC 1918).
pub const DEFAULT_ADMIN_NETWORKS: &str = "10.0.0.0/8,172.16.0.0/12,192.168.0.0/16";

/// En-têtes posés par un relais (mandataire inverse, frontal).
const RELAY_HEADERS: [&str; 5] = [
    "x-forwarded-for",
    "forwarded",
    "x-real-ip",
    "x-forwarded-host",
    "x-forwarded-proto",
];

/// Réseaux d'où le mode sans connexion accepte l'administration, et ceux qui en sont exclus.
#[derive(Debug, Clone, Default)]
pub struct AdminNets {
    pub allow: Vec<Net>,
    pub deny: Vec<Net>,
}

impl AdminNets {
    /// `allow` : réseau local déclaré ; `tunnel` : trois octets du tunnel (`10.88.0`) ;
    /// `docker` : réseaux du conteneur ; `proxies` : mandataires déclarés.
    pub fn new(allow: Vec<Net>, tunnel: &str, docker: &[Net], proxies: &[Net]) -> Self {
        let mut deny: Vec<Net> = Vec::new();
        if let Some(n) = Net::parse(&format!("{}.0/24", tunnel.trim().trim_end_matches('.'))) {
            deny.push(n);
        }
        deny.extend_from_slice(docker);
        deny.extend_from_slice(proxies);
        Self { allow, deny }
    }

    /// Adresse admise pour l'administration sans connexion. La boucle locale l'est toujours
    /// (dans un conteneur, ce n'est que le conteneur lui-même).
    pub fn allows(&self, ip: IpAddr) -> bool {
        let ip = canonical(ip);
        if ip.is_loopback() {
            return true;
        }
        if self.deny.iter().any(|n| n.contains(ip)) {
            return false;
        }
        self.allow.iter().any(|n| n.contains(ip))
    }
}

fn canonical(ip: IpAddr) -> IpAddr {
    match ip {
        IpAddr::V6(v6) => v6.to_ipv4_mapped().map(IpAddr::V4).unwrap_or(ip),
        v4 => v4,
    }
}

/// La requête est passée par un relais (un de ses en-têtes est présent).
pub fn relayed(h: &HeaderMap) -> bool {
    RELAY_HEADERS.iter().any(|k| h.contains_key(*k))
}

/// Adresse à qui le mode sans connexion donne l'administration, ou `None`.
///
/// Sans en-tête de relais : l'adresse de la connexion, si elle est du réseau local déclaré.
/// Avec un en-tête de relais : seulement si la connexion vient d'un mandataire déclaré, et alors
/// l'adresse du client qu'il annonce, avec la même règle. Un relais non déclaré n'est pas cru.
pub fn dev_admin(
    peer: Option<IpAddr>,
    headers: &HeaderMap,
    nets: &AdminNets,
    proxies: &[Net],
) -> Option<IpAddr> {
    let peer = canonical(peer?);
    if !relayed(headers) {
        return nets.allows(peer).then_some(peer);
    }
    if !proxies.iter().any(|n| n.contains(peer)) {
        return None;
    }
    let client = crate::clientip::resolve(Some(peer), headers, proxies)?;
    // L'en-tête manquait ou n'annonçait que des mandataires : on ne sait pas qui est derrière.
    if client == peer {
        return None;
    }
    nets.allows(client).then_some(client)
}

/// Réseaux du conteneur, lus dans `/proc/net/route` : passerelles et sous-réseaux directement
/// reliés. Seulement dans un conteneur Docker (`/.dockerenv`) : hors conteneur, le sous-réseau
/// relié est le réseau local lui-même.
pub fn docker_networks() -> Vec<Net> {
    if !std::path::Path::new("/.dockerenv").exists() {
        return Vec::new();
    }
    std::fs::read_to_string("/proc/net/route")
        .map(|t| parse_proc_route(&t))
        .unwrap_or_default()
}

/// Lecture de `/proc/net/route` (adresses en hexadécimal, ordre des octets de la machine).
pub fn parse_proc_route(text: &str) -> Vec<Net> {
    let ip = |h: &str| {
        u32::from_str_radix(h, 16)
            .ok()
            .map(|v| Ipv4Addr::from(v.to_le_bytes()))
    };
    let mut out: Vec<Net> = Vec::new();
    for line in text.lines().skip(1) {
        let f: Vec<&str> = line.split_whitespace().collect();
        if f.len() < 8 || f[0] == "lo" {
            continue;
        }
        let (Some(dst), Some(gw), Some(mask)) = (ip(f[1]), ip(f[2]), ip(f[7])) else {
            continue;
        };
        if !gw.is_unspecified() {
            if let Some(n) = Net::parse(&gw.to_string()) {
                out.push(n);
            }
        }
        if !dst.is_unspecified() {
            let prefix = u32::from(mask).count_ones();
            if let Some(n) = Net::parse(&format!("{dst}/{prefix}")) {
                out.push(n);
            }
        }
    }
    out.dedup();
    out
}

/// Nom d'hôte de l'en-tête `Host` (sans port, sans crochets IPv6), en minuscules.
pub fn host_name(host: &str) -> String {
    let h = host.trim();
    let name = if let Some(rest) = h.strip_prefix('[') {
        rest.split(']').next().unwrap_or("")
    } else if h.matches(':').count() > 1 {
        h
    } else {
        h.split(':').next().unwrap_or("")
    };
    name.trim_end_matches('.').to_ascii_lowercase()
}

/// `Host` attendu : adresse IP, nom sans point (`localhost`, nom de service Docker, nom de la
/// machine), nom en `.local`, ou nom déclaré (`HUB_ALLOWED_HOSTS`, nom public du hub, du frontal,
/// du caster). Un nom à point non déclaré est refusé : c'est la forme d'une réassociation DNS
/// (un site étranger dont le nom pointe soudain vers le hub).
pub fn host_allowed(host: &str, declared: &[String]) -> bool {
    let name = host_name(host);
    if name.is_empty() {
        return false;
    }
    if name.parse::<IpAddr>().is_ok() || !name.contains('.') || name.ends_with(".local") {
        return true;
    }
    declared.iter().any(|d| {
        let d = d.trim().trim_end_matches('.').to_ascii_lowercase();
        match d.strip_prefix("*.") {
            Some(suffix) => name.ends_with(&format!(".{suffix}")),
            None => d == name,
        }
    })
}

/// Partie « hôte[:port] » d'une origine (`https://hub.exemple:8443` → `hub.exemple:8443`), sans
/// port par défaut.
fn origin_authority(origin: &str) -> Option<String> {
    let (scheme, rest) = origin.trim().split_once("://")?;
    let auth = rest.split('/').next()?.to_ascii_lowercase();
    let default = match scheme.to_ascii_lowercase().as_str() {
        "http" => ":80",
        "https" => ":443",
        _ => return None,
    };
    Some(auth.strip_suffix(default).unwrap_or(&auth).to_string())
}

fn host_authority(host: &str) -> String {
    let h = host.trim().to_ascii_lowercase();
    for d in [":80", ":443"] {
        if let Some(s) = h.strip_suffix(d) {
            return s.to_string();
        }
    }
    h
}

/// Méthode qui écrit (ou ouverture de WebSocket, que le navigateur ne soumet pas au CORS).
pub fn is_write(method: &Method, headers: &HeaderMap) -> bool {
    !matches!(*method, Method::GET | Method::HEAD | Method::OPTIONS)
        || headers
            .get(axum::http::header::UPGRADE)
            .and_then(|v| v.to_str().ok())
            .is_some_and(|v| v.eq_ignore_ascii_case("websocket"))
}

/// Origine acceptée pour une écriture : celle du hub lui-même (même hôte et port que `Host`) ou
/// une origine déclarée. Sans `Origin` : un client qui n'est pas un navigateur (station, script,
/// application), sauf si `Sec-Fetch-Site` montre une requête d'un autre site.
pub fn origin_allowed(headers: &HeaderMap, allowed: &[String]) -> Result<(), &'static str> {
    let get = |k: &str| headers.get(k).and_then(|v| v.to_str().ok());
    match get("origin") {
        Some(o) => {
            if allowed
                .iter()
                .any(|a| a.trim_end_matches('/').eq_ignore_ascii_case(o.trim()))
            {
                return Ok(());
            }
            let same = match (origin_authority(o), get("host")) {
                (Some(a), Some(h)) => a == host_authority(h),
                _ => false,
            };
            if same {
                Ok(())
            } else {
                Err("origin_refused")
            }
        }
        None => match get("sec-fetch-site") {
            Some(s) if !matches!(s, "same-origin" | "none") => Err("origin_refused"),
            _ => Ok(()),
        },
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn nets() -> AdminNets {
        AdminNets::new(
            crate::clientip::parse_list(DEFAULT_ADMIN_NETWORKS),
            "10.88.0",
            &parse_proc_route(ROUTE),
            &crate::clientip::parse_list("172.31.254.2"),
        )
    }

    /// `/proc/net/route` d'un conteneur sur deux réseaux Docker (172.18.0.0/16, passerelle
    /// 172.18.0.1 ; 172.31.254.0/29).
    const ROUTE: &str =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n\
eth0\t00000000\t010012AC\t0003\t0\t0\t0\t00000000\t0\t0\t0\n\
eth0\t000012AC\t00000000\t0001\t0\t0\t0\t0000FFFF\t0\t0\t0\n\
eth1\t00FE1FAC\t00000000\t0001\t0\t0\t0\tF8FFFFFF\t0\t0\t0\n";

    #[test]
    fn routes_du_conteneur() {
        let n = parse_proc_route(ROUTE);
        let has = |s: &str| n.iter().any(|x| x.contains(s.parse().unwrap()));
        assert!(has("172.18.0.1") && has("172.18.9.9") && has("172.31.254.5"));
        assert!(!has("192.168.1.7"));
    }

    #[test]
    fn reseau_local_declare_sans_tunnel_ni_docker() {
        let n = nets();
        for ok in ["192.168.1.50", "10.0.0.5", "172.16.3.3", "127.0.0.1", "::1"] {
            assert!(n.allows(ok.parse().unwrap()), "{ok}");
        }
        for ko in [
            "10.88.0.7",    // tunnel WireGuard
            "172.18.0.1",   // passerelle Docker
            "172.18.0.4",   // autre conteneur
            "172.31.254.2", // frontal public (mandataire déclaré)
            "203.0.113.9",  // internet
            "fd00::1",      // IPv6 non déclaré
            "169.254.1.1",  // lien local
        ] {
            assert!(!n.allows(ko.parse().unwrap()), "{ko}");
        }
    }

    #[test]
    fn relais_cru_seulement_s_il_est_declare() {
        let n = nets();
        let proxies = crate::clientip::parse_list("192.168.1.2");
        let mut h = HeaderMap::new();
        h.insert("x-forwarded-for", "192.168.1.50".parse().unwrap());
        // Relais non déclaré : pas d'administration, quelle que soit l'adresse annoncée.
        assert_eq!(
            dev_admin(Some("192.168.1.3".parse().unwrap()), &h, &n, &proxies),
            None
        );
        // Relais déclaré : on regarde le client qu'il annonce.
        let n2 = AdminNets::new(n.allow.clone(), "10.88.0", &[], &proxies);
        assert_eq!(
            dev_admin(Some("192.168.1.2".parse().unwrap()), &h, &n2, &proxies),
            Some("192.168.1.50".parse().unwrap())
        );
        h.insert("x-forwarded-for", "203.0.113.9".parse().unwrap());
        assert_eq!(
            dev_admin(Some("192.168.1.2".parse().unwrap()), &h, &n2, &proxies),
            None
        );
        // En-tête de relais sans adresse : inconnu derrière le relais.
        let mut h = HeaderMap::new();
        h.insert("x-forwarded-proto", "https".parse().unwrap());
        assert_eq!(
            dev_admin(Some("192.168.1.2".parse().unwrap()), &h, &n2, &proxies),
            None
        );
    }

    #[test]
    fn host_attendu() {
        let declared = vec!["hub.exemple.fr".to_string(), "*.maison.lan".to_string()];
        for ok in [
            "192.168.1.7",
            "192.168.1.7:8443",
            "[::1]:8080",
            "localhost:8080",
            "backoffice:8080",
            "rtkc-hub.local",
            "hub.exemple.fr",
            "HUB.exemple.fr.:443",
            "pi.maison.lan",
        ] {
            assert!(host_allowed(ok, &declared), "{ok}");
        }
        for ko in ["attaquant.example", "hub.exemple.fr.attaquant.example", ""] {
            assert!(!host_allowed(ko, &declared), "{ko}");
        }
    }

    #[test]
    fn origine_du_hub_ou_declaree() {
        fn h(pairs: &[(&'static str, &str)]) -> HeaderMap {
            let mut m = HeaderMap::new();
            for (k, v) in pairs {
                m.insert(*k, v.parse().unwrap());
            }
            m
        }
        let allowed = vec!["https://outil.exemple.fr".to_string()];
        assert!(origin_allowed(
            &h(&[("origin", "http://192.168.1.7"), ("host", "192.168.1.7")]),
            &allowed
        )
        .is_ok());
        assert!(origin_allowed(
            &h(&[
                ("origin", "https://192.168.1.7:8443"),
                ("host", "192.168.1.7:8443")
            ]),
            &allowed
        )
        .is_ok());
        assert!(origin_allowed(
            &h(&[
                ("origin", "https://outil.exemple.fr"),
                ("host", "192.168.1.7")
            ]),
            &allowed
        )
        .is_ok());
        // Pas de navigateur : pas d'origine.
        assert!(origin_allowed(&h(&[("host", "192.168.1.7")]), &allowed).is_ok());
        for bad in [
            h(&[("origin", "https://site.example"), ("host", "192.168.1.7")]),
            h(&[("origin", "null"), ("host", "192.168.1.7")]),
            h(&[("origin", "http://192.168.1.7:81"), ("host", "192.168.1.7")]),
            h(&[("sec-fetch-site", "cross-site"), ("host", "192.168.1.7")]),
        ] {
            assert!(origin_allowed(&bad, &allowed).is_err(), "{bad:?}");
        }
    }
}
