//! Rapports d'erreur remontés au Hub de RTK Community pour correction (document 15 du contrat des
//! stations, valable aussi pour les rovers et les applications).
//!
//! Deux sources : les erreurs et avertissements du hub lui-même (couche `tracing`, chaque service
//! les écrit en base) et les rapports envoyés par les stations, les rovers et les applications
//! (`POST /api/v1/reports`). Les rapports sont regroupés par empreinte (logiciel, code, message aux
//! nombres près) et par heure, avec un compteur. Tout texte est expurgé avant d'être gardé : jetons,
//! mots de passe, en-têtes d'authentification, phrases NMEA (positions), adresses IP publiques.

use crate::sync::Recover;
use serde_json::Value;
use sqlx::PgPool;
use std::sync::mpsc::{sync_channel, Receiver, SyncSender};
use std::sync::{Mutex, OnceLock};

pub const MAX_MESSAGE: usize = 2000;
pub const MAX_CONTEXT_BYTES: usize = 8192;

/// Un rapport prêt à être gardé (déjà expurgé).
#[derive(Debug, Clone)]
pub struct Report {
    pub origin: &'static str,
    pub reporter: String,
    pub software: String,
    pub version: String,
    pub platform: String,
    pub level: &'static str,
    pub code: String,
    pub message: String,
    pub context: Value,
    pub report_id: Option<uuid::Uuid>,
}

fn mask_token_like(s: &str) -> String {
    // Jetons du hub (st1., rv1., ra1.) et en-têtes d'authentification.
    let mut out = String::with_capacity(s.len());
    let words: Vec<&str> = s
        .split_inclusive(|c: char| {
            c.is_whitespace() || c == '"' || c == '\'' || c == ',' || c == ';'
        })
        .collect();
    let mut mask_next = false;
    for w in words {
        let core = w.trim_end_matches(|c: char| {
            c.is_whitespace() || c == '"' || c == '\'' || c == ',' || c == ';'
        });
        let tail = &w[core.len()..];
        let lower = core.to_ascii_lowercase();
        let is_token = ["st1.", "rv1.", "ra1."].iter().any(|p| core.contains(p));
        if mask_next && !core.is_empty() && !(lower == "basic" || lower == "bearer") {
            out.push_str("[masqué]");
            out.push_str(tail);
            mask_next = false;
            continue;
        }
        if is_token {
            out.push_str("[jeton masqué]");
        } else if lower == "basic" || lower == "bearer" || lower.ends_with("authorization:") {
            out.push_str(core);
            mask_next = true;
        } else if let Some((k, _)) = core.split_once('=').or_else(|| core.split_once(':')) {
            let k = k.to_ascii_lowercase();
            if [
                "password",
                "passwd",
                "pwd",
                "pass",
                "secret",
                "token",
                "mdp",
                "motdepasse",
                "key",
            ]
            .iter()
            .any(|p| k.ends_with(p))
                && core.len() > k.len() + 1
            {
                out.push_str(&core[..k.len() + 1]);
                out.push_str("[masqué]");
            } else if [
                "password",
                "passwd",
                "pwd",
                "pass",
                "secret",
                "token",
                "mdp",
                "motdepasse",
                "key",
            ]
            .iter()
            .any(|p| k.ends_with(p))
            {
                // « token: valeur » : la valeur est le mot suivant.
                out.push_str(core);
                mask_next = true;
            } else {
                out.push_str(core);
            }
        } else {
            out.push_str(core);
        }
        out.push_str(tail);
    }
    out
}

fn is_private_v4(a: [u8; 4]) -> bool {
    a[0] == 10
        || a[0] == 127
        || (a[0] == 172 && (16..=31).contains(&a[1]))
        || (a[0] == 192 && a[1] == 168)
        || (a[0] == 100 && (64..=127).contains(&a[1]))
}

