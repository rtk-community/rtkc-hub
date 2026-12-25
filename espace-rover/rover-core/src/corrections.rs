//! Corrections : client NTRIP v1/v2, GGA du rover envoyée au caster, RTCM remis à la liaison du
//! récepteur, reprise selon le document 7 (`docs/contrat-api/07-reconnexion.md`).
//!
//! **GGA.** Avec `send_gga`, le client attend une position mesurée récente (au plus
//! `wait_position_s`) avant de se connecter, pour que NEAR et les bases virtuelles choisissent la
//! bonne base dès la première seconde ; sans position à l'échéance, il se connecte sans GGA (un
//! point de montage fixe n'en a pas besoin, et les corrections aident le récepteur à converger).
//! Ensuite, la GGA est renvoyée toutes les `gga_interval_s`, seulement quand une position mesurée
//! récente existe. Elle part entre deux lectures du flux (la lecture du client NTRIP n'est jamais
//! interrompue pour l'écrire) : si le caster se tait, elle attend sa prochaine donnée.
//!
//! **RTCM.** Seules les trames RTCM3 à CRC valide sont remises au récepteur : un octet parasite du
//! caster ne peut pas devenir une commande pour le récepteur.

use std::sync::Arc;
use std::time::{Duration, Instant};

use bytes::Bytes;
use gnss_codec::{Frame, Framer};
use station_core::backoff::{classify, jitter, Backoff, Cause};
use tokio::sync::{broadcast, mpsc};

use crate::state::{now_ms, Shared};

/// Le caster est réputé muet au-delà de ce délai : on se reconnecte (document 7, « délai dépassé »).
pub const READ_TIMEOUT: Duration = Duration::from_secs(30);

/// User-agent du rover.
pub fn agent() -> String {
    format!("NTRIP RtkcRover/{}", env!("CARGO_PKG_VERSION"))
}

/// Trame RTCM3 valide, seule chose que le cœur écrit vers le récepteur.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RtcmFrame(Bytes);

impl RtcmFrame {
    /// Seule façon d'en construire une : à partir d'une trame dont le CRC a été vérifié.
    pub fn from_frame(f: Frame) -> Self {
        Self(Bytes::from(f.raw))
    }

    pub fn as_bytes(&self) -> &[u8] {
        &self.0
    }
}

/// Paramètres du client NTRIP, secret déjà lu.
#[derive(Clone)]
pub struct NtripParams {
    /// Contient le mot de passe : jamais journalisé (pas de `Debug` ici).
    pub endpoint: ntrip::Endpoint,
    pub mountpoint: String,
    pub version: ntrip::Version,
    pub send_gga: bool,
    pub gga_interval: Duration,
    pub wait_position: Duration,
}

fn state_of(cause: Cause) -> &'static str {
    match cause {
        Cause::Disconnect => "retry",
        Cause::Conflict => "conflict",
        Cause::Unauthorized => "auth_refused",
        Cause::NotFound => "not_found",
    }
}

/// Fait vivre le client NTRIP.
pub async fn run(
    p: NtripParams,
    shared: Arc<Shared>,
    rtcm_tx: mpsc::Sender<RtcmFrame>,
    relay: Option<broadcast::Sender<Bytes>>,
) {
    let mut backoff = Backoff::new();
    loop {
        let gga = if p.send_gga {
            set_state(&shared, "waiting_position");
            wait_position(&shared, p.wait_position).await
        } else {
            None
        };
        set_state(&shared, "connecting");
        let cause =
            match ntrip::Client::connect(&p.endpoint, &p.mountpoint, p.version, gga.as_deref())
                .await
            {
                Err(e) => {
                    let msg = e.to_string();
                    tracing::warn!("ntrip {} : {msg}", p.mountpoint);
                    shared.corrections.lock().unwrap().last_error = Some(msg);
                    classify(&e)
                }
                Ok(client) => {
                    let since = Instant::now();
                    {
                        let mut c = shared.corrections.lock().unwrap();
                        c.state = "connected";
                        c.sessions += 1;
                        c.connected_since_ms = Some(now_ms());
                        c.next_retry_ms = None;
                        c.conflict_hint = false;
                        if gga.is_some() {
                            c.gga_sent += 1;
                            c.last_gga_ms = Some(now_ms());
                        }
                    }
                    shared.hub.lock().unwrap().nouvelle_session();
                    tracing::info!("ntrip {} : connecté", p.mountpoint);
                    let msg = match session(client, &p, &shared, &rtcm_tx, relay.as_ref()).await {
                        Ok(()) => "fin de flux".to_string(),
                        Err(e) => e,
                    };
                    tracing::warn!("ntrip {} : {msg}", p.mountpoint);
                    {
                        let mut c = shared.corrections.lock().unwrap();
                        c.connected_since_ms = None;
                        c.last_error = Some(msg);
                    }
                    backoff.session_ended(since.elapsed());
                    Cause::Disconnect
                }
            };
        let d = backoff.next(cause, jitter());
        {
            let mut c = shared.corrections.lock().unwrap();
            c.state = state_of(cause);
            c.next_retry_ms = Some(now_ms() + d.wait.as_millis() as i64);
            c.conflict_hint = d.conflict_hint;
        }
        if d.conflict_hint {
            tracing::warn!(
                "ntrip {} : 409 persistant, un autre appareil utilise peut-être ce compte",
                p.mountpoint
            );
        }
        tokio::time::sleep(d.wait).await;
    }
}

