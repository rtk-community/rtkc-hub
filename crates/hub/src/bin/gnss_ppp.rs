//! PPP / PPP-AR (moteur `gnss-engine`) :
//!
//!   gnss-ppp post [options]      post-traitement de fichiers
//!       --obs <rinex>            observations RINEX 3 (répétable, concaténées dans l'ordre)
//!       --rtcm <fichier>         ou un enregistrement RTCM brut (observations, éphémérides, SSR)
//!       --nav <rinex nav>        éphémérides radiodiffusées (répétable)
//!       --sp3 <f> --clk <f> --bia <f> --atx <f>   produits précis (répétables sauf --atx) ;
//!                                sans SP3 : corrections SSR de l'enregistrement RTCM, sinon
//!                                éphémérides seules (métrique)
//!       --blq <f>                surcharge océanique : fichier BLQ (service d'Onsala) ; la station
//!                                est cherchée par le nom du marqueur RINEX, ou --blq-station NOM ;
//!                                station absente : aucune surcharge, signalé dans le résumé
//!       --pole xp,yp             coordonnées du pôle (secondes d'arc, EOP) pour la marée polaire ;
//!                                sans cette option, pas de marée polaire
//!       --mode static|kinematic[=q]|fixed=x,y,z   (défaut : static)
//!       --ar | --no-ar           résolution des ambiguïtés (défaut : --ar si biais de phase)
//!       --systems G,E,R,C,J      constellations (défaut G,E)
//!       --elev <deg>             masque d'élévation (défaut 10)
//!       --ref x,y,z              référence ECEF pour les écarts ENU (défaut : APPROX POSITION)
//!       --start <s> --end <s>    fenêtre en secondes GPS, --decimate <s>
//!       --csv <f> --json <f>     sorties ; sans option : résumé JSON sur la sortie standard
//!       --quiet
//!
//!   gnss-ppp record <hôte> <port> <mountpoint> <minutes> <fichier> [utilisateur mot_de_passe]
//!       enregistre le flux RTCM brut d'un mountpoint (pour un post-traitement avec des produits
//!       IGS, `gnss-ppp post --rtcm`, ou une conversion RINEX)
//!   gnss-ppp convert --rtcm <fichier> --obs <rinex obs> [--nav <rinex nav>] [--marker NOM]
//!       convertit un enregistrement RTCM en RINEX 3 (observations, éphémérides) pour d'autres
//!       logiciels (RTKLIB, PRIDE, services PPP en ligne)
//!   gnss-ppp survey --obs <rinex> [--obs …] [--nav <f>] [--antenna "TYPE RADOME"] [--arp-height <m>]
//!                  [--sp3 <f> --clk <f> --bia <f>] [--atx <f>] [--json <f>]
//!       levé absolu depuis des fichiers RINEX (ou `--rtcm <f>`) : PPP statique GPS + Galileo et
//!       GPS seul, produits IGS/CODE trouvés ou téléchargés pour les jours couverts (sauf produits
//!       fournis), résultat ARP / repère / centre de phase L1 en ITRF2020 et ETRF2000 (RGF93 v2b)
//!   gnss-ppp ppk --base <rtcm> --rover <rtcm> [--base-pos x,y,z] [--near <unix_s>] [--q <m²/s>]
//!                [--csv <f>] [--json <f>]
//!       post-traitement cinématique : positions du rover par ligne de base depuis la base
//!       (ambiguïtés fixées), époque par époque ; sans --base-pos, la 1005/1006 du fichier de la
//!       base ; --q 0 pour un rover immobile (défaut 1500 : vol) ; bilan JSON sur la sortie standard
//!   gnss-ppp ppk --base-obs <rinex> --rover-obs <rinex> --nav <rinex nav> [--nav …]
//!                [--base-pos x,y,z] [--atx <f>] [--systems G,E] [--elev <deg>]
//!                [--start <s> --end <s>] [--q <m²/s>] [--csv <f>] [--json <f>]
//!       le même calcul depuis deux fichiers RINEX 3 (banc « lignes de base réelles » sur des
//!       stations RGP ou EPN) : --base-pos est la position publiée du repère de la base (sinon
//!       APPROX POSITION XYZ de son en-tête, approximative) ; les hauteurs d'antenne viennent des
//!       en-têtes, la position rendue est celle du repère du rover ; --atx applique les
//!       calibrations d'antenne si les deux sont connues ; fenêtre en secondes GPS comme `post`
//!   gnss-ppp live                service du hub : PPP-AR temps réel sur les bases `ppp_enabled`
//!       avec les corrections SSR du mountpoint configuré (ssr_config.ppp_mountpoint, sinon la
//!       sortie combinée de gnss-ssr) ; état dans base_ppp_state, historique dans base_ppp,
//!       alerte ppp:offset quand la solution fixée s'écarte de la référence déclarée.
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use gnss_codec::classify::{family, Family};
use gnss_codec::frame::{msg_type, Framer};
use gnss_codec::ssr::decode_ssr;
use gnss_codec::time::now_unix_ms;
use gnss_engine::ar::ArConfig;
use gnss_engine::eph::NavStore;
use gnss_engine::models::Geodetic;
use gnss_engine::ppp::{PosMode, Ppp, PppConfig, Solution};
use gnss_engine::products::{
    parse_antex, parse_bia, parse_clk, parse_rinex_nav, parse_rinex_obs, parse_sp3, AntennaMatch,
    Antex, BiasFile, ClockFile, PreciseProvider, RinexObsHeader, Sp3,
};
use gnss_engine::provider::{BiasSource, BroadcastProvider, SatProvider, SsrProvider};
use gnss_engine::sat::Sys;
use gnss_engine::ssr::SsrStore;
use gnss_engine::stream::Feeder;
use gnss_engine::tides::{parse_blq, OceanLoading, StationTides};
use gnss_engine::time::Epoch;
use rtkc_hub::alerts::{self, Level};
use rtkc_hub::config::{self, Config};
use rtkc_hub::ppp::{self, FeedInfo, Mean, PppSettings, Target};
use rtkc_hub::sync::{Recover, RecoverRw};
use rtkc_hub::{db, streams};
use serde_json::json;
use sqlx::PgPool;
use std::collections::HashMap;
use std::io::Write;
use std::sync::{Arc, LazyLock, RwLock};
use std::time::Duration;
use tokio::task::JoinHandle;

/// Couplage RTK + PPP : les tâches PPP et RTK du service y déposent leurs solutions.
static HYBRID: LazyLock<rtkc_hub::hybrid::HybridHub> = LazyLock::new(Default::default);

// =============================================================================================
// Post-traitement

#[derive(Default)]
struct PostArgs {
    obs: Vec<String>,
    rtcm: Option<String>,
    nav: Vec<String>,
    sp3: Vec<String>,
    clk: Vec<String>,
    bia: Vec<String>,
    atx: Vec<String>,
    /// Fichier BLQ de surcharge océanique et nom de station à y chercher.
    blq: Option<String>,
    blq_station: Option<String>,
    /// Coordonnées du pôle (xp, yp) en secondes d'arc, pour la marée polaire.
    pole: Option<(f64, f64)>,
    /// Antenne récepteur imposée (nom ANTEX), p. ex. quand le flux déclare ADVNULLANTENNA.
    antenna: Option<String>,
    /// Hauteur de l'ARP au-dessus du repère (m) : la solution est alors celle du repère.
    arp_height: Option<f64>,
    /// Date approchée de l'enregistrement RTCM (secondes Unix).
    near: Option<Epoch>,
    mode: Option<String>,
    ar: Option<bool>,
    systems: Option<String>,
    elev: Option<f64>,
    reference: Option<[f64; 3]>,
    start: Option<f64>,
    end: Option<f64>,
    decimate: Option<f64>,
    csv: Option<String>,
    json: Option<String>,
    quiet: bool,
}

fn parse_xyz(s: &str) -> anyhow::Result<[f64; 3]> {
    let v: Vec<f64> = s
        .split(',')
        .map(|x| x.trim().parse::<f64>())
        .collect::<Result<_, _>>()?;
    anyhow::ensure!(v.len() == 3, "trois composantes attendues : {s}");
    Ok([v[0], v[1], v[2]])
}

/// Coordonnées du pôle « xp,yp » en secondes d'arc (bornées : le pôle reste à moins de 1″).
fn parse_pole(s: &str) -> anyhow::Result<(f64, f64)> {
    let v: Vec<f64> = s
        .split(',')
        .map(|x| x.trim().parse::<f64>())
        .collect::<Result<_, _>>()?;
    anyhow::ensure!(
        v.len() == 2 && v.iter().all(|x| x.is_finite() && x.abs() <= 1.0),
        "--pole attend xp,yp en secondes d'arc (|valeur| ≤ 1) : {s}"
    );
    Ok((v[0], v[1]))
}

/// Surcharge océanique d'une station dans un fichier BLQ : coefficients si la station y est,
/// et l'état à porter au résumé (« appliquée », « station absente »).
fn ocean_loading(
    path: &str,
    station: &str,
) -> anyhow::Result<(Option<OceanLoading>, serde_json::Value)> {
    let blq = parse_blq(&rtkc_hub::textfile::read_lossy(path)?);
    let found = blq.station(station).cloned();
    let info = json!({
        "file": path,
        "station": station,
        "applied": found.is_some(),
        "blq_station": found.as_ref().map(|o| o.station.clone()),
        "stations_in_file": blq.stations.len(),
        "rejected_blocks": blq.rejets.len(),
        "rejected": blq.rejets,
    });
    Ok((found, info))
}

fn parse_post_args(a: &[String]) -> anyhow::Result<PostArgs> {
    let mut p = PostArgs::default();
    let mut i = 0;
    let val = |i: &mut usize| -> anyhow::Result<String> {
        *i += 1;
        a.get(*i)
            .cloned()
            .ok_or_else(|| anyhow::anyhow!("valeur manquante après {}", a[*i - 1]))
    };
    while i < a.len() {
        match a[i].as_str() {
            "--obs" => p.obs.push(val(&mut i)?),
            "--rtcm" => p.rtcm = Some(val(&mut i)?),
            "--nav" => p.nav.push(val(&mut i)?),
            "--sp3" => p.sp3.push(val(&mut i)?),
            "--clk" => p.clk.push(val(&mut i)?),
            "--bia" => p.bia.push(val(&mut i)?),
            "--atx" => p.atx.push(val(&mut i)?),
            "--blq" => p.blq = Some(val(&mut i)?),
            "--blq-station" => p.blq_station = Some(val(&mut i)?),
            "--pole" => p.pole = Some(parse_pole(&val(&mut i)?)?),
            "--antenna" => p.antenna = Some(val(&mut i)?),
            "--arp-height" => p.arp_height = Some(val(&mut i)?.parse()?),
            "--near" => p.near = Some(Epoch::from_unix_utc(val(&mut i)?.parse()?)),
            "--mode" => p.mode = Some(val(&mut i)?),
            "--ar" => p.ar = Some(true),
            "--no-ar" => p.ar = Some(false),
            "--systems" => p.systems = Some(val(&mut i)?),
            "--elev" => p.elev = Some(val(&mut i)?.parse()?),
            "--ref" => p.reference = Some(parse_xyz(&val(&mut i)?)?),
            "--start" => p.start = Some(val(&mut i)?.parse()?),
            "--end" => p.end = Some(val(&mut i)?.parse()?),
            "--decimate" => p.decimate = Some(val(&mut i)?.parse()?),
            "--csv" => p.csv = Some(val(&mut i)?),
            "--json" => p.json = Some(val(&mut i)?),
            "--quiet" => p.quiet = true,
            other => anyhow::bail!("option inconnue : {other}"),
        }
        i += 1;
    }
    anyhow::ensure!(
        !p.obs.is_empty() || p.rtcm.is_some(),
        "--obs <rinex> ou --rtcm <fichier> requis"
    );
    Ok(p)
}

fn parse_systems(s: &str) -> anyhow::Result<Vec<Sys>> {
    s.split(',')
        .map(|c| match c.trim() {
            "G" => Ok(Sys::Gps),
            "E" => Ok(Sys::Galileo),
            "R" => Ok(Sys::Glonass),
            "C" => Ok(Sys::Beidou),
            "J" => Ok(Sys::Qzss),
            other => Err(anyhow::anyhow!("constellation inconnue : {other}")),
        })
        .collect()
}

fn parse_mode(s: &str) -> anyhow::Result<PosMode> {
    Ok(match s {
        "static" => PosMode::Static,
        "kinematic" => PosMode::Kinematic { q: 1.0 },
        k if k.starts_with("kinematic=") => PosMode::Kinematic {
            q: k[10..].parse()?,
        },
        f if f.starts_with("fixed=") => PosMode::Fixed(parse_xyz(&f[6..])?),
        other => anyhow::bail!("mode inconnu : {other}"),
    })
}

/// Fusionne plusieurs SP3 (fichiers journaliers consécutifs).
fn merge_sp3(files: &[String]) -> anyhow::Result<Sp3> {
    let mut out: Option<Sp3> = None;
    for f in files {
        let text = rtkc_hub::textfile::read_lossy(f)?;
        let s = parse_sp3(&text).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
        match &mut out {
            None => out = Some(s),
            Some(o) => {
                for (sat, v) in s.positions {
                    let e = o.positions.entry(sat).or_default();
                    for p in v {
                        if !e.iter().any(|q| q.0.diff(p.0).abs() < 1e-3) {
                            e.push(p);
                        }
                    }
                    e.sort_by(|a, b| a.0.diff(b.0).total_cmp(&0.0));
                }
            }
        }
    }
    out.ok_or_else(|| anyhow::anyhow!("aucun SP3"))
}

fn merge_clk(files: &[String]) -> anyhow::Result<ClockFile> {
    let mut out = ClockFile::default();
    for f in files {
        let text = rtkc_hub::textfile::read_lossy(f)?;
        let c = parse_clk(&text).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
        for (sat, v) in c.sats {
            let e = out.sats.entry(sat).or_default();
            for p in v {
                if !e.iter().any(|q| q.0.diff(p.0).abs() < 1e-3) {
                    e.push(p);
                }
            }
            e.sort_by(|a, b| a.0.diff(b.0).total_cmp(&0.0));
        }
    }
    Ok(out)
}

fn merge_bia(files: &[String]) -> anyhow::Result<BiasFile> {
    let mut out = BiasFile::default();
    for f in files {
        let text = rtkc_hub::textfile::read_lossy(f)?;
        let b = parse_bia(&text).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
        for (k, v) in b.osb {
            out.osb.entry(k).or_default().extend(v);
        }
    }
    Ok(out)
}

