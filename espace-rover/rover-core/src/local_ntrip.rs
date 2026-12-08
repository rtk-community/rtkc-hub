//! Serveur NTRIP sur le réseau local.
//!
//! Le téléphone a déjà reçu les corrections d'un caster. Un autre appareil du même réseau
//! (QField, un second récepteur) les redemande ici, sur le point de montage choisi. Rien
//! n'écoute tant que `ntrip_local` est absent de la configuration : c'est l'arrêt par défaut.
//! Ce n'est pas la poussée vers un caster (`ntrip_server`) : ici, on ne fait que rejouer les
//! octets RTCM déjà vérifiés.

use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Arc;
use std::time::Duration;

use bytes::Bytes;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream};
use tokio::sync::broadcast;

const WRITE_TIMEOUT: Duration = Duration::from_secs(2);

/// Accepte les clients et leur rejoue `tx` après la réponse `ICY 200 OK`.
///
/// Au-delà de `max_clients`, la connexion est fermée. `password` : si présent, la requête
/// doit porter `Authorization: Basic` de l'utilisateur `rover` et de ce mot de passe.
/// Le mot de passe n'est pas journalisé.
pub async fn serve(
    listener: TcpListener,
    mountpoint: String,
    tx: broadcast::Sender<Bytes>,
    max_clients: usize,
    password: Option<String>,
) {
    let clients = Arc::new(AtomicUsize::new(0));
    loop {
        match listener.accept().await {
            Ok((sock, addr)) => {
                let deja = clients.fetch_add(1, Ordering::SeqCst);
                if deja >= max_clients {
                    clients.fetch_sub(1, Ordering::SeqCst);
                    tracing::debug!("ntrip local : trop de clients, {addr} refusé");
                    drop(sock);
                    continue;
                }
                tracing::info!("ntrip local : {addr}");
                let mount = mountpoint.clone();
                let tx = tx.clone();
                let password = password.clone();
                let clients = clients.clone();
                tokio::spawn(async move {
                    if let Err(e) = client(sock, &mount, tx, password.as_deref()).await {
                        tracing::debug!("ntrip local : {e}");
                    }
                    clients.fetch_sub(1, Ordering::SeqCst);
                });
            }
            Err(e) => {
                tracing::warn!("ntrip local : acceptation impossible ({e})");
                tokio::time::sleep(Duration::from_secs(1)).await;
            }
        }
    }
}

async fn ecrire(sock: &mut TcpStream, octets: &[u8]) -> Result<(), String> {
    tokio::time::timeout(WRITE_TIMEOUT, sock.write_all(octets))
        .await
        .map_err(|_| "écriture NTRIP trop lente".to_string())?
        .map_err(|e| e.to_string())
}

/// Vrai si l'en-tête porte le mot de passe attendu. La requête n'est pas journalisée.
/// Le jeton est comparé en entier : pas de retour au premier octet différent.
fn autorise(demande: &str, password: &str) -> bool {
    let jeton = base64(&format!("rover:{password}"));
    let attendu = format!("Basic {jeton}");
    let mut vu = false;
    for ligne in demande.lines() {
        let mut parts = ligne.splitn(2, ':');
        let nom = parts.next().unwrap_or("").trim();
        let valeur = parts.next().unwrap_or("").trim();
        let bon_nom = nom.eq_ignore_ascii_case("Authorization");
        let bon_jeton = identiques(valeur.as_bytes(), attendu.as_bytes());
        vu |= bon_nom && bon_jeton;
    }
    vu
}

fn identiques(a: &[u8], b: &[u8]) -> bool {
    let mut diff = a.len() ^ b.len();
    let n = a.len().max(b.len());
    for i in 0..n {
        let x = a.get(i).copied().unwrap_or(0);
        let y = b.get(i).copied().unwrap_or(0);
        diff |= usize::from(x ^ y);
    }
    diff == 0
}

fn base64(octets: &str) -> String {
    const A: &[u8] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let b = octets.as_bytes();
    let mut out = String::new();
    let mut i = 0;
    while i + 3 <= b.len() {
        let n = ((b[i] as u32) << 16) | ((b[i + 1] as u32) << 8) | b[i + 2] as u32;
        out.push(A[((n >> 18) & 63) as usize] as char);
        out.push(A[((n >> 12) & 63) as usize] as char);
        out.push(A[((n >> 6) & 63) as usize] as char);
        out.push(A[(n & 63) as usize] as char);
        i += 3;
    }
    let reste = b.len() - i;
    if reste == 1 {
        let n = (b[i] as u32) << 16;
        out.push(A[((n >> 18) & 63) as usize] as char);
        out.push(A[((n >> 12) & 63) as usize] as char);
        out.push('=');
        out.push('=');
    } else if reste == 2 {
        let n = ((b[i] as u32) << 16) | ((b[i + 1] as u32) << 8);
        out.push(A[((n >> 18) & 63) as usize] as char);
        out.push(A[((n >> 12) & 63) as usize] as char);
        out.push(A[((n >> 6) & 63) as usize] as char);
        out.push('=');
    }
    out
}