fn set_state(shared: &Shared, state: &'static str) {
    shared.corrections.lock().unwrap().state = state;
}

/// Attend une position mesurée récente, au plus `max`.
async fn wait_position(shared: &Shared, max: Duration) -> Option<String> {
    let deadline = tokio::time::Instant::now() + max;
    let mut rx = shared.epoch.subscribe();
    loop {
        if let Some(g) = shared.caster_gga() {
            return Some(g);
        }
        match tokio::time::timeout_at(deadline, rx.changed()).await {
            Ok(Ok(())) => continue,
            _ => return shared.caster_gga(),
        }
    }
}

async fn session(
    mut client: ntrip::Client,
    p: &NtripParams,
    shared: &Shared,
    rtcm_tx: &mpsc::Sender<RtcmFrame>,
    relay: Option<&broadcast::Sender<Bytes>>,
) -> Result<(), String> {
    let mut framer = Framer::new();
    let mut buf = vec![0u8; 8192];
    let mut next_gga = Instant::now() + p.gga_interval;
    loop {
        let n = tokio::time::timeout(READ_TIMEOUT, client.read(&mut buf))
            .await
            .map_err(|_| format!("aucune donnée depuis {} s", READ_TIMEOUT.as_secs()))?
            .map_err(|e| e.to_string())?;
        if n == 0 {
            return Ok(());
        }
        framer.push(&buf[..n]);
        let frames = framer.drain_frames();
        let now = now_ms();
        let (mut forwarded, mut dropped) = (0u64, 0u64);
        let mut types = Vec::with_capacity(frames.len());
        let mut base = None;
        for f in frames {
            let t = f.msg_type();
            types.push(t);
            if t == 1005 || t == 1006 {
                base = gnss_codec::station::decode_1005(f.payload()).or(base);
            }
            // Jamais d'attente : une liaison coupée ou saturée perd des corrections, sans retenir
            // la lecture du caster. La copie n'a lieu que si un appareil du réseau écoute.
            if let Some(relay) = relay {
                let _ = relay.send(Bytes::from(f.raw.clone()));
            }
            match rtcm_tx.try_send(RtcmFrame::from_frame(f)) {
                Ok(()) => forwarded += 1,
                Err(_) => dropped += 1,
            }
        }
        {
            let mut c = shared.corrections.lock().unwrap();
            c.bytes_in += n as u64;
            c.frames_in += types.len() as u64;
            c.frames_forwarded += forwarded;
            c.frames_dropped += dropped;
            c.crc_errors = framer.crc_errors;
            c.discarded_bytes = framer.discarded;
            if !types.is_empty() {
                c.last_frame_ms = Some(now);
            }
            for t in types {
                *c.types.entry(t).or_default() += 1;
            }
            if let Some(b) = base {
                c.base_station_id = Some(b.station_id);
                c.base_ecef = Some([b.x, b.y, b.z]);
            }
        }
        if p.send_gga && Instant::now() >= next_gga {
            next_gga = Instant::now() + p.gga_interval;
            if let Some(g) = shared.caster_gga() {
                client.send_gga(&g).await.map_err(|e| e.to_string())?;
                let mut c = shared.corrections.lock().unwrap();
                c.gga_sent += 1;
                c.last_gga_ms = Some(now_ms());
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn etats_du_document_7() {
        assert_eq!(state_of(Cause::Unauthorized), "auth_refused");
        assert_eq!(state_of(Cause::NotFound), "not_found");
        assert_eq!(state_of(Cause::Conflict), "conflict");
        assert_eq!(state_of(Cause::Disconnect), "retry");
        assert!(agent().starts_with("NTRIP RtkcRover/"));
    }

    #[test]
    fn seules_les_trames_valides_deviennent_des_corrections() {
        let mut f = Framer::new();
        f.push(b"PUBX,41,1,0007,0003,115200,0*18\r\n"); // pas du RTCM
        f.push(&gnss_codec::encode_frame(&[0x3E, 0xD0, 0x00]));
        let frames: Vec<RtcmFrame> = f
            .drain_frames()
            .into_iter()
            .map(RtcmFrame::from_frame)
            .collect();
        assert_eq!(frames.len(), 1);
        assert_eq!(frames[0].as_bytes()[0], 0xD3);
    }
}
