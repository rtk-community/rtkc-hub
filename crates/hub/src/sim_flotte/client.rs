//! Client NTRIP allégé pour la flotte : une socket, un petit tampon, et un décodeur RTCM en
//! flux qui ne garde que les en-têtes (type, station, époque, position de la 1005). Le client
//! complet du crate `ntrip` garde 16 Kio par connexion : trop pour 10 000 rovers.

use base64::Engine;
use gnss_codec::bits::BitReader;
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;

/// Taille maximale d'un en-tête de réponse.
const MAX_ENTETE: usize = 8 * 1024;

/// Paramètres d'ouverture d'une connexion.
pub struct Ouverture<'a> {
    pub hote: &'a str,
    pub port: u16,
    pub montage: &'a str,
    pub utilisateur: &'a str,
    pub mot_de_passe: &'a str,
    pub agent: &'a str,
    pub gga: &'a str,
    pub ntrip1: bool,
    pub delai: Duration,
}

/// Connexion ouverte : la socket, et le début du flux déjà reçu avec l'en-tête.
pub struct Connexion {
    pub flux: TcpStream,
    pub decodeur: Decodeur,
    pub debut: Vec<u8>,
}

fn sain(s: &str) -> bool {
    !s.bytes().any(|b| b < 0x20 || b == 0x7f)
}

/// Ouvre une connexion et s'abonne. L'erreur est un genre court (clé du rapport).
pub async fn ouvrir(o: &Ouverture<'_>) -> Result<Connexion, &'static str> {
    if !sain(o.montage) || !sain(o.utilisateur) || !sain(o.mot_de_passe) || !sain(o.agent) {
        return Err("requete_invalide");
    }
    let mut flux = match tokio::time::timeout(o.delai, TcpStream::connect((o.hote, o.port))).await {
        Err(_) => return Err("delai_connexion"),
        Ok(Err(e)) => {
            return Err(match e.kind() {
                std::io::ErrorKind::ConnectionRefused => "connexion_refusee",
                _ => "reseau",
            })
        }
        Ok(Ok(s)) => s,
    };
    let _ = flux.set_nodelay(true);
    let auth = base64::engine::general_purpose::STANDARD
        .encode(format!("{}:{}", o.utilisateur, o.mot_de_passe));
    let gga = o.gga.trim_end();
    let mut req = format!(
        "GET /{} HTTP/1.1\r\nHost: {}\r\nUser-Agent: {}\r\nAuthorization: Basic {auth}\r\n",
        o.montage, o.hote, o.agent
    );
    if !o.ntrip1 {
        req.push_str("Ntrip-Version: Ntrip/2.0\r\nConnection: close\r\n");
        if sain(gga) && !gga.is_empty() {
            req.push_str(&format!("Ntrip-GGA: {gga}\r\n"));
        }
    }
    req.push_str("\r\n");
    if sain(gga) && !gga.is_empty() {
        // Le caster d'origine relit la GGA sur la connexion, en v1 comme en v2.
        req.push_str(gga);
        req.push_str("\r\n");
    }
    let lire = async {
        flux.write_all(req.as_bytes())
            .await
            .map_err(|_| "ecriture")?;
        lire_entete(&mut flux).await
    };
    let (entete, reste) = match tokio::time::timeout(o.delai, lire).await {
        Err(_) => return Err("delai_entete"),
        Ok(r) => r?,
    };
    let chunked = analyser_entete(&entete)?;
    Ok(Connexion {
        flux,
        decodeur: Decodeur::new(chunked),
        debut: reste,
    })
}

/// Lit jusqu'à la fin de l'en-tête ; rend l'en-tête et les octets reçus après.
async fn lire_entete(flux: &mut TcpStream) -> Result<(String, Vec<u8>), &'static str> {
    let mut acc: Vec<u8> = Vec::with_capacity(256);
    let mut tmp = [0u8; 512];
    loop {
        let n = flux.read(&mut tmp).await.map_err(|_| "reseau")?;
        if n == 0 {
            return Err(if acc.is_empty() {
                "fermee_sans_reponse"
            } else {
                "entete_invalide"
            });
        }
        acc.extend_from_slice(&tmp[..n]);
        if acc.starts_with(b"ICY 200") {
            if let Some(i) = trouver(&acc, b"\r\n") {
                // Ligne vide facultative : le décodeur RTCM l'ignore de toute façon.
                let fin = if acc[i + 2..].starts_with(b"\r\n") {
                    i + 4
                } else {
                    i + 2
                };
                let tete = String::from_utf8_lossy(&acc[..i]).into_owned();
                return Ok((tete, acc[fin..].to_vec()));
            }
        } else if let Some(i) = trouver(&acc, b"\r\n\r\n") {
            let tete = String::from_utf8_lossy(&acc[..i]).into_owned();
            return Ok((tete, acc[i + 4..].to_vec()));
        }
        if acc.len() > MAX_ENTETE {
            return Err("entete_invalide");
        }
    }
}

