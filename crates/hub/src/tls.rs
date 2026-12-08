//! HTTPS de l'API des stations (docs/contrat-api/13-transport.md) : une autorité de certification
//! propre au hub et un certificat serveur à durée courte, renouvelé automatiquement. La clé privée
//! de l'AC ne quitte jamais le hub ; seul son certificat (public) est remis aux stations.
//!
//! Durcissement (revue du 1/11/2026) :
//! - une seule source de vérité par élément, écrite d'un bloc : `ca-bundle.json` (certificat et clé
//!   de l'AC, 0600) et `server-bundle.json` (certificat, clé, adresses, empreinte de l'AC, 0600) ;
//!   `ca.pem` n'est qu'une copie publique, réécrite à chaque démarrage depuis le lot ;
//! - écriture atomique : fichier temporaire synchronisé, renommage, synchronisation du dossier ;
//! - l'AC n'est créée que dans un dossier **neuf** ; un état partiel ou illisible, une clé qui ne
//!   correspond pas à son certificat ou un certificat qui n'est pas une AC font **refuser** le
//!   démarrage du HTTPS (aucune régénération silencieuse) ; changer d'AC est une décision de
//!   l'opérateur (supprimer le dossier) ;
//! - le certificat serveur n'est repris que s'il est signé par l'AC courante (empreinte, émetteur,
//!   signature vérifiée), si sa clé lui correspond et s'il porte les adresses demandées ; sinon il
//!   est réémis par l'AC courante.
//!
//! Hors portée : coupure d'alimentation pendant l'écriture (le système de fichiers peut perdre le
//! dernier lot ; le précédent reste alors en place ou le dossier est refusé, jamais une AC neuve).

use rcgen::{
    BasicConstraints, CertificateParams, DistinguishedName, DnType, ExtendedKeyUsagePurpose, IsCa,
    Issuer, KeyPair, KeyUsagePurpose, SanType,
};
use serde::{Deserialize, Serialize};
use std::net::IpAddr;
use std::path::{Path, PathBuf};
use time::{Duration, OffsetDateTime};

/// Durée du certificat serveur et marge de renouvellement.
pub const SERVER_DAYS: i64 = 90;
pub const RENEW_BEFORE_DAYS: i64 = 30;
const CA_DAYS: i64 = 3650;
/// Profil du certificat serveur : un certificat émis selon un profil antérieur est réémis.
/// 2 : Authority Key Identifier (exigé par la vérification stricte de Python 3.13 et OpenSSL 3).
pub const SERVER_PROFILE: u32 = 2;

pub const CA_NAME: &str = "Hub de RTK Community - AC de station";

const CA_BUNDLE: &str = "ca-bundle.json";
const SERVER_BUNDLE: &str = "server-bundle.json";
const CA_PUBLIC: &str = "ca.pem";
/// Disposition antérieure (commit b184f97) : reprise vérifiée de l'AC, puis retrait.
const LEGACY: [&str; 4] = ["ca.key", "server.pem", "server.key", "server.json"];

#[derive(Debug, Clone, Serialize, Deserialize)]
struct CaBundle {
    version: u32,
    ca_cert_pem: String,
    ca_key_pem: String,
    created_at: i64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct ServerBundle {
    version: u32,
    cert_pem: String,
    key_pem: String,
    #[serde(flatten)]
    meta: ServerMeta,
}

/// Ce qui peut être montré (jamais de clé).
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct ServerMeta {
    pub sans: Vec<String>,
    /// Fin de validité (secondes Unix).
    pub not_after: i64,
    pub issued_at: i64,
    pub profile: u32,
    pub ca_fingerprint_sha256: String,
}

/// Ce que le hub sert et remet.
#[derive(Debug, Clone)]
pub struct Material {
    pub ca_pem: String,
    pub ca_fingerprint_sha256: String,
    pub server_cert_pem: String,
    pub server_key_pem: String,
    pub meta: ServerMeta,
    /// Le certificat serveur vient d'être (ré)émis.
    pub renewed: bool,
}

fn path(dir: &Path, f: &str) -> PathBuf {
    dir.join(f)
}

/// Écriture atomique : temporaire synchronisé, renommage, synchronisation du dossier.
fn write_file(p: &Path, data: &[u8], mode: u32) -> anyhow::Result<()> {
    use std::io::Write;
    let tmp = p.with_extension("tmp");
    {
        let mut f = std::fs::File::create(&tmp)?;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            f.set_permissions(std::fs::Permissions::from_mode(mode))?;
        }
        f.write_all(data)?;
        f.sync_all()?;
    }
    std::fs::rename(&tmp, p)?;
    sync_dir(p.parent().unwrap_or(Path::new(".")))?;
    Ok(())
}

