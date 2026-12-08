//! Lecture des phrases NMEA 0183 du récepteur : GGA, GST, RMC, GSA, GSV, VTG, quel que soit le
//! talker (GP, GN, GL, GA, GB/BD, GQ/QZ, GI).
//!
//! Tout est sans panique : une phrase mal formée rend `None` ou une [`NmeaError`], jamais un arrêt.
//! Les nombres non finis (`nan`, `inf`) et les valeurs hors domaine sont refusés.

use serde::Serialize;

/// Longueur maximale admise d'une phrase (le standard dit 82 caractères ; u-blox en haute précision
/// et les réponses Unicore la dépassent).
pub const MAX_SENTENCE: usize = 512;

/// Somme de contrôle NMEA : OU exclusif des octets entre `$` et `*`.
pub fn checksum(body: &[u8]) -> u8 {
    body.iter().fold(0u8, |acc, b| acc ^ b)
}

/// Ajoute `$`, la somme de contrôle et la fin de ligne à un corps de phrase.
pub fn with_checksum(body: &str) -> String {
    format!("${body}*{:02X}\r\n", checksum(body.as_bytes()))
}

/// Constellation d'un satellite ou d'une phrase.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Constellation {
    Gps,
    Glonass,
    Galileo,
    Beidou,
    Qzss,
    Navic,
    Sbas,
    Unknown,
}

impl Constellation {
    /// Constellation désignée par le talker ; `None` pour `GN` (plusieurs systèmes) ou un talker inconnu.
    pub fn from_talker(t: &str) -> Option<Self> {
        Some(match t {
            "GP" => Self::Gps,
            "GL" => Self::Glonass,
            "GA" => Self::Galileo,
            "GB" | "BD" => Self::Beidou,
            "GQ" | "QZ" => Self::Qzss,
            "GI" => Self::Navic,
            _ => return None,
        })
    }

    /// Identifiant de système NMEA 4.11 (dernier champ de GSA, GSV).
    pub fn from_system_id(id: u8) -> Option<Self> {
        Some(match id {
            1 => Self::Gps,
            2 => Self::Glonass,
            3 => Self::Galileo,
            4 => Self::Beidou,
            5 => Self::Qzss,
            6 => Self::Navic,
            _ => return None,
        })
    }

    /// Numérotation NMEA 4.0 et étendue u-blox, quand le talker ne dit rien (`GN`).
    pub fn from_prn(prn: u16) -> Self {
        match prn {
            1..=32 => Self::Gps,
            33..=64 | 120..=158 => Self::Sbas,
            65..=96 => Self::Glonass,
            193..=202 => Self::Qzss,
            301..=336 => Self::Galileo,
            401..=437 => Self::Beidou,
            _ => Self::Unknown,
        }
    }

    /// Classe un PRN avec l'indication du talker ou de l'identifiant de système, s'il y en a une.
    /// Les SBAS sont rangés à part même quand ils figurent dans une phrase GPS.
    pub fn classify(prn: u16, hint: Option<Self>) -> Self {
        match hint {
            Some(Self::Gps) | None if matches!(prn, 33..=64 | 120..=158) => Self::Sbas,
            Some(c) => c,
            None => Self::from_prn(prn),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum NmeaError {
    /// Ne commence pas par `$`.
    NoDollar,
    /// Caractère non imprimable ou hors ASCII.
    NotPrintable,
    /// Phrase trop longue.
    TooLong,
    /// Pas de `*hh` final.
    NoChecksum,
    /// Somme de contrôle fausse.
    BadChecksum { expected: u8, got: u8 },
    /// Adresse (talker + type) invalide.
    BadAddress,
}

impl std::fmt::Display for NmeaError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::NoDollar => write!(f, "phrase sans « $ » initial"),
            Self::NotPrintable => write!(f, "caractère non imprimable"),
            Self::TooLong => write!(f, "phrase trop longue"),
            Self::NoChecksum => write!(f, "phrase sans somme de contrôle"),
            Self::BadChecksum { expected, got } => {
                write!(
                    f,
                    "somme de contrôle fausse ({got:02X} au lieu de {expected:02X})"
                )
            }
            Self::BadAddress => write!(f, "adresse de phrase invalide"),
        }
    }
}

