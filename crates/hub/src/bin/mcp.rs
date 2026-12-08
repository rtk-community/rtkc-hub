//! Serveur MCP « rtkc » : met le hub à la portée d'un agent (clients MCP,
//! agent local) comme un jeu d'outils, par-dessus l'API des comptes IA.
//!
//! - Transport : JSON-RPC 2.0 sur l'entrée et la sortie standard, un message par ligne (MCP
//!   « stdio »). Protocole MCP 2025-06-18 : `initialize`, `tools/list`, `tools/call`, `ping`.
//! - Droits : ceux du jeton `ai1.…` (`RTKC_TOKEN`, ou `RTKC_TOKEN_FILE`) — lecture, et
//!   une seule écriture : une proposition qu'un opérateur approuve. Le serveur n'ajoute aucun
//!   droit ; le hub reste seul juge (quota, portée, échéance du jeton).
//! - Données : jamais de trace de rover ni de modération (le hub les refuse au jeton) ; les
//!   réponses sont tronquées à `RTKC_MCP_MAX_CHARS` (60 000 par défaut).
//!
//! Configuration côté agent (un agent) :
//!   <client MCP> add rtkc -e HUB_URL=https://192.168.1.7:8443 -e RTKC_TOKEN_FILE=~/.rtkc/ai1 \
//!     -e HUB_CA_FILE=~/.rtkc/hub-ca.pem -- rtkc-mcp
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use serde_json::{json, Value};
use std::io::{BufRead, Write};

const PROTOCOL: &str = "2025-06-18";

struct Tool {
    name: &'static str,
    description: &'static str,
    /// Chemin de l'API (`{mp}` remplacé par l'argument `mountpoint`), et paramètres de requête
    /// repris des arguments.
    path: &'static str,
    query: &'static [&'static str],
    schema: Value,
}