fn sync_dir(dir: &Path) -> anyhow::Result<()> {
    #[cfg(unix)]
    std::fs::File::open(dir)?.sync_all()?;
    Ok(())
}

fn remove_synced(p: &Path) -> anyhow::Result<()> {
    if p.exists() {
        std::fs::remove_file(p)?;
        sync_dir(p.parent().unwrap_or(Path::new(".")))?;
    }
    Ok(())
}

fn der_of(pem_str: &str) -> anyhow::Result<Vec<u8>> {
    Ok(pem::parse(pem_str)
        .map_err(|e| anyhow::anyhow!("certificat illisible : {e}"))?
        .into_contents())
}

/// Empreinte SHA-256 du certificat (DER), en hexadécimal séparé par « : ».
pub fn fingerprint(pem_str: &str) -> anyhow::Result<String> {
    let der = der_of(pem_str)?;
    let d = ring::digest::digest(&ring::digest::SHA256, &der);
    Ok(d.as_ref()
        .iter()
        .map(|b| format!("{b:02X}"))
        .collect::<Vec<_>>()
        .join(":"))
}

fn parse_sans(sans: &[String]) -> anyhow::Result<Vec<SanType>> {
    sans.iter()
        .map(|s| {
            s.parse::<IpAddr>()
                .map(SanType::IpAddress)
                .map_err(|_| anyhow::anyhow!("HUB_TLS_SANS : adresse IP attendue, « {s} »"))
        })
        .collect()
}

fn now() -> OffsetDateTime {
    OffsetDateTime::now_utc()
}

/// L'AC du lot est-elle cohérente : certificat d'AC, clé correspondante ?
fn check_ca(b: &CaBundle) -> anyhow::Result<KeyPair> {
    let key = KeyPair::from_pem(&b.ca_key_pem)
        .map_err(|e| anyhow::anyhow!("clé de l'AC illisible : {e}"))?;
    let der = der_of(&b.ca_cert_pem)?;
    let (_, cert) = x509_parser::parse_x509_certificate(&der)
        .map_err(|e| anyhow::anyhow!("certificat de l'AC illisible : {e}"))?;
    if !cert.is_ca() {
        anyhow::bail!("le certificat de l'AC n'est pas un certificat d'autorité");
    }
    if cert.public_key().subject_public_key.data.as_ref() != key.public_key_raw() {
        anyhow::bail!("la clé de l'AC ne correspond pas à son certificat");
    }
    cert.verify_signature(None)
        .map_err(|e| anyhow::anyhow!("signature du certificat de l'AC invalide : {e}"))?;
    Ok(key)
}

/// Le certificat serveur du lot est-il bien émis par cette AC, pour ces adresses, avec sa clé ?
fn server_matches(s: &ServerBundle, ca_pem: &str, fp: &str, sans: &[String]) -> bool {
    let check = || -> anyhow::Result<bool> {
        if s.version != 1
            || s.meta.ca_fingerprint_sha256 != fp
            || s.meta.sans != sans
            || s.meta.profile != SERVER_PROFILE
            || s.meta.not_after - now().unix_timestamp() <= RENEW_BEFORE_DAYS * 86_400
        {
            return Ok(false);
        }
        let ca_der = der_of(ca_pem)?;
        let (_, ca) = x509_parser::parse_x509_certificate(&ca_der)?;
        let der = der_of(&s.cert_pem)?;
        let (_, cert) = x509_parser::parse_x509_certificate(&der)?;
        if cert.issuer() != ca.subject() || cert.verify_signature(Some(ca.public_key())).is_err() {
            return Ok(false);
        }
        let key = KeyPair::from_pem(&s.key_pem)?;
        Ok(
            cert.public_key().subject_public_key.data.as_ref() == key.public_key_raw()
                && cert.validity().not_after.timestamp() == s.meta.not_after,
        )
    };
    check().unwrap_or(false)
}

fn new_ca() -> anyhow::Result<CaBundle> {
    let key = KeyPair::generate()?;
    let mut p = CertificateParams::new(Vec::<String>::new())?;
    let mut dn = DistinguishedName::new();
    dn.push(DnType::CommonName, CA_NAME);
    p.distinguished_name = dn;
    p.is_ca = IsCa::Ca(BasicConstraints::Constrained(0));
    p.key_usages = vec![
        KeyUsagePurpose::KeyCertSign,
        KeyUsagePurpose::CrlSign,
        KeyUsagePurpose::DigitalSignature,
    ];
    p.not_before = now() - Duration::hours(1);
    p.not_after = now() + Duration::days(CA_DAYS);
    let cert = p.self_signed(&key)?;
    Ok(CaBundle {
        version: 1,
        ca_cert_pem: cert.pem(),
        ca_key_pem: key.serialize_pem(),
        created_at: now().unix_timestamp(),
    })
}

