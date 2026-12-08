//! Sortie « serveur NTRIP » : ce que produit le récepteur est poussé vers un caster sous un point de
//! montage (NTRIP 1 `SOURCE`, NTRIP 2 `POST`, TLS au choix). Le récepteur et l'appareil servent alors
//! de base, comme avec la sortie « NTRIP Server » de GNSS Master.
//!
//! Par défaut, seules les trames RTCM 3 valides du récepteur partent (le NMEA et l'UBX du même port
//! restent sur l'appareil) ; `raw = true` envoie tout le flux tel quel. Reprise selon le document 7
//! (mêmes délais que le client NTRIP).

use std::sync::Arc;
use std::time::{Duration, Instant};

use bytes::Bytes;
use station_core::backoff::{classify, jitter, Backoff, Cause};
use tokio::sync::broadcast;

use crate::state::{now_ms, Shared};

/// Envoi jugé bloqué au-delà de ce délai : le caster ne lit plus, on se reconnecte.
const SEND_TIMEOUT: Duration = Duration::from_secs(10);

/// Paramètres de la sortie, secret déjà lu.
#[derive(Clone)]
pub struct SourceParams {
    pub endpoint: ntrip::Endpoint,
    pub mountpoint: String,
    pub version: ntrip::Version,
}

fn state_of(cause: Cause) -> &'static str {
    match cause {
        Cause::Disconnect => "retry",
        Cause::Conflict => "conflict",
        Cause::Unauthorized => "auth_refused",
        Cause::NotFound => "not_found",
    }
}

