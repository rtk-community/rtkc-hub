//! Point moyenné et contrôle de sa qualité : les époques reçues pendant la mesure, ramenées au
//! sol par la hauteur d'instrument, avec des règles dites à l'avance (fixe seulement, nombre
//! d'époques, dispersion, âge des corrections). Un point refusé l'est avec ses raisons ; aucune
//! règle n'est appliquée en silence. Mêmes colonnes que le relevé de points existant
//! (`Survey.kt`, `rover-app.js`).

use serde::{Deserialize, Serialize};

/// Une époque, telle que la position du rover la donne (`fix` de `/api/v1/position`).
#[derive(Debug, Clone, Deserialize, Serialize, PartialEq)]
pub struct Epoque {
    pub lat: f64,
    pub lon: f64,
    /// Hauteur ellipsoïdale de l'antenne (m).
    #[serde(default)]
    pub h: Option<f64>,
    /// `fixed`, `float`, `dgnss`, `autonomous`…
    pub qualite: String,
    #[serde(default)]
    pub sigma_lat: Option<f64>,
    #[serde(default)]
    pub sigma_lon: Option<f64>,
    #[serde(default)]
    pub sigma_h: Option<f64>,
    /// Âge des corrections (s).
    #[serde(default)]
    pub age: Option<f64>,
    #[serde(default)]
    pub satellites: Option<u32>,
}

/// Règles d'acceptation d'un point.
#[derive(Debug, Clone, Deserialize, Serialize, PartialEq)]
#[serde(default)]
pub struct Regles {
    /// N'utiliser que les époques en RTK fixe (les autres sont écartées et comptées).
    pub fixe_seulement: bool,
    /// Nombre minimal d'époques retenues.
    pub epoques_min: usize,
    /// Écart type horizontal maximal des époques retenues (m) ; `None` : pas de limite.
    pub dispersion_max_m: Option<f64>,
    /// Âge maximal des corrections (s) ; `None` : pas de limite.
    pub age_max_s: Option<f64>,
}

impl Default for Regles {
    fn default() -> Self {
        Regles {
            fixe_seulement: true,
            epoques_min: 5,
            dispersion_max_m: Some(0.03),
            age_max_s: Some(10.0),
        }
    }
}

/// Point moyenné (position du sol : hauteur d'instrument retirée).
#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct Moyenne {
    pub lat: f64,
    pub lon: f64,
    pub h: Option<f64>,
    pub hauteur_instrument: f64,
    /// Époques reçues, retenues.
    pub epoques_recues: usize,
    pub epoques: usize,
    /// Part des époques reçues en RTK fixe (0 à 1).
    pub part_fixe: f64,
    /// Pire qualité parmi les époques retenues.
    pub qualite: String,
    /// Écarts types des époques retenues (m), est, nord, haut.
    pub ecart_e: Option<f64>,
    pub ecart_n: Option<f64>,
    pub ecart_u: Option<f64>,
    /// Précisions annoncées par le récepteur (GST), moyennes (m).
    pub sigma_h: Option<f64>,
    pub sigma_v: Option<f64>,
    pub age_max_s: Option<f64>,
    pub satellites: Option<f64>,
    /// Raisons du refus ; vide si le point est accepté.
    pub refus: Vec<String>,
}

fn rang(q: &str) -> u8 {
    match q {
        "fixed" => 5,
        "float" => 4,
        "dgnss" => 3,
        "autonomous" => 2,
        _ => 1,
    }
}

fn ecart_type(v: &[f64]) -> Option<f64> {
    (v.len() >= 2).then(|| (v.iter().map(|x| x * x).sum::<f64>() / (v.len() - 1) as f64).sqrt())
}

fn cm(v: f64) -> String {
    format!("{:.1} cm", v * 100.0).replace('.', ",")
}

