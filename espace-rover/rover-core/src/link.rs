//! Tâche de la liaison avec le récepteur : lecture et démultiplexage du flux, mise à jour de la
//! solution, diffusion des phrases NMEA aux sorties ; écriture des corrections RTCM, et de rien
//! d'autre.

use std::sync::Arc;
use std::time::{Duration, Instant};

use bytes::Bytes;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::sync::{broadcast, mpsc};

use crate::corrections::RtcmFrame;
use crate::demux::{Demux, Item};
use crate::nmea;
use crate::state::{now_ms, Shared};
use crate::transport::Connector;

/// Silence au-delà duquel la liaison est rouverte.
pub const READ_TIMEOUT: Duration = Duration::from_secs(30);
const WRITE_TIMEOUT: Duration = Duration::from_secs(5);
const RETRY_MIN: Duration = Duration::from_secs(1);
const RETRY_MAX: Duration = Duration::from_secs(10);
const MAX_SENTENCE_KINDS: usize = 64;

/// Copie du flux du récepteur pour la sortie « serveur NTRIP » : trames RTCM 3 seules, ou tout le
/// flux (`raw`).
#[derive(Clone)]
pub struct SourceTap {
    pub tx: broadcast::Sender<Bytes>,
    pub raw: bool,
}

/// Liaison avec un pilote automatique MAVLink plutôt qu'un récepteur : les corrections partent en
/// `GPS_RTCM_DATA`, la position revient en `GPS_RAW_INT` et devient du NMEA pour le reste du cœur.
#[derive(Debug, Clone, Copy)]
pub struct MavlinkSettings {
    pub system_id: u8,
    pub component_id: u8,
    pub target_system: u8,
    pub second_gps: bool,
}

/// Fait vivre la liaison : ouverture, lecture, écriture des corrections, reprise (1 à 10 s).
pub async fn run(
    connector: Arc<dyn Connector>,
    shared: Arc<Shared>,
    rtcm_rx: mpsc::Receiver<RtcmFrame>,
    nmea_tx: broadcast::Sender<Bytes>,
    tap: Option<SourceTap>,
) {
    run_with(connector, shared, rtcm_rx, nmea_tx, tap, None).await
}

/// Comme [`run`], avec un pilote automatique MAVLink au bout de la liaison si `mavlink` est donné.
pub async fn run_with(
    connector: Arc<dyn Connector>,
    shared: Arc<Shared>,
    mut rtcm_rx: mpsc::Receiver<RtcmFrame>,
    nmea_tx: broadcast::Sender<Bytes>,
    tap: Option<SourceTap>,
    mavlink: Option<MavlinkSettings>,
) {
    let mut wait = RETRY_MIN;
    loop {
        {
            let mut l = shared.link.lock().unwrap();
            l.state = "connecting";
            l.connected_since_ms = None;
        }
        let started = Instant::now();
        let msg = match connector.connect().await {
            Err(e) => format!("ouverture impossible : {e}"),
            Ok(link) => {
                tracing::info!("récepteur : liaison {} ouverte", connector.label());
                let r = match mavlink {
                    None => session(link, &shared, &mut rtcm_rx, &nmea_tx, tap.as_ref()).await,
                    Some(m) => mavlink_session(link, &shared, &mut rtcm_rx, &nmea_tx, m).await,
                };
                match r {
                    Ok(()) => "fin de flux".to_string(),
                    Err(e) => e,
                }
            }
        };
        tracing::warn!("récepteur ({}) : {msg}", connector.label());
        {
            let mut l = shared.link.lock().unwrap();
            l.state = "error";
            l.connected_since_ms = None;
            l.last_error = Some(msg);
        }
        if started.elapsed() > Duration::from_secs(60) {
            wait = RETRY_MIN;
        }
        tokio::time::sleep(wait).await;
        wait = (wait * 2).min(RETRY_MAX);
    }
}

