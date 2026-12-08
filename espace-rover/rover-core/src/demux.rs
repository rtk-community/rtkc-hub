//! Démultiplexage du flux du récepteur : phrases NMEA (somme de contrôle vérifiée) d'un côté, trames
//! binaires UBX et RTCM3 reconnues et sautées de l'autre, octets parasites comptés.
//!
//! Le démultiplexeur est incrémental (les octets arrivent par morceaux quelconques), borné en mémoire
//! et ne panique sur aucune entrée. Une fausse synchronisation binaire (`0xD3` ou `0xB5 0x62` au
//! hasard) n'avance que d'un octet après échec de la somme de contrôle : rien n'est perdu derrière.

use gnss_codec::frame::crc24q;
use serde::Serialize;

use crate::nmea::{checksum, MAX_SENTENCE};

/// Charge UBX maximale admise (RXM-RAWX d'un récepteur bi-fréquence : quelques kilo-octets).
pub const MAX_UBX_PAYLOAD: usize = 8192;

/// Ce qui sort du flux.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Item {
    /// Phrase NMEA valide, sans fin de ligne (`$GNGGA,…*hh`).
    Nmea(String),
    /// Trame UBX valide (sautée).
    Ubx { class: u8, id: u8, len: usize },
    /// Trame RTCM3 valide du récepteur (ignorée, sauf envoi vers un caster : [`crate::source`]).
    Rtcm {
        msg_type: u16,
        len: usize,
        frame: bytes::Bytes,
    },
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize)]
pub struct DemuxStats {
    /// Phrases NMEA valides.
    pub nmea_sentences: u64,
    /// Phrases complètes à somme de contrôle fausse.
    pub bad_checksums: u64,
    /// Phrases tronquées, trop longues, sans somme de contrôle ou à caractère interdit.
    pub malformed: u64,
    pub ubx_frames: u64,
    pub rtcm_frames: u64,
    /// Octets hors phrase et hors trame (bruit, texte non NMEA).
    pub skipped_bytes: u64,
}

#[derive(Debug, Default)]
pub struct Demux {
    buf: Vec<u8>,
    pub stats: DemuxStats,
}

enum Scan {
    /// Il faut plus d'octets.
    Incomplete,
    /// Élément complet de `len` octets.
    Done(usize),
    /// Pas un élément : avancer de `n` octets.
    Skip(usize),
}

impl Demux {
    pub fn new() -> Self {
        Self::default()
    }

    /// Octets en attente d'un élément incomplet.
    pub fn pending(&self) -> usize {
        self.buf.len()
    }

    /// Pousse des octets et rend les éléments complets.
    pub fn push(&mut self, data: &[u8]) -> Vec<Item> {
        self.buf.extend_from_slice(data);
        let buf = std::mem::take(&mut self.buf);
        let mut out = Vec::new();
        let mut pos = 0;
        while pos < buf.len() {
            let b = &buf[pos..];
            match b[0] {
                b'$' => match scan_nmea(b) {
                    Scan::Incomplete => break,
                    Scan::Skip(n) => {
                        self.stats.malformed += 1;
                        pos += n;
                    }
                    Scan::Done(n) => {
                        match validate_nmea(&b[..n]) {
                            Ok(s) => {
                                self.stats.nmea_sentences += 1;
                                out.push(Item::Nmea(s));
                            }
                            Err(true) => self.stats.bad_checksums += 1,
                            Err(false) => self.stats.malformed += 1,
                        }
                        pos += n;
                    }
                },
                0xD3 => match scan_rtcm(b) {
                    Scan::Incomplete => break,
                    Scan::Skip(n) => {
                        self.stats.skipped_bytes += n as u64;
                        pos += n;
                    }
                    Scan::Done(n) => {
                        self.stats.rtcm_frames += 1;
                        out.push(Item::Rtcm {
                            msg_type: gnss_codec::frame::msg_type(&b[3..n - 3]),
                            len: n,
                            frame: bytes::Bytes::copy_from_slice(&b[..n]),
                        });
                        pos += n;
                    }
                },
                0xB5 => match scan_ubx(b) {
                    Scan::Incomplete => break,
                    Scan::Skip(n) => {
                        self.stats.skipped_bytes += n as u64;
                        pos += n;
                    }
                    Scan::Done(n) => {
                        self.stats.ubx_frames += 1;
                        out.push(Item::Ubx {
                            class: b[2],
                            id: b[3],
                            len: n,
                        });
                        pos += n;
                    }
                },
                b'\r' | b'\n' => pos += 1,
                _ => {
                    // Saute jusqu'au prochain octet de synchronisation possible.
                    let n = b
                        .iter()
                        .position(|&c| matches!(c, b'$' | 0xD3 | 0xB5 | b'\r' | b'\n'))
                        .unwrap_or(b.len());
                    self.stats.skipped_bytes += n as u64;
                    pos += n;
                }
            }
        }
        self.buf = buf;
        self.buf.drain(..pos);
        out
    }
}

