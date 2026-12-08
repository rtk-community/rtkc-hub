//! Oracle Rust du hub C (`mh-auth`, puis QR code et adresse otpauth de `mfa`, courriel de lettre) : lit des commandes sur l'entrée standard, une par ligne, et répond
//! avec le VRAI code du hub (`rtkc_hub::auth`, `api::station::parse_token`,
//! `api::password::token_hash`). Le programme C `mh-auth-cli` parle exactement le même protocole ;
//! `tools/compare.py` envoie les mêmes lignes aux deux et compare les réponses octet par octet.
//!
//! Arguments en hexadécimal (aucun souci d'espaces ni d'octets nuls). Une entrée qui n'est pas de
//! l'UTF-8 valide ne peut pas atteindre ces fonctions dans le hub (ce sont des `&str`) : réponse `skip`.

use rtkc_hub::api::{password, station};
use rtkc_hub::auth::{self, Role};
use rtkc_hub::mfa;
use rtkc_hub::rovers;
use rtkc_hub::updates;
use std::io::{BufRead, Write};
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr};

fn unhex(s: &str) -> Option<Vec<u8>> {
    if !s.len().is_multiple_of(2) {
        return None;
    }
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(s.get(i..i + 2)?, 16).ok())
        .collect()
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn text(s: &str) -> Option<String> {
    String::from_utf8(unhex(s)?).ok()
}

fn role(s: &str) -> Option<Role> {
    Role::parse(s)
}