/// Lit un enregistrement RTCM brut dans l'ordre : `on_epoch` reçoit chaque époque d'observations
/// avec l'état du lecteur à cet instant (éphémérides et corrections SSR reçues jusque-là), comme
/// en temps réel. Retourne le lecteur final (éphémérides complètes).
fn read_rtcm(
    path: &str,
    near: Option<Epoch>,
    mut on_epoch: impl FnMut(&gnss_engine::obs::EpochObs, &Feeder),
) -> anyhow::Result<Feeder> {
    let bytes = std::fs::read(path)?;
    // Sans horodatage de réception, la semaine des messages est levée par une date de référence :
    // la première époque d'observation de l'enregistrement (premier passage), puis les époques
    // elles-mêmes (les messages d'un enregistrement se suivent dans le temps).
    // Date approchée de l'enregistrement (`--near`) : indispensable pour un fichier traité plus
    // d'une demi-semaine après sa fin (produits finaux), sinon la semaine GPS serait mal levée.
    let wall = near.unwrap_or_else(|| Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0));
    let mut first = Feeder::new();
    let mut now = bytes
        .chunks(4096)
        .find_map(|c| first.push(c, wall).first().map(|e| e.t))
        .unwrap_or(wall);
    let mut feeder = Feeder::replay();
    for chunk in bytes.chunks(4096) {
        for e in feeder.push(chunk, now) {
            now = e.t;
            on_epoch(&e, &feeder);
        }
    }
    while let Some(e) = feeder.flush() {
        on_epoch(&e, &feeder);
    }
    Ok(feeder)
}

#[derive(serde::Serialize)]
struct EpochOut {
    t_gps: f64,
    utc: String,
    lat: f64,
    lon: f64,
    h: f64,
    x: f64,
    y: f64,
    z: f64,
    de: Option<f64>,
    dn: Option<f64>,
    du: Option<f64>,
    sigma_e: f64,
    sigma_n: f64,
    sigma_u: f64,
    n_sat: usize,
    fixed: bool,
    ratio: f64,
    ztd_wet: f64,
    rms_code: f64,
    rms_phase: f64,
    /// Raison du refus de fixation (« ratio 1,8 < 3,0 »…), absente si fixée ou sans résolution.
    #[serde(skip_serializing_if = "Option::is_none")]
    ar_reason: Option<String>,
}

fn utc_string(t: Epoch) -> String {
    let (y, m, d, h, mi, s) = t.to_utc();
    format!("{y:04}-{m:02}-{d:02}T{h:02}:{mi:02}:{s:06.3}Z")
}

fn epoch_out(s: &Solution, reference: Option<[f64; 3]>) -> EpochOut {
    let g = s.geodetic();
    let d = reference.map(|r| ppp::offset_enu(&s.pos, &r));
    let (w, tow) = s.t.to_gps();
    EpochOut {
        t_gps: w as f64 * 604_800.0 + tow,
        utc: utc_string(s.t),
        lat: g.lat.to_degrees(),
        lon: g.lon.to_degrees(),
        h: g.h,
        x: s.pos[0],
        y: s.pos[1],
        z: s.pos[2],
        de: d.map(|v| v[0]),
        dn: d.map(|v| v[1]),
        du: d.map(|v| v[2]),
        sigma_e: s.sigma_enu[0],
        sigma_n: s.sigma_enu[1],
        sigma_u: s.sigma_enu[2],
        n_sat: s.n_sat,
        fixed: s.fixed,
        ratio: s.ratio,
        ztd_wet: s.ztd_wet,
        rms_code: s.rms_code,
        rms_phase: s.rms_phase,
        ar_reason: s.ar.as_ref().and_then(|a| a.reason.clone()),
    }
}

fn post(a: &[String]) -> anyhow::Result<()> {
    let args = parse_post_args(a)?;
    let t_start = std::time::Instant::now();

    // Observations.
    let mut header: Option<RinexObsHeader> = None;
    let mut epochs = Vec::new();
    let mut nav = NavStore::new();
    let mut ssr = SsrStore::default();
    for f in &args.obs {
        let text = rtkc_hub::textfile::read_lossy(f)?;
        let r = parse_rinex_obs(&text).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
        if header.is_none() {
            header = Some(r.header.clone());
        }
        epochs.extend(r.epochs);
    }
    // Enregistrement RTCM sans produits précis : traitement « au fil de l'eau », les
    // corrections SSR valant à l'époque où elles ont été reçues (voir plus bas).
    let streaming_ssr = args.rtcm.is_some() && args.sp3.is_empty();
    if let (Some(f), false) = (&args.rtcm, streaming_ssr) {
        let feeder = read_rtcm(f, args.near, |e, _| epochs.push(e.clone()))?;
        nav = feeder.nav;
        ssr = feeder.ssr;
    }
    epochs.sort_by(|a, b| a.t.diff(b.t).total_cmp(&0.0));
    for f in &args.nav {
        let text = rtkc_hub::textfile::read_lossy(f)?;
        parse_rinex_nav(&text, &mut nav).map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
    }
    anyhow::ensure!(
        !epochs.is_empty() || streaming_ssr,
        "aucune époque d'observation"
    );

    // Fenêtre et décimation.
    let t0 = std::cell::Cell::new(epochs.first().map(|e| e.t));
    let in_window = |t: Epoch| {
        let (w, tow) = t.to_gps();
        let g = w as f64 * 604_800.0 + tow;
        args.start.is_none_or(|s| g >= s) && args.end.is_none_or(|e| g <= e)
    };
    let dec = args.decimate.unwrap_or(0.0);
    let keep = |t: Epoch| {
        let base = t0.get().unwrap_or(t);
        t0.set(Some(base));
        in_window(t) && (dec <= 0.0 || (t.diff(base) / dec).fract().abs() < 1e-6)
    };
    let epochs: Vec<_> = epochs.into_iter().filter(|e| keep(e.t)).collect();
    anyhow::ensure!(
        !epochs.is_empty() || streaming_ssr,
        "aucune époque dans la fenêtre"
    );

    // Produits.
    // ANTEX : le premier fichier (antennes satellites et récepteurs), puis les antennes récepteur
    // des suivants (calibrations individuelles).
    let mut atx: Option<Antex> = None;
    for f in &args.atx {
        let a = parse_antex(&rtkc_hub::textfile::read_lossy(f)?)
            .map_err(|e| anyhow::anyhow!("{f} : {e}"))?;
        match atx.as_mut() {
            None => atx = Some(a),
            Some(base) => base.merge_receivers(a),
        }
    }
    let sp3 = if args.sp3.is_empty() {
        None
    } else {
        Some(merge_sp3(&args.sp3)?)
    };
    let clk = if args.clk.is_empty() {
        None
    } else {
        Some(merge_clk(&args.clk)?)
    };
    let bia = if args.bia.is_empty() {
        None
    } else {
        Some(merge_bia(&args.bia)?)
    };
    // Pour un enregistrement RTCM lu au fil de l'eau, un premier passage dit ce qu'il contient.
    let (rtcm_has_ssr, rtcm_has_phase_bias) = match (&args.rtcm, streaming_ssr) {
        (Some(f), true) => {
            let fd = read_rtcm(f, args.near, |_, _| {})?;
            (
                !fd.ssr.sats.is_empty(),
                fd.ssr.sats.values().any(|s| !s.phase_bias.is_empty()),
            )
        }
        _ => (false, false),
    };
    let provider_kind = if sp3.is_some() {
        "précis"
    } else if !ssr.sats.is_empty() || rtcm_has_ssr {
        "SSR"
    } else {
        "radiodiffusé"
    };
    let phase_bias_available =
        bia.is_some() || ssr.sats.values().any(|s| !s.phase_bias.is_empty()) || rtcm_has_phase_bias;
    let ar = args.ar.unwrap_or(phase_bias_available);
    anyhow::ensure!(
        !(ar && !phase_bias_available),
        "--ar demande des biais de phase (fichier BIA ou messages SSR de biais de phase)"
    );

    // Configuration du filtre.
    // Radôme non calibré : calibration du même type sans radôme, signalée (sortie d'erreur et
    // bilan JSON, `antenna.calibration`).
    let found = match (&atx, &args.antenna, &header) {
        (Some(atx), Some(name), _) => {
            let m = receiver_calibration(atx, name, "", "antenne");
            anyhow::ensure!(
                m.is_some(),
                "antenne « {name} » absente des fichiers ANTEX fournis"
            );
            m
        }
        (Some(atx), None, Some(h)) if !h.antenna_type.trim().is_empty() => {
            let m = receiver_calibration(atx, &h.antenna_type, &h.antenna_serial, "antenne");
            if m.is_none() {
                eprintln!(
                    "antenne « {} » absente de l'ANTEX : PCO/PCV récepteur ignorés",
                    h.antenna_type.trim()
                );
            }
            m
        }
        _ => None,
    };
    let antenna_info = found.as_ref().map(|(m, how)| {
        json!({ "name": m.name, "calibration": how, "pco_neu": m.pco.iter().map(|((sys, f), v)| (format!("{sys}{f}"), json!(v))).collect::<serde_json::Map<String, serde_json::Value>>() })
    });
    let rcv_antenna = found.map(|(m, _)| m);
    let arp_offset_enu = match args.arp_height {
        Some(h) => [0.0, 0.0, h],
        None => header
            .as_ref()
            .map(|h| {
                [
                    h.antenna_delta_hen[1],
                    h.antenna_delta_hen[2],
                    h.antenna_delta_hen[0],
                ]
            })
            .unwrap_or([0.0; 3]),
    };
    // Déplacements de station optionnels : surcharge océanique (BLQ) et marée polaire.
    let (ocean, ocean_info) = match &args.blq {
        Some(f) => {
            let station = args
                .blq_station
                .clone()
                .or_else(|| header.as_ref().map(|h| h.marker.trim().to_string()))
                .unwrap_or_default();
            let (o, info) = ocean_loading(f, &station)?;
            // Jamais de silence, même avec --quiet (#174) : une surcharge océanique demandée et
            // non appliquée, ou des blocs du fichier écartés, se disent au journal.
            if o.is_none() {
                eprintln!(
                    "attention : station « {station} » absente de {f} : surcharge océanique non appliquée"
                );
            }
            if let Some(n) = info["rejected_blocks"].as_u64().filter(|n| *n > 0) {
                eprintln!(
                    "attention : {n} bloc(s) de station écarté(s) dans {f} (liste : « rejected » du résumé JSON)"
                );
            }
            (o, info)
        }
        None => (None, serde_json::Value::Null),
    };
    let station_tides = StationTides {
        ocean,
        pole_arcsec: args.pole,
    };
    let cfg = PppConfig {
        station_tides,
        mode: args
            .mode
            .as_deref()
            .map(parse_mode)
            .transpose()?
            .unwrap_or(PosMode::Static),
        systems: args
            .systems
            .as_deref()
            .map(parse_systems)
            .transpose()?
            .unwrap_or(vec![Sys::Gps, Sys::Galileo]),
        elevation_mask_deg: args.elev.unwrap_or(10.0),
        rcv_antenna,
        arp_offset_enu,
        use_code_bias: true,
        use_phase_bias: phase_bias_available,
        ar: ar.then(ArConfig::default),
        ..Default::default()
    };
    let reference = args
        .reference
        .or_else(|| header.as_ref().and_then(|h| h.approx_xyz));

    // Traitement.
    let mut ppp = Ppp::new(cfg);
    let mut out_rows: Vec<EpochOut> = Vec::new();
    let mut n_err = 0usize;
    let mut n_fixed = 0usize;
    let mut n_epochs = epochs.len();
    let mut last: Option<Solution> = None;
    let mut errors: HashMap<String, usize> = HashMap::new();
    let fixed_mean = std::cell::RefCell::new(Mean::default());
    let mut refusals: HashMap<String, usize> = HashMap::new();
    let mut process =
        |e: &gnss_engine::obs::EpochObs, prov: &dyn SatProvider| match ppp.process(e, prov) {
            Ok(s) => {
                if s.fixed {
                    n_fixed += 1;
                }
                // Moyenne sur les fixations « solides » seulement, comme le service temps réel.
                if ppp::solid_fix(&s) {
                    fixed_mean.borrow_mut().push(&s.pos);
                }
                if let Some(r) = s.ar.as_ref().and_then(|a| a.refusal.as_ref()) {
                    let kind = serde_json::to_value(r)
                        .ok()
                        .and_then(|v| v["kind"].as_str().map(str::to_string))
                        .unwrap_or_default();
                    *refusals.entry(kind).or_default() += 1;
                }
                out_rows.push(epoch_out(&s, reference));
                last = Some(s);
            }
            Err(err) => {
                n_err += 1;
                *errors.entry(err.to_string()).or_default() += 1;
            }
        };
    match &sp3 {
        _ if streaming_ssr => {
            let f = args
                .rtcm
                .as_ref()
                .ok_or_else(|| anyhow::anyhow!("SSR en flux : --rtcm requis"))?;
            n_epochs = 0;
            read_rtcm(f, args.near, |e, fd| {
                if !keep(e.t) {
                    return;
                }
                n_epochs += 1;
                if fd.ssr.sats.is_empty() {
                    let prov = BroadcastProvider {
                        nav: &fd.nav,
                        bias: BiasSource::Broadcast,
                    };
                    process(e, &prov);
                } else {
                    let prov = SsrProvider {
                        nav: &fd.nav,
                        ssr: &fd.ssr,
                        fallback_broadcast: false,
                    };
                    process(e, &prov);
                }
            })?;
        }
        Some(sp3) => {
            let prov = PreciseProvider {
                sp3,
                clk: clk.as_ref(),
                bia: bia.as_ref(),
                antex: atx.as_ref(),
                nav: Some(&nav),
                n_points: 10,
            };
            for e in &epochs {
                process(e, &prov);
            }
        }
        None if !ssr.sats.is_empty() => {
            let prov = SsrProvider {
                nav: &nav,
                ssr: &ssr,
                fallback_broadcast: false,
            };
            for e in &epochs {
                process(e, &prov);
            }
        }
        None => {
            let prov = BroadcastProvider {
                nav: &nav,
                bias: BiasSource::Broadcast,
            };
            for e in &epochs {
                process(e, &prov);
            }
        }
    }
    let _ = &mut process;

    // Sorties.
    if let Some(path) = &args.csv {
        let mut f = std::io::BufWriter::new(std::fs::File::create(path)?);
        writeln!(f, "t_gps,utc,lat,lon,h,x,y,z,de,dn,du,sigma_e,sigma_n,sigma_u,n_sat,fixed,ratio,ztd_wet,rms_code,rms_phase,ar_reason")?;
        let opt = |v: Option<f64>| v.map(|x| format!("{x:.4}")).unwrap_or_default();
        for r in &out_rows {
            writeln!(
                f,
                "{:.3},{},{:.9},{:.9},{:.4},{:.4},{:.4},{:.4},{},{},{},{:.4},{:.4},{:.4},{},{},{:.2},{:.4},{:.3},{:.4},\"{}\"",
                r.t_gps, r.utc, r.lat, r.lon, r.h, r.x, r.y, r.z, opt(r.de), opt(r.dn), opt(r.du),
                r.sigma_e, r.sigma_n, r.sigma_u, r.n_sat, r.fixed as u8, r.ratio, r.ztd_wet, r.rms_code, r.rms_phase,
                r.ar_reason.as_deref().unwrap_or("").replace('"', "\"\"")
            )?;
        }
    }
    let mean = fixed_mean.borrow().value();
    let summary = json!({
        "epochs": n_epochs,
        "solutions": out_rows.len(),
        "fixed": n_fixed,
        "ar_refusals": refusals,
        "errors": n_err,
        "error_kinds": errors,
        "provider": provider_kind,
        "ar": ar,
        "mode": args.mode.clone().unwrap_or_else(|| "static".into()),
        "reference": reference,
        "last": last.as_ref().map(|s| epoch_out(s, reference)),
        "fixed_mean_ecef": mean,
        "fixed_mean_enu_vs_ref": mean.and_then(|m| reference.map(|r| ppp::offset_enu(&m, &r))),
        "fixed_mean_llh": mean.map(|m| { let g = Geodetic::from_ecef(&m); [g.lat.to_degrees(), g.lon.to_degrees(), g.h] }),
        "fixed_mean_n": fixed_mean.borrow().n,
        "antenna": antenna_info,
        "ocean_loading": ocean_info,
        "pole_arcsec": args.pole.map(|(x, y)| json!([x, y])),
        "arp_offset_enu": arp_offset_enu,
        "first_utc": out_rows.first().map(|r| r.utc.clone()),
        "last_utc": out_rows.last().map(|r| r.utc.clone()),
        "last_cov_ecef": last.as_ref().map(|s| s.cov),
        "elapsed_s": t_start.elapsed().as_secs_f64(),
    });
    if let Some(path) = &args.json {
        std::fs::write(
            path,
            serde_json::to_vec_pretty(&json!({"summary": summary, "epochs": out_rows}))?,
        )?;
    }
    if !args.quiet {
        println!("{}", serde_json::to_string_pretty(&summary)?);
    }
    Ok(())
}