async fn session(
    link: crate::transport::BoxLink,
    shared: &Shared,
    rtcm_rx: &mut mpsc::Receiver<RtcmFrame>,
    nmea_tx: &broadcast::Sender<Bytes>,
    tap: Option<&SourceTap>,
) -> Result<(), String> {
    // Les corrections reçues pendant la coupure sont périmées.
    let mut stale = 0u64;
    while rtcm_rx.try_recv().is_ok() {
        stale += 1;
    }
    {
        let mut l = shared.link.lock().unwrap();
        l.state = "connected";
        l.connected_since_ms = Some(now_ms());
        l.sessions += 1;
    }
    if stale > 0 {
        shared.corrections.lock().unwrap().frames_dropped += stale;
    }
    let (mut rd, mut wr) = tokio::io::split(link);
    let mut demux = Demux::new();
    let mut buf = vec![0u8; 4096];
    let mut last_rx = Instant::now();
    let mut rtcm_open = true;
    loop {
        tokio::select! {
            r = rd.read(&mut buf) => {
                let n = r.map_err(|e| format!("lecture : {e}"))?;
                if n == 0 {
                    return Ok(());
                }
                last_rx = Instant::now();
                handle_bytes(&buf[..n], &mut demux, shared, nmea_tx, tap);
            }
            f = rtcm_rx.recv(), if rtcm_open => {
                let Some(f) = f else {
                    rtcm_open = false;
                    continue;
                };
                tokio::time::timeout(WRITE_TIMEOUT, wr.write_all(f.as_bytes()))
                    .await
                    .map_err(|_| "écriture des corrections : délai dépassé".to_string())?
                    .map_err(|e| format!("écriture des corrections : {e}"))?;
                let mut l = shared.link.lock().unwrap();
                l.rtcm_frames_written += 1;
                l.rtcm_bytes_written += f.as_bytes().len() as u64;
            }
            _ = tokio::time::sleep_until((last_rx + READ_TIMEOUT).into()) => {
                return Err(format!("aucune donnée depuis {} s", READ_TIMEOUT.as_secs()));
            }
        }
    }
}

/// Session MAVLink : battement de cœur à 1 Hz, demande de `GPS_RAW_INT` à 1 Hz au pilote, RTCM
/// en `GPS_RTCM_DATA` (fragments), positions converties en NMEA et traitées comme celles d'un
/// récepteur (même chemin : solution, GGA au caster, sorties, API).
async fn mavlink_session(
    link: crate::transport::BoxLink,
    shared: &Shared,
    rtcm_rx: &mut mpsc::Receiver<RtcmFrame>,
    nmea_tx: &broadcast::Sender<Bytes>,
    m: MavlinkSettings,
) -> Result<(), String> {
    use crate::mavlink::{self as mav, Parser, Sender};
    let mut stale = 0u64;
    while rtcm_rx.try_recv().is_ok() {
        stale += 1;
    }
    {
        let mut l = shared.link.lock().unwrap();
        l.state = "connected";
        l.connected_since_ms = Some(now_ms());
        l.sessions += 1;
    }
    if stale > 0 {
        shared.corrections.lock().unwrap().frames_dropped += stale;
    }
    let (mut rd, mut wr) = tokio::io::split(link);
    let mut parser = Parser::new();
    let mut sender = Sender::new(m.system_id, m.component_id);
    let mut demux = Demux::new();
    let wanted = if m.second_gps {
        mav::MSG_GPS2_RAW
    } else {
        mav::MSG_GPS_RAW_INT
    };
    async fn write(
        wr: &mut tokio::io::WriteHalf<crate::transport::BoxLink>,
        data: Vec<u8>,
    ) -> Result<(), String> {
        tokio::time::timeout(WRITE_TIMEOUT, wr.write_all(&data))
            .await
            .map_err(|_| "écriture mavlink : délai dépassé".to_string())?
            .map_err(|e| format!("écriture mavlink : {e}"))
    }
    // Premier battement, puis demande de cadence (meilleur effort : ignorée par certains pilotes).
    write(&mut wr, sender.heartbeat()).await?;
    write(
        &mut wr,
        sender.set_message_interval(m.target_system, 1, wanted, 1_000_000),
    )
    .await?;
    let mut buf = vec![0u8; 4096];
    let mut last_rx = Instant::now();
    let mut heartbeat = tokio::time::interval(Duration::from_secs(1));
    heartbeat.tick().await;
    let mut rtcm_open = true;
    loop {
        tokio::select! {
            r = rd.read(&mut buf) => {
                let n = r.map_err(|e| format!("lecture : {e}"))?;
                if n == 0 {
                    return Ok(());
                }
                last_rx = Instant::now();
                let now = now_ms();
                let frames = parser.push(&buf[..n]);
                let mut text = String::new();
                for f in &frames {
                    if f.msg_id == wanted {
                        if let Some(g) = mav::decode_gps_raw(&f.payload) {
                            for line in mav::to_nmea(&g, now) {
                                text.push_str(&line);
                                text.push_str("\r\n");
                            }
                        }
                    }
                }
                if !text.is_empty() {
                    handle_bytes(text.as_bytes(), &mut demux, shared, nmea_tx, None);
                }
                let mut l = shared.link.lock().unwrap();
                l.bytes_in += n as u64;
                l.last_data_ms = Some(now);
                l.mavlink = Some(crate::state::MavlinkStatus {
                    frames: parser.frames,
                    unknown: parser.unknown,
                    bad_crc: parser.bad_crc,
                    dropped_bytes: parser.dropped_bytes,
                    autopilot_system: frames.first().map(|f| f.system_id),
                });
            }
            f = rtcm_rx.recv(), if rtcm_open => {
                let Some(f) = f else {
                    rtcm_open = false;
                    continue;
                };
                let frames = sender.rtcm(f.as_bytes());
                if frames.is_empty() {
                    // Trame trop longue pour `GPS_RTCM_DATA` (plus de 720 octets) : comptée
                    // comme écartée, pas comme écrite.
                    if let Ok(mut c) = shared.corrections.lock() {
                        c.frames_dropped += 1;
                    }
                    continue;
                }
                for frame in frames {
                    write(&mut wr, frame).await?;
                }
                let mut l = shared.link.lock().unwrap();
                l.rtcm_frames_written += 1;
                l.rtcm_bytes_written += f.as_bytes().len() as u64;
            }
            _ = heartbeat.tick() => {
                write(&mut wr, sender.heartbeat()).await?;
            }
            _ = tokio::time::sleep_until((last_rx + READ_TIMEOUT).into()) => {
                return Err(format!("aucune donnée depuis {} s", READ_TIMEOUT.as_secs()));
            }
        }
    }
}

