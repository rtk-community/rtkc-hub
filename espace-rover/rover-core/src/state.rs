//! État partagé du rover, lu par l'API locale et les applications. Horodatages en ms Unix.
//!
//! Les verrous ne sont jamais tenus pendant une attente : chaque tâche prend le verrou, met à jour
//! ses compteurs et le rend.

use std::collections::BTreeMap;
use std::sync::Mutex;

use serde::Serialize;
use serde_json::{json, Value};
use tokio::sync::watch;

use crate::demux::DemuxStats;
use crate::fix::FixTracker;

/// Une position servie est périmée au-delà de ce délai (le récepteur donne 1 à 10 positions par s).
pub const POSITION_STALE_AFTER_S: u64 = 3;
/// Durée de validité de `/api/v1/status`.
pub const STATUS_STALE_AFTER_S: u64 = 10;

pub fn now_ms() -> i64 {
    gnss_codec::time::now_unix_ms()
}

/// Liaison avec le récepteur.
#[derive(Debug, Clone, Serialize)]
pub struct LinkStatus {
    pub label: String,
    /// `connecting`, `connected`, `error`.
    pub state: &'static str,
    pub connected_since_ms: Option<i64>,
    pub sessions: u64,
    pub bytes_in: u64,
    pub last_data_ms: Option<i64>,
    pub demux: DemuxStats,
    /// Phrases valides par type (`GGA`, `GST`…).
    pub sentences: BTreeMap<String, u64>,
    pub last_sentence_ms: Option<i64>,
    /// Corrections écrites vers le récepteur.
    pub rtcm_frames_written: u64,
    pub rtcm_bytes_written: u64,
    pub last_error: Option<String>,
    /// Liaison MAVLink (pilote automatique), sinon absent.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub mavlink: Option<MavlinkStatus>,
}

/// Compteurs de la liaison MAVLink.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize)]
pub struct MavlinkStatus {
    pub frames: u64,
    pub unknown: u64,
    pub bad_crc: u64,
    pub dropped_bytes: u64,
    pub autopilot_system: Option<u8>,
}

impl LinkStatus {
    pub fn new(label: String) -> Self {
        Self {
            label,
            state: "connecting",
            connected_since_ms: None,
            sessions: 0,
            bytes_in: 0,
            last_data_ms: None,
            demux: DemuxStats::default(),
            sentences: BTreeMap::new(),
            last_sentence_ms: None,
            rtcm_frames_written: 0,
            rtcm_bytes_written: 0,
            last_error: None,
            mavlink: None,
        }
    }
}

/// Client NTRIP.
#[derive(Debug, Clone, Serialize)]
pub struct CorrectionStatus {
    pub enabled: bool,
    /// `ntrip v2 hôte:port/point` (sans identifiant ni secret).
    pub label: Option<String>,
    pub mountpoint: Option<String>,
    /// `disabled`, `waiting_position`, `connecting`, `connected`, `retry`, `auth_refused`,
    /// `not_found`, `conflict`, `error`.
    pub state: &'static str,
    pub sessions: u64,
    pub connected_since_ms: Option<i64>,
    pub next_retry_ms: Option<i64>,
    pub last_error: Option<String>,
    /// Indice (pas une preuve) d'un 409 persistant (document 7).
    pub conflict_hint: bool,
    pub bytes_in: u64,
    /// Trames RTCM3 valides reçues du caster.
    pub frames_in: u64,
    pub crc_errors: u64,
    pub discarded_bytes: u64,
    /// Trames remises à la liaison du récepteur.
    pub frames_forwarded: u64,
    /// Trames perdues parce que la liaison du récepteur était coupée ou saturée.
    pub frames_dropped: u64,
    pub last_frame_ms: Option<i64>,
    /// Trames par type de message.
    pub types: BTreeMap<u16, u64>,
    pub gga_sent: u64,
    pub last_gga_ms: Option<i64>,
    /// Identifiant de la base (1005/1006 du flux).
    pub base_station_id: Option<u16>,
    /// Position de la base (ECEF) : sert au calcul de la distance, jamais servie.
    #[serde(skip)]
    pub base_ecef: Option<[f64; 3]>,
}

