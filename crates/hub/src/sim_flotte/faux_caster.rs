//! Faux caster NTRIP, en mémoire, pour essayer la flotte sans toucher à un vrai caster.
//!
//! Il connaît quelques bases fixes (point de montage, identifiant de station, position), et
//! deux montages qui suivent la GGA du rover : `NEAR` (base la plus proche) et `VBS` (base
//! virtuelle par tuile de 0,05°, identifiant tiré de la tuile). Chaque seconde, il envoie une
//! 1005 et une MSM4 GPS datée de l'instant (pour l'âge de correction). Ce n'est pas le caster
//! RTK Community : c'est un banc pour le simulateur.

use base64::Engine;
use gnss_codec::bits::BitWriter;
use gnss_codec::encode_frame;
use gnss_codec::geo::{haversine_km, llh_to_ecef, Llh};
use gnss_codec::nmea::parse_gga;
use gnss_codec::station::{encode_1005, StationPosition};
use gnss_codec::time::{gps_tow_ms, now_unix_ms};
use std::net::SocketAddr;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream};

/// Base connue du faux caster.
#[derive(Clone, Debug)]
pub struct Base {
    pub montage: String,
    pub station: u16,
    pub lat: f64,
    pub lon: f64,
}

#[derive(Clone, Debug)]
pub struct ReglagesFauxCaster {
    pub utilisateur: String,
    pub mot_de_passe: String,
    pub bases: Vec<Base>,
    /// Intervalle entre deux envois (ms).
    pub periode_ms: u64,
}

impl Default for ReglagesFauxCaster {
    fn default() -> Self {
        ReglagesFauxCaster {
            utilisateur: "centipede".into(),
            mot_de_passe: "centipede".into(),
            bases: bases_demo(),
            periode_ms: 1000,
        }
    }
}

/// Neuf bases sur une grille de 0,25° autour d'Avignon (zone de la démo).
pub fn bases_demo() -> Vec<Base> {
    let mut v = Vec::new();
    for (i, lat) in [43.70, 43.95, 44.20].into_iter().enumerate() {
        for (j, lon) in [4.45, 4.80, 5.15].into_iter().enumerate() {
            v.push(Base {
                montage: format!("BASE{}{}", i + 1, j + 1),
                station: (100 + 10 * (i + 1) + j + 1) as u16,
                lat,
                lon,
            });
        }
    }
    v
}

/// Compteurs du faux caster.
#[derive(Debug, Default)]
pub struct StatsCaster {
    pub connexions: AtomicU64,
    pub refus: AtomicU64,
    pub actives: AtomicU64,
    pub gga: AtomicU64,
    pub octets: AtomicU64,
}

pub struct FauxCaster {
    pub adresse: SocketAddr,
    pub stats: Arc<StatsCaster>,
    tache: tokio::task::JoinHandle<()>,
}

impl Drop for FauxCaster {
    fn drop(&mut self) {
        self.tache.abort();
    }
}

impl FauxCaster {
    /// Démarre sur `adresse` (port 0 : port libre).
    pub async fn demarrer(adresse: &str, r: ReglagesFauxCaster) -> std::io::Result<FauxCaster> {
        let l = TcpListener::bind(adresse).await?;
        let adresse = l.local_addr()?;
        let stats = Arc::new(StatsCaster::default());
        let st = stats.clone();
        let r = Arc::new(r);
        let tache = tokio::spawn(async move {
            loop {
                let Ok((sock, _)) = l.accept().await else {
                    tokio::time::sleep(Duration::from_millis(50)).await;
                    continue;
                };
                let (r, st) = (r.clone(), st.clone());
                tokio::spawn(async move {
                    st.connexions.fetch_add(1, Ordering::Relaxed);
                    let _ = servir(sock, &r, &st).await;
                });
            }
        });
        Ok(FauxCaster {
            adresse,
            stats,
            tache,
        })
    }
}

enum Choix {
    Fixe(usize),
    Near,
    Vbs,
}

struct Actif<'a>(&'a AtomicU64);
impl Drop for Actif<'_> {
    fn drop(&mut self) {
        self.0.fetch_sub(1, Ordering::Relaxed);
    }
}