impl std::error::Error for NmeaError {}

/// Phrase découpée, somme de contrôle vérifiée.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Sentence<'a> {
    /// `GP`, `GN`… ; `P` pour une phrase propriétaire (`$PUBX` : talker `P`, type `UBX`).
    pub talker: &'a str,
    /// `GGA`, `RMC`…
    pub kind: &'a str,
    /// Champs de données, après l'adresse.
    pub fields: Vec<&'a str>,
}

/// Découpe une phrase et vérifie sa somme de contrôle (obligatoire).
pub fn parse_sentence(line: &str) -> Result<Sentence<'_>, NmeaError> {
    let line = line.trim_end_matches(['\r', '\n']);
    if line.len() > MAX_SENTENCE {
        return Err(NmeaError::TooLong);
    }
    if !line.bytes().all(|b| (0x20..=0x7E).contains(&b)) {
        return Err(NmeaError::NotPrintable);
    }
    let rest = line.strip_prefix('$').ok_or(NmeaError::NoDollar)?;
    let star = rest.rfind('*').ok_or(NmeaError::NoChecksum)?;
    let (body, cs) = (&rest[..star], &rest[star + 1..]);
    if cs.len() != 2 {
        return Err(NmeaError::NoChecksum);
    }
    let got = u8::from_str_radix(cs, 16).map_err(|_| NmeaError::NoChecksum)?;
    let expected = checksum(body.as_bytes());
    if got != expected {
        return Err(NmeaError::BadChecksum { expected, got });
    }
    let mut it = body.split(',');
    let address = it.next().unwrap_or("");
    if address.is_empty() || !address.bytes().all(|b| b.is_ascii_alphanumeric()) {
        return Err(NmeaError::BadAddress);
    }
    let (talker, kind) = if let Some(k) = address.strip_prefix('P') {
        ("P", k)
    } else if address.len() == 5 {
        (&address[..2], &address[2..])
    } else {
        return Err(NmeaError::BadAddress);
    };
    Ok(Sentence {
        talker,
        kind,
        fields: it.collect(),
    })
}

/// Heure UTC du jour.
#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct UtcTime {
    pub hour: u8,
    pub minute: u8,
    pub second: f64,
}

impl UtcTime {
    /// `hhmmss` ou `hhmmss.ss`.
    pub fn parse(s: &str) -> Option<Self> {
        if s.len() < 6 || !s.as_bytes()[..6].iter().all(u8::is_ascii_digit) {
            return None;
        }
        let hour: u8 = s[..2].parse().ok()?;
        let minute: u8 = s[2..4].parse().ok()?;
        let second = num(&s[4..])?;
        if hour > 23 || minute > 59 || !(0.0..61.0).contains(&second) {
            return None;
        }
        Some(Self {
            hour,
            minute,
            second,
        })
    }

    /// `hh:mm:ss.ss`.
    pub fn display(&self) -> String {
        format!("{:02}:{:02}:{:05.2}", self.hour, self.minute, self.second)
    }
}

/// Date UTC (RMC).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
pub struct Date {
    pub year: u16,
    pub month: u8,
    pub day: u8,
}

impl Date {
    /// `ddmmyy` ; les années 80 à 99 sont du XXᵉ siècle.
    pub fn parse(s: &str) -> Option<Self> {
        if s.len() != 6 || !s.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        let day: u8 = s[..2].parse().ok()?;
        let month: u8 = s[2..4].parse().ok()?;
        let yy: u16 = s[4..].parse().ok()?;
        if !(1..=31).contains(&day) || !(1..=12).contains(&month) {
            return None;
        }
        let year = if yy >= 80 { 1900 + yy } else { 2000 + yy };
        Some(Self { year, month, day })
    }