fn answer(line: &str) -> String {
    let f: Vec<&str> = line.split(' ').collect();
    let arg = |i: usize| f.get(i).copied().unwrap_or("");
    match arg(0) {
        "verify" => match (text(arg(1)), text(arg(2))) {
            (Some(pw), Some(h)) => u8::from(auth::verify_password(&pw, &h)).to_string(),
            _ => "skip".into(),
        },
        "hash" => match text(arg(1)) {
            Some(pw) => auth::hash_password(&pw).unwrap_or_else(|e| format!("err {e}")),
            None => "skip".into(),
        },
        "check" => match (text(arg(1)), text(arg(2))) {
            (Some(secret), Some(tok)) => match auth::check_token(&secret, &tok) {
                Some(c) => format!(
                    "ok {} {} {} {} {}",
                    c.sub,
                    hex(c.name.as_bytes()),
                    c.role.as_str(),
                    c.exp,
                    c.gen.map(|g| g.to_string()).unwrap_or_else(|| "-".into())
                ),
                None => "none".into(),
            },
            _ => "skip".into(),
        },
        "issue" => {
            let (Some(secret), Ok(id), Some(name), Some(r), Ok(ttl)) = (
                text(arg(1)),
                arg(2).parse::<i64>(),
                text(arg(3)),
                role(arg(4)),
                arg(5).parse::<i64>(),
            ) else {
                return "skip".into();
            };
            let res = match arg(6) {
                "-" => auth::issue_token(&secret, id, &name, r, ttl),
                g => match g.parse::<i64>() {
                    Ok(g) => auth::issue_session_token(&secret, id, &name, r, ttl, g),
                    Err(_) => return "skip".into(),
                },
            };
            res.unwrap_or_else(|e| format!("err {e}"))
        }
        "role" => match text(arg(1)) {
            Some(s) => Role::parse(&s).map_or("none", |r| r.as_str()).to_string(),
            None => "skip".into(),
        },
        "priv" => match unhex(arg(1)) {
            Some(b) if b.len() == 4 => {
                let a: [u8; 4] = [b[0], b[1], b[2], b[3]];
                u8::from(auth::is_private_ip(IpAddr::V4(Ipv4Addr::from(a)))).to_string()
            }
            Some(b) if b.len() == 16 => {
                let mut a = [0u8; 16];
                a.copy_from_slice(&b);
                u8::from(auth::is_private_ip(IpAddr::V6(Ipv6Addr::from(a)))).to_string()
            }
            _ => "skip".into(),
        },
        "st1" => match text(arg(1)) {
            Some(t) => match station::parse_token(&t) {
                Some((id, secret)) => format!("ok {id} {secret}"),
                None => "none".into(),
            },
            None => "skip".into(),
        },
        "thash" => match text(arg(1)) {
            Some(t) => password::token_hash(&t),
            None => "skip".into(),
        },
        "rand" => match arg(1).parse::<usize>() {
            Ok(n) if n <= 4096 => auth::random_token(n),
            _ => "skip".into(),
        },
        // QR code SVG de la double authentification (mfa::qr_svg, crate qrcode).
        "qr" => match text(arg(1)) {
            Some(t) => match mfa::qr_svg(&t) {
                Ok(svg) => hex(svg.as_bytes()),
                Err(_) => "err".into(),
            },
            None => "skip".into(),
        },
        // Adresse otpauth:// (mfa::otpauth_uri) : émetteur, compte, secret (hexadécimal).
        "otpauth" => match (text(arg(1)), text(arg(2)), unhex(arg(3))) {
            (Some(i), Some(a), Some(sec)) => hex(mfa::otpauth_uri(&i, &a, &sec).as_bytes()),
            _ => "skip".into(),
        },
        // Courriel de alerts::send_mail (lettre) : expéditeur, destinataire, sujet, corps, date
        // (secondes Unix ; posée à la place de celle de l'horloge, même position d'en-tête).
        "mail" => match (text(arg(1)), text(arg(2)), text(arg(3)), text(arg(4)), arg(5).parse::<u64>()) {
            (Some(f), Some(t), Some(su), Some(b), Ok(secs)) => mail(&f, &t, &su, &b, secs),
            _ => "skip".into(),
        },
        // Relecture puis écriture d'un JSON comme les réponses du hub (serde_json::Value).
        "json" => match text(arg(1)) {
            Some(t) => match serde_json::from_str::<serde_json::Value>(&t) {
                Ok(v) => hex(v.to_string().as_bytes()),
                Err(_) => "err".into(),
            },
            None => "skip".into(),
        },
        // Fonctions pures de castercfg (fichiers du caster).
        "authsecret" => match (text(arg(2)), text(arg(3)), text(arg(4))) {
            (Some(k), Some(u), Some(c)) => {
                hex(rtkc_hub::castercfg::auth_secret(arg(1) == "1", &k, &u, &c).as_bytes())
            }
            _ => "skip".into(),
        },
        "strline" => match (text(arg(1)), text(arg(2)), text(arg(3)), text(arg(4)), arg(5).parse::<f64>(), arg(6).parse::<f64>()) {
            (Some(m), Some(i), Some(n), Some(c), Ok(la), Ok(lo)) => {
                hex(rtkc_hub::castercfg::str_line(&m, &i, &n, &c, la, lo).as_bytes())
            }
            _ => "skip".into(),
        },
        "markssr" => match text(arg(1)) {
            Some(l) => hex(rtkc_hub::castercfg::mark_ssr(&l).as_bytes()),
            None => "skip".into(),
        },
        "marknonear" => match text(arg(1)) {
            Some(l) => hex(rtkc_hub::castercfg::mark_no_near(&l).as_bytes()),
            None => "skip".into(),
        },
        // Bases mises de côté par le service VRS (VRS_BASES_ECARTEES) : marque « no-near ».
        "setaside" => match (text(arg(1)), text(arg(2))) {
            (Some(t), Some(l)) => hex(
                rtkc_hub::castercfg::mark_set_aside(&t, &rtkc_hub::castercfg::parse_set_aside(&l))
                    .as_bytes(),
            ),
            _ => "skip".into(),
        },
        "prefix" => match text(arg(1)) {
            Some(p) => match rtkc_hub::castercfg::normalize_prefix(&p) {
                Some(x) => hex(x.as_bytes()),
                None => "none".into(),
            },
            None => "skip".into(),
        },
        "mountpoint" => match text(arg(1)) {
            Some(m) => u8::from(rtkc_hub::castercfg::valid_mountpoint(&m)).to_string(),
            None => "skip".into(),
        },
        // Évaluation des rovers (rovers.rs) : piste gardée d'une ligne à l'autre.
        c if c.starts_with("rv") => rovers_cmd(&f),
        // Étape 3c (dates, versions, plan, signature) : arms rangés dans rovers_cmd.
        "chrono" | "verok" | "assign" | "sign" => rovers_cmd(&f),
        // Rapports d'erreur (reports.rs) : expurgation, empreinte ; uuid.
        "scrub" => match text(arg(1)) {
            Some(t) => hex(rtkc_hub::reports::scrub(&t).as_bytes()),
            None => "skip".into(),
        },
        "scrubctx" => match text(arg(1)).and_then(|t| serde_json::from_str::<serde_json::Value>(&t).ok()) {
            Some(v) => hex(rtkc_hub::reports::scrub_context(&v, 0).to_string().as_bytes()),
            None => "skip".into(),
        },
        "fp" => match (text(arg(1)), text(arg(2)), text(arg(3)), text(arg(4))) {
            (Some(o), Some(s), Some(c), Some(m)) => rtkc_hub::reports::fingerprint(&o, &s, &c, &m),
            _ => "skip".into(),
        },
        "uuid" => match text(arg(1)) {
            Some(t) => match uuid::Uuid::parse_str(&t) {
                Ok(u) => format!("ok {u}"),
                Err(e) => format!("err {}", hex(e.to_string().as_bytes())),
            },
            None => "skip".into(),
        },
        // Étape 3d : surveillance automatique (watch::diagnose, Evidence) et agent réseau
        // (fleet::correlate, describe).
        "diag" => match text(arg(1)).and_then(|t| serde_json::from_str::<serde_json::Value>(&t).ok()) {
            Some(v) => diag_cmd(&v),
            None => "skip".into(),
        },
        "fleet" => match text(arg(1)).and_then(|t| serde_json::from_str::<serde_json::Value>(&t).ok()) {
            Some(v) => fleet_cmd(&v),
            None => "skip".into(),
        },
        _ => "skip".into(),
    }
}

