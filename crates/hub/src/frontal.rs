//! Surveillance du frontal public (contrat des rovers R12) : le certificat servi sur 443 pour
//! chaque nom public (`PUBLIC_API_NAME`, `PUBLIC_NTRIP_NAME`).
//!
//! Le renouvellement Let's Encrypt (service `certbot`) peut échouer en silence : nom DNS qui ne
//! pointe plus sur le serveur, port 80 fermé, quota. Les rovers en TLS tomberaient à l'échéance.
//! Le back-office lit donc le certificat réellement servi (sans le vérifier : on veut le voir même
//! s'il est faux) et lève une alerte :
//! - `frontal:cert:<nom>` : échéance à moins de 21 jours (avertissement), 7 jours ou dépassée
//!   (critique), ou certificat provisoire autosigné encore servi une heure après le démarrage ;
//! - `frontal:down` : frontal injoignable.
//!
//! `HUB_FRONTAL_CHECK` : adresse du frontal vue du back-office. Défaut historique
//! `172.31.254.2:443`, soit `<FRONTAL_SUBNET_PREFIX>.2:443` (préfixe `172.31.254` si la
//! variable est absente), posée par `install.sh --vps` avec le frontal. Vide : rien n'est surveillé.

use std::io::Write;
use std::net::{SocketAddr, TcpStream, ToSocketAddrs};
use std::sync::Arc;
use std::time::Duration;

use rustls::client::danger::{HandshakeSignatureValid, ServerCertVerified, ServerCertVerifier};
use rustls::crypto::{verify_tls12_signature, verify_tls13_signature, CryptoProvider};
use rustls::pki_types::{CertificateDer, ServerName, UnixTime};
use rustls::{DigitallySignedStruct, SignatureScheme};
use sqlx::PgPool;

use crate::alerts::{self, Level};

/// Échéance proche : avertissement puis critique (jours).
pub const WARN_DAYS: i64 = 21;
pub const CRIT_DAYS: i64 = 7;
/// Délai de grâce pour le premier certificat Let's Encrypt (s).
pub const PROVISIONAL_GRACE_S: u64 = 3600;
const DOWN_ALERT: &str = "frontal:down";

/// Certificat servi par le frontal pour un nom.
#[derive(Debug, Clone, PartialEq)]
pub struct CertInfo {
    pub not_after_unix: i64,
    pub issuer: String,
    pub subject: String,
    /// Émetteur = sujet : le certificat provisoire du frontal (avant Let's Encrypt).
    pub self_signed: bool,
}

/// Vérificateur qui accepte tout : on lit le certificat servi, on ne s'y fie pas.
#[derive(Debug)]
struct AcceptAll(Arc<CryptoProvider>);