fn tools() -> Vec<Tool> {
    let mp = |desc: &str| {
        json!({ "type": "object", "required": ["mountpoint"],
                "properties": { "mountpoint": { "type": "string", "description": desc } } })
    };
    vec![
        Tool {
            name: "brief",
            description: "Résumé de situation du réseau : bases (état, santé, référence, PPP, RTK, verdict réseau, constats), alertes ouvertes, sessions du caster, état SSR, rapports d'erreur des 24 h. À lire en premier.",
            path: "/api/v1/agent/brief",
            query: &[],
            schema: json!({ "type": "object", "properties": {} }),
        },
        Tool {
            name: "bases",
            description: "Liste des bases du réseau (mountpoint, état, origine, position approchée, santé, dernier flux).",
            path: "/api/v1/bases",
            query: &[],
            schema: json!({ "type": "object", "properties": {} }),
        },
        Tool {
            name: "base",
            description: "Fiche d'une base : configuration, référence, antenne, dernier QC, état PPP/RTK, constats.",
            path: "/api/v1/bases/{mp}",
            query: &[],
            schema: mp("Point de montage de la base (ex. CT01)"),
        },
        Tool {
            name: "qc",
            description: "Séries de contrôle qualité d'une base (score, latence, satellites, bandes, messages) sur les dernières heures.",
            path: "/api/v1/bases/{mp}/qc",
            query: &["hours"],
            schema: json!({ "type": "object", "required": ["mountpoint"],
                "properties": { "mountpoint": { "type": "string" }, "hours": { "type": "number", "description": "Profondeur (h), 6 par défaut" } } }),
        },
        Tool {
            name: "sky",
            description: "Ciel et signaux d'une base : satellites (azimut, élévation, C/N0 par signal, sauts), suite des messages RTCM, qualité par signal (multitrajet, sauts, complétude, seuils IGS).",
            path: "/api/v1/bases/{mp}/sky",
            query: &["hours"],
            schema: json!({ "type": "object", "required": ["mountpoint"],
                "properties": { "mountpoint": { "type": "string" }, "hours": { "type": "number" } } }),
        },
        Tool {
            name: "rtk",
            description: "Lignes de base RTK d'une base avec ses voisines (écarts, ratio, fixations).",
            path: "/api/v1/bases/{mp}/rtk",
            query: &["hours"],
            schema: json!({ "type": "object", "required": ["mountpoint"],
                "properties": { "mountpoint": { "type": "string" }, "hours": { "type": "number" } } }),
        },
        Tool {
            name: "hybrid",
            description: "Couplage RTK + PPP d'une base (contrôle indépendant entre les deux chaînes) : part des époques couplées, cohérence χ², écart à la référence.",
            path: "/api/v1/bases/{mp}/hybrid",
            query: &["hours"],
            schema: json!({ "type": "object", "required": ["mountpoint"],
                "properties": { "mountpoint": { "type": "string" }, "hours": { "type": "number" } } }),
        },
        Tool {
            name: "network",
            description: "Ajustement réseau d'une base : verdict (déplacée ou non), résidus, voisines.",
            path: "/api/v1/bases/{mp}/network",
            query: &["hours"],
            schema: json!({ "type": "object", "required": ["mountpoint"],
                "properties": { "mountpoint": { "type": "string" }, "hours": { "type": "number" } } }),
        },
        Tool {
            name: "stream_health",
            description: "Santé d'un flux (document 3) : verdict, latence, complétude, conseils.",
            path: "/api/v1/streams/{mp}/health",
            query: &[],
            schema: mp("Point de montage"),
        },
        Tool {
            name: "alerts",
            description: "Alertes (ouvertes par défaut), par base ou pour tout le réseau.",
            path: "/api/v1/alerts",
            query: &["mountpoint", "limit", "state"],
            schema: json!({ "type": "object", "properties": {
                "mountpoint": { "type": "string" }, "limit": { "type": "integer" },
                "state": { "type": "string", "description": "open (défaut), resolved, all" } } }),
        },
        Tool {
            name: "rtcm_stats",
            description: "Analyse globale des flux RTCM du réseau : suites de messages, C/N0 selon l'élévation, bases comparées.",
            path: "/api/v1/stats/rtcm",
            query: &[],
            schema: json!({ "type": "object", "properties": {} }),
        },
        Tool {
            name: "rovers_stats",
            description: "Statistiques des rovers (sessions, types, qualité de fix, bases servies), sans trace individuelle.",
            path: "/api/v1/rovers/stats",
            query: &[],
            schema: json!({ "type": "object", "properties": {} }),
        },
        Tool {
            name: "ssr",
            description: "État de la combinaison SSR : sources, fournisseurs, écarts, flux publié, éphémérides du réseau.",
            path: "/api/v1/ssr",
            query: &[],
            schema: json!({ "type": "object", "properties": {} }),
        },
        Tool {
            name: "reports",
            description: "Rapports d'erreur reçus des stations, rovers et applications (regroupés par empreinte).",
            path: "/api/v1/reports",
            query: &["limit"],
            schema: json!({ "type": "object", "properties": { "limit": { "type": "integer" } } }),
        },
        Tool {
            name: "search",
            description: "Recherche dans le back-office (bases, rovers, alertes, documentation).",
            path: "/api/v1/search",
            query: &["q"],
            schema: json!({ "type": "object", "required": ["q"], "properties": { "q": { "type": "string" } } }),
        },
        Tool {
            name: "help",
            description: "Documentation du hub (manuel) : sections et recherche.",
            path: "/api/v1/help",
            query: &["q"],
            schema: json!({ "type": "object", "properties": { "q": { "type": "string" } } }),
        },
        Tool {
            name: "proposals",
            description: "Propositions des agents IA en attente ou traitées.",
            path: "/api/v1/agent/proposals",
            query: &["status"],
            schema: json!({ "type": "object", "properties": { "status": { "type": "string" } } }),
        },
        Tool {
            name: "propose",
            description: "Dépose une proposition qu'un opérateur approuve ou refuse : note (analyse), set_state (état d'une base), station_message (message à une station), engine_toggle (PPP ou RTK d'une base), ack_alert. Seule écriture possible ; rien n'est appliqué sans un humain.",
            path: "POST /api/v1/agent/proposals",
            query: &[],
            schema: json!({ "type": "object", "required": ["kind", "reason"],
                "properties": {
                    "kind": { "type": "string", "enum": ["note", "set_state", "station_message", "engine_toggle", "ack_alert"] },
                    "mountpoint": { "type": "string" },
                    "reason": { "type": "string", "description": "Diagnostic et justification, lisibles par l'opérateur" },
                    "payload": { "type": "object", "description": "Selon le genre : {state}, {message}, {engine, enabled}, {alert_id}" } } }),
        },
    ]
}

struct Hub {
    http: reqwest::blocking::Client,
    url: String,
    token: String,
    max_chars: usize,
}

