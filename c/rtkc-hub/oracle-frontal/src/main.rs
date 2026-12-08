//! Oracle Rust du frontal public (src/frontal.c) : une commande JSON par ligne sur l'entrée
//! standard, une réponse JSON par ligne, avec le VRAI module `frontal` du hub (inclus tel quel).
//! L'outil C `mh-frontal-cli` parle le même protocole ; `tools/compare_frontal.py` envoie les
//! mêmes lignes aux deux.
//!
//! Commandes :
//!   {"cmd":"peer","addr":A,"name":N}
//!       frontal::peer_cert ; {"ok":{"not_after_unix":…,"issuer":…,"subject":…,"self_signed":…}}
//!       ou {"err":"{e:#}"}.
//!   {"cmd":"x509","der":HEX}
//!       x509-parser comme frontal.rs l'emploie (échéance, émetteur et sujet en texte) ;
//!       {"ok":{…}} ou {"err":"certificat illisible"}.
//!   {"cmd":"verdict","not_after":T,"now":T,"self_signed":B,"late":B}
//!       frontal::verdict ; {"level":"warning"|"critical","msg":…} ou {"none":true}.
//!   {"cmd":"targets","env":{K:hex|null}}
//!       variables posées (octets en hexadécimal, null : retirée) puis frontal::targets ;
//!       {"none":true} ou {"addr":…,"names":[…]}.
//!   {"cmd":"check","addr":A,"names":[…],"late":B}
//!       frontal::check_once, alertes notées par le bouchon ; {"calls":[…],"logs":[…]}.

mod alerts {
    //! Bouchon de crate::alerts : chaque appel est noté.
    use std::sync::Mutex;

    #[derive(Debug, Clone, Copy, PartialEq, Eq)]
    #[allow(dead_code)]
    pub enum Level {
        Info,
        Warning,
        Critical,
    }

    impl Level {
        pub fn as_str(&self) -> &'static str {
            match self {
                Level::Info => "info",
                Level::Warning => "warning",
                Level::Critical => "critical",
            }
        }
    }

    pub static CALLS: Mutex<Vec<serde_json::Value>> = Mutex::new(Vec::new());

    #[allow(clippy::too_many_arguments)]
    pub async fn raise(
        _pool: &sqlx::PgPool,
        key: &str,
        level: Level,
        source: &str,
        mountpoint: Option<&str>,
        message: &str,
        data: Option<serde_json::Value>,
    ) -> bool {
        CALLS.lock().unwrap().push(serde_json::json!({"op": "raise", "key": key, "level": level.as_str(),
            "source": source, "mountpoint": mountpoint, "message": message, "data": data}));
        true
    }

    pub async fn resolve(_pool: &sqlx::PgPool, key: &str) -> bool {
        CALLS.lock().unwrap().push(serde_json::json!({"op": "resolve", "key": key}));
        true
    }
}

#[path = "../../../../crates/hub/src/frontal.rs"]
#[allow(dead_code)]
mod frontal;

use serde_json::{json, Value};
use std::io::{BufRead, Write};
use std::os::unix::ffi::OsStrExt;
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

fn hex(s: &str) -> Vec<u8> {
    (0..s.len() / 2)
        .map(|i| u8::from_str_radix(&s[2 * i..2 * i + 2], 16).unwrap_or(0))
        .collect()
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
    let rt = tokio::runtime::Builder::new_multi_thread()
        .enable_all()
        .build()
        .expect("runtime");
    let stdin = std::io::stdin();
    let mut out = std::io::stdout().lock();
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        let Ok(c) = serde_json::from_str::<Value>(&line) else {
            continue;
        };
        let s = |k: &str| c[k].as_str().unwrap_or("").to_string();
        let r = match c["cmd"].as_str().unwrap_or("") {
            "peer" => match frontal::peer_cert(&s("addr"), &s("name")) {
                Ok(i) => json!({"ok": {"not_after_unix": i.not_after_unix, "issuer": i.issuer,
                    "subject": i.subject, "self_signed": i.self_signed}}),
                Err(e) => json!({"err": format!("{e:#}")}),
            },
            "x509" => match x509_parser::parse_x509_certificate(&hex(&s("der"))) {
                Ok((_, x)) => json!({"ok": {"not_after_unix": x.validity().not_after.timestamp(),
                    "issuer": x.issuer().to_string(), "subject": x.subject().to_string()}}),
                Err(_) => json!({"err": "certificat illisible"}),
            },
            "verdict" => {
                let ci = frontal::CertInfo {
                    not_after_unix: c["not_after"].as_i64().unwrap_or(0),
                    issuer: String::new(),
                    subject: String::new(),
                    self_signed: c["self_signed"].as_bool().unwrap_or(false),
                };
                match frontal::verdict(&ci, c["now"].as_i64().unwrap_or(0), c["late"].as_bool().unwrap_or(false)) {
                    Some((l, m)) => json!({"level": l.as_str(), "msg": m}),
                    None => json!({"none": true}),
                }
            }
            "targets" => {
                if let Some(env) = c["env"].as_object() {
                    for (k, v) in env {
                        match v.as_str() {
                            Some(h) => std::env::set_var(k, std::ffi::OsStr::from_bytes(&hex(h))),
                            None => std::env::remove_var(k),
                        }
                    }
                }
                match frontal::targets() {
                    Some((a, n)) => json!({"addr": a, "names": n}),
                    None => json!({"none": true}),
                }
            }
            "check" => {
                let names: Vec<String> = c["names"]
                    .as_array()
                    .map(|v| v.iter().filter_map(|x| x.as_str().map(String::from)).collect())
                    .unwrap_or_default();
                let late = c["late"].as_bool().unwrap_or(false);
                let addr = s("addr");
                alerts::CALLS.lock().unwrap().clear();
                let _ = logs(&j);
                rt.block_on(frontal::check_once(&sqlx::PgPool, &addr, &names, late));
                let calls = std::mem::take(&mut *alerts::CALLS.lock().unwrap());
                json!({"calls": calls, "logs": logs(&j)})
            }
            _ => json!({"err": "commande inconnue"}),
        };
        let _ = writeln!(out, "{r}");
        let _ = out.flush();
    }
}
