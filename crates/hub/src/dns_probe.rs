//! Read-only DNS credential probe. Fixed endpoints, no retries or provider bodies in errors.
use serde_json::Value;
use std::time::Duration;

async fn get(
    _client: &reqwest::Client,
    request: reqwest::RequestBuilder,
) -> Result<Value, &'static str> {
    let mut response = request.send().await.map_err(|_| "transport_failed")?;
    if !response.status().is_success() {
        return Err("provider_refused");
    }
    let mut bytes = Vec::new();
    while let Some(chunk) = response.chunk().await.map_err(|_| "transport_failed")? {
        if bytes.len() + chunk.len() > 65536 {
            return Err("response_too_large");
        }
        bytes.extend_from_slice(&chunk);
    }
    serde_json::from_slice(&bytes).map_err(|_| "invalid_response")
}
fn field<'a>(v: &'a Value, name: &str) -> Result<&'a str, &'static str> {
    v.get(name)
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty() && s.len() <= 4096 && s.bytes().all(|b| b.is_ascii_graphic()))
        .ok_or("invalid_credentials")
}
fn valid_zone(zone: &str) -> bool {
    zone.len() <= 253
        && zone.contains('.')
        && zone.split('.').all(|s| {
            !s.is_empty()
                && s.len() <= 63
                && !s.starts_with('-')
                && !s.ends_with('-')
                && s.bytes()
                    .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-')
        })
}
fn cloudflare_result(v: &Value, zone: &str) -> Result<(), &'static str> {
    let rows = v
        .get("result")
        .and_then(Value::as_array)
        .ok_or("invalid_response")?;
    if v["success"] != true
        || rows.len() != 1
        || v["result_info"]["total_count"] != 1
        || rows[0]["name"] != zone
        || rows[0]["status"] != "active"
    {
        return Err("zone_not_verified");
    }
    let id = rows[0]["id"].as_str().ok_or("invalid_response")?;
    if id.len() != 32 || !id.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err("invalid_response");
    }
    Ok(())
}
pub async fn check(provider: &str, zone: &str, credentials: &Value) -> Result<(), &'static str> {
    let base = match provider {
        "cloudflare" => "https://api.cloudflare.com/client/v4",
        "ovh" => "https://eu.api.ovh.com/1.0",
        _ => return Err("invalid_provider"),
    };
    check_at(provider, zone, credentials, base).await
}
async fn check_at(
    provider: &str,
    zone: &str,
    credentials: &Value,
    base: &str,
) -> Result<(), &'static str> {
    if !valid_zone(zone) {
        return Err("invalid_zone");
    }
    tokio::time::timeout(Duration::from_secs(15), async {
        let client = reqwest::Client::builder()
            .no_proxy()
            .redirect(reqwest::redirect::Policy::none())
            .timeout(Duration::from_secs(7))
            .build()
            .map_err(|_| "transport_failed")?;
        if provider == "cloudflare" {
            let v = get(
                &client,
                client
                    .get(format!("{base}/zones"))
                    .query(&[("name", zone), ("page", "1"), ("per_page", "5")])
                    .bearer_auth(field(credentials, "api_token")?),
            )
            .await?;
            cloudflare_result(&v, zone)
        } else if provider == "ovh" {
            let time = get(&client, client.get(format!("{base}/auth/time")))
                .await?
                .as_u64()
                .filter(|n| *n > 0)
                .ok_or("invalid_response")?;
            let url = format!("{base}/domain/zone/{zone}");
            let ak = field(credentials, "application_key")?;
            let secret = field(credentials, "application_secret")?;
            let ck = field(credentials, "consumer_key")?;
            let input = format!("{secret}+{ck}+GET+{url}++{time}");
            let hash =
                ring::digest::digest(&ring::digest::SHA1_FOR_LEGACY_USE_ONLY, input.as_bytes());
            let signature = format!(
                "$1${}",
                hash.as_ref()
                    .iter()
                    .map(|b| format!("{b:02x}"))
                    .collect::<String>()
            );
            let v = get(
                &client,
                client
                    .get(url)
                    .header("X-Ovh-Application", ak)
                    .header("X-Ovh-Consumer", ck)
                    .header("X-Ovh-Timestamp", time.to_string())
                    .header("X-Ovh-Signature", signature),
            )
            .await?;
            if v["name"] != zone {
                return Err("zone_not_verified");
            }
            Ok(())
        } else {
            Err("invalid_provider")
        }
    })
    .await
    .map_err(|_| "deadline_exceeded")?
}
#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::io::{Read, Write};
    fn server(status: &str, body: String) -> (String, std::thread::JoinHandle<String>) {
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let base = format!("http://{}", l.local_addr().unwrap());
        let status = status.to_owned();
        let thread = std::thread::spawn(move || {
            let (mut s, _) = l.accept().unwrap();
            s.set_read_timeout(Some(Duration::from_secs(3))).unwrap();
            let mut request = Vec::new();
            let mut b = [0; 1];
            while !request.ends_with(b"\r\n\r\n") {
                s.read_exact(&mut b).unwrap();
                request.push(b[0]);
                assert!(request.len() < 16384);
            }
            let response = format!(
                "HTTP/1.1 {status}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                body.len()
            );
            let _ = s.write_all(response.as_bytes());
            String::from_utf8(request).unwrap()
        });
        (base, thread)
    }
    fn good() -> Value {
        json!({"success":true,"result":[{"id":"0123456789abcdef0123456789abcdef","name":"example.org","status":"active"}],"result_info":{"total_count":1}})
    }
    #[tokio::test]
    async fn dns_probe_cloudflare_local_request() {
        let (base, t) = server("200 OK", good().to_string());
        assert_eq!(
            check_at(
                "cloudflare",
                "example.org",
                &json!({"api_token":"fixture-token"}),
                &base
            )
            .await,
            Ok(())
        );
        let request = t.join().unwrap();
        assert!(request.starts_with("GET /zones?name=example.org&page=1&per_page=5 "));
        assert!(request
            .to_lowercase()
            .contains("authorization: bearer fixture-token"));
    }
    #[tokio::test]
    async fn dns_probe_refuses_redirect_errors_and_large_body() {
        for (status, body, expected) in [
            (
                "302 Found",
                "secret provider text".into(),
                "provider_refused",
            ),
            (
                "401 Unauthorized",
                "secret provider text".into(),
                "provider_refused",
            ),
            ("200 OK", "x".repeat(65537), "response_too_large"),
            ("200 OK", "not json".into(), "invalid_response"),
        ] {
            let (base, t) = server(status, body);
            assert_eq!(
                check_at(
                    "cloudflare",
                    "example.org",
                    &json!({"api_token":"fixture-token"}),
                    &base
                )
                .await,
                Err(expected)
            );
            t.join().unwrap();
        }
    }
    #[test]
    fn dns_probe_requires_exact_single_active_zone() {
        for changed in [json!({}), json!({"success":true,"result":[]})] {
            assert!(cloudflare_result(&changed, "example.org").is_err());
        }
        let v = good();
        assert!(cloudflare_result(&v, "other.org").is_err());
        for (path, value) in [("status", json!("pending")), ("id", json!("short"))] {
            let mut v = good();
            v["result"][0][path] = value;
            assert!(cloudflare_result(&v, "example.org").is_err());
        }
        for zone in [
            "example.org/path",
            "EXAMPLE.org",
            "example.org.",
            "a..org",
            "-a.org",
        ] {
            assert!(!valid_zone(zone));
        }
    }
    #[tokio::test]
    async fn dns_probe_ovh_signs_read_only_zone_request() {
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let base = format!("http://{}", l.local_addr().unwrap());
        let signed_url = format!("{base}/domain/zone/example.org");
        let t = std::thread::spawn(move || {
            let mut requests = Vec::new();
            for body in ["1794160000", "{\"name\":\"example.org\"}"] {
                let (mut s, _) = l.accept().unwrap();
                s.set_read_timeout(Some(Duration::from_secs(3))).unwrap();
                let mut request = Vec::new();
                let mut b = [0; 1];
                while !request.ends_with(b"\r\n\r\n") {
                    s.read_exact(&mut b).unwrap();
                    request.push(b[0]);
                    assert!(request.len() < 16384);
                }
                s.write_all(
                    format!(
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                        body.len()
                    )
                    .as_bytes(),
                )
                .unwrap();
                requests.push(String::from_utf8(request).unwrap());
            }
            requests
        });
        assert_eq!(check_at("ovh","example.org",&json!({"application_key":"fixture-app","application_secret":"fixture-secret","consumer_key":"fixture-consumer"}),&base).await,Ok(()));
        let requests = t.join().unwrap();
        assert!(requests[0].starts_with("GET /auth/time "));
        assert!(!requests[0].contains("fixture-"));
        assert!(requests[1].starts_with("GET /domain/zone/example.org "));
        let payload = format!("fixture-secret+fixture-consumer+GET+{signed_url}++1794160000");
        let expected =
            ring::digest::digest(&ring::digest::SHA1_FOR_LEGACY_USE_ONLY, payload.as_bytes())
                .as_ref()
                .iter()
                .map(|b| format!("{b:02x}"))
                .collect::<String>();
        assert!(requests[1].contains(&format!("$1${expected}")));
        assert!(!requests[1].contains("fixture-secret"));
    }
}