/// Lit, reprend ou crée l'AC selon l'état du dossier ; refuse tout état partiel.
fn load_ca(dir: &Path) -> anyhow::Result<(CaBundle, KeyPair)> {
    let refuse = |why: String| -> anyhow::Error {
        anyhow::anyhow!(
            "HTTPS des stations refusé : {why}. Restaurer le dossier {} depuis une sauvegarde, ou \
             décider une nouvelle AC (arrêter le back-office, vider ce dossier, redémarrer, remettre \
             la nouvelle AC à toutes les stations)",
            dir.display()
        )
    };
    let bundle_path = path(dir, CA_BUNDLE);
    if bundle_path.exists() {
        let raw = std::fs::read_to_string(&bundle_path)
            .map_err(|e| refuse(format!("{CA_BUNDLE} illisible ({e})")))?;
        let b: CaBundle = serde_json::from_str(&raw)
            .map_err(|e| refuse(format!("{CA_BUNDLE} invalide ({e})")))?;
        if b.version != 1 {
            return Err(refuse(format!(
                "{CA_BUNDLE} : version {} inconnue",
                b.version
            )));
        }
        let key = check_ca(&b).map_err(|e| refuse(e.to_string()))?;
        return Ok((b, key));
    }
    // Disposition antérieure (ca.pem + ca.key) : reprise vérifiée, jamais une AC neuve.
    let (pem_p, key_p) = (path(dir, CA_PUBLIC), path(dir, "ca.key"));
    if key_p.exists() {
        let c = std::fs::read_to_string(&pem_p)
            .map_err(|e| refuse(format!("ca.key sans ca.pem lisible ({e})")))?;
        let k = std::fs::read_to_string(&key_p)
            .map_err(|e| refuse(format!("ca.key illisible ({e})")))?;
        let b = CaBundle {
            version: 1,
            ca_cert_pem: c,
            ca_key_pem: k,
            created_at: now().unix_timestamp(),
        };
        let key = check_ca(&b).map_err(|e| refuse(e.to_string()))?;
        write_file(&bundle_path, serde_json::to_string(&b)?.as_bytes(), 0o600)?;
        for f in LEGACY {
            remove_synced(&path(dir, f))?;
        }
        tracing::info!(
            "AC du hub reprise de l'ancienne disposition (ca.pem, ca.key) dans {CA_BUNDLE}"
        );
        return Ok((b, key));
    }
    // Dossier neuf seulement : aucun de nos fichiers.
    let present: Vec<&str> = [CA_PUBLIC, SERVER_BUNDLE]
        .into_iter()
        .chain(LEGACY)
        .filter(|f| path(dir, f).exists())
        .collect();
    if !present.is_empty() {
        return Err(refuse(format!(
            "état partiel ({} présent(s) sans {CA_BUNDLE})",
            present.join(", ")
        )));
    }
    let b = new_ca()?;
    write_file(&bundle_path, serde_json::to_string(&b)?.as_bytes(), 0o600)?;
    tracing::info!(
        "autorité de certification du hub créée dans {}",
        dir.display()
    );
    let key = check_ca(&b)?;
    Ok((b, key))
}

