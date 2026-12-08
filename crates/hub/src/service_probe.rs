//! Rover de contrôle : le hub se connecte comme un rover client et mesure ce qui est réellement
//! servi sur un point de montage.
//!
//! Le contrôle qualité (`qc`) juge la santé des bases, côté source. Ici on juge le service rendu,
//! côté client : un cycle = connexion (délai borné), envoi éventuel d'une GGA, lecture pendant une
//! durée bornée, puis classement (`ok`, `dégradé`, `en panne`). L'alerte ne s'ouvre qu'après
//! plusieurs cycles mauvais d'affilée et ne se referme qu'après plusieurs bons (hystérésis) : un
//! cycle perdu ne réveille personne.
//!
//! Chemin : par l'adresse publique du caster quand elle est configurée (celle que joignent les
//! rovers, TLS compris) ; sinon par le caster interne, et le résultat dit que le chemin public n'a
//! pas été essayé. La connexion porte l'agent interne du hub ([`ntrip::INTERNAL_USER_AGENT`]) :
//! le poller la range dans le genre `hub`, hors statistiques d'usage et hors traces GGA.

use crate::config::Config;
use crate::qc::Analyzer;
use gnss_codec::classify::{family, Family};
use gnss_codec::msm::{decode_msm_header, Constellation, MsmEpoch};
use gnss_codec::Frame;
use serde::Serialize;
use std::collections::{BTreeMap, BTreeSet};
use std::time::Duration;

/// Réglages des rovers de contrôle (variables `SERVICE_PROBE_*`).
#[derive(Debug, Clone, PartialEq)]
pub struct Settings {
    /// Délai accordé à la connexion (TCP, TLS et en-tête NTRIP).
    pub connect_timeout: Duration,
    /// Durée de lecture d'un cycle au plus.
    pub measure: Duration,
    /// Le cycle s'arrête plus tôt dès que ce nombre d'époques et la position de la base sont reçus.
    pub enough_epochs: u32,
    /// Première trame au-delà de ce délai : service dégradé.
    pub first_frame_warn_ms: u32,
    /// Âge moyen des corrections au-delà duquel le service est dégradé.
    pub latency_warn_ms: f64,
    /// Nombre de satellites en dessous duquel le service est dégradé.
    pub min_sats: u32,
    /// Part de trames rejetées (CRC) au-delà de laquelle le service est dégradé.
    pub crc_ratio_warn: f64,
    /// Cycles mauvais d'affilée avant d'ouvrir l'alerte.
    pub raise_after: u32,
    /// Cycles bons d'affilée avant de la refermer.
    pub resolve_after: u32,
    /// TLS sur le chemin public.
    pub tls: TlsMode,
    /// Identifiants du rover de contrôle sur le caster (si les points de montage en demandent).
    pub user: Option<String>,
    pub password: Option<String>,
}

/// TLS sur le chemin public : `auto` le déduit du port (443 : TLS, comme le frontal public).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TlsMode {
    Auto,
    On,
    Off,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            connect_timeout: Duration::from_secs(10),
            measure: Duration::from_secs(20),
            enough_epochs: 10,
            first_frame_warn_ms: 5_000,
            latency_warn_ms: 2_000.0,
            min_sats: 8,
            crc_ratio_warn: 0.01,
            raise_after: 3,
            resolve_after: 2,
            tls: TlsMode::Auto,
            user: None,
            password: None,
        }
    }
}

impl Settings {
    pub fn from_env() -> anyhow::Result<Self> {
        Self::from_lookup(|k| std::env::var(k).ok())
    }

    /// Lit les réglages ; une valeur illisible est refusée au démarrage plutôt qu'ignorée, une
    /// valeur hors bornes est ramenée dans les bornes.
    pub fn from_lookup(get: impl Fn(&str) -> Option<String>) -> anyhow::Result<Self> {
        let d = Self::default();
        let var = |k: &str| get(k).filter(|v| !v.trim().is_empty());
        let num = |k: &str, def: u64, min: u64, max: u64| -> anyhow::Result<u64> {
            match var(k) {
                None => Ok(def),
                Some(v) => v
                    .trim()
                    .parse::<u64>()
                    .map(|n| n.clamp(min, max))
                    .map_err(|_| anyhow::anyhow!("{k} : « {v} » n'est pas un nombre entier")),
            }
        };
        let tls = match var("SERVICE_PROBE_TLS")
            .unwrap_or_else(|| "auto".into())
            .trim()
            .to_ascii_lowercase()
            .as_str()
        {
            "auto" => TlsMode::Auto,
            "on" | "1" | "yes" | "true" => TlsMode::On,
            "off" | "0" | "no" | "false" => TlsMode::Off,
            o => anyhow::bail!("SERVICE_PROBE_TLS : « {o} » inconnu (auto, on ou off)"),
        };
        Ok(Self {
            connect_timeout: Duration::from_secs(num(
                "SERVICE_PROBE_CONNECT_TIMEOUT_S",
                10,
                1,
                25,
            )?),
            measure: Duration::from_secs(num("SERVICE_PROBE_MEASURE_S", 20, 2, 120)?),
            enough_epochs: num("SERVICE_PROBE_EPOCHS", d.enough_epochs as u64, 1, 10_000)? as u32,
            first_frame_warn_ms: num(
                "SERVICE_PROBE_FIRST_FRAME_MS",
                d.first_frame_warn_ms as u64,
                100,
                120_000,
            )? as u32,
            latency_warn_ms: num("SERVICE_PROBE_LATENCY_MS", 2_000, 100, 600_000)? as f64,
            min_sats: num("SERVICE_PROBE_MIN_SATS", d.min_sats as u64, 0, 200)? as u32,
            crc_ratio_warn: d.crc_ratio_warn,
            raise_after: num("SERVICE_PROBE_RAISE_AFTER", d.raise_after as u64, 1, 100)? as u32,
            resolve_after: num(
                "SERVICE_PROBE_RESOLVE_AFTER",
                d.resolve_after as u64,
                1,
                100,
            )? as u32,
            tls,
            user: var("SERVICE_PROBE_USER"),
            password: var("SERVICE_PROBE_PASSWORD"),
        })
    }
}

