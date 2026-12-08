//! Service au contrat que le caster attend de vbsd, sans le remplacer.
//!
//! Le caster ouvre `GET /<lat>/<lon>/<alt>?c=<id>` et renvoie ensuite les phrases GGA du rover
//! sur la même connexion. Une réponse 404 (en-têtes `X-VBS-Rule` et `X-VBS-Reason`) le fait
//! servir la base la plus proche. On ne décide pas à la place de vbsd : ce binaire est un autre
//! processus, sur une autre adresse, éteint tant qu'on ne le lance pas.
//!
//! La synthèse est celle de la tuile (pas de 0,05°, comme la doublure), l'indicateur de qualité
//! est celui de la position exacte (l'URL, ou la GGA si elle est déjà dans la requête).
//!
//! [`ecouter_avec_etat`] écrit en plus l'état du moteur pour le hub (contrat 22, voir
//! [`crate::etat_service`]) : le réseau en mémoire et les rovers servis, sans rien de personnel.

use std::collections::BTreeMap;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::{Arc, Mutex, RwLock};
use std::time::Duration;

use gnss_codec::nmea::parse_gga;
use gnss_engine::eph::NavStore;
use gnss_engine::models::Geodetic;
use gnss_engine::netrtk::{NetConfig, NetCore, NetEpoch, NetStation};
use gnss_engine::obs::{EpochObs, Msm7Encoder};
use gnss_engine::sim::SimConfig;
use gnss_engine::simatmo::IonoRays;
use gnss_engine::simnet::{self, NetReceiver, NetworkConfig};

use crate::etat_service::{self as es, Ecrivain, RoverVu};
use crate::geometrie::{coordonnees, Plan};
use crate::{juger, servir, Decision, Demande, Methode, Motif, Qualite};

/// Pas de la tuile, le même que la doublure de vbsd (degrés).
pub const TUILE_DEG: f64 = 0.05;

/// Une époque du réseau, prête à répondre.
pub struct Memoire {
    pub core: NetCore,
    pub epoch: NetEpoch,
    pub nav: NavStore,
    pub coords: Vec<(f64, f64)>,
    pub plan: Plan,
    pub bases: Vec<Option<EpochObs>>,
}

/// Triangle simulé déjà fixé, et la position d'un rover à l'intérieur. Sert à la démonstration
/// `gnss-vrs simule` et à l'essai du contrat. Ce n'est pas le réseau réel.
pub struct Exemple {
    pub memoire: Memoire,
    /// Première époque, avant toute voie étroite.
    pub debut: NetEpoch,
    pub lat_deg: f64,
    pub lon_deg: f64,
    pub alt_m: f64,
}

/// Trois bases, côté ~52 km, rover à (3 km, −2 km) du centre. `None` si rien n'est servable.
pub fn reseau_triangle() -> Option<Exemple> {
    let centre = Geodetic {
        lat: 43.6_f64.to_radians(),
        lon: 1.4_f64.to_radians(),
        h: 150.0,
    };
    let world = SimConfig {
        duration_s: 1_200.0,
        interval_s: 30.0,
        seed: 42,
        noise_code: 0.0,
        noise_phase: 0.0,
        tides: false,
        windup: true,
        clk_rcv_s: 0.0,
        clk_rcv_drift: 0.0,
        ..Default::default()
    };
    let mut cfg = NetworkConfig::new(centre, world);
    cfg.atmosphere.iono.rays = IonoRays::Parallel;
    cfg.atmosphere.iono.bump = None;
    cfg.atmosphere.iono.wave = None;
    let atmo = cfg.atmosphere;
    let cote = 30.0 * 3f64.sqrt();
    for (k, (e, n)) in simnet::triangle(cote).iter().enumerate() {
        cfg.receivers.push(NetReceiver::base(
            &format!("B{:03}", k + 1),
            atmo.geodetic_at(*e, *n, 150.0),
        ));
    }
    for r in &mut cfg.receivers {
        r.clock_s = Some(0.0);
    }
    let point = atmo.geodetic_at(3.0, -2.0, 150.0);
    let run = simnet::simulate(&cfg);
    let stations: Vec<NetStation> = cfg
        .receivers
        .iter()
        .map(|r| NetStation::new(&r.name, r.marker.to_ecef()))
        .collect();
    let mut core = NetCore::new(NetConfig::default(), stations);
    let n = run.receivers.iter().map(|r| r.truth.len()).min()?;
    if n == 0 {
        return None;
    }
    let mut debut = None;
    let mut dernier = None;
    for k in 0..n {
        let t = run.receivers[0].truth[k].t;
        let obs: Vec<Option<&EpochObs>> = run
            .receivers
            .iter()
            .map(|r| r.obs.iter().find(|o| o.t.diff(t).abs() < 1e-3))
            .collect();
        let ep = core.process(t, &obs, &run.nav);
        if k == 0 {
            debut = Some(ep.clone());
        }
        let bases: Vec<Option<EpochObs>> = obs.into_iter().map(|o| o.cloned()).collect();
        dernier = Some((ep, bases));
    }
    if !core.links.iter().all(|l| l.stats.first_nl_s.is_some()) {
        return None;
    }
    let (epoch, bases) = dernier?;
    let debut = debut?;
    let marqueurs: Vec<_> = core.stations.iter().map(|s| s.marker).collect();
    let plan = Plan::du_reseau(&marqueurs)?;
    let coords = coordonnees(&plan, &marqueurs);
    Some(Exemple {
        memoire: Memoire {
            core,
            epoch,
            nav: run.nav,
            coords,
            plan,
            bases,
        },
        debut,
        lat_deg: point.lat.to_degrees(),
        lon_deg: point.lon.to_degrees(),
        alt_m: point.h,
    })
}