fn trouver(h: &[u8], aiguille: &[u8]) -> Option<usize> {
    h.windows(aiguille.len()).position(|w| w == aiguille)
}

/// Statut de la réponse ; rend `true` si le corps est en `chunked`.
pub fn analyser_entete(entete: &str) -> Result<bool, &'static str> {
    let mut lignes = entete.lines();
    let premiere = lignes.next().unwrap_or("");
    if premiere.starts_with("ICY 200") {
        return Ok(false);
    }
    if premiere.starts_with("SOURCETABLE") {
        return Err("montage_404");
    }
    if premiere.starts_with("ERROR - Bad Password") {
        return Err("auth_401");
    }
    let Some(reste) = premiere.strip_prefix("HTTP/1.") else {
        return Err("entete_invalide");
    };
    let statut: u16 = reste.get(2..5).and_then(|s| s.parse().ok()).unwrap_or(0);
    let mut chunked = false;
    for l in lignes {
        if let Some((k, v)) = l.split_once(':') {
            let k = k.trim().to_ascii_lowercase();
            if k == "transfer-encoding" && v.trim().eq_ignore_ascii_case("chunked") {
                chunked = true;
            }
            if k == "content-type" && v.contains("sourcetable") {
                return Err("montage_404");
            }
        }
    }
    match statut {
        200 => Ok(chunked),
        401 | 403 => Err("auth_401"),
        404 => Err("montage_404"),
        409 => Err("conflit_409"),
        503 => Err("indisponible_503"),
        _ => Err("statut_http_autre"),
    }
}

/// Ce que le décodeur a vu d'une trame RTCM.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TrameVue {
    pub type_msg: u16,
    pub station: u16,
    /// Époque MSM ramenée au temps de la semaine GPS (ms), si la trame en porte une.
    pub epoque_gps_ms: Option<u32>,
    /// Position ECEF de l'ARP (1005, 1006), m.
    pub arp: Option<[f64; 3]>,
}

/// Événement du décodeur.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Vu {
    Trame(TrameVue),
    CrcFaux,
}

/// Désenveloppe le corps `chunked` et découpe les trames RTCM, octet par octet, sans garder
/// plus que les 24 premiers octets de chaque trame.
#[derive(Clone, Debug)]
pub struct Decodeur {
    chunk: Option<Chunk>,
    rtcm: Rtcm,
}

#[derive(Clone, Copy, Debug)]
enum Chunk {
    Taille { val: usize, chiffres: u8 },
    Extension { val: usize },
    Donnees(usize),
    Fini,
}

impl Decodeur {
    pub fn new(chunked: bool) -> Self {
        Decodeur {
            chunk: chunked.then_some(Chunk::Taille {
                val: 0,
                chiffres: 0,
            }),
            rtcm: Rtcm::default(),
        }
    }

    /// Le corps `chunked` est terminé (bloc de taille nulle).
    pub fn termine(&self) -> bool {
        matches!(self.chunk, Some(Chunk::Fini))
    }

    pub fn pousser(&mut self, data: &[u8], f: &mut impl FnMut(Vu)) {
        let Some(mut etat) = self.chunk else {
            self.rtcm.pousser(data, f);
            return;
        };
        let mut i = 0;
        while i < data.len() {
            match etat {
                Chunk::Fini => break,
                Chunk::Donnees(reste) if reste > 0 => {
                    let n = reste.min(data.len() - i);
                    self.rtcm.pousser(&data[i..i + n], f);
                    i += n;
                    etat = Chunk::Donnees(reste - n);
                }
                Chunk::Donnees(_) => {
                    // CR LF de fin de bloc, puis la taille suivante.
                    etat = Chunk::Taille {
                        val: 0,
                        chiffres: 0,
                    };
                }
                Chunk::Taille { val, chiffres } => {
                    let b = data[i];
                    i += 1;
                    etat = match (b as char).to_digit(16) {
                        Some(d) => Chunk::Taille {
                            val: val.saturating_mul(16).saturating_add(d as usize),
                            chiffres: chiffres.saturating_add(1),
                        },
                        None if b == b';' => Chunk::Extension { val },
                        None if b == b'\n' && chiffres > 0 => {
                            if val == 0 {
                                Chunk::Fini
                            } else {
                                Chunk::Donnees(val)
                            }
                        }
                        // CR, ligne vide : ignorés.
                        None => Chunk::Taille { val, chiffres },
                    };
                }
                Chunk::Extension { val } => {
                    let b = data[i];
                    i += 1;
                    if b == b'\n' {
                        etat = if val == 0 {
                            Chunk::Fini
                        } else {
                            Chunk::Donnees(val)
                        };
                    }
                }
            }
        }
        self.chunk = Some(etat);
    }
}