/// `b[0] == '$'`. Cherche la fin de ligne ; s'arrête sur tout octet qui ne peut pas être dans une phrase.
fn scan_nmea(b: &[u8]) -> Scan {
    for (i, &c) in b.iter().enumerate().skip(1) {
        if c == b'\r' || c == b'\n' {
            return Scan::Done(i);
        }
        if c == b'$' || !(0x20..=0x7E).contains(&c) {
            // On reprend sur l'octet fautif : il peut commencer une phrase ou une trame.
            return Scan::Skip(i);
        }
        if i >= MAX_SENTENCE {
            return Scan::Skip(i);
        }
    }
    Scan::Incomplete
}

/// Vérifie `$corps*hh`. `Err(true)` : somme de contrôle fausse ; `Err(false)` : forme invalide.
fn validate_nmea(line: &[u8]) -> Result<String, bool> {
    let star = line.iter().rposition(|&c| c == b'*').ok_or(false)?;
    if star + 3 != line.len() || star < 2 {
        return Err(false);
    }
    let hex = std::str::from_utf8(&line[star + 1..]).map_err(|_| false)?;
    let got = u8::from_str_radix(hex, 16).map_err(|_| false)?;
    if got != checksum(&line[1..star]) {
        return Err(true);
    }
    // Uniquement de l'ASCII imprimable (vérifié par `scan_nmea`).
    String::from_utf8(line.to_vec()).map_err(|_| false)
}

fn scan_rtcm(b: &[u8]) -> Scan {
    if b.len() < 3 {
        return Scan::Incomplete;
    }
    if b[1] & 0xFC != 0 {
        return Scan::Skip(1);
    }
    let len = (((b[1] & 0x03) as usize) << 8) | b[2] as usize;
    let total = len + 6;
    if b.len() < total {
        return Scan::Incomplete;
    }
    let crc = crc24q(&b[..len + 3]);
    let got = ((b[len + 3] as u32) << 16) | ((b[len + 4] as u32) << 8) | b[len + 5] as u32;
    if crc == got {
        Scan::Done(total)
    } else {
        Scan::Skip(1)
    }
}

fn scan_ubx(b: &[u8]) -> Scan {
    if b.len() < 2 {
        return Scan::Incomplete;
    }
    if b[1] != 0x62 {
        return Scan::Skip(1);
    }
    if b.len() < 6 {
        return Scan::Incomplete;
    }
    let len = u16::from_le_bytes([b[4], b[5]]) as usize;
    if len > MAX_UBX_PAYLOAD {
        return Scan::Skip(1);
    }
    let total = len + 8;
    if b.len() < total {
        return Scan::Incomplete;
    }
    let (ck_a, ck_b) = ubx_checksum(&b[2..6 + len]);
    if ck_a == b[6 + len] && ck_b == b[7 + len] {
        Scan::Done(total)
    } else {
        Scan::Skip(1)
    }
}

/// Somme de Fletcher 8 bits de l'UBX (classe, identifiant, longueur, charge).
pub fn ubx_checksum(data: &[u8]) -> (u8, u8) {
    let (mut a, mut b) = (0u8, 0u8);
    for &c in data {
        a = a.wrapping_add(c);
        b = b.wrapping_add(a);
    }
    (a, b)
}

