//! Serveur au protocole de **gpsd** (port 2947), pour QGIS de bureau et tout client gpsd : le
//! logiciel SIG se branche sur « gpsd » sans conflit sur le port du récepteur.
//!
//! Sous-ensemble du protocole JSON de gpsd (3.x) :
//! - à la connexion, un objet `VERSION` ;
//! - `?WATCH={…};` : `enable`, `json` (objets `TPV` à chaque époque et `SKY` au plus une fois par
//!   seconde), `nmea` ou `raw` (phrases NMEA du récepteur telles quelles, ce que demande QGIS) ;
//!   réponse `DEVICES` puis `WATCH` ;
//! - `?POLL;` (dernier `TPV` et `SKY`), `?VERSION;`, `?DEVICES;`.
//!
//! Comme pour le serveur NMEA, un client lent (canal débordé ou écriture de plus de 2 s) est coupé
//! sans retenir les autres. Les commandes inconnues reçoivent un objet `ERROR`.

use std::sync::Arc;
use std::time::Duration;

use bytes::Bytes;
use serde_json::{json, Map, Value};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream};
use tokio::sync::broadcast;
use tokio::sync::broadcast::error::RecvError;

use crate::fix::{Fix, Quality};
use crate::nmea::Constellation;
use crate::state::{now_ms, Shared};

const WRITE_TIMEOUT: Duration = Duration::from_secs(2);
/// Nom du « périphérique » annoncé aux clients.
pub const DEVICE: &str = "rtkc-rover";
/// Au plus un objet SKY par seconde (les séries GSV sont lentes).
const SKY_EVERY_MS: i64 = 1000;
/// Une commande plus longue est refusée (protection contre un client qui n'envoie jamais `;`).
const MAX_COMMAND: usize = 4096;

fn with<F: FnOnce(&mut crate::state::OutputStatus)>(shared: &Shared, idx: usize, f: F) {
    if let Some(o) = shared.outputs.lock().unwrap().get_mut(idx) {
        f(o);
    }
}

/// Objet `VERSION`.
pub fn version() -> Value {
    json!({
        "class": "VERSION",
        "release": format!("3.25 (Rover de RTK Community {})", env!("CARGO_PKG_VERSION")),
        "rev": env!("CARGO_PKG_VERSION"),
        "proto_major": 3,
        "proto_minor": 15,
    })
}

/// Objet `DEVICES` (un seul périphérique : le récepteur du rover).
pub fn devices(driver_active: bool) -> Value {
    let mut d = Map::new();
    d.insert("class".into(), "DEVICE".into());
    d.insert("path".into(), DEVICE.into());
    d.insert("driver".into(), "NMEA0183".into());
    if driver_active {
        d.insert("activated".into(), iso_from_ms(now_ms()).into());
    }
    json!({ "class": "DEVICES", "devices": [Value::Object(d)] })
}

/// Date ISO 8601 (UTC, millisecondes) d'une heure Unix en ms.
pub fn iso_from_ms(ms: i64) -> String {
    let days = ms.div_euclid(86_400_000);
    let rem = ms.rem_euclid(86_400_000);
    let (y, m, d) = civil_from_days(days);
    format!(
        "{y:04}-{m:02}-{d:02}T{:02}:{:02}:{:02}.{:03}Z",
        rem / 3_600_000,
        rem / 60_000 % 60,
        rem / 1000 % 60,
        rem % 1000
    )
}

/// Jours depuis le 1970-01-01 → (année, mois, jour), calendrier grégorien.
fn civil_from_days(z: i64) -> (i64, u32, u32) {
    let z = z + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    let y = yoe + era * 400 + i64::from(m <= 2);
    (y, m, d)
}

/// Heure de la solution : date (RMC) et heure (GGA) du récepteur, sinon l'horloge de l'appareil.
fn fix_time(f: &Fix) -> Option<String> {
    match (&f.utc_date, &f.utc_time) {
        (Some(d), Some(t)) => {
            // `hh:mm:ss.ss` → millisecondes sur trois chiffres.
            let (hms, frac) = t.split_once('.').unwrap_or((t.as_str(), ""));
            let ms: String = frac.chars().chain("000".chars()).take(3).collect();
            Some(format!("{d}T{hms}.{ms}Z"))
        }
        _ => f.updated_ms.map(iso_from_ms),
    }
}