async fn servir(
    mut sock: TcpStream,
    r: &ReglagesFauxCaster,
    st: &StatsCaster,
) -> std::io::Result<()> {
    let mut acc = Vec::with_capacity(512);
    let mut tmp = [0u8; 512];
    let fin = loop {
        let n = sock.read(&mut tmp).await?;
        if n == 0 {
            return Ok(());
        }
        acc.extend_from_slice(&tmp[..n]);
        if let Some(i) = acc.windows(4).position(|w| w == b"\r\n\r\n") {
            break i;
        }
        if acc.len() > 8192 {
            return Ok(());
        }
    };
    let entete = String::from_utf8_lossy(&acc[..fin]).into_owned();
    let mut reste: Vec<u8> = acc[fin + 4..].to_vec();
    let mut lignes = entete.lines();
    let chemin = lignes
        .next()
        .and_then(|l| l.split_whitespace().nth(1))
        .unwrap_or("/")
        .trim_start_matches('/')
        .to_string();
    let mut v2 = false;
    let mut auth = None;
    let mut pos: Option<(f64, f64)> = None;
    for l in lignes {
        if let Some((k, v)) = l.split_once(':') {
            match k.trim().to_ascii_lowercase().as_str() {
                "ntrip-version" => v2 = true,
                "authorization" => auth = Some(v.trim().to_string()),
                "ntrip-gga" => pos = parse_gga(v.trim()).map(|g| (g.lat, g.lon)),
                _ => {}
            }
        }
    }
    if chemin.is_empty() {
        let mut t = String::from("SOURCETABLE 200 OK\r\n\r\n");
        for b in &r.bases {
            t.push_str(&format!(
                "STR;{};{};RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;{:.2};{:.2};0;0;faux;none;B;N;500;\r\n",
                b.montage, b.montage, b.lat, b.lon
            ));
        }
        t.push_str("ENDSOURCETABLE\r\n");
        sock.write_all(t.as_bytes()).await?;
        return Ok(());
    }
    let attendu = format!(
        "Basic {}",
        base64::engine::general_purpose::STANDARD
            .encode(format!("{}:{}", r.utilisateur, r.mot_de_passe))
    );
    if auth.as_deref() != Some(attendu.as_str()) {
        st.refus.fetch_add(1, Ordering::Relaxed);
        sock.write_all(b"HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n")
            .await?;
        return Ok(());
    }
    let choix = match chemin.as_str() {
        "NEAR" => Choix::Near,
        "VBS" => Choix::Vbs,
        m => match r.bases.iter().position(|b| b.montage == m) {
            Some(i) => Choix::Fixe(i),
            None => {
                st.refus.fetch_add(1, Ordering::Relaxed);
                sock.write_all(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n")
                    .await?;
                return Ok(());
            }
        },
    };
    if v2 {
        sock.write_all(b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\nTransfer-Encoding: chunked\r\n\r\n").await?;
    } else {
        sock.write_all(b"ICY 200 OK\r\n\r\n").await?;
    }
    st.actives.fetch_add(1, Ordering::Relaxed);
    let _actif = Actif(&st.actives);
    let (mut rd, mut wr) = sock.into_split();
    let mut tick = tokio::time::interval(Duration::from_millis(r.periode_ms.max(10)));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);
    loop {
        // Lignes GGA reçues (on garde la dernière position lisible).
        while let Some(i) = reste.iter().position(|&b| b == b'\n') {
            let ligne = String::from_utf8_lossy(&reste[..i]).into_owned();
            reste.drain(..=i);
            if let Some(g) = parse_gga(ligne.trim()) {
                st.gga.fetch_add(1, Ordering::Relaxed);
                pos = Some((g.lat, g.lon));
            }
        }
        if reste.len() > 1024 {
            reste.clear();
        }
        tokio::select! {
            n = rd.read(&mut tmp) => {
                let n = n?;
                if n == 0 {
                    return Ok(());
                }
                reste.extend_from_slice(&tmp[..n]);
            }
            _ = tick.tick() => {
                let Some((station, lat, lon)) = base_servie(r, &choix, pos) else {
                    continue;
                };
                let corps = trames(station, lat, lon);
                st.octets.fetch_add(corps.len() as u64, Ordering::Relaxed);
                if v2 {
                    let mut c = format!("{:X}\r\n", corps.len()).into_bytes();
                    c.extend_from_slice(&corps);
                    c.extend_from_slice(b"\r\n");
                    wr.write_all(&c).await?;
                } else {
                    wr.write_all(&corps).await?;
                }
            }
        }
    }
}

/// Station servie : (identifiant, lat, lon). NEAR et VBS attendent une GGA.
fn base_servie(
    r: &ReglagesFauxCaster,
    c: &Choix,
    pos: Option<(f64, f64)>,
) -> Option<(u16, f64, f64)> {
    match c {
        Choix::Fixe(i) => r.bases.get(*i).map(|b| (b.station, b.lat, b.lon)),
        Choix::Near => {
            let (lat, lon) = pos?;
            r.bases
                .iter()
                .min_by(|a, b| {
                    haversine_km(lat, lon, a.lat, a.lon)
                        .total_cmp(&haversine_km(lat, lon, b.lat, b.lon))
                })
                .map(|b| (b.station, b.lat, b.lon))
        }
        Choix::Vbs => {
            let (lat, lon) = pos?;
            let (ti, tj) = ((lat / 0.05).round() as i64, (lon / 0.05).round() as i64);
            let id = 1000 + (ti * 31 + tj).rem_euclid(3000) as u16;
            Some((id, ti as f64 * 0.05, tj as f64 * 0.05))
        }
    }
}

fn trames(station: u16, lat: f64, lon: f64) -> Vec<u8> {
    let p = llh_to_ecef(Llh { lat, lon, h: 100.0 });
    let pos = StationPosition {
        msg_type: 1005,
        station_id: station,
        gps: true,
        x: p.x,
        y: p.y,
        z: p.z,
        ..Default::default()
    };
    let mut out = encode_frame(&encode_1005(&pos));
    // MSM4 GPS datée de la dernière seconde entière (âge réaliste de quelques centaines de ms).
    let tow = (gps_tow_ms(now_unix_ms()) / 1000 * 1000) as u64;
    let mut w = BitWriter::new();
    w.u(1074, 12);
    w.u(station as u64, 12);
    w.u(tow, 30);
    w.u(0, 1 + 3 + 7 + 2 + 2 + 1 + 3);
    w.u(0, 64);
    w.u(0, 32);
    out.extend(encode_frame(&w.into_bytes()));
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn near_et_vbs_suivent_la_position() {
        let r = ReglagesFauxCaster::default();
        let a = base_servie(&r, &Choix::Near, Some((43.71, 4.46)));
        let b = base_servie(&r, &Choix::Near, Some((44.19, 5.10)));
        assert_eq!(a.map(|x| x.0), Some(111));
        assert_eq!(b.map(|x| x.0), Some(133));
        assert!(base_servie(&r, &Choix::Near, None).is_none());
        let v1 = base_servie(&r, &Choix::Vbs, Some((43.90, 4.80)));
        let v2 = base_servie(&r, &Choix::Vbs, Some((43.90, 4.90)));
        assert_ne!(v1.map(|x| x.0), v2.map(|x| x.0));
    }
}