impl CorrectionStatus {
    pub fn new(label: Option<String>, mountpoint: Option<String>) -> Self {
        Self {
            enabled: label.is_some(),
            state: if label.is_some() {
                "connecting"
            } else {
                "disabled"
            },
            label,
            mountpoint,
            sessions: 0,
            connected_since_ms: None,
            next_retry_ms: None,
            last_error: None,
            conflict_hint: false,
            bytes_in: 0,
            frames_in: 0,
            crc_errors: 0,
            discarded_bytes: 0,
            frames_forwarded: 0,
            frames_dropped: 0,
            last_frame_ms: None,
            types: BTreeMap::new(),
            gga_sent: 0,
            last_gga_ms: None,
            base_station_id: None,
            base_ecef: None,
        }
    }
}

/// Sortie NMEA.
#[derive(Debug, Clone, Serialize)]
pub struct OutputStatus {
    pub label: String,
    /// Adresse réellement liée (port 0 résolu).
    pub address: Option<String>,
    /// `listening`, `sending`, `error`.
    pub state: &'static str,
    pub clients: usize,
    pub clients_total: u64,
    pub clients_refused: u64,
    /// Clients coupés parce qu'ils ne suivaient pas.
    pub clients_dropped_slow: u64,
    pub sentences_sent: u64,
    /// Phrases perdues (UDP qui ne suit pas, erreurs d'envoi).
    pub sentences_lost: u64,
    pub last_error: Option<String>,
}

impl OutputStatus {
    pub fn new(label: String) -> Self {
        Self {
            label,
            address: None,
            state: "listening",
            clients: 0,
            clients_total: 0,
            clients_refused: 0,
            clients_dropped_slow: 0,
            sentences_sent: 0,
            sentences_lost: 0,
            last_error: None,
        }
    }
}

/// Sortie « serveur NTRIP » : flux du récepteur poussé vers un caster.
#[derive(Debug, Clone, Serialize)]
pub struct SourceStatus {
    pub enabled: bool,
    /// `serveur ntrip v1 hôte:port/point` (sans identifiant ni secret).
    pub label: Option<String>,
    pub mountpoint: Option<String>,
    /// `disabled`, `connecting`, `connected`, `retry`, `auth_refused`, `not_found`, `conflict`.
    pub state: &'static str,
    pub sessions: u64,
    pub connected_since_ms: Option<i64>,
    pub next_retry_ms: Option<i64>,
    pub last_error: Option<String>,
    pub bytes_out: u64,
    /// Morceaux envoyés (trames RTCM, ou lectures du récepteur en flux brut).
    pub chunks_out: u64,
    /// Morceaux perdus : caster coupé ou trop lent.
    pub chunks_dropped: u64,
    pub last_send_ms: Option<i64>,
}

impl SourceStatus {
    pub fn new(label: Option<String>, mountpoint: Option<String>) -> Self {
        Self {
            enabled: label.is_some(),
            state: if label.is_some() {
                "connecting"
            } else {
                "disabled"
            },
            label,
            mountpoint,
            sessions: 0,
            connected_since_ms: None,
            next_retry_ms: None,
            last_error: None,
            bytes_out: 0,
            chunks_out: 0,
            chunks_dropped: 0,
            last_send_ms: None,
        }
    }
}

pub struct Shared {
    pub started_ms: i64,
    pub fix: Mutex<FixTracker>,
    pub link: Mutex<LinkStatus>,
    pub corrections: Mutex<CorrectionStatus>,
    pub outputs: Mutex<Vec<OutputStatus>>,
    /// Compteur d'époques (une par GGA) : les abonnés sont réveillés à chaque position.
    pub epoch: watch::Sender<u64>,
    /// Événements du hub (R7) : alertes en cours, message de l'opérateur.
    pub hub: Mutex<crate::hub::HubStatus>,
    /// Sortie « serveur NTRIP ».
    pub source: Mutex<SourceStatus>,
}

