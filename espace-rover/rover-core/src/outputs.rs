//! Redistribution du NMEA du récepteur, phrases inchangées, pour SW Maps, QField, QGIS : serveur
//! TCP (plusieurs clients), client TCP vers un serveur distant, et envoi UDP.
//!
//! Le cœur ne bloque jamais sur une sortie : les phrases passent par un canal de diffusion, et un
//! client TCP qui prend du retard (canal débordé ou écriture de plus de 2 s) est coupé.

use std::net::SocketAddr;
use std::sync::Arc;
use std::time::Duration;

use bytes::Bytes;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream, UdpSocket};
use tokio::sync::broadcast;
use tokio::sync::broadcast::error::RecvError;

use crate::state::Shared;

const WRITE_TIMEOUT: Duration = Duration::from_secs(2);

fn with<F: FnOnce(&mut crate::state::OutputStatus)>(shared: &Shared, idx: usize, f: F) {
    if let Some(o) = shared.outputs.lock().unwrap().get_mut(idx) {
        f(o);
    }
}

/// Serveur NMEA TCP sur un écouteur déjà lié.
pub async fn tcp_server(
    idx: usize,
    listener: TcpListener,
    max_clients: usize,
    tx: broadcast::Sender<Bytes>,
    shared: Arc<Shared>,
) {
    loop {
        let (sock, peer) = match listener.accept().await {
            Ok(x) => x,
            Err(e) => {
                with(&shared, idx, |o| o.last_error = Some(e.to_string()));
                tokio::time::sleep(Duration::from_millis(200)).await;
                continue;
            }
        };
        let full = {
            let mut o = shared.outputs.lock().unwrap();
            match o.get_mut(idx) {
                Some(o) if o.clients >= max_clients => {
                    o.clients_refused += 1;
                    true
                }
                Some(o) => {
                    o.clients += 1;
                    o.clients_total += 1;
                    false
                }
                None => true,
            }
        };
        if full {
            drop(sock);
            continue;
        }
        tracing::debug!("nmea tcp : client {peer}");
        let rx = tx.subscribe();
        let shared = shared.clone();
        tokio::spawn(async move {
            let slow = client(sock, rx, &shared, idx).await;
            with(&shared, idx, |o| {
                o.clients = o.clients.saturating_sub(1);
                if slow {
                    o.clients_dropped_slow += 1;
                }
            });
        });
    }
}

/// Sert un client ; rend `true` s'il a été coupé pour lenteur.
async fn client(
    sock: TcpStream,
    mut rx: broadcast::Receiver<Bytes>,
    shared: &Shared,
    idx: usize,
) -> bool {
    let _ = sock.set_nodelay(true);
    let (mut rd, mut wr) = sock.into_split();
    let mut sink = [0u8; 512];
    loop {
        tokio::select! {
            m = rx.recv() => match m {
                Ok(b) => {
                    match tokio::time::timeout(WRITE_TIMEOUT, wr.write_all(&b)).await {
                        Ok(Ok(())) => with(shared, idx, |o| o.sentences_sent += 1),
                        Ok(Err(_)) => return false,
                        Err(_) => return true,
                    }
                }
                Err(RecvError::Lagged(_)) => return true,
                Err(RecvError::Closed) => return false,
            },
            // Ce que le client envoie est ignoré ; on surveille seulement la fermeture.
            r = rd.read(&mut sink) => match r {
                Ok(0) | Err(_) => return false,
                Ok(_) => {}
            },
        }
    }
}

/// Client TCP : se connecte à `address` et y envoie les phrases ; reconnexion de 2 à 30 s.
pub async fn tcp_client(
    idx: usize,
    address: String,
    tx: broadcast::Sender<Bytes>,
    shared: Arc<Shared>,
) {
    let mut wait = Duration::from_secs(2);
    loop {
        with(&shared, idx, |o| o.state = "connecting");
        let conn =
            tokio::time::timeout(Duration::from_secs(10), TcpStream::connect(&address)).await;
        match conn {
            Ok(Ok(mut s)) => {
                let _ = s.set_nodelay(true);
                wait = Duration::from_secs(2);
                with(&shared, idx, |o| {
                    o.state = "sending";
                    o.clients = 1;
                    o.clients_total += 1;
                });
                let mut rx = tx.subscribe();
                let msg = loop {
                    match rx.recv().await {
                        Ok(b) => match tokio::time::timeout(WRITE_TIMEOUT, s.write_all(&b)).await {
                            Ok(Ok(())) => with(&shared, idx, |o| o.sentences_sent += 1),
                            Ok(Err(e)) => break e.to_string(),
                            Err(_) => break "écriture : délai dépassé".to_string(),
                        },
                        Err(RecvError::Lagged(n)) => with(&shared, idx, |o| o.sentences_lost += n),
                        Err(RecvError::Closed) => return,
                    }
                };
                with(&shared, idx, |o| {
                    o.state = "error";
                    o.clients = 0;
                    o.last_error = Some(msg);
                });
            }
            Ok(Err(e)) => with(&shared, idx, |o| {
                o.state = "error";
                o.last_error = Some(e.to_string());
            }),
            Err(_) => with(&shared, idx, |o| {
                o.state = "error";
                o.last_error = Some("connexion : délai dépassé".into());
            }),
        }
        tokio::time::sleep(wait).await;
        wait = (wait * 2).min(Duration::from_secs(30));
    }
}

