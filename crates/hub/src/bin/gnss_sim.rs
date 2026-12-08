//! Simulateur pour essais sans matériel :
//!
//!   gnss-sim source <hôte> <port> <mountpoint> <mot_de_passe> [lat lon h]
//!       pousse à 1 Hz un flux RTCM synthétique (1005/1006, 1033, MSM4 GPS/Galileo/GLONASS, 1230 ;
//!       SIM_NO_1230=1 : sans 1230)
//!   gnss-sim rover <hôte> <port> <mountpoint> <lat> <lon> [secondes] [profil]
//!       s'abonne (ex. NEAR) en envoyant sa GGA toutes les 2 s et compte les octets reçus.
//!       Profils : statique (défaut ; autonome, puis flottant, puis fixe), pieton, agricole
//!       (passes de 70 m à 2,5 m/s, 3 m entre passes), vehicule (15 m/s), drone (monte à 2 m/s),
//!       fige (GGA figée), saut (bond de 50 km au bout de 20 s). GNSS_SIM_UA remplace le User-Agent.
//!       Scénarios de métier (module `sim_scenarios`) : geometre, tracteur, moissonneuse,
//!       pulverisateur, voiture, train, bateau, avion, ou metier:<nom> (metier:drone…).
//!   gnss-sim flotte <fichier.toml|.json> [options]
//!       flotte de rovers de métier (jusqu'à 10 000), rapport JSON et Markdown, garde de
//!       sécurité ; voir docs/rover/flotte-simulee.md. Code de sortie 3 : arrêt de sécurité.
//!   gnss-sim caster-factice <adresse:port>
//!       faux caster de banc (NEAR, VBS, BASE11…BASE33) pour essayer la flotte sans vrai caster.
//!   gnss-sim world <hôte> <port> <mountpoint> <mot_de_passe> [clé=valeur…]
//!       base physiquement cohérente (moteur gnss-engine, `SimWorld`) : 1005/1033, éphémérides
//!       1019/1046, MSM7 GPS+Galileo à 1 Hz avec de vraies mesures (orbites, horloges, atmosphère,
//!       marées, biais, bruit), et, sur demande, des flux IGS SSR décrivant la vérité :
//!         ssr=<mount>:<mdp>[:σ_orbite_m:σ_horloge_m:décalage_horloge_m]   (répétable)
//!         lat= lon= h=   position vraie ;  offset_enu=e,n,u   écart de la 1005 à la vérité (m)
//!         seed=  ssr_interval=5  eph_every=30  motion=circle:<rayon_m>:<période_s> | step:<s depuis t0>:<E,N,U>
//!         systems=GERC  constellations (défaut GE : GPS et Galileo ; R GLONASS, C BeiDou)
//!         truth=<fichier>   écrit la vérité (JSON) pour les essais
//!   gnss-sim f9p <adresse:port> [clé=valeur…]
//!       doublure d'un u-blox ZED-F9P en sortie brute, comme le règle RTKBase : serveur TCP qui
//!       émet à 1 Hz des UBX RXM-RAWX (vraies mesures du monde simulé, signaux du F9P : GPS L1C/A
//!       L2C, Galileo E1 E5b, GLONASS L1 L2, BeiDou B1I B2I) et, toutes les eph_every secondes
//!       (défaut 30), les RXM-SFRBX des éphémérides en cours. Options : lat= lon= h= seed=
//!       t0= rcv_seed= (comme `world` : mêmes satellites) systems=GERC eph_every=
//!       truth=<fichier> (vérité, JSON) antenna=ok|short|open|none (état matériel publié toutes
//!       les 10 s : UBX-MON-RF ; ReceiverStatus SBF pour le mosaic, avec temp=<°C>, 42 par défaut).
//!   gnss-sim mosaic <adresse:port> [clé=valeur…]
//!       doublure d'un Septentrio mosaic-X5 en sortie SBF, comme le règle RTKBase : MeasEpoch à
//!       1 Hz (GPS L1C/A L2P L2C L5, Galileo E1 E5a E5b, GLONASS L1 L2, BeiDou B1I B2I),
//!       PVTGeodetic, et toutes les eph_every secondes les trames de navigation brutes
//!       (GPSRawCA, GALRawINAV, GLORawCA, BDSRaw). Mêmes options que `f9p`.
//!   gnss-sim files <dossier> [durée_s interval_s seed] [clé=valeur…]
//!       écrit un jeu de fichiers de post-traitement cohérents (RINEX obs et nav, SP3, CLK,
//!       BIA, enregistrement RTCM avec SSR) et la vérité (truth.json) pour essayer `gnss-ppp post`.
//!       Options : lat= lon= h= (position vraie du repère), rcv_seed= (récepteur différent, mêmes
//!       satellites que les autres mondes de même seed), marker= (nom du repère), arp_h= (hauteur
//!       d'antenne, m, écrite dans l'en-tête RINEX). Deux appels de même seed et de positions
//!       différentes donnent une paire base / rover pour essayer `gnss-ppp ppk --base-obs …`
//!       Reproductible : les mêmes arguments redonnent les mêmes fichiers, octet pour octet
//!       (la date de création des RINEX est le début de la simulation, pas l'heure du système).
//!   gnss-sim network <dossier> [durée_s interval_s seed] [clé=valeur…]
//!       réseau simulé pour le RTK réseau (chantier C-4, étape 2, docs/rtk-reseau.md) : des bases
//!       et des rovers qui voient les mêmes satellites et la **même atmosphère** (ionosphère et
//!       troposphère fonctions du lieu et de l'heure). Écrit dans le dossier un RINEX
//!       d'observations par récepteur (<NOM>.obs), la navigation commune (brdc.nav), la vérité
//!       (truth.json : positions, et pour chaque satellite de chaque époque l'ionosphère, la
//!       troposphère, l'erreur d'orbite et les ambiguïtés entières) et coordonnees.csv (repères
//!       vrais, au format du banc « lignes de base »). Reproductible comme `files`.
//!         lat= lon= h=     centre du réseau (défaut : celui du simulateur)
//!         net=triangle:<côté_km> | grid:<nx>x<ny>:<pas_km> | sparse:<nx>x<ny>:<pas_km>
//!                          bases B001, B002… autour du centre : triangle équilatéral, maillage
//!                          régulier, maillage irrégulier à trous (tiré de seed)
//!         base=<NOM>:<est_km>,<nord_km>[,<h_m>][:arp_h=<m>]     base placée à la main, répétable
//!         base=<NOM>@<lat>,<lon>[,<h_m>][:arp_h=<m>]            la même, en degrés
//!         rover=<NOM>:… ou <NOM>@… comme une base, puis au choix
//!               :line:<m/s>:<azimut°>[:<longueur_km>]   aller-retour en ligne droite
//!               :circle:<rayon_m>:<période_s>           cercle
//!         Sans aucun de net=, base=, rover= : triangle de 50 km et un rover fixe ROV1.
//!         iono=<VTEC>[:<pente_est>:<pente_nord>[:<dérive>]]   TECU, TECU/100 km, TECU/h
//!                                                             (défaut 15:0.5:-1:1)
//!         iono_bump=<TECU>:<est_km>,<nord_km>:<rayon_km>[:<v_est>,<v_nord>]   bosse, vitesse km/h
//!         iono_wave=<TECU>:<longueur_km>:<période_min>:<azimut°>              onde qui se propage
//!         iono_rays=shell|parallel   shell (défaut) : couche mince à 450 km, réaliste ;
//!                          parallel : champ plan exactement plan par satellite (acceptation)
//!         tropo=<ZWD_m>[:<pente_est>:<pente_nord>[:<amplitude_m>:<période_s>]]   pentes en
//!                          mm/100 km (défaut 0.12:5:3:0.02:21600)
//!         tropo_p=<hPa>[:<pente_est>:<pente_nord>]   écart de pression, pentes en hPa/100 km
//!         tropo_grad=<nord_mm>:<est_mm>              pentes troposphériques en azimut
//!         orbit_errors=0|1   orbites et horloges vraies décalées des radiodiffusées (défaut 1)
//!         noise=0 | <code_m>:<phase_m>   bruit de mesure au zénith (défaut 0.3:0.002)
//!         slips=<s>        un saut de cycle par récepteur toutes les <s> secondes
//!         systems=GERC     constellations (défaut GE)
//!   gnss-sim vbsd <port> <hôte caster> <port caster> [min_km max_km passthrough_s]
//!       doublure de vbsd (millipede-vbs-service) pour les essais sans moteur : répond au contrat
//!       que le caster patché attend (GET /<lat>/<lon>/<alt>, GGA sur la connexion, 404 avec
//!       X-VBS-Rule/X-VBS-Reason quand la base la plus proche est hors de [min_km, max_km]),
//!       sert en pass-through la base la plus proche (tirée du caster avec le User-Agent de
//!       vbs-engine) puis, après passthrough_s secondes, réécrit sa 1005 à la position de la
//!       « tuile » (position demandée arrondie à 0,05°). Aucune synthèse : c'est une doublure.
//!
//! Les MSM produits ont des en-têtes et des tailles réalistes mais des mesures nulles :
//! ils servent à éprouver la chaîne (caster, QC, relais), pas un moteur RTK.
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use gnss_codec::bits::BitWriter;
use gnss_codec::encode_frame;
use gnss_codec::geo::{haversine_km, llh_to_ecef, Llh};
use gnss_codec::nmea::{build_gga_full, GgaFields};
use gnss_codec::station::rewrite_1005;
use gnss_codec::station::{encode_1005, encode_1033, ReceiverInfo, StationPosition};
use gnss_codec::time::{gps_tow_ms, now_unix_ms};
use gnss_codec::Framer;
use std::time::Duration;
use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};

fn msm4(msg_type: u16, station: u16, epoch: u32, sats: &[u8], sigs: &[u8]) -> Vec<u8> {
    let mut w = BitWriter::new();
    w.u(msg_type as u64, 12);
    w.u(station as u64, 12);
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
    let ncell = sats.len() * sigs.len();
    w.u(
        if ncell == 64 {
            u64::MAX
        } else {
            (1u64 << ncell) - 1
        },
        ncell,
    );
    for _ in sats {
        w.u(75, 8); // ~75 ms de pseudo-distance grossière
    }
    for _ in sats {
        w.u(512, 10);
    }
    for _ in 0..ncell {
        w.u(0, 15);
        w.u(0, 22);
        w.u(15, 4);
        w.u(0, 1);
        w.u(45, 6); // C/N0 45 dB-Hz
    }
    w.into_bytes()
}

fn glonass_epoch(now_ms: i64) -> u32 {
    let glo = now_ms + 3 * 3_600_000;
    let day = (glo.div_euclid(86_400_000) + 4).rem_euclid(7) as u32;
    (day << 27) | glo.rem_euclid(86_400_000) as u32
}