/// Ce que la première requête a demandé.
#[derive(Debug, Clone, Copy)]
pub struct Position {
    pub lat_deg: f64,
    pub lon_deg: f64,
    pub alt_m: f64,
    pub ntrip1: bool,
    /// Vrai si une phrase GGA, déjà dans la requête, a pris le pas sur l'URL.
    pub depuis_gga: bool,
}

/// Lecture de la requête du caster.
#[derive(Debug)]
pub enum Lecture {
    /// `GET /` : table des sources, comme vbsd.
    Table {
        ntrip1: bool,
    },
    Point(Position),
    /// Chemin qui n'est pas `/lat/lon/alt`.
    Chemin {
        ntrip1: bool,
    },
}

/// Latitudes et longitudes de la tuile qui contient le point (degrés).
pub fn tuile(lat_deg: f64, lon_deg: f64) -> (f64, f64) {
    (
        (lat_deg / TUILE_DEG).round() * TUILE_DEG,
        (lon_deg / TUILE_DEG).round() * TUILE_DEG,
    )
}

/// Identifiant de station RTCM (12 bits, jamais 0), stable pour une tuile, différent d'une
/// tuile à l'autre.
pub fn identifiant_tuile(lat_deg: f64, lon_deg: f64) -> u16 {
    let (la, lo) = tuile(lat_deg, lon_deg);
    let ilat = (la / TUILE_DEG).round() as i64;
    let ilon = (lo / TUILE_DEG).round() as i64;
    let h = (ilat as u64).wrapping_mul(0x9E37_79B9_7F4A_7C15)
        ^ (ilon as u64).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    ((h % 4094) as u16) + 1
}

/// Analyse la requête HTTP, en-têtes compris. Une GGA placée après la ligne vide l'emporte
/// sur les coordonnées de l'URL.
pub fn lire(requete: &str) -> Lecture {
    let mut lignes = requete.split('\n');
    let premiere = lignes.next().unwrap_or("").trim();
    let mut ntrip1 = true;
    let mut gga = None;
    let mut apres = false;
    for ligne in lignes {
        let ligne = ligne.trim();
        if ligne.is_empty() {
            apres = true;
            continue;
        }
        if !apres && ligne.to_ascii_lowercase().starts_with("ntrip-version:") {
            ntrip1 = false;
        }
        if apres {
            if let Some(g) = parse_gga(ligne) {
                gga = Some(g);
                break;
            }
        }
    }
    let mut mots = premiere.split_whitespace();
    if mots.next() != Some("GET") {
        return Lecture::Chemin { ntrip1 };
    }
    let uri = mots.next().unwrap_or("/");
    let chemin = uri.split('?').next().unwrap_or("/").trim_start_matches('/');
    if chemin.is_empty() {
        return Lecture::Table { ntrip1 };
    }
    let morceaux: Vec<&str> = chemin.split('/').collect();
    if morceaux.len() < 2 {
        return Lecture::Chemin { ntrip1 };
    }
    let lat: f64 = match morceaux[0].parse() {
        Ok(v) if (-90.0..=90.0).contains(&v) => v,
        _ => return Lecture::Chemin { ntrip1 },
    };
    let lon: f64 = match morceaux[1].parse() {
        Ok(v) if (-180.0..=180.0).contains(&v) => v,
        _ => return Lecture::Chemin { ntrip1 },
    };
    let mut alt = morceaux
        .get(2)
        .and_then(|s| s.parse().ok())
        .unwrap_or(100.0);
    let mut depuis_gga = false;
    if let Some(g) = gga {
        depuis_gga = true;
        // La phrase l'emporte : c'est la position que le rover vient d'envoyer.
        let lat = g.lat;
        let lon = g.lon;
        if let Some(h) = g.alt_m {
            alt = h;
        }
        return Lecture::Point(Position {
            lat_deg: lat,
            lon_deg: lon,
            alt_m: alt,
            ntrip1,
            depuis_gga,
        });
    }
    if !alt.is_finite() {
        return Lecture::Chemin { ntrip1 };
    }
    Lecture::Point(Position {
        lat_deg: lat,
        lon_deg: lon,
        alt_m: alt,
        ntrip1,
        depuis_gga,
    })
}