/// Mode gpsd : 1 sans position, 2 position sans hauteur, 3 position et hauteur.
fn mode(f: &Fix) -> u8 {
    if !f.valid || f.lat.is_none() || f.lon.is_none() {
        1
    } else if f.height_ellipsoidal_m.is_some() || f.height_msl_m.is_some() {
        3
    } else {
        2
    }
}

/// Champ `status` de gpsd 3.2x : 1 GPS, 2 DGPS, 3 RTK fixe, 4 RTK flottant, 5 estime,
/// 8 simulation ; absent sans solution.
fn status(q: Quality) -> Option<u8> {
    Some(match q {
        Quality::Autonomous | Quality::Pps => 1,
        Quality::Dgnss => 2,
        Quality::Fixed => 3,
        Quality::Float => 4,
        Quality::DeadReckoning => 5,
        Quality::Simulation => 8,
        Quality::None | Quality::Manual | Quality::Unknown => return None,
    })
}

fn put(m: &mut Map<String, Value>, k: &str, v: Option<f64>) {
    if let Some(v) = v.filter(|v| v.is_finite()) {
        m.insert(k.into(), json!(v));
    }
}

fn actualiser_validite(f: &mut Fix, now: i64) {
    f.valid &= f.updated_ms.is_some_and(|t| {
        t <= now && now.saturating_sub(t) <= (crate::state::POSITION_STALE_AFTER_S * 1000) as i64
    });
}

/// Objet `TPV` d'une solution. Les estimations d'erreur `epx`, `epy`, `epv` sont prises à
/// 2 σ (≈ 95 %) des écarts-types de la GST, comme le fait gpsd.
pub fn tpv(f: &Fix) -> Value {
    let mut m = Map::new();
    m.insert("class".into(), "TPV".into());
    m.insert("device".into(), DEVICE.into());
    m.insert("mode".into(), mode(f).into());
    if let Some(s) = status(f.quality).filter(|_| f.valid) {
        m.insert("status".into(), s.into());
    }
    if let Some(t) = fix_time(f) {
        m.insert("time".into(), t.into());
    }
    if f.valid {
        put(&mut m, "lat", f.lat);
        put(&mut m, "lon", f.lon);
        put(&mut m, "altHAE", f.height_ellipsoidal_m);
        put(&mut m, "altMSL", f.height_msl_m);
        // `alt` (ancien nom) : la hauteur au-dessus du niveau moyen des mers.
        put(&mut m, "alt", f.height_msl_m.or(f.height_ellipsoidal_m));
        put(&mut m, "geoidSep", f.geoid_separation_m);
        put(&mut m, "epy", f.sigma_lat_m.map(|s| 2.0 * s));
        put(&mut m, "epx", f.sigma_lon_m.map(|s| 2.0 * s));
        put(&mut m, "epv", f.sigma_height_m.map(|s| 2.0 * s));
        if let (Some(a), Some(b)) = (f.sigma_lat_m, f.sigma_lon_m) {
            put(&mut m, "eph", Some(2.0 * (a * a + b * b).sqrt()));
        }
        put(&mut m, "speed", f.speed_mps);
        put(&mut m, "track", f.course_deg);
        put(&mut m, "dgpsAge", f.correction_age_s);
        if let Some(id) = f.reference_station_id {
            m.insert("dgpsSta".into(), id.into());
        }
    }
    Value::Object(m)
}

/// Identifiant de constellation de gpsd (`gnssid`, numérotation u-blox).
fn gnssid(c: Constellation) -> Option<u8> {
    Some(match c {
        Constellation::Gps => 0,
        Constellation::Sbas => 1,
        Constellation::Galileo => 2,
        Constellation::Beidou => 3,
        Constellation::Qzss => 5,
        Constellation::Glonass => 6,
        Constellation::Navic => 7,
        Constellation::Unknown => return None,
    })
}