impl Hub {
    fn from_env() -> Result<Self, String> {
        let url = std::env::var("HUB_URL")
            .map_err(|_| "HUB_URL manquant (ex. https://192.168.1.7:8443)".to_string())?;
        let token = match std::env::var("RTKC_TOKEN") {
            Ok(t) if !t.trim().is_empty() => t.trim().to_string(),
            _ => {
                let f = std::env::var("RTKC_TOKEN_FILE")
                    .map_err(|_| "RTKC_TOKEN ou RTKC_TOKEN_FILE manquant".to_string())?;
                std::fs::read_to_string(&f)
                    .map_err(|e| format!("lecture de {f} : {e}"))?
                    .trim()
                    .to_string()
            }
        };
        if !token.starts_with("ai1.") {
            return Err("le jeton doit être un jeton d'agent (ai1.…)".into());
        }
        let mut b = reqwest::blocking::Client::builder()
            .timeout(std::time::Duration::from_secs(30))
            .user_agent(concat!("RtkcMcp/", env!("CARGO_PKG_VERSION")));
        if let Ok(ca) = std::env::var("HUB_CA_FILE") {
            let pem = std::fs::read(&ca).map_err(|e| format!("lecture de {ca} : {e}"))?;
            let cert = reqwest::Certificate::from_pem(&pem).map_err(|e| format!("{ca} : {e}"))?;
            b = b.add_root_certificate(cert);
        }
        let max_chars = std::env::var("RTKC_MCP_MAX_CHARS")
            .ok()
            .and_then(|v| v.parse().ok())
            .unwrap_or(60_000);
        Ok(Hub {
            http: b.build().map_err(|e| e.to_string())?,
            url: url.trim_end_matches('/').to_string(),
            token,
            max_chars,
        })
    }

