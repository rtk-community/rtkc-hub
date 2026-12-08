//! Essai de bout en bout, entièrement sur `127.0.0.1`, sans matériel : faux récepteur (NMEA à 1 Hz,
//! enregistre ce qu'il reçoit), faux caster (répond `ICY 200 OK`, enregistre la GGA, diffuse des
//! trames RTCM), rover au milieu ; on vérifie les corrections, la GGA, le NMEA redistribué et l'API.

use std::net::SocketAddr;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use gnss_codec::geo::{llh_to_ecef, Llh};
use gnss_codec::station::{encode_1005, StationPosition};
use rover_core::config::Config;
use rover_core::demux::encode_ubx;
use rover_core::nmea::{parse_sentence, with_checksum};
use serde_json::Value;
use tokio::io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader};
use tokio::net::{TcpListener, TcpStream, UdpSocket};

type Rec = Arc<Mutex<Vec<u8>>>;

/// Mot de passe d'essai : ne doit apparaître dans aucune réponse de l'API.
const PASSWORD: &str = "essai-mot-de-passe-rover";

/// Une époque au format d'un ZED-F9P (point public : Observatoire de Paris).
fn epoch(i: u32) -> Vec<u8> {
    let t = format!("1235{:02}.00", i % 60);
    let mut v = Vec::new();
    for body in [
        format!("GNRMC,{t},A,4850.14800,N,00220.18400,E,0.012,,021126,,,R,V"),
        format!("GNGGA,{t},4850.14800,N,00220.18400,E,4,12,0.58,67.012,M,46.123,M,1.0,0042"),
        "GNGSA,A,3,02,05,12,15,18,20,24,25,29,,,,1.02,0.58,0.84,1".to_string(),
        "GPGSV,1,1,03,02,45,123,44,05,30,045,40,12,60,270,47,1".to_string(),
        format!("GNGST,{t},0.011,0.012,0.009,45.0,0.010,0.011,0.020"),
    ] {
        v.extend_from_slice(with_checksum(&body).as_bytes());
    }
    // Phrase abîmée et trame UBX entre deux phrases : le démultiplexeur doit les écarter.
    v.extend_from_slice(b"$GNGGA,123500.00,4850.148,N*00\r\n");
    v.extend(encode_ubx(0x01, 0x07, &[0x24; 92]));
    v
}

/// Faux récepteur : NMEA à 1 Hz (première époque tout de suite), enregistre ce qu'il reçoit.
async fn fake_receiver() -> (SocketAddr, Rec) {
    let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = l.local_addr().unwrap();
    let rec: Rec = Arc::default();
    let r = rec.clone();
    tokio::spawn(async move {
        loop {
            let (s, _) = l.accept().await.unwrap();
            let (mut rd, mut wr) = s.into_split();
            let r = r.clone();
            tokio::spawn(async move {
                let mut buf = [0u8; 4096];
                while let Ok(n) = rd.read(&mut buf).await {
                    if n == 0 {
                        break;
                    }
                    r.lock().unwrap().extend_from_slice(&buf[..n]);
                }
            });
            tokio::spawn(async move {
                for i in 0.. {
                    if wr.write_all(&epoch(i)).await.is_err() {
                        return;
                    }
                    tokio::time::sleep(Duration::from_secs(1)).await;
                }
            });
        }
    });
    (addr, rec)
}

/// Faux caster : lit la requête, répond `response`, puis diffuse `stream` (morceaux espacés de
/// `gap`) et garde la connexion ouverte ; enregistre tout ce que le client envoie.
async fn fake_caster(response: &'static [u8], stream: Vec<Vec<u8>>, gap: Duration) -> (u16, Rec) {
    let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let port = l.local_addr().unwrap().port();
    let rec: Rec = Arc::default();
    let r = rec.clone();
    tokio::spawn(async move {
        loop {
            let (s, _) = l.accept().await.unwrap();
            let (mut rd, mut wr) = s.into_split();
            let r2 = r.clone();
            tokio::spawn(async move {
                let mut buf = [0u8; 4096];
                while let Ok(n) = rd.read(&mut buf).await {
                    if n == 0 {
                        break;
                    }
                    r2.lock().unwrap().extend_from_slice(&buf[..n]);
                }
            });
            // Attend la fin des en-têtes de la requête.
            for _ in 0..200 {
                if r.lock().unwrap().windows(4).any(|w| w == b"\r\n\r\n") {
                    break;
                }
                tokio::time::sleep(Duration::from_millis(5)).await;
            }
            let stream = stream.clone();
            tokio::spawn(async move {
                if wr.write_all(response).await.is_err() {
                    return;
                }
                for chunk in stream {
                    tokio::time::sleep(gap).await;
                    if wr.write_all(&chunk).await.is_err() {
                        return;
                    }
                }
                tokio::time::sleep(Duration::from_secs(60)).await;
            });
        }
    });
    (port, rec)
}

