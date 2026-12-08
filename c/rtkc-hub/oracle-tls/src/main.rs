//! Oracle Rust de l'AC du hub (src/tls.c) : une commande JSON par ligne sur l'entrée standard,
//! une réponse JSON par ligne, avec le VRAI module `tls` du hub (crates/hub/src/tls.rs, inclus
//! tel quel). L'outil C `mh-tls-cli` parle le même protocole ; `tools/compare_tls.py` envoie les
//! mêmes lignes aux deux.
//!
//! Commandes :
//!   {"cmd":"ensure","dir":D,"sans":[…]}
//!       tls::ensure ; réponse {"ok":true,"renewed":…,"ca_pem":…,"fp":…,"cert_pem":…,
//!       "key_pem":…,"meta":{…},"logs":[…]} ou {"ok":false,"err":"{e:#}","logs":[…]}.
//!   {"cmd":"public","dir":D}
//!       tls::public_info ; {"some":false} ou {"some":true,"ca":…,"fp":…,"meta":{…}|null}.
//!   {"cmd":"fingerprint","pem":P}
//!       tls::fingerprint ; {"ok":"AA:…"} ou {"err":"…"}.
//!   {"cmd":"keypair"}
//!       rcgen::KeyPair::generate (ce que tls.rs emploie) ; {"pem":…}.
//!   {"cmd":"key","pem":P}
//!       rcgen::KeyPair::from_pem (lecture des clés par tls.rs) ; {"ok":"HEX clé publique brute"}
//!       ou {"err":"…"}.
//!   {"cmd":"x509","pem":P,"ca":C|null}
//!       x509_parser comme tls.rs l'emploie : {"parse":"ok"|texte, "is_ca":…, "sig":"ok"|texte
//!       (signature vérifiée avec la clé de C, ou la sienne), "not_after":…,
//!       "issuer_eq":… (émetteur = sujet de C)}.

#[path = "../../../../crates/hub/src/tls.rs"]
#[allow(dead_code)]
mod tls;

use serde_json::{json, Value};
use std::io::{BufRead, Write};
use std::path::Path;
use std::sync::{Arc, Mutex};

#[derive(Clone, Default)]
struct Journal(Arc<Mutex<Vec<u8>>>);

impl Write for Journal {
    fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
        self.0.lock().unwrap().extend_from_slice(b);
        Ok(b.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

impl<'a> tracing_subscriber::fmt::MakeWriter<'a> for Journal {
    type Writer = Journal;
    fn make_writer(&'a self) -> Journal {
        self.clone()
    }
}

fn logs(j: &Journal) -> Value {
    let raw = std::mem::take(&mut *j.0.lock().unwrap());
    let s = String::from_utf8_lossy(&raw).into_owned();
    Value::Array(
        s.lines()
            .filter(|l| !l.is_empty())
            .map(|l| Value::String(l.trim_start().to_string()))
            .collect(),
    )
}

fn x509(pem_s: &str, ca: Option<&str>) -> Value {
    let der = match pem::parse(pem_s) {
        Ok(p) => p.into_contents(),
        Err(e) => return json!({"parse": format!("pem: {e}")}),
    };
    let (_, cert) = match x509_parser::parse_x509_certificate(&der) {
        Ok(c) => c,
        Err(e) => return json!({"parse": e.to_string()}),
    };
    let ca_der = ca.map(|c| pem::parse(c).map(|p| p.into_contents()));
    let ca_der = match ca_der {
        Some(Ok(d)) => Some(d),
        Some(Err(e)) => return json!({"parse": format!("ca pem: {e}")}),
        None => None,
    };
    let ca_cert = match &ca_der {
        Some(d) => match x509_parser::parse_x509_certificate(d) {
            Ok((_, c)) => Some(c),
            Err(e) => return json!({"parse": format!("ca: {e}")}),
        },
        None => None,
    };
    let sig = match cert.verify_signature(ca_cert.as_ref().map(|c| c.public_key())) {
        Ok(()) => "ok".to_string(),
        Err(e) => e.to_string(),
    };
    json!({
        "parse": "ok",
        "is_ca": cert.is_ca(),
        "sig": sig,
        "not_after": cert.validity().not_after.timestamp(),
        "issuer_eq": ca_cert.as_ref().map(|c| cert.issuer() == c.subject()),
    })
}

fn main() {
    let j = Journal::default();
    tracing_subscriber::fmt()
        .with_writer(j.clone())
        .with_ansi(false)
        .without_time()
        .with_target(false)
        .with_max_level(tracing::Level::INFO)
        .init();
    let stdin = std::io::stdin();
    let mut out = std::io::stdout().lock();
    for line in stdin.lock().lines() {
        let line = line.expect("entrée");
        if line.trim().is_empty() {
            continue;
        }
        let c: Value = serde_json::from_str(&line).expect("commande JSON");
        let s = |k: &str| c[k].as_str().unwrap_or_default().to_string();
        let r = match c["cmd"].as_str().unwrap_or_default() {
            "ensure" => {
                let sans: Vec<String> = c["sans"]
                    .as_array()
                    .map(|a| a.iter().map(|v| v.as_str().unwrap_or_default().to_string()).collect())
                    .unwrap_or_default();
                match tls::ensure(Path::new(&s("dir")), &sans) {
                    Ok(m) => json!({
                        "ok": true,
                        "renewed": m.renewed,
                        "ca_pem": m.ca_pem,
                        "fp": m.ca_fingerprint_sha256,
                        "cert_pem": m.server_cert_pem,
                        "key_pem": m.server_key_pem,
                        "meta": serde_json::to_value(&m.meta).unwrap(),
                        "logs": logs(&j),
                    }),
                    Err(e) => json!({"ok": false, "err": format!("{e:#}"), "logs": logs(&j)}),
                }
            }
            "public" => match tls::public_info(Path::new(&s("dir"))) {
                None => json!({"some": false}),
                Some((ca, fp, meta)) => json!({
                    "some": true, "ca": ca, "fp": fp,
                    "meta": meta.map(|m| serde_json::to_value(&m).unwrap()),
                }),
            },
            "fingerprint" => match tls::fingerprint(&s("pem")) {
                Ok(f) => json!({"ok": f}),
                Err(e) => json!({"err": format!("{e:#}")}),
            },
            "keypair" => json!({"pem": rcgen::KeyPair::generate().unwrap().serialize_pem()}),
            "key" => match rcgen::KeyPair::from_pem(&s("pem")) {
                Ok(k) => json!({"ok": k.public_key_raw().iter().map(|b| format!("{b:02x}")).collect::<String>()}),
                Err(e) => json!({"err": e.to_string()}),
            },
            "x509" => x509(&s("pem"), c["ca"].as_str()),
            other => json!({"inconnue": other}),
        };
        writeln!(out, "{r}").unwrap();
        out.flush().unwrap();
    }
}