/// Envoi UDP, une phrase par datagramme.
pub async fn udp_sender(
    idx: usize,
    socket: UdpSocket,
    target: SocketAddr,
    tx: broadcast::Sender<Bytes>,
    shared: Arc<Shared>,
) {
    let mut rx = tx.subscribe();
    with(&shared, idx, |o| o.state = "sending");
    loop {
        match rx.recv().await {
            Ok(b) => match socket.send_to(&b, target).await {
                Ok(_) => with(&shared, idx, |o| o.sentences_sent += 1),
                Err(e) => with(&shared, idx, |o| {
                    o.sentences_lost += 1;
                    o.last_error = Some(e.to_string());
                }),
            },
            Err(RecvError::Lagged(n)) => with(&shared, idx, |o| o.sentences_lost += n),
            Err(RecvError::Closed) => return,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::{CorrectionStatus, OutputStatus};
    use tokio::io::AsyncBufReadExt;

    fn shared() -> Arc<Shared> {
        Arc::new(Shared::new(
            "essai".into(),
            CorrectionStatus::new(None, None),
            vec![OutputStatus::new("serveur".into())],
        ))
    }

    #[tokio::test]
    async fn client_lent_coupe_sans_retenir_les_autres() {
        let sh = shared();
        let (tx, _) = broadcast::channel::<Bytes>(16);
        let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = l.local_addr().unwrap();
        tokio::spawn(tcp_server(0, l, 4, tx.clone(), sh.clone()));
        // Le client lent ne lit jamais ; le rapide lit tout.
        let _slow = TcpStream::connect(addr).await.unwrap();
        let fast = TcpStream::connect(addr).await.unwrap();
        let mut fast = tokio::io::BufReader::new(fast);
        for _ in 0..50 {
            if sh.outputs.lock().unwrap()[0].clients == 2 {
                break;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        let line = Bytes::from(format!("$GPTXT,{}*00\r\n", "x".repeat(1000)));
        let mut got = 0;
        for i in 0..10_000 {
            tx.send(line.clone()).unwrap();
            if i % 8 == 0 {
                // Laisse le client rapide suivre ; le lent finit par déborder du canal.
                let mut s = String::new();
                while got < i {
                    s.clear();
                    fast.read_line(&mut s).await.unwrap();
                    got += 1;
                }
            }
        }
        for _ in 0..500 {
            if sh.outputs.lock().unwrap()[0].clients_dropped_slow == 1 {
                break;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        let o = sh.outputs.lock().unwrap()[0].clone();
        assert_eq!(o.clients_dropped_slow, 1, "{o:?}");
        assert_eq!(o.clients, 1);
    }

    #[tokio::test]
    async fn client_tcp_envoie_et_se_reconnecte() {
        let sh = shared();
        let (tx, _) = broadcast::channel::<Bytes>(16);
        let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = l.local_addr().unwrap();
        tokio::spawn(tcp_client(0, addr.to_string(), tx.clone(), sh.clone()));
        let (s, _) = l.accept().await.unwrap();
        for _ in 0..100 {
            if sh.outputs.lock().unwrap()[0].state == "sending" {
                break;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        tx.send(Bytes::from_static(b"$GPGGA,1*00\r\n")).unwrap();
        let mut r = tokio::io::BufReader::new(s);
        let mut line = String::new();
        r.read_line(&mut line).await.unwrap();
        assert_eq!(line, "$GPGGA,1*00\r\n");
        // Le serveur ferme : le client le voit à l'écriture suivante, puis revient.
        drop(r);
        let again = tokio::spawn(async move { l.accept().await.unwrap() });
        for _ in 0..300 {
            let _ = tx.send(Bytes::from_static(b"$GPGGA,2*00\r\n"));
            if again.is_finished() {
                break;
            }
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        assert!(again.is_finished(), "pas de reconnexion");
        assert_eq!(sh.outputs.lock().unwrap()[0].clients_total, 2);
    }

    #[tokio::test]
    async fn nombre_de_clients_borne() {
        let sh = shared();
        let (tx, _) = broadcast::channel::<Bytes>(16);
        let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = l.local_addr().unwrap();
        tokio::spawn(tcp_server(0, l, 1, tx, sh.clone()));
        let _a = TcpStream::connect(addr).await.unwrap();
        let mut b = TcpStream::connect(addr).await.unwrap();
        let mut buf = [0u8; 1];
        // Le second est fermé aussitôt.
        let n = tokio::time::timeout(Duration::from_secs(2), b.read(&mut buf))
            .await
            .unwrap()
            .unwrap_or(0);
        assert_eq!(n, 0);
        assert_eq!(sh.outputs.lock().unwrap()[0].clients_refused, 1);
    }
}
