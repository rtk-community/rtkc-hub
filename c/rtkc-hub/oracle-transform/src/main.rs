//! Oracle Rust du relais transformateur du hub C : lit une commande par ligne sur l'entrée
//! standard et répond une ligne, avec le VRAI code du hub (`rtkc_hub::transform`,
//! `rtkc_hub::ppp::frame_of`) et de gnss-codec / gnss-engine. L'outil C `mh-transform-cli`
//! parle le même protocole ; `tools/compare_transform.py` envoie les mêmes lignes aux deux.
//!
//! Commandes (textes en hexadécimal, « - » pour vide ou absent) :
//!   regles JSON
//!       serde_json::from_str::<Value> puis from_value::<Rules> (comme le relais, qui relit le
//!       jsonb), Rules::validate, serde_json::to_value(&rules) :
//!       « err MESSAGE » ou « ok VALIDATION|- VALEUR »
//!   flux JSON REF REPERE GRILLE MORCEAUX
//!       la boucle de bin/gnss_transform.rs (relay puis run) sur des morceaux reçus à des
//!       instants donnés : REF « x,y,z » (ref_x, ref_y, ref_z de la base) ou « - » ; REPERE :
//!       ref_frame de la base ou « - » ; GRILLE : chemin de RTCM_TRANSFO_GEOIDE ou « - » ;
//!       MORCEAUX : « ms:octets,ms:octets… ». Réponse :
//!       « grille ERREUR|- regles ERREUR|- attente|- init ERREUR|- ecart BITS|- sorties
//!         OCTETS;ERREUR,… compteurs P,D,R,T »
//!
//! Le corps de la boucle de `run` (framer.push, apply de chaque trame, transformation_frames)
//! est recopié à l'identique : il est privé au programme gnss_transform.

use gnss_codec::Framer;
use gnss_engine::frames::rtcm::{GrilleGeoide, GrilleReguliere};
use rtkc_hub::transform::{Rules, TransfoBase, Transformer};
use std::io::{BufRead, Write};
use std::sync::Arc;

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

fn hs(s: &str) -> String {
    hex(s.as_bytes())
}

fn text(s: &str) -> Option<String> {
    String::from_utf8(unhex(s)?).ok()
}

fn rules_of(t: &str) -> Result<Rules, String> {
    let v: serde_json::Value = serde_json::from_str(t).map_err(|e| format!("json : {e}"))?;
    serde_json::from_value(v).map_err(|e| e.to_string())
}

fn regles(a: &[&str]) -> Option<String> {
    let t = text(a.first()?)?;
    Some(match rules_of(&t) {
        Err(e) => format!("err {}", hs(&e)),
        Ok(r) => {
            let v = match r.validate() {
                Ok(()) => "-".to_string(),
                Err(e) => hs(&e),
            };
            let canon = serde_json::to_string(&serde_json::to_value(&r).ok()?).ok()?;
            format!("ok {v} {}", hs(&canon))
        }
    })
}

fn flux(a: &[&str]) -> Option<String> {
    let t = text(a.first()?)?;
    let reference: Option<[f64; 3]> = match *a.get(1)? {
        "-" => None,
        s => {
            let v: Vec<f64> = s.split(',').map(|x| x.parse().ok()).collect::<Option<_>>()?;
            Some([*v.first()?, *v.get(1)?, *v.get(2)?])
        }
    };
    let frame = match *a.get(2)? {
        "-" => None,
        s => Some(text(s)?),
    };
    // geoid_grid() : lue une fois, None si illisible.
    let (geoid, gerr): (Option<Arc<dyn GrilleGeoide>>, String) = match *a.get(3)? {
        "-" => (None, "-".into()),
        p => match GrilleReguliere::charger(std::path::Path::new(&text(p)?)) {
            Ok(g) => (Some(Arc::new(g)), "-".into()),
            Err(e) => (None, hs(&e)),
        },
    };
    let mut morceaux: Vec<(i64, Vec<u8>)> = Vec::new();
    if *a.get(4)? != "-" {
        for m in a.get(4)?.split(',') {
            let (ms, b) = m.split_once(':')?;
            morceaux.push((ms.parse().ok()?, unhex(b)?));
        }
    }
    let rules = match rules_of(&t) {
        Ok(r) => r,
        Err(e) => return Some(format!("grille {gerr} regles {} attente - init - ecart - sorties - compteurs 0,0,0,0", hs(&e))),
    };
    let needs_reference = rules.position_from_reference || rules.coordinate_transformation.is_some();
    if needs_reference && reference.is_none() {
        return Some(format!("grille {gerr} regles - attente oui init - ecart - sorties - compteurs 0,0,0,0"));
    }
    let mut tr = Transformer::new(rules, reference);
    if let Some([x, y, z]) = reference {
        let llh = gnss_codec::geo::ecef_to_llh(gnss_codec::geo::Ecef { x, y, z });
        let base = TransfoBase {
            frame: rtkc_hub::ppp::frame_of(frame.as_deref()),
            lat: llh.lat,
            lon: llh.lon,
            geoid: geoid.clone(),
        };
        tr = match tr.with_transformation(&base) {
            Ok(t) => t,
            Err(e) => {
                return Some(format!(
                    "grille {gerr} regles - attente - init {} ecart - sorties - compteurs 0,0,0,0",
                    hs(&e)
                ))
            }
        };
    }
    let ecart = match tr.ecart_grille_m() {
        Some(e) => format!("{:016x}", e.to_bits()),
        None => "-".into(),
    };
    // Corps de la boucle de run().
    let mut framer = Framer::new();
    let mut sorties = Vec::new();
    for (now, b) in &morceaux {
        framer.push(b);
        let mut out = Vec::new();
        for f in framer.drain_frames() {
            if let Some(x) = tr.apply(&f, *now) {
                out.extend_from_slice(&x);
            }
        }
        let err = match tr.transformation_frames(*now) {
            Ok(x) => {
                out.extend_from_slice(&x);
                "-".to_string()
            }
            Err(e) => hs(&e),
        };
        sorties.push(format!("{};{err}", hex(&out)));
    }
    Some(format!(
        "grille {gerr} regles - attente - init - ecart {ecart} sorties {} compteurs {},{},{},{}",
        if sorties.is_empty() { "-".to_string() } else { sorties.join(",") },
        tr.passed,
        tr.dropped,
        tr.rewritten,
        tr.transfo_sent
    ))
}

fn main() {
    let stdin = std::io::stdin();
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        let a: Vec<&str> = line.split(' ').collect();
        let r = match a.first().copied() {
            Some("regles") => regles(&a[1..]),
            Some("flux") => flux(&a[1..]),
            _ => None,
        };
        let _ = writeln!(out, "{}", r.unwrap_or_else(|| "commande illisible".into()));
        let _ = out.flush();
    }
}