    fn call(&self, t: &Tool, args: &Value) -> Result<String, String> {
        let (method, path) = match t.path.strip_prefix("POST ") {
            Some(p) => ("POST", p),
            None => ("GET", t.path),
        };
        let mp = args.get("mountpoint").and_then(Value::as_str).unwrap_or("");
        let mp_ok = !mp.is_empty()
            && mp
                .chars()
                .all(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.'));
        if path.contains("{mp}") && !mp_ok {
            return Err("mountpoint absent ou invalide".into());
        }
        let path = path.replace("{mp}", mp);
        let url = format!("{}{}", self.url, path);
        let req = if method == "POST" {
            let mut body = json!({ "kind": args.get("kind"), "reason": args.get("reason") });
            if let Some(m) = args.get("mountpoint") {
                body["mountpoint"] = m.clone();
            }
            if let Some(p) = args.get("payload") {
                body["payload"] = p.clone();
            }
            self.http.post(&url).json(&body)
        } else {
            let q: Vec<(String, String)> = t
                .query
                .iter()
                .filter_map(|k| {
                    args.get(*k).map(|v| {
                        (
                            k.to_string(),
                            match v {
                                Value::String(s) => s.clone(),
                                other => other.to_string(),
                            },
                        )
                    })
                })
                .collect();
            self.http.get(&url).query(&q)
        };
        let r = req
            .bearer_auth(&self.token)
            .send()
            .map_err(|e| format!("hub injoignable : {e}"))?;
        let status = r.status();
        let text = r.text().unwrap_or_default();
        if !status.is_success() {
            return Err(format!("hub : HTTP {status} {}", truncate(&text, 500)));
        }
        // JSON compact et relisible ; tronqué au-delà de la limite.
        let pretty = serde_json::from_str::<Value>(&text)
            .map(|v| serde_json::to_string_pretty(&v).unwrap_or(text.clone()))
            .unwrap_or(text);
        Ok(truncate(&pretty, self.max_chars))
    }
}

fn truncate(s: &str, n: usize) -> String {
    if s.chars().count() <= n {
        s.to_string()
    } else {
        let cut: String = s.chars().take(n).collect();
        format!("{cut}\n… [tronqué à {n} caractères]")
    }
}

fn reply(id: &Value, result: Value) -> Value {
    json!({ "jsonrpc": "2.0", "id": id, "result": result })
}

fn error(id: &Value, code: i64, msg: &str) -> Value {
    json!({ "jsonrpc": "2.0", "id": id, "error": { "code": code, "message": msg } })
}

/// Traite une requête JSON-RPC ; `None` pour une notification (pas de réponse).
fn handle(hub: &Option<Result<Hub, String>>, msg: &Value) -> Option<Value> {
    let method = msg.get("method").and_then(Value::as_str).unwrap_or("");
    let id = msg.get("id").cloned();
    let Some(id) = id else {
        return None; // notification (initialized, cancelled…)
    };
    match method {
        "initialize" => Some(reply(
            &id,
            json!({
                "protocolVersion": PROTOCOL,
                "capabilities": { "tools": { "listChanged": false } },
                "serverInfo": { "name": "rtkc", "version": env!("CARGO_PKG_VERSION") },
                "instructions": "Hub RTK Community (réseau de bases GNSS, caster NTRIP, moteur PPP/RTK). Commencer par `brief`. Les outils lisent ; `propose` dépose une proposition qu'un opérateur humain approuve : aucune action n'est appliquée par l'agent. Ne pas chercher à obtenir des traces de rovers ni des identifiants."
            }),
        )),
        "ping" => Some(reply(&id, json!({}))),
        "tools/list" => Some(reply(
            &id,
            json!({ "tools": tools().iter().map(|t| json!({
                "name": t.name, "description": t.description, "inputSchema": t.schema
            })).collect::<Vec<_>>() }),
        )),
        "tools/call" => {
            let params = msg.get("params").cloned().unwrap_or(json!({}));
            let name = params.get("name").and_then(Value::as_str).unwrap_or("");
            let args = params.get("arguments").cloned().unwrap_or(json!({}));
            let Some(t) = tools().into_iter().find(|t| t.name == name) else {
                return Some(error(&id, -32602, &format!("outil inconnu : {name}")));
            };
            let hub = match hub {
                Some(Ok(h)) => h,
                Some(Err(e)) => {
                    return Some(reply(
                        &id,
                        json!({ "isError": true, "content": [{ "type": "text", "text": format!("configuration : {e}") }] }),
                    ))
                }
                None => unreachable!(),
            };
            Some(match hub.call(&t, &args) {
                Ok(text) => reply(
                    &id,
                    json!({ "content": [{ "type": "text", "text": text }] }),
                ),
                Err(e) => reply(
                    &id,
                    json!({ "isError": true, "content": [{ "type": "text", "text": e }] }),
                ),
            })
        }
        _ => Some(error(&id, -32601, &format!("méthode inconnue : {method}"))),
    }
}

fn main() {
    if std::env::args().any(|a| a == "--list-tools") {
        for t in tools() {
            println!("{:<14} {}", t.name, t.description);
        }
        return;
    }
    let hub = Some(Hub::from_env());
    if let Some(Err(e)) = &hub {
        eprintln!("rtkc-mcp : {e} (les outils répondront par une erreur)");
    }
    let stdin = std::io::stdin();
    let mut out = std::io::stdout();
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        if line.trim().is_empty() {
            continue;
        }
        let msg: Value = match serde_json::from_str(&line) {
            Ok(v) => v,
            Err(e) => {
                let _ = writeln!(
                    out,
                    "{}",
                    error(&Value::Null, -32700, &format!("JSON invalide : {e}"))
                );
                let _ = out.flush();
                continue;
            }
        };
        if let Some(r) = handle(&hub, &msg) {
            let _ = writeln!(out, "{}", r);
            let _ = out.flush();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn protocole_sans_hub() {
        let hub = Some(Err("pas de jeton".to_string()));
        let init = handle(
            &hub,
            &json!({ "jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {} }),
        )
        .unwrap();
        assert_eq!(init["result"]["protocolVersion"], PROTOCOL);
        assert!(handle(
            &hub,
            &json!({ "jsonrpc": "2.0", "method": "notifications/initialized" })
        )
        .is_none());
        let list = handle(
            &hub,
            &json!({ "jsonrpc": "2.0", "id": 2, "method": "tools/list" }),
        )
        .unwrap();
        let names: Vec<&str> = list["result"]["tools"]
            .as_array()
            .unwrap()
            .iter()
            .map(|t| t["name"].as_str().unwrap())
            .collect();
        assert!(names.contains(&"brief") && names.contains(&"propose") && names.contains(&"sky"));
        // Un outil sans configuration : erreur d'outil, pas d'erreur de protocole.
        let call = handle(&hub, &json!({ "jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": { "name": "brief", "arguments": {} } })).unwrap();
        assert_eq!(call["result"]["isError"], true);
        let unknown = handle(&hub, &json!({ "jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": { "name": "rover_trace" } })).unwrap();
        assert_eq!(unknown["error"]["code"], -32602);
    }

    #[test]
    fn appel_vers_un_faux_hub() {
        use std::io::{Read, Write};
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let port = l.local_addr().unwrap().port();
        let h = std::thread::spawn(move || {
            let (mut s, _) = l.accept().unwrap();
            let mut buf = [0u8; 4096];
            let n = s.read(&mut buf).unwrap();
            let req = String::from_utf8_lossy(&buf[..n]).to_string();
            let body = r#"{"bases":[{"mountpoint":"CT01"}]}"#;
            write!(s, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len()).unwrap();
            req
        });
        let hub = Hub {
            http: reqwest::blocking::Client::new(),
            url: format!("http://127.0.0.1:{port}"),
            token: "ai1.abcdefghijkl.abcdefghijklmnopqrstuvwxyz012345".into(),
            max_chars: 60_000,
        };
        let t = tools().into_iter().find(|t| t.name == "qc").unwrap();
        let out = hub
            .call(&t, &json!({ "mountpoint": "CT01", "hours": 2 }))
            .unwrap();
        assert!(out.contains("CT01"));
        let req = h.join().unwrap();
        assert!(
            req.starts_with("GET /api/v1/bases/CT01/qc?hours=2 HTTP/1.1"),
            "{req}"
        );
        assert!(req.contains("authorization: Bearer ai1."), "{req}");
        // Mountpoint invalide : refusé avant tout appel.
        assert!(hub.call(&t, &json!({ "mountpoint": "../x" })).is_err());
    }
}