fn mask_public_ipv4(s: &str) -> String {
    let mut out = String::new();
    let mut rest = s;
    'outer: while !rest.is_empty() {
        // Cherche une adresse a.b.c.d au début d'un mot.
        if let Some(pos) = rest.find(|c: char| c.is_ascii_digit()) {
            let before_ok = pos == 0
                || !rest[..pos]
                    .chars()
                    .last()
                    .is_some_and(|c| c.is_ascii_alphanumeric() || c == '.');
            let tail = &rest[pos..];
            let end = tail
                .find(|c: char| !(c.is_ascii_digit() || c == '.'))
                .unwrap_or(tail.len());
            let cand = &tail[..end];
            let parts: Vec<&str> = cand.split('.').collect();
            if before_ok && parts.len() == 4 && parts.iter().all(|p| !p.is_empty() && p.len() <= 3)
            {
                if let (Ok(a), Ok(b), Ok(c), Ok(d)) = (
                    parts[0].parse::<u8>(),
                    parts[1].parse::<u8>(),
                    parts[2].parse::<u8>(),
                    parts[3].parse::<u8>(),
                ) {
                    out.push_str(&rest[..pos]);
                    if is_private_v4([a, b, c, d]) {
                        out.push_str(cand);
                    } else {
                        out.push_str("[adresse masquée]");
                    }
                    rest = &tail[end..];
                    continue 'outer;
                }
            }
            out.push_str(&rest[..pos + end.max(1)]);
            rest = &tail[end.max(1)..];
        } else {
            out.push_str(rest);
            break;
        }
    }
    out
}

fn mask_nmea(s: &str) -> String {
    // Une phrase NMEA porte une position : on n'en garde que le type.
    let mut out = String::new();
    let mut rest = s;
    while let Some(i) = rest.find('$') {
        out.push_str(&rest[..i]);
        let t = &rest[i..];
        let end = t.find(['\r', '\n', ' ']).unwrap_or(t.len());
        let sentence = &t[..end];
        // `get` et non une tranche directe : un caractère de plusieurs octets à cheval sur le
        // sixième octet (« $ABCDé, ») faisait paniquer la tranche, donc l'écriture des rapports.
        match sentence.get(1..6) {
            Some(kind)
                if sentence.len() > 6
                    && kind.chars().all(|c| c.is_ascii_uppercase())
                    && sentence.contains(',') =>
            {
                out.push_str(&format!("[phrase {kind} masquée]"));
            }
            _ => out.push_str(sentence),
        }
        rest = &t[end..];
    }
    out.push_str(rest);
    out
}

/// Expurge un texte libre.
/// Secrets dans les adresses : `user:mot@hôte` et paramètres `password=`, `token=`…
fn mask_url_secrets(s: &str) -> String {
    const KEYS: &[&str] = &[
        "password", "passwd", "pwd", "pass", "secret", "token", "key", "mdp", "user",
    ];
    let stop = |c: char| c.is_whitespace() || "&#)\"'<>,;".contains(c);
    let mut out = String::with_capacity(s.len());
    let mut rest = s;
    // Partie « user:mot@ » après « :// ».
    while let Some(i) = rest.find("://") {
        out.push_str(&rest[..i + 3]);
        rest = &rest[i + 3..];
        let end = rest
            .find(|c: char| stop(c) || c == '/' || c == '?')
            .unwrap_or(rest.len());
        if let Some(at) = rest[..end].rfind('@') {
            out.push_str("[masqué]@");
            rest = &rest[at + 1..];
        }
    }
    out.push_str(rest);
    // Paramètres sensibles après « ? » ou « & ».
    let src = out;
    let mut out = String::with_capacity(src.len());
    let mut i = 0;
    let b = src.as_bytes();
    while i < src.len() {
        let c = b[i];
        let Some(ch) = src[i..].chars().next() else {
            break;
        };
        out.push(ch);
        i += ch.len_utf8();
        if c == b'?' || c == b'&' {
            if let Some(eq) = src[i..].find('=') {
                let k = src[i..i + eq].to_ascii_lowercase();
                if !k.is_empty()
                    && k.chars()
                        .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-')
                    && KEYS.iter().any(|p| k.ends_with(p))
                {
                    out.push_str(&src[i..i + eq + 1]);
                    i += eq + 1;
                    let vlen = src[i..].find(stop).unwrap_or(src.len() - i);
                    if vlen > 0 {
                        out.push_str("[masqué]");
                    }
                    i += vlen;
                }
            }
        }
    }
    out
}