/// GET HTTP/1.1 minimal ; rend (statut, corps).
async fn http(addr: SocketAddr, method: &str, path: &str, host: Option<&str>) -> (u16, String) {
    let mut s = TcpStream::connect(addr).await.unwrap();
    let host = host.map(String::from).unwrap_or_else(|| addr.to_string());
    let req = format!("{method} {path} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n");
    s.write_all(req.as_bytes()).await.unwrap();
    let mut out = Vec::new();
    tokio::time::timeout(Duration::from_secs(5), s.read_to_end(&mut out))
        .await
        .unwrap()
        .unwrap();
    let text = String::from_utf8_lossy(&out).to_string();
    let status = text
        .split(' ')
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(0);
    let body = text
        .split_once("\r\n\r\n")
        .map(|x| x.1)
        .unwrap_or("")
        .to_string();
    (status, body)
}

async fn json(addr: SocketAddr, path: &str) -> (u16, Value) {
    let (st, body) = http(addr, "GET", path, None).await;
    (st, serde_json::from_str(&body).unwrap_or(Value::Null))
}

/// Attend qu'une condition soit vraie (au plus `secs` secondes).
async fn until<F: FnMut() -> bool>(secs: u64, what: &str, mut f: F) {
    let deadline = tokio::time::Instant::now() + Duration::from_secs(secs);
    while !f() {
        assert!(
            tokio::time::Instant::now() < deadline,
            "délai dépassé : {what}"
        );
        tokio::time::sleep(Duration::from_millis(20)).await;
    }
}

fn frames() -> Vec<Vec<u8>> {
    // Base fictive à 10 km au nord du point du rover.
    let e = llh_to_ecef(Llh {
        lat: 48.835_8 + 10.0 / 111.2,
        lon: 2.336_4,
        h: 113.0,
    });
    let p1005 = encode_1005(&StationPosition {
        msg_type: 1005,
        station_id: 42,
        itrf_year: 0,
        gps: true,
        glonass: true,
        galileo: true,
        x: e.x,
        y: e.y,
        z: e.z,
        antenna_height: None,
        ..Default::default()
    });
    vec![
        gnss_codec::encode_frame(&p1005),
        gnss_codec::encode_frame(&[0x43, 0x50, 0x01, 0x02, 0x03, 0x04]), // 1077
        gnss_codec::encode_frame(&[0x44, 0x70, 0x0A, 0x0B]),             // 1095
        gnss_codec::encode_frame(&[0x4C, 0xE0, 0x00]),                   // 1230
        gnss_codec::encode_frame(&[0x43, 0x50, 0x05, 0x06, 0x07, 0x08]), // 1077
    ]
}