fn diag_cmd(v: &serde_json::Value) -> String {
    use rtkc_hub::watch::{diagnose, Evidence, WatchConfig};
    let e = &v["e"];
    let of = |k: &str| e[k].as_f64();
    let ev = Evidence {
        ppp_n: e["ppp_n"].as_i64().unwrap_or(0),
        ppp_dh_med: of("ppp_dh_med"),
        ppp_du_med: of("ppp_du_med"),
        ppp_off_ratio: of("ppp_off_ratio"),
        ppp_dh_prev: of("ppp_dh_prev"),
        pos_source: e["pos_source"].as_str().unwrap_or("").to_string(),
        pos1005_dev_m: of("pos1005_dev_m"),
        reconnects_1h: e["reconnects_1h"].as_i64().unwrap_or(0),
        latency_ms: of("latency_ms"),
        latency_ms_24h: of("latency_ms_24h"),
        crc_ratio: of("crc_ratio"),
        epoch_gap_ratio: of("epoch_gap_ratio"),
        sats: of("sats"),
        sats_24h: of("sats_24h"),
        silent_s: of("silent_s"),
        state: e["state"].as_str().unwrap_or("").to_string(),
        origin: e["origin"].as_str().unwrap_or("").to_string(),
    };
    let Ok(c) = serde_json::from_value::<WatchConfig>(v["c"].clone()) else {
        return "skip".into();
    };
    let d = diagnose(&ev, &c, v["s"].as_f64().unwrap_or(0.0));
    format!(
        "{} {} {} {}",
        d.verdict.as_str(),
        serde_json::to_string(&d.confidence).unwrap_or_default(),
        hex(d.summary.as_bytes()),
        hex(serde_json::to_value(&ev).unwrap_or_default().to_string().as_bytes())
    )
}