/// Chemin emprunté par un cycle.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Route {
    pub endpoint: ntrip::Endpoint,
    /// Vrai : adresse publique (celle des rovers). Faux : caster interne, chemin public non essayé.
    pub public: bool,
}

impl Route {
    /// `hôte:port`, suivi de « (TLS) » le cas échéant, pour l'affichage.
    pub fn label(&self) -> String {
        format!(
            "{}:{}{}",
            self.endpoint.host,
            self.endpoint.port,
            if self.endpoint.tls { " (TLS)" } else { "" }
        )
    }
}

/// Hôte public du caster : `HUB_PUBLIC_CASTER_HOST`, sinon l'hôte de `HUB_PUBLIC_URL`. Aucun des
/// deux : pas d'adresse publique connue.
pub fn public_host(cfg: &Config) -> Option<String> {
    cfg.public_caster_host
        .clone()
        .or_else(|| {
            let rest = cfg.public_url.as_deref()?.split("://").nth(1)?;
            // Hôte IPv6 entre crochets, ou nom jusqu'au port ou au chemin.
            let host = match rest.strip_prefix('[') {
                Some(v6) => v6.split(']').next()?,
                None => rest.split(['/', ':']).next()?,
            };
            Some(host.to_string())
        })
        .map(|h| h.trim().to_string())
        .filter(|h| !h.is_empty())
}

/// Choisit le chemin d'un cycle : l'adresse publique si elle est demandée et connue, sinon le
/// caster interne. Dans les deux cas la connexion est marquée interne au hub.
pub fn route(cfg: &Config, via_public: bool, s: &Settings) -> Route {
    let public = via_public.then(|| public_host(cfg)).flatten();
    let (mut ep, is_public) = match public {
        Some(host) => {
            let port = cfg.public_caster_port.unwrap_or(cfg.caster_port);
            let tls = match s.tls {
                TlsMode::On => true,
                TlsMode::Off => false,
                TlsMode::Auto => port == 443,
            };
            let ep = ntrip::Endpoint::new(host, port);
            (if tls { ep.with_tls(None) } else { ep }, true)
        }
        None => (
            ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port),
            false,
        ),
    };
    if let Some(pw) = &s.password {
        ep = ep.with_auth(s.user.clone().unwrap_or_default(), pw.clone());
    }
    Route {
        endpoint: ep.internal(),
        public: is_public,
    }
}

/// Phrase GGA d'un rover de contrôle immobile à cette position, à l'heure donnée.
pub fn gga(lat: f64, lon: f64, alt: f64, now: horodate::Horodate) -> String {
    gnss_codec::nmea::build_gga_full(&gnss_codec::nmea::GgaFields {
        lat,
        lon,
        alt_m: alt,
        utc_hms: (now.hour(), now.minute(), now.second() as f64),
        quality: 1,
        nsats: 12,
        hdop: 1.0,
        diff_age_s: None,
    })
}

/// Résultat d'un cycle de mesure.
#[derive(Debug, Clone, Default, PartialEq, Serialize)]
pub struct Measurement {
    /// Jusqu'à la réponse du caster (TCP, TLS, en-tête). Absent : pas de réponse.
    pub connect_ms: Option<u32>,
    /// De la réponse du caster à la première trame RTCM valide.
    pub first_frame_ms: Option<u32>,
    pub frames: u32,
    pub bytes: u64,
    pub crc_errors: u32,
    /// Époques d'observation distinctes (constellation la mieux servie).
    pub epochs: u32,
    /// Âge des corrections à la réception (ms), moyenne et maximum.
    pub latency_ms_avg: Option<f64>,
    pub latency_ms_max: Option<f64>,
    /// Satellites par constellation (code RINEX : G, R, E, C…).
    pub sats: BTreeMap<String, u32>,
    pub has_1005: bool,
    pub station_id: Option<i32>,
    /// Position de base reçue (ECEF, m), pour reconnaître la base servie.
    pub position: Option<[f64; 3]>,
    /// Durée de lecture effective (ms).
    pub duration_ms: u32,
    /// Ce qui a interrompu le cycle, s'il l'a été.
    pub error: Option<String>,
}

impl Measurement {
    /// Cycle sans connexion.
    pub fn failed(error: impl Into<String>) -> Self {
        Self {
            error: Some(error.into()),
            ..Default::default()
        }
    }

    pub fn total_sats(&self) -> u32 {
        self.sats.values().sum()
    }
}

/// Accumule ce qui est lu pendant un cycle. Sans entrée-sortie : l'appelant fournit les octets et
/// les deux horloges (temps écoulé depuis la réponse du caster, heure Unix).
pub struct Collector {
    analyzer: Analyzer,
    first_frame_ms: Option<u32>,
    epochs: BTreeMap<Constellation, BTreeSet<i64>>,
}

impl Collector {
    pub fn new(mountpoint: &str) -> Self {
        Self {
            analyzer: Analyzer::new(mountpoint, None),
            first_frame_ms: None,
            epochs: BTreeMap::new(),
        }
    }

