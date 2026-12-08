//! Client de l'API d'administration du caster d'origine (`/adm/api/v1/...`).
//!
//! Le caster attend les identifiants en paramètres `user`/`password` (query string pour GET,
//! corps url-encodé pour POST) : ce client ne doit parler au caster que sur le réseau interne.

use serde::Deserialize;
use std::collections::HashMap;
use std::time::Duration;

#[derive(Clone)]
pub struct Mapi {
    http: reqwest::Client,
    base: String,
    user: String,
    password: String,
}

/// Position annoncée par un client (patch caster 0001 : GGA dans `/net`).
#[derive(Debug, Clone, Copy, Deserialize, serde::Serialize)]
pub struct Pos {
    pub lat: f64,
    pub lon: f64,
}

#[derive(Debug, Clone, Default, Deserialize)]
pub struct TcpInfo {
    pub rtt: Option<i64>,
}

/// Une session du caster telle que publiée par `/api/v1/net`.
#[derive(Debug, Clone, Deserialize)]
pub struct NetSession {
    pub id: i64,
    #[serde(rename = "type")]
    pub kind: String,
    pub ip: Option<String>,
    pub port: Option<i32>,
    #[serde(default)]
    pub received_bytes: i64,
    #[serde(default)]
    pub sent_bytes: i64,
    pub mountpoint: Option<String>,
    pub user_agent: Option<String>,
    /// Patch caster 0005 : nom d'utilisateur annoncé par un client (non vérifié). Jamais stocké
    /// tel quel : le hub n'en garde que l'empreinte SHA-256.
    #[serde(default)]
    pub user: Option<String>,
    #[serde(default)]
    pub wildcard: bool,
    pub start: Option<String>,
    pub tcp_info: Option<TcpInfo>,
    // Champs ajoutés par le patch caster 0001 (absents sur un caster amont non patché).
    pub position: Option<Pos>,
    pub source_virtual: Option<bool>,
    pub virtual_mountpoint: Option<String>,
    pub distance_km: Option<f64>,
    pub gga: Option<GgaInfo>,
    /// Patch caster 0003 : présent pour les clients d'un mountpoint VBS.
    pub vbs: Option<VbsState>,
}

/// État VBS d'un client (patch caster 0003).
#[derive(Debug, Clone, Default, Deserialize)]
pub struct VbsState {
    #[serde(default)]
    pub active: bool,
    pub attached_s: Option<i64>,
    pub retry_after_s: Option<i64>,
}

/// Dernière GGA valide d'un client et compteurs (patch caster 0001).
#[derive(Debug, Clone, Default, Deserialize)]
pub struct GgaInfo {
    #[serde(default)]
    pub count: i64,
    #[serde(default)]
    pub bad_count: i64,
    /// Date de réception par le caster (ISO 8601).
    pub date: Option<String>,
    pub utc: Option<String>,
    pub quality: Option<i32>,
    pub nsats: Option<i32>,
    pub hdop: Option<f64>,
    pub alt: Option<f64>,
    pub diff_age: Option<f64>,
}

#[derive(Debug, Clone, Deserialize)]
pub struct RtcmPos {
    pub x: i64,
    pub y: i64,
    pub z: i64,
    pub lat: Option<f64>,
    pub lon: Option<f64>,
    pub alt: Option<f64>,
    pub date: Option<String>,
}

/// Informations RTCM d'un mountpoint (`/api/v1/rtcm`).
#[derive(Debug, Clone, Deserialize)]
pub struct RtcmInfo {
    pub types: Option<String>,
    pub pos: Option<RtcmPos>,
    // Champs du fork (patch « statistiques RTCM »).
    pub msg_counts: Option<HashMap<String, i64>>,
    pub last_1005_age_s: Option<f64>,
    pub last_packet_age_s: Option<f64>,
}

#[derive(Debug, Clone, Deserialize)]
pub struct SourcetableEntry {
    pub str: String,
    pub lat: f64,
    pub lon: f64,
    #[serde(default)]
    pub r#virtual: bool,
}

#[derive(Debug, Clone, Deserialize)]
pub struct Sourcetable {
    pub host: String,
    pub port: i64,
    #[serde(default)]
    pub mountpoints: HashMap<String, SourcetableEntry>,
}