/// Réponse HTTP, avant sérialisation.
pub struct Reponse {
    pub statut: u16,
    pub ntrip1: bool,
    pub regle: &'static str,
    pub raison: String,
    pub qualite: Option<Qualite>,
    pub rtcm: Vec<u8>,
    pub station_id: u16,
    pub tuile_lat_deg: f64,
    pub tuile_lon_deg: f64,
}

/// Décide pour `pos` et, si l'on sert, encode la tuile. L'encodeur n'avance qu'alors.
pub fn repondre(mem: Option<&Memoire>, pos: &Position, encodeur: &mut Msm7Encoder) -> Reponse {
    let (tlat, tlon) = tuile(pos.lat_deg, pos.lon_deg);
    let mut rep = Reponse {
        statut: 404,
        ntrip1: pos.ntrip1,
        regle: "VIDE",
        raison: "pas de reseau".into(),
        qualite: None,
        rtcm: Vec::new(),
        station_id: identifiant_tuile(pos.lat_deg, pos.lon_deg),
        tuile_lat_deg: tlat,
        tuile_lon_deg: tlon,
    };
    let Some(mem) = mem else {
        return rep;
    };
    let Some(exacte) = juger_geo(mem, pos.lat_deg, pos.lon_deg, pos.alt_m, 0) else {
        rep.regle = "VIDE";
        rep.raison = "demande illisible".into();
        return rep;
    };
    rep.qualite = Some(exacte.qualite());
    if let Decision::Refuse { motif, qualite } = &exacte {
        appliquer_motif(&mut rep, *motif, qualite);
        return rep;
    }
    // La tuile peut sortir du triangle alors que le rover est dedans : on ne l'extrapole pas.
    let Some(decision) = juger_geo(mem, tlat, tlon, pos.alt_m, rep.station_id) else {
        rep.regle = "VIDE";
        rep.raison = "tuile illisible".into();
        return rep;
    };
    if let Decision::Refuse { motif, qualite } = &decision {
        appliquer_motif(&mut rep, *motif, qualite);
        rep.raison = format!("tuile : {}", rep.raison);
        return rep;
    }
    let Some(Decision::Sert(faite)) =
        servir_geo(mem, tlat, tlon, pos.alt_m, rep.station_id, encodeur)
    else {
        rep.regle = "VIDE";
        rep.raison = "trame impossible".into();
        return rep;
    };
    rep.statut = 200;
    rep.regle = "VRS";
    rep.raison = "station virtuelle".into();
    rep.rtcm = faite.rtcm;
    rep
}

fn appliquer_motif(rep: &mut Reponse, motif: Motif, qualite: &Qualite) {
    match motif {
        Motif::HorsDuReseau => {
            rep.regle = "HORS";
            rep.raison = "point hors du triangle".into();
        }
        Motif::TriangleOuvert => {
            rep.regle = "OUVERT";
            rep.raison = "triangle non ferme".into();
        }
        Motif::TropPeuDeSatellites => {
            rep.regle = "PEU";
            rep.raison = if qualite.raison.is_empty() {
                "pas assez de satellites".into()
            } else {
                qualite.raison.clone()
            };
        }
    }
}

fn juger_geo(
    mem: &Memoire,
    lat_deg: f64,
    lon_deg: f64,
    alt_m: f64,
    station_id: u16,
) -> Option<Decision> {
    let g = Geodetic {
        lat: lat_deg.to_radians(),
        lon: lon_deg.to_radians(),
        h: alt_m,
    };
    let (est, nord) = mem.plan.projeter_geo(&g);
    let refs: Vec<Option<&EpochObs>> = mem.bases.iter().map(|b| b.as_ref()).collect();
    juger(
        &mem.core,
        &mem.epoch,
        &Demande {
            nav: &mem.nav,
            coords: &mem.coords,
            est_m: est,
            nord_m: nord,
            position: g.to_ecef(),
            bases: &refs,
            station_id,
            hauteur_antenne_m: None,
            methode: Methode::Lineaire,
        },
    )
}