    /// `AAAA-MM-JJ`.
    pub fn display(&self) -> String {
        format!("{:04}-{:02}-{:02}", self.year, self.month, self.day)
    }
}

/// Nombre fini, ou `None` (champ vide, `nan`, `inf`, texte).
pub fn num(s: &str) -> Option<f64> {
    if s.is_empty()
        || !s
            .bytes()
            .all(|b| b.is_ascii_digit() || b == b'.' || b == b'-' || b == b'+')
    {
        return None;
    }
    s.parse::<f64>().ok().filter(|v| v.is_finite())
}

/// `ddmm.mmmm` (latitude) ou `dddmm.mmmm` (longitude) et hémisphère, en degrés signés.
fn parse_dm(v: &str, hemi: &str, max_deg: f64, pos: &str, neg: &str) -> Option<f64> {
    if v.is_empty() || !v.bytes().all(|b| b.is_ascii_digit() || b == b'.') {
        return None;
    }
    let dot = v.find('.').unwrap_or(v.len());
    if dot < 3 {
        return None;
    }
    let deg: f64 = v[..dot - 2].parse().ok()?;
    let min: f64 = v[dot - 2..].parse().ok()?;
    if !(0.0..60.0).contains(&min) {
        return None;
    }
    let d = deg + min / 60.0;
    if !d.is_finite() || d > max_deg {
        return None;
    }
    match hemi {
        h if h == pos => Some(d),
        h if h == neg => Some(-d),
        _ => None,
    }
}

pub fn parse_lat(v: &str, hemi: &str) -> Option<f64> {
    parse_dm(v, hemi, 90.0, "N", "S")
}

pub fn parse_lon(v: &str, hemi: &str) -> Option<f64> {
    parse_dm(v, hemi, 180.0, "E", "W")
}

fn field<'a>(s: &Sentence<'a>, i: usize) -> &'a str {
    s.fields.get(i).copied().unwrap_or("")
}

/// GGA : position, qualité, satellites utilisés, HDOP, hauteurs, âge des corrections.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Gga {
    pub time: Option<UtcTime>,
    pub lat: Option<f64>,
    pub lon: Option<f64>,
    /// 0 invalide, 1 autonome, 2 DGNSS, 3 PPS, 4 RTK fixe, 5 RTK flottant, 6 estime, 7 manuel, 8 simulation.
    pub quality: u8,
    pub satellites: Option<u8>,
    pub hdop: Option<f64>,
    /// Altitude au-dessus du géoïde (m).
    pub alt_msl_m: Option<f64>,
    /// Ondulation du géoïde (m) : hauteur ellipsoïdale = altitude + ondulation.
    pub geoid_sep_m: Option<f64>,
    pub diff_age_s: Option<f64>,
    pub diff_station: Option<u16>,
}

impl Gga {
    pub fn from_sentence(s: &Sentence) -> Option<Self> {
        if s.kind != "GGA" || s.fields.len() < 9 {
            return None;
        }
        let lat = parse_lat(field(s, 1), field(s, 2));
        let lon = parse_lon(field(s, 3), field(s, 4));
        let (lat, lon) = match (lat, lon) {
            (Some(a), Some(b)) => (Some(a), Some(b)),
            _ => (None, None),
        };
        Some(Self {
            time: UtcTime::parse(field(s, 0)),
            lat,
            lon,
            quality: field(s, 5).parse().unwrap_or(0),
            satellites: field(s, 6).parse().ok(),
            hdop: num(field(s, 7)).filter(|v| *v >= 0.0),
            alt_msl_m: num(field(s, 8)),
            geoid_sep_m: num(field(s, 10)),
            diff_age_s: num(field(s, 12)).filter(|v| *v >= 0.0),
            diff_station: field(s, 13).parse().ok(),
        })
    }
}