async fn source(host: &str, port: u16, mount: &str, pw: &str, llh: Llh) -> anyhow::Result<()> {
    let ep = ntrip::Endpoint::new(host, port).with_auth(mount, pw);
    let mut s = ntrip::Source::connect(&ep, mount, ntrip::Version::V2).await?;
    let p = llh_to_ecef(llh);
    let pos = StationPosition {
        msg_type: 1006,
        station_id: 42,
        itrf_year: 0,
        gps: true,
        glonass: true,
        galileo: true,
        x: p.x,
        y: p.y,
        z: p.z,
        antenna_height: Some(0.0),
        ..Default::default()
    };
    let rx = ReceiverInfo {
        station_id: 42,
        antenna: "SIMANT".into(),
        receiver: "RTKC GNSS-SIM".into(),
        firmware: env!("CARGO_PKG_VERSION").into(),
        ..Default::default()
    };
    // SIM_NO_1230=1 : flux sans 1230 (constat glonass_bias_missing, essai du bouton « Appliquer »
    // des conseils de la Station).
    let no_1230 = std::env::var("SIM_NO_1230").is_ok_and(|v| v == "1");
    eprintln!(
        "source {mount} : émission à 1 Hz vers {host}:{port}{}",
        if no_1230 { " (sans 1230)" } else { "" }
    );
    let mut tick = tokio::time::interval(Duration::from_secs(1));
    let mut n: u64 = 0;
    loop {
        tick.tick().await;
        let now = now_unix_ms();
        // Époque = seconde GPS entière la plus récente (latence réaliste de quelques centaines de ms).
        let tow = (gps_tow_ms(now) / 1000 * 1000) as u32;
        let mut out = Vec::new();
        if n.is_multiple_of(10) {
            out.extend(encode_frame(&encode_1005(&pos)));
            if !no_1230 {
                out.extend(encode_frame(&[0x4C, 0xE0, 0x00, 0x00, 0x00])); // 1230 (biais GLONASS nuls)
            }
        }
        if n.is_multiple_of(30) {
            out.extend(encode_frame(&encode_1033(&rx)));
            out.extend(encode_frame(&[0x41, 0x60, 0x00, 0x00])); // 1046 (éphéméride factice)
        }
        out.extend(encode_frame(&msm4(
            1074,
            42,
            tow,
            &[2, 5, 7, 11, 13, 15, 18, 20, 24, 29, 30],
            &[2, 16],
        )));
        out.extend(encode_frame(&msm4(
            1094,
            42,
            tow,
            &[1, 3, 4, 7, 9, 13, 21, 26],
            &[2, 14, 22],
        )));
        out.extend(encode_frame(&msm4(
            1084,
            42,
            glonass_epoch(now - (now % 1000)),
            &[1, 2, 8, 9, 17, 18],
            &[2, 8],
        )));
        s.send(&out).await?;
        n += 1;
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Profile {
    Statique,
    Pieton,
    Agricole,
    Vehicule,
    Drone,
    Fige,
    Saut,
}

impl Profile {
    fn parse(s: &str) -> Option<Profile> {
        Some(match s {
            "statique" => Profile::Statique,
            "pieton" => Profile::Pieton,
            "agricole" => Profile::Agricole,
            "vehicule" => Profile::Vehicule,
            "drone" => Profile::Drone,
            "fige" => Profile::Fige,
            "saut" => Profile::Saut,
            _ => return None,
        })
    }

    /// Décalage est, nord (m) et altitude (m) au temps t (s).
    fn at(self, t: f64) -> (f64, f64, f64) {
        match self {
            Profile::Statique | Profile::Fige => (0.0, 0.0, 100.0),
            Profile::Pieton => (1.2 * t, 0.0, 100.0),
            // Passes de 70 m à 2,5 m/s (28 s), 3 m entre passes : classées « agricole » par le
            // hub quel que soit le décalage entre les GGA et ses relevés toutes les 5 s
            // (c/rtkc-hub/tests/test_profil_agricole.c).
            Profile::Agricole => {
                let pass = (t / 28.0).floor();
                let x = (t % 28.0) * 2.5;
                let x = if pass as i64 % 2 == 0 { x } else { 70.0 - x };
                (x, 3.0 * pass, 100.0)
            }
            Profile::Vehicule => (15.0 * t, 0.0, 100.0),
            Profile::Drone => (1.0 * t, 0.0, 100.0 + (2.0 * t).min(60.0)),
            Profile::Saut => (if t >= 20.0 { 50_000.0 } else { 0.0 }, 0.0, 100.0),
        }
    }

    /// Qualité du fix : autonome 10 s, flottant 10 s, puis fixe (autonome pour « fige »).
    fn quality(self, t: f64) -> u8 {
        match self {
            Profile::Fige => 1,
            _ if t < 10.0 => 1,
            _ if t < 20.0 => 5,
            _ => 4,
        }
    }
}

async fn rover(
    host: &str,
    port: u16,
    mount: &str,
    lat: f64,
    lon: f64,
    secs: u64,
    profile: Profile,
) -> anyhow::Result<()> {
    let mut ep = ntrip::Endpoint::new(host, port).with_auth("centipede", "centipede");
    ep.agent = std::env::var("GNSS_SIM_UA").ok();
    let start = std::time::Instant::now();
    let frozen = horodate::Horodate::now();
    let gga = || {
        let t = start.elapsed().as_secs_f64();
        let (e, n, alt) = profile.at(t);
        let now = if profile == Profile::Fige {
            frozen
        } else {
            horodate::Horodate::now()
        };
        let q = profile.quality(t);
        build_gga_full(&GgaFields {
            lat: lat + n / 111_195.0,
            lon: lon + e / (111_195.0 * lat.to_radians().cos()),
            alt_m: alt,
            utc_hms: (
                now.hour(),
                now.minute(),
                now.second() as f64 + now.nanosecond() as f64 / 1e9,
            ),
            quality: q,
            nsats: 14,
            hdop: 0.8,
            diff_age_s: (q >= 4).then_some(1.0),
        })
    };
    let mut c = ntrip::Client::connect(&ep, mount, ntrip::Version::V2, Some(&gga())).await?;
    let mut buf = vec![0u8; 8192];
    let mut total = 0usize;
    let mut last_gga = start;
    while start.elapsed().as_secs() < secs {
        if last_gga.elapsed() >= Duration::from_secs(2) {
            c.send_gga(&gga()).await?;
            last_gga = std::time::Instant::now();
        }
        match tokio::time::timeout(Duration::from_millis(500), c.read(&mut buf)).await {
            Ok(Ok(0)) => break,
            Ok(Ok(n)) => total += n,
            Ok(Err(e)) => return Err(e.into()),
            Err(_) => {}
        }
    }
    println!(
        "rover {mount} : {total} octets reçus en {} s",
        start.elapsed().as_secs()
    );
    Ok(())
}

/// Doublure de vbsd.
async fn vbsd(
    port: u16,
    caster_host: String,
    caster_port: u16,
    min_km: f64,
    max_km: f64,
    passthrough_s: u64,
) -> anyhow::Result<()> {
    let l = tokio::net::TcpListener::bind(("0.0.0.0", port)).await?;
    eprintln!("vbsd (doublure) à l'écoute sur {port}, bases sur {caster_host}:{caster_port}, fenêtre {min_km}-{max_km} km, pass-through {passthrough_s} s");
    loop {
        let (sock, peer) = l.accept().await?;
        let host = caster_host.clone();
        tokio::spawn(async move {
            if let Err(e) =
                vbsd_client(sock, &host, caster_port, min_km, max_km, passthrough_s).await
            {
                eprintln!("vbsd : {peer} : {e}");
            }
        });
    }
}

async fn vbsd_client(
    sock: tokio::net::TcpStream,
    caster_host: &str,
    caster_port: u16,
    min_km: f64,
    max_km: f64,
    passthrough_s: u64,
) -> anyhow::Result<()> {
    let (rd, mut wr) = sock.into_split();
    let mut rd = BufReader::new(rd);
    let mut line = String::new();
    rd.read_line(&mut line).await?;
    let path = line.split_whitespace().nth(1).unwrap_or("/").to_string();
    let mut ntrip1 = true;
    loop {
        let mut h = String::new();
        if rd.read_line(&mut h).await? == 0 || h.trim().is_empty() {
            break;
        }
        if h.to_ascii_lowercase().starts_with("ntrip-version:") {
            ntrip1 = false;
        }
    }
    let respond = |status: &str, extra: &str, body: &str| {
        if ntrip1 && status.starts_with("200") {
            "ICY 200 OK\r\n\r\n".to_string()
        } else {
            format!(
                "HTTP/1.1 {status}\r\nNtrip-Version: Ntrip/2.0\r\nServer: NTRIP vbsd-sim/0.1\r\n{}{extra}Connection: close\r\n\r\n{body}",
                if status.starts_with("200") { "Content-Type: gnss/data\r\n".to_string() } else { format!("Content-Length: {}\r\n", body.len()) }
            )
        }
    };
    // GET / : sourcetable, comme vbsd.
    let p = path.trim_start_matches('/');
    let p = p.split('?').next().unwrap_or("");
    let parts: Vec<&str> = p.split('/').collect();
    if parts.len() < 2 || parts[0].is_empty() {
        let st = "SOURCETABLE 200 OK\r\nServer: NTRIP vbsd-sim/0.1\r\nContent-Type: text/plain\r\n\r\nSTR;<LAT>/<LON>/<ALT>;VBS by position (doublure);RTCM 3.3;1005(10),1077(1),1087(1),1097(1);2;GPS+GLO+GAL;VBS;XX;0.00;0.00;1;1;vbsd-sim;none;B;N;3000;\r\nENDSOURCETABLE\r\n";
        wr.write_all(st.as_bytes()).await?;
        return Ok(());
    }
    let (lat, lon): (f64, f64) = match (parts[0].parse(), parts[1].parse()) {
        (Ok(a), Ok(b)) if (-90.0..=90.0).contains(&a) && (-180.0..=180.0).contains(&b) => (a, b),
        _ => {
            wr.write_all(
                respond(
                    "404 Not Found",
                    "X-VBS-Reason: mountpoint must be /LAT/LON/ALT\r\n",
                    "",
                )
                .as_bytes(),
            )
            .await?;
            return Ok(());
        }
    };
    let alt: f64 = parts.get(2).and_then(|s| s.parse().ok()).unwrap_or(100.0);
    // La base la plus proche d'après la sourcetable du caster.
    let ep = ntrip::Endpoint::new(caster_host, caster_port);
    let table = ntrip::fetch_sourcetable(&ep, ntrip::Version::V2).await?;
    let nearest = table
        .iter()
        .filter(|s| !s.nmea && (s.lat != 0.0 || s.lon != 0.0))
        .map(|s| (s, haversine_km(lat, lon, s.lat, s.lon)))
        .min_by(|a, b| a.1.total_cmp(&b.1));
    let Some((base, d)) = nearest else {
        wr.write_all(
            respond(
                "404 Not Found",
                "X-VBS-Rule: R0\r\nX-VBS-Reason: no live base at all\r\n",
                "",
            )
            .as_bytes(),
        )
        .await?;
        return Ok(());
    };
    if d < min_km {
        let x = format!(
            "X-VBS-Rule: R1\r\nX-VBS-Reason: covered, nearest base {d:.1} km under {min_km} km\r\n"
        );
        wr.write_all(respond("404 Not Found", &x, "").as_bytes())
            .await?;
        return Ok(());
    }
    if d > max_km {
        let x = format!("X-VBS-Rule: R5\r\nX-VBS-Reason: out of range, nearest base {d:.1} km over {max_km} km\r\n");
        wr.write_all(respond("404 Not Found", &x, "").as_bytes())
            .await?;
        return Ok(());
    }
    // Servi : la base la plus proche, tirée du caster comme vbs-engine le fait.
    let mut bep = ntrip::Endpoint::new(caster_host, caster_port);
    bep.agent = Some("NTRIP vbs-engine/0.1 (doublure gnss-sim)".into());
    let mut feed = ntrip::Client::connect(&bep, &base.mountpoint, ntrip::Version::V2, None).await?;
    wr.write_all(respond("200 OK", "", "").as_bytes()).await?;
    eprintln!(
        "vbsd : sert {lat:.5} {lon:.5} depuis {} ({d:.1} km)",
        base.mountpoint
    );
    // Tuile : position arrondie à 0,05°, identifiant de station dérivé.
    let (tlat, tlon) = ((lat / 0.05).round() * 0.05, (lon / 0.05).round() * 0.05);
    let tile = llh_to_ecef(Llh {
        lat: tlat,
        lon: tlon,
        h: alt,
    });
    let start = std::time::Instant::now();
    let mut framer = Framer::new();
    let mut buf = vec![0u8; 8192];
    let mut gga = String::new();
    loop {
        tokio::select! {
            r = feed.read(&mut buf) => {
                let n = r?;
                if n == 0 { anyhow::bail!("fin du flux de {}", base.mountpoint); }
                framer.push(&buf[..n]);
                let mut out = Vec::new();
                for f in framer.drain_frames() {
                    if start.elapsed().as_secs() >= passthrough_s && matches!(f.msg_type(), 1005 | 1006) {
                        if let Some(p) = rewrite_1005(f.payload(), tile.x, tile.y, tile.z) {
                            out.extend(encode_frame(&p));
                            continue;
                        }
                    }
                    out.extend(&f.raw);
                }
                if !out.is_empty() { wr.write_all(&out).await?; }
            }
            r = rd.read_line(&mut gga) => {
                if r? == 0 { break; }
                // GGA transmise par le caster : la doublure n'en fait rien.
                gga.clear();
            }
        }
    }
    Ok(())
}

/// Flux SSR demandé par `world` : mountpoint, mot de passe, bruit ajouté à la vérité.
struct SsrOut {
    mount: String,
    password: String,
    sigma_orbit_m: f64,
    sigma_clock_m: f64,
    clock_offset_m: f64,
}

/// Doublures de récepteur : base RTCM (`world`), u-blox F9P (UBX), Septentrio mosaic-X5 (SBF).
#[derive(Clone, Copy, PartialEq)]
enum Doublure {
    Base,
    F9p,
    Mosaic,
}

/// Constellations et signaux simulés, **les mêmes pour toutes les doublures**, dans un ordre fixe
/// (G, E, R, C) quel que soit l'ordre des lettres : les tirages des orbites, horloges et biais
/// satellites en dépendent. Deux doublures de même graine partagent ainsi exactement leurs
/// satellites ; chacune retire en sortie les signaux que son récepteur ne suit pas
/// (`keep_tracked`). Avant le 6/11, chaque doublure tirait ses propres signaux : les orbites
/// Galileo, GLONASS et BeiDou différaient entre un u-blox et un Septentrio simulés, et leur ligne
/// de base mixte ne convergeait pas.
type SimSignals = Vec<(gnss_engine::sat::Sys, Vec<gnss_engine::sat::Signal>)>;

fn sim_signals(letters: &str) -> anyhow::Result<(Vec<gnss_engine::sat::Sys>, SimSignals)> {
    use gnss_engine::sat::{Signal, Sys};
    let up = letters.to_ascii_uppercase();
    if let Some(c) = up.chars().find(|c| !"GERC".contains(*c)) {
        anyhow::bail!("constellation inconnue dans systems= : {c}");
    }
    let all: [(char, Sys, &[&str]); 4] = [
        ('G', Sys::Gps, &["1C", "2W", "2L", "5Q"]),
        ('E', Sys::Galileo, &["1C", "5Q", "7Q"]),
        ('R', Sys::Glonass, &["1C", "2C"]),
        ('C', Sys::Beidou, &["2I", "6I", "7I"]),
    ];
    let mut systems = Vec::new();
    let mut signals = Vec::new();
    for (c, sys, sigs) in all {
        if up.contains(c) {
            systems.push(sys);
            signals.push((sys, sigs.iter().filter_map(|x| Signal::parse(x)).collect()));
        }
    }
    Ok((systems, signals))
}

/// Signaux suivis par chaque doublure.
fn tracked(kind: Doublure, sys: gnss_engine::sat::Sys, sig: gnss_engine::sat::Signal) -> bool {
    use gnss_engine::sat::Sys;
    let code = format!("{}{}", sig.band, sig.attr);
    let list: &[&str] = match (kind, sys) {
        (Doublure::Base, Sys::Gps) => &["1C", "2W", "5Q"],
        (Doublure::Base, Sys::Beidou) => &["2I", "6I"],
        (Doublure::F9p, Sys::Gps) => &["1C", "2L"],
        (Doublure::F9p, Sys::Galileo) => &["1C", "7Q"],
        (_, Sys::Beidou) => &["2I", "7I"],
        (Doublure::Mosaic, Sys::Gps) => &["1C", "2W", "2L", "5Q"],
        (_, Sys::Galileo) => &["1C", "5Q", "7Q"],
        (_, Sys::Glonass) => &["1C", "2C"],
        _ => &[],
    };
    list.contains(&code.as_str())
}

/// Retire les signaux que la doublure ne suit pas (et les satellites devenus vides).
fn keep_tracked(obs: &mut gnss_engine::obs::EpochObs, kind: Doublure) {
    for s in &mut obs.sats {
        let sys = s.sat.sys;
        s.signals.retain(|o| tracked(kind, sys, o.sig));
    }
    obs.sats.retain(|s| !s.signals.is_empty());
}

/// Base simulée physiquement cohérente (voir l'en-tête du module).
/// Doublure d'un récepteur en sortie brute, servie en TCP : ZED-F9P (UBX RAWX et SFRBX) ou
/// mosaic-X5 (SBF MeasEpoch, PVTGeodetic et trames de navigation brutes).
async fn raw_receiver(listen: &str, kv: &[String], mosaic: bool) -> anyhow::Result<()> {
    use gnss_engine::models::Geodetic;
    use gnss_engine::sim::{SimConfig, SimWorld};
    use gnss_engine::time::Epoch;
    use gnss_engine::ubx::{encode_rawx, encode_sfrbx};
    let mut opt = std::collections::HashMap::new();
    for item in kv {
        let Some((k, v)) = item.split_once('=') else {
            anyhow::bail!("option attendue sous la forme clé=valeur : {item}");
        };
        opt.insert(k.to_string(), v.to_string());
    }
    let num = |k: &str, d: f64| opt.get(k).and_then(|v| v.parse::<f64>().ok()).unwrap_or(d);
    let marker = Geodetic {
        lat: num("lat", 47.5).to_radians(),
        lon: num("lon", 1.5).to_radians(),
        h: num("h", 110.0),
    };
    let letters = opt.get("systems").cloned().unwrap_or_else(|| "GERC".into());
    let (systems, signals) = sim_signals(&letters)?;
    let kind = if mosaic {
        Doublure::Mosaic
    } else {
        Doublure::F9p
    };
    // Même origine (t0) et même graine que les mondes `world` : mêmes satellites et mêmes
    // éphémérides ; rcv_seed : récepteur à part.
    let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
    let t0 = opt
        .get("t0")
        .and_then(|v| v.parse::<f64>().ok())
        .unwrap_or_else(|| (now.to_unix_utc() / 3600.0).floor() * 3600.0);
    let start = Epoch::new(Epoch::from_unix_utc(t0).sec, 0.0);
    let mut w = SimWorld::new(SimConfig {
        start,
        duration_s: 86_400.0,
        interval_s: 1.0,
        marker,
        systems,
        signals,
        seed: num("seed", 1.0) as u64,
        receiver_seed: num("rcv_seed", 7.0) as u64,
        ..Default::default()
    });
    let truth = w.truth_position(start);
    if let Some(path) = opt.get("truth") {
        std::fs::write(
            path,
            serde_json::to_vec_pretty(&serde_json::json!({ "ecef": truth }))?,
        )?;
    }
    let eph_every = num("eph_every", 30.0).max(1.0) as u64;
    // État matériel publié toutes les 10 s (ReceiverStatus ou MON-RF) : antenna=ok|short|open|none
    // (none : port sans courant continu d'un séparateur), temp=<°C> (Septentrio).
    let antenna = opt.get("antenna").cloned().unwrap_or_else(|| "ok".into());
    if !matches!(antenna.as_str(), "ok" | "short" | "open" | "none") {
        anyhow::bail!("antenna=ok, short, open ou none");
    }
    let temp_c = num("temp", 42.0);
    let health = |mosaic: bool| -> Vec<u8> {
        use gnss_engine::rxhealth::{
            encode_sbf_receiver_status, encode_ubx_mon_rf, UBX_MON, UBX_MON_RF,
        };
        if mosaic {
            let (state, error) = match antenna.as_str() {
                "ok" => (1 << 1, 0),
                "short" => (1 << 1, 1 << 5),
                _ => (0, 0),
            };
            encode_sbf_receiver_status(25, state, error, Some(temp_c))
        } else {
            let (status, power) = match antenna.as_str() {
                "ok" => (2, 1),
                "short" => (3, 1),
                "open" => (4, 1),
                _ => (1, 0),
            };
            gnss_engine::ubx::frame(
                UBX_MON,
                UBX_MON_RF,
                &encode_ubx_mon_rf(&[(status, power, 1), (status, power, 1)]),
            )
        }
    };
    let (tx, _) = tokio::sync::broadcast::channel::<std::sync::Arc<Vec<u8>>>(64);
    let listener = tokio::net::TcpListener::bind(listen).await?;
    if mosaic {
        eprintln!("mosaic : SBF MeasEpoch à 1 Hz et navigation brute toutes les {eph_every} s sur {listen}");
    } else {
        eprintln!("f9p : UBX RAWX à 1 Hz et SFRBX toutes les {eph_every} s sur {listen}");
    }
    let llh = Geodetic::from_ecef(&truth);
    let txc = tx.clone();
    tokio::spawn(async move {
        while let Ok((mut sock, _)) = listener.accept().await {
            let mut rx = txc.subscribe();
            tokio::spawn(async move {
                while let Ok(b) = rx.recv().await {
                    if sock.write_all(&b).await.is_err() {
                        break;
                    }
                }
            });
        }
    });
    let mut tick = tokio::time::interval(Duration::from_secs(1));
    let mut n: u64 = 0;
    loop {
        tick.tick().await;
        let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
        let t = Epoch::new(now.sec, 0.0);
        let mut obs = w.next_epoch(t);
        keep_tracked(&mut obs, kind);
        let mut out = if mosaic {
            let mut b = gnss_engine::sbf::encode_meas_epoch(&obs);
            let (wn, tow) = t.to_gps();
            let mut pvt = vec![0u8; 88];
            pvt[0..4].copy_from_slice(&((tow * 1000.0).round() as u32).to_le_bytes());
            pvt[4..6].copy_from_slice(&(wn as u16).to_le_bytes());
            pvt[6] = 4; // PVT fixe (base)
            pvt[8..16].copy_from_slice(&llh.lat.to_le_bytes());
            pvt[16..24].copy_from_slice(&llh.lon.to_le_bytes());
            pvt[24..32].copy_from_slice(&llh.h.to_le_bytes());
            b.extend(gnss_engine::sbf::block(
                gnss_engine::sbf::PVT_GEODETIC,
                2,
                &pvt,
            ));
            b
        } else {
            encode_rawx(&obs)
        };
        if n.is_multiple_of(10) {
            out.extend(health(mosaic));
        }
        if n.is_multiple_of(eph_every) {
            for s in &obs.sats {
                if let Some(e) = w.nav.select(s.sat, t) {
                    let frames = if mosaic {
                        gnss_engine::sbf::encode_raw_nav(e, t)
                    } else {
                        encode_sfrbx(e, t)
                    };
                    for f in frames {
                        out.extend(f);
                    }
                }
            }
        }
        let _ = tx.send(std::sync::Arc::new(out));
        n += 1;
    }
}

async fn world(host: &str, port: u16, mount: &str, pw: &str, kv: &[String]) -> anyhow::Result<()> {
    use gnss_codec::ssr::encode_ssr_igs_split;
    use gnss_engine::combine::CombineConfig;
    use gnss_engine::eph::{to_rtcm, Ephemeris};
    use gnss_engine::models::Geodetic;
    use gnss_engine::obs::encode_msm7;
    use gnss_engine::sim::{Motion, SimConfig, SimWorld};
    use gnss_engine::time::Epoch;
    use rand::{Rng, SeedableRng};

    let mut opt: std::collections::HashMap<String, String> = std::collections::HashMap::new();
    let mut ssr_outs: Vec<SsrOut> = Vec::new();
    for item in kv {
        let Some((k, v)) = item.split_once('=') else {
            anyhow::bail!("option attendue sous la forme clé=valeur : {item}");
        };
        if k == "ssr" {
            let f: Vec<&str> = v.split(':').collect();
            if f.len() < 2 {
                anyhow::bail!("ssr=<mount>:<mdp>[:σ_orbite:σ_horloge:décalage]");
            }
            let num = |i: usize| f.get(i).and_then(|x| x.parse::<f64>().ok()).unwrap_or(0.0);
            ssr_outs.push(SsrOut {
                mount: f[0].to_string(),
                password: f[1].to_string(),
                sigma_orbit_m: num(2),
                sigma_clock_m: num(3),
                clock_offset_m: num(4),
            });
        } else {
            opt.insert(k.to_string(), v.to_string());
        }
    }
    let num = |k: &str, d: f64| opt.get(k).and_then(|v| v.parse::<f64>().ok()).unwrap_or(d);
    let marker = Geodetic {
        lat: num("lat", 43.949_317).to_radians(),
        lon: num("lon", 4.805_528).to_radians(),
        h: num("h", 87.3),
    };
    let motion = match opt.get("motion").map(|s| s.as_str()) {
        Some(m) if m.starts_with("circle:") => {
            let f: Vec<f64> = m[7..].split(':').filter_map(|x| x.parse().ok()).collect();
            Motion::Circle {
                radius_m: f.first().copied().unwrap_or(50.0),
                period_s: f.get(1).copied().unwrap_or(600.0),
            }
        }
        // step:<s depuis t0>:<E,N,U en m> : antenne déplacée d'un coup (mouvement rapide).
        Some(m) if m.starts_with("step:") => {
            let (at, d) = m[5..].split_once(':').unwrap_or((&m[5..], "0.05,0,0"));
            let f: Vec<f64> = d.split(',').filter_map(|x| x.parse().ok()).collect();
            Motion::Step {
                at_s: at.parse().unwrap_or(600.0),
                enu: [
                    f.first().copied().unwrap_or(0.0),
                    f.get(1).copied().unwrap_or(0.0),
                    f.get(2).copied().unwrap_or(0.0),
                ],
            }
        }
        _ => Motion::Static,
    };
    let offset_enu: [f64; 3] = opt
        .get("offset_enu")
        .map(|s| {
            let f: Vec<f64> = s.split(',').filter_map(|x| x.parse().ok()).collect();
            [
                f.first().copied().unwrap_or(0.0),
                f.get(1).copied().unwrap_or(0.0),
                f.get(2).copied().unwrap_or(0.0),
            ]
        })
        .unwrap_or([0.0; 3]);
    let ssr_interval = num("ssr_interval", 5.0).max(1.0) as u64;
    let eph_every = num("eph_every", 30.0).max(1.0) as u64;

    // Origine du monde : début de l'heure en cours (ou t0=<secondes Unix>), pour que plusieurs
    // mondes de même graine — lancés à quelques secondes d'écart, ou relancés — aient exactement
    // les mêmes satellites et les mêmes éphémérides (bases voisines, lignes de base RTK).
    let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
    let t0_unix = opt
        .get("t0")
        .and_then(|v| v.parse::<f64>().ok())
        .unwrap_or_else(|| (now.to_unix_utc() / 3600.0).floor() * 3600.0);
    let start = Epoch::new(Epoch::from_unix_utc(t0_unix).sec, 0.0);
    // Constellations : systems=GERC (défaut GE). Signaux simulés communs à toutes les doublures,
    // la base RTCM n'en publie que les siens (voir `sim_signals`).
    let letters = opt.get("systems").cloned().unwrap_or_else(|| "GE".into());
    let (systems, signals) = sim_signals(&letters)?;
    let cfg = SimConfig {
        start,
        duration_s: 86_400.0,
        interval_s: 1.0,
        marker,
        motion,
        systems,
        signals,
        seed: num("seed", 1.0) as u64,
        // rcv_seed : deux mondes de même seed partagent les satellites (orbites, horloges, biais)
        // mais pas le récepteur — pour simuler deux bases voisines (ligne de base RTK).
        receiver_seed: num("rcv_seed", 0.0) as u64,
        clk_rcv_s: num("clk_us", 50.0) * 1e-6,
        ..Default::default()
    };
    let mut w = SimWorld::new(cfg);
    let truth = w.truth_position(start);
    let declared = gnss_engine::models::add(&truth, &marker.from_enu(&offset_enu));
    let truth_geo = Geodetic::from_ecef(&truth);
    let truth_json = serde_json::json!({
        "ecef": truth, "lat": truth_geo.lat.to_degrees(), "lon": truth_geo.lon.to_degrees(), "h": truth_geo.h,
        "declared_ecef": declared, "offset_enu": offset_enu, "start_gps": start.to_gps(),
    });
    eprintln!("world {mount} : vérité {truth_json}");
    if let Some(path) = opt.get("truth") {
        std::fs::write(path, serde_json::to_vec_pretty(&truth_json)?)?;
    }

    let ep = ntrip::Endpoint::new(host, port).with_auth(mount, pw);
    let mut base = ntrip::Source::connect(&ep, mount, ntrip::Version::V2).await?;
    let mut ssr_conns = Vec::new();
    for o in &ssr_outs {
        let ep = ntrip::Endpoint::new(host, port).with_auth(o.mount.clone(), o.password.clone());
        ssr_conns.push(ntrip::Source::connect(&ep, &o.mount, ntrip::Version::V2).await?);
    }
    let pos = StationPosition {
        msg_type: 1005,
        station_id: 7,
        itrf_year: 0,
        gps: w.cfg.systems.contains(&gnss_engine::sat::Sys::Gps),
        glonass: w.cfg.systems.contains(&gnss_engine::sat::Sys::Glonass),
        galileo: w.cfg.systems.contains(&gnss_engine::sat::Sys::Galileo),
        x: declared[0],
        y: declared[1],
        z: declared[2],
        antenna_height: None,
        ..Default::default()
    };
    let rx = ReceiverInfo {
        station_id: 7,
        antenna: "SIMANT".into(),
        receiver: "RTKC GNSS-SIM WORLD".into(),
        firmware: env!("CARGO_PKG_VERSION").into(),
        ..Default::default()
    };
    let ccfg = CombineConfig {
        update_interval_s: ssr_interval as f64,
        ..Default::default()
    };
    let mut rng = rand::rngs::StdRng::seed_from_u64(
        num("seed", 1.0) as u64 + 1000 + num("rcv_seed", 0.0) as u64,
    );
    let mut tick = tokio::time::interval(Duration::from_secs(1));
    let mut n: u64 = 0;
    eprintln!(
        "world {mount} : MSM7 à 1 Hz vers {host}:{port}, {} flux SSR, 1005 décalée de {offset_enu:?} m",
        ssr_outs.len()
    );
    loop {
        tick.tick().await;
        // Époque = seconde GPS entière la plus récente (latence réaliste).
        let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
        let t = Epoch::new(now.sec, 0.0);
        let mut out = Vec::new();
        // Monde sans fin : les éphémérides sont prolongées au fil du temps.
        if n.is_multiple_of(60) {
            let added = w.extend_nav(t);
            if added > 0 {
                tracing::debug!("world {mount} : {added} éphémérides ajoutées");
            }
        }
        if n.is_multiple_of(10) {
            out.extend(encode_frame(&encode_1005(&pos)));
        }
        if n.is_multiple_of(eph_every) {
            out.extend(encode_frame(&encode_1033(&rx)));
            for sat in w.nav.sats() {
                for e in w.nav.all(sat) {
                    // Seules les éphémérides valides autour de t sont diffusées.
                    let payload = match e {
                        Ephemeris::Kepler(k) if t.diff(k.toe).abs() <= 4.0 * 3600.0 => to_rtcm(k),
                        Ephemeris::Glonass(g) if t.diff(g.toe).abs() <= 2700.0 => {
                            gnss_engine::eph::to_rtcm_glonass(g)
                        }
                        _ => None,
                    };
                    if let Some(p) = payload {
                        out.extend(encode_frame(&p));
                    }
                }
            }
        }
        let mut obs = w.next_epoch(t);
        keep_tracked(&mut obs, Doublure::Base);
        for b in encode_msm7(&obs, 7) {
            out.extend(encode_frame(&b));
        }
        base.send(&out).await?;

        if n.is_multiple_of(ssr_interval) {
            let iod = ((n / 300) % 15 + 1) as u8;
            let msgs = w.truth_ssr_messages(t, &ccfg, iod);
            // Repère du service, comme les flux IGS (1300 « IGS20 »), toutes les six émissions.
            let crs = n
                .is_multiple_of(ssr_interval * 6)
                .then(|| encode_frame(&gnss_codec::crs::encode_service_crs("IGS20", 0)));
            for (o, conn) in ssr_outs.iter().zip(ssr_conns.iter_mut()) {
                let mut bytes = crs.clone().unwrap_or_default();
                for m in &msgs {
                    let mut m = m.clone();
                    if o.sigma_orbit_m > 0.0 || o.sigma_clock_m > 0.0 || o.clock_offset_m != 0.0 {
                        if let gnss_codec::ssr::SsrBody::OrbitClock(v) = &mut m.body {
                            for (orb, clk) in v.iter_mut() {
                                let g = |rng: &mut rand::rngs::StdRng, s: f64| -> f64 {
                                    if s > 0.0 {
                                        rng.sample::<f64, _>(rand_distr::StandardNormal) * s
                                    } else {
                                        0.0
                                    }
                                };
                                orb.radial += g(&mut rng, o.sigma_orbit_m);
                                orb.along += g(&mut rng, o.sigma_orbit_m);
                                orb.cross += g(&mut rng, o.sigma_orbit_m);
                                clk.c0 += g(&mut rng, o.sigma_clock_m) + o.clock_offset_m;
                            }
                        }
                    }
                    let enc = encode_ssr_igs_split(&m);
                    for e in enc.problems() {
                        eprintln!("world {mount} : SSR écarté : {e}");
                    }
                    bytes.extend(enc.frames());
                }
                conn.send(&bytes).await?;
            }
        }
        n += 1;
        if n.is_multiple_of(60) {
            eprintln!("world {mount} : {n} époques, {} satellites", obs.sats.len());
        }
    }
}

/// Jeu de fichiers de post-traitement (simulation → RINEX/SP3/CLK/BIA).
/// Réglages de `gnss-sim files` donnés en `clé=valeur` : position, récepteur, repère, antenne.
/// Sans option, le jeu de toujours (repère SIM0 à la position par défaut du simulateur).
fn files_config(
    duration_s: f64,
    interval_s: f64,
    seed: u64,
    options: &[String],
) -> anyhow::Result<(gnss_engine::sim::SimConfig, String)> {
    let mut cfg = gnss_engine::sim::SimConfig {
        duration_s,
        interval_s,
        seed,
        ..Default::default()
    };
    let mut marker = "SIM0".to_string();
    for o in options {
        let (k, v) = o
            .split_once('=')
            .ok_or_else(|| anyhow::anyhow!("option attendue sous la forme clé=valeur : {o}"))?;
        let f = || -> anyhow::Result<f64> {
            v.parse::<f64>()
                .ok()
                .filter(|x| x.is_finite())
                .ok_or_else(|| anyhow::anyhow!("{k} : nombre attendu, reçu « {v} »"))
        };
        match k {
            "lat" => cfg.marker.lat = f()?.to_radians(),
            "lon" => cfg.marker.lon = f()?.to_radians(),
            "h" => cfg.marker.h = f()?,
            "rcv_seed" => cfg.receiver_seed = v.parse()?,
            "arp_h" => cfg.arp_offset_enu = [0.0, 0.0, f()?],
            "marker" => marker = v.to_string(),
            _ => anyhow::bail!("option inconnue : {k} (lat, lon, h, rcv_seed, marker, arp_h)"),
        }
    }
    Ok((cfg, marker))
}

/// En-tête RINEX d'un récepteur simulé (`files`, `network`) : son repère, la hauteur d'antenne
/// du monde simulé, les signaux simulés, et une position approchée volontairement décalée du
/// repère vrai `truth` (la solution doit retrouver la vérité).
fn sim_obs_header(
    cfg: &gnss_engine::sim::SimConfig,
    marker: &str,
    truth: [f64; 3],
) -> gnss_engine::products::RinexObsHeader {
    let arp = cfg.arp_offset_enu;
    let mut header = gnss_engine::products::RinexObsHeader {
        marker: marker.to_string(),
        receiver_type: "RTKC GNSS-SIM".into(),
        // Hauteur d'antenne (H, E, N) : celle du monde simulé, pour que le repère soit retrouvé.
        antenna_delta_hen: [arp[2], arp[0], arp[1]],
        interval: Some(cfg.interval_s),
        approx_xyz: Some(gnss_engine::models::add(
            &truth,
            &cfg.marker.from_enu(&[0.3, -0.2, 0.5]),
        )),
        ..Default::default()
    };
    for (sys, sigs) in &cfg.signals {
        let mut types = Vec::new();
        for sg in sigs {
            types.push(format!("C{}{}", sg.band, sg.attr));
            types.push(format!("L{}{}", sg.band, sg.attr));
        }
        header.obs_types.insert(*sys, types);
    }
    header
}

fn files(
    dir: &str,
    duration_s: f64,
    interval_s: f64,
    seed: u64,
    options: &[String],
) -> anyhow::Result<()> {
    use gnss_engine::models::{self, Geodetic};
    use gnss_engine::products::{
        write_bia, write_clk, write_rinex_nav_dated, write_rinex_obs_dated, write_sp3, ClkEpoch,
        RinexVersion, Sp3Epoch,
    };
    use gnss_engine::sat::C;
    use gnss_engine::sim::SimWorld;
    let (cfg, marker) = files_config(duration_s, interval_s, seed, options)?;
    let mut w = SimWorld::new(cfg);
    let obs = w.generate();
    let truth = w.truth_position(w.cfg.start);
    let header = sim_obs_header(&w.cfg, &marker, truth);
    std::fs::create_dir_all(dir)?;
    let d = std::path::Path::new(dir);
    // Fichiers datés du début de la simulation : les mêmes arguments redonnent les mêmes octets.
    let created = w.cfg.start.to_unix_utc();
    std::fs::write(
        d.join("sim.obs"),
        write_rinex_obs_dated(&header, &obs, created),
    )?;
    std::fs::write(
        d.join("sim.nav"),
        write_rinex_nav_dated(&w.nav, RinexVersion::V304, created),
    )?;
    let t_end = w.cfg.start + duration_s;
    let mut sp3: Vec<Sp3Epoch> = Vec::new();
    let mut clk: Vec<ClkEpoch> = Vec::new();
    let mut t = w.cfg.start - 3600.0;
    while t.diff(t_end) <= 3600.0 {
        let mut p = Vec::new();
        let mut c = Vec::new();
        for sat in w.sats() {
            if let Some(st) = w.truth_state(sat, t) {
                let rel = -2.0 * models::dot(&st.pos, &st.vel) / (C * C);
                p.push((sat, st.pos, None));
                c.push((sat, st.clk - rel));
            }
        }
        sp3.push((t, p));
        clk.push((t, c));
        t = t + 300.0;
    }
    std::fs::write(d.join("sim.sp3"), write_sp3(&sp3, 300.0))?;
    std::fs::write(d.join("sim.clk"), write_clk(&clk))?;
    let mut osb = Vec::new();
    for sat in w.sats() {
        for (sys, sigs) in &w.cfg.signals {
            if *sys != sat.sys {
                continue;
            }
            for sg in sigs {
                let (bc, bp) = w.truth_sat_bias(sat, *sg);
                osb.push((sat, *sg, false, bc / C * 1e9));
                osb.push((sat, *sg, true, bp / C * 1e9));
            }
        }
    }
    std::fs::write(
        d.join("sim.bia"),
        write_bia(&osb, w.cfg.start - 86_400.0, t_end + 86_400.0),
    )?;
    // Enregistrement RTCM brut équivalent : éphémérides, puis à chaque époque les corrections
    // IGS SSR vraies et les MSM7 (pour `gnss-ppp post --rtcm`).
    {
        use gnss_codec::ssr::encode_ssr_igs_split;
        use gnss_engine::combine::CombineConfig;
        use gnss_engine::eph::{to_rtcm, Ephemeris};
        use gnss_engine::obs::encode_msm7;
        let ccfg = CombineConfig {
            update_interval_s: interval_s,
            ..Default::default()
        };
        let mut bytes = Vec::new();
        for sat in w.nav.sats() {
            for e in w.nav.all(sat) {
                if let Ephemeris::Kepler(k) = e {
                    if let Some(p) = to_rtcm(k) {
                        bytes.extend(encode_frame(&p));
                    }
                }
            }
        }
        for (k, e) in obs.iter().enumerate() {
            for m in w.truth_ssr_messages(e.t, &ccfg, ((k / 10) % 15 + 1) as u8) {
                let enc = encode_ssr_igs_split(&m);
                for e in enc.problems() {
                    eprintln!("SSR simulé écarté : {e}");
                }
                bytes.extend(enc.frames());
            }
            for b in encode_msm7(e, 7) {
                bytes.extend(encode_frame(&b));
            }
        }
        std::fs::write(d.join("sim.rtcm"), bytes)?;
    }
    let g = Geodetic::from_ecef(&truth);
    std::fs::write(
        d.join("truth.json"),
        serde_json::to_vec_pretty(&serde_json::json!({
            "ecef": truth, "lat": g.lat.to_degrees(), "lon": g.lon.to_degrees(), "h": g.h,
            "approx_xyz": header.approx_xyz, "epochs": obs.len(),
        }))?,
    )?;
    eprintln!(
        "files : {} époques écrites dans {dir} (sim.obs, sim.nav, sim.sp3, sim.clk, sim.bia, sim.rtcm, truth.json)",
        obs.len()
    );
    Ok(())
}

/// Nombre fini lu dans une option de `gnss-sim network`.
fn net_number(key: &str, v: &str) -> anyhow::Result<f64> {
    v.trim()
        .parse::<f64>()
        .ok()
        .filter(|x| x.is_finite())
        .ok_or_else(|| anyhow::anyhow!("{key} : nombre attendu, reçu « {v} »"))
}

/// Nombres séparés par `sep` ; leur nombre doit être l'un de ceux de `counts`.
fn net_numbers(key: &str, v: &str, sep: char, counts: &[usize]) -> anyhow::Result<Vec<f64>> {
    let f = v
        .split(sep)
        .map(|x| net_number(key, x))
        .collect::<anyhow::Result<Vec<f64>>>()?;
    if !counts.contains(&f.len()) {
        anyhow::bail!("{key} : {} valeurs reçues dans « {v} »", f.len());
    }
    Ok(f)
}

/// Un récepteur de `gnss-sim network` : `<NOM>:<est_km>,<nord_km>[,<h_m>]` (par rapport au
/// centre du réseau) ou `<NOM>@<lat>,<lon>[,<h_m>]` (degrés), puis des options séparées par
/// « : » : `arp_h=<m>` et, pour un rover, `line:<m/s>:<azimut°>[:<longueur_km>]` ou
/// `circle:<rayon_m>:<période_s>`.
fn net_receiver(
    key: &str,
    spec: &str,
    atm: &gnss_engine::simatmo::Atmosphere,
) -> anyhow::Result<gnss_engine::simnet::NetReceiver> {
    use gnss_engine::models::Geodetic;
    use gnss_engine::sim::Motion;
    use gnss_engine::simnet::{NetReceiver, Role};
    let role = if key == "rover" {
        Role::Rover
    } else {
        Role::Base
    };
    let sep = spec.find(['@', ':']).ok_or_else(|| {
        anyhow::anyhow!("{key}=<NOM>:<est_km>,<nord_km>[,<h_m>] ou {key}=<NOM>@<lat>,<lon>[,<h_m>]")
    })?;
    let (name, rest) = (&spec[..sep], &spec[sep + 1..]);
    // Le nom devient un nom de fichier : lettres et chiffres seulement.
    if name.is_empty() || name.len() > 9 || !name.chars().all(|c| c.is_ascii_alphanumeric()) {
        anyhow::bail!("{key} : nom « {name} » refusé (1 à 9 lettres ou chiffres)");
    }
    let mut parts = rest.split(':');
    let coords = net_numbers(key, parts.next().unwrap_or(""), ',', &[2, 3])?;
    let h = coords.get(2).copied().unwrap_or(atm.origin.h);
    let marker = if spec[sep..].starts_with('@') {
        if coords[0].abs() > 90.0 || coords[1].abs() > 180.0 {
            anyhow::bail!("{key} {name} : latitude ou longitude hors limites");
        }
        Geodetic {
            lat: coords[0].to_radians(),
            lon: coords[1].to_radians(),
            h,
        }
    } else {
        atm.geodetic_at(coords[0], coords[1], h)
    };
    let mut r = NetReceiver {
        role,
        ..NetReceiver::base(name, marker)
    };
    let rest: Vec<&str> = parts.collect();
    let mut i = 0;
    while i < rest.len() {
        let arg = |j: usize| -> anyhow::Result<f64> {
            let v = rest
                .get(i + j)
                .ok_or_else(|| anyhow::anyhow!("{key} {name} : « {} » incomplet", rest[i]))?;
            net_number(key, v)
        };
        if let Some(v) = rest[i].strip_prefix("arp_h=") {
            r.arp_h = net_number("arp_h", v)?;
            i += 1;
        } else if rest[i] == "line" && role == Role::Rover {
            // Longueur facultative : un nombre de plus, s'il y en a un.
            let length_km = rest.get(i + 3).and_then(|v| v.parse::<f64>().ok());
            r.motion = Motion::Line {
                speed_mps: arg(1)?,
                azimuth: arg(2)?.to_radians(),
                length_m: length_km.unwrap_or(0.0).max(0.0) * 1000.0,
            };
            i += if length_km.is_some() { 4 } else { 3 };
        } else if rest[i] == "circle" && role == Role::Rover {
            r.motion = Motion::Circle {
                radius_m: arg(1)?,
                period_s: arg(2)?,
            };
            if arg(2)? <= 0.0 {
                anyhow::bail!("{key} {name} : période du cercle nulle ou négative");
            }
            i += 3;
        } else {
            anyhow::bail!(
                "{key} {name} : option inconnue « {} » (arp_h=<m>{})",
                rest[i],
                if role == Role::Rover {
                    ", line:<m/s>:<azimut°>[:<km>], circle:<rayon_m>:<période_s>"
                } else {
                    ""
                }
            );
        }
    }
    Ok(r)
}

/// Réseau demandé à `gnss-sim network` par ses options `clé=valeur` (voir l'en-tête du module).
fn network_config(
    duration_s: f64,
    interval_s: f64,
    seed: u64,
    options: &[String],
) -> anyhow::Result<gnss_engine::simnet::NetworkConfig> {
    use gnss_engine::sim::{Motion, SimConfig};
    use gnss_engine::simatmo::{IonoBump, IonoRays, IonoWave};
    use gnss_engine::simnet::{self, NetReceiver, NetworkConfig};
    if !(duration_s > 0.0 && interval_s > 0.0 && duration_s.is_finite()) {
        anyhow::bail!("durée et intervalle strictement positifs attendus");
    }
    let world = SimConfig {
        duration_s,
        interval_s,
        seed,
        ..Default::default()
    };
    let mut kv: Vec<(&str, &str)> = Vec::new();
    for o in options {
        kv.push(
            o.split_once('=')
                .ok_or_else(|| anyhow::anyhow!("option attendue sous la forme clé=valeur : {o}"))?,
        );
    }
    // Le centre d'abord : les positions données en kilomètres en dépendent.
    let mut center = world.marker;
    for (k, v) in &kv {
        match *k {
            "lat" => center.lat = net_number(k, v)?.to_radians(),
            "lon" => center.lon = net_number(k, v)?.to_radians(),
            "h" => center.h = net_number(k, v)?,
            _ => {}
        }
    }
    if center.lat.abs() > 89f64.to_radians() {
        anyhow::bail!("lat : un réseau au pôle n'a pas de coordonnées planes");
    }
    let mut cfg = NetworkConfig::new(center, world);
    let mut n_net = 0usize;
    for (k, v) in &kv {
        let atm = &mut cfg.atmosphere;
        match *k {
            "lat" | "lon" | "h" => {}
            "systems" => {
                let (systems, signals) = sim_signals(v)?;
                cfg.world.systems = systems;
                cfg.world.signals = signals;
            }
            "noise" => {
                let f = net_numbers(k, v, ':', &[1, 2])?;
                match f[..] {
                    [0.0] => (cfg.world.noise_code, cfg.world.noise_phase) = (0.0, 0.0),
                    [code, phase] if code >= 0.0 && phase >= 0.0 => {
                        (cfg.world.noise_code, cfg.world.noise_phase) = (code, phase)
                    }
                    _ => anyhow::bail!("noise=0 ou noise=<code_m>:<phase_m>"),
                }
            }
            "slips" => {
                let every = net_number(k, v)?;
                cfg.world.slip_every_s = (every > 0.0).then_some(every);
            }
            "orbit_errors" => {
                cfg.world.ssr_offsets = match *v {
                    "0" => false,
                    "1" => true,
                    _ => anyhow::bail!("orbit_errors=0 ou orbit_errors=1"),
                }
            }
            "iono" => {
                let f = net_numbers(k, v, ':', &[1, 3, 4])?;
                atm.iono.vtec_tecu = f[0];
                if f.len() >= 3 {
                    (atm.iono.grad_east, atm.iono.grad_north) = (f[1], f[2]);
                }
                if f.len() == 4 {
                    atm.iono.drift_tecu_h = f[3];
                }
            }
            "iono_bump" => {
                let p: Vec<&str> = v.split(':').collect();
                if !(3..=4).contains(&p.len()) {
                    anyhow::bail!(
                        "iono_bump=<TECU>:<est_km>,<nord_km>:<rayon_km>[:<v_est>,<v_nord>]"
                    );
                }
                let centre = net_numbers(k, p[1], ',', &[2])?;
                let speed = match p.get(3) {
                    Some(x) => net_numbers(k, x, ',', &[2])?,
                    None => vec![0.0, 0.0],
                };
                let radius_km = net_number(k, p[2])?;
                if radius_km <= 0.0 {
                    anyhow::bail!("iono_bump : rayon strictement positif attendu");
                }
                atm.iono.bump = Some(IonoBump {
                    amplitude_tecu: net_number(k, p[0])?,
                    east_km: centre[0],
                    north_km: centre[1],
                    radius_km,
                    speed_east_kmh: speed[0],
                    speed_north_kmh: speed[1],
                });
            }
            "iono_wave" => {
                let f = net_numbers(k, v, ':', &[4])?;
                if f[1] <= 0.0 || f[2] <= 0.0 {
                    anyhow::bail!("iono_wave : longueur d'onde et période strictement positives");
                }
                atm.iono.wave = Some(IonoWave {
                    amplitude_tecu: f[0],
                    wavelength_km: f[1],
                    period_s: f[2] * 60.0,
                    azimuth_deg: f[3],
                });
            }
            "iono_rays" => {
                atm.iono.rays = match *v {
                    "shell" => IonoRays::Shell,
                    "parallel" => IonoRays::Parallel,
                    _ => anyhow::bail!("iono_rays=shell ou iono_rays=parallel"),
                }
            }
            "tropo" => {
                let f = net_numbers(k, v, ':', &[1, 3, 5])?;
                atm.tropo.zwd_m = f[0];
                if f.len() >= 3 {
                    // Pentes données en mm par 100 km.
                    (atm.tropo.grad_east, atm.tropo.grad_north) = (f[1] / 1000.0, f[2] / 1000.0);
                }
                if f.len() == 5 {
                    (atm.tropo.zwd_amplitude, atm.tropo.zwd_period_s) = (f[3], f[4]);
                }
            }
            "tropo_p" => {
                let f = net_numbers(k, v, ':', &[1, 3])?;
                atm.tropo.pressure_hpa = f[0];
                if f.len() == 3 {
                    (atm.tropo.pressure_east, atm.tropo.pressure_north) = (f[1], f[2]);
                }
            }
            "tropo_grad" => {
                let f = net_numbers(k, v, ':', &[2])?;
                (atm.tropo.gradient_north_m, atm.tropo.gradient_east_m) =
                    (f[0] / 1000.0, f[1] / 1000.0);
            }
            "net" => {
                let p: Vec<&str> = v.split(':').collect();
                let usage =
                    "net=triangle:<côté_km> | grid:<nx>x<ny>:<pas_km> | sparse:<nx>x<ny>:<pas_km>";
                let km = net_number(k, p.last().copied().unwrap_or(""))?;
                if km <= 0.0 {
                    anyhow::bail!("{usage}");
                }
                let points = match p[..] {
                    ["triangle", _] => simnet::triangle(km),
                    [kind @ ("grid" | "sparse"), size, _] => {
                        let (nx, ny) = size
                            .split_once('x')
                            .and_then(|(a, b)| {
                                Some((a.parse::<usize>().ok()?, b.parse::<usize>().ok()?))
                            })
                            .filter(|(a, b)| (1..=30).contains(a) && (1..=30).contains(b))
                            .ok_or_else(|| anyhow::anyhow!("{usage} (au plus 30 x 30)"))?;
                        if kind == "grid" {
                            simnet::grid(nx, ny, km)
                        } else {
                            simnet::sparse(nx, ny, km, seed)
                        }
                    }
                    _ => anyhow::bail!("{usage}"),
                };
                for (e, n) in points {
                    n_net += 1;
                    cfg.receivers.push(NetReceiver::base(
                        &format!("B{n_net:03}"),
                        cfg.atmosphere.geodetic_at(e, n, center.h),
                    ));
                }
            }
            "base" | "rover" => {
                let r = net_receiver(k, v, &cfg.atmosphere)?;
                cfg.receivers.push(r);
            }
            _ => anyhow::bail!(
                "option inconnue : {k} (lat, lon, h, net, base, rover, iono, iono_bump, iono_wave, \
                 iono_rays, tropo, tropo_p, tropo_grad, orbit_errors, noise, slips, systems)"
            ),
        }
    }
    if cfg.receivers.is_empty() {
        // Rien de demandé : un triangle de 50 km et un rover fixe à l'intérieur.
        for (k, (e, n)) in simnet::triangle(50.0).into_iter().enumerate() {
            cfg.receivers.push(NetReceiver::base(
                &format!("B{:03}", k + 1),
                cfg.atmosphere.geodetic_at(e, n, center.h),
            ));
        }
        cfg.receivers.push(NetReceiver::rover(
            "ROV1",
            cfg.atmosphere.geodetic_at(3.0, -2.0, center.h),
            Motion::Static,
        ));
    }
    for (i, r) in cfg.receivers.iter().enumerate() {
        if cfg.receivers[..i].iter().any(|x| x.name == r.name) {
            anyhow::bail!("deux récepteurs s'appellent {}", r.name);
        }
    }
    Ok(cfg)
}

/// `gnss-sim network` : simule le réseau et écrit ses fichiers (voir l'en-tête du module).
fn network(
    dir: &str,
    duration_s: f64,
    interval_s: f64,
    seed: u64,
    options: &[String],
) -> anyhow::Result<()> {
    use gnss_engine::products::{write_rinex_nav_dated, write_rinex_obs_dated, RinexVersion};
    use gnss_engine::simnet::{self, NetworkTruth, Role};
    use std::fmt::Write as _;
    let cfg = network_config(duration_s, interval_s, seed, options)?;
    let run = simnet::simulate(&cfg);
    std::fs::create_dir_all(dir)?;
    let d = std::path::Path::new(dir);
    // Fichiers datés du début de la simulation : les mêmes arguments redonnent les mêmes octets.
    let created = cfg.world.start.to_unix_utc();
    let truth = NetworkTruth::from_run(&cfg, &run);
    let mut coordinates = String::from("station,x,y,z\n");
    for (k, r) in run.receivers.iter().enumerate() {
        let wcfg = cfg
            .receiver_config(k)
            .ok_or_else(|| anyhow::anyhow!("récepteur {k} sans configuration"))?;
        let marker = r.receiver.marker.to_ecef();
        let header = sim_obs_header(&wcfg, &r.receiver.name, marker);
        std::fs::write(
            d.join(format!("{}.obs", r.receiver.name)),
            write_rinex_obs_dated(&header, &r.obs, created),
        )?;
        // Coordonnées « publiées » : celles des récepteurs fixes (un rover mobile n'en a pas).
        if r.receiver.motion == gnss_engine::sim::Motion::Static {
            let _ = writeln!(
                coordinates,
                "{},{:.4},{:.4},{:.4}",
                r.receiver.name, marker[0], marker[1], marker[2]
            );
        }
    }
    std::fs::write(
        d.join(&truth.nav),
        write_rinex_nav_dated(&run.nav, RinexVersion::V304, created),
    )?;
    std::fs::write(d.join("truth.json"), truth.to_json()?)?;
    std::fs::write(d.join("coordonnees.csv"), coordinates)?;
    // Compte rendu : qui, où, et à quelles distances.
    let bases: Vec<_> = cfg
        .receivers
        .iter()
        .filter(|r| r.role == Role::Base)
        .collect();
    let mut dist: Vec<f64> = Vec::new();
    for (i, a) in bases.iter().enumerate() {
        for b in &bases[i + 1..] {
            dist.push(simnet::distance_km(&a.marker, &b.marker));
        }
    }
    dist.sort_by(|a, b| a.total_cmp(b));
    let distances = match (dist.first(), dist.last()) {
        (Some(min), Some(max)) => format!(", distances entre bases de {min:.1} à {max:.1} km"),
        _ => String::new(),
    };
    eprintln!(
        "network : {} bases et {} rovers{distances}, {} époques par récepteur, écrits dans {dir} \
         (<NOM>.obs, brdc.nav, truth.json, coordonnees.csv)",
        bases.len(),
        cfg.receivers.len() - bases.len(),
        run.receivers.first().map_or(0, |r| r.obs.len()),
    );
    for r in &truth.receivers {
        eprintln!(
            "  {:<9} {:5}  est {:8.3} km  nord {:8.3} km  h {:7.1} m{}",
            r.name,
            if r.role == Role::Base {
                "base"
            } else {
                "rover"
            },
            r.east_km,
            r.north_km,
            r.h_m,
            if r.moving { "  (mobile)" } else { "" }
        );
    }
    Ok(())
}

/// Scénario de métier demandé à `gnss-sim rover` (nom nouveau, ou « metier:<nom> »).
fn scenario_metier(p: &str) -> Option<rtkc_hub::sim_scenarios::Scenario> {
    rtkc_hub::sim_scenarios::Scenario::parse(p.strip_prefix("metier:").unwrap_or(p))
}

/// Faux caster de banc (bases de démo autour d'Avignon, montages NEAR et VBS) pour essayer la
/// flotte sans aucun vrai caster.
async fn caster_factice(adresse: &str) -> anyhow::Result<()> {
    use rtkc_hub::sim_flotte::faux_caster::{FauxCaster, ReglagesFauxCaster};
    let c = FauxCaster::demarrer(adresse, ReglagesFauxCaster::default()).await?;
    eprintln!(
        "caster factice sur {} (centipede/centipede ; NEAR, VBS, BASE11…BASE33)",
        c.adresse
    );
    loop {
        tokio::time::sleep(Duration::from_secs(10)).await;
        let s = &c.stats;
        use std::sync::atomic::Ordering::Relaxed;
        eprintln!(
            "caster factice : {} actives, {} connexions, {} refus, {} GGA, {} octets",
            s.actives.load(Relaxed),
            s.connexions.load(Relaxed),
            s.refus.load(Relaxed),
            s.gga.load(Relaxed),
            s.octets.load(Relaxed)
        );
    }
}

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    let a: Vec<String> = std::env::args().skip(1).collect();
    let f = |i: usize, d: f64| a.get(i).and_then(|v| v.parse().ok()).unwrap_or(d);
    match a.first().map(|s| s.as_str()) {
        Some("source") if a.len() >= 5 => {
            source(
                &a[1],
                a[2].parse()?,
                &a[3],
                &a[4],
                Llh {
                    lat: f(5, 43.949_317),
                    lon: f(6, 4.805_528),
                    h: f(7, 87.3),
                },
            )
            .await
        }
        Some("world") if a.len() >= 5 => world(&a[1], a[2].parse()?, &a[3], &a[4], &a[5..]).await,
        Some("f9p") if a.len() >= 2 => raw_receiver(&a[1], &a[2..], false).await,
        Some("mosaic") if a.len() >= 2 => raw_receiver(&a[1], &a[2..], true).await,
        Some("files") if a.len() >= 2 => {
            // Positionnels (durée, intervalle, graine) puis options clé=valeur, dans cet ordre.
            let n_pos = a[2..]
                .iter()
                .take_while(|v| !v.contains('='))
                .count()
                .min(3);
            files(
                &a[1],
                f(2, 3600.0),
                f(3, 30.0),
                f(4, 1.0) as u64,
                &a[2 + n_pos..],
            )
        }
        Some("network") if a.len() >= 2 => {
            // Comme `files` : positionnels (durée, intervalle, graine) puis options clé=valeur.
            let n_pos = a[2..]
                .iter()
                .take_while(|v| !v.contains('='))
                .count()
                .min(3);
            network(
                &a[1],
                f(2, 3600.0),
                f(3, 30.0),
                f(4, 1.0) as u64,
                &a[2 + n_pos..],
            )
        }
        Some("vbsd") if a.len() >= 4 => {
            vbsd(
                a[1].parse()?,
                a[2].clone(),
                a[3].parse()?,
                f(4, 13.0),
                f(5, 60.0),
                f(6, 20.0) as u64,
            )
            .await
        }
        Some("flotte") => {
            let code = rtkc_hub::sim_flotte::commande(&a[1..]).await?;
            if code != 0 {
                std::process::exit(code);
            }
            Ok(())
        }
        Some("caster-factice") if a.len() >= 2 => caster_factice(&a[1]).await,
        // Scénarios de métier (géomètre, tracteur…) : rover réaliste de la flotte. Les anciens
        // profils gardent leur comportement ; « metier:<nom> » force le scénario de métier.
        Some("rover")
            if a.len() >= 8
                && Profile::parse(&a[7]).is_none()
                && scenario_metier(&a[7]).is_some() =>
        {
            let s = scenario_metier(&a[7])
                .ok_or_else(|| anyhow::anyhow!("scénario inconnu : {}", a[7]))?;
            rtkc_hub::sim_flotte::rover_seul(
                &a[1],
                a[2].parse()?,
                &a[3],
                a[4].parse()?,
                a[5].parse()?,
                f(6, 30.0),
                s,
            )
            .await
        }
        Some("rover") if a.len() >= 6 => {
            rover(
                &a[1],
                a[2].parse()?,
                &a[3],
                a[4].parse()?,
                a[5].parse()?,
                f(6, 30.0) as u64,
                match a.get(7) {
                    None => Profile::Statique,
                    Some(p) => {
                        Profile::parse(p).ok_or_else(|| anyhow::anyhow!("profil inconnu : {p}"))?
                    }
                },
            )
            .await
        }
        _ => {
            eprintln!("usage : gnss-sim flotte <fichier.toml> [options] | caster-factice <adresse:port> | source <hôte> <port> <mount> <mdp> [lat lon h] | world <hôte> <port> <mount> <mdp> [clé=valeur…] | files <dossier> [durée interval seed] [lat= lon= h= rcv_seed= marker= arp_h=] | network <dossier> [durée interval seed] [lat= lon= h= net= base= rover= iono= iono_bump= iono_wave= iono_rays= tropo= tropo_p= tropo_grad= orbit_errors= noise= slips= systems=] | rover <hôte> <port> <mount> <lat> <lon> [s] [statique|pieton|agricole|vehicule|drone|fige|saut|geometre|tracteur|moissonneuse|pulverisateur|voiture|train|bateau|avion|metier:<scénario>] | vbsd <port> <hôte caster> <port caster> [min_km max_km passthrough_s]");
            std::process::exit(2)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// `gnss-sim files` : sans option, le jeu de toujours ; avec, une station placée, d'un autre
    /// récepteur, avec sa hauteur d'antenne (deux appels donnent une paire base / rover).
    #[test]
    fn options_de_files() {
        let (cfg, marker) = files_config(3600.0, 30.0, 1, &[]).unwrap();
        let defaut = gnss_engine::sim::SimConfig::default();
        assert_eq!(marker, "SIM0");
        assert_eq!(cfg.marker.lat, defaut.marker.lat);
        assert_eq!(cfg.receiver_seed, 0);
        let o: Vec<String> = [
            "lat=43.6",
            "lon=1.48",
            "h=150",
            "rcv_seed=2",
            "marker=SIMB",
            "arp_h=1.2",
        ]
        .iter()
        .map(|s| s.to_string())
        .collect();
        let (cfg, marker) = files_config(7200.0, 30.0, 7, &o).unwrap();
        assert_eq!(marker, "SIMB");
        assert!((cfg.marker.lat.to_degrees() - 43.6).abs() < 1e-12);
        assert!((cfg.marker.lon.to_degrees() - 1.48).abs() < 1e-12);
        assert_eq!(cfg.marker.h, 150.0);
        assert_eq!((cfg.seed, cfg.receiver_seed), (7, 2));
        assert_eq!(cfg.arp_offset_enu, [0.0, 0.0, 1.2]);
        assert_eq!(cfg.duration_s, 7200.0);
        for mauvais in ["lat", "lat=abc", "inconnue=1", "h=NaN"] {
            assert!(
                files_config(3600.0, 30.0, 1, &[mauvais.to_string()]).is_err(),
                "{mauvais}"
            );
        }
    }

    /// Deux lancements de `gnss-sim files` aux mêmes graines écrivent les mêmes fichiers, octet
    /// pour octet (station à sa propre graine de récepteur, comme la paire du banc « lignes de
    /// base »). Avant : les biais du récepteur, donc toutes les mesures, changeaient d'un
    /// lancement à l'autre, l'ordre des biais de phase SSR aussi, et les RINEX portaient l'heure
    /// du système.
    #[test]
    fn files_memes_graines_memes_octets() {
        let o: Vec<String> = [
            "lat=43.5746",
            "lon=1.3751",
            "h=158",
            "rcv_seed=2",
            "marker=SIMB",
            "arp_h=0.8",
        ]
        .iter()
        .map(|s| s.to_string())
        .collect();
        let noms = [
            "sim.obs",
            "sim.nav",
            "sim.sp3",
            "sim.clk",
            "sim.bia",
            "sim.rtcm",
            "truth.json",
        ];
        let tmp = tempfile::tempdir().unwrap();
        let lancer = |nom: &str| {
            let d = tmp.path().join(nom);
            files(d.to_str().unwrap(), 600.0, 30.0, 1, &o).unwrap();
            noms.map(|f| std::fs::read(d.join(f)).unwrap())
        };
        let premier = lancer("a");
        assert!(premier.iter().all(|f| !f.is_empty()));
        for k in 0..4 {
            let autre = lancer(&format!("b{k}"));
            for (i, nom) in noms.iter().enumerate() {
                assert!(premier[i] == autre[i], "{nom} diffère au lancement {k}");
            }
        }
        // Date de création : le début de la simulation (31/10/2026 10:00 UTC), dans les deux RINEX.
        for i in [0, 1] {
            let texte = String::from_utf8_lossy(&premier[i]);
            let ligne = texte
                .lines()
                .find(|l| l.ends_with("PGM / RUN BY / DATE"))
                .unwrap();
            assert!(ligne.contains("20261031 100000 UTC"), "{ligne}");
        }
        // Une autre graine de récepteur change les mesures, pas les orbites.
        let mut o3 = o.clone();
        o3[3] = "rcv_seed=3".into();
        let d = tmp.path().join("c");
        files(d.to_str().unwrap(), 600.0, 30.0, 1, &o3).unwrap();
        assert!(std::fs::read(d.join("sim.obs")).unwrap() != premier[0]);
        assert!(std::fs::read(d.join("sim.sp3")).unwrap() == premier[2]);
    }

    fn opts(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    /// `gnss-sim network` : sans option, un triangle de 50 km et un rover fixe sous l'atmosphère
    /// par défaut ; avec, le réseau, les rovers et l'atmosphère demandés ; une option mal écrite
    /// est refusée avec un message.
    #[test]
    fn options_de_network() {
        use gnss_engine::sim::{Motion, SimConfig};
        use gnss_engine::simatmo::{IonoField, IonoRays, TropoField};
        use gnss_engine::simnet::{distance_km, Role};
        let cfg = network_config(3600.0, 30.0, 1, &[]).unwrap();
        let noms: Vec<&str> = cfg.receivers.iter().map(|r| r.name.as_str()).collect();
        assert_eq!(noms, ["B001", "B002", "B003", "ROV1"]);
        assert_eq!(cfg.receivers[3].role, Role::Rover);
        assert_eq!(cfg.receivers[3].motion, Motion::Static);
        assert_eq!(cfg.atmosphere.origin, SimConfig::default().marker);
        assert_eq!(cfg.atmosphere.t0, cfg.world.start);
        assert_eq!(cfg.atmosphere.iono, IonoField::default());
        assert_eq!(cfg.atmosphere.tropo, TropoField::default());
        let d = distance_km(&cfg.receivers[0].marker, &cfg.receivers[1].marker);
        assert!((d - 50.0).abs() < 0.3, "{d}");
        assert!(cfg.world.ssr_offsets && cfg.world.noise_code > 0.0);

        let cfg = network_config(
            600.0,
            1.0,
            9,
            &opts(&[
                "net=grid:2x2:40",
                "base=TEMO:5,-3,420:arp_h=1.2",
                "base=LOIN@44.0,1.5",
                "rover=TRAC:-10,-8:line:8:60:5",
                "rover=DRON:5,5,400:circle:200:120:arp_h=0.3",
                "rover=TOUT:0,0:arp_h=2:line:3:270",
                "lat=43.6",
                "lon=1.4",
                "h=150",
                "iono=20:2:-3:0.5",
                "iono_bump=4:-60,0:30:120,-10",
                "iono_wave=0.4:150:15:135",
                "iono_rays=parallel",
                "tropo=0.2:10:-4:0.01:3600",
                "tropo_p=-5:1:0.5",
                "tropo_grad=1:-0.5",
                "orbit_errors=0",
                "noise=0",
                "slips=120",
                "systems=GEC",
            ]),
        )
        .unwrap();
        let a = &cfg.atmosphere;
        assert!((a.origin.lat.to_degrees() - 43.6).abs() < 1e-12 && a.origin.h == 150.0);
        let noms: Vec<&str> = cfg.receivers.iter().map(|r| r.name.as_str()).collect();
        assert_eq!(
            noms,
            ["B001", "B002", "B003", "B004", "TEMO", "LOIN", "TRAC", "DRON", "TOUT"]
        );
        // Positions : en kilomètres autour du centre (donné après, peu importe l'ordre), à sa
        // hauteur si elle n'est pas dite, ou en degrés.
        let plan = |k: usize| a.plane_km(cfg.receivers[k].marker.lat, cfg.receivers[k].marker.lon);
        let proche =
            |p: (f64, f64), e: f64, n: f64| (p.0 - e).abs() < 1e-9 && (p.1 - n).abs() < 1e-9;
        assert!(proche(plan(0), -20.0, -20.0) && proche(plan(3), 20.0, 20.0));
        assert_eq!(cfg.receivers[0].marker.h, 150.0);
        let temo = &cfg.receivers[4];
        assert!(proche(plan(4), 5.0, -3.0));
        assert_eq!(
            (temo.marker.h, temo.arp_h, temo.role),
            (420.0, 1.2, Role::Base)
        );
        let loin = &cfg.receivers[5];
        assert!((loin.marker.lat.to_degrees() - 44.0).abs() < 1e-12);
        assert!((loin.marker.lon.to_degrees() - 1.5).abs() < 1e-12 && loin.marker.h == 150.0);
        assert_eq!(
            cfg.receivers[6].motion,
            Motion::Line {
                speed_mps: 8.0,
                azimuth: 60f64.to_radians(),
                length_m: 5000.0
            }
        );
        assert_eq!(
            cfg.receivers[7].motion,
            Motion::Circle {
                radius_m: 200.0,
                period_s: 120.0
            }
        );
        assert_eq!(
            (cfg.receivers[7].arp_h, cfg.receivers[7].marker.h),
            (0.3, 400.0)
        );
        assert_eq!(
            cfg.receivers[8].motion,
            Motion::Line {
                speed_mps: 3.0,
                azimuth: 270f64.to_radians(),
                length_m: 0.0
            }
        );
        assert_eq!(cfg.receivers[8].arp_h, 2.0);
        // Atmosphère.
        let i = &a.iono;
        assert_eq!(
            (
                i.vtec_tecu,
                i.grad_east,
                i.grad_north,
                i.drift_tecu_h,
                i.rays
            ),
            (20.0, 2.0, -3.0, 0.5, IonoRays::Parallel)
        );
        let b = i.bump.unwrap();
        assert_eq!(
            (b.amplitude_tecu, b.east_km, b.north_km, b.radius_km),
            (4.0, -60.0, 0.0, 30.0)
        );
        assert_eq!((b.speed_east_kmh, b.speed_north_kmh), (120.0, -10.0));
        let w = i.wave.unwrap();
        assert_eq!(
            (w.amplitude_tecu, w.wavelength_km, w.period_s, w.azimuth_deg),
            (0.4, 150.0, 900.0, 135.0)
        );
        let t = &a.tropo;
        assert_eq!((t.zwd_m, t.grad_east, t.grad_north), (0.2, 0.01, -0.004));
        assert_eq!((t.zwd_amplitude, t.zwd_period_s), (0.01, 3600.0));
        assert_eq!(
            (t.pressure_hpa, t.pressure_east, t.pressure_north),
            (-5.0, 1.0, 0.5)
        );
        assert_eq!((t.gradient_north_m, t.gradient_east_m), (0.001, -0.0005));
        // Monde.
        let w = &cfg.world;
        assert_eq!((w.duration_s, w.interval_s, w.seed), (600.0, 1.0, 9));
        assert!(!w.ssr_offsets);
        assert_eq!((w.noise_code, w.noise_phase), (0.0, 0.0));
        assert_eq!(w.slip_every_s, Some(120.0));
        assert_eq!(w.systems.len(), 3);
        // Maillage à trous : treize bases sur seize, les mêmes pour la même graine.
        let trous = |seed| network_config(60.0, 30.0, seed, &opts(&["net=sparse:4x4:35"])).unwrap();
        assert_eq!(trous(1).receivers.len(), 13);
        assert_eq!(trous(1).receivers, trous(1).receivers);
        assert!(trous(1).receivers != trous(2).receivers);
        assert_eq!(
            network_config(60.0, 30.0, 1, &opts(&["noise=0.5:0.003"]))
                .unwrap()
                .world
                .noise_phase,
            0.003
        );
        for mauvais in [
            "base",
            "base=AA",
            "base=../A:1,2",
            "base=TROPLONGNOM:1,2",
            "base=A:1",
            "base=A:1,2:line:3:4",
            "base=A@95,2",
            "rover=R:1,2:line:3",
            "rover=R:1,2:circle:10:0",
            "rover=R:1,2:vole",
            "net=grid:3:40",
            "net=grid:0x3:40",
            "net=triangle:0",
            "net=cercle:10",
            "iono=1:2",
            "iono=abc",
            "iono_bump=4:0,0:0",
            "iono_wave=1:0:10:90",
            "iono_rays=plan",
            "tropo=0.1:2",
            "tropo_grad=1",
            "orbit_errors=oui",
            "noise=1",
            "lat=89.5",
            "inconnue=1",
        ] {
            assert!(
                network_config(600.0, 30.0, 1, &opts(&[mauvais])).is_err(),
                "{mauvais}"
            );
        }
        assert!(network_config(600.0, 30.0, 1, &opts(&["base=A:1,2", "rover=A:3,4"])).is_err());
        assert!(network_config(0.0, 30.0, 1, &[]).is_err());
        assert!(network_config(600.0, 0.0, 1, &[]).is_err());
    }

    /// Les fichiers de `gnss-sim network` : les mêmes octets à chaque lancement, et des RINEX
    /// cohérents avec la vérité. L'ionosphère entre deux bases, tirée des phases **relues dans
    /// les fichiers** (avec les ambiguïtés de la vérité), est celle de la vérité à la précision
    /// du format RINEX (un millième de cycle par mesure).
    #[test]
    fn network_fichiers_reproductibles_et_coherents() {
        use gnss_engine::models::iono_delay_m;
        use gnss_engine::products::{parse_rinex_nav, parse_rinex_obs};
        use gnss_engine::sat::{frequency, Sat, Signal, C};
        use gnss_engine::simnet::NetworkTruth;
        let o = opts(&[
            "lat=43.6",
            "lon=1.4",
            "h=150",
            "net=triangle:40",
            "rover=MOBI:-5,-4,180:line:20:45:3:arp_h=1.8",
            "iono_bump=3:10,0:40:60,0",
            "noise=0",
        ]);
        let noms = [
            "B001.obs",
            "B002.obs",
            "B003.obs",
            "MOBI.obs",
            "brdc.nav",
            "truth.json",
            "coordonnees.csv",
        ];
        let tmp = tempfile::tempdir().unwrap();
        let lancer = |nom: &str, o: &[String]| {
            let d = tmp.path().join(nom);
            network(d.to_str().unwrap(), 300.0, 30.0, 4, o).unwrap();
            noms.map(|f| std::fs::read(d.join(f)).unwrap())
        };
        let premier = lancer("a", &o);
        assert!(premier.iter().all(|f| !f.is_empty()));
        for k in 0..3 {
            let autre = lancer(&format!("b{k}"), &o);
            for (i, nom) in noms.iter().enumerate() {
                assert!(premier[i] == autre[i], "{nom} diffère au lancement {k}");
            }
        }
        // Autre atmosphère : autres mesures, mêmes éphémérides.
        let mut o2 = o.clone();
        o2.push("iono=25".into());
        let autre = lancer("c", &o2);
        assert!(autre[0] != premier[0] && autre[4] == premier[4]);

        let texte = |i: usize| String::from_utf8(premier[i].clone()).unwrap();
        let truth = NetworkTruth::from_json(&premier[5]).unwrap();
        assert_eq!(truth.receivers.len(), 4);
        assert_eq!(truth.nav, "brdc.nav");
        // Coordonnées « publiées » : les récepteurs fixes seulement, au dixième de millimètre.
        let csv = texte(6);
        let lignes: Vec<&str> = csv.lines().collect();
        assert_eq!(lignes.len(), 4, "{csv}");
        assert_eq!(lignes[0], "station,x,y,z");
        let b1 = truth.receiver("B001").unwrap();
        assert_eq!(
            lignes[1],
            format!("B001,{:.4},{:.4},{:.4}", b1.ecef[0], b1.ecef[1], b1.ecef[2])
        );
        assert!(!csv.contains("MOBI"));
        // Navigation : 24 GPS et 24 Galileo.
        let mut nav = gnss_engine::eph::NavStore::new();
        parse_rinex_nav(&texte(4), &mut nav).unwrap();
        assert_eq!(nav.sats().len(), 48);
        // RINEX : repère, hauteur d'antenne, date du début de la simulation, époques de la vérité.
        let rinex: Vec<_> = (0..4)
            .map(|i| parse_rinex_obs(&texte(i)).unwrap())
            .collect();
        assert_eq!(rinex[3].header.marker.trim(), "MOBI");
        assert_eq!(rinex[3].header.antenna_delta_hen, [1.8, 0.0, 0.0]);
        assert!(texte(0).contains("20261031 100000 UTC"));
        let mobile = truth.receiver("MOBI").unwrap();
        assert!(mobile.moving && mobile.arp_h_m == 1.8);
        // Aller-retour sur 3 km à 20 m/s : au bout de 300 s (6 km), retour au point de départ.
        let ecart =
            |a: [f64; 3], b: [f64; 3]| gnss_engine::models::norm(&gnss_engine::models::sub(&a, &b));
        assert!((ecart(mobile.epochs[5].ecef, mobile.ecef) - 3000.0).abs() < 1.0);
        assert!(ecart(mobile.epochs[10].ecef, mobile.ecef) < 0.01);
        for (r, t) in rinex.iter().zip(&truth.receivers) {
            assert_eq!(r.epochs.len(), 11);
            assert_eq!(t.epochs.len(), 11);
            for (e, v) in r.epochs.iter().zip(&t.epochs) {
                assert!((e.t.diff(rinex[0].epochs[0].t) - v.t_s).abs() < 1e-6);
                assert_eq!(e.sats.len(), v.sats.len());
            }
        }
        // Ionosphère en double différence B001 − B002, phases L1 et L2 (ou E1 et E5a) du fichier.
        let phase_m = |r: usize, k: usize, sat: Sat, sig: Signal| {
            let o = rinex[r].epochs[k].sats.iter().find(|s| s.sat == sat)?;
            let x = o.signals.iter().find(|x| x.sig == sig)?;
            let v = truth.receivers[r].epochs[k].sat(&sat.to_string())?;
            let n = *v.amb.get(&sig.to_string())?;
            let lambda = C / frequency(sat.sys, sig.band, None)?;
            Some(lambda * (x.phase? - n as f64 - v.windup_cycles))
        };
        let (mut n, mut pire, mut plus_grande) = (0usize, 0.0f64, 0.0f64);
        for k in 0..11 {
            for (lettre, s1, s2) in [('G', "1C", "2W"), ('E', "1C", "5Q")] {
                let (s1, s2) = (Signal::parse(s1).unwrap(), Signal::parse(s2).unwrap());
                let communs: Vec<Sat> = truth.receivers[0].epochs[k]
                    .sats
                    .iter()
                    .filter(|s| s.sat.starts_with(lettre))
                    .filter(|s| truth.receivers[1].epochs[k].sat(&s.sat).is_some())
                    .filter_map(|s| Sat::parse(&s.sat))
                    .collect();
                let (reference, autres) = communs.split_first().unwrap();
                let k_iono = |sig: Signal| {
                    iono_delay_m(1.0, frequency(reference.sys, sig.band, None).unwrap())
                };
                let gf = |r: usize, sat: Sat| {
                    phase_m(r, k, sat, s1).unwrap() - phase_m(r, k, sat, s2).unwrap()
                };
                let stec = |r: usize, sat: Sat| {
                    truth.receivers[r].epochs[k]
                        .sat(&sat.to_string())
                        .unwrap()
                        .stec_tecu
                };
                for &sat in autres {
                    let mesure =
                        (gf(1, sat) - gf(1, *reference)) - (gf(0, sat) - gf(0, *reference));
                    let vrai = (k_iono(s2) - k_iono(s1))
                        * ((stec(1, sat) - stec(1, *reference))
                            - (stec(0, sat) - stec(0, *reference)));
                    pire = pire.max((mesure - vrai).abs());
                    plus_grande = plus_grande.max(vrai.abs());
                    n += 1;
                }
            }
        }
        eprintln!(
            "fichiers : {n} doubles différences, pire écart {:.2} mm, ionosphère jusqu'à {:.0} mm",
            pire * 1e3,
            plus_grande * 1e3
        );
        assert!(n > 100, "{n}");
        assert!(pire < 1.5e-3, "{pire}");
        assert!(plus_grande > 0.03, "{plus_grande}");
    }

    /// Le banc « lignes de base » (bench/mrtklib/jeux/lignes-de-base-simule.sh) passe sur une
    /// paire sortie de `gnss-sim network` : les deux stations du banc simulé (8,7 km, antennes à
    /// 1,5 m et 0,8 m), cette fois sous l'atmosphère commune par défaut. Même chemin que
    /// `gnss-ppp ppk` sur fichiers RINEX, mêmes sessions (deux d'une heure, départ à froid),
    /// mêmes mesures et mêmes seuils que le banc : en GPS seul, Galileo seul et les deux, statique
    /// et cinématique, plus de la moitié des époques fixées, aucune fausse fixation (5 cm en
    /// plan, 10 cm en hauteur), biais médian sous 3 cm en plan et 5 cm en hauteur, et première
    /// fixation médiane en GPS + Galileo dans les 150 premières secondes.
    #[test]
    fn banc_lignes_de_base_sur_une_paire_de_network() {
        use gnss_engine::models::{self, Geodetic};
        use gnss_engine::sat::Sys;
        use gnss_engine::simnet::NetworkTruth;
        use rtkc_hub::ppk;
        let tmp = tempfile::tempdir().unwrap();
        let d = tmp.path();
        network(
            d.to_str().unwrap(),
            7200.0,
            30.0,
            1,
            &opts(&[
                "lat=43.5677",
                "lon=1.4280",
                "h=180",
                "base=SIMA@43.5607,1.4809,207:arp_h=1.5",
                "base=SIMB@43.5746,1.3751,158:arp_h=0.8",
            ]),
        )
        .unwrap();
        let chemin = |f: &str| d.join(f).to_str().unwrap().to_string();
        let truth = NetworkTruth::from_json(&std::fs::read(d.join("truth.json")).unwrap()).unwrap();
        let (a, b) = (
            truth.receiver("SIMA").unwrap(),
            truth.receiver("SIMB").unwrap(),
        );
        let km = models::norm(&models::sub(&a.ecef, &b.ecef)) / 1000.0;
        assert!((km - 8.686).abs() < 0.01, "{km}");
        // Les deux stations ne voient pas la même atmosphère.
        let ecart_iono = a.epochs[0]
            .sats
            .iter()
            .filter_map(|s| Some((s.stec_tecu - b.epochs[0].sat(&s.sat)?.stec_tecu).abs()))
            .fold(0.0, f64::max);
        assert!(ecart_iono > 0.05, "{ecart_iono} TECU");
        assert!((a.epochs[0].zwd_m - b.epochs[0].zwd_m).abs() > 0.002);
        let pair = ppk::read_rinex_pair(
            &chemin("SIMA.obs"),
            &chemin("SIMB.obs"),
            &[chemin("brdc.nav")],
        )
        .unwrap();
        let (semaine, tow) = pair.rover.epochs[0].t.to_gps();
        let debut = semaine as f64 * 604_800.0 + tow;
        let geo = Geodetic::from_ecef(&b.ecef);
        let mediane = |mut v: Vec<f64>| {
            v.sort_by(|x, y| x.total_cmp(y));
            v[v.len() / 2]
        };
        for (mode, q) in [("statique", 0.0), ("cinématique", ppk::DEFAULT_Q)] {
            for (nom, systems) in [
                ("G", vec![Sys::Gps]),
                ("E", vec![Sys::Galileo]),
                ("G,E", vec![Sys::Gps, Sys::Galileo]),
            ] {
                let cas = format!("{mode}, {nom}");
                let opts = ppk::Options {
                    q,
                    elevation_mask_deg: Some(15.0),
                    systems: Some(systems),
                    ..Default::default()
                };
                let (opts, setup) = ppk::rinex_setup(&pair, a.ecef, None, opts);
                // Écarts (est, nord, haut) des époques fixées au repère vrai du rover, époques
                // attendues et délais de première fixation, sur les deux sessions.
                let mut fixees: Vec<[f64; 3]> = Vec::new();
                let (mut attendues, mut delais) = (0usize, Vec::new());
                for session in 0..2 {
                    let t0 = debut + 3600.0 * session as f64;
                    let (mut base, mut rover) =
                        (pair.base.epochs.clone(), pair.rover.epochs.clone());
                    ppk::window(&mut base, Some(t0), Some(t0 + 3599.0));
                    ppk::window(&mut rover, Some(t0), Some(t0 + 3599.0));
                    let res = ppk::run(&base, &rover, &pair.nav, setup.base_arp, &opts);
                    assert_eq!(res.summary.paired, 120, "{cas}");
                    attendues += res.summary.paired;
                    let premiere = res.epochs.iter().find(|e| e.status == "fixed");
                    delais.extend(premiere.map(|e| e.t_unix - res.summary.first_unix.unwrap()));
                    fixees.extend(
                        res.epochs
                            .iter()
                            .filter(|e| e.status == "fixed")
                            .map(|e| geo.to_enu(&models::sub(&[e.x, e.y, e.z], &b.ecef))),
                    );
                }
                assert_eq!(delais.len(), 2, "{cas} : une session sans fixation");
                let fausses = fixees
                    .iter()
                    .filter(|e| e[0].hypot(e[1]) > 0.05 || e[2].abs() > 0.10)
                    .count();
                let taux = fixees.len() as f64 / attendues as f64;
                let composante = |k: usize| mediane(fixees.iter().map(|e| e[k]).collect());
                let (me, mn, mu) = (composante(0), composante(1), composante(2));
                let premiere = 0.5 * (delais[0] + delais[1]);
                eprintln!(
                    "{cas:18} : {:3.0} % fixées, {fausses} fausses, première fixation à \
                     {premiere:3.0} s, biais {:.1} mm en plan, {:+.1} mm en hauteur",
                    100.0 * taux,
                    1e3 * me.hypot(mn),
                    1e3 * mu
                );
                assert!(taux >= 0.5, "{cas} : {:.0} % fixées", 100.0 * taux);
                assert_eq!(fausses, 0, "{cas}");
                assert!(
                    me.hypot(mn) < 0.03 && mu.abs() < 0.05,
                    "{cas} : biais {me} {mn} {mu}"
                );
                if nom == "G,E" {
                    assert!(
                        premiere <= 150.0,
                        "{cas} : première fixation à {premiere} s"
                    );
                }
            }
        }
    }

    /// Rover « mesuré » : les mesures d'un rover qui roule (10 m/s, aller-retour sur 1,5 km, à
    /// 1 Hz) et celles d'une base à 4 km, sorties de `gnss-sim network`, donnent par PPK la
    /// trajectoire écrite dans la vérité, au centimètre, époque par époque.
    #[test]
    fn rover_mobile_de_network_retrouve_par_ppk() {
        use gnss_engine::models::{self, Geodetic};
        use gnss_engine::simnet::NetworkTruth;
        use rtkc_hub::ppk;
        let tmp = tempfile::tempdir().unwrap();
        let d = tmp.path();
        network(
            d.to_str().unwrap(),
            180.0,
            1.0,
            7,
            &opts(&[
                "lat=45",
                "lon=3",
                "h=300",
                "base=BASE:0,0",
                "rover=MOBI:3,2.5,310:line:10:30:1.5",
            ]),
        )
        .unwrap();
        let chemin = |f: &str| d.join(f).to_str().unwrap().to_string();
        let truth = NetworkTruth::from_json(&std::fs::read(d.join("truth.json")).unwrap()).unwrap();
        let (base, mobile) = (
            truth.receiver("BASE").unwrap(),
            truth.receiver("MOBI").unwrap(),
        );
        let pair = ppk::read_rinex_pair(
            &chemin("BASE.obs"),
            &chemin("MOBI.obs"),
            &[chemin("brdc.nav")],
        )
        .unwrap();
        let (opts, setup) = ppk::rinex_setup(&pair, base.ecef, None, ppk::Options::default());
        let res = ppk::run(
            &pair.base.epochs,
            &pair.rover.epochs,
            &pair.nav,
            setup.base_arp,
            &opts,
        );
        assert_eq!(res.summary.paired, 181);
        assert!(res.summary.fixed_pct > 60.0, "{:?}", res.summary);
        let debut = res.summary.first_unix.unwrap();
        let (mut n, mut pire_plan, mut pire_haut) = (0usize, 0.0f64, 0.0f64);
        for e in res.epochs.iter().filter(|e| e.status == "fixed") {
            // La vérité de la même seconde.
            let k = (e.t_unix - debut).round() as usize;
            let vrai = mobile.epochs[k].ecef;
            assert!((mobile.epochs[k].t_s - (e.t_unix - debut)).abs() < 1e-3);
            let enu = Geodetic::from_ecef(&vrai).to_enu(&models::sub(&[e.x, e.y, e.z], &vrai));
            pire_plan = pire_plan.max(enu[0].hypot(enu[1]));
            pire_haut = pire_haut.max(enu[2].abs());
            n += 1;
        }
        // Le rover a bien roulé : 1,5 km aller, 300 m de retour, à hauteur constante.
        let parcouru = models::norm(&models::sub(&mobile.epochs[150].ecef, &mobile.ecef));
        assert!((parcouru - 1500.0).abs() < 0.5, "{parcouru}");
        let retour = models::norm(&models::sub(&mobile.epochs[180].ecef, &mobile.ecef));
        assert!((retour - 1200.0).abs() < 0.5, "{retour}");
        eprintln!(
            "rover mobile : {n} époques fixées sur 181, pire écart à la vérité {:.1} mm en plan, \
             {:.1} mm en hauteur",
            1e3 * pire_plan,
            1e3 * pire_haut
        );
        assert!(n > 100, "{n}");
        assert!(
            pire_plan < 0.03 && pire_haut < 0.06,
            "{pire_plan} {pire_haut}"
        );
    }
}
