//! Relevé de terrain de **Rover de RTK Community** (module « façon SW Maps », libre ; audit et plan :
//! `docs/rover/audit-sw-maps.md`, `docs/rover/releve.md`).
//!
//! Tout le calcul est ici, en Rust, essayé sur l'ordinateur ; l'application Android n'en fait que
//! l'affichage, par le pont JNI (`rover-android`, appel JSON [`api::call`]).
//!
//! - [`geodesie`] : Lambert-93 et coniques conformes CC42 à CC50 (RGF93), conformes à PROJ ;
//! - [`geoide`] : altitudes NGF-IGN69 (RAF20) et NGF-IGN78 (RAC23), grilles de l'IGN embarquées ;
//! - [`implantation`] : guidage vers un point, le long d'une ligne, gisement entre deux points,
//!   intersection de deux droites ;
//! - [`repere`] : ITRF2020 → RGF93 v2b (EPSG 10586, comparé à PROJ), centre de phase (ARP + PCO),
//!   contrôle sur un point connu ;
//! - [`moyenne`] : point moyenné et règles de qualité dites (fixe seulement, époques, dispersion,
//!   âge des corrections) ;
//! - `couches` : projet GeoPackage, couches avec attributs, exports GeoJSON et CSV (fonction
//!   `couches`, par défaut) ;
//! - [`api`] : opérations JSON pour l'application.
//!
//! Repère : les positions RTK sont dans le repère de la base. Le hub l'écrit déjà
//! (`reference_frame`, contrat R3). RGF93 v2b va droit à Lambert et au NGF. ITRF2020 passe
//! d'abord par [`repere`]. [`position_fr`] suppose que ce passage est déjà fait.

pub mod api;
#[cfg(feature = "couches")]
pub mod couches;
pub mod geodesie;
pub mod geoide;
pub mod implantation;
pub mod moyenne;
pub mod repere;

use geodesie::Projection;
use serde_json::{json, Value};

/// Repère supposé des positions RTK (celui des bases).
pub const REPERE: &str = "RGF93 v2b";

fn r(v: f64, d: i32) -> f64 {
    let m = 10f64.powi(d);
    (v * m).round() / m
}

/// Coordonnées françaises d'une position (RGF93 v2b) : Lambert-93, CC conseillée, altitude NGF.
/// Bloc `fr` de la position du rover ; `null` hors de la France métropolitaine.
pub fn position_fr(lat: f64, lon: f64, h_ell: Option<f64>) -> Value {
    if !(41.0..=51.6).contains(&lat) || !(-6.0..=10.0).contains(&lon) {
        return Value::Null;
    }
    let l93 = Projection::Lambert93.forward(lat, lon);
    let cc = Projection::cc_for(lat);
    let pc = cc.forward(lat, lon);
    let ngf = geoide::altitude_ngf(lat, lon, h_ell);
    json!({
        "repere": REPERE,
        "lambert93": { "e": r(l93.e, 3), "n": r(l93.n, 3) },
        "cc": { "zone": cc.name(), "epsg": cc.epsg(), "e": r(pc.e, 3), "n": r(pc.n, 3) },
        "altitude": ngf.map(|a| json!({
            "h": a.h.map(|h| r(h, 3)),
            "n": r(a.n, 4),
            "grille": a.grille,
            "systeme": a.systeme,
        })),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bloc_francais_de_la_position() {
        // Paris (référence PROJ des essais de `geodesie` et `geoide`).
        let v = position_fr(48.8566, 2.3522, Some(100.0));
        assert_eq!(v["repere"], REPERE);
        assert_eq!(v["lambert93"]["e"], 652469.023);
        assert_eq!(v["lambert93"]["n"], 6862035.259);
        assert_eq!(v["cc"]["zone"], "CC49");
        assert_eq!(v["cc"]["epsg"], 3949);
        assert_eq!(v["altitude"]["grille"], "RAF20");
        assert_eq!(v["altitude"]["h"], 56.208);
        // Sans hauteur ellipsoïdale : l'ondulation seule.
        assert!(position_fr(48.8566, 2.3522, None)["altitude"]["h"].is_null());
        // Hors de France : rien.
        assert!(position_fr(40.4, -3.7, Some(700.0)).is_null());
    }
}