fn servir_geo(
    mem: &Memoire,
    lat_deg: f64,
    lon_deg: f64,
    alt_m: f64,
    station_id: u16,
    encodeur: &mut Msm7Encoder,
) -> Option<Decision> {
    let g = Geodetic {
        lat: lat_deg.to_radians(),
        lon: lon_deg.to_radians(),
        h: alt_m,
    };
    let (est, nord) = mem.plan.projeter_geo(&g);
    let refs: Vec<Option<&EpochObs>> = mem.bases.iter().map(|b| b.as_ref()).collect();
    servir(
        &mem.core,
        &mem.epoch,
        &Demande {
            nav: &mem.nav,
            coords: &mem.coords,
            est_m: est,
            nord_m: nord,
            position: g.to_ecef(),
            bases: &refs,
            station_id,
            hauteur_antenne_m: None,
            methode: Methode::Lineaire,
        },
        encodeur,
    )
}

impl Reponse {
    /// Octets à écrire sur la connexion.
    pub fn octets(&self) -> Vec<u8> {
        if self.statut == 200 && self.ntrip1 {
            let mut v = b"ICY 200 OK\r\n\r\n".to_vec();
            v.extend(&self.rtcm);
            return v;
        }
        if self.statut == 200 {
            let mut t = format!(
                "HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nServer: NTRIP gnss-vrs/0.1\r\nContent-Type: gnss/data\r\nX-VBS-Rule: {}\r\nX-VBS-Station: {}\r\n",
                self.regle, self.station_id
            );
            if let Some(q) = &self.qualite {
                t.push_str(&qualite_entete(q));
            }
            t.push_str("\r\n");
            let mut v = t.into_bytes();
            v.extend(&self.rtcm);
            return v;
        }
        let mut t = format!(
            "HTTP/1.1 {} Not Found\r\nNtrip-Version: Ntrip/2.0\r\nServer: NTRIP gnss-vrs/0.1\r\nX-VBS-Rule: {}\r\nX-VBS-Reason: {}\r\nContent-Length: 0\r\nConnection: close\r\n",
            self.statut, self.regle, self.raison
        );
        if let Some(q) = &self.qualite {
            t.push_str(&qualite_entete(q));
        }
        t.push_str("\r\n");
        t.into_bytes()
    }
}

fn qualite_entete(q: &Qualite) -> String {
    format!(
        "X-VBS-Quality: interieur={};ferme={};n_sat={};fermes_min={};sigma_iono_m={:.4};sigma_nondisp_m={:.4};sigma_tropo_m={:.4};triangle={};ancrage={}\r\n",
        u8::from(q.interieur),
        u8::from(q.ferme),
        q.n_sat,
        q.fermes_min,
        q.sigma_iono_m,
        q.sigma_nondisp_m,
        q.sigma_tropo_m,
        q.triangle.map(|t| t.to_string()).unwrap_or_else(|| "-".into()),
        q.ancrage.map(|t| t.to_string()).unwrap_or_else(|| "-".into()),
    )
}

/// `GET /` : la table, comme la doublure.
pub fn sourcetable() -> Vec<u8> {
    b"SOURCETABLE 200 OK\r\nServer: NTRIP gnss-vrs/0.1\r\nContent-Type: text/plain\r\n\r\n\
STR;<LAT>/<LON>/<ALT>;VRS;RTCM 3.3;1005(1),1077(1),1097(1);2;GPS+GAL;VRS;XX;0.00;0.00;1;1;gnss-vrs;none;B;N;3000;\r\n\
ENDSOURCETABLE\r\n"
        .to_vec()
}

/// Rovers servis en ce moment, par session (état du moteur).
pub type Registre = Arc<Mutex<BTreeMap<String, RoverVu>>>;

/// Inscription d'un rover servi : retirée du registre quand la connexion se termine.
struct Inscription<'a> {
    registre: &'a Registre,
    session: String,
}

impl Inscription<'_> {
    fn modifier(&self, f: impl FnOnce(&mut RoverVu)) {
        let mut r = self.registre.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(v) = r.get_mut(&self.session) {
            f(v);
        }
    }
}

impl Drop for Inscription<'_> {
    fn drop(&mut self) {
        let mut r = self.registre.lock().unwrap_or_else(|e| e.into_inner());
        r.remove(&self.session);
    }
}

/// Heure des mesures en mémoire (s Unix UTC).
fn heure_memoire(mem: &Memoire) -> Option<i64> {
    mem.bases.iter().flatten().next().map(|o| es::unix_de(o.t))
}