    /// Pousse des octets reçus `elapsed_ms` après la réponse du caster, à l'heure `now_unix_ms`.
    pub fn push(&mut self, data: &[u8], elapsed_ms: u32, now_unix_ms: i64) {
        let frames = self.analyzer.push(data, now_unix_ms);
        if !frames.is_empty() && self.first_frame_ms.is_none() {
            self.first_frame_ms = Some(elapsed_ms);
        }
        for f in &frames {
            self.on_frame(f);
        }
    }

    fn on_frame(&mut self, f: &Frame) {
        if family(f.msg_type()) != Family::Msm {
            return;
        }
        if let Some(h) = decode_msm_header(f.payload()) {
            let key = match h.epoch {
                MsmEpoch::GpsTow(t) | MsmEpoch::BdsTow(t) => t as i64,
                MsmEpoch::Glonass { day, tod_ms } => day as i64 * 86_400_000 + tod_ms as i64,
            };
            self.epochs.entry(h.constellation).or_default().insert(key);
        }
    }

    /// Époques distinctes de la constellation la mieux servie.
    pub fn epochs(&self) -> u32 {
        self.epochs.values().map(|e| e.len()).max().unwrap_or(0) as u32
    }

    /// Assez vu pour conclure avant la fin de la durée de lecture.
    pub fn enough(&self, s: &Settings) -> bool {
        self.epochs() >= s.enough_epochs && self.analyzer.last_position.is_some()
    }

    /// Clôt le cycle.
    pub fn finish(
        mut self,
        connect_ms: u32,
        duration_ms: u32,
        now_unix_ms: i64,
        error: Option<String>,
    ) -> Measurement {
        let epochs = self.epochs();
        let w = self
            .analyzer
            .close_window(duration_ms.div_ceil(1000).max(1), now_unix_ms);
        Measurement {
            connect_ms: Some(connect_ms),
            first_frame_ms: self.first_frame_ms,
            frames: w.frames,
            bytes: w.bytes,
            crc_errors: w.crc_errors,
            epochs,
            latency_ms_avg: w.latency_ms_avg,
            latency_ms_max: w.latency_ms_max,
            sats: w.sats,
            has_1005: w.has_1005,
            station_id: w.position.map(|p| p.station_id as i32),
            position: w.position.map(|p| [p.x, p.y, p.z]),
            duration_ms,
            error,
        }
    }
}

/// Un cycle de mesure : connexion (délai borné), GGA éventuelle, lecture bornée.
pub async fn measure(
    ep: &ntrip::Endpoint,
    mountpoint: &str,
    gga: Option<&str>,
    s: &Settings,
) -> Measurement {
    use gnss_codec::time::now_unix_ms;
    use tokio::time::Instant;
    let t0 = Instant::now();
    let connect = ntrip::Client::connect(ep, mountpoint, ntrip::Version::V2, gga);
    let mut client = match tokio::time::timeout(s.connect_timeout, connect).await {
        Err(_) => {
            return Measurement::failed(format!(
                "pas de réponse du caster en {} s",
                s.connect_timeout.as_secs_f64()
            ))
        }
        // Le message de `ntrip` dit déjà ce qui a échoué (connexion, statut, point de montage).
        Ok(Err(e)) => return Measurement::failed(e.to_string()),
        Ok(Ok(c)) => c,
    };
    let connect_ms = t0.elapsed().as_millis().min(u32::MAX as u128) as u32;
    let t1 = Instant::now();
    let elapsed = |t: Instant| t.elapsed().as_millis().min(u32::MAX as u128) as u32;
    let deadline = t1 + s.measure;
    let mut col = Collector::new(mountpoint);
    let mut buf = vec![0u8; 16 * 1024];
    let mut error = None;
    loop {
        match tokio::time::timeout_at(deadline, client.read(&mut buf)).await {
            // Fin de la durée de lecture.
            Err(_) => break,
            Ok(Ok(0)) => {
                error = Some("le caster a fermé le flux".to_string());
                break;
            }
            Ok(Ok(n)) => {
                col.push(&buf[..n], elapsed(t1), now_unix_ms());
                if col.enough(s) {
                    break;
                }
            }
            Ok(Err(e)) => {
                error = Some(format!("flux interrompu : {e}"));
                break;
            }
        }
    }
    col.finish(connect_ms, elapsed(t1), now_unix_ms(), error)
}

/// État du service rendu.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum State {
    Ok,
    Degraded,
    Down,
}

impl State {
    /// Valeur stockée et servie par l'API.
    pub fn as_str(self) -> &'static str {
        match self {
            State::Ok => "ok",
            State::Degraded => "degraded",
            State::Down => "down",
        }
    }

    /// Libellé des messages d'alerte.
    pub fn label(self) -> &'static str {
        match self {
            State::Ok => "rétabli",
            State::Degraded => "dégradé",
            State::Down => "en panne",
        }
    }
}

/// Classement d'un cycle, avec ses motifs en clair.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Verdict {
    pub state: State,
    pub reasons: Vec<String>,
}