/// Objet `SKY` (satellites en vue, DOP), ou `None` sans aucune donnée de ciel.
pub fn sky(f: &Fix) -> Option<Value> {
    if f.satellites.is_empty() && f.hdop.is_none() && f.pdop.is_none() {
        return None;
    }
    let mut m = Map::new();
    m.insert("class".into(), "SKY".into());
    m.insert("device".into(), DEVICE.into());
    if let Some(t) = fix_time(f) {
        m.insert("time".into(), t.into());
    }
    put(&mut m, "hdop", f.hdop);
    put(&mut m, "pdop", f.pdop);
    put(&mut m, "vdop", f.vdop);
    let sats: Vec<Value> = f
        .satellites
        .iter()
        .map(|s| {
            let mut o = Map::new();
            o.insert("PRN".into(), s.prn.into());
            if let Some(g) = gnssid(s.constellation) {
                o.insert("gnssid".into(), g.into());
            }
            o.insert("svid".into(), s.prn.into());
            if let Some(e) = s.elevation_deg {
                o.insert("el".into(), e.into());
            }
            if let Some(a) = s.azimuth_deg {
                o.insert("az".into(), a.into());
            }
            if let Some(ss) = s.snr_dbhz {
                o.insert("ss".into(), ss.into());
            }
            o.insert("used".into(), s.used.into());
            Value::Object(o)
        })
        .collect();
    let used = f.satellites.iter().filter(|s| s.used).count();
    m.insert("nSat".into(), sats.len().into());
    m.insert(
        "uSat".into(),
        f.satellites_used.map(|u| u as usize).unwrap_or(used).into(),
    );
    m.insert("satellites".into(), Value::Array(sats));
    Some(Value::Object(m))
}

/// Ce que le client a demandé par `?WATCH`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Watch {
    pub enable: bool,
    pub json: bool,
    pub nmea: bool,
}

impl Watch {
    /// Applique les champs d'un `?WATCH={…}` (les champs absents gardent leur valeur ; `enable`
    /// vaut vrai par défaut, comme dans gpsd ; `raw` ≥ 1 vaut `nmea`).
    pub fn apply(&mut self, args: &Value) {
        let b = |k: &str| args.get(k).and_then(|v| v.as_bool());
        self.enable = b("enable").unwrap_or(true);
        if let Some(j) = b("json") {
            self.json = j;
        }
        if let Some(n) = b("nmea") {
            self.nmea = n;
        }
        if let Some(r) = args.get("raw") {
            if r.as_u64().is_some_and(|r| r >= 1) || r.as_bool() == Some(true) {
                self.nmea = true;
            }
        }
        // `?WATCH={"enable":true}` seul : gpsd envoie le JSON.
        if self.enable && !self.json && !self.nmea && args.get("json").is_none() {
            self.json = true;
        }
    }

    fn to_json(self) -> Value {
        json!({
            "class": "WATCH", "enable": self.enable, "json": self.json, "nmea": self.nmea,
            "raw": 0, "scaled": false, "timing": false, "split24": false, "pps": false,
        })
    }
}

/// Une commande du client, déjà découpée (`?WATCH={…}` sans le `;`).
#[derive(Debug, PartialEq)]
pub enum Command {
    Watch(Value),
    Poll,
    Version,
    Devices,
    Unknown(String),
}

/// Découpe ce que le client a envoyé en commandes (séparées par `;` ou fin de ligne) ; garde le
/// reste incomplet dans `buf`.
pub fn take_commands(buf: &mut String) -> Vec<Command> {
    let mut out = Vec::new();
    while let Some(i) = buf.find([';', '\n']) {
        let raw: String = buf.drain(..=i).collect();
        let c = raw.trim_end_matches([';', '\n', '\r']).trim();
        if c.is_empty() {
            continue;
        }
        out.push(parse_command(c));
    }
    out
}

fn parse_command(c: &str) -> Command {
    let (name, args) = match c.split_once('=') {
        Some((n, a)) => (n.trim(), Some(a.trim())),
        None => (c, None),
    };
    match name {
        "?WATCH" => Command::Watch(
            args.and_then(|a| serde_json::from_str(a).ok())
                .unwrap_or_else(|| json!({})),
        ),
        "?POLL" => Command::Poll,
        "?VERSION" => Command::Version,
        "?DEVICES" => Command::Devices,
        other => Command::Unknown(other.chars().take(32).collect()),
    }
}