// =============================================================================================
// Service temps réel

/// Mise à jour d'un filtre (PPP, ligne de base) : calcul long et sans point d'attente, mené hors
/// des fils de l'exécuteur asynchrone. Fait sur place, il retenait un fil de l'exécuteur le temps
/// du calcul : les autres tâches du service (lecture du flux SSR, écritures en base de données)
/// attendaient derrière, et une tâche qui écrit en base à chaque solution n'avançait plus qu'au
/// rythme des calculs des autres (essai de bout en bout du 10/11/2026 : quatre époques PPP en
/// 70 s derrière six lignes de base, requêtes d'une milliseconde vues à 1 à 4 s).
fn heavy<T>(f: impl FnOnce() -> T) -> T {
    tokio::task::block_in_place(f)
}

/// Écart (s) entre l'époque d'observations `t` et la correction d'horloge SSR la plus récente du
/// magasin, s'il dépasse l'âge maximal des corrections d'horloge (rendu avec lui) : plus aucun
/// satellite n'est alors utilisable. Positif : corrections périmées (flux SSR arrêté ou en
/// retard) ; négatif : observations en retard sur les corrections.
fn ssr_time_gap(store: &SsrStore, t: Epoch) -> Option<(f64, f64)> {
    let newest = store
        .sats
        .values()
        .filter_map(|s| s.clock.as_ref())
        .map(|c| c.epoch)
        .reduce(|a, b| if b.diff(a) > 0.0 { b } else { a })?;
    let gap = t.diff(newest);
    let max = store.opts.max_age_clock_s;
    // Les corrections s'appliquent à l'instant d'émission, jusqu'à 0,1 s avant la réception.
    (gap.abs() > max - 0.1).then_some((gap, max))
}

/// Corrections SSR partagées entre les bases (un seul abonnement au mountpoint SSR).
struct SharedSsr {
    store: RwLock<SsrStore>,
    /// Instant de la dernière réception (ms Unix) et compteurs.
    last_rx_ms: std::sync::atomic::AtomicI64,
    messages: std::sync::atomic::AtomicU64,
    mountpoint: String,
}

/// Lit le mountpoint SSR en continu (reconnexion avec repli exponentiel).
async fn ssr_reader(cfg: Arc<Config>, shared: Arc<SharedSsr>) {
    let mut backoff = Duration::from_secs(2);
    let mut framer = Framer::new();
    loop {
        let ep = ntrip::Endpoint::new(cfg.caster_host.clone(), cfg.caster_port).internal();
        match ntrip::Client::connect(&ep, &shared.mountpoint, ntrip::Version::V2, None).await {
            Ok(mut client) => {
                backoff = Duration::from_secs(2);
                let mut buf = vec![0u8; 16 * 1024];
                loop {
                    let n =
                        match tokio::time::timeout(Duration::from_secs(120), client.read(&mut buf))
                            .await
                        {
                            Ok(Ok(n)) if n > 0 => n,
                            Ok(Ok(_)) => {
                                tracing::warn!("SSR {} : fin de flux", shared.mountpoint);
                                break;
                            }
                            Ok(Err(e)) => {
                                tracing::warn!("SSR {} : {e}", shared.mountpoint);
                                break;
                            }
                            Err(_) => {
                                tracing::warn!("SSR {} : muet depuis 120 s", shared.mountpoint);
                                break;
                            }
                        };
                    framer.push(&buf[..n]);
                    let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
                    let frames = framer.drain_frames();
                    if frames.is_empty() {
                        continue;
                    }
                    let mut store = shared.store.write_recover();
                    for f in frames {
                        let payload = f.payload();
                        if matches!(family(msg_type(payload)), Family::Ssr | Family::IgsSsr) {
                            if let Some(m) = decode_ssr(payload) {
                                store.ingest(&m, now);
                                shared
                                    .messages
                                    .fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                                shared
                                    .last_rx_ms
                                    .store(now_unix_ms(), std::sync::atomic::Ordering::Relaxed);
                            }
                        }
                    }
                }
            }
            Err(e) => tracing::debug!("SSR {} : connexion impossible ({e})", shared.mountpoint),
        }
        tokio::time::sleep(rtkc_hub::streams::jitter(backoff)).await;
        backoff = (backoff * 2).min(Duration::from_secs(60));
    }
}

/// Suit une base : lecture de son flux, PPP à la cadence demandée, écriture des résultats.
/// Référence de la base, partagée avec la boucle principale : son changement (adoption, saisie)
/// ne redémarre pas le filtre.
type SharedRef = Arc<RwLock<Option<[f64; 3]>>>;

async fn follow(
    pool: PgPool,
    cfg: Arc<Config>,
    settings: PppSettings,
    t: Target,
    reference: SharedRef,
    shared: Arc<SharedSsr>,
    antex: Arc<Option<Antex>>,
) {
    let mp = t.mountpoint.clone();
    let mut backoff = Duration::from_secs(2);
    // Arcs d'au moins deux minutes avant fixation, quelle que soit la cadence.
    let ar_cfg = ArConfig {
        min_arc_epochs: ((120.0 / settings.interval_s.max(1.0)).ceil() as u32).max(5),
        ..Default::default()
    };
    // Antenne récepteur : modèle ANTEX (PPP_ANTEX) d'après la 1033 de la base.
    let rcv_antenna = antex.as_ref().as_ref().and_then(|atx| {
        let name = t
            .antenna
            .as_deref()
            .map(str::trim)
            .filter(|a| !a.is_empty())?;
        let serial = t.antenna_serial.as_deref().unwrap_or("").trim();
        let m = atx
            .receiver_or_no_radome(name, serial)
            .map(|(m, how)| (m.clone(), how));
        match &m {
            None => tracing::warn!(
                "PPP {mp} : antenne « {name} » absente de l'ANTEX, PCO/PCV récepteur ignorés"
            ),
            Some((m, AntennaMatch::NoRadome)) => {
                tracing::warn!("PPP {mp} : {}", no_radome_note("antenne", name, &m.name))
            }
            Some(_) => {}
        }
        m
    });
    // Radôme non calibré : dit avec le point des solutions (détail de la base).
    let radome_note = match &rcv_antenna {
        Some((m, AntennaMatch::NoRadome)) => format!(
            " ; radôme absent de l'ANTEX : calibration sans radôme ({})",
            m.name.split_whitespace().collect::<Vec<_>>().join(" ")
        ),
        _ => String::new(),
    };
    let rcv_antenna = rcv_antenna.map(|(m, _)| m);
    let antenna_model = rcv_antenna.as_ref().map(|m| m.name.clone());
    // Point des solutions : avec un modèle d'antenne, le PPP donne l'ARP ; on l'exprime au point de
    // la référence (centre de phase L1 pour une base qui annonce ADVNULLANTENNA, repère au sol si
    // choisi au levé). Sans modèle, la solution est au centre de phase (approché), comme une
    // référence ADVNULLANTENNA ; face à une référence à l'ARP, l'écart vertical reste incertain.
    let ref_point = t.ref_point();
    let point_shift = match rcv_antenna.as_ref() {
        Some(m) => ppp::arp_to_point_enu(ref_point, Some(m), t.arp_height_m),
        None => None,
    };
    let point_note = match (rcv_antenna.is_some(), point_shift.is_some(), ref_point) {
        (true, true, p) => format!("solutions exprimées au {} de la référence", p.label()),
        (true, false, p) => format!(
            "référence au {} : décalage inconnu (PCO L1 ou hauteur d'antenne manquant), solutions à l'ARP",
            p.label()
        ),
        (false, _, ppp::RefPoint::ApcL1) => {
            "antenne sans modèle ANTEX : solutions au centre de phase, comme la référence".to_string()
        }
        (false, _, p) => format!(
            "antenne sans modèle ANTEX : solutions au centre de phase, référence au {} (écart vertical de quelques cm possible)",
            p.label()
        ),
    };
    let ppp_cfg = PppConfig {
        mode: PosMode::Static,
        systems: ppp_systems(),
        use_code_bias: true,
        use_phase_bias: settings.ar,
        ar: settings.ar.then_some(ar_cfg),
        rcv_antenna,
        ..Default::default()
    };
    let mut ppp = Ppp::new(ppp_cfg);
    let mut mean = Mean::default();
    let mut feed = FeedInfo {
        provider: "SSR".into(),
        antenna_model,
        point: Some(format!("{point_note}{radome_note}")),
        ..Default::default()
    };
    loop {
        ppp::set_status(&pool, &mp, "connecting", None).await;
        let ep = match streams::endpoint_for(&pool, &cfg, &mp).await {
            Ok(ep) => ep,
            Err(e) => {
                ppp::set_status(&pool, &mp, "error", Some(&e.to_string())).await;
                tokio::time::sleep(Duration::from_secs(30)).await;
                continue;
            }
        };
        match ntrip::Client::connect(&ep, &mp, ntrip::Version::V2, None).await {
            Ok(mut client) => {
                backoff = Duration::from_secs(2);
                ppp::set_status(
                    &pool,
                    &mp,
                    "waiting",
                    Some("en attente d'observations et de corrections"),
                )
                .await;
                if let Err(e) = run(
                    &pool,
                    &cfg,
                    &settings,
                    &t,
                    &reference,
                    &shared,
                    &mut client,
                    &mut ppp,
                    &mut mean,
                    &mut feed,
                )
                .await
                {
                    tracing::warn!("PPP {mp} : flux interrompu ({e})");
                    ppp::set_status(&pool, &mp, "down", Some(&e.to_string())).await;
                }
            }
            Err(e) => {
                tracing::debug!("PPP {mp} : connexion impossible ({e})");
                ppp::set_status(&pool, &mp, "down", Some(&e.to_string())).await;
            }
        }
        tokio::time::sleep(rtkc_hub::streams::jitter(backoff)).await;
        backoff = (backoff * 2).min(Duration::from_secs(60));
    }
}

fn ppp_systems() -> Vec<Sys> {
    std::env::var("PPP_SYSTEMS")
        .ok()
        .and_then(|s| parse_systems(&s).ok())
        .unwrap_or(vec![Sys::Gps, Sys::Galileo])
}