/// Prépare le HTTPS : AC (lue, reprise ou créée dans un dossier neuf), certificat serveur repris
/// s'il est cohérent avec elle, sinon réémis.
pub fn ensure(dir: &Path, sans: &[String]) -> anyhow::Result<Material> {
    std::fs::create_dir_all(dir)?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        // Dossier lisible : la copie publique de l'AC est à remettre aux stations ; les lots
        // contenant des clés sont en 0600.
        std::fs::set_permissions(dir, std::fs::Permissions::from_mode(0o755))?;
    }
    let san_types = parse_sans(sans)?;
    let (ca, ca_key) = load_ca(dir)?;
    let fp = fingerprint(&ca.ca_cert_pem)?;
    // Copie publique de l'AC, toujours celle du lot.
    if std::fs::read_to_string(path(dir, CA_PUBLIC))
        .ok()
        .as_deref()
        != Some(ca.ca_cert_pem.as_str())
    {
        write_file(&path(dir, CA_PUBLIC), ca.ca_cert_pem.as_bytes(), 0o644)?;
    }
    let existing: Option<ServerBundle> = std::fs::read_to_string(path(dir, SERVER_BUNDLE))
        .ok()
        .and_then(|s| serde_json::from_str(&s).ok());
    if let Some(s) = existing {
        if server_matches(&s, &ca.ca_cert_pem, &fp, sans) {
            return Ok(Material {
                ca_pem: ca.ca_cert_pem,
                ca_fingerprint_sha256: fp,
                server_cert_pem: s.cert_pem,
                server_key_pem: s.key_pem,
                meta: s.meta,
                renewed: false,
            });
        }
    }
    let key = KeyPair::generate()?;
    let mut p = CertificateParams::new(Vec::<String>::new())?;
    let mut dn = DistinguishedName::new();
    dn.push(DnType::CommonName, "Hub de RTK Community");
    p.distinguished_name = dn;
    p.subject_alt_names = san_types;
    p.is_ca = IsCa::ExplicitNoCa;
    p.key_usages = vec![KeyUsagePurpose::DigitalSignature];
    p.extended_key_usages = vec![ExtendedKeyUsagePurpose::ServerAuth];
    p.use_authority_key_identifier_extension = true;
    let issued = now();
    p.not_before = issued - Duration::hours(1);
    p.not_after = issued + Duration::days(SERVER_DAYS);
    let issuer = Issuer::from_ca_cert_pem(&ca.ca_cert_pem, &ca_key)?;
    let cert = p.signed_by(&key, &issuer)?;
    let meta = ServerMeta {
        sans: sans.to_vec(),
        not_after: p.not_after.unix_timestamp(),
        issued_at: issued.unix_timestamp(),
        profile: SERVER_PROFILE,
        ca_fingerprint_sha256: fp.clone(),
    };
    let b = ServerBundle {
        version: 1,
        cert_pem: cert.pem(),
        key_pem: key.serialize_pem(),
        meta,
    };
    write_file(
        &path(dir, SERVER_BUNDLE),
        serde_json::to_string(&b)?.as_bytes(),
        0o600,
    )?;
    tracing::info!(
        "certificat serveur émis pour {} (valable {SERVER_DAYS} jours)",
        sans.join(", ")
    );
    Ok(Material {
        ca_pem: ca.ca_cert_pem,
        ca_fingerprint_sha256: fp,
        server_cert_pem: b.cert_pem,
        server_key_pem: b.key_pem,
        meta: b.meta,
        renewed: true,
    })
}