fn line(v: &Value) -> Vec<u8> {
    let mut s = v.to_string().into_bytes();
    s.extend_from_slice(b"\r\n");
    s
}

/// Serveur gpsd sur un écouteur déjà lié.
pub async fn server(
    idx: usize,
    listener: TcpListener,
    max_clients: usize,
    tx: broadcast::Sender<Bytes>,
    shared: Arc<Shared>,
) {
    with(&shared, idx, |o| o.state = "listening");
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
        tracing::debug!("gpsd : client {peer}");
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

/// Écrit ; `Err(true)` si le client est trop lent, `Err(false)` s'il est parti.
async fn send(wr: &mut tokio::net::tcp::OwnedWriteHalf, b: &[u8]) -> Result<(), bool> {
    match tokio::time::timeout(WRITE_TIMEOUT, wr.write_all(b)).await {
        Ok(Ok(())) => Ok(()),
        Ok(Err(_)) => Err(false),
        Err(_) => Err(true),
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
    let mut epochs = shared.epoch.subscribe();
    let mut watch = Watch::default();
    let mut pending = String::new();
    let mut buf = [0u8; 1024];
    let mut last_sky_ms: Option<i64> = None;
    if let Err(slow) = send(&mut wr, &line(&version())).await {
        return slow;
    }
    loop {
        tokio::select! {
            r = rd.read(&mut buf) => {
                let n = match r {
                    Ok(0) | Err(_) => return false,
                    Ok(n) => n,
                };
                pending.push_str(&String::from_utf8_lossy(&buf[..n]));
                if pending.len() > MAX_COMMAND {
                    return false;
                }
                for c in take_commands(&mut pending) {
                    let mut out = Vec::new();
                    match c {
                        Command::Watch(args) => {
                            watch.apply(&args);
                            out.extend(line(&devices(shared.has_position())));
                            out.extend(line(&watch.to_json()));
                        }
                        Command::Poll => {
                            let now = now_ms();
                            let mut f = shared.fix.lock().unwrap().snapshot(now);
                            actualiser_validite(&mut f, now);
                            let sky: Vec<Value> = sky(&f).into_iter().collect();
                            out.extend(line(&json!({
                                "class": "POLL", "time": iso_from_ms(now_ms()),
                                "active": u8::from(shared.has_position()),
                                "tpv": [tpv(&f)], "sky": sky,
                            })));
                        }
                        Command::Version => out.extend(line(&version())),
                        Command::Devices => out.extend(line(&devices(shared.has_position()))),
                        Command::Unknown(name) => out.extend(line(&json!({
                            "class": "ERROR", "message": format!("Unrecognized request '{name}'"),
                        }))),
                    }
                    if let Err(slow) = send(&mut wr, &out).await {
                        return slow;
                    }
                }
            }
            m = rx.recv() => match m {
                Ok(b) => {
                    if watch.enable && watch.nmea {
                        if let Err(slow) = send(&mut wr, &b).await {
                            return slow;
                        }
                        with(shared, idx, |o| o.sentences_sent += 1);
                    }
                }
                Err(RecvError::Lagged(_)) => {
                    if watch.enable && watch.nmea {
                        return true;
                    }
                }
                Err(RecvError::Closed) => return false,
            },
            r = epochs.changed() => {
                if r.is_err() {
                    return false;
                }
                if watch.enable && watch.json {
                    let now = now_ms();
                    let mut f = shared.fix.lock().unwrap().snapshot(now);
                    actualiser_validite(&mut f, now);
                    let mut out = line(&tpv(&f));
                    if last_sky_ms.is_none_or(|t| now - t >= SKY_EVERY_MS) {
                        if let Some(s) = sky(&f) {
                            out.extend(line(&s));
                            last_sky_ms = Some(now);
                        }
                    }
                    if let Err(slow) = send(&mut wr, &out).await {
                        return slow;
                    }
                    with(shared, idx, |o| o.sentences_sent += 1);
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fix::FixTracker;
    use crate::nmea::with_checksum;
    use crate::state::{CorrectionStatus, OutputStatus};
    use tokio::io::{AsyncBufReadExt, BufReader};

    fn tracker() -> FixTracker {
        let mut t = FixTracker::new();
        let now = 1_762_153_200_000; // 2025-11-03T07:00:00Z
        for l in [
            "GNRMC,070000.00,A,4546.20000,N,00306.00000,E,0.10,45.0,031125,,,R",
            "GNGST,070000.00,0.010,0.012,0.008,10.0,0.011,0.009,0.020",
            "GPGSV,1,1,02,05,45,120,48,12,30,250,42",
            "GNGSA,A,3,05,12,,,,,,,,,,,1.20,0.70,0.90,1",
            "GNGGA,070000.00,4546.20000,N,00306.00000,E,4,12,0.70,158.5,M,47.4,M,1.2,0042",
        ] {
            t.push_line(&with_checksum(l), now);
        }
        t
    }

    #[test]
    fn limite_de_fraicheur() {
        let t = 1_762_153_200_000;
        for (age, mode) in [(0, 3), (2000, 3), (3000, 3), (3001, 1), (4000, 1), (-1, 1)] {
            let mut f = tracker().snapshot(t);
            f.updated_ms = Some(t);
            actualiser_validite(&mut f, t + age);
            let message = tpv(&f);
            assert_eq!(message["mode"], mode, "âge {age}");
            if mode == 1 {
                assert!(message.get("lat").is_none() && message.get("lon").is_none());
            } else {
                assert!((message["lat"].as_f64().unwrap() - 45.77).abs() < 1e-9);
                assert!((message["lon"].as_f64().unwrap() - 3.1).abs() < 1e-9);
            }
        }
    }

    #[test]
    fn tpv_rtk_fixe() {
        let f = tracker().snapshot(1_762_153_200_000);
        let v = tpv(&f);
        assert_eq!(v["class"], "TPV");
        assert_eq!(v["mode"], 3);
        assert_eq!(v["status"], 3, "RTK fixe : {v}");
        assert!((v["lat"].as_f64().unwrap() - 45.77).abs() < 1e-9, "{v}");
        assert!((v["lon"].as_f64().unwrap() - 3.1).abs() < 1e-9);
        assert_eq!(v["altMSL"], 158.5);
        assert!((v["altHAE"].as_f64().unwrap() - 205.9).abs() < 1e-9, "{v}");
        assert_eq!(v["time"], "2025-11-03T07:00:00.000Z");
        // GST : σ lat 0,011 m, σ lon 0,009 m, σ h 0,020 m → 2 σ.
        assert!((v["epy"].as_f64().unwrap() - 0.022).abs() < 1e-9, "{v}");
        assert!((v["epv"].as_f64().unwrap() - 0.040).abs() < 1e-9);
        assert_eq!(v["dgpsSta"], 42);
    }

    #[test]
    fn sans_solution_mode_1() {
        let f = Fix::default();
        let v = tpv(&f);
        assert_eq!(v["mode"], 1);
        assert!(v.get("lat").is_none() && v.get("status").is_none(), "{v}");
        assert!(sky(&f).is_none());
    }

    #[test]
    fn ciel() {
        let f = tracker().snapshot(1_762_153_200_000);
        let s = sky(&f).unwrap();
        assert_eq!(s["class"], "SKY");
        assert_eq!(s["nSat"], 2);
        let sats = s["satellites"].as_array().unwrap();
        assert!(
            sats.iter().all(|x| x["gnssid"] == 0 && x["used"] == true),
            "{s}"
        );
        assert_eq!(s["hdop"], 0.7);
    }

    #[test]
    fn commandes() {
        let mut b = String::from("?WATCH={\"enable\":true,\"nmea\":true};?POLL;\n?DEV");
        let c = take_commands(&mut b);
        assert_eq!(c.len(), 2);
        assert!(matches!(&c[0], Command::Watch(v) if v["nmea"] == true));
        assert_eq!(c[1], Command::Poll);
        assert_eq!(b, "?DEV");
        b.push_str("ICES;?FOO;");
        assert_eq!(
            take_commands(&mut b),
            vec![Command::Devices, Command::Unknown("?FOO".into())]
        );
        // Ce qu'envoie QGIS : NMEA brut.
        let mut w = Watch::default();
        w.apply(&json!({"enable": true, "nmea": true}));
        assert!(w.enable && w.nmea && !w.json);
        // `{"enable":true}` seul : JSON.
        let mut w = Watch::default();
        w.apply(&json!({"enable": true}));
        assert!(w.json && !w.nmea);
        // `raw: 1` vaut NMEA.
        let mut w = Watch::default();
        w.apply(&json!({"enable": true, "json": false, "raw": 1}));
        assert!(w.nmea && !w.json);
        w.apply(&json!({"enable": false}));
        assert!(!w.enable);
    }

    #[test]
    fn dates() {
        assert_eq!(iso_from_ms(0), "1970-01-01T00:00:00.000Z");
        assert_eq!(iso_from_ms(951_782_400_123), "2000-02-29T00:00:00.123Z");
        assert_eq!(iso_from_ms(1_793_491_199_999), "2026-10-31T23:59:59.999Z");
    }

    #[tokio::test]
    async fn client_json_et_nmea() {
        let sh = Arc::new(Shared::new(
            "essai".into(),
            CorrectionStatus::new(None, None),
            vec![OutputStatus::new("gpsd".into())],
        ));
        let (tx, _) = broadcast::channel::<Bytes>(16);
        let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = l.local_addr().unwrap();
        tokio::spawn(server(0, l, 4, tx.clone(), sh.clone()));

        // Client JSON : VERSION, puis DEVICES et WATCH, puis un TPV à la prochaine époque.
        let mut c = BufReader::new(TcpStream::connect(addr).await.unwrap());
        let mut s = String::new();
        c.read_line(&mut s).await.unwrap();
        assert!(s.contains("\"class\":\"VERSION\""), "{s}");
        c.get_mut()
            .write_all(b"?WATCH={\"enable\":true,\"json\":true};\n")
            .await
            .unwrap();
        for want in ["DEVICES", "WATCH"] {
            s.clear();
            c.read_line(&mut s).await.unwrap();
            assert!(s.contains(&format!("\"class\":\"{want}\"")), "{s}");
        }
        let now = now_ms();
        let gga = "GNGGA,070000.00,4546.20000,N,00306.00000,E,5,12,0.70,158.5,M,47.4,M,1.2,0042";
        sh.fix.lock().unwrap().push_line(&with_checksum(gga), now);
        sh.epoch.send_modify(|e| *e += 1);
        s.clear();
        tokio::time::timeout(Duration::from_secs(2), c.read_line(&mut s))
            .await
            .unwrap()
            .unwrap();
        let v: Value = serde_json::from_str(s.trim()).unwrap();
        assert_eq!(v["class"], "TPV");
        assert_eq!(v["status"], 4, "RTK flottant : {v}");

        // Client NMEA (comme QGIS) : les phrases du récepteur, inchangées.
        let mut q = BufReader::new(TcpStream::connect(addr).await.unwrap());
        s.clear();
        q.read_line(&mut s).await.unwrap();
        q.get_mut()
            .write_all(b"?WATCH={\"enable\":true,\"nmea\":true}\n")
            .await
            .unwrap();
        for _ in 0..2 {
            s.clear();
            q.read_line(&mut s).await.unwrap();
        }
        let gga = with_checksum(
            "GNGGA,070001.00,4546.20000,N,00306.00000,E,4,12,0.70,158.5,M,47.4,M,1.2,0042",
        );
        tx.send(Bytes::from(gga.clone())).unwrap();
        s.clear();
        tokio::time::timeout(Duration::from_secs(2), q.read_line(&mut s))
            .await
            .unwrap()
            .unwrap();
        assert_eq!(s, gga);
        assert_eq!(sh.outputs.lock().unwrap()[0].clients, 2);
    }
}