fn inscrire<'a>(registre: &'a Registre, mem: Option<&Memoire>, rep: &Reponse) -> Inscription<'a> {
    let mut r = registre.lock().unwrap_or_else(|e| e.into_inner());
    let session = es::session_nouvelle(r.keys().map(String::as_str));
    r.insert(
        session.clone(),
        RoverVu {
            session: session.clone(),
            mode: es::ModeRover::Vbs,
            tuile: Some((rep.station_id, rep.tuile_lat_deg, rep.tuile_lon_deg)),
            regle: es::Regle::Ok,
            servi_par: es::ServiPar::Tuile,
            servi: true,
            depuis: mem
                .and_then(heure_memoire)
                .unwrap_or_else(es::maintenant_unix),
            fixe_annonce: None,
            triangle: rep.qualite.as_ref().and_then(|q| q.triangle),
        },
    );
    Inscription { registre, session }
}

/// L'état du moteur (contrat 22) de `gnss-vrs ecoute|simule` : l'époque en mémoire, sans
/// surveillance des bases ni témoin, et les rovers servis.
pub fn etat_de_la_memoire(
    mem: Option<&Memoire>,
    rovers: &[RoverVu],
    suivi: &mut es::Suivi,
) -> es::EtatReseau {
    let epoque = mem.and_then(heure_memoire);
    let maillage = match mem {
        Some(m) => {
            let muettes: Vec<bool> = m.bases.iter().map(Option::is_none).collect();
            suivi.maillage(&es::EntreeReseau {
                core: &m.core,
                epoch: Some(&m.epoch),
                surveillance: None,
                muettes: &muettes,
                t: epoque.unwrap_or_else(es::maintenant_unix),
            })
        }
        None => es::EtatMaillage::vide(),
    };
    let reglages = es::ReglagesEtat {
        mode: es::Mode::Tuiles,
        tuile_km: None,
        pente_max_cm: None,
        refus_avant_renvoi_s: None,
        tuiles: Some(es::geometrie_grille_degres()),
    };
    let mut e = suivi.etat(epoque, reglages, maillage);
    e.tuiles = es::tuiles_des_rovers(rovers, mem.map(|m| &m.core));
    let flux_tuiles = e.tuiles.iter().filter(|t| t.servie).count();
    e.charge = suivi.charge(rovers.len(), flux_tuiles, 0);
    e.rovers = es::rovers_etat(rovers);
    e
}

/// Traite une connexion. `None` : aucune époque, réponse 404 règle VIDE.
pub fn traiter(flux: TcpStream, mem: Option<&Memoire>) -> std::io::Result<()> {
    traiter_inscrit(flux, mem, None)
}

/// [`traiter`], et le rover servi est inscrit dans `registre` le temps de sa connexion.
pub fn traiter_inscrit(
    mut flux: TcpStream,
    mem: Option<&Memoire>,
    registre: Option<&Registre>,
) -> std::io::Result<()> {
    flux.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut buf = Vec::new();
    let mut tmp = [0u8; 1024];
    while !buf.windows(4).any(|w| w == b"\r\n\r\n") && buf.len() < 8192 {
        match flux.read(&mut tmp) {
            Ok(0) => break,
            Ok(n) => buf.extend_from_slice(&tmp[..n]),
            Err(e)
                if e.kind() == std::io::ErrorKind::TimedOut
                    || e.kind() == std::io::ErrorKind::WouldBlock =>
            {
                break;
            }
            Err(e) => return Err(e),
        }
    }
    let texte = String::from_utf8_lossy(&buf);
    match lire(&texte) {
        Lecture::Table { .. } => flux.write_all(&sourcetable())?,
        Lecture::Chemin { ntrip1 } => {
            let rep = Reponse {
                statut: 404,
                ntrip1,
                regle: "CHEMIN",
                raison: "le chemin doit etre /LAT/LON/ALT".into(),
                qualite: None,
                rtcm: Vec::new(),
                station_id: 0,
                tuile_lat_deg: 0.0,
                tuile_lon_deg: 0.0,
            };
            flux.write_all(&rep.octets())?;
        }
        Lecture::Point(pos) => {
            let mut encodeur = Msm7Encoder::new();
            let rep = repondre(mem, &pos, &mut encodeur);
            let sert = rep.statut == 200;
            flux.write_all(&rep.octets())?;
            if !sert {
                return Ok(());
            }
            let inscription = registre.map(|r| inscrire(r, mem, &rep));
            // La GGA suivante peut changer de tuile. Avec une seule époque en mémoire, on la
            // réécrit à la nouvelle tuile ; un flux vivant remplacerait l'époque entre-temps.
            flux.set_read_timeout(Some(Duration::from_millis(200)))?;
            let mut suite = Vec::new();
            match flux.read(&mut tmp) {
                Ok(n) if n > 0 => suite.extend_from_slice(&tmp[..n]),
                _ => return Ok(()),
            }
            let suite = String::from_utf8_lossy(&suite);
            let Some(g) = suite.lines().find_map(parse_gga) else {
                return Ok(());
            };
            let (tlat, tlon) = tuile(g.lat, g.lon);
            if (tlat - rep.tuile_lat_deg).abs() < 1e-9 && (tlon - rep.tuile_lon_deg).abs() < 1e-9 {
                return Ok(());
            }
            let suiv = Position {
                lat_deg: g.lat,
                lon_deg: g.lon,
                alt_m: g.alt_m.unwrap_or(pos.alt_m),
                ntrip1: pos.ntrip1,
                depuis_gga: true,
            };
            let rep2 = repondre(mem, &suiv, &mut encodeur);
            if rep2.statut == 200 {
                if let Some(i) = inscription.as_ref() {
                    i.modifier(|v| {
                        v.tuile = Some((rep2.station_id, rep2.tuile_lat_deg, rep2.tuile_lon_deg));
                        v.triangle = rep2.qualite.as_ref().and_then(|q| q.triangle);
                    });
                }
                flux.write_all(&rep2.rtcm)?;
            } else {
                let _ = flux.shutdown(std::net::Shutdown::Both);
            }
        }
    }
    Ok(())
}