/// Lecture seule pour l'interface : certificat de l'AC, empreinte, adresses et échéance (jamais de
/// clé).
pub fn public_info(dir: &Path) -> Option<(String, String, Option<ServerMeta>)> {
    let ca = std::fs::read_to_string(path(dir, CA_PUBLIC)).ok()?;
    let fp = fingerprint(&ca).ok()?;
    let meta = std::fs::read_to_string(path(dir, SERVER_BUNDLE))
        .ok()
        .and_then(|s| serde_json::from_str::<ServerBundle>(&s).ok())
        .map(|b| b.meta);
    Some((ca, fp, meta))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmp(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("hub-tls-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        d
    }

    fn ips(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn ac_et_certificat_serveur() {
        let dir = tmp("base");
        let sans = ips(&["127.0.0.1", "10.88.0.1"]);
        let a = ensure(&dir, &sans).unwrap();
        assert!(a.renewed);
        assert!(a.ca_pem.contains("BEGIN CERTIFICATE"));
        assert_eq!(a.ca_fingerprint_sha256.len(), 32 * 3 - 1);
        // Relancé : rien n'est réémis.
        let b = ensure(&dir, &sans).unwrap();
        assert!(!b.renewed);
        assert_eq!(a.server_cert_pem, b.server_cert_pem);
        // Autres adresses : nouveau certificat, même AC.
        let c = ensure(&dir, &ips(&["127.0.0.1"])).unwrap();
        assert!(c.renewed && c.server_cert_pem != a.server_cert_pem);
        assert_eq!(c.ca_fingerprint_sha256, a.ca_fingerprint_sha256);
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            for f in [CA_BUNDLE, SERVER_BUNDLE] {
                let mode = std::fs::metadata(dir.join(f)).unwrap().permissions().mode() & 0o777;
                assert_eq!(mode, 0o600, "{f}");
            }
        }
        assert!(ensure(&dir, &ips(&["hub.local"])).is_err());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn etat_partiel_refuse_sans_nouvelle_ac() {
        let dir = tmp("partiel");
        let sans = ips(&["127.0.0.1"]);
        let a = ensure(&dir, &sans).unwrap();
        // Lot de l'AC perdu, copie publique restée : refus, pas d'AC neuve.
        std::fs::remove_file(dir.join(CA_BUNDLE)).unwrap();
        let e = ensure(&dir, &sans).unwrap_err().to_string();
        assert!(e.contains("état partiel"), "{e}");
        assert!(!dir.join(CA_BUNDLE).exists());
        // Lot corrompu : refus.
        std::fs::write(dir.join(CA_BUNDLE), "{ pas du json").unwrap();
        assert!(ensure(&dir, &sans)
            .unwrap_err()
            .to_string()
            .contains("invalide"));
        // Clé qui ne correspond pas au certificat : refus.
        let other = new_ca().unwrap();
        let b = CaBundle {
            version: 1,
            ca_cert_pem: a.ca_pem.clone(),
            ca_key_pem: other.ca_key_pem,
            created_at: 0,
        };
        std::fs::write(dir.join(CA_BUNDLE), serde_json::to_string(&b).unwrap()).unwrap();
        assert!(ensure(&dir, &sans)
            .unwrap_err()
            .to_string()
            .contains("ne correspond pas"));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn certificat_serveur_lie_a_l_ac() {
        let dir = tmp("lien");
        let sans = ips(&["127.0.0.1"]);
        let a = ensure(&dir, &sans).unwrap();
        // Certificat serveur d'une autre AC, avec l'empreinte courante recopiée : réémis.
        let other_dir = tmp("autre");
        let o = ensure(&other_dir, &sans).unwrap();
        let mut s: ServerBundle =
            serde_json::from_str(&std::fs::read_to_string(other_dir.join(SERVER_BUNDLE)).unwrap())
                .unwrap();
        s.meta.ca_fingerprint_sha256 = a.ca_fingerprint_sha256.clone();
        std::fs::write(dir.join(SERVER_BUNDLE), serde_json::to_string(&s).unwrap()).unwrap();
        let b = ensure(&dir, &sans).unwrap();
        assert!(b.renewed && b.server_cert_pem != o.server_cert_pem);
        // Clé serveur échangée : réémis.
        let mut s2: ServerBundle =
            serde_json::from_str(&std::fs::read_to_string(dir.join(SERVER_BUNDLE)).unwrap())
                .unwrap();
        s2.key_pem = KeyPair::generate().unwrap().serialize_pem();
        std::fs::write(dir.join(SERVER_BUNDLE), serde_json::to_string(&s2).unwrap()).unwrap();
        assert!(ensure(&dir, &sans).unwrap().renewed);
        // Ancien profil : réémis.
        let mut s3: ServerBundle =
            serde_json::from_str(&std::fs::read_to_string(dir.join(SERVER_BUNDLE)).unwrap())
                .unwrap();
        s3.meta.profile = 1;
        std::fs::write(dir.join(SERVER_BUNDLE), serde_json::to_string(&s3).unwrap()).unwrap();
        assert!(ensure(&dir, &sans).unwrap().renewed);
        assert_eq!(
            ensure(&dir, &sans).unwrap().ca_fingerprint_sha256,
            a.ca_fingerprint_sha256
        );
        let _ = std::fs::remove_dir_all(&dir);
        let _ = std::fs::remove_dir_all(&other_dir);
    }

    #[test]
    fn reprise_de_l_ancienne_disposition() {
        let dir = tmp("ancienne");
        std::fs::create_dir_all(&dir).unwrap();
        let ca = new_ca().unwrap();
        std::fs::write(dir.join("ca.pem"), &ca.ca_cert_pem).unwrap();
        std::fs::write(dir.join("ca.key"), &ca.ca_key_pem).unwrap();
        std::fs::write(dir.join("server.json"), "{}").unwrap();
        let m = ensure(&dir, &ips(&["127.0.0.1"])).unwrap();
        assert_eq!(m.ca_pem, ca.ca_cert_pem, "AC conservée");
        assert!(
            dir.join(CA_BUNDLE).exists()
                && !dir.join("ca.key").exists()
                && !dir.join("server.json").exists()
        );
        // Ancienne disposition dont la clé ne correspond pas : refus.
        let dir2 = tmp("ancienne-fausse");
        std::fs::create_dir_all(&dir2).unwrap();
        std::fs::write(dir2.join("ca.pem"), &ca.ca_cert_pem).unwrap();
        std::fs::write(dir2.join("ca.key"), new_ca().unwrap().ca_key_pem).unwrap();
        assert!(ensure(&dir2, &ips(&["127.0.0.1"])).is_err());
        let _ = std::fs::remove_dir_all(&dir);
        let _ = std::fs::remove_dir_all(&dir2);
    }
}