/// Classe un cycle. En panne : pas de connexion, ou aucune trame RTCM valide. Dégradé : un rover
/// reçoit quelque chose, mais pas de quoi travailler correctement.
pub fn classify(m: &Measurement, s: &Settings) -> Verdict {
    if m.connect_ms.is_none() {
        return Verdict {
            state: State::Down,
            reasons: vec![m
                .error
                .clone()
                .unwrap_or_else(|| "connexion impossible".into())],
        };
    }
    if m.frames == 0 {
        let mut reasons = vec![format!(
            "aucune trame RTCM valide en {:.0} s",
            (m.duration_ms as f64 / 1000.0).round()
        )];
        reasons.extend(m.error.clone());
        return Verdict {
            state: State::Down,
            reasons,
        };
    }
    let mut reasons = Vec::new();
    if let Some(e) = &m.error {
        reasons.push(format!("{e} après {:.0} s", m.duration_ms as f64 / 1000.0));
    }
    if m.epochs == 0 {
        reasons.push("aucune observation (messages MSM) reçue".into());
    } else {
        let sats = m.total_sats();
        if sats < s.min_sats {
            reasons.push(format!(
                "{sats} satellites seulement (moins de {})",
                s.min_sats
            ));
        }
    }
    if !m.has_1005 {
        reasons.push("position de la base (1005/1006) non reçue".into());
    }
    if let Some(f) = m.first_frame_ms.filter(|f| *f > s.first_frame_warn_ms) {
        reasons.push(format!(
            "première trame après {f} ms (plus de {} ms)",
            s.first_frame_warn_ms
        ));
    }
    if let Some(l) = m.latency_ms_avg.filter(|l| *l > s.latency_warn_ms) {
        reasons.push(format!(
            "corrections vieilles de {l:.0} ms en moyenne (plus de {:.0} ms)",
            s.latency_warn_ms
        ));
    }
    let crc_ratio = m.crc_errors as f64 / (m.frames + m.crc_errors) as f64;
    if crc_ratio > s.crc_ratio_warn {
        reasons.push(format!(
            "{:.1} % de trames rejetées (CRC)",
            crc_ratio * 100.0
        ));
    }
    Verdict {
        state: if reasons.is_empty() {
            State::Ok
        } else {
            State::Degraded
        },
        reasons,
    }
}

/// Ce que l'alerte doit devenir après un cycle.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AlertAction {
    None,
    /// Ouvrir l'alerte, au niveau de cet état (dégradé : avertissement ; en panne : critique).
    Raise(State),
    /// Alerte ouverte pour un service dégradé, désormais en panne : la relever en critique.
    Escalate,
    Resolve,
}

/// Hystérésis de l'alerte d'un rover de contrôle.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Hysteresis {
    /// Cycles non satisfaisants d'affilée (dégradés ou en panne).
    pub failures: u32,
    /// Cycles en panne d'affilée.
    pub downs: u32,
    /// Cycles satisfaisants d'affilée.
    pub successes: u32,
    pub open: bool,
    /// L'alerte ouverte l'est au niveau critique.
    pub open_critical: bool,
}

impl Hysteresis {
    /// Reprise après un redémarrage : une alerte déjà ouverte attend ses cycles bons pour se
    /// refermer. Son niveau n'est pas relu : une panne confirmée la relève de nouveau, sans effet
    /// si elle est déjà critique.
    pub fn resumed(open: bool) -> Self {
        Self {
            open,
            ..Default::default()
        }
    }

    /// Prend en compte un cycle et dit quoi faire de l'alerte.
    pub fn observe(&mut self, state: State, s: &Settings) -> AlertAction {
        if state == State::Ok {
            self.successes += 1;
            self.failures = 0;
            self.downs = 0;
            if self.open && self.successes >= s.resolve_after {
                self.open = false;
                self.open_critical = false;
                return AlertAction::Resolve;
            }
            return AlertAction::None;
        }
        self.successes = 0;
        self.failures += 1;
        self.downs = if state == State::Down {
            self.downs + 1
        } else {
            0
        };
        let down_confirmed = self.downs >= s.raise_after;
        if !self.open {
            if self.failures >= s.raise_after {
                self.open = true;
                // Des cycles dégradés et en panne mêlés : dégradé tant que la panne n'est pas confirmée.
                self.open_critical = down_confirmed;
                return AlertAction::Raise(if down_confirmed {
                    State::Down
                } else {
                    State::Degraded
                });
            }
        } else if down_confirmed && !self.open_critical {
            self.open_critical = true;
            return AlertAction::Escalate;
        }
        AlertAction::None
    }
}

/// Clé de l'alerte d'un rover de contrôle.
pub fn alert_key(name: &str) -> String {
    format!("service:probe:{name}")
}

