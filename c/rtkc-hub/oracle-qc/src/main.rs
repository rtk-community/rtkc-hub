//! Oracle Rust du contrôle qualité du hub C : une commande par ligne sur l'entrée standard, une
//! réponse par ligne, avec le VRAI code du hub (`rtkc_hub::qc`). L'outil C `mh-qc-cli`
//! parle le même protocole ; `tools/compare_qc.py` envoie les mêmes lignes aux deux.
//!
//! Commandes (textes en hexadécimal, « - » pour vide ou absent) :
//!   flux MOUNT REF EVENEMENTS
//!       Analyzer::new(MOUNT, REF « x,y,z » ou « - »), puis les événements dans l'ordre :
//!       « p:ms:octets » (push), « w:ms:fenetre_s » (close_window), « r:x/y/z|- »
//!       (set_reference). Réponse : « fenetres JSON,JSON… trames N,N… »
//!       (serde_json::to_string de chaque QcWindow ; nombre de trames rendues par chaque push).
//!   banc JSON
//!       compare_bench sur [[mountpoint, score|null, sats, position|null, récepteur|null], …]
//!       (position : StationPosition sérialisée par serde) ; réponse : le JSON du résultat.
//!   ciel PARTAGE STATION0 STATION1 EVENEMENTS
//!       deux SkyAnalyzer (0 et 1), avec un magasin d'éphémérides commun si PARTAGE vaut « 1 » ;
//!       événements « pK:ms:octets », « wK:ms » (close_window : json!(sats) et
//!       to_value(&suite) comme gnss_qc les écrit), « sK:x/y/z|- » (set_station). Réponse :
//!       « fenetres SATS/SUITE,… » (hexadécimal).
//!   doublons AGE JSON
//!       DuplicateWatch::observe pour chaque [mp, at_ms, groupe|null, [[sat, {sig: cnr}], …]] ;
//!       réponse : un verdict par observation (« distinct », « pending », « cleared »,
//!       « duplicate:AUTRE:COMMUNS:EGAUX »).
//!   eph EVENEMENTS
//!       EphStore : « p:ms:octets » (octets passés par un Framer, chaque trame poussée : identité
//!       « TYPE/SYS/PRN/ISSUE » ou « n »), « d:ms » (due : trames rendues, en hexadécimal,
//!       séparées par « . »). Réponse : résultats séparés par « ; », puis
//!       « | len received published duplicates résumé » (résumé « G=1/R=2 » ou « - »).
//!   arch DOSSIER MOUNT EVENEMENTS
//!       Archiver::new (« none » si None) puis push « secondes:octets » ; réponse
//!       « bytes errors » puis « avert HEX » (avertissements, un par ligne).
//!   purge DOSSIER JOURS SECONDES
//!       purge(dossier, jours, Horodate::from_timestamp(s, 0)) ; « N » ou « panique ».
//!   reglages JSON
//!       service_probe::Settings::from_lookup sur {variable: valeur} ; réponse : les champs, ou
//!       « erreur HEX ».
//!   chemin JSON
//!       route(cfg, via_public, s) et public_host(cfg) ; JSON {caster_host, caster_port, public_url,
//!       public_caster_host, public_caster_port, via_public, env}.
//!   gga LAT LON ALT SECONDES
//!   collecte REGLAGES EVENEMENTS
//!       Collector : « p:écoulé:maintenant:octets », « e » (enough), « f:connexion:durée:maintenant:
//!       erreur » (finish, Measurement en JSON).
//!   classe JSON
//!       classify(m, s) sur {m: Measurement, env} ; réponse : le Verdict en JSON.
//!   hyst REGLAGES OUVERTE ETATS
//!       Hysteresis::resumed(OUVERTE) puis observe pour chaque état (o, g, d).
//!   alerte JSON
//!       alert_key et alert_message.
//!   mesure JSON
//!       measure(route, mountpoint, gga, s) sur un caster (127.0.0.1) : Measurement en JSON.
//!   vbs JSON
//!       fenêtre d'une sonde VBS (Analyzer sur des morceaux), puis ce qu'écrit store_probe
//!       (nearest_known_base du hub ; la décision « < 50 m » est recopiée de bin/gnss_qc.rs).
//!   compresse DOSSIER SECONDES NANOS
//!       compress_closed ; « N OCTETS » ou « panique », puis « avert HEX ».