fn fleet_cmd(v: &serde_json::Value) -> String {
    let empty = Vec::new();
    let w: Vec<(String, String, serde_json::Value)> = v["w"]
        .as_array()
        .unwrap_or(&empty)
        .iter()
        .map(|x| (x[0].as_str().unwrap_or("").to_string(), x[1].as_str().unwrap_or("").to_string(), x[2].clone()))
        .collect();
    let s: Vec<(String, serde_json::Value, Option<horodate::Horodate>)> = v["s"]
        .as_array()
        .unwrap_or(&empty)
        .iter()
        .map(|x| (x[0].as_str().unwrap_or("").to_string(), x[1].clone(), None))
        .collect();
    let (events, per) = rtkc_hub::fleet::correlate(&w, &s);
    let out = serde_json::json!({"events": events, "stations": per});
    hex(out.to_string().as_bytes())
}

thread_local! {
    static TRACK: std::cell::RefCell<rovers::Track> = std::cell::RefCell::new(rovers::Track::new(0));
}

fn fbits(v: f64) -> String {
    format!("{:016x}", v.to_bits())
}

fn ofb(v: Option<f64>) -> String {
    v.map(fbits).unwrap_or_else(|| "-".into())
}

fn oi<T: std::fmt::Display>(v: Option<T>) -> String {
    v.map(|x| x.to_string()).unwrap_or_else(|| "-".into())
}

fn pf(s: &str) -> Option<Option<f64>> {
    if s == "-" {
        return Some(None);
    }
    Some(Some(f64::from_bits(u64::from_str_radix(s, 16).ok()?)))
}

fn hint(s: &str) -> Option<rovers::Class> {
    use rovers::Class::*;
    Some(match s {
        "agricole" => Agricole,
        "drone" => Drone,
        _ => return None,
    })
}