#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
async fn recepteur_caster_nmea_et_api() {
    let (rx_addr, rx_rec) = fake_receiver().await;
    let frames = frames();
    // Du bruit entre les trames : il ne doit jamais atteindre le récepteur.
    let mut stream = Vec::new();
    for (i, f) in frames.iter().enumerate() {
        let mut c = f.clone();
        if i == 2 {
            c.extend_from_slice(b"bruit hors trame\xD3\x00\x05abc");
        }
        stream.push(c);
    }
    let (caster_port, caster_rec) =
        fake_caster(b"ICY 200 OK\r\n\r\n", stream, Duration::from_millis(350)).await;
    let udp = UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let dir = tempfile::tempdir().unwrap();
    let pw = dir.path().join("ntrip");
    std::fs::write(&pw, format!("{PASSWORD}\n")).unwrap();
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&pw, std::fs::Permissions::from_mode(0o600)).unwrap();
    }
    let cfg = Config::parse(&format!(
        r#"
[receiver]
kind = "tcp"
address = "{rx_addr}"

[ntrip]
host = "127.0.0.1"
port = {caster_port}
mountpoint = "ESSAI"
version = 1
user = "rover"
password_file = "ntrip"
gga_interval_s = 1
wait_position_s = 5

[[nmea]]
kind = "tcp_server"
listen = "127.0.0.1:0"

[[nmea]]
kind = "udp"
target = "{}"

[api]
listen = "127.0.0.1:0"
"#,
        udp.local_addr().unwrap()
    ))
    .unwrap();
    let h = rover_core::start(cfg, dir.path()).await.unwrap();
    let api = h.api_addr.unwrap();

    // Le NMEA est redistribué tel quel en TCP…
    let nmea = TcpStream::connect(h.nmea_tcp_addrs[0]).await.unwrap();
    let mut nmea = BufReader::new(nmea);
    let mut line = String::new();
    let mut seen_gga = None;
    for _ in 0..50 {
        line.clear();
        tokio::time::timeout(Duration::from_secs(3), nmea.read_line(&mut line))
            .await
            .expect("NMEA TCP muet")
            .unwrap();
        assert!(line.ends_with("\r\n"));
        assert!(
            parse_sentence(&line).is_ok(),
            "phrase invalide redistribuée : {line:?}"
        );
        if line.starts_with("$GNGGA,") {
            seen_gga = Some(line.clone());
            break;
        }
    }
    let gga = seen_gga.expect("pas de GGA sur le serveur NMEA");
    let original = String::from_utf8_lossy(&epoch(0)).to_string()
        + &String::from_utf8_lossy(&epoch(1))
        + &String::from_utf8_lossy(&epoch(2));
    assert!(original.contains(&gga), "phrase modifiée : {gga:?}");
    // … et en UDP.
    let mut dgram = [0u8; 512];
    let n = tokio::time::timeout(Duration::from_secs(3), udp.recv(&mut dgram))
        .await
        .expect("NMEA UDP muet")
        .unwrap();
    assert!(parse_sentence(std::str::from_utf8(&dgram[..n]).unwrap()).is_ok());

    // Les trames RTCM valides, et elles seules, arrivent au récepteur, dans l'ordre.
    let want: Vec<u8> = frames.concat();
    until(6, "trames RTCM au récepteur", || {
        rx_rec.lock().unwrap().len() >= want.len()
    })
    .await;
    assert_eq!(*rx_rec.lock().unwrap(), want);

    // Le caster a reçu l'agent du rover, l'authentification et la GGA, puis une GGA périodique.
    let sent = String::from_utf8_lossy(&caster_rec.lock().unwrap()).to_string();
    assert!(sent.starts_with("GET /ESSAI HTTP/1.1\r\n"), "{sent}");
    assert!(sent.contains("User-Agent: NTRIP RtkcRover/"), "{sent}");
    assert!(sent.contains("Authorization: Basic "), "{sent}");
    assert!(!sent.contains(PASSWORD));
    let ggas: Vec<&str> = sent.lines().filter(|l| l.starts_with("$GPGGA,")).collect();
    assert!(
        ggas.len() >= 2,
        "GGA attendues : initiale et périodique\n{sent}"
    );
    for g in &ggas {
        assert!(parse_sentence(g).is_ok(), "{g}");
        assert!(g.contains(",4850.1480000,N,00220.1840000,E,4,"), "{g}");
    }

    // API : position.
    let (st, p) = json(api, "/api/v1/position").await;
    assert_eq!(st, 200, "{p}");
    assert_eq!(p["fix"]["quality"], "fixed");
    assert_eq!(p["fix"]["valid"], true);
    assert!((p["fix"]["lat"].as_f64().unwrap() - 48.835_8).abs() < 1e-6);
    assert!((p["fix"]["height_ellipsoidal_m"].as_f64().unwrap() - 113.135).abs() < 1e-6);
    assert_eq!(p["fix"]["sigma_lat_m"], 0.010);
    assert_eq!(p["fix"]["reference_station_id"], 42);
    // Coordonnées françaises (valeurs de PROJ 9.8.1 : EPSG:2154 et grille RAF20).
    assert_eq!(p["fr"]["repere"], "RGF93 v2b");
    assert_eq!(p["fr"]["lambert93"]["e"], 651290.321);
    assert_eq!(p["fr"]["lambert93"]["n"], 6859732.133);
    assert_eq!(p["fr"]["cc"]["zone"], "CC49");
    assert_eq!(p["fr"]["altitude"]["grille"], "RAF20");
    assert_eq!(p["fr"]["altitude"]["h"], 69.329);
    assert_eq!(p["stale_after_s"], 3);
    assert_eq!(p["stale"], false);
    assert_eq!(p["corrections"]["state"], "connected");
    assert_eq!(p["corrections"]["base_station_id"], 42);
    let d = p["corrections"]["base_distance_km"].as_f64().unwrap();
    assert!((d - 10.0).abs() < 0.2, "distance à la base : {d}");

    // API : état, sans secret.
    let (st, s) = json(api, "/api/v1/status").await;
    assert_eq!(st, 200);
    let text = s.to_string();
    assert!(
        !text.contains(PASSWORD) && !text.contains("\"rover\""),
        "{text}"
    );
    assert_eq!(s["receiver"]["state"], "connected");
    assert!(s["receiver"]["demux"]["bad_checksums"].as_u64().unwrap() >= 1);
    assert!(s["receiver"]["demux"]["ubx_frames"].as_u64().unwrap() >= 1);
    assert_eq!(s["receiver"]["rtcm_frames_written"], 5);
    let c = &s["corrections"];
    assert_eq!(
        (c["frames_in"].as_u64(), c["frames_forwarded"].as_u64()),
        (Some(5), Some(5))
    );
    assert!(c["discarded_bytes"].as_u64().unwrap() > 0);
    assert_eq!(c["types"]["1077"], 2);
    assert!(c["gga_sent"].as_u64().unwrap() >= 2);
    assert_eq!(s["nmea_outputs"][0]["clients"], 1);
    assert!(s["nmea_outputs"][1]["sentences_sent"].as_u64().unwrap() > 0);

    // Flux WebSocket.
    let (mut ws, _) = tokio_tungstenite::connect_async(format!("ws://{api}/api/v1/stream"))
        .await
        .unwrap();
    use tokio_tungstenite::tungstenite::Message;
    let msg = tokio::time::timeout(Duration::from_secs(3), async {
        use futures_util::StreamExt;
        ws.next().await
    })
    .await
    .unwrap()
    .unwrap()
    .unwrap();
    let Message::Text(t) = msg else {
        panic!("message inattendu {msg:?}")
    };
    let v: Value = serde_json::from_str(&t).unwrap();
    assert_eq!(v["fix"]["quality"], "fixed");

    // Erreurs au format du hub.
    let (st, e) = json(api, "/api/v1/inconnu").await;
    assert_eq!(st, 404);
    assert_eq!(e["code"], "not_found");
    assert_eq!(e["retryable"], false);
    assert_eq!(e["request_id"].as_str().unwrap().len(), 26);
    let (st, body) = http(api, "POST", "/api/v1/position", None).await;
    assert_eq!(st, 405, "{body}");
    let (st, body) = http(api, "GET", "/api/v1/position", Some("rebond.example:8090")).await;
    assert_eq!(st, 403);
    assert!(body.contains("forbidden_host"));
}