/// Moyenne des époques selon les règles ; `None` sans aucune époque.
pub fn moyenne(ep: &[Epoque], hi: f64, r: &Regles) -> Option<Moyenne> {
    if ep.is_empty() {
        return None;
    }
    let fixes = ep.iter().filter(|e| e.qualite == "fixed").count();
    let kept: Vec<&Epoque> = if r.fixe_seulement {
        ep.iter().filter(|e| e.qualite == "fixed").collect()
    } else {
        ep.iter().collect()
    };
    let mut refus = Vec::new();
    // Sans époque retenue, la moyenne porte sur toutes (pour dire où l'on est), et le point est
    // refusé.
    let base: Vec<&Epoque> = if kept.is_empty() {
        ep.iter().collect()
    } else {
        kept.clone()
    };
    let n = base.len() as f64;
    let lat = base.iter().map(|e| e.lat).sum::<f64>() / n;
    let lon = base.iter().map(|e| e.lon).sum::<f64>() / n;
    let hs: Vec<f64> = base.iter().filter_map(|e| e.h).collect();
    let h = (!hs.is_empty()).then(|| hs.iter().sum::<f64>() / hs.len() as f64);
    let rad = std::f64::consts::PI / 180.0;
    let rayon = crate::geodesie::A;
    let ee: Vec<f64> = base
        .iter()
        .map(|e| (e.lon - lon) * rad * rayon * (lat * rad).cos())
        .collect();
    let nn: Vec<f64> = base.iter().map(|e| (e.lat - lat) * rad * rayon).collect();
    let uu: Vec<f64> = h.map_or(Vec::new(), |m| hs.iter().map(|x| x - m).collect());
    let (ecart_e, ecart_n, ecart_u) = (ecart_type(&ee), ecart_type(&nn), ecart_type(&uu));
    let gst: Vec<f64> = base
        .iter()
        .filter_map(|e| Some(e.sigma_lat?.hypot(e.sigma_lon?)))
        .collect();
    let gstv: Vec<f64> = base.iter().filter_map(|e| e.sigma_h).collect();
    let moy = |v: &[f64]| (!v.is_empty()).then(|| v.iter().sum::<f64>() / v.len() as f64);
    let ages: Vec<f64> = base.iter().filter_map(|e| e.age).collect();
    let age_max = ages.iter().cloned().reduce(f64::max);
    let sats: Vec<f64> = base
        .iter()
        .filter_map(|e| e.satellites.map(f64::from))
        .collect();
    let qualite = base
        .iter()
        .min_by_key(|e| rang(&e.qualite))
        .map(|e| e.qualite.clone())
        .unwrap_or_default();

    if kept.is_empty() {
        refus.push(format!(
            "aucune époque en RTK fixe sur {} (qualité : {})",
            ep.len(),
            qualite
        ));
    } else if kept.len() < r.epoques_min {
        refus.push(format!(
            "trop peu d'époques{} : {} sur {} demandées",
            if r.fixe_seulement { " fixes" } else { "" },
            kept.len(),
            r.epoques_min
        ));
    }
    if let (Some(max), Some(e), Some(nv)) = (r.dispersion_max_m, ecart_e, ecart_n) {
        let d = e.hypot(nv);
        if d > max {
            refus.push(format!("dispersion {} au-delà de {}", cm(d), cm(max)));
        }
    }
    if let (Some(max), Some(a)) = (r.age_max_s, age_max) {
        if a > max {
            refus.push(format!(
                "corrections vieilles de {a:.0} s (au plus {max:.0} s)"
            ));
        }
    }
    Some(Moyenne {
        lat,
        lon,
        h: h.map(|x| x - hi),
        hauteur_instrument: hi,
        epoques_recues: ep.len(),
        epoques: base.len(),
        part_fixe: fixes as f64 / ep.len() as f64,
        qualite,
        ecart_e,
        ecart_n,
        ecart_u,
        sigma_h: moy(&gst),
        sigma_v: moy(&gstv),
        age_max_s: age_max,
        satellites: moy(&sats),
        refus,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ep(lat: f64, lon: f64, h: f64, q: &str, age: f64) -> Epoque {
        Epoque {
            lat,
            lon,
            h: Some(h),
            qualite: q.into(),
            sigma_lat: Some(0.006),
            sigma_lon: Some(0.008),
            sigma_h: Some(0.015),
            age: Some(age),
            satellites: Some(24),
        }
    }

    #[test]
    fn point_fixe_accepte_et_ramene_au_sol() {
        let d = 1e-8; // ≈ 1,1 mm en latitude
        let v: Vec<Epoque> = (0..10)
            .map(|i| {
                ep(
                    46.5 + d * (i % 3) as f64,
                    3.0,
                    300.0 + 0.001 * i as f64,
                    "fixed",
                    1.0,
                )
            })
            .collect();
        let m = moyenne(&v, 1.80, &Regles::default()).unwrap();
        assert!(m.refus.is_empty(), "{:?}", m.refus);
        assert_eq!(
            (m.epoques, m.part_fixe, m.qualite.as_str()),
            (10, 1.0, "fixed")
        );
        assert!((m.h.unwrap() - (300.0045 - 1.80)).abs() < 1e-9);
        assert!(
            (m.sigma_h.unwrap() - 0.01).abs() < 1e-12,
            "GST : 6 et 8 mm → 1 cm"
        );
        assert!(m.ecart_n.unwrap() < 0.002 && m.ecart_e.unwrap() == 0.0);
    }

    #[test]
    fn refus_dits_avec_leurs_raisons() {
        // Flottant seulement : aucune époque fixe.
        let v = vec![ep(46.5, 3.0, 300.0, "float", 1.0); 8];
        let m = moyenne(&v, 0.0, &Regles::default()).unwrap();
        assert_eq!(m.refus.len(), 1);
        assert!(
            m.refus[0].contains("aucune époque en RTK fixe sur 8"),
            "{:?}",
            m.refus
        );
        // Trois fixes sur huit : trop peu ; les flottantes sont écartées, pas moyennées.
        let mut v = vec![ep(46.5, 3.0, 300.0, "fixed", 1.0); 3];
        v.extend(vec![ep(46.6, 3.0, 300.0, "float", 1.0); 5]);
        let m = moyenne(&v, 0.0, &Regles::default()).unwrap();
        assert_eq!(m.epoques, 3);
        assert_eq!(m.lat, 46.5);
        assert!(m.refus[0].contains("3 sur 5"), "{:?}", m.refus);
        // Dispersion de 10 cm et corrections vieilles de 15 s.
        let v: Vec<Epoque> = (0..6)
            .map(|i| {
                ep(
                    46.5 + if i % 2 == 0 { 1e-6 } else { -1e-6 },
                    3.0,
                    300.0,
                    "fixed",
                    15.0,
                )
            })
            .collect();
        let m = moyenne(&v, 0.0, &Regles::default()).unwrap();
        assert_eq!(m.refus.len(), 2, "{:?}", m.refus);
        assert!(
            m.refus[0].starts_with("dispersion 12,2 cm"),
            "{:?}",
            m.refus
        );
        assert!(m.refus[1].contains("15 s"));
        // Sans règle : accepté tel quel.
        let r = Regles {
            fixe_seulement: false,
            epoques_min: 1,
            dispersion_max_m: None,
            age_max_s: None,
        };
        assert!(moyenne(&v, 0.0, &r).unwrap().refus.is_empty());
        assert!(moyenne(&[], 0.0, &r).is_none());
    }
}
