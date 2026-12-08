//! Réponse d'un caster NTRIP (en-tête, ICY, corps chunked) lue par le client `ntrip`, de bout en
//! bout sur la boucle locale : un faux caster rend les octets du fuzzeur puis ferme.
//!
//! Chaque itération écoute sur une autre adresse de 127.0.0.0/8 : les connexions closes restent
//! en TIME_WAIT une minute, et sur une seule adresse elles épuisent les ports éphémères (environ
//! 28 000 connexions) ; le faux caster lui-même est borné dans le temps.
#![no_main]
use libfuzzer_sys::fuzz_target;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::OnceLock;
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};

fn rt() -> &'static tokio::runtime::Runtime {
    static RT: OnceLock<tokio::runtime::Runtime> = OnceLock::new();
    RT.get_or_init(|| {
        tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .expect("runtime tokio")
    })
}

/// 127.1.0.1 à 127.1.255.254, tour à tour.
fn next_addr() -> String {
    static N: AtomicU32 = AtomicU32::new(0);
    let n = N.fetch_add(1, Ordering::Relaxed) % 65_534 + 1;
    format!("127.1.{}.{}", n >> 8, n & 0xff)
}

fuzz_target!(|data: &[u8]| {
    // Premier octet : version demandée (en-têtes v1 ou v2) ; le reste : réponse du caster.
    let Some((&v, reply)) = data.split_first() else {
        return;
    };
    let version = if v & 1 == 0 {
        ntrip::Version::V1
    } else {
        ntrip::Version::V2
    };
    let reply = reply.to_vec();
    rt().block_on(async move {
        let host = next_addr();
        let Ok(l) = tokio::net::TcpListener::bind((host.as_str(), 0)).await else {
            return; // adresse indisponible : pas une erreur du client
        };
        let Ok(port) = l.local_addr().map(|a| a.port()) else {
            return;
        };
        let t = Duration::from_secs(2);
        let server = tokio::spawn(tokio::time::timeout(Duration::from_secs(10), async move {
            if let Ok((mut s, _)) = l.accept().await {
                let mut req = [0u8; 2048];
                let _ = s.read(&mut req).await;
                let _ = s.write_all(&reply).await;
                let _ = s.shutdown().await;
            }
        }));
        let ep = ntrip::Endpoint::new(host, port);
        if let Ok(Ok(mut c)) =
            tokio::time::timeout(t, ntrip::Client::connect(&ep, "FUZZ", version, None)).await
        {
            let mut buf = [0u8; 512];
            for _ in 0..256 {
                match tokio::time::timeout(t, c.read(&mut buf)).await {
                    Ok(Ok(n)) if n > 0 => {}
                    _ => break,
                }
            }
        }
        server.abort();
        let _ = server.await;
    });
});