#[tokio::test]
async fn mot_de_passe_refuse_et_pas_encore_de_position() {
    let (caster_port, caster_rec) = fake_caster(
        b"HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n",
        vec![],
        Duration::ZERO,
    )
    .await;
    // Récepteur absent : port fermé.
    let closed = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let closed_addr = closed.local_addr().unwrap();
    drop(closed);
    let var = "ROVER_CORE_ESSAI_MOT_DE_PASSE";
    std::env::set_var(var, PASSWORD);
    let cfg = Config::parse(&format!(
        r#"
nmea = []
[receiver]
kind = "tcp"
address = "{closed_addr}"
[ntrip]
host = "127.0.0.1"
port = {caster_port}
mountpoint = "ESSAI"
user = "rover"
password_env = "{var}"
wait_position_s = 0
[api]
listen = "127.0.0.1:0"
"#
    ))
    .unwrap();
    let h = rover_core::start(cfg, std::path::Path::new("."))
        .await
        .unwrap();
    until(5, "état auth_refused", || {
        h.shared.corrections.lock().unwrap().state == "auth_refused"
    })
    .await;
    let c = h.shared.corrections.lock().unwrap().clone();
    let wait_ms = c.next_retry_ms.unwrap() - rover_core::state::now_ms();
    assert!(wait_ms > 590_000, "nouvel essai dans {wait_ms} ms");
    // Sans position, le client s'est connecté sans GGA.
    let sent = String::from_utf8_lossy(&caster_rec.lock().unwrap()).to_string();
    assert!(sent.contains("Ntrip-Version: Ntrip/2.0"), "{sent}");
    assert!(!sent.contains("GGA"), "{sent}");
    let api = h.api_addr.unwrap();
    let (st, e) = json(api, "/api/v1/position").await;
    assert_eq!(st, 503);
    assert_eq!(e["code"], "no_position");
    assert_eq!(
        (e["retryable"].as_bool(), e["retry_after_s"].as_u64()),
        (Some(true), Some(1))
    );
    let (_, s) = json(api, "/api/v1/status").await;
    assert_eq!(s["corrections"]["state"], "auth_refused");
    assert_eq!(s["receiver"]["state"], "error");
    assert!(!s.to_string().contains(PASSWORD));
}