#[allow(clippy::too_many_arguments)]
async fn run(
    pool: &PgPool,
    cfg: &Config,
    settings: &PppSettings,
    t: &Target,
    reference: &SharedRef,
    shared: &SharedSsr,
    client: &mut ntrip::Client,
    ppp: &mut Ppp,
    mean: &mut Mean,
    feed: &mut FeedInfo,
) -> anyhow::Result<()> {
    let mp = &t.mountpoint;
    // Décalage de l'ARP (solution avec modèle d'antenne) vers le point de la référence.
    let point_shift = ppp
        .cfg
        .rcv_antenna
        .as_ref()
        .and_then(|m| ppp::arp_to_point_enu(t.ref_point(), Some(m), t.arp_height_m));
    let mut feeder = Feeder::new();
    let mut buf = vec![0u8; 16 * 1024];
    let mut last_log_ms = 0i64;
    let mut last_state_ms = 0i64;
    let mut last_atmo_ms = 0i64;
    let interval = settings.interval_s.max(1.0) as i64;
    let silent = Duration::from_secs(cfg.silent_after_s.max(10) as u64);
    // Fil de l'eau du flux : les époques en retard sont sautées (voir `ppp::LiveEdge`).
    let mut live = ppp::LiveEdge::default();
    let mut last_late_warn_ms = 0i64;
    loop {
        let n = tokio::time::timeout(silent, client.read(&mut buf))
            .await
            .map_err(|_| anyhow::anyhow!("aucune donnée depuis {} s", silent.as_secs()))??;
        if n == 0 {
            anyhow::bail!("fin de flux");
        }
        let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
        let epochs = feeder.push(&buf[..n], now);
        feed.frames = feeder.stats.frames;
        feed.ephemerides = feeder.stats.ephemerides;
        feed.msm = feeder.stats.msm;
        feed.epochs = feeder.stats.epochs;
        for e in epochs {
            // Cadence : une époque toutes les `interval` secondes (seconde ronde la plus proche :
            // certains récepteurs datent à N,999 s).
            if interval > 1 {
                match rtkc_hub::rtk::pair_key(&e.t) {
                    Some(k) if k % interval == 0 => {}
                    _ => continue,
                }
            }
            // Temps réel : une époque en retard sur le fil de l'eau est sautée. Traitée, elle
            // creuserait le retard, jusqu'à ne plus trouver de correction SSR de son âge.
            if live.late(e.t.to_unix_utc(), now_unix_ms() as f64 / 1000.0) {
                feed.late += 1;
                let now_ms = now_unix_ms();
                if now_ms - last_late_warn_ms >= 60_000 {
                    last_late_warn_ms = now_ms;
                    tracing::warn!(
                        "PPP {mp} : époques en retard de plus de {} s sautées ({} depuis la connexion) : le service ne tient pas la cadence du flux",
                        ppp::MAX_LAG_S,
                        live.skipped
                    );
                }
                continue;
            }
            feed.lag_s = live.lag_s;
            // Calcul (et attente du magasin SSR, verrouillé le temps du calcul des autres
            // bases) hors de l'exécuteur.
            let (solution, ssr_sats, ssr_msgs, ssr_gap) = heavy(|| {
                let store = shared.store.read_recover();
                let prov = SsrProvider {
                    nav: &feeder.nav,
                    ssr: &store,
                    fallback_broadcast: false,
                };
                // Contrainte PPP-RTK : message VTEC du flux SSR, s'il est demandé et reçu.
                let vtec = gnss_engine::atmo::SsrVtec {
                    store: &store,
                    max_age_s: 600.0,
                };
                let iono: Option<&dyn gnss_engine::atmo::IonoModel> =
                    settings.iono_constraint.then_some(&vtec);
                (
                    ppp.process_with(&e, &prov, iono),
                    store.sats.len(),
                    shared.messages.load(std::sync::atomic::Ordering::Relaxed),
                    ssr_time_gap(&store, e.t),
                )
            });
            feed.ssr_sats = ssr_sats;
            feed.ssr_messages = ssr_msgs;
            let now_ms = now_unix_ms();
            let ssr_age = {
                let rx = shared.last_rx_ms.load(std::sync::atomic::Ordering::Relaxed);
                (rx > 0).then(|| (now_ms - rx) as f64 / 1000.0)
            };
            let reference = *reference.read_recover();
            match solution {
                Ok(s_itrf) => {
                    // Solution IGS20 (≈ ITRF2020, époque de la mesure) exprimée dans le repère des
                    // coordonnées déclarées de la base, et au même point que sa référence, avant
                    // toute comparaison ou moyenne.
                    let mut s = ppp::to_frame(s_itrf.clone(), t.frame());
                    if let Some(d) = point_shift {
                        s.pos = ppp::shift_enu(&s.pos, &d);
                    }
                    let frame_hint = reference
                        .and_then(|r| ppp::frame_mismatch(&r, &s.pos, t.frame(), &s_itrf.pos, s.t));
                    feed.processed += 1;
                    // Couplage avec la solution RTK de la même époque (contrôle indépendant).
                    if settings.ar {
                        let b = rtkc_hub::hybrid::HybridHub::branch(
                            gnss_engine::hybrid::Kind::Ppp,
                            &s,
                            t.frame(),
                        );
                        if let Some(step) = HYBRID.on_ppp(mp, b, now_ms) {
                            if let Err(e) =
                                rtkc_hub::hybrid::store(pool, &step, reference).await
                            {
                                tracing::warn!("couplage de {mp} : {e}");
                            }
                        }
                    }
                    if ppp::solid_fix(&s) {
                        // Une solution fixée loin de la moyenne (antenne déplacée, mauvais fixe
                        // isolé) : on repart d'une moyenne neuve plutôt que de la contaminer.
                        if let Some(m) = mean.value() {
                            if gnss_engine::models::norm(&gnss_engine::models::sub(&s.pos, &m))
                                > 0.05
                            {
                                *mean = Mean::default();
                            }
                        }
                        mean.push(&s.pos);
                    }
                    // Atmosphère de la base (champ régional) : solution fixée solide, toutes les 30 s.
                    if settings.atmo && ppp::solid_fix(&s) && now_ms - last_atmo_ms >= 30_000 {
                        last_atmo_ms = now_ms;
                        let a = gnss_engine::atmo::extract(mp, ppp, &s_itrf);
                        if let Err(e) = ppp::store_atmo(pool, &a).await {
                            tracing::warn!("atmosphère de {mp} : {e}");
                        }
                    }
                    let log = now_ms - last_log_ms >= (settings.log_interval_s * 1000.0) as i64;
                    let write_state = log || now_ms - last_state_ms >= 5000;
                    if write_state {
                        last_state_ms = now_ms;
                        if log {
                            last_log_ms = now_ms;
                        }
                        ppp::store_solution(
                            pool,
                            mp,
                            &s,
                            reference,
                            mean,
                            &settings.ssr_mountpoint,
                            ssr_age,
                            feed,
                            log,
                        )
                        .await?;
                        ppp::check_offset(
                            pool,
                            mp,
                            &s,
                            reference,
                            settings.offset_warn_m,
                            frame_hint,
                        )
                        .await;
                        alerts::resolve(pool, &format!("ppp:silent:{mp}")).await;
                    }
                }
                Err(err) => {
                    feed.errors += 1;
                    feed.last_error = Some(err.to_string());
                    if now_ms - last_state_ms >= 5000 {
                        last_state_ms = now_ms;
                        let detail = if ssr_sats == 0 {
                            format!(
                                "{err} — aucune correction SSR reçue sur {}",
                                settings.ssr_mountpoint
                            )
                        } else if let Some((gap, max)) = ssr_gap {
                            // Sans ce détail, des corrections reçues mais d'un autre instant
                            // que les observations se lisaient « 0 satellite », sans cause.
                            let which = if gap > 0.0 {
                                "corrections SSR en retard sur les observations"
                            } else {
                                "observations en retard sur les corrections SSR"
                            };
                            format!(
                                "{err} — {which} de {:.0} s (au plus {max:.0} s d'écart)",
                                gap.abs()
                            )
                        } else {
                            err.to_string()
                        };
                        ppp::set_status(pool, mp, "waiting", Some(&detail)).await;
                        if feed.processed == 0 && feed.errors > 60 {
                            alerts::raise(
                                pool,
                                &format!("ppp:silent:{mp}"),
                                Level::Warning,
                                "ppp",
                                Some(mp),
                                &format!("PPP sans solution : {detail}"),
                                None,
                            )
                            .await;
                        }
                    }
                }
            }
        }
    }
}