fn rovers_cmd(f: &[&str]) -> String {
    use rovers::Track;
    let arg = |i: usize| f.get(i).copied().unwrap_or("");
    let i = |k: usize| arg(k).parse::<i64>().ok();
    match arg(0) {
        "rvnew" => match i(1) {
            Some(s) => {
                TRACK.with(|t| *t.borrow_mut() = Track::new(s));
                "ok".into()
            }
            None => "skip".into(),
        },
        "rvcount" => match (i(1), i(2), i(3)) {
            (Some(n), Some(c), Some(b)) => {
                TRACK.with(|t| t.borrow_mut().counts(n, c, b));
                "ok".into()
            }
            _ => "skip".into(),
        },
        "rvpush" => {
            let (Some(t), Some(Some(lat)), Some(Some(lon)), Some(alt), Some(q), Some(hdop), Some(diff), Some(utc)) = (
                i(1),
                pf(arg(2)),
                pf(arg(3)),
                pf(arg(4)),
                arg(5).parse::<i32>().ok(),
                pf(arg(7)),
                pf(arg(8)),
                pf(arg(9)),
            ) else {
                return "skip".into();
            };
            let nsats = if arg(6) == "-" { None } else { match arg(6).parse::<i32>() { Ok(n) => Some(n), Err(_) => return "skip".into() } };
            let s = rovers::Sample { t_ms: t, lat, lon, alt, quality: q, nsats, hdop, diff_age: diff, utc_s: utc };
            ofb(TRACK.with(|tr| tr.borrow_mut().push(s)))
        }
        "rvclass" => match i(1) {
            Some(n) => {
                let (c, conf) = TRACK.with(|t| t.borrow_mut().classify(n, hint(arg(2))));
                format!("{} {}", c.as_str(), fbits(conf))
            }
            None => "skip".into(),
        },
        "rvstate" => TRACK.with(|t| {
            let t = t.borrow();
            let m = t.motion();
            let (nj, vmax) = t.recent_jumps();
            let (ok, bad, span) = t.window_counts();
            let maxv = t.class_seconds.iter().filter(|(c, _)| **c != rovers::Class::Inconnu).map(|(_, v)| *v).fold(None, |a: Option<f64>, v| Some(a.map_or(v, |x| if v.total_cmp(&x).is_gt() { v } else { x })));
            let ties = maxv.map_or(0, |mx| t.class_seconds.iter().filter(|(c, v)| **c != rovers::Class::Inconnu && v.total_cmp(&mx).is_eq()).count());
            let dom = if ties > 1 { "tie".to_string() } else { t.dominant().as_str().to_string() };
            let mut cs: Vec<String> = t.class_seconds.iter().map(|(c, v)| format!("{}={}", c.as_str(), fbits(*v))).collect();
            cs.sort();
            let last = t.last();
            format!(
                "{} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} | {} {} {} {} {} {} {} {} {} {} | {} {} {} | {} | {} {} {} {} {} {} {} {} {}",
                t.gga_count, t.gga_bad, oi(t.first_gga_ms), oi(t.first_fix_ms),
                fbits(t.time_fix_s), fbits(t.time_float_s), fbits(t.time_dgnss_s), fbits(t.time_single_s),
                t.fix_losses, fbits(t.travelled_m), ofb(t.alt_min), ofb(t.alt_max), t.jumps, nj, fbits(vmax),
                ofb(t.current_speed()), ofb(t.ttff_s()), ok, bad, fbits(span), t.samples.len(),
                m.samples, fbits(m.span_s), fbits(m.spread_m), ofb(m.speed_median_ms), ofb(m.speed_p90_ms),
                ofb(m.vertical_p90_ms), ofb(m.alt_range_m), m.u_turns, m.frozen_utc, m.identical_positions,
                t.class.as_str(), fbits(t.confidence), dom, cs.join(","),
                oi(last.map(|l| l.t_ms)), ofb(last.map(|l| l.lat)), ofb(last.map(|l| l.lon)), ofb(last.and_then(|l| l.alt)),
                oi(last.map(|l| l.quality)), oi(last.and_then(|l| l.nsats)), ofb(last.and_then(|l| l.hdop)),
                ofb(last.and_then(|l| l.diff_age)), ofb(last.and_then(|l| l.utc_s))
            )
        }),
        "rvflags" => {
            let (Some(n), Some(d), Ok(mx)) = (i(1), pf(arg(3)), arg(4).parse::<f64>()) else {
                return "skip".into();
            };
            let ctx = rovers::SessionContext { now_ms: n, source_virtual: arg(2) == "1", distance_km: d, max_distance_km: mx };
            let fl = TRACK.with(|t| rovers::session_flags(&t.borrow(), &ctx));
            let v: Vec<String> = fl
                .iter()
                .map(|f| format!("{},{},{},{}", f.code, f.level, hex(f.message.as_bytes()), hex(f.details.to_string().as_bytes())))
                .collect();
            if v.is_empty() { "none".into() } else { v.join(";") }
        }
        "rvsoft" => {
            let ua = if arg(1) == "-" { None } else { match text(arg(1)) { Some(t) => Some(t), None => return "skip".into() } };
            let (l, h) = rovers::software(ua.as_deref());
            format!("{} {}", hex(l.as_bytes()), h.map_or("-", |c| c.as_str()))
        }
        "rvutc" => match text(arg(1)) {
            Some(t) => {
                if t.len() >= 6 && t.is_char_boundary(6) && (!t.is_char_boundary(2) || !t.is_char_boundary(4)) {
                    return "panic".into();
                }
                ofb(rovers::parse_utc(&t))
            }
            None => "skip".into(),
        },
        // Étape 3c : dates (horodate, formats de chrono) lues et écrites par serde, mises à jour des stations.
        "chrono" => match text(arg(1)) {
            Some(t) => chrono_line(&t),
            None => "skip".into(),
        },
        "verok" => match text(arg(1)) {
            Some(t) => u8::from(updates::version_ok(&t)).to_string(),
            None => "skip".into(),
        },
        "assign" => match (text(arg(1)), text(arg(2)), arg(3).parse::<u64>()) {
            (Some(plan), Some(mps), Ok(salt)) => assign_line(&plan, &mps, salt),
            _ => "skip".into(),
        },
        "sign" => match (unhex(arg(1)), text(arg(2))) {
            (Some(seed), Some(m)) if seed.len() == 32 => sign_line(&seed, &m),
            _ => "skip".into(),
        },
        _ => "skip".into(),
    }
}

fn ser(d: &horodate::Horodate) -> String {
    serde_json::to_string(d).unwrap_or_default()
}