impl ServerCertVerifier for AcceptAll {
    fn verify_server_cert(
        &self,
        _end_entity: &CertificateDer<'_>,
        _intermediates: &[CertificateDer<'_>],
        _server_name: &ServerName<'_>,
        _ocsp: &[u8],
        _now: UnixTime,
    ) -> Result<ServerCertVerified, rustls::Error> {
        Ok(ServerCertVerified::assertion())
    }
    fn verify_tls12_signature(
        &self,
        message: &[u8],
        cert: &CertificateDer<'_>,
        dss: &DigitallySignedStruct,
    ) -> Result<HandshakeSignatureValid, rustls::Error> {
        verify_tls12_signature(
            message,
            cert,
            dss,
            &self.0.signature_verification_algorithms,
        )
    }
    fn verify_tls13_signature(
        &self,
        message: &[u8],
        cert: &CertificateDer<'_>,
        dss: &DigitallySignedStruct,
    ) -> Result<HandshakeSignatureValid, rustls::Error> {
        verify_tls13_signature(
            message,
            cert,
            dss,
            &self.0.signature_verification_algorithms,
        )
    }
    fn supported_verify_schemes(&self) -> Vec<SignatureScheme> {
        self.0.signature_verification_algorithms.supported_schemes()
    }
}

/// Lit le certificat servi à `addr` pour le nom `name` (SNI). Bloquant (délais de 10 s).
pub fn peer_cert(addr: &str, name: &str) -> anyhow::Result<CertInfo> {
    let provider = Arc::new(rustls::crypto::ring::default_provider());
    let cfg = rustls::ClientConfig::builder_with_provider(provider.clone())
        .with_safe_default_protocol_versions()?
        .dangerous()
        .with_custom_certificate_verifier(Arc::new(AcceptAll(provider)))
        .with_no_client_auth();
    let sa: SocketAddr = addr
        .to_socket_addrs()?
        .next()
        .ok_or_else(|| anyhow::anyhow!("adresse introuvable : {addr}"))?;
    let mut sock = TcpStream::connect_timeout(&sa, Duration::from_secs(10))?;
    sock.set_read_timeout(Some(Duration::from_secs(10)))?;
    sock.set_write_timeout(Some(Duration::from_secs(10)))?;
    let mut conn =
        rustls::ClientConnection::new(Arc::new(cfg), ServerName::try_from(name.to_string())?)?;
    while conn.is_handshaking() {
        conn.complete_io(&mut sock)?;
    }
    let der = conn
        .peer_certificates()
        .and_then(|c| c.first())
        .ok_or_else(|| anyhow::anyhow!("aucun certificat servi"))?
        .to_vec();
    conn.send_close_notify();
    let _ = conn.complete_io(&mut sock);
    let _ = sock.flush();
    let (_, x) = x509_parser::parse_x509_certificate(&der)
        .map_err(|e| anyhow::anyhow!("certificat illisible : {e}"))?;
    let issuer = x.issuer().to_string();
    let subject = x.subject().to_string();
    Ok(CertInfo {
        not_after_unix: x.validity().not_after.timestamp(),
        self_signed: issuer == subject,
        issuer,
        subject,
    })
}

/// Alerte due pour ce certificat (`provisional_late` : le délai de grâce du premier certificat
/// est passé).
pub fn verdict(c: &CertInfo, now_unix: i64, provisional_late: bool) -> Option<(Level, String)> {
    let days = (c.not_after_unix - now_unix).div_euclid(86_400);
    if c.not_after_unix <= now_unix {
        return Some((Level::Critical, "certificat public expiré : les rovers en TLS sont refusés ; vérifier le service certbot (nom DNS, port 80)".into()));
    }
    if c.self_signed && provisional_late {
        return Some((Level::Warning, "certificat provisoire autosigné encore servi : Let's Encrypt n'a rien délivré (nom DNS vers ce serveur ? port 80 joignable ? journal du service certbot)".into()));
    }
    if days < CRIT_DAYS {
        return Some((Level::Critical, format!("certificat public : échéance dans {days} jour(s), renouvellement en échec (journal du service certbot)")));
    }
    if days < WARN_DAYS {
        return Some((Level::Warning, format!("certificat public : échéance dans {days} jours, renouvellement pas encore fait (Let's Encrypt renouvelle à 30 jours)")));
    }
    None
}

/// Noms publics à surveiller, et adresse du frontal (`None` : pas de frontal).
pub fn targets() -> Option<(String, Vec<String>)> {
    let addr = std::env::var("HUB_FRONTAL_CHECK")
        .ok()
        .filter(|a| !a.trim().is_empty())?;
    let names: Vec<String> = ["PUBLIC_API_NAME", "PUBLIC_NTRIP_NAME"]
        .iter()
        .filter_map(|k| std::env::var(k).ok())
        .map(|n| n.trim().to_string())
        .filter(|n| !n.is_empty())
        .collect();
    (!names.is_empty()).then(|| (addr.trim().to_string(), names))
}

/// Un passage : lit chaque certificat, lève ou résout les alertes.
pub async fn check_once(pool: &PgPool, addr: &str, names: &[String], provisional_late: bool) {
    let now = horodate::Horodate::now().timestamp();
    let mut reached = false;
    for name in names {
        let (a, n) = (addr.to_string(), name.clone());
        let res = tokio::task::spawn_blocking(move || peer_cert(&a, &n))
            .await
            .unwrap_or_else(|e| Err(anyhow::anyhow!("{e}")));
        let key = format!("frontal:cert:{name}");
        match res {
            Ok(c) => {
                reached = true;
                match verdict(&c, now, provisional_late) {
                    Some((level, msg)) => {
                        alerts::raise(pool, &key, level, "frontal", None, &format!("{name} : {msg}"), Some(serde_json::json!({"name": name, "not_after_unix": c.not_after_unix, "issuer": c.issuer}))).await;
                    }
                    None => {
                        alerts::resolve(pool, &key).await;
                    }
                }
            }
            Err(e) => tracing::warn!("frontal public ({addr}, {name}) : {e:#}"),
        }
    }
    if reached {
        alerts::resolve(pool, DOWN_ALERT).await;
    } else {
        alerts::raise(
            pool,
            DOWN_ALERT,
            Level::Warning,
            "frontal",
            None,
            &format!(
                "frontal public injoignable ({addr}) : NTRIP en TLS et API des rovers hors service"
            ),
            None,
        )
        .await;
    }
}

/// Surveillance en tâche de fond : premier passage après 5 min, puis toutes les 6 h.
pub fn spawn(pool: PgPool) {
    let Some((addr, names)) = targets() else {
        return;
    };
    tracing::info!("frontal public surveillé : {addr} ({})", names.join(", "));
    let started = std::time::Instant::now();
    tokio::spawn(async move {
        tokio::time::sleep(Duration::from_secs(300)).await;
        loop {
            let late = started.elapsed().as_secs() >= PROVISIONAL_GRACE_S;
            check_once(&pool, &addr, &names, late).await;
            tokio::time::sleep(Duration::from_secs(if late { 6 * 3600 } else { 900 })).await;
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cert(days_left: i64, self_signed: bool) -> CertInfo {
        CertInfo {
            not_after_unix: 1_000_000 + days_left * 86_400 + 60,
            issuer: if self_signed {
                "CN=x".into()
            } else {
                "CN=R11, O=Let's Encrypt".into()
            },
            subject: "CN=x".into(),
            self_signed,
        }
    }

    #[test]
    fn echeances() {
        assert!(verdict(&cert(60, false), 1_000_000, true).is_none());
        let (l, m) = verdict(&cert(20, false), 1_000_000, true).unwrap();
        assert_eq!(l, Level::Warning, "{m}");
        let (l, _) = verdict(&cert(6, false), 1_000_000, true).unwrap();
        assert_eq!(l, Level::Critical);
        let (l, m) = verdict(&cert(-1, false), 1_000_000, true).unwrap();
        assert!(l == Level::Critical && m.contains("expiré"), "{m}");
        // Certificat provisoire : toléré pendant le délai de grâce, signalé ensuite.
        assert!(verdict(&cert(6, true), 1_000_000, false).map(|v| v.0) == Some(Level::Critical));
        assert!(verdict(&cert(60, true), 1_000_000, false).is_none());
        assert!(verdict(&cert(60, true), 1_000_000, true)
            .unwrap()
            .1
            .contains("provisoire"));
    }

    /// Certificat lu sur un vrai serveur TLS local (rustls), pour le nom demandé.
    #[test]
    fn lecture_du_certificat_servi() {
        let kp = rcgen::KeyPair::generate().unwrap();
        let params = rcgen::CertificateParams::new(vec!["api.essai.test".to_string()]).unwrap();
        let cert_der = params.self_signed(&kp).unwrap().der().clone();
        let key = rustls::pki_types::PrivateKeyDer::try_from(kp.serialize_der()).unwrap();
        let provider = Arc::new(rustls::crypto::ring::default_provider());
        let scfg = Arc::new(
            rustls::ServerConfig::builder_with_provider(provider)
                .with_safe_default_protocol_versions()
                .unwrap()
                .with_no_client_auth()
                .with_single_cert(vec![cert_der], key)
                .unwrap(),
        );
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = l.local_addr().unwrap().to_string();
        let th = std::thread::spawn(move || {
            let (mut s, _) = l.accept().unwrap();
            let mut c = rustls::ServerConnection::new(scfg).unwrap();
            while c.is_handshaking() {
                if c.complete_io(&mut s).is_err() {
                    return;
                }
            }
            let _ = c.complete_io(&mut s);
        });
        let info = peer_cert(&addr, "api.essai.test").unwrap();
        th.join().unwrap();
        assert!(info.self_signed, "{info:?}");
        let days = (info.not_after_unix - horodate::Horodate::now().timestamp()) / 86_400;
        assert!(days > 300, "{days}");
        assert!(peer_cert("127.0.0.1:1", "x.test").is_err());
    }
}