async fn client(
    mut sock: TcpStream,
    mount: &str,
    tx: broadcast::Sender<Bytes>,
    password: Option<&str>,
) -> Result<(), String> {
    // Abonné avant la lecture : les premières trames ne sont pas perdues pendant la requête.
    let mut rx = tx.subscribe();
    let demande = lire_requete(&mut sock).await?;
    if let Some(password) = password {
        if !autorise(&demande, password) {
            ecrire(&mut sock, b"HTTP/1.1 401 Unauthorized\r\n\r\n").await?;
            return Ok(());
        }
    }
    let premiere = demande.lines().next().unwrap_or("");
    let chemin = premiere.split_whitespace().nth(1).unwrap_or("");
    let chemin = chemin.split('?').next().unwrap_or("");
    if chemin != format!("/{mount}") {
        let mut table = String::from("SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\n");
        table.push_str(&format!(
            "STR;{mount};local;RTCM 3;0;FRA;0;0;1;0;none;B;N;\r\n"
        ));
        table.push_str("ENDSOURCETABLE\r\n");
        ecrire(&mut sock, table.as_bytes()).await?;
        return Ok(());
    }
    ecrire(&mut sock, b"ICY 200 OK\r\n\r\n").await?;
    loop {
        match rx.recv().await {
            Ok(b) => ecrire(&mut sock, &b).await?,
            Err(broadcast::error::RecvError::Lagged(_)) => continue,
            Err(broadcast::error::RecvError::Closed) => return Ok(()),
        }
    }
}