fn chrono_line(t: &str) -> String {
    match serde_json::from_value::<horodate::Horodate>(serde_json::Value::String(t.into())) {
        Ok(d) => format!(
            "ok {} {} {} {}",
            hex(ser(&d).as_bytes()),
            hex(d.to_rfc3339_secs().as_bytes()),
            hex(d.format("%d/%m %H:%M").as_bytes()),
            d.timestamp()
        ),
        Err(e) => format!("err {}", hex(e.to_string().as_bytes())),
    }
}

fn assign_line(plan: &str, mps: &str, salt: u64) -> String {
    let p: updates::Plan = match serde_json::from_str(plan) {
        Ok(p) => p,
        Err(e) => return format!("plan {}", hex(e.to_string().as_bytes())),
    };
    let list: Vec<String> = if mps.is_empty() { vec![] } else { mps.split('\n').map(str::to_string).collect() };
    // Horodate + Duration panique au-delà de la plage de chrono : signalé, comme une panique.
    match std::panic::catch_unwind(|| updates::assign(&p, &list, salt)) {
        Ok(Ok(slots)) => {
            let mut out = format!("ok {}", slots.len());
            for s in slots {
                out.push_str(&format!(" {}:{}:{}:{}", hex(s.mountpoint.as_bytes()), s.batch,
                                      hex(ser(&s.not_before).as_bytes()), hex(ser(&s.not_after).as_bytes())));
            }
            out
        }
        Ok(Err(e)) => format!("err {}", hex(e.as_bytes())),
        Err(_) => "panic".into(),
    }
}

fn sign_line(seed: &[u8], manifest: &str) -> String {
    use ring::signature::{Ed25519KeyPair, KeyPair};
    let Ok(v) = serde_json::from_str::<serde_json::Value>(manifest) else {
        return "skip".into();
    };
    let Ok(kp) = Ed25519KeyPair::from_seed_unchecked(seed) else {
        return "skip".into();
    };
    // PKCS#8 v2 de ring écrit dans un dossier jetable, relu par updates::signing_key (le vrai code).
    let mut pk = vec![0x30, 0x51, 0x02, 0x01, 0x01, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20];
    pk.extend_from_slice(seed);
    pk.extend_from_slice(&[0x81, 0x21, 0x00]);
    pk.extend_from_slice(kp.public_key().as_ref());
    let dir = std::env::temp_dir().join(format!("hubc3c-oracle-{}", std::process::id()));
    let _ = std::fs::create_dir_all(&dir);
    if std::fs::write(dir.join("signing.key"), &pk).is_err() {
        return "skip".into();
    }
    let r = match updates::signing_key(&dir) {
        Ok(k) => format!("{} {}", hex(updates::sign(&k, &v).as_bytes()), hex(updates::public_key_string(&k).as_bytes())),
        Err(_) => "keyerr".into(),
    };
    let _ = std::fs::remove_dir_all(&dir);
    r
}

fn mail(from: &str, to: &str, subject: &str, body: &str, secs: u64) -> String {
    use lettre::message::{header, Mailbox, Message};
    let Ok(from) = from.parse::<Mailbox>() else {
        return "errfrom".into();
    };
    let Ok(to) = to.parse::<Mailbox>() else {
        return "errto".into();
    };
    let Ok(mut m) = Message::builder()
        .from(from)
        .to(to)
        .subject(subject)
        .body(body.to_string())
    else {
        return "errbuild".into();
    };
    m.headers_mut()
        .set(header::Date::new(std::time::UNIX_EPOCH + std::time::Duration::from_secs(secs)));
    let env = m.envelope();
    let f = env.from().map(|a| a.to_string()).unwrap_or_default();
    let t = env.to().first().map(|a| a.to_string()).unwrap_or_default();
    format!("ok {} {} {}", hex(f.as_bytes()), hex(t.as_bytes()), hex(&m.formatted()))
}

fn main() {
    let stdin = std::io::stdin();
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        let _ = writeln!(out, "{}", answer(line.trim_end_matches('\r')));
        if std::env::var_os("ORACLE_FLUSH").is_some() {
            let _ = out.flush();
        }
    }
    let _ = out.flush();
}
