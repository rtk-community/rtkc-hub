//! Flux d'éphémérides du réseau : les éphémérides (1019, 1020, 1041, 1042, 1044, 1045, 1046)
//! reçues de toutes les bases suivies sont dédoublonnées par satellite et numéro de publication,
//! puis publiées sur le caster sous un point de montage (`EPH` par défaut) : chaque nouvelle
//! éphéméride part aussitôt, et le jeu complet est rediffusé périodiquement pour qu'un rover ou
//! une station qui se connecte le reçoive sans attendre.
//!
//! Sert aux bases dont le récepteur ne sort pas d'éphémérides en RTCM (u-blox ZED-X20P en
//! sortie RTCM 3 native) : Station de RTK Community les mêle à sa sortie (entrée « complément »), et
//! les rovers ou le QC du hub y trouvent aussi les éphémérides d'un flux qui n'en porte pas.

use gnss_codec::eph::{ephemeris_id, is_ephemeris, validity_s, EphId};
use gnss_codec::Frame;
use std::collections::HashMap;

/// Une éphéméride connue : trame entière, instant de première vue, dernier envoi.
#[derive(Debug, Clone)]
struct Entry {
    raw: Vec<u8>,
    first_ms: i64,
    last_sent_ms: i64,
}

/// Clé d'une entrée : un satellite n'a qu'une éphéméride courante par type de message.
type Key = (u16, char, u8);

/// Magasin dédoublonné des éphémérides du réseau.
#[derive(Debug, Default)]
pub struct EphStore {
    entries: HashMap<Key, (EphId, Entry)>,
    pub received: u64,
    pub published: u64,
    pub duplicates: u64,
}

/// Cadence de rediffusion du jeu complet (s).
pub const REBROADCAST_S: i64 = 30;

impl EphStore {
    pub fn new() -> Self {
        Self::default()
    }

    /// Une trame reçue d'une base ; rend l'identité si c'est une éphéméride nouvelle (à publier
    /// aussitôt).
    pub fn push(&mut self, f: &Frame, now_ms: i64) -> Option<EphId> {
        let t = f.msg_type();
        if !is_ephemeris(t) {
            return None;
        }
        let id = ephemeris_id(f.payload())?;
        self.received += 1;
        let key = (id.msg_type, id.sys, id.prn);
        match self.entries.get(&key) {
            Some((old, _)) if old.issue == id.issue => {
                self.duplicates += 1;
                None
            }
            _ => {
                self.entries.insert(
                    key,
                    (
                        id,
                        Entry {
                            raw: f.raw.clone(),
                            first_ms: now_ms,
                            last_sent_ms: 0,
                        },
                    ),
                );
                Some(id)
            }
        }
    }

    /// Trames à envoyer maintenant : les nouvelles, plus, toutes les [`REBROADCAST_S`]
    /// secondes, le jeu complet encore valide. Les éphémérides périmées sont oubliées.
    pub fn due(&mut self, now_ms: i64) -> Vec<Vec<u8>> {
        self.entries
            .retain(|_, (id, e)| now_ms - e.first_ms <= validity_s(id.msg_type) as i64 * 1000);
        let mut out = Vec::new();
        for (id, e) in self.entries.values_mut() {
            let fresh = e.last_sent_ms == 0;
            let rebroadcast = now_ms - e.last_sent_ms >= REBROADCAST_S * 1000;
            if fresh || rebroadcast {
                e.last_sent_ms = now_ms;
                out.push(e.raw.clone());
                let _ = id;
            }
        }
        // Ordre stable : par type puis satellite, pour un flux lisible.
        out.sort_by_key(|raw| {
            ephemeris_id(&raw[3..raw.len() - 3])
                .map(|i| (i.msg_type, i.sys, i.prn))
                .unwrap_or((0, ' ', 0))
        });
        self.published += out.len() as u64;
        out
    }

    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Satellites connus, par système.
    pub fn summary(&self) -> std::collections::BTreeMap<char, usize> {
        let mut m = std::collections::BTreeMap::new();
        for (id, _) in self.entries.values() {
            *m.entry(id.sys).or_default() += 1;
        }
        m
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_codec::bits::BitWriter;
    use gnss_codec::{encode_frame, Framer};

    fn eph_1019(prn: u8, iode: u8) -> Frame {
        let mut w = BitWriter::new();
        w.u(1019, 12);
        w.u(prn as u64, 6);
        w.u(2300, 10);
        w.u(0, 4);
        w.u(1, 2);
        w.u(0, 14);
        w.u(iode as u64, 8);
        w.u(prn as u64 * 7 + iode as u64, 64);
        let mut f = Framer::new();
        f.push(&encode_frame(&w.into_bytes()));
        f.next_frame().unwrap()
    }

    #[test]
    fn dedoublonnage_et_rediffusion() {
        let mut s = EphStore::new();
        assert!(s.push(&eph_1019(1, 10), 0).is_some());
        assert!(
            s.push(&eph_1019(1, 10), 100).is_none(),
            "même publication : doublon"
        );
        assert!(s.push(&eph_1019(2, 20), 100).is_some());
        assert!(
            s.push(&eph_1019(1, 11), 200).is_some(),
            "nouvelle publication"
        );
        assert_eq!((s.len(), s.duplicates, s.received), (2, 1, 4));
        let first = s.due(200);
        assert_eq!(first.len(), 2);
        // Rien avant la rediffusion ; puis le jeu complet.
        assert!(s.due(5_000).is_empty());
        assert_eq!(s.due(200 + REBROADCAST_S * 1000).len(), 2);
        // Une éphéméride nouvelle part aussitôt, seule.
        s.push(&eph_1019(3, 1), 40_000);
        assert_eq!(s.due(40_000).len(), 1);
        // Périmée après 4 h.
        assert_eq!(s.due(200 + 4 * 3600 * 1000 + 1).len(), 1);
        assert_eq!(s.summary().get(&'G'), Some(&1));
    }
}