impl Mapi {
    pub fn new(host: &str, port: u16, user: &str, password: &str) -> anyhow::Result<Self> {
        let http = reqwest::Client::builder()
            .timeout(Duration::from_secs(10))
            .no_proxy()
            .redirect(reqwest::redirect::Policy::none())
            .user_agent(concat!("RtkcHub/", env!("CARGO_PKG_VERSION")))
            .build()
            .map_err(|e| anyhow::anyhow!("client HTTP de l'API du caster : {e}"))?;
        Ok(Self {
            http,
            base: format!("http://{host}:{port}/adm/api/v1"),
            user: user.into(),
            password: password.into(),
        })
    }

    async fn get_text(&self, path: &str) -> anyhow::Result<String> {
        let r = self
            .http
            .get(format!("{}{path}", self.base))
            .query(&[("user", &self.user), ("password", &self.password)])
            .send()
            .await
            .map_err(|e| e.without_url())?;
        let status = r.status();

        if !status.is_success() {
            anyhow::bail!("mapi {path} : HTTP {status}");
        }
        bounded_text(r).await
    }

    async fn post_form(
        &self,
        path: &str,
        extra: &[(&str, String)],
    ) -> anyhow::Result<serde_json::Value> {
        let mut form: Vec<(&str, String)> = vec![
            ("user", self.user.clone()),
            ("password", self.password.clone()),
        ];
        form.extend(extra.iter().cloned());
        let r = self
            .http
            .post(format!("{}{path}", self.base))
            .form(&form)
            .send()
            .await
            .map_err(|e| e.without_url())?;
        let status = r.status();
        if !status.is_success() {
            anyhow::bail!("mapi {path} : HTTP {status}");
        }
        let body = bounded_text(r).await?;
        serde_json::from_str(&body).map_err(|_| anyhow::anyhow!("invalid caster JSON response"))
    }

    pub async fn net(&self) -> anyhow::Result<Vec<NetSession>> {
        let m: HashMap<String, NetSession> = serde_json::from_str(&self.get_text("/net").await?)?;
        let mut v: Vec<NetSession> = m.into_values().collect();
        v.sort_by_key(|s| s.id);
        Ok(v)
    }

    pub async fn rtcm(&self) -> anyhow::Result<HashMap<String, RtcmInfo>> {
        let t = self.get_text("/rtcm").await?;
        if t.trim() == "null" {
            return Ok(HashMap::new());
        }
        Ok(serde_json::from_str(&t)?)
    }

    pub async fn sourcetables(&self) -> anyhow::Result<Vec<Sourcetable>> {
        let v: serde_json::Value = serde_json::from_str(&self.get_text("/sourcetables").await?)?;
        // Selon la version : tableau de tables ou objet {nom: table}.
        let items: Vec<serde_json::Value> = match v {
            serde_json::Value::Array(a) => a,
            serde_json::Value::Object(o) => o.into_iter().map(|(_, v)| v).collect(),
            _ => vec![],
        };
        Ok(items
            .into_iter()
            .filter_map(|i| serde_json::from_value(i).ok())
            .collect())
    }

    pub async fn raw(&self, what: &str) -> anyhow::Result<String> {
        self.get_text(&format!("/{what}")).await
    }

    pub async fn reload(&self) -> anyhow::Result<serde_json::Value> {
        self.post_form("/reload", &[]).await
    }

    pub async fn drop_session(&self, id: i64) -> anyhow::Result<serde_json::Value> {
        self.post_form("/drop", &[("id", id.to_string())]).await
    }
}