use gnss_codec::geo::Ecef;
use gnss_codec::station::StationPosition;
use rtkc_hub::qc::{compare_bench, Analyzer, BenchInput};
use rtkc_hub::sky::{DupVerdict, DuplicateWatch, SatSnap, SharedNav, SkyAnalyzer};
use std::io::{BufRead, Write};

fn unhex(s: &str) -> Option<Vec<u8>> {
    if s == "-" {
        return Some(Vec::new());
    }
    if !s.len().is_multiple_of(2) {
        return None;
    }
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(s.get(i..i + 2)?, 16).ok())
        .collect()
}

fn hex(b: &[u8]) -> String {
    if b.is_empty() {
        return "-".into();
    }
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn ecef(s: &str) -> Option<Option<Ecef>> {
    if s == "-" {
        return Some(None);
    }
    let v: Vec<f64> = s.split([',', '/']).map(|x| x.parse().ok()).collect::<Option<_>>()?;
    Some(Some(Ecef { x: *v.first()?, y: *v.get(1)?, z: *v.get(2)? }))
}

fn flux(a: &[&str]) -> Option<String> {
    let mp = String::from_utf8(unhex(a.first()?)?).ok()?;
    let mut an = Analyzer::new(&mp, ecef(a.get(1)?)?);
    let mut fen = Vec::new();
    let mut trames = Vec::new();
    if *a.get(2)? != "-" {
        for ev in a.get(2)?.split(',') {
            let mut it = ev.splitn(3, ':');
            match (it.next()?, it.next()?, it.next()) {
                ("p", ms, Some(b)) => trames.push(an.push(&unhex(b)?, ms.parse().ok()?).len().to_string()),
                ("w", ms, Some(s)) => {
                    let w = an.close_window(s.parse().ok()?, ms.parse().ok()?);
                    fen.push(hex(serde_json::to_string(&w).ok()?.as_bytes()));
                }
                ("r", r, None) => an.set_reference(ecef(r)?),
                _ => return None,
            }
        }
    }
    Some(format!(
        "fenetres {} trames {}",
        if fen.is_empty() { "-".into() } else { fen.join(",") },
        if trames.is_empty() { "-".into() } else { trames.join(",") }
    ))
}

fn banc(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let mut m: Vec<BenchInput> = Vec::new();
    for e in v.as_array()? {
        let e = e.as_array()?;
        let pos: Option<StationPosition> = match e.get(3)? {
            serde_json::Value::Null => None,
            p => Some(serde_json::from_value(p.clone()).ok()?),
        };
        m.push((
            e.first()?.as_str()?.to_string(),
            e.get(1)?.as_u64().map(|s| s as u32),
            e.get(2)?.as_u64()? as u32,
            pos,
            e.get(4)?.as_str().map(|s| s.to_string()),
        ));
    }
    Some(hex(serde_json::to_string(&compare_bench(&m)).ok()?.as_bytes()))
}

fn station(s: &str) -> Option<Option<[f64; 3]>> {
    Some(ecef(s)?.map(|e| [e.x, e.y, e.z]))
}

fn ciel(a: &[&str]) -> Option<String> {
    let shared: SharedNav = Default::default();
    let mk = |st: Option<[f64; 3]>| {
        let s = SkyAnalyzer::new(st);
        if *a.first().unwrap_or(&"0") == "1" {
            s.with_shared_nav(shared.clone())
        } else {
            s
        }
    };
    let mut an = [mk(station(a.get(1)?)?), mk(station(a.get(2)?)?)];
    let mut fen = Vec::new();
    if *a.get(3)? != "-" {
        for ev in a.get(3)?.split(',') {
            let mut it = ev.splitn(3, ':');
            let (k, x, y) = (it.next()?, it.next()?, it.next());
            let i: usize = k.get(1..)?.parse().ok()?;
            let s = an.get_mut(i)?;
            match (k.get(..1)?, y) {
                ("p", Some(b)) => s.push(&unhex(b)?, x.parse().ok()?),
                ("w", None) => {
                    let (sats, suite) = s.close_window(x.parse().ok()?);
                    let (sj, uj) = rtkc_hub::sky::to_json(&sats, &suite);
                    fen.push(format!(
                        "{}/{}",
                        hex(serde_json::to_string(&sj).ok()?.as_bytes()),
                        hex(serde_json::to_string(&uj).ok()?.as_bytes())
                    ));
                }
                ("s", None) => s.set_station(station(x)?),
                _ => return None,
            }
        }
    }
    Some(format!("fenetres {}", if fen.is_empty() { "-".into() } else { fen.join(",") }))
}

fn doublons(a: &[&str]) -> Option<String> {
    let age: i64 = a.first()?.parse().ok()?;
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.get(1)?)?).ok()?;
    let mut w = DuplicateWatch::default();
    let mut out = Vec::new();
    for o in v.as_array()? {
        let o = o.as_array()?;
        let mut sats = Vec::new();
        for s in o.get(3)?.as_array()? {
            let s = s.as_array()?;
            let name = s.first()?.as_str()?.to_string();
            let cnr = s
                .get(1)?
                .as_object()?
                .iter()
                .map(|(k, v)| Some((k.clone(), v.as_f64()?)))
                .collect::<Option<_>>()?;
            sats.push(SatSnap { sys: name.get(..1)?.to_string(), sat: name, az: None, el: None, cnr, n: 60, slips: 0 });
        }
        let r = w.observe(o.first()?.as_str()?, o.get(1)?.as_i64()?, &sats, age, o.get(2)?.as_str());
        out.push(match r {
            DupVerdict::Distinct => "distinct".to_string(),
            DupVerdict::Pending => "pending".to_string(),
            DupVerdict::Cleared => "cleared".to_string(),
            DupVerdict::Duplicate { other, common, equal } => format!("duplicate:{}:{common}:{equal}", hex(other.as_bytes())),
        });
    }
    Some(if out.is_empty() { "-".into() } else { out.join(",") })
}