/// Écoute `adresse` (par exemple `127.0.0.1:2102`) et répond avec la mémoire partagée.
/// `None` dans le verrou : 404, règle VIDE. Ne revient pas.
pub fn ecouter(adresse: &str, memoire: Arc<RwLock<Option<Memoire>>>) -> std::io::Result<()> {
    ecouter_avec_etat(adresse, memoire, None)
}

/// [`ecouter`], et l'état du moteur écrit par `ecrivain` (`--etat-service`), s'il y en a un :
/// une fois par seconde au plus, toutes les `--etat-cadence-s` secondes.
pub fn ecouter_avec_etat(
    adresse: &str,
    memoire: Arc<RwLock<Option<Memoire>>>,
    ecrivain: Option<Ecrivain>,
) -> std::io::Result<()> {
    let prise = TcpListener::bind(adresse)?;
    eprintln!("gnss-vrs écoute sur {}", prise.local_addr()?);
    let registre: Registre = Arc::default();
    if let Some(mut ecrivain) = ecrivain {
        eprintln!(
            "gnss-vrs : état du moteur dans {}, toutes les {} s",
            ecrivain.chemin().display(),
            ecrivain.cadence().as_secs()
        );
        let (memoire, registre) = (Arc::clone(&memoire), Arc::clone(&registre));
        std::thread::spawn(move || {
            let mut suivi = es::Suivi::nouveau();
            loop {
                if ecrivain.du("") {
                    let rovers: Vec<RoverVu> = registre
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .values()
                        .cloned()
                        .collect();
                    let garde = memoire.read().unwrap_or_else(|e| e.into_inner());
                    let etat = etat_de_la_memoire(garde.as_ref(), &rovers, &mut suivi);
                    drop(garde);
                    ecrivain.ecrire(etat, "");
                }
                std::thread::sleep(Duration::from_secs(1));
            }
        });
    }
    for arrivee in prise.incoming() {
        let flux = match arrivee {
            Ok(f) => f,
            Err(e) => {
                eprintln!("gnss-vrs : {e}");
                continue;
            }
        };
        let memoire = Arc::clone(&memoire);
        let registre = Arc::clone(&registre);
        std::thread::spawn(move || {
            let garde = memoire.read().unwrap_or_else(|e| e.into_inner());
            if let Err(e) = traiter_inscrit(flux, garde.as_ref(), Some(&registre)) {
                eprintln!("gnss-vrs : {e}");
            }
        });
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_codec::nmea::{build_gga_full, GgaFields};
    use gnss_codec::station::decode_1005;
    use gnss_codec::Framer;
    use gnss_engine::models::{norm, sub, Geodetic};
    use gnss_engine::netrtk::{ClosureFailure, Stage};
    use std::io::{Read, Write};
    use std::net::TcpStream;
    use std::thread;

    #[test]
    fn la_gga_prend_le_pas_sur_l_url() {
        let gga = build_gga_full(&GgaFields {
            lat: 43.5,
            lon: 1.5,
            alt_m: 200.0,
            utc_hms: (12, 0, 0.0),
            quality: 1,
            nsats: 12,
            hdop: 0.7,
            diff_age_s: None,
        });
        let req = format!(
            "GET /10.0/20.0/100.0?c=1.2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n{gga}\r\n"
        );
        let Lecture::Point(p) = lire(&req) else {
            panic!("pas un point");
        };
        assert!(p.depuis_gga);
        assert!(!p.ntrip1);
        assert!((p.lat_deg - 43.5).abs() < 1e-4, "{}", p.lat_deg);
        assert!((p.lon_deg - 1.5).abs() < 1e-4, "{}", p.lon_deg);
        assert!((p.alt_m - 200.0).abs() < 1e-2, "{}", p.alt_m);
        assert!(matches!(
            lire("GET / HTTP/1.1\r\n\r\n"),
            Lecture::Table { .. }
        ));
        assert!(matches!(
            lire("GET /pas/une/position HTTP/1.1\r\n\r\n"),
            Lecture::Chemin { .. }
        ));
    }

    fn echanger(mem: &Memoire, requete: &str) -> Vec<u8> {
        let prise = TcpListener::bind("127.0.0.1:0").expect("prise");
        let adresse = prise.local_addr().expect("adresse");
        let memoire = Memoire {
            core: mem.core.clone(),
            epoch: mem.epoch.clone(),
            nav: mem.nav.clone(),
            coords: mem.coords.clone(),
            plan: mem.plan,
            bases: mem.bases.clone(),
        };
        thread::spawn(move || {
            let (flux, _) = prise.accept().expect("accept");
            traiter(flux, Some(&memoire)).expect("traiter");
        });
        let mut client = TcpStream::connect(adresse).expect("connexion");
        client
            .set_read_timeout(Some(Duration::from_secs(3)))
            .expect("délai");
        client.write_all(requete.as_bytes()).expect("envoi");
        let mut recu = Vec::new();
        let mut tmp = [0u8; 4096];
        loop {
            match client.read(&mut tmp) {
                Ok(0) => break,
                Ok(n) => recu.extend_from_slice(&tmp[..n]),
                Err(e) if e.kind() == std::io::ErrorKind::TimedOut => break,
                Err(e) => panic!("{e}"),
            }
        }
        recu
    }

    #[test]
    fn le_contrat_repond_200_dedans_et_404_dehors() {
        let ex = reseau_triangle().expect("triangle servable");
        let (tlat, tlon) = tuile(ex.lat_deg, ex.lon_deg);
        let rover = Geodetic {
            lat: ex.lat_deg.to_radians(),
            lon: ex.lon_deg.to_radians(),
            h: ex.alt_m,
        }
        .to_ecef();
        let centre_tuile = Geodetic {
            lat: tlat.to_radians(),
            lon: tlon.to_radians(),
            h: ex.alt_m,
        }
        .to_ecef();
        let vers_tuile = norm(&sub(&rover, &centre_tuile));
        println!(
            "rover {:.5}° {:.5}°, tuile {:.2}° {:.2}°, distance à la tuile {:.0} m",
            ex.lat_deg, ex.lon_deg, tlat, tlon, vers_tuile
        );

        let req = format!(
            "GET /{:.8}/{:.8}/{:.3}?c=3.1 HTTP/1.1\r\nUser-Agent: NTRIP test\r\nNtrip-Version: Ntrip/2.0\r\n\r\n",
            ex.lat_deg, ex.lon_deg, ex.alt_m
        );
        let recu = echanger(&ex.memoire, &req);
        let coupe = recu
            .windows(4)
            .position(|w| w == b"\r\n\r\n")
            .expect("en-tête");
        let entete = String::from_utf8_lossy(&recu[..coupe]);
        let corps = &recu[coupe + 4..];
        assert!(entete.starts_with("HTTP/1.1 200"), "{entete}");
        assert!(entete.contains("X-VBS-Rule: VRS"), "{entete}");
        assert!(
            entete.contains("X-VBS-Quality: interieur=1;ferme=1"),
            "{entete}"
        );
        assert!(entete.contains("n_sat="), "{entete}");
        assert!(entete.contains("fermes_min="), "{entete}");
        let id = identifiant_tuile(ex.lat_deg, ex.lon_deg);
        assert!(entete.contains(&format!("X-VBS-Station: {id}")), "{entete}");
        let mut trames = Framer::new();
        trames.push(corps);
        let mut vu_1005 = false;
        let mut msm = 0u32;
        for f in trames.drain_frames() {
            if f.msg_type() == 1005 || f.msg_type() == 1006 {
                let pos = decode_1005(f.payload()).expect("1005");
                assert!(pos.non_physical);
                let ecart = norm(&sub(&[pos.x, pos.y, pos.z], &centre_tuile));
                println!(
                    "1005 à {:.1} mm du centre de tuile, station {id}",
                    ecart * 1e3
                );
                assert!(ecart < 2e-4, "{ecart}");
                vu_1005 = true;
            } else if f.msg_type() >= 1070 {
                msm += 1;
            }
        }
        assert!(vu_1005);
        assert!(msm >= 1, "{msm}");
        println!("distance rover–tuile {:.0} m, {msm} MSM", vers_tuile);

        let autre = identifiant_tuile(ex.lat_deg, ex.lon_deg + 0.06);
        assert_ne!(id, autre, "deux tuiles, le même identifiant");

        let dehors = format!(
            "GET /{:.8}/{:.8}/150?c=1.0 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n",
            ex.lat_deg + 1.0,
            ex.lon_deg
        );
        let recu = echanger(&ex.memoire, &dehors);
        let texte = String::from_utf8_lossy(&recu);
        assert!(texte.starts_with("HTTP/1.1 404"), "{texte}");
        assert!(texte.contains("X-VBS-Rule: HORS"), "{texte}");
        assert!(texte.contains("X-VBS-Reason:"), "{texte}");

        let mut ouverte = ex.memoire.epoch.clone();
        let sat = ouverte
            .links
            .iter()
            .find_map(|l| l.sats.first().map(|s| s.sat))
            .expect("satellite");
        ouverte.failures.push(ClosureFailure {
            triangle: 0,
            sat,
            stage: Stage::NarrowLane,
            misclosure: 1,
        });
        let mut mem = clone_mem(&ex.memoire);
        mem.epoch = ouverte;
        let recu = echanger(&mem, &req);
        let texte = String::from_utf8_lossy(&recu);
        assert!(texte.contains("X-VBS-Rule: OUVERT"), "{texte}");

        mem.epoch = ex.debut.clone();
        let recu = echanger(&mem, &req);
        let texte = String::from_utf8_lossy(&recu);
        assert!(texte.contains("X-VBS-Rule: PEU"), "{texte}");
        assert!(
            texte.contains("ferme=1"),
            "trop tôt n'est pas un triangle ouvert : {texte}"
        );
    }

    /// `gnss-vrs ecoute|simule` avec l'état du moteur : le rover servi est inscrit sous une
    /// session tirée au hasard, avec sa tuile et sans son adresse, le temps de sa connexion.
    #[test]
    fn le_rover_servi_est_inscrit_le_temps_de_sa_connexion() {
        let ex = reseau_triangle().expect("triangle servable");
        let registre: Registre = Arc::default();
        let prise = TcpListener::bind("127.0.0.1:0").expect("prise");
        let adresse = prise.local_addr().expect("adresse");
        let memoire = clone_mem(&ex.memoire);
        let r = Arc::clone(&registre);
        let service = thread::spawn(move || {
            let (flux, _) = prise.accept().expect("accept");
            traiter_inscrit(flux, Some(&memoire), Some(&r)).expect("traiter");
        });
        let mut client = TcpStream::connect(adresse).expect("connexion");
        let req = format!(
            "GET /{:.8}/{:.8}/{:.3} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n",
            ex.lat_deg, ex.lon_deg, ex.alt_m
        );
        client.write_all(req.as_bytes()).expect("envoi");
        let mut tmp = [0u8; 64];
        let n = client.read(&mut tmp).expect("réponse");
        assert!(tmp[..n].starts_with(b"HTTP/1.1 200"));
        let mut vus = Vec::new();
        for _ in 0..30 {
            vus = registre
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .values()
                .cloned()
                .collect();
            if !vus.is_empty() {
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        assert_eq!(vus.len(), 1, "rover inscrit pendant sa connexion");
        let v = &vus[0];
        assert!(v.session.starts_with("r-") && v.session.len() == 10);
        assert_eq!(
            v.tuile.map(|t| t.0),
            Some(identifiant_tuile(ex.lat_deg, ex.lon_deg))
        );
        let mut etat = es::Suivi::nouveau();
        let e = etat_de_la_memoire(Some(&ex.memoire), &vus, &mut etat);
        let texte = serde_json::to_string(&e).expect("JSON");
        assert!(!texte.contains("127.0.0.1"), "{texte}");
        assert_eq!(e.rovers.len(), 1);
        assert_eq!(e.tuiles.len(), 1);
        drop(client);
        service.join().expect("service");
        assert!(
            registre
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .is_empty(),
            "session oubliée à la fin de la connexion"
        );
    }

    fn clone_mem(mem: &Memoire) -> Memoire {
        Memoire {
            core: mem.core.clone(),
            epoch: mem.epoch.clone(),
            nav: mem.nav.clone(),
            coords: mem.coords.clone(),
            plan: mem.plan,
            bases: mem.bases.clone(),
        }
    }
}