/// Message de l'alerte, en français simple.
pub fn alert_message(
    state: State,
    mountpoint: &str,
    v: &Verdict,
    route: &Route,
    via_public: bool,
) -> String {
    let why = if v.reasons.is_empty() {
        "cycles précédents insatisfaisants".to_string()
    } else {
        v.reasons.join(" ; ")
    };
    let path = if route.public {
        format!("mesuré par l'adresse publique {}", route.label())
    } else if via_public {
        format!(
            "mesuré par le caster interne {} : adresse publique non configurée, chemin public non essayé",
            route.label()
        )
    } else {
        format!("mesuré par le caster interne {}", route.label())
    };
    format!(
        "le service rendu aux rovers sur {mountpoint} est {} : {why} ({path})",
        state.label()
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_codec::bits::BitWriter;
    use gnss_codec::encode_frame;
    use gnss_codec::station::{encode_1005, StationPosition};
    use gnss_codec::time::{gps_tow_ms, now_unix_ms};
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    use tokio::net::TcpListener;

    /// En-tête MSM minimal (comme les essais de `qc`) : type, époque, satellites, signaux.
    fn msm(msg_type: u16, epoch: u32, sats: &[u8], sigs: &[u8]) -> Vec<u8> {
        let mut w = BitWriter::new();
        w.u(msg_type as u64, 12);
        w.u(1, 12);
        w.u(epoch as u64, 30);
        w.u(0, 1 + 3 + 7 + 2 + 2 + 1 + 3);
        let mut sm = 0u64;
        for &s in sats {
            sm |= 1u64 << (64 - s as u32);
        }
        let mut gm = 0u64;
        for &s in sigs {
            gm |= 1u64 << (32 - s as u32);
        }
        w.u(sm, 64);
        w.u(gm, 32);
        let n = sats.len() * sigs.len();
        w.u((1u64 << n) - 1, n);
        encode_frame(&w.into_bytes())
    }

    fn base_1005() -> Vec<u8> {
        encode_frame(&encode_1005(&StationPosition {
            msg_type: 1005,
            station_id: 42,
            gps: true,
            x: 4_627_851.765_2,
            y: 119_640.071_1,
            z: 4_372_993.526_3,
            ..Default::default()
        }))
    }

    const SATS: [u8; 10] = [1, 3, 5, 7, 9, 11, 13, 15, 17, 19];

    /// Flux d'un rover bien servi : la 1005 puis `n` époques GPS finissant à `now`, espacées de `step_ms`.
    fn good_stream(now: i64, n: u32, step_ms: i64) -> Vec<u8> {
        let mut out = base_1005();
        for i in 0..n as i64 {
            let tow = gps_tow_ms(now - (n as i64 - 1 - i) * step_ms) as u32;
            out.extend(msm(1074, tow, &SATS, &[2, 15]));
        }
        out
    }

    fn fast() -> Settings {
        Settings {
            connect_timeout: Duration::from_millis(400),
            measure: Duration::from_millis(600),
            enough_epochs: 5,
            ..Default::default()
        }
    }

    fn good() -> Measurement {
        Measurement {
            connect_ms: Some(40),
            first_frame_ms: Some(300),
            frames: 60,
            bytes: 9_000,
            epochs: 10,
            latency_ms_avg: Some(350.0),
            latency_ms_max: Some(600.0),
            sats: BTreeMap::from([("G".to_string(), 9), ("E".to_string(), 8)]),
            has_1005: true,
            station_id: Some(42),
            duration_ms: 10_000,
            ..Default::default()
        }
    }

    #[test]
    fn mesure_calculee_depuis_un_flux_d_octets() {
        let now: i64 = 1_793_437_200_000;
        let mut c = Collector::new("NEAR");
        let stream = good_stream(now, 5, 1_000);
        // Flux coupé en deux lectures : la première trame complète n'arrive qu'à la seconde.
        let (a, b) = stream.split_at(10);
        c.push(a, 120, now);
        assert!(!c.enough(&fast()));
        c.push(b, 480, now);
        assert!(c.enough(&fast()));
        let m = c.finish(35, 900, now, None);
        assert_eq!(m.connect_ms, Some(35));
        assert_eq!(m.first_frame_ms, Some(480));
        assert_eq!(m.frames, 6);
        assert_eq!(m.bytes, stream.len() as u64);
        assert_eq!(m.epochs, 5);
        assert_eq!(m.crc_errors, 0);
        assert_eq!(m.sats.get("G"), Some(&10));
        assert!(m.has_1005);
        assert_eq!(m.station_id, Some(42));
        assert!(m.position.is_some());
        // Époques à 0, 1, 2, 3 et 4 s avant la réception : 2 s d'âge moyen, 4 s au plus.
        assert!((m.latency_ms_avg.unwrap() - 2_000.0).abs() < 1.0);
        assert!((m.latency_ms_max.unwrap() - 4_000.0).abs() < 1.0);
    }

    #[test]
    fn mesure_compte_les_trames_corrompues() {
        let now: i64 = 1_793_437_200_000;
        let mut c = Collector::new("NEAR");
        let mut stream = good_stream(now, 3, 1_000);
        let mut bad = msm(1074, gps_tow_ms(now) as u32 + 1_000, &SATS, &[2]);
        let k = bad.len() - 1;
        bad[k] ^= 0xFF;
        stream.extend(bad);
        stream.extend(msm(1074, gps_tow_ms(now) as u32 + 2_000, &SATS, &[2]));
        c.push(&stream, 10, now);
        let m = c.finish(1, 500, now, None);
        assert_eq!(m.crc_errors, 1);
        assert_eq!(m.epochs, 4);
        // 1 rejet sur 6 : au-delà de 1 %.
        let v = classify(&m, &Settings::default());
        assert_eq!(v.state, State::Degraded);
        assert!(v.reasons.iter().any(|r| r.contains("CRC")), "{v:?}");
    }

    #[test]
    fn classement_ok_degrade_en_panne() {
        let s = Settings::default();
        assert_eq!(
            classify(&good(), &s),
            Verdict {
                state: State::Ok,
                reasons: vec![]
            }
        );
        // En panne : pas de connexion, ou connexion sans aucune trame.
        let v = classify(&Measurement::failed("connexion impossible : refusée"), &s);
        assert_eq!(v.state, State::Down);
        assert_eq!(v.reasons, vec!["connexion impossible : refusée"]);
        let silent = Measurement {
            connect_ms: Some(30),
            duration_ms: 20_000,
            ..Default::default()
        };
        let v = classify(&silent, &s);
        assert_eq!(v.state, State::Down);
        assert_eq!(v.reasons, vec!["aucune trame RTCM valide en 20 s"]);
        // Dégradé : chaque seuil, un par un.
        let cases: Vec<(Measurement, &str)> = vec![
            (
                Measurement {
                    latency_ms_avg: Some(2_500.0),
                    ..good()
                },
                "vieilles de 2500 ms",
            ),
            (
                Measurement {
                    first_frame_ms: Some(6_000),
                    ..good()
                },
                "première trame après 6000 ms",
            ),
            (
                Measurement {
                    sats: BTreeMap::from([("G".to_string(), 5)]),
                    ..good()
                },
                "5 satellites seulement",
            ),
            (
                Measurement {
                    has_1005: false,
                    ..good()
                },
                "1005/1006",
            ),
            (
                Measurement {
                    epochs: 0,
                    sats: BTreeMap::new(),
                    ..good()
                },
                "aucune observation",
            ),
            (
                Measurement {
                    crc_errors: 3,
                    ..good()
                },
                "CRC",
            ),
            (
                Measurement {
                    error: Some("le caster a fermé le flux".into()),
                    duration_ms: 4_000,
                    ..good()
                },
                "le caster a fermé le flux après 4 s",
            ),
        ];
        for (m, expected) in cases {
            let v = classify(&m, &s);
            assert_eq!(v.state, State::Degraded, "{expected}");
            assert_eq!(v.reasons.len(), 1, "{v:?}");
            assert!(v.reasons[0].contains(expected), "{v:?}");
        }
        // Pile au seuil : encore bon.
        let edge = Measurement {
            latency_ms_avg: Some(2_000.0),
            first_frame_ms: Some(5_000),
            sats: BTreeMap::from([("G".to_string(), 8)]),
            ..good()
        };
        assert_eq!(classify(&edge, &s).state, State::Ok);
    }

    #[test]
    fn hysteresis_un_cycle_perdu_n_alerte_pas() {
        let s = Settings::default();
        let mut h = Hysteresis::default();
        // Deux pannes puis un bon cycle : rien.
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::None);
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        // Troisième panne d'affilée : alerte critique, une seule fois.
        assert_eq!(h.observe(State::Down, &s), AlertAction::Raise(State::Down));
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        // Un seul bon cycle ne referme pas ; une rechute remet le compte à zéro.
        assert_eq!(h.observe(State::Ok, &s), AlertAction::None);
        assert_eq!(h.observe(State::Degraded, &s), AlertAction::None);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::None);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::Resolve);
        assert!(!h.open);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::None);
    }

    #[test]
    fn hysteresis_degrade_puis_panne_releve_l_alerte() {
        let s = Settings::default();
        let mut h = Hysteresis::default();
        assert_eq!(h.observe(State::Degraded, &s), AlertAction::None);
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        // Trois cycles mauvais, mais une seule panne à la suite : avertissement.
        assert_eq!(
            h.observe(State::Degraded, &s),
            AlertAction::Raise(State::Degraded)
        );
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        // Panne confirmée : relevée en critique, une seule fois.
        assert_eq!(h.observe(State::Down, &s), AlertAction::Escalate);
        assert_eq!(h.observe(State::Down, &s), AlertAction::None);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::None);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::Resolve);
    }

    #[test]
    fn hysteresis_reprise_avec_alerte_ouverte() {
        let s = Settings::default();
        let mut h = Hysteresis::resumed(true);
        // Pas de seconde ouverture ; deux bons cycles referment.
        assert_eq!(h.observe(State::Degraded, &s), AlertAction::None);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::None);
        assert_eq!(h.observe(State::Ok, &s), AlertAction::Resolve);
        // Seuils réglables.
        let strict = Settings {
            raise_after: 1,
            resolve_after: 1,
            ..Default::default()
        };
        let mut h = Hysteresis::default();
        assert_eq!(
            h.observe(State::Down, &strict),
            AlertAction::Raise(State::Down)
        );
        assert_eq!(h.observe(State::Ok, &strict), AlertAction::Resolve);
    }

    #[test]
    fn reglages_par_defaut_bornes_et_refus() {
        assert_eq!(
            Settings::from_lookup(|_| None).unwrap(),
            Settings::default()
        );
        let env = |k: &str| match k {
            "SERVICE_PROBE_MEASURE_S" => Some("5".to_string()),
            "SERVICE_PROBE_CONNECT_TIMEOUT_S" => Some("900".to_string()),
            "SERVICE_PROBE_RAISE_AFTER" => Some("0".to_string()),
            "SERVICE_PROBE_TLS" => Some("ON".to_string()),
            "SERVICE_PROBE_USER" => Some("controle".to_string()),
            "SERVICE_PROBE_PASSWORD" => Some("  ".to_string()),
            _ => None,
        };
        let s = Settings::from_lookup(env).unwrap();
        assert_eq!(s.measure, Duration::from_secs(5));
        // Hors bornes : ramené dans les bornes (la connexion NTRIP abandonne de toute façon à 25 s).
        assert_eq!(s.connect_timeout, Duration::from_secs(25));
        assert_eq!(s.raise_after, 1);
        assert_eq!(s.tls, TlsMode::On);
        assert_eq!(s.user.as_deref(), Some("controle"));
        assert_eq!(s.password, None);
        assert!(
            Settings::from_lookup(|k| (k == "SERVICE_PROBE_MIN_SATS").then(|| "huit".into()))
                .is_err()
        );
        assert!(
            Settings::from_lookup(|k| (k == "SERVICE_PROBE_TLS").then(|| "peut-être".into()))
                .is_err()
        );
    }

    fn config(public_url: Option<&str>, host: Option<&str>, port: Option<u16>) -> Config {
        let env = [
            ("JWT_SECRET", "0123456789abcdef0123456789abcdef"),
            ("DATABASE_URL", "postgres://x:y@127.0.0.1/none"),
            ("MAPI_PASSWORD", "x"),
        ];
        // `Config::from_env` lit l'environnement du processus : ces trois variables y sont posées
        // à l'identique par tous les essais qui en ont besoin, les autres sont écrasées ensuite.
        for (k, v) in env {
            if std::env::var(k).is_err() {
                std::env::set_var(k, v);
            }
        }
        let mut cfg = Config::from_env().unwrap();
        cfg.caster_host = "caster".into();
        cfg.caster_port = 2101;
        cfg.public_url = public_url.map(str::to_string);
        cfg.public_caster_host = host.map(str::to_string);
        cfg.public_caster_port = port;
        cfg
    }

    #[test]
    fn chemin_public_si_configure_sinon_interne() {
        let s = Settings::default();
        // Rien de public : caster interne, et le résultat le dit.
        let r = route(&config(None, None, None), true, &s);
        assert!(!r.public);
        assert_eq!(r.label(), "caster:2101");
        // Hôte tiré de l'adresse publique du hub ; port public du caster par défaut.
        let r = route(
            &config(Some("https://hub.exemple.fr:8443/x"), None, None),
            true,
            &s,
        );
        assert!(r.public);
        assert_eq!(r.label(), "hub.exemple.fr:2101");
        assert!(!r.endpoint.tls);
        // Hôte et port du caster public : TLS déduit du port 443.
        let cfg = config(
            Some("https://hub.exemple.fr"),
            Some("caster.exemple.fr"),
            Some(443),
        );
        let r = route(&cfg, true, &s);
        assert!(r.public && r.endpoint.tls);
        assert_eq!(r.label(), "caster.exemple.fr:443 (TLS)");
        // Sonde réglée sur le chemin interne : jamais l'adresse publique.
        let r = route(&cfg, false, &s);
        assert!(!r.public);
        assert_eq!(r.endpoint.host, "caster");
        // TLS forcé ou interdit, identifiants.
        let forced = Settings {
            tls: TlsMode::Off,
            user: Some("controle".into()),
            password: Some("secret".into()),
            ..Default::default()
        };
        let r = route(&cfg, true, &forced);
        assert!(!r.endpoint.tls);
        assert_eq!(r.endpoint.user.as_deref(), Some("controle"));
        assert_eq!(
            public_host(&config(Some("http://[2001:db8::1]:8080"), None, None)).as_deref(),
            Some("2001:db8::1")
        );
        assert_eq!(
            public_host(&config(Some("pas une adresse"), None, None)),
            None
        );
    }

    /// La session d'un rover de contrôle, public ou interne, porte l'agent interne du hub : le
    /// poller la range dans le genre `hub`, qui n'entre ni dans les statistiques des rovers ni
    /// dans leur suivi (seul endroit où `gga_points` est écrit).
    #[test]
    fn session_de_controle_exclue_des_rovers_et_des_traces_gga() {
        let cfg = config(None, Some("caster.exemple.fr"), Some(443));
        for via_public in [true, false] {
            let r = route(&cfg, via_public, &Settings::default());
            let agent = r.endpoint.agent.as_deref();
            assert_eq!(agent, Some(ntrip::INTERNAL_USER_AGENT));
            assert_eq!(
                crate::poller::session_kind("client", agent, Some("NEAR")),
                "hub"
            );
        }
        // Un vrai rover reste un client, suivi comme tel.
        assert_eq!(
            crate::poller::session_kind("client", Some("NTRIP u-blox"), Some("NEAR")),
            "client"
        );
    }

    #[test]
    fn message_d_alerte_en_clair() {
        let cfg = config(None, Some("caster.exemple.fr"), Some(443));
        let v = Verdict {
            state: State::Degraded,
            reasons: vec!["5 satellites seulement (moins de 8)".into()],
        };
        let r = route(&cfg, true, &Settings::default());
        assert_eq!(
            alert_message(State::Degraded, "NEAR", &v, &r, true),
            "le service rendu aux rovers sur NEAR est dégradé : 5 satellites seulement (moins de 8) (mesuré par l'adresse publique caster.exemple.fr:443 (TLS))"
        );
        let r = route(&config(None, None, None), true, &Settings::default());
        let m = alert_message(State::Down, "NEAR", &v, &r, true);
        assert!(m.starts_with("le service rendu aux rovers sur NEAR est en panne : "));
        assert!(m.contains("chemin public non essayé"), "{m}");
        assert_eq!(alert_key("lyon"), "service:probe:lyon");
    }

    #[test]
    fn gga_de_la_position_annoncee() {
        let t = horodate::Horodate::parse_from_rfc3339("2026-11-10T12:34:56Z").unwrap();
        let g = gga(45.75, 4.85, 180.0, t);
        assert!(
            g.starts_with("$GPGGA,123456") || g.starts_with("$GNGGA,123456"),
            "{g}"
        );
        assert!(g.contains(",N,") && g.contains(",E,"), "{g}");
    }

    /// Faux caster NTRIP d'une connexion : lit la requête, puis `serve` décide de la suite. Rend
    /// le port et la requête reçue.
    async fn fake_caster<F, Fut>(serve: F) -> (u16, tokio::task::JoinHandle<String>)
    where
        F: FnOnce(tokio::net::TcpStream) -> Fut + Send + 'static,
        Fut: std::future::Future<Output = ()> + Send,
    {
        let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let port = l.local_addr().unwrap().port();
        let h = tokio::spawn(async move {
            let (mut s, _) = l.accept().await.unwrap();
            let mut head = Vec::new();
            let mut b = [0u8; 1];
            while !head.ends_with(b"\r\n\r\n") {
                if s.read(&mut b).await.unwrap_or(0) == 0 {
                    break;
                }
                head.push(b[0]);
            }
            serve(s).await;
            String::from_utf8_lossy(&head).into_owned()
        });
        (port, h)
    }

    const OK_HEAD: &[u8] = b"HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\n\r\n";

    #[tokio::test]
    async fn cycle_flux_normal_ok() {
        let (port, h) = fake_caster(|mut s| async move {
            s.write_all(OK_HEAD).await.unwrap();
            s.write_all(&good_stream(now_unix_ms(), 6, 100))
                .await
                .unwrap();
            s.flush().await.unwrap();
            // La connexion reste ouverte : c'est le rover de contrôle qui s'en va.
            let mut rest = Vec::new();
            let _ = s.read_to_end(&mut rest).await;
        })
        .await;
        let s = fast();
        let ep = ntrip::Endpoint::new("127.0.0.1", port).internal();
        let t = horodate::Horodate::now();
        let g = gga(45.75, 4.85, 180.0, t);
        let started = std::time::Instant::now();
        let m = measure(&ep, "NEAR", Some(&g), &s).await;
        // Assez d'époques et la 1005 : le cycle s'arrête avant la fin de la durée de lecture.
        assert!(started.elapsed() < s.measure, "{:?}", started.elapsed());
        assert_eq!(m.error, None);
        assert!(m.connect_ms.is_some() && m.first_frame_ms.is_some());
        assert_eq!((m.frames, m.epochs, m.crc_errors), (7, 6, 0));
        assert!(m.has_1005);
        assert_eq!(m.station_id, Some(42));
        assert_eq!(m.total_sats(), 10);
        assert!(m.latency_ms_avg.unwrap() < 1_500.0, "{m:?}");
        assert_eq!(
            classify(&m, &s),
            Verdict {
                state: State::Ok,
                reasons: vec![]
            }
        );
        // Requête d'un rover : point de montage, agent interne du hub, position annoncée.
        let head = h.await.unwrap();
        assert!(head.starts_with("GET /NEAR HTTP/1.1\r\n"), "{head}");
        assert!(
            head.contains("User-Agent: NTRIP RtkcHub-internal/"),
            "{head}"
        );
        assert!(
            head.contains(&format!("Ntrip-GGA: {}", g.trim_end())),
            "{head}"
        );
    }

    #[tokio::test]
    async fn cycle_caster_muet_apres_l_en_tete_en_panne() {
        let (port, _h) = fake_caster(|mut s| async move {
            s.write_all(OK_HEAD).await.unwrap();
            s.flush().await.unwrap();
            tokio::time::sleep(Duration::from_secs(5)).await;
        })
        .await;
        let s = fast();
        let ep = ntrip::Endpoint::new("127.0.0.1", port).internal();
        let started = std::time::Instant::now();
        let m = measure(&ep, "NEAR", None, &s).await;
        assert!(started.elapsed() >= s.measure);
        assert!(started.elapsed() < Duration::from_secs(3));
        assert!(m.connect_ms.is_some());
        assert_eq!((m.frames, m.first_frame_ms), (0, None));
        let v = classify(&m, &s);
        assert_eq!(v.state, State::Down);
        assert!(
            v.reasons[0].starts_with("aucune trame RTCM valide"),
            "{v:?}"
        );
    }

    #[tokio::test]
    async fn cycle_caster_qui_accepte_sans_repondre_en_panne() {
        let (port, _h) = fake_caster(|s| async move {
            // Connexion gardée ouverte, sans un octet de réponse.
            tokio::time::sleep(Duration::from_secs(5)).await;
            drop(s);
        })
        .await;
        let s = fast();
        let ep = ntrip::Endpoint::new("127.0.0.1", port).internal();
        let started = std::time::Instant::now();
        let m = measure(&ep, "NEAR", None, &s).await;
        assert!(started.elapsed() >= s.connect_timeout);
        assert!(started.elapsed() < Duration::from_secs(3));
        assert_eq!(m.connect_ms, None);
        let v = classify(&m, &s);
        assert_eq!(v.state, State::Down);
        assert_eq!(v.reasons, vec!["pas de réponse du caster en 0.4 s"]);
    }

    #[tokio::test]
    async fn cycle_connexion_refusee_en_panne() {
        // Port libéré juste avant : plus personne n'écoute.
        let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let port = l.local_addr().unwrap().port();
        drop(l);
        let s = fast();
        let ep = ntrip::Endpoint::new("127.0.0.1", port).internal();
        let m = measure(&ep, "NEAR", None, &s).await;
        assert_eq!(m.connect_ms, None);
        let v = classify(&m, &s);
        assert_eq!(v.state, State::Down);
        assert!(v.reasons[0].starts_with("connexion impossible"), "{v:?}");
    }

    #[tokio::test]
    async fn cycle_point_de_montage_refuse_en_panne() {
        let (port, _h) = fake_caster(|mut s| async move {
            s.write_all(b"HTTP/1.1 401 Unauthorized\r\n\r\n")
                .await
                .unwrap();
        })
        .await;
        let ep = ntrip::Endpoint::new("127.0.0.1", port).internal();
        let m = measure(&ep, "NEAR", None, &fast()).await;
        assert_eq!(classify(&m, &fast()).state, State::Down);
    }

    #[tokio::test]
    async fn cycle_flux_coupe_par_le_caster_degrade() {
        let (port, _h) = fake_caster(|mut s| async move {
            s.write_all(OK_HEAD).await.unwrap();
            // Deux époques et la 1005, puis le caster raccroche.
            s.write_all(&good_stream(now_unix_ms(), 2, 100))
                .await
                .unwrap();
            s.shutdown().await.unwrap();
        })
        .await;
        let s = fast();
        let ep = ntrip::Endpoint::new("127.0.0.1", port).internal();
        let m = measure(&ep, "NEAR", None, &s).await;
        assert_eq!(m.epochs, 2);
        let v = classify(&m, &s);
        assert_eq!(v.state, State::Degraded);
        assert!(v.reasons[0].contains("le caster a fermé le flux"), "{v:?}");
    }
}