/// Lit l'en-tête NTRIP, au plus 4 Ko, jusqu'à la ligne vide.
async fn lire_requete(sock: &mut TcpStream) -> Result<String, String> {
    let mut buf = Vec::new();
    let mut tmp = [0u8; 256];
    let fin = tokio::time::Instant::now() + Duration::from_secs(5);
    while buf.len() < 4096 && !buf.windows(4).any(|w| w == b"\r\n\r\n") {
        let n = tokio::time::timeout_at(fin, sock.read(&mut tmp))
            .await
            .map_err(|_| "requête NTRIP trop lente".to_string())?
            .map_err(|e| e.to_string())?;
        if n == 0 {
            return Err("requête NTRIP coupée".to_string());
        }
        buf.extend_from_slice(&tmp[..n]);
    }
    String::from_utf8(buf).map_err(|_| "requête NTRIP illisible".to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn le_client_du_reseau_recoit_les_octets() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let (tx, rx) = broadcast::channel::<Bytes>(8);
        let _abonne = rx;
        tokio::spawn(serve(listener, "ROVER".into(), tx.clone(), 4, None));

        let mut client = TcpStream::connect(addr).await.unwrap();
        client
            .write_all(b"GET /ROVER HTTP/1.0\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
            .await
            .unwrap();
        let mut entete = [0u8; 32];
        let n = tokio::time::timeout(Duration::from_secs(2), client.read(&mut entete))
            .await
            .unwrap()
            .unwrap();
        assert!(std::str::from_utf8(&entete[..n])
            .unwrap()
            .starts_with("ICY 200 OK"));

        let charge = Bytes::from_static(&[0xd3, 0x00, 0x13, 0x3e]);
        tx.send(charge.clone()).unwrap();
        let mut recu = [0u8; 8];
        let n = tokio::time::timeout(Duration::from_secs(2), client.read(&mut recu))
            .await
            .unwrap()
            .unwrap();
        assert_eq!(&recu[..n], charge.as_ref());
    }

    #[tokio::test]
    async fn un_autre_point_recoit_la_table_pas_le_flux() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let (tx, rx) = broadcast::channel::<Bytes>(8);
        let _abonne = rx;
        tokio::spawn(serve(listener, "ROVER".into(), tx.clone(), 4, None));
        tx.send(Bytes::from_static(b"secret")).unwrap();

        let mut client = TcpStream::connect(addr).await.unwrap();
        client.write_all(b"GET / HTTP/1.0\r\n\r\n").await.unwrap();
        let mut recu = vec![0u8; 256];
        let n = tokio::time::timeout(Duration::from_secs(2), client.read(&mut recu))
            .await
            .unwrap()
            .unwrap();
        let texte = std::str::from_utf8(&recu[..n]).unwrap();
        assert!(texte.starts_with("SOURCETABLE 200 OK"), "{texte}");
        assert!(!texte.contains("secret"));
    }

    #[tokio::test]
    async fn un_mauvais_mot_de_passe_recoit_401() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let (tx, rx) = broadcast::channel::<Bytes>(8);
        let _abonne = rx;
        tokio::spawn(serve(
            listener,
            "ROVER".into(),
            tx,
            4,
            Some("secret".into()),
        ));

        let mut client = TcpStream::connect(addr).await.unwrap();
        let jeton = base64("rover:autre");
        let demande = format!("GET /ROVER HTTP/1.0\r\nAuthorization: Basic {jeton}\r\n\r\n");
        client.write_all(demande.as_bytes()).await.unwrap();
        let mut recu = [0u8; 64];
        let n = tokio::time::timeout(Duration::from_secs(2), client.read(&mut recu))
            .await
            .unwrap()
            .unwrap();
        let texte = std::str::from_utf8(&recu[..n]).unwrap();
        assert!(texte.starts_with("HTTP/1.1 401"), "{texte}");
    }

    #[tokio::test]
    async fn le_bon_mot_de_passe_recoit_le_flux() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let (tx, rx) = broadcast::channel::<Bytes>(8);
        let _abonne = rx;
        tokio::spawn(serve(
            listener,
            "ROVER".into(),
            tx.clone(),
            4,
            Some("secret".into()),
        ));

        let mut client = TcpStream::connect(addr).await.unwrap();
        let jeton = base64("rover:secret");
        let demande = format!("GET /ROVER HTTP/1.0\r\nAuthorization: Basic {jeton}\r\n\r\n");
        client.write_all(demande.as_bytes()).await.unwrap();
        let mut entete = [0u8; 32];
        let n = tokio::time::timeout(Duration::from_secs(2), client.read(&mut entete))
            .await
            .unwrap()
            .unwrap();
        assert!(std::str::from_utf8(&entete[..n])
            .unwrap()
            .starts_with("ICY 200 OK"));
    }

    #[tokio::test]
    async fn au_dela_de_la_limite_la_connexion_est_fermee() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let (tx, rx) = broadcast::channel::<Bytes>(8);
        let _abonne = rx;
        tokio::spawn(serve(listener, "ROVER".into(), tx, 1, None));

        let mut premier = TcpStream::connect(addr).await.unwrap();
        premier
            .write_all(b"GET /ROVER HTTP/1.0\r\n\r\n")
            .await
            .unwrap();
        let mut entete = [0u8; 32];
        let n = tokio::time::timeout(Duration::from_secs(2), premier.read(&mut entete))
            .await
            .unwrap()
            .unwrap();
        assert!(std::str::from_utf8(&entete[..n])
            .unwrap()
            .starts_with("ICY 200 OK"));

        let mut second = TcpStream::connect(addr).await.unwrap();
        let lu = tokio::time::timeout(Duration::from_secs(2), second.read(&mut entete)).await;
        match lu {
            Ok(Ok(0)) | Ok(Err(_)) => {}
            autre => panic!("le client en trop doit être fermé sans réponse, obtenu {autre:?}"),
        }
    }

    #[tokio::test]
    async fn un_client_qui_ne_lit_pas_libere_sa_place() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let (tx, rx) = broadcast::channel::<Bytes>(4);
        let _abonne = rx;
        tokio::spawn(serve(listener, "ROVER".into(), tx.clone(), 1, None));

        let mut bloque = TcpStream::connect(addr).await.unwrap();
        bloque
            .write_all(b"GET /ROVER HTTP/1.0\r\n\r\n")
            .await
            .unwrap();
        // Plus gros que le tampon d'émission : l'écriture dépasse les 2 s et la place se libère.
        let gros = Bytes::from(vec![0xD3u8; 8 * 1024 * 1024]);
        let _envoi = tokio::spawn(async move {
            for _ in 0..30 {
                let _ = tx.send(gros.clone());
                tokio::time::sleep(Duration::from_millis(100)).await;
            }
        });

        let debut = tokio::time::Instant::now();
        let mut admis = false;
        while debut.elapsed() < Duration::from_secs(8) {
            let mut suivant = match TcpStream::connect(addr).await {
                Ok(s) => s,
                Err(_) => {
                    tokio::time::sleep(Duration::from_millis(200)).await;
                    continue;
                }
            };
            if suivant
                .write_all(b"GET /ROVER HTTP/1.0\r\n\r\n")
                .await
                .is_err()
            {
                tokio::time::sleep(Duration::from_millis(200)).await;
                continue;
            }
            let mut entete = [0u8; 32];
            match tokio::time::timeout(Duration::from_millis(500), suivant.read(&mut entete)).await
            {
                Ok(Ok(n)) if n > 0 => {
                    let texte = std::str::from_utf8(&entete[..n]).unwrap_or("");
                    if texte.starts_with("ICY 200 OK") {
                        admis = true;
                        break;
                    }
                }
                _ => {}
            }
            tokio::time::sleep(Duration::from_millis(200)).await;
        }
        assert!(admis, "la place du client muet n'a pas été rendue");
    }
}