/// Découpeur RTCM 3 en flux, avec vérification du CRC-24Q.
#[derive(Clone, Debug, Default)]
struct Rtcm {
    etat: u8,
    longueur: usize,
    recu: usize,
    tete: [u8; 24],
    crc: u32,
    crc_recu: u32,
    n_crc: u8,
}

fn crc24q_octet(crc: u32, b: u8) -> u32 {
    let mut crc = crc ^ ((b as u32) << 16);
    for _ in 0..8 {
        crc <<= 1;
        if crc & 0x100_0000 != 0 {
            crc ^= 0x186_4CFB;
        }
    }
    crc & 0xFF_FFFF
}

impl Rtcm {
    fn pousser(&mut self, data: &[u8], f: &mut impl FnMut(Vu)) {
        for &b in data {
            match self.etat {
                0 => {
                    if b == 0xD3 {
                        self.crc = crc24q_octet(0, b);
                        self.etat = 1;
                    }
                }
                1 => {
                    if b & 0xFC != 0 {
                        // Pas un début de trame : on resynchronise.
                        if b == 0xD3 {
                            self.crc = crc24q_octet(0, b);
                        } else {
                            self.etat = 0;
                        }
                    } else {
                        self.longueur = ((b & 0x03) as usize) << 8;
                        self.crc = crc24q_octet(self.crc, b);
                        self.etat = 2;
                    }
                }
                2 => {
                    self.longueur |= b as usize;
                    self.crc = crc24q_octet(self.crc, b);
                    self.recu = 0;
                    self.tete = [0; 24];
                    self.etat = if self.longueur == 0 { 4 } else { 3 };
                    self.n_crc = 0;
                    self.crc_recu = 0;
                }
                3 => {
                    if self.recu < self.tete.len() {
                        self.tete[self.recu] = b;
                    }
                    self.recu += 1;
                    self.crc = crc24q_octet(self.crc, b);
                    if self.recu >= self.longueur {
                        self.etat = 4;
                    }
                }
                _ => {
                    self.crc_recu = (self.crc_recu << 8) | b as u32;
                    self.n_crc += 1;
                    if self.n_crc == 3 {
                        self.etat = 0;
                        if self.crc_recu == self.crc {
                            if let Some(t) = lire_tete(&self.tete, self.longueur) {
                                f(Vu::Trame(t));
                            }
                        } else {
                            f(Vu::CrcFaux);
                        }
                    }
                }
            }
        }
    }
}

/// Système d'un message MSM (1071 à 1137) : décalage à ajouter pour revenir au temps GPS (ms).
fn decalage_msm(t: u16) -> Option<i64> {
    match t {
        1071..=1077 | 1091..=1097 | 1101..=1107 | 1111..=1117 => Some(0),
        // BeiDou : BDT = GPST − 14 s.
        1121..=1127 => Some(14_000),
        // GLONASS (1081-1087) : jour et heure de Moscou, non repris ici.
        _ => None,
    }
}

const SEMAINE_MS: i64 = 7 * 86_400_000;

fn lire_tete(tete: &[u8; 24], longueur: usize) -> Option<TrameVue> {
    let utile = &tete[..longueur.min(tete.len())];
    let mut r = BitReader::new(utile);
    let type_msg = r.u(12)? as u16;
    let station = r.u(12).unwrap_or(0) as u16;
    let mut v = TrameVue {
        type_msg,
        station,
        epoque_gps_ms: None,
        arp: None,
    };
    if let Some(dec) = decalage_msm(type_msg) {
        if let Some(e) = r.u(30) {
            v.epoque_gps_ms = Some((e as i64 + dec).rem_euclid(SEMAINE_MS) as u32);
        }
    } else if type_msg == 1005 || type_msg == 1006 {
        let mut r = BitReader::new(utile);
        r.skip(34)?;
        let x = r.i(38)?;
        r.skip(2)?;
        let y = r.i(38)?;
        r.skip(2)?;
        let z = r.i(38)?;
        v.arp = Some([x as f64 * 1e-4, y as f64 * 1e-4, z as f64 * 1e-4]);
    }
    Some(v)
}