/// GST : écarts-types de la position (m).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Gst {
    pub time: Option<UtcTime>,
    pub rms: Option<f64>,
    pub semi_major_m: Option<f64>,
    pub semi_minor_m: Option<f64>,
    pub orientation_deg: Option<f64>,
    pub sigma_lat_m: Option<f64>,
    pub sigma_lon_m: Option<f64>,
    pub sigma_alt_m: Option<f64>,
}

impl Gst {
    pub fn from_sentence(s: &Sentence) -> Option<Self> {
        if s.kind != "GST" || s.fields.len() < 8 {
            return None;
        }
        let pos = |i| num(field(s, i)).filter(|v: &f64| *v >= 0.0);
        Some(Self {
            time: UtcTime::parse(field(s, 0)),
            rms: pos(1),
            semi_major_m: pos(2),
            semi_minor_m: pos(3),
            orientation_deg: num(field(s, 4)),
            sigma_lat_m: pos(5),
            sigma_lon_m: pos(6),
            sigma_alt_m: pos(7),
        })
    }
}

/// RMC : date, vitesse et route.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Rmc {
    pub time: Option<UtcTime>,
    /// `A` : données valides.
    pub valid: bool,
    pub lat: Option<f64>,
    pub lon: Option<f64>,
    pub speed_knots: Option<f64>,
    pub course_deg: Option<f64>,
    pub date: Option<Date>,
    /// Indicateur de mode (NMEA 2.3+) : A, D, F, R, E, N…
    pub mode: Option<char>,
}

impl Rmc {
    pub fn from_sentence(s: &Sentence) -> Option<Self> {
        if s.kind != "RMC" || s.fields.len() < 9 {
            return None;
        }
        Some(Self {
            time: UtcTime::parse(field(s, 0)),
            valid: field(s, 1) == "A",
            lat: parse_lat(field(s, 2), field(s, 3)),
            lon: parse_lon(field(s, 4), field(s, 5)),
            speed_knots: num(field(s, 6)).filter(|v| *v >= 0.0),
            course_deg: num(field(s, 7)).filter(|v| (0.0..=360.0).contains(v)),
            date: Date::parse(field(s, 8)),
            mode: field(s, 11).chars().next(),
        })
    }
}

/// VTG : route et vitesse sur le fond.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Vtg {
    pub course_true_deg: Option<f64>,
    pub speed_knots: Option<f64>,
    pub speed_kmh: Option<f64>,
    pub mode: Option<char>,
}

impl Vtg {
    pub fn from_sentence(s: &Sentence) -> Option<Self> {
        if s.kind != "VTG" || s.fields.len() < 8 {
            return None;
        }
        Some(Self {
            course_true_deg: num(field(s, 0)).filter(|v| (0.0..=360.0).contains(v)),
            speed_knots: num(field(s, 4)).filter(|v| *v >= 0.0),
            speed_kmh: num(field(s, 6)).filter(|v| *v >= 0.0),
            mode: field(s, 8).chars().next(),
        })
    }
}

/// GSA : satellites utilisés dans la solution et DOP.
#[derive(Debug, Clone, PartialEq)]
pub struct Gsa {
    /// 1 pas de solution, 2 solution 2D, 3 solution 3D.
    pub fix_type: Option<u8>,
    pub prns: Vec<u16>,
    pub pdop: Option<f64>,
    pub hdop: Option<f64>,
    pub vdop: Option<f64>,
    /// Identifiant de système NMEA 4.11, s'il est donné.
    pub system: Option<Constellation>,
}