/// Trame UBX complète (utile aux essais et aux simulateurs).
pub fn encode_ubx(class: u8, id: u8, payload: &[u8]) -> Vec<u8> {
    let len = payload.len().min(u16::MAX as usize) as u16;
    let mut v = vec![0xB5, 0x62, class, id];
    v.extend_from_slice(&len.to_le_bytes());
    v.extend_from_slice(&payload[..len as usize]);
    let (a, b) = ubx_checksum(&v[2..]);
    v.push(a);
    v.push(b);
    v
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::nmea::with_checksum;

    /// Générateur pseudo-aléatoire déterministe (xorshift64*), sans dépendance.
    pub struct Rng(u64);
    impl Rng {
        pub fn new(seed: u64) -> Self {
            Self(seed.max(1))
        }
        pub fn next(&mut self) -> u64 {
            self.0 ^= self.0 >> 12;
            self.0 ^= self.0 << 25;
            self.0 ^= self.0 >> 27;
            self.0.wrapping_mul(0x2545_F491_4F6C_DD1D)
        }
        pub fn bytes(&mut self, n: usize) -> Vec<u8> {
            (0..n).map(|_| self.next() as u8).collect()
        }
    }

    fn nmea(items: &[Item]) -> Vec<&str> {
        items
            .iter()
            .filter_map(|i| match i {
                Item::Nmea(s) => Some(s.as_str()),
                _ => None,
            })
            .collect()
    }

    #[test]
    fn nmea_ubx_rtcm_melanges() {
        let gga =
            "$GNGGA,123519.00,4850.14800,N,00220.18400,E,4,12,0.58,67.012,M,46.123,M,1.0,0000*52";
        let mut stream = Vec::new();
        stream.extend_from_slice(b"\x00\xFFbruit");
        stream.extend_from_slice(gga.as_bytes());
        stream.extend_from_slice(b"\r\n");
        stream.extend(encode_ubx(0x01, 0x07, &[0x24; 92])); // NAV-PVT, la charge contient des « $ »
        stream.extend(gnss_codec::encode_frame(&[0x3E, 0xD0, 0x00, 0x24, 0x0A]));
        stream.extend_from_slice(b"$GNGGA,123519.00,4850.148*00\r\n"); // somme fausse
        stream.extend_from_slice(b"$GNGSA,tronqu\x00e*00\r\n"); // octet interdit
        stream.extend_from_slice(
            with_checksum("GNGST,123519.00,0.011,0.012,0.009,45.0,0.010,0.011,0.020").as_bytes(),
        );
        stream.extend_from_slice(b"#BESTNAVA,COM1,0,55.0;SOL_COMPUTED*1f2b3c4d\r\n"); // ASCII Unicore
        let mut d = Demux::new();
        let mut items = Vec::new();
        // Octet par octet, pour éprouver l'incrémental.
        for b in &stream {
            items.extend(d.push(std::slice::from_ref(b)));
        }
        let s = nmea(&items);
        assert_eq!(s.len(), 2, "{s:?}");
        assert_eq!(s[0], gga);
        assert!(s[1].starts_with("$GNGST"));
        assert!(items.contains(&Item::Ubx {
            class: 1,
            id: 7,
            len: 100
        }));
        assert!(items
            .iter()
            .any(|i| matches!(i, Item::Rtcm { msg_type: 1005, .. })));
        assert_eq!(d.stats.bad_checksums, 1);
        assert_eq!(d.stats.malformed, 1);
        assert_eq!((d.stats.ubx_frames, d.stats.rtcm_frames), (1, 1));
        assert!(d.stats.skipped_bytes > 0);
        assert_eq!(d.pending(), 0);
    }

    #[test]
    fn phrase_coupee_puis_completee_et_fin_de_ligne_seule() {
        let mut d = Demux::new();
        assert!(d.push(b"$GPGGA,,,,,,0,,,,,").is_empty());
        let items = d.push(b",,,*66\n$GPGGA,,,,,,0,,,,,,,,*66\r");
        assert_eq!(nmea(&items).len(), 2);
    }

    #[test]
    fn octets_aleatoires_sans_panique_et_memoire_bornee() {
        let mut rng = Rng::new(0x5EED);
        let mut d = Demux::new();
        for _ in 0..2000 {
            let n = (rng.next() % 700) as usize;
            let data = rng.bytes(n);
            let _ = d.push(&data);
            assert!(d.pending() <= MAX_UBX_PAYLOAD + 8 + 1100);
        }
        // Le bruit n'invente pas de phrase.
        assert_eq!(d.stats.nmea_sentences, 0);
    }

    #[test]
    fn phrases_retrouvees_au_milieu_du_bruit() {
        let mut rng = Rng::new(42);
        let sentences: Vec<String> = (0..300)
            .map(|i| {
                with_checksum(&format!(
                    "GNGGA,{:06}.00,4850.148,N,00220.184,E,1,{:02},0.9,67.0,M,46.1,M,,",
                    i % 86400,
                    i % 40
                ))
            })
            .collect();
        let mut stream = Vec::new();
        for s in &sentences {
            // Bruit sans fin de ligne ni « $ » qui pourrait avaler la phrase suivante.
            let len = (rng.next() % 64) as usize;
            let noise: Vec<u8> = rng.bytes(len).into_iter().filter(|b| *b != b'$').collect();
            stream.extend(noise);
            stream.extend_from_slice(b"\r\n");
            stream.extend_from_slice(s.as_bytes());
        }
        stream.extend(vec![0u8; 2048]); // résout les fausses synchronisations en attente
        let mut d = Demux::new();
        let mut got = Vec::new();
        let mut i = 0;
        while i < stream.len() {
            let n = 1 + (rng.next() % 97) as usize;
            let end = (i + n).min(stream.len());
            got.extend(d.push(&stream[i..end]));
            i = end;
        }
        let found = nmea(&got);
        let want: Vec<&str> = sentences.iter().map(|s| s.trim_end()).collect();
        assert_eq!(found, want);
    }
}