impl Shared {
    pub fn new(
        link_label: String,
        corrections: CorrectionStatus,
        outputs: Vec<OutputStatus>,
    ) -> Self {
        Self {
            started_ms: now_ms(),
            fix: Mutex::new(FixTracker::new()),
            link: Mutex::new(LinkStatus::new(link_label)),
            corrections: Mutex::new(corrections),
            outputs: Mutex::new(outputs),
            epoch: watch::channel(0).0,
            hub: Mutex::new(crate::hub::HubStatus::disabled()),
            source: Mutex::new(SourceStatus::new(None, None)),
        }
    }

    /// GGA à envoyer au caster, si une position mesurée récente existe.
    pub fn caster_gga(&self) -> Option<String> {
        self.fix.lock().unwrap().caster_gga(now_ms())
    }

    /// Au moins une GGA a été lue.
    pub fn has_position(&self) -> bool {
        self.fix.lock().unwrap().has_epoch()
    }

    /// Corps de `/api/v1/position` et des messages du flux WebSocket.
    pub fn position(&self) -> Value {
        let now = now_ms();
        let fix = self.fix.lock().unwrap().snapshot(now);
        let c = self.corrections.lock().unwrap().clone();
        let age_s = fix.updated_ms.map(|t| (now - t).max(0) as f64 / 1000.0);
        let stale = age_s.is_none_or(|a| a > POSITION_STALE_AFTER_S as f64);
        let base_distance_km = match (c.base_ecef, fix.lat, fix.lon) {
            (Some([x, y, z]), Some(lat), Some(lon)) => {
                let h = fix.height_ellipsoidal_m.or(fix.height_msl_m).unwrap_or(0.0);
                let r = gnss_codec::geo::llh_to_ecef(gnss_codec::geo::Llh { lat, lon, h });
                let d = gnss_codec::geo::ecef_distance(r, gnss_codec::geo::Ecef { x, y, z });
                Some((d / 10.0).round() / 100.0)
            }
            _ => None,
        };
        let (hub_alerts, operator_message) = {
            let h = self.hub.lock().unwrap();
            (h.alerts.clone(), h.operator_message.clone())
        };
        // Lambert-93, CC conseillée, altitude NGF (RAF20, RAC23), si la position est en France.
        let fr = match (fix.lat, fix.lon) {
            // Hauteur ellipsoïdale = altitude GGA + ondulation du récepteur : le géoïde du
            // récepteur (EGM96 sur un F9P) s'annule, seule la grille de l'IGN compte.
            (Some(lat), Some(lon)) => releve::position_fr(lat, lon, fix.height_ellipsoidal_m),
            _ => Value::Null,
        };
        json!({
            "time_ms": now,
            "fix": fix,
            "fr": fr,
            "hub_alerts": hub_alerts,
            "operator_message": operator_message,
            "age_s": age_s,
            "stale": stale,
            "stale_after_s": POSITION_STALE_AFTER_S,
            "corrections": {
                "state": c.state,
                "mountpoint": c.mountpoint,
                "last_frame_age_s": c.last_frame_ms.map(|t| (now - t).max(0) as f64 / 1000.0),
                "base_station_id": c.base_station_id,
                "base_distance_km": base_distance_km,
            },
        })
    }

    /// Corps de `/api/v1/status` : sans secret, sans identifiant, sans coordonnée.
    pub fn status(&self) -> Value {
        let now = now_ms();
        let fix = self.fix.lock().unwrap().snapshot(now);
        let link = self.link.lock().unwrap().clone();
        let corrections = self.corrections.lock().unwrap().clone();
        let outputs = self.outputs.lock().unwrap().clone();
        json!({
            "name": "Rover de RTK Community",
            "version": env!("CARGO_PKG_VERSION"),
            "time_ms": now,
            "started_ms": self.started_ms,
            "uptime_s": (now - self.started_ms).max(0) / 1000,
            "stale_after_s": STATUS_STALE_AFTER_S,
            "receiver": link,
            "position": {
                "valid": fix.valid,
                "quality": fix.quality,
                "age_s": fix.updated_ms.map(|t| (now - t).max(0) as f64 / 1000.0),
                "satellites_used": fix.satellites_used,
            },
            "corrections": corrections,
            "nmea_outputs": outputs,
            "ntrip_server": self.source.lock().unwrap().clone(),
            "hub": self.hub.lock().unwrap().clone(),
        })
    }
}