impl Gsa {
    pub fn from_sentence(s: &Sentence) -> Option<Self> {
        if s.kind != "GSA" || s.fields.len() < 5 {
            return None;
        }
        let n = s.fields.len();
        // NMEA 4.11 : un champ « identifiant de système » après les trois DOP. Avec 12 PRN, la
        // phrase compte 17 champs sans lui, 18 avec.
        let (dop_start, system) = if n >= 18 {
            let id = u8::from_str_radix(s.fields[n - 1], 16).ok();
            (n - 4, id.and_then(Constellation::from_system_id))
        } else {
            (n - 3, None)
        };
        if dop_start < 2 {
            return None;
        }
        let dop = |i: usize| num(field(s, i)).filter(|v| *v >= 0.0);
        Some(Self {
            fix_type: field(s, 1).parse().ok(),
            prns: s.fields[2..dop_start]
                .iter()
                .filter_map(|p| p.parse::<u16>().ok())
                .filter(|p| *p > 0)
                .collect(),
            pdop: dop(dop_start),
            hdop: dop(dop_start + 1),
            vdop: dop(dop_start + 2),
            system,
        })
    }
}

/// Un satellite décrit par une GSV.
#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct GsvSat {
    pub prn: u16,
    pub elevation_deg: Option<i16>,
    pub azimuth_deg: Option<u16>,
    pub snr_dbhz: Option<u8>,
}

/// GSV : satellites en vue (une phrase d'une série).
#[derive(Debug, Clone, PartialEq)]
pub struct Gsv {
    pub total_messages: Option<u8>,
    pub message_number: Option<u8>,
    pub in_view: Option<u16>,
    pub sats: Vec<GsvSat>,
    /// Identifiant de signal NMEA 4.11 (L1, L2…), s'il est donné.
    pub signal_id: Option<u8>,
}