// ------------------------------------------------------------------ lot C

/// Avertissements recueillis (tracing::warn! du hub, message seul).
static AVERT: std::sync::Mutex<Vec<u8>> = std::sync::Mutex::new(Vec::new());

struct Recueil;
impl std::io::Write for Recueil {
    fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
        AVERT.lock().unwrap().extend_from_slice(b);
        Ok(b.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

fn avert() -> String {
    let v = std::mem::take(&mut *AVERT.lock().unwrap());
    format!("avert {}", hex(&v))
}

fn eph(a: &[&str]) -> Option<String> {
    use rtkc_hub::ephstream::EphStore;
    let mut s = EphStore::new();
    let mut fr = gnss_codec::Framer::new();
    let mut res = Vec::new();
    if *a.first()? != "-" {
        for e in a.first()?.split(',') {
            let mut it = e.split(':');
            match it.next()? {
                "p" => {
                    let ms: i64 = it.next()?.parse().ok()?;
                    fr.push(&unhex(it.next()?)?);
                    let mut v = Vec::new();
                    while let Some(f) = fr.next_frame() {
                        v.push(match s.push(&f, ms) {
                            Some(id) => format!("{}/{}/{}/{}", id.msg_type, id.sys, id.prn, id.issue),
                            None => "n".into(),
                        });
                    }
                    res.push(if v.is_empty() { "-".into() } else { v.join(".") });
                }
                "d" => {
                    let ms: i64 = it.next()?.parse().ok()?;
                    let v: Vec<String> = s.due(ms).iter().map(|r| hex(r)).collect();
                    res.push(if v.is_empty() { "-".into() } else { v.join(".") });
                }
                _ => return None,
            }
        }
    }
    let sum: Vec<String> = s.summary().iter().map(|(k, v)| format!("{k}={v}")).collect();
    Some(format!(
        "{} | {} {} {} {} {}",
        if res.is_empty() { "-".into() } else { res.join(";") },
        s.len(),
        s.received,
        s.published,
        s.duplicates,
        if sum.is_empty() { "-".into() } else { sum.join("/") }
    ))
}

fn dossier(h: &str) -> Option<std::path::PathBuf> {
    use std::os::unix::ffi::OsStringExt;
    Some(std::path::PathBuf::from(std::ffi::OsString::from_vec(unhex(h)?)))
}

fn arch(a: &[&str]) -> Option<String> {
    let dir = dossier(a.first()?)?;
    let mp = String::from_utf8(unhex(a.get(1)?)?).ok()?;
    let Some(mut ar) = rtkc_hub::archive::Archiver::new(&dir, &mp) else {
        return Some("none".into());
    };
    if *a.get(2)? != "-" {
        for e in a.get(2)?.split(',') {
            let (t, d) = e.split_once(':')?;
            let t = horodate::Horodate::from_timestamp(t.parse().ok()?, 0)?;
            ar.push(&unhex(d)?, t);
        }
    }
    Some(format!("{} {} {}", ar.bytes, ar.errors, avert()))
}

fn purge(a: &[&str]) -> Option<String> {
    let dir = dossier(a.first()?)?;
    let days: i64 = a.get(1)?.parse().ok()?;
    let now = horodate::Horodate::from_timestamp(a.get(2)?.parse().ok()?, 0)?;
    Some(
        match std::panic::catch_unwind(|| rtkc_hub::archive::purge(&dir, days, now)) {
            Ok(n) => n.to_string(),
            Err(_) => "panique".into(),
        },
    )
}

fn compresse(a: &[&str]) -> Option<String> {
    let dir = dossier(a.first()?)?;
    let now = horodate::Horodate::from_timestamp(a.get(1)?.parse().ok()?, a.get(2)?.parse().ok()?)?;
    let r = match std::panic::catch_unwind(|| rtkc_hub::archive::compress_closed(&dir, now)) {
        Ok((n, s)) => format!("{n} {s}"),
        Err(_) => "panique".into(),
    };
    Some(format!("{r} {}", avert()))
}

// ------------------------------------------------------------------ lot D

use rtkc_hub::service_probe as sp;

fn env_of(v: &serde_json::Value) -> std::collections::HashMap<String, String> {
    v.as_object()
        .map(|o| {
            o.iter()
                .filter_map(|(k, v)| v.as_str().map(|s| (k.clone(), s.to_string())))
                .collect()
        })
        .unwrap_or_default()
}

fn reglages_of(v: &serde_json::Value) -> Result<sp::Settings, String> {
    let env = env_of(v);
    sp::Settings::from_lookup(|k| env.get(k).cloned()).map_err(|e| e.to_string())
}

fn reglages(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    Some(match reglages_of(&v) {
        Ok(s) => format!(
            "{} {} {} {} {:?} {} {:?} {} {} {:?} {} {}",
            s.connect_timeout.as_millis(),
            s.measure.as_millis(),
            s.enough_epochs,
            s.first_frame_warn_ms,
            s.latency_warn_ms,
            s.min_sats,
            s.crc_ratio_warn,
            s.raise_after,
            s.resolve_after,
            s.tls,
            s.user.as_deref().map(|u| hex(u.as_bytes())).unwrap_or("-".into()),
            s.password.as_deref().map(|u| hex(u.as_bytes())).unwrap_or("-".into()),
        ),
        Err(e) => format!("erreur {}", hex(e.as_bytes())),
    })
}

static CONFIG: std::sync::OnceLock<rtkc_hub::config::Config> = std::sync::OnceLock::new();

fn config(v: &serde_json::Value) -> rtkc_hub::config::Config {
    let mut cfg = CONFIG
        .get_or_init(|| {
            for (k, val) in [
                ("JWT_SECRET", "0123456789abcdef0123456789abcdef"),
                ("DATABASE_URL", "postgres://x:y@127.0.0.1/none"),
                ("MAPI_PASSWORD", "x"),
            ] {
                std::env::set_var(k, val);
            }
            rtkc_hub::config::Config::from_env().expect("config")
        })
        .clone();
    let s = |k: &str| v.get(k).and_then(|x| x.as_str()).map(str::to_string);
    cfg.caster_host = s("caster_host").unwrap_or_default();
    cfg.caster_port = v.get("caster_port").and_then(|x| x.as_u64()).unwrap_or(2101) as u16;
    cfg.public_url = s("public_url");
    cfg.public_caster_host = s("public_caster_host");
    cfg.public_caster_port = v.get("public_caster_port").and_then(|x| x.as_u64()).map(|p| p as u16);
    cfg
}

fn route_text(r: &sp::Route) -> String {
    let e = &r.endpoint;
    format!(
        "{} {} {} {} {} {} {} {}",
        r.public,
        hex(e.host.as_bytes()),
        e.port,
        e.tls,
        e.user.as_deref().map(|u| hex(u.as_bytes())).unwrap_or("-".into()),
        e.password.as_deref().map(|u| hex(u.as_bytes())).unwrap_or("-".into()),
        e.agent.as_deref().map(|u| hex(u.as_bytes())).unwrap_or("-".into()),
        hex(r.label().as_bytes())
    )
}

fn chemin(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let cfg = config(&v);
    let s = match reglages_of(v.get("env")?) {
        Ok(s) => s,
        Err(e) => return Some(format!("erreur {}", hex(e.as_bytes()))),
    };
    let via = v.get("via_public")?.as_bool()?;
    let r = sp::route(&cfg, via, &s);
    Some(format!(
        "{} | {}",
        sp::public_host(&cfg).map(|h| hex(h.as_bytes())).unwrap_or("-".into()),
        route_text(&r)
    ))
}

fn gga(a: &[&str]) -> Option<String> {
    let lat: f64 = a.first()?.parse().ok()?;
    let lon: f64 = a.get(1)?.parse().ok()?;
    let alt: f64 = a.get(2)?.parse().ok()?;
    let t = horodate::Horodate::from_timestamp(a.get(3)?.parse().ok()?, 0)?;
    Some(hex(sp::gga(lat, lon, alt, t).as_bytes()))
}

fn collecte(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let s = reglages_of(&v).ok()?;
    let mut c = Some(sp::Collector::new("NEAR"));
    let mut out = Vec::new();
    for e in a.get(1)?.split(',') {
        let f: Vec<&str> = e.split(':').collect();
        match *f.first()? {
            "p" => c.as_mut()?.push(&unhex(f.get(3)?)?, f.get(1)?.parse().ok()?, f.get(2)?.parse().ok()?),
            "e" => out.push(if c.as_ref()?.enough(&s) { "1".to_string() } else { "0".to_string() }),
            "f" => {
                let err = match *f.get(4)? {
                    "-" => None,
                    h => Some(String::from_utf8(unhex(h)?).ok()?),
                };
                let m = c.take()?.finish(f.get(1)?.parse().ok()?, f.get(2)?.parse().ok()?, f.get(3)?.parse().ok()?, err);
                out.push(hex(serde_json::to_string(&m).ok()?.as_bytes()));
            }
            _ => return None,
        }
    }
    Some(out.join(","))
}

fn measurement_of(v: &serde_json::Value) -> Option<sp::Measurement> {
    let u32o = |k: &str| v.get(k).and_then(|x| x.as_u64()).map(|x| x as u32);
    let f64o = |k: &str| v.get(k).and_then(|x| x.as_f64());
    Some(sp::Measurement {
        connect_ms: u32o("connect_ms"),
        first_frame_ms: u32o("first_frame_ms"),
        frames: u32o("frames")?,
        bytes: v.get("bytes")?.as_u64()?,
        crc_errors: u32o("crc_errors")?,
        epochs: u32o("epochs")?,
        latency_ms_avg: f64o("latency_ms_avg"),
        latency_ms_max: f64o("latency_ms_max"),
        sats: v
            .get("sats")?
            .as_object()?
            .iter()
            .map(|(k, n)| (k.clone(), n.as_u64().unwrap_or(0) as u32))
            .collect(),
        has_1005: v.get("has_1005")?.as_bool()?,
        station_id: v.get("station_id").and_then(|x| x.as_i64()).map(|x| x as i32),
        position: v.get("position").and_then(|p| {
            let a = p.as_array()?;
            Some([a.first()?.as_f64()?, a.get(1)?.as_f64()?, a.get(2)?.as_f64()?])
        }),
        duration_ms: u32o("duration_ms")?,
        error: v.get("error").and_then(|x| x.as_str()).map(str::to_string),
    })
}

fn classe(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let s = reglages_of(v.get("env")?).ok()?;
    let m = measurement_of(v.get("m")?)?;
    Some(hex(serde_json::to_string(&sp::classify(&m, &s)).ok()?.as_bytes()))
}

fn etat(c: char) -> Option<sp::State> {
    Some(match c {
        'o' => sp::State::Ok,
        'g' => sp::State::Degraded,
        'd' => sp::State::Down,
        _ => return None,
    })
}

fn hyst(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let s = reglages_of(&v).ok()?;
    let mut h = sp::Hysteresis::resumed(*a.get(1)? == "1");
    let mut out = Vec::new();
    for c in a.get(2)?.chars() {
        out.push(match h.observe(etat(c)?, &s) {
            sp::AlertAction::None => "n".to_string(),
            sp::AlertAction::Raise(st) => format!("r{}", st.as_str()),
            sp::AlertAction::Escalate => "e".to_string(),
            sp::AlertAction::Resolve => "s".to_string(),
        });
    }
    Some(out.join(","))
}

fn route_of(v: &serde_json::Value) -> Option<sp::Route> {
    let mut ep = ntrip::Endpoint::new(v.get("host")?.as_str()?, v.get("port")?.as_u64()? as u16);
    if v.get("tls")?.as_bool()? {
        ep = ep.with_tls(None);
    }
    if let Some(pw) = v.get("password").and_then(|x| x.as_str()) {
        ep = ep.with_auth(v.get("user").and_then(|x| x.as_str()).unwrap_or(""), pw);
    }
    Some(sp::Route { endpoint: ep.internal(), public: v.get("public")?.as_bool()? })
}

fn alerte(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let st = etat(v.get("state")?.as_str()?.chars().next()?)?;
    let reasons: Vec<String> = v
        .get("reasons")?
        .as_array()?
        .iter()
        .filter_map(|x| x.as_str().map(str::to_string))
        .collect();
    let verdict = sp::Verdict { state: st, reasons };
    let r = route_of(v.get("route")?)?;
    let msg = sp::alert_message(st, v.get("mountpoint")?.as_str()?, &verdict, &r, v.get("via_public")?.as_bool()?);
    Some(format!(
        "{} {}",
        hex(sp::alert_key(v.get("name")?.as_str()?).as_bytes()),
        hex(msg.as_bytes())
    ))
}

fn mesure(a: &[&str]) -> Option<String> {
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let s = reglages_of(v.get("env")?).ok()?;
    let r = route_of(v.get("route")?)?;
    let mp = v.get("mountpoint")?.as_str()?.to_string();
    let g = v.get("gga").and_then(|x| x.as_str()).map(str::to_string);
    let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().ok()?;
    let m = rt.block_on(sp::measure(&r.endpoint, &mp, g.as_deref(), &s));
    Some(hex(serde_json::to_string(&m).ok()?.as_bytes()))
}

fn vbs(a: &[&str]) -> Option<String> {
    use gnss_codec::geo::Ecef;
    use serde_json::json;
    let v: serde_json::Value = serde_json::from_slice(&unhex(a.first()?)?).ok()?;
    let mut an = Analyzer::new("VBS", None);
    for e in v.get("chunks")?.as_array()? {
        let e = e.as_array()?;
        an.push(&unhex(e.get(1)?.as_str()?)?, e.first()?.as_i64()?);
    }
    let w = an.close_window(10, v.get("now")?.as_i64()?);
    let (plat, plon) = (v.get("lat")?.as_f64()?, v.get("lon")?.as_f64()?);
    let bases: Vec<(String, f64, f64, f64)> = v
        .get("bases")?
        .as_array()?
        .iter()
        .filter_map(|b| {
            let b = b.as_array()?;
            Some((b.first()?.as_str()?.to_string(), b.get(1)?.as_f64()?, b.get(2)?.as_f64()?, b.get(3)?.as_f64()?))
        })
        .collect();
    // --- recopié de bin/gnss_qc.rs (store_probe) ---
    let (mut kind, mut served_by, mut station_id, mut pll, mut pdist) =
        (None::<&str>, None::<String>, None::<i32>, None::<(f64, f64)>, None);
    if w.frames == 0 {
        kind = Some("down");
    } else if let Some(pos) = w.position {
        station_id = Some(pos.station_id as i32);
        let llh = gnss_codec::geo::ecef_to_llh(Ecef { x: pos.x, y: pos.y, z: pos.z });
        pll = Some((llh.lat, llh.lon));
        pdist = Some(gnss_codec::geo::haversine_km(llh.lat, llh.lon, plat, plon));
        match rtkc_hub::vbs::nearest_known_base(Ecef { x: pos.x, y: pos.y, z: pos.z }, &bases) {
            Some((mp, km)) if km < 0.05 => {
                kind = Some("passthrough");
                served_by = Some(mp);
            }
            _ => kind = Some("synthesised"),
        }
    }
    let detail = json!({"sats": w.sats, "bands": w.bands, "latency_ms": w.latency_ms_avg, "msg": w.msg_counts, "score": w.score_detail});
    let name = v.get("probe")?.as_str()?;
    let event = json!({ "type": "vbs_probe", "probe": name, "score": w.score, "kind": kind, "served_by": served_by,
                "station_id": station_id, "frames": w.frames });
    let key = format!("vbs:probe:silent:{}", name);
    let msg = format!("sonde VBS {} : aucune donnée reçue sur {}", name, v.get("vbs_mountpoint")?.as_str()?);
    // ---
    let nearest = rtkc_hub::vbs::nearest_known_base(
        Ecef { x: v.get("nx")?.as_f64()?, y: v.get("ny")?.as_f64()?, z: v.get("nz")?.as_f64()? },
        &bases,
    );
    Some(format!(
        "{} {} {} {} {} {} {} {} {} {}",
        kind.unwrap_or("-"),
        served_by.map(|s| hex(s.as_bytes())).unwrap_or("-".into()),
        station_id.map(|s| s.to_string()).unwrap_or("-".into()),
        pll.map(|(a, b)| format!("{a:?}/{b:?}")).unwrap_or("-".into()),
        pdist.map(|d| format!("{d:?}")).unwrap_or("-".into()),
        hex(serde_json::to_string(&detail).ok()?.as_bytes()),
        hex(serde_json::to_string(&event).ok()?.as_bytes()),
        hex(key.as_bytes()),
        hex(msg.as_bytes()),
        nearest.map(|(m, k)| format!("{}/{k:?}", hex(m.as_bytes()))).unwrap_or("-".into()),
    ))
}

fn main() {
    // Avertissements du hub recueillis, message seul ; paniques silencieuses (rendues « panique »).
    tracing_subscriber::fmt()
        .with_writer(|| Recueil)
        .without_time()
        .with_level(false)
        .with_target(false)
        .with_ansi(false)
        .init();
    std::panic::set_hook(Box::new(|_| {}));
    let stdin = std::io::stdin();
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        let a: Vec<&str> = line.split(' ').collect();
        let r = match a.first().copied() {
            Some("flux") => flux(&a[1..]),
            Some("banc") => banc(&a[1..]),
            Some("ciel") => ciel(&a[1..]),
            Some("doublons") => doublons(&a[1..]),
            Some("eph") => eph(&a[1..]),
            Some("arch") => arch(&a[1..]),
            Some("purge") => purge(&a[1..]),
            Some("compresse") => compresse(&a[1..]),
            Some("reglages") => reglages(&a[1..]),
            Some("chemin") => chemin(&a[1..]),
            Some("gga") => gga(&a[1..]),
            Some("collecte") => collecte(&a[1..]),
            Some("classe") => classe(&a[1..]),
            Some("hyst") => hyst(&a[1..]),
            Some("alerte") => alerte(&a[1..]),
            Some("mesure") => mesure(&a[1..]),
            Some("vbs") => vbs(&a[1..]),
            _ => None,
        };
        let _ = writeln!(out, "{}", r.unwrap_or_else(|| "commande illisible".into()));
        let _ = out.flush();
    }
}