/// Âge de la correction (ms) : temps GPS courant moins l'époque de la trame, ramené dans la
/// semaine (une époque « dans le futur » donne un âge négatif : horloges désaccordées).
pub fn age_ms(epoque_gps_ms: u32, maintenant_gps_ms: i64) -> i64 {
    let mut d = (maintenant_gps_ms - epoque_gps_ms as i64).rem_euclid(SEMAINE_MS);
    if d > SEMAINE_MS / 2 {
        d -= SEMAINE_MS;
    }
    d
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_codec::bits::BitWriter;
    use gnss_codec::encode_frame;
    use gnss_codec::station::{encode_1005, StationPosition};

    fn msm(t: u16, station: u16, epoque: u32) -> Vec<u8> {
        let mut w = BitWriter::new();
        w.u(t as u64, 12);
        w.u(station as u64, 12);
        w.u(epoque as u64, 30);
        w.u(0, 30);
        encode_frame(&w.into_bytes())
    }

    fn tout(dec: &mut Decodeur, data: &[u8]) -> Vec<Vu> {
        let mut v = Vec::new();
        dec.pousser(data, &mut |x| v.push(x));
        v
    }

    #[test]
    fn decode_1005_et_msm_octet_par_octet() {
        let pos = StationPosition {
            msg_type: 1005,
            station_id: 321,
            x: 4_500_000.125,
            y: 300_000.5,
            z: -4_400_000.25,
            ..Default::default()
        };
        let mut flux = vec![0x00, 0xD3, 0xFF, b'\r', b'\n'];
        flux.extend(encode_frame(&encode_1005(&pos)));
        flux.extend(msm(1074, 321, 123_456));
        flux.extend(msm(1124, 321, 1000));
        let mut dec = Decodeur::new(false);
        let mut vus = Vec::new();
        for b in &flux {
            dec.pousser(std::slice::from_ref(b), &mut |x| vus.push(x));
        }
        assert_eq!(vus.len(), 3, "{vus:?}");
        let Vu::Trame(a) = vus[0] else { panic!() };
        assert_eq!((a.type_msg, a.station), (1005, 321));
        let arp = a.arp.unwrap();
        assert!((arp[0] - 4_500_000.125).abs() < 1e-3);
        assert!((arp[2] + 4_400_000.25).abs() < 1e-3);
        let Vu::Trame(b) = vus[1] else { panic!() };
        assert_eq!(b.epoque_gps_ms, Some(123_456));
        let Vu::Trame(c) = vus[2] else { panic!() };
        assert_eq!(c.epoque_gps_ms, Some(15_000));
    }

    #[test]
    fn crc_faux_signale_puis_resynchronise() {
        let mut f = msm(1074, 1, 5);
        let n = f.len();
        f[n - 1] ^= 0xFF;
        f.extend(msm(1074, 2, 6));
        let vus = tout(&mut Decodeur::new(false), &f);
        assert_eq!(vus[0], Vu::CrcFaux);
        assert!(matches!(vus[1], Vu::Trame(t) if t.station == 2));
    }

    #[test]
    fn corps_chunked_coupe_n_importe_ou() {
        let a = msm(1074, 7, 1);
        let b = msm(1094, 7, 2);
        let mut corps = Vec::new();
        corps.extend(format!("{:x}\r\n", a.len() + 3).as_bytes());
        corps.extend(&a);
        corps.extend(&b[..3]);
        corps.extend(b"\r\n");
        corps.extend(format!("{:X};ext=1\r\n", b.len() - 3).as_bytes());
        corps.extend(&b[3..]);
        corps.extend(b"\r\n0\r\n\r\n");
        for coupe in 1..corps.len() {
            let mut dec = Decodeur::new(true);
            let mut v = tout(&mut dec, &corps[..coupe]);
            v.extend(tout(&mut dec, &corps[coupe..]));
            assert_eq!(v.len(), 2, "coupe {coupe}");
            assert!(dec.termine());
        }
    }

    #[test]
    fn entetes_et_ages() {
        assert_eq!(analyser_entete("ICY 200 OK"), Ok(false));
        assert_eq!(
            analyser_entete("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked"),
            Ok(true)
        );
        assert_eq!(
            analyser_entete("HTTP/1.1 401 Unauthorized"),
            Err("auth_401")
        );
        assert_eq!(
            analyser_entete("HTTP/1.1 404 Not Found"),
            Err("montage_404")
        );
        assert_eq!(analyser_entete("SOURCETABLE 200 OK"), Err("montage_404"));
        assert_eq!(analyser_entete("bonjour"), Err("entete_invalide"));
        assert_eq!(age_ms(1000, 1500), 500);
        assert_eq!(age_ms(SEMAINE_MS as u32 - 200, 300), 500);
        assert_eq!(age_ms(2000, 1500), -500);
    }
}