impl Gsv {
    pub fn from_sentence(s: &Sentence) -> Option<Self> {
        if s.kind != "GSV" || s.fields.len() < 3 {
            return None;
        }
        let rest = &s.fields[3..];
        let (groups, signal_id) = if rest.len() % 4 == 1 {
            (
                &rest[..rest.len() - 1],
                u8::from_str_radix(rest[rest.len() - 1], 16).ok(),
            )
        } else {
            (rest, None)
        };
        let sats = groups
            .chunks(4)
            .filter_map(|g| {
                let prn: u16 = g.first()?.parse().ok().filter(|p| *p > 0)?;
                Some(GsvSat {
                    prn,
                    elevation_deg: g
                        .get(1)
                        .and_then(|v| v.parse().ok())
                        .filter(|e: &i16| (-90..=90).contains(e)),
                    azimuth_deg: g.get(2).and_then(|v| v.parse().ok()).filter(|a| *a <= 360),
                    snr_dbhz: g.get(3).and_then(|v| v.parse().ok()).filter(|s| *s <= 99),
                })
            })
            .collect();
        Some(Self {
            total_messages: field(s, 0).parse().ok(),
            message_number: field(s, 1).parse().ok(),
            in_view: field(s, 2).parse().ok(),
            sats,
            signal_id,
        })
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    // Phrases relevées au format d'un ZED-F9P (NMEA 4.11, haute précision) et d'un UM980, sur un
    // point public (Observatoire de Paris) ; sommes de contrôle calculées hors du code testé.
    pub const F9P: &[&str] = &[
        "$GNRMC,123519.00,A,4850.14800,N,00220.18400,E,0.012,,021126,,,R,V*06",
        "$GNVTG,,T,,M,0.012,N,0.022,K,D*3B",
        "$GNGGA,123519.00,4850.14800,N,00220.18400,E,4,12,0.58,67.012,M,46.123,M,1.0,0000*52",
        "$GNGSA,A,3,02,05,12,15,18,20,24,25,29,,,,1.02,0.58,0.84,1*02",
        "$GNGSA,A,3,65,66,75,76,,,,,,,,,1.02,0.58,0.84,2*00",
        "$GNGSA,A,3,02,07,08,26,30,,,,,,,,1.02,0.58,0.84,3*0B",
        "$GNGSA,A,3,19,20,32,,,,,,,,,,1.02,0.58,0.84,4*0D",
        "$GPGSV,3,1,10,02,45,123,44,05,30,045,40,12,60,270,47,15,10,310,35,1*65",
        "$GPGSV,3,2,10,18,22,200,38,20,55,080,45,24,15,150,33,25,70,010,48,1*64",
        "$GPGSV,3,3,10,29,35,240,42,46,30,190,39,1*6B",
        "$GLGSV,1,1,04,65,40,060,41,66,25,120,37,75,50,300,43,76,12,340,30,1*7D",
        "$GAGSV,2,1,06,02,33,100,40,07,48,210,44,08,20,280,36,26,61,030,46,7*7E",
        "$GAGSV,2,2,06,30,15,170,32,33,05,350,,7*76",
        "$GBGSV,1,1,03,19,41,130,42,20,22,250,36,32,58,020,45,1*43",
        "$GNGST,123519.00,0.011,0.012,0.009,45.0,0.010,0.011,0.020*7C",
    ];

    pub const UM980: &[&str] = &[
        "$GNGGA,123520.00,4850.14800012,N,00220.18400034,E,5,28,0.6,67.0123,M,46.1230,M,1.0,0000*6C",
        "$GNGSA,A,3,02,05,12,15,18,20,24,25,29,,,,1.2,0.6,1.0,1*34",
        "$GPGSV,3,1,10,02,45,123,44,05,30,045,40,12,60,270,47,15,10,310,35,1*65",
        "$BDGSV,1,1,03,19,41,130,42,20,22,250,36,32,58,020,45,1*40",
        "$GNRMC,123520.00,A,4850.14800012,N,00220.18400034,E,0.010,123.4,021126,,,F,V*34",
        "$GNGST,123520.00,0.15,0.20,0.10,30.0,0.180,0.120,0.300*43",
    ];

    #[test]
    fn decoupage_et_somme_de_controle() {
        for l in F9P.iter().chain(UM980) {
            parse_sentence(l).unwrap_or_else(|e| panic!("{l} : {e}"));
        }
        let s = parse_sentence(F9P[2]).unwrap();
        assert_eq!((s.talker, s.kind, s.fields.len()), ("GN", "GGA", 14));
        // Phrase classique de la documentation NMEA.
        assert!(parse_sentence(
            "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"
        )
        .is_ok());
        assert_eq!(
            parse_sentence("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*48"),
            Err(NmeaError::BadChecksum {
                expected: 0x47,
                got: 0x48
            })
        );
        assert_eq!(
            parse_sentence("$GPGGA,123519,4807.038,N"),
            Err(NmeaError::NoChecksum)
        );
        assert_eq!(parse_sentence("GPGGA*00"), Err(NmeaError::NoDollar));
        assert_eq!(parse_sentence("$GPGGA,é*00"), Err(NmeaError::NotPrintable));
        let pubx = with_checksum("PUBX,00,123519.00");
        let p = parse_sentence(&pubx).unwrap();
        assert_eq!((p.talker, p.kind), ("P", "UBX"));
        // Somme de contrôle en minuscules acceptée.
        assert!(parse_sentence(&F9P[10].to_ascii_lowercase().replace("$glgsv", "$GLGSV")).is_ok());
        assert!(parse_sentence(&with_checksum("GPGG,1")).is_err());
    }

    #[test]
    fn gga_f9p_et_um980() {
        let g = Gga::from_sentence(&parse_sentence(F9P[2]).unwrap()).unwrap();
        assert!((g.lat.unwrap() - 48.835_8).abs() < 1e-6);
        assert!((g.lon.unwrap() - 2.336_4).abs() < 1e-6);
        assert_eq!(g.quality, 4);
        assert_eq!(g.satellites, Some(12));
        assert_eq!(g.alt_msl_m, Some(67.012));
        assert_eq!(g.geoid_sep_m, Some(46.123));
        assert_eq!(g.diff_age_s, Some(1.0));
        assert_eq!(g.diff_station, Some(0));
        let t = g.time.unwrap();
        assert_eq!((t.hour, t.minute, t.second), (12, 35, 19.0));
        let u = Gga::from_sentence(&parse_sentence(UM980[0]).unwrap()).unwrap();
        assert_eq!(u.quality, 5);
        assert_eq!(u.satellites, Some(28));
        assert!((u.lat.unwrap() - 48.835_8).abs() < 1e-6);
        // Sans position.
        let n = Gga::from_sentence(&parse_sentence("$GPGGA,,,,,,0,,,,,,,,*66").unwrap()).unwrap();
        assert_eq!((n.lat, n.quality, n.time), (None, 0, None));
        // Hémisphères sud et ouest.
        let sw = with_checksum("GPGGA,000000,3352.000,S,15112.000,W,1,05,1.2,10,M,,M,,");
        let sw = parse_sentence(&sw).unwrap();
        let sw = Gga::from_sentence(&sw).unwrap();
        assert!(sw.lat.unwrap() < -33.0 && sw.lon.unwrap() < -151.0);
    }

    #[test]
    fn gst_rmc_vtg() {
        let g = Gst::from_sentence(&parse_sentence(F9P[14]).unwrap()).unwrap();
        assert_eq!(
            (g.sigma_lat_m, g.sigma_lon_m, g.sigma_alt_m),
            (Some(0.010), Some(0.011), Some(0.020))
        );
        let r = Rmc::from_sentence(&parse_sentence(UM980[4]).unwrap()).unwrap();
        assert!(r.valid);
        assert_eq!(r.date.unwrap().display(), "2026-11-02");
        assert_eq!(r.course_deg, Some(123.4));
        assert_eq!(r.mode, Some('F'));
        let v = Vtg::from_sentence(&parse_sentence(F9P[1]).unwrap()).unwrap();
        assert_eq!(
            (v.speed_kmh, v.course_true_deg, v.mode),
            (Some(0.022), None, Some('D'))
        );
    }

    #[test]
    fn gsa_et_gsv() {
        let a = Gsa::from_sentence(&parse_sentence(F9P[4]).unwrap()).unwrap();
        assert_eq!(a.prns, vec![65, 66, 75, 76]);
        assert_eq!(a.system, Some(Constellation::Glonass));
        assert_eq!(
            (a.pdop, a.hdop, a.vdop),
            (Some(1.02), Some(0.58), Some(0.84))
        );
        // NMEA 4.0, sans identifiant de système.
        let old = with_checksum("GNGSA,A,3,02,05,65,,,,,,,,,,1.5,0.9,1.2");
        let old = parse_sentence(&old).unwrap();
        let old = Gsa::from_sentence(&old).unwrap();
        assert_eq!((old.prns.len(), old.system), (3, None));
        assert_eq!(old.vdop, Some(1.2));
        let v = Gsv::from_sentence(&parse_sentence(F9P[12]).unwrap()).unwrap();
        assert_eq!(v.sats.len(), 2);
        assert_eq!(v.sats[1].snr_dbhz, None);
        assert_eq!(v.signal_id, Some(7));
        assert_eq!(v.in_view, Some(6));
        assert_eq!(
            Constellation::classify(46, Some(Constellation::Gps)),
            Constellation::Sbas
        );
        assert_eq!(
            Constellation::classify(2, Some(Constellation::Galileo)),
            Constellation::Galileo
        );
        assert_eq!(Constellation::classify(70, None), Constellation::Glonass);
        assert_eq!(
            Constellation::from_talker("BD"),
            Some(Constellation::Beidou)
        );
    }

    #[test]
    fn valeurs_absurdes_refusees() {
        assert_eq!(num("nan"), None);
        assert_eq!(num("inf"), None);
        assert_eq!(parse_lat("9100.000", "N"), None);
        assert_eq!(parse_lat("4861.000", "N"), None);
        assert_eq!(parse_lat("4850.000", "X"), None);
        assert_eq!(parse_lat("-4850.000", "N"), None);
        assert_eq!(parse_lon("18100.000", "E"), None);
        assert_eq!(UtcTime::parse("250000"), None);
        assert_eq!(UtcTime::parse("12a000"), None);
        assert_eq!(Date::parse("320126"), None);
    }
}