pub fn scrub(s: &str) -> String {
    let s: String = s
        .chars()
        .filter(|c| !c.is_control() || *c == '\n' || *c == '\t')
        .collect();
    mask_public_ipv4(&mask_nmea(&mask_token_like(&mask_url_secrets(&s))))
}

/// Champs refusés dans le contexte d'un rapport : positions et secrets.
const PRIVATE_KEYS: &[&str] = &[
    "lat",
    "lon",
    "latitude",
    "longitude",
    "position",
    "pos",
    "x_m",
    "y_m",
    "z_m",
    "ecef",
    "llh",
    "coordinates",
    "gga",
    "password",
    "passwd",
    "secret",
    "token",
    "authorization",
    "cookie",
];

/// Expurge le contexte : champs privés retirés, textes expurgés, profondeur limitée.
pub fn scrub_context(v: &Value, depth: usize) -> Value {
    match v {
        Value::Object(o) if depth < 4 => Value::Object(
            o.iter()
                .filter(|(k, _)| {
                    let k = k.to_ascii_lowercase();
                    !PRIVATE_KEYS
                        .iter()
                        .any(|p| k == *p || k.ends_with(&format!("_{p}")))
                })
                .take(50)
                .map(|(k, v)| (scrub(k), scrub_context(v, depth + 1)))
                .collect(),
        ),
        Value::Array(a) if depth < 4 => Value::Array(
            a.iter()
                .take(50)
                .map(|v| scrub_context(v, depth + 1))
                .collect(),
        ),
        Value::String(s) => Value::String(scrub(&s.chars().take(500).collect::<String>())),
        Value::Object(_) | Value::Array(_) => Value::String("[trop profond]".into()),
        other => other.clone(),
    }
}

/// Empreinte de regroupement : origine, logiciel, code, message aux nombres près.
pub fn fingerprint(origin: &str, software: &str, code: &str, message: &str) -> String {
    // Les nombres (de toute longueur) deviennent « # ».
    let mut norm = String::with_capacity(message.len());
    for c in message.chars() {
        if c.is_ascii_digit() {
            if !norm.ends_with('#') {
                norm.push('#');
            }
        } else {
            norm.push(c);
        }
    }
    let norm: String = norm.split_whitespace().collect::<Vec<_>>().join(" ");
    let d = ring::digest::digest(
        &ring::digest::SHA256,
        format!("{origin}\u{1f}{software}\u{1f}{code}\u{1f}{norm}").as_bytes(),
    );
    d.as_ref()[..12]
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

/// Garde un rapport : regroupé par (origine, émetteur, empreinte, heure), compteur incrémenté ;
/// le rejeu d'un même `report_id` ne compte pas deux fois.
pub async fn record(pool: &PgPool, r: &Report) -> Result<String, sqlx::Error> {
    let fp = fingerprint(r.origin, &r.software, &r.code, &r.message);
    sqlx::query(
        "INSERT INTO error_reports (origin, reporter, software, version, platform, level, code, message,
                                    context, fingerprint, hour, last_report_id)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, date_trunc('hour', now()), $11)
         ON CONFLICT (origin, reporter, fingerprint, hour) DO UPDATE SET
           count = error_reports.count + CASE WHEN EXCLUDED.last_report_id IS NOT NULL
                     AND EXCLUDED.last_report_id = error_reports.last_report_id THEN 0 ELSE 1 END,
           last_at = now(), message = EXCLUDED.message, context = EXCLUDED.context,
           version = EXCLUDED.version, last_report_id = EXCLUDED.last_report_id",
    )
    .bind(r.origin)
    .bind(&r.reporter)
    .bind(&r.software)
    .bind(&r.version)
    .bind(&r.platform)
    .bind(r.level)
    .bind(&r.code)
    .bind(&r.message)
    .bind(&r.context)
    .bind(&fp)
    .bind(r.report_id)
    .execute(pool)
    .await?;
    Ok(fp)
}