fn handle_bytes(
    data: &[u8],
    demux: &mut Demux,
    shared: &Shared,
    nmea_tx: &broadcast::Sender<Bytes>,
    tap: Option<&SourceTap>,
) {
    let now = now_ms();
    let items = demux.push(data);
    // Sortie « serveur NTRIP » ; `send` ne bloque jamais (sortie coupée : rien n'est gardé).
    if let Some(t) = tap {
        if t.raw {
            let _ = t.tx.send(Bytes::copy_from_slice(data));
        } else {
            for it in &items {
                if let Item::Rtcm { frame, .. } = it {
                    let _ = t.tx.send(frame.clone());
                }
            }
        }
    }
    let mut epochs = 0u64;
    let mut kinds: Vec<String> = Vec::new();
    {
        let mut fix = shared.fix.lock().unwrap();
        for it in &items {
            if let Item::Nmea(line) = it {
                if let Ok(s) = nmea::parse_sentence(line) {
                    kinds.push(s.kind.to_string());
                    if fix.push(&s, now) {
                        epochs += 1;
                    }
                }
                // Redistribuée telle quelle ; `send` ne bloque jamais (pas d'abonné : ignoré).
                let mut out = String::with_capacity(line.len() + 2);
                out.push_str(line);
                out.push_str("\r\n");
                let _ = nmea_tx.send(Bytes::from(out));
            }
        }
    }
    {
        let mut l = shared.link.lock().unwrap();
        l.bytes_in += data.len() as u64;
        l.last_data_ms = Some(now);
        l.demux = demux.stats.clone();
        if !kinds.is_empty() {
            l.last_sentence_ms = Some(now);
        }
        for k in kinds {
            // Borné : un flux bruité ne fait pas grossir la table sans fin.
            if l.sentences.len() < MAX_SENTENCE_KINDS || l.sentences.contains_key(&k) {
                *l.sentences.entry(k).or_default() += 1;
            }
        }
    }
    if epochs > 0 {
        shared.epoch.send_modify(|e| *e += epochs);
    }
}

#[cfg(test)]
mod mavlink_tests {
    use super::*;
    use crate::mavlink::{self as mav, Parser};
    use crate::state::{CorrectionStatus, Shared};
    use gnss_codec::Framer;