/// Fait vivre la sortie ; `rx` reçoit les morceaux à envoyer (trames ou flux brut).
pub async fn run(p: SourceParams, shared: Arc<Shared>, mut rx: broadcast::Receiver<Bytes>) {
    let mut backoff = Backoff::new();
    loop {
        shared.source.lock().unwrap().state = "connecting";
        let cause = match ntrip::Source::connect(&p.endpoint, &p.mountpoint, p.version).await {
            Err(e) => {
                let msg = e.to_string();
                tracing::warn!("serveur ntrip {} : {msg}", p.mountpoint);
                shared.source.lock().unwrap().last_error = Some(msg);
                classify(&e)
            }
            Ok(mut src) => {
                let since = Instant::now();
                {
                    let mut s = shared.source.lock().unwrap();
                    s.state = "connected";
                    s.sessions += 1;
                    s.connected_since_ms = Some(now_ms());
                    s.next_retry_ms = None;
                }
                tracing::info!("serveur ntrip {} : connecté", p.mountpoint);
                // Ce qui a été produit pendant la coupure n'intéresse plus personne.
                rx = rx.resubscribe();
                let msg = loop {
                    match rx.recv().await {
                        Ok(chunk) => {
                            match tokio::time::timeout(SEND_TIMEOUT, src.send(&chunk)).await {
                                Err(_) => break "envoi : délai dépassé".to_string(),
                                Ok(Err(e)) => break format!("envoi : {e}"),
                                Ok(Ok(())) => {
                                    let mut s = shared.source.lock().unwrap();
                                    s.bytes_out += chunk.len() as u64;
                                    s.chunks_out += 1;
                                    s.last_send_ms = Some(now_ms());
                                }
                            }
                        }
                        Err(broadcast::error::RecvError::Lagged(n)) => {
                            shared.source.lock().unwrap().chunks_dropped += n;
                        }
                        Err(broadcast::error::RecvError::Closed) => return,
                    }
                };
                tracing::warn!("serveur ntrip {} : {msg}", p.mountpoint);
                {
                    let mut s = shared.source.lock().unwrap();
                    s.connected_since_ms = None;
                    s.last_error = Some(msg);
                }
                backoff.session_ended(since.elapsed());
                Cause::Disconnect
            }
        };
        let d = backoff.next(cause, jitter());
        {
            let mut s = shared.source.lock().unwrap();
            s.state = state_of(cause);
            s.next_retry_ms = Some(now_ms() + d.wait.as_millis() as i64);
        }
        // Pendant l'attente, le flux continue d'arriver : il est jeté (resubscribe au retour).
        tokio::time::sleep(d.wait).await;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::{CorrectionStatus, SourceStatus};
    use std::sync::Mutex;
    use tokio::io::{AsyncReadExt, AsyncWriteExt};

    /// Faux caster : lit les en-têtes de la source, répond `reply`, enregistre la suite.
    async fn fake_caster(reply: &'static [u8]) -> (u16, Arc<Mutex<Vec<u8>>>) {
        let l = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let port = l.local_addr().unwrap().port();
        let rec = Arc::new(Mutex::new(Vec::new()));
        let r = rec.clone();
        tokio::spawn(async move {
            let (mut s, _) = l.accept().await.unwrap();
            let mut buf = [0u8; 4096];
            let mut head = Vec::new();
            while !head.windows(4).any(|w| w == b"\r\n\r\n") {
                let n = s.read(&mut buf).await.unwrap();
                if n == 0 {
                    return;
                }
                head.extend_from_slice(&buf[..n]);
            }
            let end = head.windows(4).position(|w| w == b"\r\n\r\n").unwrap() + 4;
            r.lock().unwrap().extend_from_slice(&head);
            r.lock().unwrap().push(b'|');
            r.lock().unwrap().extend_from_slice(&head[end..]);
            s.write_all(reply).await.unwrap();
            loop {
                match s.read(&mut buf).await {
                    Ok(0) | Err(_) => return,
                    Ok(n) => r.lock().unwrap().extend_from_slice(&buf[..n]),
                }
            }
        });
        (port, rec)
    }

    fn shared() -> Arc<Shared> {
        let s = Shared::new("essai".into(), CorrectionStatus::new(None, None), vec![]);
        *s.source.lock().unwrap() = SourceStatus::new(Some("essai".into()), Some("BASE".into()));
        Arc::new(s)
    }

    async fn pushed(rec: &Arc<Mutex<Vec<u8>>>, want: usize) -> Vec<u8> {
        for _ in 0..200 {
            let v = rec.lock().unwrap().clone();
            if let Some(i) = v.iter().position(|&c| c == b'|') {
                if v.len() - i > want {
                    return v;
                }
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        rec.lock().unwrap().clone()
    }

    #[tokio::test]
    async fn ntrip1_source_et_envoi() {
        let (port, rec) = fake_caster(b"ICY 200 OK\r\n\r\n").await;
        let sh = shared();
        let (tx, rx) = broadcast::channel(16);
        let p = SourceParams {
            endpoint: ntrip::Endpoint::new("127.0.0.1", port).with_auth("", "secret-source"),
            mountpoint: "BASE".into(),
            version: ntrip::Version::V1,
        };
        let task = tokio::spawn(run(p, sh.clone(), rx));
        for _ in 0..200 {
            if sh.source.lock().unwrap().state == "connected" {
                break;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        assert_eq!(sh.source.lock().unwrap().state, "connected");
        tx.send(Bytes::from_static(b"\xD3\x00\x01abcd")).unwrap();
        let v = pushed(&rec, 7).await;
        let text = String::from_utf8_lossy(&v);
        assert!(text.starts_with("SOURCE secret-source /BASE\r\n"), "{text}");
        assert!(v.ends_with(b"\xD3\x00\x01abcd"));
        assert_eq!(sh.source.lock().unwrap().bytes_out, 7);
        task.abort();
    }

    #[tokio::test]
    async fn ntrip2_post_et_refus() {
        let (port, rec) = fake_caster(b"HTTP/1.1 200 OK\r\n\r\n").await;
        let sh = shared();
        let (tx, rx) = broadcast::channel(16);
        let p = SourceParams {
            endpoint: ntrip::Endpoint::new("127.0.0.1", port).with_auth("base", "mdp"),
            mountpoint: "BASE".into(),
            version: ntrip::Version::V2,
        };
        let task = tokio::spawn(run(p, sh.clone(), rx));
        for _ in 0..200 {
            if sh.source.lock().unwrap().state == "connected" {
                break;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        tx.send(Bytes::from_static(b"xyz")).unwrap();
        let v = pushed(&rec, 3).await;
        let text = String::from_utf8_lossy(&v);
        assert!(text.starts_with("POST /BASE HTTP/1.1\r\n"), "{text}");
        assert!(
            text.contains("Ntrip-Version: Ntrip/2.0") && text.contains("Authorization: Basic ")
        );
        task.abort();

        // Mot de passe refusé : état « auth_refused », reprise espacée (document 7).
        let (port, _) = fake_caster(b"HTTP/1.1 401 Unauthorized\r\n\r\n").await;
        let sh = shared();
        let (_tx, rx) = broadcast::channel::<Bytes>(16);
        let p = SourceParams {
            endpoint: ntrip::Endpoint::new("127.0.0.1", port).with_auth("base", "faux"),
            mountpoint: "BASE".into(),
            version: ntrip::Version::V2,
        };
        let task = tokio::spawn(run(p, sh.clone(), rx));
        for _ in 0..200 {
            if sh.source.lock().unwrap().state == "auth_refused" {
                break;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        let st = sh.source.lock().unwrap().clone();
        assert_eq!(st.state, "auth_refused");
        assert!(st.next_retry_ms.unwrap() - now_ms() > 300_000);
        task.abort();
    }
}
