//! MAVLink pour les drones (ArduPilot, PX4) : `rtkc-rover` en compagnon (ordinateur de bord)
//! ou à la station sol pousse les corrections RTCM au pilote automatique en `GPS_RTCM_DATA` et lit
//! sa position (`GPS_RAW_INT`) pour la GGA envoyée au caster et pour les sorties NMEA.
//!
//! Juste ce qu'il faut du protocole, écrit d'après la spécification publique
//! (https://mavlink.io/en/guide/serialization.html) : tramage v2 (et lecture du v1), somme de
//! contrôle X.25 avec `CRC_EXTRA` par message — vérifiée dans les essais en recalculant les
//! `CRC_EXTRA` des messages utilisés depuis leur définition — et quatre messages :
//! `HEARTBEAT` (0), `GPS_RAW_INT` (24), `COMMAND_LONG` (76, pour `MAV_CMD_SET_MESSAGE_INTERVAL`)
//! et `GPS_RTCM_DATA` (233). Aucune dépendance.
//!
//! Le cœur n'envoie que des corrections et des demandes de cadence : jamais une commande de vol.

use std::fmt::Write as _;

pub const MSG_HEARTBEAT: u32 = 0;
pub const MSG_GPS_RAW_INT: u32 = 24;
pub const MSG_GLOBAL_POSITION_INT: u32 = 33;
pub const MSG_COMMAND_LONG: u32 = 76;
pub const MSG_GPS2_RAW: u32 = 124;
pub const MSG_GPS_RTCM_DATA: u32 = 233;

/// `CRC_EXTRA` des messages (spécification MAVLink, common.xml).
pub fn crc_extra(msg_id: u32) -> Option<u8> {
    Some(match msg_id {
        MSG_HEARTBEAT => 50,
        MSG_GPS_RAW_INT => 24,
        MSG_GLOBAL_POSITION_INT => 104,
        MSG_COMMAND_LONG => 152,
        MSG_GPS2_RAW => 87,
        MSG_GPS_RTCM_DATA => 35,
        _ => return None,
    })
}

/// Charge utile maximale d'un `GPS_RTCM_DATA`.
pub const RTCM_CHUNK: usize = 180;
/// Identifiant de système par défaut du compagnon (celui d'une station sol : accepté partout).
pub const DEFAULT_SYSTEM_ID: u8 = 255;
/// `MAV_COMP_ID_ONBOARD_COMPUTER`.
pub const DEFAULT_COMPONENT_ID: u8 = 191;
const MAV_TYPE_ONBOARD_CONTROLLER: u8 = 18;
const MAV_AUTOPILOT_INVALID: u8 = 8;
const MAV_STATE_ACTIVE: u8 = 4;
const MAV_CMD_SET_MESSAGE_INTERVAL: u16 = 511;

// ---------------------------------------------------------------------------------------------
// Somme de contrôle X.25 (CRC-16/MCRF4XX), telle que MAVLink l'accumule.

pub fn x25_accumulate(crc: u16, b: u8) -> u16 {
    let mut tmp = b ^ (crc & 0xff) as u8;
    tmp ^= tmp << 4;
    (crc >> 8) ^ ((tmp as u16) << 8) ^ ((tmp as u16) << 3) ^ ((tmp as u16) >> 4)
}

pub fn x25(data: &[u8]) -> u16 {
    data.iter().fold(0xffff, |c, &b| x25_accumulate(c, b))
}

// ---------------------------------------------------------------------------------------------
// Tramage

/// Trame reçue, v1 ou v2.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Frame {
    pub seq: u8,
    pub system_id: u8,
    pub component_id: u8,
    pub msg_id: u32,
    pub payload: Vec<u8>,
}