#[tokio::test]
async fn liaison_fournie_par_la_plateforme() {
    let (conn, offer) = rover_core::transport::OfferedLinks::new("bluetooth essai");
    let cfg = Config::parse(
        "nmea = []\n[receiver]\nkind = \"tcp\"\naddress = \"ignore:1\"\n[api]\nenabled = false\n",
    )
    .unwrap();
    let h = rover_core::start_with_connector(cfg, std::path::Path::new("."), conn)
        .await
        .unwrap();
    let mut epochs = h.subscribe_epochs();
    let (core_end, mut platform_end) = tokio::io::duplex(4096);
    offer.offer(Box::new(core_end)).await.unwrap();
    platform_end.write_all(&epoch(3)).await.unwrap();
    tokio::time::timeout(Duration::from_secs(3), epochs.changed())
        .await
        .unwrap()
        .unwrap();
    let p = h.position();
    assert_eq!(p["fix"]["quality"], "fixed");
    assert_eq!(p["fix"]["utc_time"], "12:35:03.00");
    assert_eq!(h.status()["receiver"]["label"], "bluetooth essai");
}

/// Sortie « serveur NTRIP » : le récepteur sert de base. Son flux (NMEA, UBX et RTCM mêlés) arrive
/// au caster réduit aux seules trames RTCM 3 valides, sous le point de montage demandé (NTRIP 1).
#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
async fn serveur_ntrip_pousse_les_trames_du_recepteur() {
    // Faux récepteur : NMEA, UBX et deux trames RTCM (1005 puis 1077) toutes les 200 ms.
    let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let rx_addr = l.local_addr().unwrap();
    let frames = frames();
    let (f1005, f1077) = (frames[0].clone(), frames[2].clone());
    let (a, b) = (f1005.clone(), f1077.clone());
    tokio::spawn(async move {
        let (s, _) = l.accept().await.unwrap();
        let (_rd, mut wr) = s.into_split();
        for i in 0.. {
            let mut chunk = epoch(i);
            chunk.extend_from_slice(&a);
            chunk.extend_from_slice(b"$GNGSA,parasite\r\n");
            chunk.extend_from_slice(&b);
            if wr.write_all(&chunk).await.is_err() {
                return;
            }
            tokio::time::sleep(Duration::from_millis(200)).await;
        }
    });
    let (caster_port, caster_rec) =
        fake_caster(b"ICY 200 OK\r\n\r\n", vec![], Duration::from_millis(10)).await;
    let dir = tempfile::tempdir().unwrap();
    std::fs::write(dir.path().join("source"), "mot-de-passe-de-la-source\n").unwrap();
    // `nmea = []` en tête : une clé placée après une table appartiendrait à cette table.
    let cfg = Config::parse(&format!(
        r#"
nmea = []

[receiver]
kind = "tcp"
address = "{rx_addr}"

[ntrip_server]
host = "127.0.0.1"
port = {caster_port}
mountpoint = "BASE01"
version = 1
password_file = "source"
"#
    ))
    .unwrap();
    let h = rover_core::start(cfg, dir.path()).await.unwrap();
    let mut got = Vec::new();
    for _ in 0..300 {
        got = caster_rec.lock().unwrap().clone();
        let body = got.windows(4).position(|w| w == b"\r\n\r\n").map(|i| i + 4);
        if body.is_some_and(|i| got.len() - i >= 3 * (f1005.len() + f1077.len())) {
            break;
        }
        tokio::time::sleep(Duration::from_millis(20)).await;
    }
    let head_end = got
        .windows(4)
        .position(|w| w == b"\r\n\r\n")
        .expect("en-têtes de la source")
        + 4;
    let head = String::from_utf8_lossy(&got[..head_end]).to_string();
    assert!(
        head.starts_with("SOURCE mot-de-passe-de-la-source /BASE01\r\n"),
        "{head}"
    );
    assert!(
        head.contains("Source-Agent: NTRIP RtkcRover/"),
        "{head}"
    );
    let body = &got[head_end..];
    // Rien que des trames RTCM entières, dans l'ordre : 1005, 1077, 1005, 1077…
    let mut pos = 0;
    let mut n = 0;
    while pos < body.len() {
        let want = if n % 2 == 0 { &f1005 } else { &f1077 };
        if body.len() - pos < want.len() {
            break; // dernière trame en cours d'envoi
        }
        assert_eq!(
            &body[pos..pos + want.len()],
            &want[..],
            "trame {n} à l'octet {pos}"
        );
        pos += want.len();
        n += 1;
    }
    assert!(n >= 6, "{n} trames poussées");
    let st: Value = h.status();
    assert_eq!(st["ntrip_server"]["state"], "connected");
    assert_eq!(st["ntrip_server"]["mountpoint"], "BASE01");
    assert!(!st.to_string().contains("mot-de-passe-de-la-source"));
}