async fn live() -> anyhow::Result<()> {
    config::init_tracing();
    let cfg = Arc::new(Config::from_env()?);
    let pool = db::connect(&cfg.database_url, 5).await?;
    rtkc_hub::reports::spawn_writer(pool.clone(), "gnss-ppp");
    loop {
        if sqlx::query("SELECT 1 FROM base_ppp_state LIMIT 1")
            .execute(&pool)
            .await
            .is_ok()
        {
            break;
        }
        tracing::info!("en attente du schéma (back-office)…");
        tokio::time::sleep(Duration::from_secs(5)).await;
    }
    // ANTEX (PPP_ANTEX, p. ex. igs20.atx, et les autres .atx du dossier) : antennes des bases.
    let antex: Arc<Option<Antex>> = Arc::new(ppp::load_antex());
    let antex_rtk = antex.clone();
    tokio::spawn(rtk_supervisor(pool.clone(), cfg.clone(), antex_rtk));
    // Levés absolus (enregistrement, produits IGS, PPP statique).
    tokio::spawn(rtkc_hub::survey::run(pool.clone(), cfg.clone()));
    let mut tasks: HashMap<String, (Target, SharedRef, JoinHandle<()>)> = HashMap::new();
    let mut ssr_task: Option<(String, Arc<SharedSsr>, JoinHandle<()>)> = None;
    let mut current: Option<PppSettings> = None;
    let mut tick = tokio::time::interval(Duration::from_secs(15));
    loop {
        tick.tick().await;
        let settings = match ppp::settings(&pool).await {
            Ok(s) => s,
            Err(e) => {
                tracing::warn!("réglages PPP : {e}");
                continue;
            }
        };
        let settings_changed = current.as_ref().is_none_or(|c| {
            c.ssr_mountpoint != settings.ssr_mountpoint
                || c.interval_s != settings.interval_s
                || c.ar != settings.ar
                || c.log_interval_s != settings.log_interval_s
                || c.offset_warn_m != settings.offset_warn_m
                || c.atmo != settings.atmo
                || c.iono_constraint != settings.iono_constraint
        });
        if settings_changed {
            tracing::info!(
                "PPP : corrections SSR sur {}, cadence {} s, AR {}",
                settings.ssr_mountpoint,
                settings.interval_s,
                settings.ar
            );
            for (_, (_, _, h)) in tasks.drain() {
                h.abort();
            }
            if let Some((_, _, h)) = ssr_task.take() {
                h.abort();
            }
            current = Some(settings.clone());
        }
        let wanted: HashMap<String, Target> = match ppp::targets(&pool).await {
            Ok(v) => v.into_iter().map(|t| (t.mountpoint.clone(), t)).collect(),
            Err(e) => {
                tracing::warn!("liste des bases PPP : {e}");
                continue;
            }
        };
        // Lecteur SSR : seulement s'il y a des bases à suivre.
        if wanted.is_empty() {
            if let Some((_, _, h)) = ssr_task.take() {
                h.abort();
            }
        } else if ssr_task.is_none() {
            let shared = Arc::new(SharedSsr {
                store: RwLock::new(SsrStore::default()),
                last_rx_ms: std::sync::atomic::AtomicI64::new(0),
                messages: std::sync::atomic::AtomicU64::new(0),
                mountpoint: settings.ssr_mountpoint.clone(),
            });
            let h = tokio::spawn(ssr_reader(cfg.clone(), shared.clone()));
            ssr_task = Some((settings.ssr_mountpoint.clone(), shared, h));
        }
        tasks.retain(|mp, (t, r, h)| {
            // Même base (mountpoint, origine) : le filtre continue ; seule la référence est mise à jour.
            let keep = wanted.get(mp).is_some_and(|w| w.origin == t.origin) && !h.is_finished();
            if !keep {
                h.abort();
            } else if let Some(w) = wanted.get(mp) {
                let new_ref = w.reference();
                if *r.read_recover() != new_ref {
                    *r.write_recover() = new_ref;
                }
            }
            keep
        });
        // Bases retirées : état effacé.
        let _ = sqlx::query(
            "DELETE FROM base_ppp_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE ppp_enabled)",
        )
        .execute(&pool)
        .await;
        let _ = sqlx::query(
            "DELETE FROM base_hybrid_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE ppp_enabled AND rtk_enabled)",
        )
        .execute(&pool)
        .await;
        if let Some((_, shared, _)) = &ssr_task {
            for (mp, t) in wanted {
                if tasks.contains_key(&mp) {
                    continue;
                }
                tracing::info!("PPP de {mp} ({})", t.origin);
                let r: SharedRef = Arc::new(RwLock::new(t.reference()));
                let h = tokio::spawn(follow(
                    pool.clone(),
                    cfg.clone(),
                    settings.clone(),
                    t.clone(),
                    r.clone(),
                    shared.clone(),
                    antex.clone(),
                ));
                tasks.insert(mp, (t, r, h));
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Lignes de base RTK entre bases voisines (contrôle sans SSR) et ajustement réseau

/// Message d'un flux partagé : époque d'observations ou éphéméride nouvelle.
#[derive(Clone)]
enum StreamMsg {
    Epoch(Arc<gnss_engine::obs::EpochObs>),
    Eph(Arc<gnss_engine::eph::Ephemeris>),
}

/// Abonnement partagé à un mountpoint : un seul client NTRIP, diffusé à toutes les liaisons qui
/// l'utilisent (comme base contrôlée ou comme référence).
struct SharedStream {
    tx: tokio::sync::broadcast::Sender<StreamMsg>,
    nav: Arc<RwLock<NavStore>>,
    /// État de la lecture (connexion, trames reçues, MSM décodés) pour expliquer un flux muet.
    diag: Arc<RwLock<String>>,
    task: JoinHandle<()>,
    idle_since: Option<std::time::Instant>,
}

#[derive(Default)]
struct StreamHub {
    streams: std::sync::Mutex<HashMap<String, SharedStream>>,
}

impl StreamHub {
    /// Abonnement (créé au besoin) : récepteur et éphémérides déjà reçues.
    fn subscribe(
        &self,
        pool: &PgPool,
        cfg: &Arc<Config>,
        mp: &str,
    ) -> (
        tokio::sync::broadcast::Receiver<StreamMsg>,
        Vec<gnss_engine::eph::Ephemeris>,
        Arc<RwLock<String>>,
    ) {
        let mut m = self.streams.recover();
        let s = m.entry(mp.to_string()).or_insert_with(|| {
            let (tx, _) = tokio::sync::broadcast::channel(256);
            let nav = Arc::new(RwLock::new(NavStore::new()));
            let diag = Arc::new(RwLock::new("lecture pas encore commencée".to_string()));
            let task = tokio::spawn(stream_reader(
                pool.clone(),
                cfg.clone(),
                mp.to_string(),
                tx.clone(),
                nav.clone(),
                diag.clone(),
            ));
            SharedStream {
                tx,
                nav,
                diag,
                task,
                idle_since: None,
            }
        });
        s.idle_since = None;
        let nav = s.nav.read_recover();
        let ephs = nav
            .sats()
            .into_iter()
            .flat_map(|sat| nav.all(sat).cloned().collect::<Vec<_>>())
            .collect();
        (s.tx.subscribe(), ephs, s.diag.clone())
    }

    /// Arrête les flux sans abonné depuis une minute.
    fn gc(&self) {
        let mut m = self.streams.recover();
        m.retain(|mp, s| {
            if s.tx.receiver_count() > 0 {
                s.idle_since = None;
                return true;
            }
            let since = *s.idle_since.get_or_insert_with(std::time::Instant::now);
            if since.elapsed() > Duration::from_secs(60) {
                tracing::debug!("flux partagé {mp} fermé (plus d'abonné)");
                s.task.abort();
                false
            } else {
                true
            }
        });
    }
}

async fn stream_reader(
    pool: PgPool,
    cfg: Arc<Config>,
    mp: String,
    tx: tokio::sync::broadcast::Sender<StreamMsg>,
    nav: Arc<RwLock<NavStore>>,
    diag: Arc<RwLock<String>>,
) {
    let set = |m: String| *diag.write_recover() = m;
    let mut backoff = Duration::from_secs(2);
    loop {
        let ep = match streams::endpoint_for(&pool, &cfg, &mp).await {
            Ok(ep) => ep,
            Err(e) => {
                tracing::debug!("flux partagé {mp} : {e}");
                set(format!("point d'accès introuvable : {e}"));
                tokio::time::sleep(Duration::from_secs(30)).await;
                continue;
            }
        };
        match ntrip::Client::connect(&ep, &mp, ntrip::Version::V2, None).await {
            Ok(mut client) => {
                backoff = Duration::from_secs(2);
                let mut feeder = Feeder::new();
                feeder.keep_fresh = true;
                let mut buf = vec![0u8; 16 * 1024];
                let connected = std::time::Instant::now();
                let mut last_diag = std::time::Instant::now();
                set("connecté, aucune trame encore".to_string());
                loop {
                    let n = match tokio::time::timeout(
                        Duration::from_secs(cfg.silent_after_s.max(10) as u64),
                        client.read(&mut buf),
                    )
                    .await
                    {
                        Ok(Ok(n)) if n > 0 => n,
                        _ => break,
                    };
                    let now = Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
                    let epochs = feeder.push(&buf[..n], now);
                    for e in feeder.take_new_ephemerides() {
                        nav.write_recover().insert(e.clone());
                        let _ = tx.send(StreamMsg::Eph(Arc::new(e)));
                    }
                    for e in epochs {
                        let _ = tx.send(StreamMsg::Epoch(Arc::new(e)));
                    }
                    if last_diag.elapsed() >= Duration::from_secs(5) {
                        last_diag = std::time::Instant::now();
                        set(format!(
                            "connecté depuis {} s : {}",
                            connected.elapsed().as_secs(),
                            feeder.summary()
                        ));
                    }
                }
                tracing::debug!("flux partagé {mp} interrompu");
                set(format!(
                    "flux interrompu après {} s : {}",
                    connected.elapsed().as_secs(),
                    feeder.summary()
                ));
            }
            Err(e) => {
                tracing::debug!("flux partagé {mp} : connexion impossible ({e})");
                set(format!("connexion impossible : {e}"));
            }
        }
        tokio::time::sleep(rtkc_hub::streams::jitter(backoff)).await;
        backoff = (backoff * 2).min(Duration::from_secs(60));
    }
}

type SharedTarget = Arc<RwLock<rtkc_hub::rtk::RtkTarget>>;

/// Superviseur : une tâche par liaison (base, référence) ; ajustement réseau chaque minute.
async fn rtk_supervisor(pool: PgPool, cfg: Arc<Config>, antex: Arc<Option<Antex>>) {
    use std::collections::HashSet;
    let hub = Arc::new(StreamHub::default());
    let mut tasks: HashMap<(String, String), (SharedTarget, JoinHandle<()>)> = HashMap::new();
    let mut tick = tokio::time::interval(Duration::from_secs(15));
    let mut n_tick: u64 = 0;
    loop {
        tick.tick().await;
        n_tick += 1;
        let rows = match rtkc_hub::rtk::targets(&pool).await {
            Ok(v) => v,
            Err(e) => {
                tracing::warn!("liaisons RTK : {e}");
                continue;
            }
        };
        let enabled: HashSet<String> = rows.iter().map(|t| t.mountpoint.clone()).collect();
        let mut wanted: HashMap<(String, String), rtkc_hub::rtk::RtkTarget> = HashMap::new();
        let mut without_ref: Vec<rtkc_hub::rtk::RtkTarget> = Vec::new();
        for t in rows {
            match t.reference.clone() {
                Some(r) => {
                    wanted.insert((t.mountpoint.clone(), r), t);
                }
                None => without_ref.push(t),
            }
        }
        // Une base sans voisine éligible garde ses liaisons en cours (référence momentanément
        // muette) tant qu'elle reste à contrôler.
        let has_wanted: HashSet<String> = wanted.keys().map(|k| k.0.clone()).collect();
        tasks.retain(|key, (t, h)| {
            let keep = !h.is_finished()
                && (wanted.contains_key(key)
                    || (enabled.contains(&key.0) && !has_wanted.contains(&key.0)));
            if !keep {
                h.abort();
            } else if let Some(w) = wanted.get(key) {
                if *t.read_recover() != *w {
                    *t.write_recover() = w.clone();
                }
            }
            keep
        });
        for t in &without_ref {
            if !tasks.keys().any(|k| k.0 == t.mountpoint) {
                rtkc_hub::rtk::set_status(&pool, t, "no_reference",
                    Some("aucune base voisine avec position de référence et données récentes dans le rayon rtk_max_km")).await;
            }
        }
        for (key, t) in wanted {
            if tasks.contains_key(&key) {
                continue;
            }
            tracing::info!(
                "RTK {} depuis {} ({:.1} km, rang {})",
                key.0,
                key.1,
                t.baseline_km.unwrap_or(0.0),
                t.rank.unwrap_or(0)
            );
            let shared: SharedTarget = Arc::new(RwLock::new(t));
            let h = tokio::spawn(rtk_follow(
                pool.clone(),
                cfg.clone(),
                hub.clone(),
                shared.clone(),
                antex.clone(),
            ));
            tasks.insert(key, (shared, h));
        }
        let keys: Vec<(String, String)> = tasks.keys().cloned().collect();
        rtkc_hub::rtk::prune_links(&pool, &keys).await;
        hub.gc();
        if n_tick.is_multiple_of(4) {
            let warn = rtkc_hub::watch::config(&pool)
                .await
                .map(|c| c.move_warn_m)
                .unwrap_or(0.05);
            match rtkc_hub::rtk::run_network(&pool, warn).await {
                Ok(s) if s.links > 0 => tracing::debug!(
                    "réseau : {} stations, {} liaisons, déplacées {:?}, ambiguës {:?}",
                    s.stations,
                    s.links,
                    s.moved,
                    s.ambiguous
                ),
                Ok(_) => {}
                Err(e) => tracing::warn!("ajustement réseau : {e:#}"),
            }
        }
    }
}

/// Une liaison : époques synchronisées des deux flux partagés, ligne de base, écritures.
async fn rtk_follow(
    pool: PgPool,
    cfg: Arc<Config>,
    hub: Arc<StreamHub>,
    shared: SharedTarget,
    antex: Arc<Option<Antex>>,
) {
    use gnss_engine::baseline::{Baseline, BaselineConfig};
    use std::collections::BTreeMap;
    let t0 = shared.read_recover().clone();
    let mp = t0.mountpoint.clone();
    let reference = t0.reference.clone().unwrap_or_default();
    let Some(ref_decl) = t0.reference_pos() else {
        return;
    };
    let mut bcfg = BaselineConfig::default();
    bcfg.ppp.systems = ppp_systems();
    // Réglages de la ligne de base gardés (dont le contrôle « position déterminée ») ; arcs d'au
    // moins 30 époques avant fixation.
    if let Some(ar) = bcfg.ppp.ar.as_mut() {
        ar.min_arc_epochs = 30;
    }
    // Cinématique lente (1 cm/√s) : le filtre suit un déplacement brusque de l'antenne en une ou
    // deux secondes (mouvement rapide) ; en statique, un saut de 5 cm n'apparaissait pas (essai
    // `baseline::tests::mouvement_rapide_vu_en_quelques_secondes`). Les moyennes et l'ajustement
    // réseau lissent le bruit d'époque, de quelques millimètres une fois fixé.
    bcfg.ppp.mode = PosMode::Kinematic { q: 1e-4 };
    // Antennes (1033) des deux stations → modèles ANTEX. Appliqués seulement si les deux sont
    // connus : corriger une seule antenne fausserait davantage qu'aucune.
    // Radôme non calibré : calibration du même type sans radôme, dite dans la note de la liaison.
    type Model = (gnss_engine::models::AntennaModel, AntennaMatch);
    let lookup =
        |name: &Option<String>, serial: &Option<String>| -> (Option<String>, Option<Model>) {
            let n = name.as_deref().map(str::trim).filter(|a| !a.is_empty());
            let m = match (antex.as_ref(), n) {
                (Some(atx), Some(n)) => atx
                    .receiver_or_no_radome(n, serial.as_deref().unwrap_or(""))
                    .map(|(m, how)| (m.clone(), how)),
                _ => None,
            };
            (n.map(String::from), m)
        };
    let (name_b, ant_b) = lookup(&t0.antenna, &t0.antenna_serial);
    let (name_a, ant_a) = lookup(&t0.reference_antenna, &t0.reference_antenna_serial);
    let applied = ant_a.is_some() && ant_b.is_some();
    let describe = |who: &str, name: &Option<String>, m: &Option<Model>| {
        rtk_antenna_note(
            who,
            name.as_deref(),
            m.as_ref().map(|(_, how)| *how),
            applied,
        )
    };
    let note_antennes = format!(
        "{} ; {}",
        describe(&mp, &name_b, &ant_b),
        describe(&reference, &name_a, &ant_a)
    );
    for (who, name, m) in [(&mp, &name_b, &ant_b), (&reference, &name_a, &ant_a)] {
        if let (Some(n), Some((m, AntennaMatch::NoRadome))) = (name, m) {
            let qui = format!("RTK {mp} ← {reference} : antenne de {who}");
            tracing::warn!("{}", no_radome_note(&qui, n, &m.name));
        }
    }
    let (ant_b, ant_a) = (ant_b.map(|(m, _)| m), ant_a.map(|(m, _)| m));
    // UM980 : code GPS L2 P(Y) évité au profit de L2C (biais de code propre à chaque unité).
    use gnss_engine::baseline::l2w_unreliable;
    bcfg.avoid_gps_l2w_b = t0.receiver_model.as_deref().is_some_and(l2w_unreliable);
    bcfg.avoid_gps_l2w_a = t0
        .reference_receiver_model
        .as_deref()
        .is_some_and(l2w_unreliable);
    let l2c_note = match (bcfg.avoid_gps_l2w_b, bcfg.avoid_gps_l2w_a) {
        (false, false) => String::new(),
        (true, false) => format!(" ; GPS L2C préféré à L2W ({mp} : UM980)"),
        (false, true) => format!(" ; GPS L2C préféré à L2W ({reference} : UM980)"),
        (true, true) => " ; GPS L2C préféré à L2W (deux UM980)".to_string(),
    };
    // Repères et points : la ligne de base se calcule en ITRF2020 (repère des éphémérides) depuis
    // l'ARP de la référence quand les antennes sont modélisées ; la solution est rendue dans le
    // repère et au point de la position déclarée de la base (centre de phase L1 pour une base qui
    // annonce ADVNULLANTENNA). Sans modèles, les deux positions restent au point annoncé.
    let (a_point, b_point) = (t0.reference_point(), t0.point());
    let (a_shift, b_shift) = if applied {
        (
            ppp::arp_to_point_enu(a_point, ant_a.as_ref(), t0.reference_arp_height_m),
            ppp::arp_to_point_enu(b_point, ant_b.as_ref(), t0.arp_height_m),
        )
    } else {
        (Some([0.0; 3]), Some([0.0; 3]))
    };
    let frames_note = if t0.frame() != t0.reference_frame() {
        format!(
            " ; repères : {mp} {}, {reference} {} (convertis)",
            t0.frame().name(),
            t0.reference_frame().name()
        )
    } else {
        String::new()
    };
    let points_note = match (applied, a_shift.is_some() && b_shift.is_some()) {
        (true, true) if a_point != ppp::RefPoint::Arp || b_point != ppp::RefPoint::Arp => format!(
            " ; points : {mp} au {}, {reference} au {}",
            b_point.label(),
            a_point.label()
        ),
        (true, false) => " ; point d'une référence inconnu (PCO L1 ou hauteur manquant) : écart vertical de quelques cm possible".to_string(),
        _ => String::new(),
    };
    let note = format!("{note_antennes}{l2c_note}{frames_note}{points_note}");
    let ref_itrf = move |t: &rtkc_hub::rtk::RtkTarget, at: gnss_engine::time::Epoch| {
        let itrf = t.reference_frame().to_itrf2020(&t.reference_pos()?, at);
        Some(match a_shift {
            Some(d) => ppp::shift_enu(&itrf, &[-d[0], -d[1], -d[2]]),
            None => itrf,
        })
    };
    let now_t = gnss_engine::time::Epoch::from_unix_utc(now_unix_ms() as f64 / 1000.0);
    let Some(ref_pos) = ref_itrf(&t0, now_t) else {
        return;
    };
    rtkc_hub::rtk::set_antennas(&pool, &t0, &note).await;
    if applied {
        bcfg.ppp.rcv_antenna = ant_b;
        bcfg.ref_antenna = ant_a;
    }
    let mut bl = Baseline::new(bcfg, ref_pos);
    let mut last_decl = Some(ref_decl);
    let mut mean = Mean::default();
    // Mouvement rapide : solutions fixées seconde par seconde, en écarts à la position déclarée.
    let mut motion = gnss_engine::motion::Track::default();
    let mut motion_open = false;
    let mut last_own_decl = t0.declared();
    let mut counters = rtkc_hub::rtk::RtkCounters::default();
    let (mut rx_b, ephs_b, diag_b) = hub.subscribe(&pool, &cfg, &mp);
    let (mut rx_a, ephs_a, diag_a) = hub.subscribe(&pool, &cfg, &reference);
    let mut nav = NavStore::new();
    for e in ephs_b.into_iter().chain(ephs_a) {
        nav.insert(e);
    }
    rtkc_hub::rtk::set_status(
        &pool,
        &t0,
        "waiting",
        Some("en attente d'observations synchrones"),
    )
    .await;
    let mut pend_a: BTreeMap<i64, Arc<gnss_engine::obs::EpochObs>> = BTreeMap::new();
    let mut pend_b: BTreeMap<i64, Arc<gnss_engine::obs::EpochObs>> = BTreeMap::new();
    let mut last_log_ms = 0i64;
    let mut last_state_ms = 0i64;
    let silent = Duration::from_secs(cfg.silent_after_s.max(10) as u64);
    let mut last_a = std::time::Instant::now();
    let mut last_b = std::time::Instant::now();
    // Fraction de seconde de la dernière époque reçue (diagnostic d'époques non appariables).
    let mut frac_a: Option<f64> = None;
    let mut frac_b: Option<f64> = None;
    let off_grid = |f: Option<f64>| match f {
        Some(f) => format!(" ; dernière époque à {f:.3} s après la seconde, hors appariement"),
        None => String::new(),
    };
    let mut check = tokio::time::interval(Duration::from_secs(5));
    // Fil de l'eau : comme en PPP, une paire d'époques en retard est sautée.
    let mut live = ppp::LiveEdge::default();
    let mut last_late_warn_ms = 0i64;
    loop {
        use tokio::sync::broadcast::error::RecvError;
        let msg = tokio::select! {
            r = rx_a.recv() => (true, r),
            r = rx_b.recv() => (false, r),
            _ = check.tick() => {
                let t = shared.read_recover().clone();
                if last_b.elapsed() > silent {
                    let d = diag_b.read_recover().clone();
                    rtkc_hub::rtk::set_status(&pool, &t, "down", Some(&format!("aucune époque de {mp} depuis {} s ({d}{})", last_b.elapsed().as_secs(), off_grid(frac_b)))).await;
                } else if last_a.elapsed() > silent {
                    let d = diag_a.read_recover().clone();
                    rtkc_hub::rtk::set_status(&pool, &t, "down", Some(&format!("référence {reference} sans époque depuis {} s ({d}{})", last_a.elapsed().as_secs(), off_grid(frac_a)))).await;
                }
                continue;
            }
        };
        let (from_a, r) = msg;
        let m = match r {
            Ok(m) => m,
            Err(RecvError::Lagged(_)) => continue,
            Err(RecvError::Closed) => return,
        };
        match m {
            StreamMsg::Eph(e) => {
                nav.insert((*e).clone());
                continue;
            }
            StreamMsg::Epoch(e) => {
                if from_a {
                    frac_a = Some(e.t.frac);
                } else {
                    frac_b = Some(e.t.frac);
                }
                let Some(key) = rtkc_hub::rtk::pair_key(&e.t) else {
                    continue;
                };
                if from_a {
                    last_a = std::time::Instant::now();
                    pend_a.insert(key, e);
                } else {
                    last_b = std::time::Instant::now();
                    pend_b.insert(key, e);
                }
            }
        }
        let keys: Vec<i64> = pend_b
            .keys()
            .copied()
            .filter(|k| pend_a.contains_key(k))
            .collect();
        for k in keys {
            let (Some(ea), Some(eb)) = (pend_a.remove(&k), pend_b.remove(&k)) else {
                continue;
            };
            // Référence ou position déclarée mises à jour par le superviseur (adoption…) ; la
            // position ITRF2020 d'une référence ETRF2000 glisse aussi d'environ 2,5 cm par an.
            let t = shared.read_recover().clone();
            if t.reference_pos() != last_decl {
                last_decl = t.reference_pos();
                mean = Mean::default();
                HYBRID.reset(&mp);
                motion = gnss_engine::motion::Track::default();
            }
            // Position déclarée de la base changée (adoption) : les écarts sautent sans mouvement.
            if t.declared() != last_own_decl {
                last_own_decl = t.declared();
                motion = gnss_engine::motion::Track::default();
            }
            if let Some(rp) = ref_itrf(&t, ea.t) {
                if gnss_engine::models::norm(&gnss_engine::models::sub(&rp, &bl.reference())) > 5e-4
                {
                    bl.move_reference(rp);
                }
            }
            let now_ms = now_unix_ms();
            if live.late(eb.t.to_unix_utc(), now_ms as f64 / 1000.0) {
                if now_ms - last_late_warn_ms >= 60_000 {
                    last_late_warn_ms = now_ms;
                    tracing::warn!(
                        "RTK {mp} ← {reference} : époques en retard de plus de {} s sautées ({} depuis le départ) : le service ne tient pas la cadence des flux",
                        ppp::MAX_LAG_S,
                        live.skipped
                    );
                }
                continue;
            }
            match heavy(|| bl.process_pair(&ea, &eb, &nav)) {
                Ok(s) => {
                    let mut s = ppp::to_frame(s, t.frame());
                    if let Some(d) = b_shift {
                        s.pos = ppp::shift_enu(&s.pos, &d);
                    }
                    HYBRID.on_rtk(
                        &mp,
                        &reference,
                        rtkc_hub::hybrid::HybridHub::branch(
                            gnss_engine::hybrid::Kind::Rtk,
                            &s,
                            t.frame(),
                        ),
                    );
                    // Référence telle que déclarée, dans le repère de la base (ajustement réseau).
                    let ref_used = ppp::change_frame(
                        &t.reference_pos().unwrap_or(ref_decl),
                        t.reference_frame(),
                        t.frame(),
                        s.t,
                    );
                    counters.n_epochs += 1;
                    if s.fixed {
                        counters.n_fixed += 1;
                    }
                    let enu = t
                        .declared()
                        .filter(|_| ppp::solid_fix(&s))
                        .map(|d| ppp::offset_enu(&s.pos, &d));
                    if motion.push(now_ms, enu) {
                        let j = motion.jump.unwrap_or_default();
                        rtkc_hub::rtk::motion_detected(&pool, &mp, &reference, j, now_ms)
                            .await;
                        motion_open = true;
                    } else if motion_open && !motion.moved(now_ms) {
                        rtkc_hub::rtk::motion_cleared(&pool, &mp, &reference).await;
                        motion_open = false;
                    }
                    if ppp::solid_fix(&s) {
                        mean.push(&s.pos);
                    }
                    let log = now_ms - last_log_ms >= 30_000;
                    if log {
                        counters.signals = bl.signal_codes();
                    }
                    if log || now_ms - last_state_ms >= 5000 {
                        last_state_ms = now_ms;
                        if log {
                            last_log_ms = now_ms;
                        }
                        if let Err(e) = rtkc_hub::rtk::store_solution(
                            &pool, &t, &s, ref_used, &mean, &counters, log,
                        )
                        .await
                        {
                            tracing::warn!("RTK {mp} ← {reference} : écriture ({e})");
                        }
                    }
                }
                Err(err) => {
                    if now_ms - last_state_ms >= 5000 {
                        last_state_ms = now_ms;
                        rtkc_hub::rtk::set_status(
                            &pool,
                            &t,
                            "waiting",
                            Some(&err.to_string()),
                        )
                        .await;
                    }
                }
            }
        }
        let cut = pend_a
            .keys()
            .chain(pend_b.keys())
            .max()
            .copied()
            .unwrap_or(0)
            - 10;
        pend_a.retain(|k, _| *k >= cut);
        pend_b.retain(|k, _| *k >= cut);
    }
}

/// Enregistrement brut d'un mountpoint.
async fn record(a: &[String]) -> anyhow::Result<()> {
    anyhow::ensure!(
        a.len() >= 5,
        "record <hôte> <port> <mountpoint> <minutes> <fichier> [utilisateur mot_de_passe]"
    );
    let (host, port, mp, minutes, path) = (
        &a[0],
        a[1].parse::<u16>()?,
        &a[2],
        a[3].parse::<f64>()?,
        &a[4],
    );
    let mut ep = ntrip::Endpoint::new(host.clone(), port);
    if a.len() >= 7 {
        ep = ep.with_auth(a[5].clone(), a[6].clone());
    }
    let mut client = ntrip::Client::connect(&ep, mp, ntrip::Version::V2, None).await?;
    let mut f = std::io::BufWriter::new(std::fs::File::create(path)?);
    let mut buf = vec![0u8; 16 * 1024];
    let deadline = std::time::Instant::now() + Duration::from_secs_f64(minutes * 60.0);
    let (mut bytes, mut frames) = (0u64, 0u64);
    let mut framer = Framer::new();
    eprintln!("enregistrement de {mp} pendant {minutes} min dans {path}");
    while std::time::Instant::now() < deadline {
        let left = deadline.saturating_duration_since(std::time::Instant::now());
        let n = match tokio::time::timeout(left.min(Duration::from_secs(60)), client.read(&mut buf))
            .await
        {
            Ok(Ok(0)) => anyhow::bail!("fin de flux après {bytes} octets"),
            Ok(Ok(n)) => n,
            Ok(Err(e)) => return Err(e.into()),
            Err(_) => continue,
        };
        f.write_all(&buf[..n])?;
        bytes += n as u64;
        framer.push(&buf[..n]);
        frames += framer.drain_frames().len() as u64;
    }
    f.flush()?;
    eprintln!("{bytes} octets, {frames} trames RTCM");
    Ok(())
}

/// Types d'observation du RINEX de `convert`, par constellation : code et phase de tous les
/// signaux vus, et rapport signal sur bruit (`S`, en dB-Hz) des signaux pour lesquels le flux le
/// donne (C/N0 des MSM4 à MSM7). Sans observable `S`, un logiciel qui applique un masque de
/// rapport signal sur bruit lit 0 dB-Hz et rejette tous les satellites (MRTKLIB, banc de ligne de
/// base nulle du 10/11/2026). Le Doppler n'est pas écrit : le UM980 l'émet de signe opposé dans
/// ses MSM7 (constaté sur le même banc).
fn convert_obs_types(epochs: &[gnss_engine::obs::EpochObs]) -> HashMap<Sys, Vec<String>> {
    let mut types: HashMap<Sys, Vec<String>> = HashMap::new();
    for e in epochs {
        for so in &e.sats {
            let t = types.entry(so.sat.sys).or_default();
            for sg in &so.signals {
                for (k, present) in [('C', true), ('L', true), ('S', sg.cnr.is_some())] {
                    let name = format!("{k}{}{}", sg.sig.band, sg.sig.attr);
                    if present && !t.contains(&name) {
                        t.push(name);
                    }
                }
            }
        }
    }
    for v in types.values_mut() {
        v.sort();
    }
    types
}

/// Conversion RTCM → RINEX 3.
fn convert(a: &[String]) -> anyhow::Result<()> {
    let mut rtcm = None;
    let mut obs_out = None;
    let mut nav_out = None;
    let mut marker = "RTCM".to_string();
    let mut i = 0;
    while i < a.len() {
        let v = a.get(i + 1).cloned();
        match a[i].as_str() {
            "--rtcm" => rtcm = v,
            "--obs" => obs_out = v,
            "--nav" => nav_out = v,
            "--marker" => marker = v.unwrap_or_default(),
            o => anyhow::bail!("option inconnue : {o}"),
        }
        i += 2;
    }
    let rtcm = rtcm.ok_or_else(|| anyhow::anyhow!("--rtcm requis"))?;
    let mut epochs = Vec::new();
    let feeder = read_rtcm(&rtcm, None, |e, _| epochs.push(e.clone()))?;
    anyhow::ensure!(
        !epochs.is_empty(),
        "aucune époque d'observation dans {rtcm}"
    );
    if let Some(p) = obs_out {
        let mut header = gnss_engine::products::RinexObsHeader {
            version: 3.04,
            marker: marker.chars().take(4).collect(),
            receiver_type: "RTCM".into(),
            ..Default::default()
        };
        header.obs_types = convert_obs_types(&epochs);
        header.glo_channels = feeder
            .nav
            .sats()
            .into_iter()
            .filter_map(|s| feeder.nav.glo_channel(s).map(|c| (s, c)))
            .collect();
        let dt: Vec<f64> = epochs.windows(2).map(|w| w[1].t.diff(w[0].t)).collect();
        header.interval = dt.first().copied();
        std::fs::write(&p, gnss_engine::products::write_rinex_obs(&header, &epochs))?;
        eprintln!("{} époques écrites dans {p}", epochs.len());
    }
    if let Some(p) = nav_out {
        std::fs::write(&p, gnss_engine::products::write_rinex_nav(&feeder.nav))?;
        eprintln!("{} éphémérides écrites dans {p}", feeder.nav.len());
    }
    Ok(())
}

/// Première et dernière époque d'une suite de fichiers RINEX 3 (lignes « > AAAA MM JJ hh mm ss »).
fn rinex_span(files: &[String]) -> anyhow::Result<(horodate::Horodate, horodate::Horodate)> {
    let mut first = None;
    let mut last = None;
    for f in files {
        let text = rtkc_hub::textfile::read_lossy(f)?;
        for l in text.lines().filter(|l| l.starts_with("> ")) {
            let v: Vec<&str> = l[2..].split_whitespace().take(6).collect();
            if v.len() < 6 {
                continue;
            }
            let n = |i: usize| v[i].parse::<f64>().unwrap_or(f64::NAN);
            let Some(t) = horodate::Horodate::from_ymd_hms(
                n(0) as i32,
                n(1) as u32,
                n(2) as u32,
                n(3) as u32,
                n(4) as u32,
                0,
            ) else {
                continue;
            };
            // RINEX : temps GPS ; l'écart de 18 s avec l'UTC ne change pas le jour des produits
            // à une poignée de secondes près, sans effet sur le choix des fichiers.
            let t = t + horodate::Duration::milliseconds((n(5) * 1000.0) as i64);
            first = Some(first.map_or(t, |f: horodate::Horodate| f.min(t)));
            last = Some(last.map_or(t, |l: horodate::Horodate| l.max(t)));
        }
    }
    match (first, last) {
        (Some(a), Some(b)) => Ok((a, b)),
        _ => anyhow::bail!("aucune époque RINEX 3 (« > … ») dans les fichiers donnés"),
    }
}

/// `gnss-ppp survey` : levé absolu hors service, depuis des RINEX (validation sur données réelles).
async fn survey_cli(a: &[String]) -> anyhow::Result<()> {
    use rtkc_hub::survey::{self, Products, SurveyInput};
    let (mut obs, mut nav, mut sp3, mut clk, mut bia) = (vec![], vec![], vec![], vec![], vec![]);
    let (mut rtcm, mut antenna, mut arp, mut json_out) = (None, None, None, None);
    let mut start_end: (Option<String>, Option<String>) = (None, None);
    let mut i = 0;
    while i < a.len() {
        let v = a
            .get(i + 1)
            .cloned()
            .ok_or_else(|| anyhow::anyhow!("valeur manquante après {}", a[i]))?;
        match a[i].as_str() {
            "--obs" => obs.push(v),
            "--nav" => nav.push(v),
            "--rtcm" => rtcm = Some(v),
            "--sp3" => sp3.push(std::path::PathBuf::from(v)),
            "--clk" => clk.push(std::path::PathBuf::from(v)),
            "--bia" => bia.push(std::path::PathBuf::from(v)),
            "--atx" => std::env::set_var("PPP_ANTEX", v),
            "--antenna" => antenna = Some(v),
            "--arp-height" => arp = Some(v.parse::<f64>()?),
            "--json" => json_out = Some(v),
            "--start" => start_end.0 = Some(v),
            "--end" => start_end.1 = Some(v),
            o => anyhow::bail!("option inconnue {o}"),
        }
        i += 2;
    }
    let (starts_at, ends_at, source) = if !obs.is_empty() {
        let (s, e) = rinex_span(&obs)?;
        let mut src = vec![];
        for f in &obs {
            src.extend(["--obs".to_string(), f.clone()]);
        }
        for f in &nav {
            src.extend(["--nav".to_string(), f.clone()]);
        }
        (s, e, src)
    } else if let Some(r) = rtcm {
        // Un enregistrement RTCM ne dit pas sa date : --start et --end (RFC 3339) obligatoires.
        let p = |x: &Option<String>| -> anyhow::Result<horodate::Horodate> {
            let x = x
                .as_deref()
                .ok_or_else(|| anyhow::anyhow!("--rtcm demande --start et --end (RFC 3339)"))?;
            Ok(horodate::Horodate::parse_from_rfc3339(x)?)
        };
        let (s, e) = (p(&start_end.0)?, p(&start_end.1)?);
        (
            s,
            e,
            vec![
                "--rtcm".into(),
                r,
                "--near".into(),
                s.timestamp().to_string(),
            ],
        )
    } else {
        anyhow::bail!("--obs <rinex> (répétable) ou --rtcm <fichier> requis");
    };
    let products = if !sp3.is_empty() && !clk.is_empty() {
        Products {
            family: "fournis",
            kind: "final",
            sp3,
            clk,
            bia,
        }
    } else {
        let days = survey::days(starts_at, ends_at);
        survey::find_products(&days, false)
            .await
            .map_err(|e| anyhow::anyhow!(e))?
            .ok_or_else(|| anyhow::anyhow!("produits IGS/CODE pas encore publiés pour ces jours (rapides : environ un jour après) ; ou fournir --sp3 --clk [--bia]"))?
    };
    eprintln!(
        "levé {} → {} ({:.1} h), produits {} ({})",
        starts_at,
        ends_at,
        (ends_at - starts_at).whole_minutes() as f64 / 60.0,
        products.family,
        products.kind
    );
    let inp = SurveyInput {
        tag: format!("cli-{}", std::process::id()),
        source,
        starts_at,
        ends_at,
        antenna,
        arp_height_m: arp,
    };
    let (result, _) = survey::compute(&inp, &products)
        .await
        .map_err(|e| anyhow::anyhow!(e))?;
    let text = serde_json::to_string_pretty(&result)?;
    match json_out {
        Some(f) => std::fs::write(f, text)?,
        None => println!("{text}"),
    }
    Ok(())
}

/// Ce que la note d'une liaison RTK dit de l'antenne d'une station : corrigée (avec la
/// calibration du radôme, ou à défaut celle du même type sans radôme, ce qui est dit), connue
/// mais non appliquée, absente de l'ANTEX, ou inconnue.
fn rtk_antenna_note(
    who: &str,
    name: Option<&str>,
    found: Option<AntennaMatch>,
    applied: bool,
) -> String {
    let repli = match found {
        Some(AntennaMatch::NoRadome) => " (calibration sans radôme : le sien manque à l'ANTEX)",
        _ => "",
    };
    match (name, found) {
        (Some(n), Some(_)) if applied => format!("{who} {n} corrigée{repli}"),
        (Some(n), Some(_)) => {
            format!("{who} {n} connue{repli} (non appliquée : l'autre antenne ne l'est pas)")
        }
        (Some(n), None) => format!("{who} {n} absente de l'ANTEX"),
        (None, _) => format!("{who} inconnue (pas de 1033)"),
    }
}

/// Calibration d'une antenne récepteur dans l'ANTEX, avec repli sur le même type sans radôme
/// (`Antex::receiver_or_no_radome`). Le repli est annoncé sur la sortie d'erreur ; `qui` nomme
/// l'antenne dans le message (« antenne », « antenne du rover »…).
fn receiver_calibration(
    atx: &Antex,
    antenna_type: &str,
    serial: &str,
    qui: &str,
) -> Option<(gnss_engine::models::AntennaModel, AntennaMatch)> {
    let (m, how) = atx.receiver_or_no_radome(antenna_type, serial)?;
    if how == AntennaMatch::NoRadome {
        eprintln!("{}", no_radome_note(qui, antenna_type, &m.name));
    }
    Some((m.clone(), how))
}

/// Phrase qui signale un repli sur la calibration sans radôme.
fn no_radome_note(qui: &str, antenna_type: &str, used: &str) -> String {
    let propre = |n: &str| n.split_whitespace().collect::<Vec<_>>().join(" ");
    format!(
        "{qui} « {} » : radôme absent de l'ANTEX, calibration sans radôme « {} » utilisée (écart possible de quelques millimètres, surtout en hauteur)",
        propre(antenna_type),
        propre(used)
    )
}

/// Options de `gnss-ppp ppk`.
#[derive(Default)]
struct PpkArgs {
    /// Enregistrements RTCM (base, rover)…
    base: Option<String>,
    rover: Option<String>,
    /// … ou fichiers RINEX 3 (base, rover) avec leurs éphémérides.
    base_obs: Option<String>,
    rover_obs: Option<String>,
    nav: Vec<String>,
    atx: Option<String>,
    base_pos: Option<[f64; 3]>,
    near: Option<f64>,
    q: Option<f64>,
    systems: Option<String>,
    elev: Option<f64>,
    start: Option<f64>,
    end: Option<f64>,
    csv: Option<String>,
    json: Option<String>,
}

fn parse_ppk_args(a: &[String]) -> anyhow::Result<PpkArgs> {
    let mut p = PpkArgs::default();
    let mut i = 0;
    let need = |i: usize| -> anyhow::Result<&String> {
        a.get(i + 1)
            .ok_or_else(|| anyhow::anyhow!("valeur manquante après {}", a[i]))
    };
    while i < a.len() {
        match a[i].as_str() {
            "--base" => p.base = Some(need(i)?.clone()),
            "--rover" => p.rover = Some(need(i)?.clone()),
            "--base-obs" => p.base_obs = Some(need(i)?.clone()),
            "--rover-obs" => p.rover_obs = Some(need(i)?.clone()),
            "--nav" => p.nav.push(need(i)?.clone()),
            "--atx" => p.atx = Some(need(i)?.clone()),
            "--base-pos" => {
                p.base_pos =
                    Some(parse_xyz(need(i)?).map_err(|_| anyhow::anyhow!("--base-pos x,y,z"))?)
            }
            "--near" => p.near = Some(need(i)?.parse::<f64>()?),
            "--q" => p.q = Some(need(i)?.parse::<f64>()?),
            "--systems" => p.systems = Some(need(i)?.clone()),
            "--elev" => p.elev = Some(need(i)?.parse::<f64>()?),
            "--start" => p.start = Some(need(i)?.parse::<f64>()?),
            "--end" => p.end = Some(need(i)?.parse::<f64>()?),
            "--csv" => p.csv = Some(need(i)?.clone()),
            "--json" => p.json = Some(need(i)?.clone()),
            other => anyhow::bail!("option inconnue : {other}"),
        }
        i += 2;
    }
    let rtcm = p.base.is_some() || p.rover.is_some();
    let rinex = p.base_obs.is_some() || p.rover_obs.is_some();
    anyhow::ensure!(
        !(rtcm && rinex),
        "--base/--rover (RTCM) ou --base-obs/--rover-obs (RINEX), pas les deux"
    );
    if rinex {
        anyhow::ensure!(
            p.base_obs.is_some() && p.rover_obs.is_some(),
            "--base-obs et --rover-obs vont ensemble"
        );
        anyhow::ensure!(
            !p.nav.is_empty(),
            "--nav requis avec des fichiers RINEX (éphémérides radiodiffusées)"
        );
    } else {
        anyhow::ensure!(p.base.is_some(), "--base requis");
        anyhow::ensure!(p.rover.is_some(), "--rover requis");
        let seulement_rinex = !p.nav.is_empty()
            || p.atx.is_some()
            || p.systems.is_some()
            || p.elev.is_some()
            || p.start.is_some()
            || p.end.is_some();
        anyhow::ensure!(
            !seulement_rinex,
            "--nav, --atx, --systems, --elev, --start et --end ne valent qu'avec --base-obs/--rover-obs"
        );
    }
    Ok(p)
}

/// `gnss-ppp ppk` : ligne de base entre une base et un rover, depuis deux enregistrements RTCM
/// (base du hub et journal de rover) ou deux fichiers RINEX (stations de référence).
fn ppk_cli(a: &[String]) -> anyhow::Result<()> {
    let p = parse_ppk_args(a)?;
    let q = p.q.unwrap_or(rtkc_hub::ppk::DEFAULT_Q);
    let (res, setup) = match (&p.base_obs, &p.rover_obs) {
        (Some(base_obs), Some(rover_obs)) => ppk_rinex(&p, base_obs, rover_obs, q)?,
        _ => {
            let base = p
                .base
                .as_ref()
                .ok_or_else(|| anyhow::anyhow!("--base requis"))?;
            let rover = p
                .rover
                .as_ref()
                .ok_or_else(|| anyhow::anyhow!("--rover requis"))?;
            let b = rtkc_hub::ppk::decode(&std::fs::read(base)?, p.near);
            let r = rtkc_hub::ppk::decode(&std::fs::read(rover)?, p.near);
            let pos = p.base_pos.or(b.position).ok_or_else(|| {
                anyhow::anyhow!("position de la base inconnue : --base-pos x,y,z")
            })?;
            let mut nav = b.nav;
            nav.merge(&r.nav);
            let opts = rtkc_hub::ppk::Options {
                q,
                ..Default::default()
            };
            (
                rtkc_hub::ppk::run(&b.epochs, &r.epochs, &nav, pos, &opts),
                None,
            )
        }
    };
    if let Some(f) = &p.csv {
        std::fs::write(f, rtkc_hub::ppk::csv(&res.epochs))?;
    }
    // Bilan : celui de toujours ; en RINEX, les réglages tirés des en-têtes s'y ajoutent.
    let mut bilan = serde_json::to_value(&res.summary)?;
    if let (Some(setup), Some(o)) = (setup, bilan.as_object_mut()) {
        o.insert("setup".into(), setup);
    }
    let text = serde_json::to_string_pretty(&bilan)?;
    match &p.json {
        Some(f) => std::fs::write(f, text)?,
        None => println!("{text}"),
    }
    Ok(())
}

/// `gnss-ppp ppk` sur deux fichiers RINEX 3 : lecture, fenêtre, antennes, calcul. Rend le résultat
/// et les réglages retenus (stations, antennes, signaux), à joindre au bilan.
fn ppk_rinex(
    p: &PpkArgs,
    base_obs: &str,
    rover_obs: &str,
    q: f64,
) -> anyhow::Result<(rtkc_hub::ppk::Result_, Option<serde_json::Value>)> {
    use rtkc_hub::ppk;
    let mut pair = ppk::read_rinex_pair(base_obs, rover_obs, &p.nav)?;
    ppk::window(&mut pair.base.epochs, p.start, p.end);
    ppk::window(&mut pair.rover.epochs, p.start, p.end);
    anyhow::ensure!(
        !pair.base.epochs.is_empty() && !pair.rover.epochs.is_empty(),
        "aucune époque dans la fenêtre (base : {}, rover : {})",
        pair.base.epochs.len(),
        pair.rover.epochs.len()
    );
    let base_marker = p
        .base_pos
        .or(pair.base.header.approx_xyz)
        .ok_or_else(|| anyhow::anyhow!("position de la base inconnue : --base-pos x,y,z"))?;
    let atx = match &p.atx {
        Some(f) => Some(
            parse_antex(&rtkc_hub::textfile::read_lossy(f)?)
                .map_err(|e| anyhow::anyhow!("{f} : {e}"))?,
        ),
        None => None,
    };
    let systems = p.systems.as_deref().map(parse_systems).transpose()?;
    let opts = ppk::Options {
        q,
        systems,
        elevation_mask_deg: p.elev,
        ..Default::default()
    };
    let (opts, setup) = ppk::rinex_setup(&pair, base_marker, atx.as_ref(), opts);
    for (qui, st) in [("base", &setup.base), ("rover", &setup.rover)] {
        if atx.is_some() && !st.antenna_in_antex {
            eprintln!(
                "antenne du {qui} « {} » absente de l'ANTEX : aucune calibration appliquée, ni à la base ni au rover",
                st.antenna
            );
        }
        if let (Some(AntennaMatch::NoRadome), Some(used)) =
            (st.antenna_calibration, st.antenna_model.as_deref())
        {
            let qui = format!("antenne du {qui}");
            eprintln!("{}", no_radome_note(&qui, &st.antenna, used));
        }
    }
    let res = ppk::run(
        &pair.base.epochs,
        &pair.rover.epochs,
        &pair.nav,
        setup.base_arp,
        &opts,
    );
    let mut info = serde_json::to_value(&setup)?;
    if let Some(o) = info.as_object_mut() {
        o.insert("base_marker".into(), json!(base_marker));
        o.insert("base_pos_given".into(), json!(p.base_pos.is_some()));
        o.insert("signals".into(), json!(res.signals));
        o.insert(
            "systems".into(),
            json!(p.systems.clone().unwrap_or_else(|| "G,E".into())),
        );
        o.insert("elevation_mask_deg".into(), json!(p.elev));
        o.insert("q".into(), json!(q));
        o.insert("engine_version".into(), json!(env!("CARGO_PKG_VERSION")));
    }
    Ok((res, Some(info)))
}

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    let a: Vec<String> = std::env::args().skip(1).collect();
    match a.first().map(|s| s.as_str()) {
        Some("post") => post(&a[1..]),
        Some("ppk") => ppk_cli(&a[1..]),
        Some("record") => record(&a[1..]).await,
        Some("convert") => convert(&a[1..]),
        Some("live") => live().await,
        Some("survey") => survey_cli(&a[1..]).await,
        _ => {
            eprintln!("usage : gnss-ppp record <hôte> <port> <mountpoint> <minutes> <fichier> [utilisateur mdp]\n        gnss-ppp convert --rtcm <f> --obs <f> [--nav <f>]\n        gnss-ppp post --obs <rinex> [--nav <nav>] [--sp3 <f> --clk <f> --bia <f> --atx <f>] [--blq <f> [--blq-station NOM]] [--pole xp,yp] [--rtcm <f>] [--mode static|kinematic|fixed=x,y,z] [--ar|--no-ar] [--systems G,E] [--ref x,y,z] [--csv <f>] [--json <f>]\n        gnss-ppp ppk --base <rtcm> --rover <rtcm> [--base-pos x,y,z] [--near <unix>] [--q <m²/s>] [--csv <f>]\n        gnss-ppp ppk --base-obs <rinex> --rover-obs <rinex> --nav <nav> [--base-pos x,y,z] [--atx <f>] [--systems G,E] [--elev <deg>] [--start <s> --end <s>] [--q <m²/s>] [--csv <f>] [--json <f>]\n        gnss-ppp live");
            std::process::exit(2)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    /// Options de marée : absentes par défaut (comportement inchangé), lues sinon ; un pôle
    /// invraisemblable est refusé.
    #[test]
    fn options_de_maree() {
        let p = parse_post_args(&args(&["--obs", "a.obs"])).unwrap();
        assert!(p.blq.is_none() && p.blq_station.is_none() && p.pole.is_none());
        let p = parse_post_args(&args(&[
            "--obs",
            "a.obs",
            "--blq",
            "site.blq",
            "--blq-station",
            "ONSA",
            "--pole",
            "0.152,0.371",
        ]))
        .unwrap();
        assert_eq!(p.blq.as_deref(), Some("site.blq"));
        assert_eq!(p.blq_station.as_deref(), Some("ONSA"));
        assert_eq!(p.pole, Some((0.152, 0.371)));
        for mauvais in ["0.1", "0.1,0.2,0.3", "a,b", "12,0.3", "NaN,0.3"] {
            assert!(parse_pole(mauvais).is_err(), "{mauvais}");
        }
    }

    /// Service temps réel plus lent que le flux, à l'heure d'un échec de l'essai de bout en bout
    /// (CI du 10/11/2026, run 42821609434 : monde d'origine 13:00 UTC, lancé à 13:22:28). Les
    /// observations arrivent à 1 Hz, les corrections SSR toutes les 5 s dans un magasin qui ne
    /// garde que les dernières (c'est une autre tâche qui les lit : elles avancent en temps réel),
    /// et le service met 3 s par époque. Rend (époques traitées, époques sans aucun satellite
    /// utilisable, époques sautées, plus grand retard d'une époque traitée sur son arrivée).
    fn slow_live_ppp(with_live_edge: bool) -> (usize, usize, u64, f64) {
        use gnss_engine::combine::CombineConfig;
        use gnss_engine::ppp::PppError;
        use gnss_engine::sim::{SimConfig, SimWorld};
        let launch = Epoch::from_utc(2026, 11, 10, 13, 22, 28.0);
        let mut w = SimWorld::new(SimConfig {
            start: Epoch::from_utc(2026, 11, 10, 13, 0, 0.0),
            duration_s: 7200.0,
            interval_s: 1.0,
            ..Default::default()
        });
        let ccfg = CombineConfig::default();
        let mut store = SsrStore::default();
        let mut ppp = Ppp::new(PppConfig {
            bands: vec![(Sys::Gps, vec![1, 2]), (Sys::Galileo, vec![1, 5])],
            use_code_bias: true,
            ..Default::default()
        });
        let mut live = ppp::LiveEdge::default();
        // Horloge du service (s depuis le lancement) et prochaine émission SSR.
        let (mut clock, mut next_ssr) = (0.0f64, 0.0f64);
        let (mut done, mut starved, mut worst) = (0, 0, 0.0f64);
        for k in 0..180 {
            let t = launch + k as f64;
            let obs = w.next_epoch(t);
            // L'époque arrive 0,3 s après sa date ; le service la prend quand il est libre.
            let arrival = k as f64 + 0.3;
            clock = clock.max(arrival);
            while next_ssr <= clock {
                let ts = launch + next_ssr;
                for m in w.truth_ssr_messages(ts, &ccfg, 1) {
                    store.ingest(&m, ts + 0.2);
                }
                next_ssr += 5.0;
            }
            if with_live_edge && live.late(t.to_unix_utc(), launch.to_unix_utc() + clock) {
                continue;
            }
            let prov = SsrProvider {
                nav: &w.nav,
                ssr: &store,
                fallback_broadcast: false,
            };
            match ppp.process(&obs, &prov) {
                Ok(_) => {
                    done += 1;
                    worst = worst.max(clock - arrival);
                    clock += 3.0;
                }
                // Aucun satellite : les corrections du magasin sont trop loin de l'époque, et
                // le diagnostic le dit (observations en retard : écart négatif).
                Err(PppError::NotEnoughSats(0)) => {
                    starved += 1;
                    let (gap, max) = ssr_time_gap(&store, t).expect("écart de temps SSR");
                    assert!(gap <= -max && max == 60.0, "{gap} {max}");
                }
                Err(e) => panic!("époque {k} : {e}"),
            }
        }
        (done, starved, live.skipped, worst)
    }

    /// Sans fil de l'eau, le retard du service passe l'âge maximal des corrections d'horloge SSR
    /// (60 s) : « pas assez de satellites utilisables (0) » sur la plupart des époques, et le
    /// filtre n'avance plus que par à-coups — l'échec de l'essai de bout en bout (365 époques
    /// refusées sur 422). Avec, les époques en retard sont sautées : aucune n'est refusée, et
    /// celles qui sont traitées ont au plus `MAX_LAG_S` de retard.
    #[test]
    fn ppp_temps_reel_service_plus_lent_que_le_flux() {
        let (done, starved, skipped, worst) = slow_live_ppp(false);
        assert!(starved > 60 && worst > 59.0, "{done} {starved} {worst}");
        assert_eq!(skipped, 0);
        let (done, starved, skipped, worst) = slow_live_ppp(true);
        assert_eq!(starved, 0, "{done} {skipped} {worst}");
        assert!(worst <= ppp::MAX_LAG_S + 1e-6, "{worst}");
        // Une époque sur trois (3 s de calcul à 1 Hz), les autres sautées.
        assert!((55..=65).contains(&done), "{done}");
        assert_eq!(done + skipped as usize, 180);
    }

    /// Écart de temps entre observations et corrections SSR : rien à signaler dans la limite
    /// d'âge, écart signé au-delà (positif : corrections périmées).
    #[test]
    fn ecart_de_temps_ssr() {
        use gnss_engine::combine::CombineConfig;
        use gnss_engine::sim::{SimConfig, SimWorld};
        let t = Epoch::from_utc(2026, 11, 10, 13, 22, 30.0);
        let w = SimWorld::new(SimConfig {
            start: Epoch::from_utc(2026, 11, 10, 13, 0, 0.0),
            ..Default::default()
        });
        let mut store = SsrStore::default();
        assert_eq!(ssr_time_gap(&store, t), None);
        for m in w.truth_ssr_messages(t, &CombineConfig::default(), 1) {
            store.ingest(&m, t + 0.2);
        }
        assert_eq!(ssr_time_gap(&store, t + 59.0), None);
        assert_eq!(ssr_time_gap(&store, t - 59.0), None);
        // À la limite : l'instant d'émission (réception − 70 ms environ) est déjà hors d'âge.
        assert_eq!(ssr_time_gap(&store, t - 60.0), Some((-60.0, 60.0)));
        assert_eq!(ssr_time_gap(&store, t + 75.0), Some((75.0, 60.0)));
        assert_eq!(ssr_time_gap(&store, t - 75.0), Some((-75.0, 60.0)));
    }

    /// Un calcul long mené par `heavy` ne retient pas l'exécuteur : avec un seul fil, une autre
    /// tâche continue d'avancer pendant le calcul. Fait sur place, il la bloquait jusqu'à sa fin
    /// (une tâche PPP qui écrit en base de données n'avançait plus que derrière les lignes de base).
    #[tokio::test(flavor = "multi_thread", worker_threads = 1)]
    async fn calcul_lourd_hors_de_l_executeur() {
        use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
        let busy = Arc::new(AtomicBool::new(false));
        let ticks = Arc::new(AtomicU32::new(0));
        let (b, n) = (busy.clone(), ticks.clone());
        let ticker = tokio::spawn(async move {
            loop {
                tokio::time::sleep(Duration::from_millis(5)).await;
                if b.load(Ordering::SeqCst) {
                    n.fetch_add(1, Ordering::SeqCst);
                }
            }
        });
        let b = busy.clone();
        tokio::spawn(async move {
            heavy(|| {
                b.store(true, Ordering::SeqCst);
                std::thread::sleep(Duration::from_millis(400));
                b.store(false, Ordering::SeqCst);
            })
        })
        .await
        .unwrap();
        ticker.abort();
        let n = ticks.load(Ordering::SeqCst);
        assert!(n >= 5, "{n} réveils de l'autre tâche pendant le calcul");
    }

    /// `convert` : le rapport signal sur bruit des MSM7 sort en observable `S` (dB-Hz) pour les
    /// signaux qui en ont un, et seulement pour eux ; code et phase comme avant, pas de Doppler.
    #[test]
    fn convert_ecrit_le_rapport_signal_sur_bruit() {
        use gnss_engine::obs::{encode_msm7, EpochObs, ObsSignal, SatObs};
        use gnss_engine::sat::{Sat, Signal};
        // Époque proche de maintenant : `convert` lève la semaine GPS avec l'horloge.
        let t = Epoch::from_unix_utc((now_unix_ms() / 1000) as f64);
        let sig = |band, attr, cnr| ObsSignal {
            sig: Signal::new(band, attr),
            code: Some(21_000_000.0 + band as f64),
            phase: Some(110_000_000.0),
            doppler: Some(-1200.0),
            cnr,
            lock_ms: Some(10_000),
            slip: false,
            half_cycle: false,
        };
        let epoch = EpochObs {
            t,
            station_id: 54,
            sats: vec![
                SatObs {
                    sat: Sat::new(Sys::Gps, 7),
                    glo_channel: None,
                    signals: vec![sig(1, 'C', Some(45.25)), sig(2, 'W', None)],
                },
                SatObs {
                    sat: Sat::new(Sys::Galileo, 11),
                    glo_channel: None,
                    signals: vec![sig(1, 'C', Some(38.5)), sig(5, 'Q', Some(41.0))],
                },
            ],
        };
        let types = convert_obs_types(std::slice::from_ref(&epoch));
        assert_eq!(types[&Sys::Gps], ["C1C", "C2W", "L1C", "L2W", "S1C"]);
        assert_eq!(
            types[&Sys::Galileo],
            ["C1C", "C5Q", "L1C", "L5Q", "S1C", "S5Q"]
        );
        // De bout en bout : MSM7 tramés → fichier → `convert` → RINEX relu.
        let dir = tempfile::tempdir().unwrap();
        let rtcm = dir.path().join("flux.rtcm");
        let obs = dir.path().join("flux.obs");
        let bytes: Vec<u8> = encode_msm7(&epoch, 54)
            .iter()
            .flat_map(|p| gnss_codec::frame::encode_frame(p))
            .collect();
        std::fs::write(&rtcm, bytes).unwrap();
        convert(&args(&[
            "--rtcm",
            rtcm.to_str().unwrap(),
            "--obs",
            obs.to_str().unwrap(),
            "--marker",
            "STN",
        ]))
        .unwrap();
        let text = std::fs::read_to_string(&obs).unwrap();
        assert!(text.contains("SIGNAL STRENGTH UNIT"), "{text}");
        assert!(!text.contains(" D1C"), "{text}");
        let back = parse_rinex_obs(&text).unwrap();
        assert_eq!(back.header.obs_types[&Sys::Gps], types[&Sys::Gps]);
        let cnr = |sys, prn, band, attr| {
            back.epochs[0]
                .sat(Sat::new(sys, prn))
                .and_then(|so| so.signal(Signal::new(band, attr)))
                .and_then(|x| x.cnr)
        };
        assert_eq!(cnr(Sys::Gps, 7, 1, 'C'), Some(45.25));
        assert_eq!(cnr(Sys::Gps, 7, 2, 'W'), None);
        assert_eq!(cnr(Sys::Galileo, 11, 1, 'C'), Some(38.5));
        assert_eq!(cnr(Sys::Galileo, 11, 5, 'Q'), Some(41.0));
    }

    /// Fichier BLQ : station trouvée, station absente (aucune surcharge, signalée), fichier
    /// illisible (erreur, pas de panique).
    #[test]
    fn surcharge_oceanique_station_presente_ou_absente() {
        let dir = tempfile::tempdir().unwrap();
        let f = dir.path().join("site.blq");
        let mut texte = String::from("$$ essai\n  ONSA\n");
        for l in 0..6 {
            let x = if l < 3 { " .00100" } else { "   10.0" };
            texte.push_str(&x.repeat(11));
            texte.push('\n');
        }
        texte.push_str("  CASSE\n .001 .002\n");
        std::fs::write(&f, texte).unwrap();
        let chemin = f.to_str().unwrap();
        let (o, info) = ocean_loading(chemin, "onsa").unwrap();
        assert_eq!(o.unwrap().station, "ONSA");
        assert_eq!(info["applied"], true);
        assert_eq!(info["rejected_blocks"], 1);
        let (o, info) = ocean_loading(chemin, "BRST").unwrap();
        assert!(o.is_none());
        assert_eq!(info["applied"], false);
        assert_eq!(info["stations_in_file"], 1);
        assert!(ocean_loading(dir.path().join("absent.blq").to_str().unwrap(), "ONSA").is_err());
    }

    /// Radôme non calibré : la calibration sans radôme est prise et le repli est dit, dans la
    /// note d'une liaison RTK comme dans le message des commandes sur fichiers.
    #[test]
    fn repli_sans_radome_signale() {
        let mut atx = Antex::default();
        let nom = "LEIAR25.R4      NONE";
        atx.receivers.insert(
            (nom.into(), String::new()),
            gnss_engine::models::AntennaModel {
                name: nom.into(),
                ..Default::default()
            },
        );
        let (m, how) = receiver_calibration(&atx, "LEIAR25.R4      LEIT", "", "antenne").unwrap();
        assert_eq!((m.name.as_str(), how), (nom, AntennaMatch::NoRadome));
        let (_, how) = receiver_calibration(&atx, "LEIAR25.R4 NONE", "", "antenne").unwrap();
        assert_eq!(how, AntennaMatch::Exact);
        assert!(receiver_calibration(&atx, "TRM57971.00 NONE", "", "antenne").is_none());
        let note = no_radome_note("antenne du rover", "LEIAR25.R4      LEIT", nom);
        assert!(
            note.starts_with("antenne du rover « LEIAR25.R4 LEIT » : radôme absent de l'ANTEX")
                && note.contains("« LEIAR25.R4 NONE »"),
            "{note}"
        );
        // Note d'une liaison RTK.
        let n = Some("LEIAR25.R4 LEIT");
        assert_eq!(
            rtk_antenna_note("SIM1", n, Some(AntennaMatch::Exact), true),
            "SIM1 LEIAR25.R4 LEIT corrigée"
        );
        let repli = rtk_antenna_note("SIM1", n, Some(AntennaMatch::NoRadome), true);
        assert!(
            repli.starts_with("SIM1 LEIAR25.R4 LEIT corrigée (calibration sans radôme"),
            "{repli}"
        );
        let seule = rtk_antenna_note("SIM1", n, Some(AntennaMatch::NoRadome), false);
        assert!(
            seule.contains("connue (calibration sans radôme") && seule.contains("non appliquée"),
            "{seule}"
        );
        assert_eq!(
            rtk_antenna_note("SIM1", n, None, false),
            "SIM1 LEIAR25.R4 LEIT absente de l'ANTEX"
        );
        assert_eq!(
            rtk_antenna_note("SIM1", None, None, false),
            "SIM1 inconnue (pas de 1033)"
        );
    }

    /// `ppk` : deux entrées possibles (RTCM ou RINEX), jamais mélangées ; les options du banc
    /// « lignes de base réelles » ne valent qu'en RINEX, qui demande des éphémérides.
    #[test]
    fn options_de_ppk() {
        let p = parse_ppk_args(&args(&[
            "--base", "b.rtcm", "--rover", "r.rtcm", "--q", "0",
        ]))
        .unwrap();
        assert_eq!(p.base.as_deref(), Some("b.rtcm"));
        assert_eq!(p.q, Some(0.0));
        assert!(p.base_obs.is_none() && p.nav.is_empty());
        let p = parse_ppk_args(&args(&[
            "--base-obs",
            "b.obs",
            "--rover-obs",
            "r.obs",
            "--nav",
            "brdc.rnx",
            "--atx",
            "igs20.atx",
            "--base-pos",
            "4627851.8,119640.1,4372993.6",
            "--systems",
            "E",
            "--elev",
            "15",
            "--start",
            "1461888000",
            "--end",
            "1461895200",
        ]))
        .unwrap();
        assert_eq!(p.rover_obs.as_deref(), Some("r.obs"));
        assert_eq!(p.nav, ["brdc.rnx"]);
        assert_eq!(p.base_pos, Some([4627851.8, 119640.1, 4372993.6]));
        assert_eq!((p.start, p.end), (Some(1461888000.0), Some(1461895200.0)));
        assert_eq!(p.systems.as_deref(), Some("E"));
        for mauvais in [
            // RTCM et RINEX mélangés ; RINEX sans éphémérides ; un seul des deux fichiers RINEX ;
            // option du banc avec des RTCM ; rien du tout ; position incomplète.
            &["--base", "b.rtcm", "--rover-obs", "r.obs", "--nav", "n"][..],
            &["--base-obs", "b.obs", "--rover-obs", "r.obs"][..],
            &["--base-obs", "b.obs", "--nav", "n"][..],
            &["--base", "b.rtcm", "--rover", "r.rtcm", "--systems", "G"][..],
            &[][..],
            &["--base", "b.rtcm", "--rover", "r.rtcm", "--base-pos", "1,2"][..],
        ] {
            assert!(parse_ppk_args(&args(mauvais)).is_err(), "{mauvais:?}");
        }
    }
}