/// Encode une trame MAVLink 2 (les zéros de fin de la charge utile sont retirés, comme le veut
/// le protocole ; au moins un octet reste).
pub fn encode(seq: u8, system_id: u8, component_id: u8, msg_id: u32, payload: &[u8]) -> Vec<u8> {
    let extra = crc_extra(msg_id).expect("message connu");
    let mut end = payload.len();
    while end > 1 && payload[end - 1] == 0 {
        end -= 1;
    }
    let body = &payload[..end];
    let mut out = Vec::with_capacity(12 + body.len());
    out.push(0xfd);
    out.push(body.len() as u8);
    out.push(0); // incompat_flags
    out.push(0); // compat_flags
    out.push(seq);
    out.push(system_id);
    out.push(component_id);
    out.extend_from_slice(&msg_id.to_le_bytes()[..3]);
    out.extend_from_slice(body);
    let crc = x25_accumulate(x25(&out[1..]), extra);
    out.extend_from_slice(&crc.to_le_bytes());
    out
}

/// Décodeur incrémental : accepte v1 (`0xfe`) et v2 (`0xfd`), ignore le bruit et les trames dont
/// la somme de contrôle est fausse ou dont le message est inconnu (impossible à vérifier).
#[derive(Debug, Default)]
pub struct Parser {
    buf: Vec<u8>,
    pub frames: u64,
    pub bad_crc: u64,
    pub unknown: u64,
    pub dropped_bytes: u64,
}