// ---------------------------------------------------------------------------------------------
// Erreurs du hub lui-même : couche `tracing`

type Item = (&'static str, String, String);
type Channel = (SyncSender<Item>, Mutex<Option<Receiver<Item>>>);

fn channel() -> &'static Channel {
    static C: OnceLock<Channel> = OnceLock::new();
    C.get_or_init(|| {
        let (tx, rx) = sync_channel(1000);
        (tx, Mutex::new(Some(rx)))
    })
}

/// Couche `tracing` : erreurs et avertissements des modules du hub, envoyés (sans attendre, et
/// abandonnés si la file est pleine) au service qui les écrit en base.
pub struct ReportLayer;

struct MsgVisitor(String);

impl tracing::field::Visit for MsgVisitor {
    fn record_debug(&mut self, field: &tracing::field::Field, value: &dyn std::fmt::Debug) {
        if field.name() == "message" {
            self.0 = format!("{value:?}");
        } else if !self.0.is_empty() || field.name() != "message" {
            self.0.push_str(&format!(" {}={value:?}", field.name()));
        }
    }
    fn record_str(&mut self, field: &tracing::field::Field, value: &str) {
        if field.name() == "message" {
            self.0 = value.to_string();
        } else {
            self.0.push_str(&format!(" {}={value}", field.name()));
        }
    }
}

const OWN_TARGETS: &[&str] = &[
    "rtkc_hub",
    "backoffice",
    "gnss_qc",
    "gnss_ppp",
    "gnss_ssr",
    "gnss_transform",
    "hub_host",
    "hubctl",
    "ntrip",
    "gnss_engine",
    "gnss_codec",
];

impl<S: tracing::Subscriber> tracing_subscriber::Layer<S> for ReportLayer {
    fn on_event(
        &self,
        event: &tracing::Event<'_>,
        _ctx: tracing_subscriber::layer::Context<'_, S>,
    ) {
        let meta = event.metadata();
        let level = match *meta.level() {
            tracing::Level::ERROR => "error",
            tracing::Level::WARN => "warning",
            _ => return,
        };
        let target = meta.target();
        if !OWN_TARGETS.iter().any(|t| target.starts_with(t)) {
            return;
        }
        // Les alertes d'exploitation (base dégradée, flux injoignable…) ont leur propre suivi
        // (table des alertes) : ce ne sont pas des erreurs du logiciel à corriger.
        if target.starts_with("rtkc_hub::alerts") || target.starts_with("rtkc_hub::watch")
        {
            return;
        }
        let mut v = MsgVisitor(String::new());
        event.record(&mut v);
        if v.0.starts_with("[alerte") {
            return;
        }
        let _ = channel().0.try_send((level, target.to_string(), v.0));
    }
}