    /// Faux pilote automatique au bout d'une liaison en mémoire : il émet un `GPS_RAW_INT` fixe
    /// RTK, reçoit le battement, la demande de cadence et les corrections en `GPS_RTCM_DATA`.
    #[tokio::test]
    async fn pilote_automatique_simule() {
        let (ours, theirs) = tokio::io::duplex(64 * 1024);
        let shared = Arc::new(Shared::new(
            "mavlink".into(),
            CorrectionStatus::new(None, None),
            vec![],
        ));
        let (rtcm_tx, mut rtcm_rx) = mpsc::channel::<RtcmFrame>(8);
        let (nmea_tx, mut nmea_rx) = broadcast::channel::<Bytes>(64);
        let m = MavlinkSettings {
            system_id: 255,
            component_id: 191,
            target_system: 1,
            second_gps: false,
        };
        let sh = shared.clone();
        let session = tokio::spawn(async move {
            mavlink_session(Box::new(ours), &sh, &mut rtcm_rx, &nmea_tx, m).await
        });
        // La session ouverte (les corrections reçues avant l'ouverture sont tenues pour périmées).
        for _ in 0..50 {
            if shared.link.lock().unwrap().state == "connected" {
                break;
            }
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
        assert_eq!(shared.link.lock().unwrap().state, "connected");
        // Côté pilote : une position RTK fixe, puis lecture de ce que le compagnon envoie.
        let (mut rd, mut wr) = tokio::io::split(theirs);
        let mut payload = vec![0u8; 30];
        payload[0..8].copy_from_slice(&1_762_000_000_000_000u64.to_le_bytes());
        payload[8..12].copy_from_slice(&451_234_567i32.to_le_bytes());
        payload[12..16].copy_from_slice(&30_123_456i32.to_le_bytes());
        payload[16..20].copy_from_slice(&400_000i32.to_le_bytes());
        payload[20..22].copy_from_slice(&80u16.to_le_bytes());
        payload[28] = 6;
        payload[29] = 19;
        let frame = mav::encode(3, 1, 1, mav::MSG_GPS_RAW_INT, &payload);
        wr.write_all(&frame).await.unwrap();
        // Une correction RTCM (1005 factice) à pousser.
        let mut f = Framer::new();
        f.push(&gnss_codec::encode_frame(&[0x3E, 0xD0, 0x00, 0x01, 0x02]));
        let rtcm = RtcmFrame::from_frame(f.drain_frames().remove(0));
        rtcm_tx.send(rtcm.clone()).await.unwrap();
        // Lecture côté pilote jusqu'à voir battement, demande de cadence et RTCM.
        let mut parser = Parser::new();
        let mut seen = std::collections::BTreeSet::new();
        let mut rtcm_back = Vec::new();
        let mut buf = vec![0u8; 4096];
        let deadline = tokio::time::Instant::now() + Duration::from_secs(3);
        while tokio::time::Instant::now() < deadline && !seen.contains(&mav::MSG_GPS_RTCM_DATA) {
            let n = tokio::time::timeout(Duration::from_millis(500), rd.read(&mut buf))
                .await
                .ok()
                .and_then(|r| r.ok())
                .unwrap_or(0);
            if n == 0 {
                tokio::time::sleep(Duration::from_millis(100)).await;
                continue;
            }
            for fr in parser.push(&buf[..n]) {
                seen.insert(fr.msg_id);
                if fr.msg_id == mav::MSG_GPS_RTCM_DATA {
                    let len = fr.payload[1] as usize;
                    assert_eq!(fr.payload[0] & 1, 0, "trame courte non fragmentée");
                    rtcm_back.extend_from_slice(&fr.payload[2..2 + len]);
                }
                if fr.msg_id == mav::MSG_COMMAND_LONG {
                    let cmd = u16::from_le_bytes([fr.payload[28], fr.payload[29]]);
                    assert_eq!(cmd, 511);
                    assert_eq!((fr.payload[30], fr.payload[31]), (1, 1));
                }
            }
        }
        assert!(seen.contains(&mav::MSG_HEARTBEAT), "{seen:?}");
        assert!(seen.contains(&mav::MSG_COMMAND_LONG), "{seen:?}");
        assert_eq!(rtcm_back, rtcm.as_bytes(), "RTCM rendue telle quelle");
        // Le NMEA synthétisé a traversé le cœur : GGA RTK fixe, solution à jour, GGA pour le caster.
        let mut gga = None;
        while let Ok(b) = nmea_rx.try_recv() {
            let s = String::from_utf8_lossy(&b).to_string();
            if s.starts_with("$GNGGA") {
                gga = Some(s);
            }
        }
        let gga = gga.expect("GGA synthétisée");
        assert!(gga.contains(",4,19,0.8,400.000,M,"), "{gga}");
        let caster = shared.caster_gga().expect("GGA pour le caster");
        assert!(
            caster.starts_with("$GNGGA") || caster.starts_with("$GPGGA"),
            "{caster}"
        );
        let (written, mv) = {
            let st = shared.link.lock().unwrap();
            (st.rtcm_frames_written, st.mavlink.clone())
        };
        assert_eq!(written, 1);
        let mv = mv.expect("compteurs mavlink");
        assert_eq!(
            (mv.frames, mv.bad_crc, mv.autopilot_system),
            (1, 0, Some(1))
        );
        drop(wr);
        drop(rd);
        let r = tokio::time::timeout(Duration::from_secs(2), session).await;
        assert!(matches!(r, Ok(Ok(Ok(())))), "{r:?}");
    }
}