impl Parser {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn push(&mut self, data: &[u8]) -> Vec<Frame> {
        self.buf.extend_from_slice(data);
        let mut out = Vec::new();
        loop {
            // Synchronisation sur un octet de début.
            let Some(start) = self.buf.iter().position(|&b| b == 0xfd || b == 0xfe) else {
                self.dropped_bytes += self.buf.len() as u64;
                self.buf.clear();
                return out;
            };
            if start > 0 {
                self.dropped_bytes += start as u64;
                self.buf.drain(..start);
            }
            let v2 = self.buf[0] == 0xfd;
            let head = if v2 { 10 } else { 6 };
            if self.buf.len() < head {
                return out;
            }
            let len = self.buf[1] as usize;
            let signed = v2 && self.buf[2] & 0x01 != 0;
            let total = head + len + 2 + if signed { 13 } else { 0 };
            if self.buf.len() < total {
                // Une trame v1 ne dépasse pas 263 octets, une v2 280 : au-delà, c'est du bruit.
                if total > 280 {
                    self.buf.drain(..1);
                    self.dropped_bytes += 1;
                    continue;
                }
                return out;
            }
            let (seq, sys, comp, msg_id) = if v2 {
                (
                    self.buf[4],
                    self.buf[5],
                    self.buf[6],
                    u32::from_le_bytes([self.buf[7], self.buf[8], self.buf[9], 0]),
                )
            } else {
                (self.buf[2], self.buf[3], self.buf[4], self.buf[5] as u32)
            };
            let crc_at = head + len;
            let got = u16::from_le_bytes([self.buf[crc_at], self.buf[crc_at + 1]]);
            match crc_extra(msg_id) {
                None => {
                    // Message inconnu : la somme ne peut pas être vérifiée. La trame est tenue
                    // pour vraie si une autre commence juste après (drapeaux sains, début de
                    // trame suivant) ; sinon c'est un faux début, avancé d'un octet.
                    let flags_ok = !v2 || self.buf[2] <= 1;
                    let next_ok = self.buf.get(total).is_none_or(|b| *b == 0xfd || *b == 0xfe);
                    if flags_ok && next_ok && self.buf.len() > total {
                        self.unknown += 1;
                        self.buf.drain(..total);
                    } else if self.buf.len() <= total && flags_ok {
                        // Rien après : on ne peut pas trancher avant la suite du flux.
                        return out;
                    } else {
                        self.dropped_bytes += 1;
                        self.buf.drain(..1);
                    }
                }
                Some(extra) => {
                    let want = x25_accumulate(x25(&self.buf[1..crc_at]), extra);
                    if want != got {
                        self.bad_crc += 1;
                        self.buf.drain(..1);
                        continue;
                    }
                    let payload = self.buf[head..crc_at].to_vec();
                    self.buf.drain(..total);
                    self.frames += 1;
                    out.push(Frame {
                        seq,
                        system_id: sys,
                        component_id: comp,
                        msg_id,
                        payload,
                    });
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Messages émis

/// Numéros de séquence des trames émises.
#[derive(Debug, Default)]
pub struct Sender {
    seq: u8,
    rtcm_seq: u8,
    pub system_id: u8,
    pub component_id: u8,
}

impl Sender {
    pub fn new(system_id: u8, component_id: u8) -> Self {
        Sender {
            seq: 0,
            rtcm_seq: 0,
            system_id,
            component_id,
        }
    }

    fn frame(&mut self, msg_id: u32, payload: &[u8]) -> Vec<u8> {
        let f = encode(self.seq, self.system_id, self.component_id, msg_id, payload);
        self.seq = self.seq.wrapping_add(1);
        f
    }

    /// `HEARTBEAT` d'un ordinateur de bord (ni pilote automatique, ni station sol).
    pub fn heartbeat(&mut self) -> Vec<u8> {
        let mut p = Vec::with_capacity(9);
        p.extend_from_slice(&0u32.to_le_bytes()); // custom_mode
        p.extend_from_slice(&[
            MAV_TYPE_ONBOARD_CONTROLLER,
            MAV_AUTOPILOT_INVALID,
            0, // base_mode
            MAV_STATE_ACTIVE,
            3, // mavlink_version
        ]);
        self.frame(MSG_HEARTBEAT, &p)
    }

    /// `COMMAND_LONG(MAV_CMD_SET_MESSAGE_INTERVAL)` : demande `msg_id` toutes les `interval_us`
    /// microsecondes au système cible (meilleur effort : un pilote automatique peut l'ignorer).
    pub fn set_message_interval(
        &mut self,
        target_system: u8,
        target_component: u8,
        msg_id: u32,
        interval_us: u32,
    ) -> Vec<u8> {
        let mut p = Vec::with_capacity(33);
        p.extend_from_slice(&(msg_id as f32).to_le_bytes());
        p.extend_from_slice(&(interval_us as f32).to_le_bytes());
        for _ in 0..5 {
            p.extend_from_slice(&0f32.to_le_bytes());
        }
        p.extend_from_slice(&MAV_CMD_SET_MESSAGE_INTERVAL.to_le_bytes());
        p.extend_from_slice(&[target_system, target_component, 0]);
        self.frame(MSG_COMMAND_LONG, &p)
    }

    /// Une trame RTCM en un ou plusieurs `GPS_RTCM_DATA` (fragments de 180 octets au plus, quatre
    /// au plus). Drapeaux : bit 0 = fragmentée, bits 1–2 = numéro du fragment, bits 3–7 = numéro
    /// de séquence de la trame RTCM.
    ///
    /// Le message ne porte donc que 720 octets : une trame RTCM plus longue (jusqu'à 1 029 octets
    /// pour un gros MSM7) n'est pas envoyée du tout (résultat vide). Ses 720 premiers octets
    /// seuls donneraient au récepteur du drone une trame tronquée, qu'il compléterait avec le
    /// début des trames suivantes avant de tout rejeter sur le CRC.
    pub fn rtcm(&mut self, rtcm: &[u8]) -> Vec<Vec<u8>> {
        if rtcm.len() > 4 * RTCM_CHUNK {
            return Vec::new();
        }
        let seq = self.rtcm_seq & 0x1f;
        self.rtcm_seq = self.rtcm_seq.wrapping_add(1);
        let chunks: Vec<&[u8]> = rtcm.chunks(RTCM_CHUNK).collect();
        let fragmented = chunks.len() > 1;
        let mut out = Vec::with_capacity(chunks.len());
        for (i, c) in chunks.iter().enumerate().take(4) {
            let mut p = vec![0u8; 2 + RTCM_CHUNK];
            p[0] = (seq << 3) | ((i as u8 & 0x03) << 1) | fragmented as u8;
            p[1] = c.len() as u8;
            p[2..2 + c.len()].copy_from_slice(c);
            out.push(self.frame(MSG_GPS_RTCM_DATA, &p));
        }
        // Un dernier fragment plein ne dit pas « fin » : le pilote automatique attend un fragment
        // court. Une trame multiple de 180 octets reçoit donc un fragment vide de plus.
        if fragmented && rtcm.len().is_multiple_of(RTCM_CHUNK) && chunks.len() < 4 {
            let mut p = vec![0u8; 2 + RTCM_CHUNK];
            p[0] = (seq << 3) | ((chunks.len() as u8 & 0x03) << 1) | 1;
            out.push(self.frame(MSG_GPS_RTCM_DATA, &p));
        }
        out
    }
}

// ---------------------------------------------------------------------------------------------
// Position du pilote automatique

/// `GPS_RAW_INT` (ou `GPS2_RAW`) décodé.
#[derive(Debug, Clone, PartialEq)]
pub struct GpsRaw {
    pub time_usec: u64,
    /// Degrés.
    pub lat: f64,
    pub lon: f64,
    /// Altitude au-dessus du niveau moyen de la mer (m).
    pub alt_msl: f64,
    /// Altitude ellipsoïdale (m), si le pilote la donne (extension).
    pub alt_ellipsoid: Option<f64>,
    /// HDOP (sans unité), si connu.
    pub hdop: Option<f64>,
    pub vdop: Option<f64>,
    /// Vitesse sol (m/s) et route (degrés), si connues.
    pub speed_ms: Option<f64>,
    pub course_deg: Option<f64>,
    /// `GPS_FIX_TYPE` : 0–1 aucun, 2 2D, 3 3D, 4 DGPS, 5 RTK flottant, 6 RTK fixe, 7 statique, 8 PPP.
    pub fix_type: u8,
    pub satellites: u8,
    /// Incertitudes horizontale et verticale (m, 1 σ), si données (extension).
    pub h_acc: Option<f64>,
    pub v_acc: Option<f64>,
}

fn le_u16(p: &[u8], at: usize) -> Option<u16> {
    p.get(at..at + 2).map(|b| u16::from_le_bytes([b[0], b[1]]))
}
fn le_i32(p: &[u8], at: usize) -> Option<i32> {
    p.get(at..at + 4)
        .map(|b| i32::from_le_bytes([b[0], b[1], b[2], b[3]]))
}
fn le_u32(p: &[u8], at: usize) -> Option<u32> {
    p.get(at..at + 4)
        .map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
}

/// Décode `GPS_RAW_INT` / `GPS2_RAW` (même début de charge utile). Les champs absents d'une
/// trame v2 tronquée valent zéro, donc « inconnu ».
pub fn decode_gps_raw(payload: &[u8]) -> Option<GpsRaw> {
    let mut p = payload.to_vec();
    if p.len() < 30 {
        p.resize(30, 0);
    }
    let time_usec = u64::from_le_bytes(p[0..8].try_into().ok()?);
    let lat = le_i32(&p, 8)? as f64 * 1e-7;
    let lon = le_i32(&p, 12)? as f64 * 1e-7;
    let alt_msl = le_i32(&p, 16)? as f64 * 1e-3;
    let known = |v: u16| (v != u16::MAX && v != 0).then_some(v);
    let hdop = known(le_u16(&p, 20)?).map(|v| v as f64 / 100.0);
    let vdop = known(le_u16(&p, 22)?).map(|v| v as f64 / 100.0);
    let speed_ms = known(le_u16(&p, 24)?).map(|v| v as f64 / 100.0);
    let course_deg = known(le_u16(&p, 26)?).map(|v| v as f64 / 100.0);
    let fix_type = p[28];
    let satellites = p[29];
    // Extensions (GPS_RAW_INT) : alt_ellipsoid (mm), h_acc, v_acc, vel_acc, hdg_acc (mm, mm/s…).
    let alt_ellipsoid = le_i32(&p, 30).filter(|v| *v != 0).map(|v| v as f64 * 1e-3);
    let h_acc = le_u32(&p, 34).filter(|v| *v != 0).map(|v| v as f64 * 1e-3);
    let v_acc = le_u32(&p, 38).filter(|v| *v != 0).map(|v| v as f64 * 1e-3);
    Some(GpsRaw {
        time_usec,
        lat,
        lon,
        alt_msl,
        alt_ellipsoid,
        hdop,
        vdop,
        speed_ms,
        course_deg,
        fix_type,
        satellites,
        h_acc,
        v_acc,
    })
}

/// Qualité GGA d'un `GPS_FIX_TYPE`.
pub fn gga_quality(fix_type: u8) -> u8 {
    match fix_type {
        0 | 1 => 0,
        2 | 3 => 1,
        4 => 2,
        5 => 5,
        6 => 4,
        7 => 1,
        8 => 3,
        _ => 0,
    }
}

fn nmea_sentence(body: &str) -> String {
    let cs = crate::nmea::checksum(body.as_bytes());
    format!("${body}*{cs:02X}")
}

fn dm(v: f64, width: usize) -> String {
    // Minutes arrondies à la précision écrite avant de séparer les degrés : 44° 59,999999′
    // s'écrit 45° 00,00000′, jamais « 4460.00000 » (que le lecteur NMEA refuse à juste titre).
    let total_min = (v.abs() * 60.0 * 1e5).round() / 1e5;
    let d = (total_min / 60.0).floor();
    let m = total_min - d * 60.0;
    format!("{:0w$}{:08.5}", d as u32, m, w = width)
}

/// Phrases NMEA équivalentes (`GNGGA`, `GNGST`, `GNRMC`), horodatées en UTC d'après `time_usec`
/// (microsecondes depuis 1970 ; les pilotes sans date donnent un temps depuis le démarrage, alors
/// `now_unix_ms` sert). Le reste de `rover-core` (GGA au caster, sorties NMEA, API) les lit comme
/// celles d'un récepteur. Sans position (fix 0–1), seule une GGA « qualité 0 » est produite.
pub fn to_nmea(g: &GpsRaw, now_unix_ms: i64) -> Vec<String> {
    let t_ms = if g.time_usec > 1_000_000_000_000_000 {
        (g.time_usec / 1000) as i64
    } else {
        now_unix_ms
    };
    let secs = t_ms.div_euclid(1000);
    let ms = t_ms.rem_euclid(1000);
    let sod = secs.rem_euclid(86_400);
    let hms = format!(
        "{:02}{:02}{:02}.{:02}",
        sod / 3600,
        (sod % 3600) / 60,
        sod % 60,
        ms / 10
    );
    let q = gga_quality(g.fix_type);
    let mut out = Vec::new();
    if q == 0 {
        out.push(nmea_sentence(&format!(
            "GNGGA,{hms},,,,,0,{:02},,,M,,M,,",
            g.satellites
        )));
        return out;
    }
    let ns = if g.lat >= 0.0 { 'N' } else { 'S' };
    let ew = if g.lon >= 0.0 { 'E' } else { 'W' };
    let sep = g.alt_ellipsoid.map(|e| e - g.alt_msl);
    let mut gga = String::new();
    let _ = write!(
        gga,
        "GNGGA,{hms},{},{ns},{},{ew},{q},{:02},{},{:.3},M,{},M,,",
        dm(g.lat, 2),
        dm(g.lon, 3),
        g.satellites,
        g.hdop.map(|h| format!("{h:.1}")).unwrap_or_default(),
        g.alt_msl,
        sep.map(|s| format!("{s:.3}")).unwrap_or_default()
    );
    out.push(nmea_sentence(&gga));
    if let (Some(h), Some(v)) = (g.h_acc, g.v_acc) {
        let s = h / 2f64.sqrt();
        out.push(nmea_sentence(&format!(
            "GNGST,{hms},,,,,{s:.3},{s:.3},{v:.3}"
        )));
    }
    // Date UTC depuis les secondes (algorithme civil, jours depuis 1970).
    let days = secs.div_euclid(86_400);
    let (y, m, d) = civil_from_days(days);
    let mut rmc = String::new();
    let _ = write!(
        rmc,
        "GNRMC,{hms},A,{},{ns},{},{ew},{},{},{d:02}{m:02}{:02},,,{}",
        dm(g.lat, 2),
        dm(g.lon, 3),
        g.speed_ms
            .map(|v| format!("{:.2}", v * 1.943_844))
            .unwrap_or_default(),
        g.course_deg.map(|c| format!("{c:.1}")).unwrap_or_default(),
        y % 100,
        match q {
            4 => 'R',
            5 => 'F',
            2 => 'D',
            _ => 'A',
        }
    );
    out.push(nmea_sentence(&rmc));
    out
}

/// Date civile d'un nombre de jours depuis 1970-01-01 (Howard Hinnant).
fn civil_from_days(z: i64) -> (i64, u32, u32) {
    let z = z + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    (if m <= 2 { y + 1 } else { y }, m, d)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// `CRC_EXTRA` recalculé depuis la définition d'un message (nom, puis type et nom de chaque
    /// champ dans l'ordre de sérialisation, longueur des tableaux) : la constante de la
    /// spécification doit sortir, ce qui prouve la somme X.25 et la table.
    fn crc_extra_of(name: &str, fields: &[(&str, &str, Option<u8>)]) -> u8 {
        let mut c = x25(format!("{name} ").as_bytes());
        for (ty, fname, arr) in fields {
            for b in format!("{ty} {fname} ").bytes() {
                c = x25_accumulate(c, b);
            }
            if let Some(n) = arr {
                c = x25_accumulate(c, *n);
            }
        }
        ((c & 0xff) ^ (c >> 8)) as u8
    }

    #[test]
    fn crc_extra_des_messages() {
        assert_eq!(
            crc_extra_of(
                "HEARTBEAT",
                &[
                    ("uint32_t", "custom_mode", None),
                    ("uint8_t", "type", None),
                    ("uint8_t", "autopilot", None),
                    ("uint8_t", "base_mode", None),
                    ("uint8_t", "system_status", None),
                    ("uint8_t", "mavlink_version", None),
                ]
            ),
            50
        );
        assert_eq!(
            crc_extra_of(
                "GPS_RTCM_DATA",
                &[
                    ("uint8_t", "flags", None),
                    ("uint8_t", "len", None),
                    ("uint8_t", "data", Some(180)),
                ]
            ),
            35
        );
        assert_eq!(
            crc_extra_of(
                "GPS_RAW_INT",
                &[
                    ("uint64_t", "time_usec", None),
                    ("int32_t", "lat", None),
                    ("int32_t", "lon", None),
                    ("int32_t", "alt", None),
                    ("uint16_t", "eph", None),
                    ("uint16_t", "epv", None),
                    ("uint16_t", "vel", None),
                    ("uint16_t", "cog", None),
                    ("uint8_t", "fix_type", None),
                    ("uint8_t", "satellites_visible", None),
                ]
            ),
            24
        );
        assert_eq!(
            crc_extra_of(
                "COMMAND_LONG",
                &[
                    ("float", "param1", None),
                    ("float", "param2", None),
                    ("float", "param3", None),
                    ("float", "param4", None),
                    ("float", "param5", None),
                    ("float", "param6", None),
                    ("float", "param7", None),
                    ("uint16_t", "command", None),
                    ("uint8_t", "target_system", None),
                    ("uint8_t", "target_component", None),
                    ("uint8_t", "confirmation", None),
                ]
            ),
            152
        );
    }

    #[test]
    fn tramage_aller_retour_et_bruit() {
        let mut s = Sender::new(DEFAULT_SYSTEM_ID, DEFAULT_COMPONENT_ID);
        let hb = s.heartbeat();
        assert_eq!(hb[0], 0xfd);
        assert_eq!(hb.len(), 12 + 9);
        let mut p = Parser::new();
        let mut noisy = vec![0x00, 0xfd, 0x13]; // bruit, dont un faux début
        noisy.extend_from_slice(&hb[..5]);
        let got = p.push(&noisy);
        assert!(got.is_empty());
        // Le faux début (longueur 19) ne se démasque qu'une fois assez d'octets arrivés : la
        // trame suivante le fait tomber, et les deux battements sortent dans l'ordre.
        let mut rest = hb[5..].to_vec();
        rest.extend_from_slice(&s.heartbeat());
        let got = p.push(&rest);
        assert_eq!(got.len(), 2, "{got:?}");
        assert_eq!(got[0].msg_id, MSG_HEARTBEAT);
        assert_eq!(
            (got[0].system_id, got[0].component_id, got[0].seq),
            (255, 191, 0)
        );
        assert_eq!(got[1].seq, 1);
        assert_eq!(got[0].payload[4], MAV_TYPE_ONBOARD_CONTROLLER);
        assert!(p.dropped_bytes >= 3, "{}", p.dropped_bytes);
        // Somme fausse : rejetée, puis resynchronisation.
        let mut bad = s.heartbeat();
        let n = bad.len();
        bad[n - 1] ^= 0xff;
        assert!(p.push(&bad).is_empty());
        assert_eq!(p.bad_crc, 1);
        assert_eq!(p.push(&s.heartbeat()).len(), 1);
        // v1 : GPS_RAW_INT comme l'émettrait un vieux pilote.
        let mut v1 = vec![0xfe, 30, 7, 1, 1, 24];
        let mut payload = vec![0u8; 30];
        payload[8..12].copy_from_slice(&451_234_567_i32.to_le_bytes());
        payload[12..16].copy_from_slice(&30_123_456_i32.to_le_bytes());
        payload[16..20].copy_from_slice(&(412_345i32).to_le_bytes());
        payload[20..22].copy_from_slice(&90u16.to_le_bytes());
        payload[28] = 6;
        payload[29] = 17;
        v1.extend_from_slice(&payload);
        let crc = x25_accumulate(x25(&v1[1..]), 24);
        v1.extend_from_slice(&crc.to_le_bytes());
        let got = p.push(&v1);
        assert_eq!(got.len(), 1);
        let g = decode_gps_raw(&got[0].payload).unwrap();
        assert!((g.lat - 45.1234567).abs() < 1e-9 && (g.lon - 3.0123456).abs() < 1e-9);
        assert_eq!((g.fix_type, g.satellites, g.hdop), (6, 17, Some(0.9)));
        assert!((g.alt_msl - 412.345).abs() < 1e-9 && g.alt_ellipsoid.is_none());
    }

    #[test]
    fn fragments_rtcm() {
        let mut s = Sender::new(255, 191);
        // Petite trame : un seul message, non fragmenté, séquence 0.
        let small = vec![0xd3, 0x00, 0x13, 0x3e];
        let f = s.rtcm(&small);
        assert_eq!(f.len(), 1);
        let mut p = Parser::new();
        let got = p.push(&f[0]);
        assert_eq!(got[0].msg_id, MSG_GPS_RTCM_DATA);
        let pl = &got[0].payload;
        assert_eq!((pl[0], pl[1]), (0, 4));
        assert_eq!(&pl[2..6], &small[..]);
        // 400 octets : trois fragments, séquence 1, numéros 0, 1, 2, le dernier court.
        let big: Vec<u8> = (0..400u16).map(|i| (i % 251) as u8).collect();
        let f = s.rtcm(&big);
        assert_eq!(f.len(), 3);
        let mut back = Vec::new();
        for (i, fr) in f.iter().enumerate() {
            let got = p.push(fr);
            let pl = &got[0].payload;
            let flags = pl[0];
            assert_eq!(flags & 1, 1);
            assert_eq!((flags >> 1) & 3, i as u8);
            assert_eq!(flags >> 3, 1);
            let n = pl[1] as usize;
            back.extend_from_slice(&pl[2..2 + n]);
        }
        assert_eq!(back, big);
        assert_eq!(p.push(&f[2]).len(), 1);
        // 360 octets (multiple de 180) : un fragment vide de fin en plus.
        let exact = vec![7u8; 360];
        let f = s.rtcm(&exact);
        assert_eq!(f.len(), 3);
        let last = p.push(&f[2]).remove(0);
        assert_eq!((last.payload[0] >> 1) & 3, 2);
        assert_eq!(last.payload.get(1).copied().unwrap_or(0), 0);
    }

    /// Trame RTCM de plus de 720 octets (quatre fragments) : rien n'est envoyé, plutôt que ses
    /// 720 premiers octets. À 720 octets exactement : quatre fragments pleins.
    #[test]
    fn trame_rtcm_trop_longue_non_envoyee() {
        let mut s = Sender::new(255, 191);
        assert!(s.rtcm(&vec![1u8; 721]).is_empty());
        assert!(s.rtcm(&vec![1u8; 1029]).is_empty());
        let f = s.rtcm(&vec![1u8; 720]);
        assert_eq!(f.len(), 4);
        // Le numéro de séquence n'a pas été consommé par les trames écartées.
        let mut p = Parser::new();
        assert_eq!(p.push(&f[0])[0].payload[0] >> 3, 0);
    }

    /// Minutes qui s'arrondissent à 60 : le degré est incrémenté, et la phrase est relue.
    #[test]
    fn minutes_arrondies_a_soixante() {
        assert_eq!(dm(44.999_999_999, 2), "4500.00000");
        assert_eq!(dm(-3.999_999_999, 3), "00400.00000");
        assert_eq!(dm(45.5, 2), "4530.00000");
        let g = GpsRaw {
            time_usec: 1_762_000_000_123_456,
            lat: 44.999_999_999,
            lon: 3.999_999_999,
            alt_msl: 100.0,
            alt_ellipsoid: None,
            hdop: None,
            vdop: None,
            speed_ms: None,
            course_deg: None,
            fix_type: 6,
            satellites: 12,
            h_acc: None,
            v_acc: None,
        };
        let gga = &to_nmea(&g, 0)[0];
        let s = crate::nmea::parse_sentence(gga).unwrap();
        let parsed = crate::nmea::Gga::from_sentence(&s).unwrap();
        assert!((parsed.lat.unwrap() - 45.0).abs() < 1e-6, "{gga}");
    }

    #[test]
    fn nmea_depuis_gps_raw_int() {
        let g = GpsRaw {
            time_usec: 1_762_000_000_123_456, // 2025-11-01 12:26:40.123 UTC
            lat: 45.5,
            lon: -3.25,
            alt_msl: 400.0,
            alt_ellipsoid: Some(450.5),
            hdop: Some(0.8),
            vdop: None,
            speed_ms: Some(1.0),
            course_deg: Some(90.0),
            fix_type: 6,
            satellites: 21,
            h_acc: Some(0.014),
            v_acc: Some(0.02),
        };
        let lines = to_nmea(&g, 0);
        assert_eq!(lines.len(), 3, "{lines:?}");
        assert!(
            lines[0].starts_with(
                "$GNGGA,122640.12,4530.00000,N,00315.00000,W,4,21,0.8,400.000,M,50.500,M,,*"
            ),
            "{}",
            lines[0]
        );
        assert!(
            lines[1].starts_with("$GNGST,122640.12,,,,,0.010,0.010,0.020*"),
            "{}",
            lines[1]
        );
        assert!(
            lines[2]
                .starts_with("$GNRMC,122640.12,A,4530.00000,N,00315.00000,W,1.94,90.0,011125,,,R*"),
            "{}",
            lines[2]
        );
        for l in &lines {
            let s = crate::nmea::parse_sentence(l).expect("phrase valide");
            assert!(s.kind.ends_with("GGA") || s.kind.ends_with("GST") || s.kind.ends_with("RMC"));
        }
        // Sans fixe : GGA de qualité 0 seulement, horodatée avec l'horloge locale.
        let none = GpsRaw {
            fix_type: 1,
            time_usec: 12_345,
            ..g.clone()
        };
        let lines = to_nmea(&none, 86_400_000 + 3_600_000);
        assert_eq!(lines.len(), 1);
        assert!(
            lines[0].starts_with("$GNGGA,010000.00,,,,,0,21,,,M,,M,,*"),
            "{}",
            lines[0]
        );
        assert_eq!(civil_from_days(0), (1970, 1, 1));
        assert_eq!(civil_from_days(20_393), (2025, 11, 1));
    }
}