/// Lance l'écriture en base des erreurs de ce service (à appeler une fois le pool ouvert).
pub fn spawn_writer(pool: PgPool, service: &'static str) {
    let Some(rx) = channel().1.recover().take() else {
        return;
    };
    let (atx, mut arx) = tokio::sync::mpsc::channel::<Item>(1000);
    std::thread::spawn(move || {
        while let Ok(item) = rx.recv() {
            if atx.blocking_send(item).is_err() {
                break;
            }
        }
    });
    tokio::spawn(async move {
        while let Some((level, target, msg)) = arx.recv().await {
            let r = Report {
                origin: "hub",
                reporter: service.to_string(),
                software: "rtkc-hub".into(),
                version: env!("CARGO_PKG_VERSION").into(),
                platform: format!("{}-{}", std::env::consts::OS, std::env::consts::ARCH),
                level,
                code: target.clone(),
                message: scrub(&msg.chars().take(MAX_MESSAGE).collect::<String>()),
                context: serde_json::json!({ "module": target }),
                report_id: None,
            };
            if let Err(e) = record(&pool, &r).await {
                // Pas de `tracing` ici : une erreur d'écriture ne doit pas se reboucler.
                eprintln!("rapports d'erreur : écriture impossible ({e})");
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn expurge_sans_panique_sur_caracteres_multi_octets() {
        // Caractère de deux octets à cheval sur la limite du type de phrase NMEA.
        assert_eq!(scrub("$ABCDé,1,2"), "$ABCDé,1,2");
        assert_eq!(scrub("$GPGGAé,1"), "[phrase GPGGA masquée]");
        // Textes arbitraires : jamais de panique, quelle que soit la coupe.
        for s in [
            "$é",
            "$ééééé,",
            "é$GPGGA,4807.038,N",
            "mot=é pass:é token=é",
            "http://é:é@hôte/é?token=é&x=1",
            "é1.2.3.4é 8.8.8.8é",
            "Bearer é Basic é",
            "$\u{1F600}\u{1F600},",
        ] {
            let _ = scrub(s);
        }
    }

    #[test]
    fn secrets_dans_les_adresses() {
        let m = scrub("error for url (http://127.0.0.1:19999/adm/api/v1/sourcetables?user=admin&password=s3cr3t): refused");
        assert!(!m.contains("s3cr3t") && !m.contains("admin"), "{m}");
        assert!(
            m.contains("/adm/api/v1/sourcetables?user=[masqué]&password=[masqué])"),
            "{m}"
        );
        let m = scrub("GET ntrip://bob:hunter2@caster.example:2101/STN ok");
        assert!(!m.contains("hunter2") && !m.contains("bob"), "{m}");
        let m = scrub("voir https://exemple.org/page?id=4&lang=fr");
        assert!(m.contains("?id=4&lang=fr"), "{m}");
    }

    #[test]
    fn secrets_masques() {
        let s = scrub("échec Authorization: Basic dXNlcjpwYXNz jeton st1.abcdefghijkl.0123456789abcdef0123456789abcdef password=hunter2 token: x");
        assert!(
            !s.contains("dXNlcjpwYXNz") && !s.contains("st1.abc") && !s.contains("hunter2"),
            "{s}"
        );
        assert!(
            s.contains("[jeton masqué]") && s.contains("password=[masqué]"),
            "{s}"
        );
        assert!(s.ends_with("token: [masqué]"), "{s}");
    }

    #[test]
    fn positions_et_adresses_masquees() {
        let s = scrub("GGA reçue $GPGGA,120000.00,4500.6000,N,00301.2000,E,4,14,0.7,100.0,M,0.0,M,1.0,0042*5A depuis 203.0.113.7 et 192.168.1.7");
        assert!(
            !s.contains("4500.6000") && s.contains("[phrase GPGGA masquée]"),
            "{s}"
        );
        assert!(
            !s.contains("203.0.113.7") && s.contains("192.168.1.7"),
            "{s}"
        );
        assert_eq!(
            scrub("version 1.2.3.4.5 et 10 ms"),
            "version 1.2.3.4.5 et 10 ms"
        );
    }

    #[test]
    fn contexte_sans_champ_prive() {
        let c = scrub_context(
            &json!({"lat": 45.1, "rover_lon": 3.2, "port": "/dev/ttyACM0", "token": "x",
                    "detail": {"position": [1,2,3], "baud": 115200}}),
            0,
        );
        assert_eq!(
            c,
            json!({"port": "/dev/ttyACM0", "detail": {"baud": 115200}})
        );
    }

    #[test]
    fn empreinte_aux_nombres_pres() {
        let a = fingerprint("station", "rtkbase", "str2str", "sortie 3 après 120 s");
        let b = fingerprint("station", "rtkbase", "str2str", "sortie 7 après 4 s");
        let c = fingerprint("station", "rtkbase", "str2str", "port série absent");
        assert_eq!(a, b);
        assert_ne!(a, c);
    }
}