// Bound memory even when Content-Length is absent or false. The total HTTP
// timeout also covers streaming. No response body is included in errors.
const MAX_RESPONSE_BYTES: usize = 8 * 1024 * 1024;
async fn bounded_text(mut response: reqwest::Response) -> anyhow::Result<String> {
    if response
        .content_length()
        .is_some_and(|n| n > MAX_RESPONSE_BYTES as u64)
    {
        anyhow::bail!("caster response too large");
    }
    let mut bytes = Vec::new();
    while let Some(chunk) = response.chunk().await.map_err(|e| e.without_url())? {
        if chunk.len() > MAX_RESPONSE_BYTES - bytes.len() {
            anyhow::bail!("caster response too large");
        }
        bytes.extend_from_slice(&chunk);
    }
    String::from_utf8(bytes).map_err(|_| anyhow::anyhow!("invalid caster response encoding"))
}
#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lecture_net_amont_et_fork() {
        let j = r#"{"12":{"ip":"10.0.0.2","port":50000,"id":12,"received_bytes":1200,"sent_bytes":30,
            "type":"source","wildcard":false,"mountpoint":"STN","start":"2026-10-31T09:00:00.000000Z",
            "tcp_info":{"rtt":1500,"rttvar":3}},
            "13":{"id":13,"received_bytes":80,"sent_bytes":90000,"type":"client","wildcard":false,
            "mountpoint":"NEAR","position":{"lat":43.9,"lon":4.8},"source_virtual":true,
            "virtual_mountpoint":"STN","distance_km":1.2,
            "gga":{"count":3,"bad_count":0,"date":"2026-10-31T11:16:24.141Z","utc":"111624.00",
            "quality":4,"nsats":12,"hdop":1.0,"alt":100.0}}}"#;
        let m: HashMap<String, NetSession> = serde_json::from_str(j).unwrap();
        let c = &m["13"];
        assert_eq!(c.kind, "client");
        assert_eq!(c.virtual_mountpoint.as_deref(), Some("STN"));
        let g = c.gga.as_ref().unwrap();
        assert_eq!((g.count, g.quality, g.diff_age), (3, Some(4), None));
        assert!(m["12"].gga.is_none());
        assert!(c.vbs.is_none());
        assert_eq!(m["12"].tcp_info.as_ref().unwrap().rtt, Some(1500));
        let j = r#"{"14":{"id":14,"type":"client","mountpoint":"VBS","source_virtual":true,
            "virtual_mountpoint":"46.040001/3.100000/197.0?c=14.1","vbs":{"active":true,"attached_s":42}}}"#;
        let m: HashMap<String, NetSession> = serde_json::from_str(j).unwrap();
        let v = m["14"].vbs.as_ref().unwrap();
        assert!(v.active);
        assert_eq!(v.attached_s, Some(42));
    }

    async fn fixture(response: Vec<u8>) -> Mapi {
        use tokio::io::{AsyncReadExt, AsyncWriteExt};
        let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let port = listener.local_addr().unwrap().port();
        tokio::spawn(async move {
            let (mut stream, _) = listener.accept().await.unwrap();
            let mut request = [0; 8192];
            let _ = stream.read(&mut request).await;
            let _ = stream.write_all(&response).await;
        });
        Mapi::new("127.0.0.1", port, "fixture-user", "fixture-secret").unwrap()
    }

    #[tokio::test]
    async fn refuses_redirect_without_contacting_target() {
        let target = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let response = format!("HTTP/1.1 307 Temporary Redirect\r\nLocation: http://{}/capture\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", target.local_addr().unwrap());
        let client = fixture(response.into_bytes()).await;
        let error = client.reload().await.unwrap_err().to_string();
        assert!(error.contains("307"));
        assert!(!error.contains("fixture-secret"));
        assert!(
            tokio::time::timeout(Duration::from_millis(100), target.accept())
                .await
                .is_err()
        );
    }

    #[tokio::test]
    async fn refuses_declared_oversize_before_body() {
        let response = format!(
            "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
            MAX_RESPONSE_BYTES + 1
        );
        let client = fixture(response.into_bytes()).await;
        assert!(client
            .raw("net")
            .await
            .unwrap_err()
            .to_string()
            .contains("too large"));
    }

    #[tokio::test]
    async fn refuses_chunked_oversize() {
        let mut response =
            b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n".to_vec();
        for _ in 0..=MAX_RESPONSE_BYTES / 4096 {
            response.extend_from_slice(b"1000\r\n");
            response.extend_from_slice(&[b'x'; 4096]);
            response.extend_from_slice(b"\r\n");
        }
        response.extend_from_slice(b"0\r\n\r\n");
        let client = fixture(response).await;
        assert!(client
            .raw("net")
            .await
            .unwrap_err()
            .to_string()
            .contains("too large"));
    }

    #[tokio::test]
    async fn malformed_ack_is_not_success_and_body_is_private() {
        let client = fixture(
            b"HTTP/1.1 200 OK\r\nContent-Length: 14\r\nConnection: close\r\n\r\nfixture-secret"
                .to_vec(),
        )
        .await;
        let error = client.drop_session(123).await.unwrap_err().to_string();
        assert_eq!(error, "invalid caster JSON response");
    }

    #[tokio::test]
    async fn valid_ack_and_net_remain_compatible() {
        let client = fixture(
            b"HTTP/1.1 200 OK\r\nContent-Length: 11\r\nConnection: close\r\n\r\n{\"ok\":true}"
                .to_vec(),
        )
        .await;
        assert_eq!(client.reload().await.unwrap()["ok"], true);
        let client = fixture(
            b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}".to_vec(),
        )
        .await;
        assert!(client.net().await.unwrap().is_empty());
    }
}
