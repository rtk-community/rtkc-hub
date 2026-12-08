//! Règles du relais transformateur : appliquées trame par trame à un flux RTCM.
//!
//! Option `coordinate_transformation` (désactivée par défaut) : le relais ajoute au flux, à
//! intervalle régulier, les messages RTCM de transformation 1021 (repère du réseau → RGF93 v2b),
//! 1026 (Lambert-93 ou CC42-CC50) et, si une grille de géoïde est configurée, 1023 (altitudes
//! NGF). Voir `docs/rtcm-transformation.md`.

use gnss_codec::crs::transfo::{encode_1021, encode_1023, encode_1026, Residuals1023};
use gnss_codec::station::rewrite_1005;
use gnss_codec::{encode_frame, Frame};
use gnss_engine::frames::rtcm::{
    helmert_1021, residus_1023, ConventionRotation, GrilleGeoide, ProjectionFrance, RepereBase,
    Zone, ETENDUE_GRILLE_DEFAUT_DEG, MARGE_ZONE_DEG,
};
use gnss_engine::frames::{decimal_year, RefFrame};
use gnss_engine::time::Epoch;
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};
use std::sync::Arc;

/// Messages de transformation de coordonnées ajoutés au flux relayé.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct CoordinateTransformation {
    /// Intervalle entre deux envois du jeu de messages (s, 5 à 600 ; 30 par défaut).
    #[serde(default = "intervalle_defaut")]
    pub interval_s: u32,
    /// `lambert93` (défaut) ou `cc42` … `cc50`.
    #[serde(default = "projection_defaut")]
    pub projection: String,
    /// Ajoute le 1023 (altitudes NGF) : demande la grille `RTCM_TRANSFO_GEOIDE` côté relais.
    #[serde(default)]
    pub ngf_heights: bool,
    /// Convention des rotations du 1021 : `coordinate_frame` (défaut, celle de la norme) ou
    /// `position_vector` (essai sur un récepteur qui lirait l'autre signe).
    #[serde(default)]
    pub rotation_convention: Option<String>,
    /// DF147 : numéro du jeu de paramètres (0 par défaut).
    #[serde(default)]
    pub system_id: u8,
    /// Largeur totale de la grille du 1023 en degrés, soit 3 pas entre nœuds (0,02 à 0,5 ; 0,02
    /// par défaut, environ 2 km, voir `ETENDUE_GRILLE_DEFAUT_DEG`).
    #[serde(default)]
    pub grid_extent_deg: Option<f64>,
    /// DF151 forcé (0 à 2) pour les essais sur récepteur : le sens des valeurs diffère selon les
    /// sources. Par défaut 0 sans grille, 1 avec la grille du 1023.
    #[serde(default)]
    pub height_indicator: Option<u8>,
    /// Résidus du 1023 = +N au lieu de −N (essai sur un récepteur qui appliquerait le géoïde
    /// avec l'autre signe ; faux par défaut).
    #[serde(default)]
    pub geoid_sign_reversed: bool,
}

/// Grille du géoïde de signe inversé (réglage d'essai `geoid_sign_reversed`).
struct GeoideInverse<'a>(&'a dyn GrilleGeoide);

impl GrilleGeoide for GeoideInverse<'_> {
    fn ondulation(&self, lat: f64, lon: f64) -> Option<f64> {
        self.0.ondulation(lat, lon).map(|n| -n)
    }
}

fn intervalle_defaut() -> u32 {
    30
}

fn projection_defaut() -> String {
    "lambert93".into()
}

impl CoordinateTransformation {
    pub fn validate(&self) -> Result<(), String> {
        if !(5..=600).contains(&self.interval_s) {
            return Err("coordinate_transformation.interval_s : entre 5 et 600 s".into());
        }
        if ProjectionFrance::parse(&self.projection).is_none() {
            return Err("coordinate_transformation.projection : lambert93 ou cc42 … cc50".into());
        }
        self.convention()?;
        if let Some(e) = self.grid_extent_deg {
            if !(0.02..=0.5).contains(&e) {
                return Err("coordinate_transformation.grid_extent_deg : entre 0,02 et 0,5".into());
            }
        }
        if self.height_indicator.is_some_and(|v| v > 2) {
            return Err("coordinate_transformation.height_indicator : 0, 1 ou 2".into());
        }
        Ok(())
    }

    fn convention(&self) -> Result<ConventionRotation, String> {
        match self.rotation_convention.as_deref() {
            None => Ok(ConventionRotation::default()),
            Some(s) => ConventionRotation::parse(s).ok_or_else(|| {
                "coordinate_transformation.rotation_convention : position_vector ou coordinate_frame"
                    .to_string()
            }),
        }
    }
}

/// Ce que le relais sait de la base source pour construire les messages de transformation.
#[derive(Clone)]
pub struct TransfoBase {
    /// Repère des coordonnées de la base (celles du 1005 que reçoit le mobile).
    pub frame: RefFrame,
    /// Latitude et longitude de la base (degrés) : centre de la zone de validité et de la grille.
    pub lat: f64,
    pub lon: f64,
    /// Grille du géoïde (RAF20…) si configurée.
    pub geoid: Option<Arc<dyn GrilleGeoide>>,
}

/// État de l'émission des messages de transformation.
struct Emetteur {
    options: CoordinateTransformation,
    convention: ConventionRotation,
    repere: RepereBase,
    zone: Zone,
    lcc: Vec<u8>,
    hauteurs: Option<Residuals1023>,
    /// Écart crête à crête de −N sur les 16 nœuds du 1023 (m).
    ecart_grille_m: Option<f64>,
    dernier_ms: Option<i64>,
}

impl std::fmt::Debug for Emetteur {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Emetteur")
            .field("options", &self.options)
            .field("dernier_ms", &self.dernier_ms)
            .finish()
    }
}

/// Jour julien modifié d'un instant Unix (ms).
fn mjd(now_ms: i64) -> u16 {
    (now_ms.div_euclid(86_400_000) + 40_587).clamp(0, u16::MAX as i64) as u16
}

/// Règles JSON stockées dans `transform_rules.rules`.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Rules {
    /// Remplace la position des 1005/1006 par cette position ECEF (m).
    #[serde(default)]
    pub rewrite_position: Option<[f64; 3]>,
    /// Remplace la position par la position de référence de la base source (résolue au démarrage).
    #[serde(default)]
    pub position_from_reference: bool,
    /// Ne laisse passer que ces types (vide = tous).
    #[serde(default)]
    pub keep_types: BTreeSet<u16>,
    /// Supprime ces types.
    #[serde(default)]
    pub drop_types: BTreeSet<u16>,
    /// Intervalle minimal entre deux messages d'un type (s), ex. {"1033": 30}.
    #[serde(default)]
    pub min_interval_s: BTreeMap<u16, u32>,
    /// Ajoute les messages RTCM de transformation (désactivé si absent).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub coordinate_transformation: Option<CoordinateTransformation>,
}

impl Rules {
    pub fn validate(&self) -> Result<(), String> {
        if self.rewrite_position.is_some() && self.position_from_reference {
            return Err("rewrite_position et position_from_reference sont exclusifs".into());
        }
        if let Some(p) = self.rewrite_position {
            let r = (p[0] * p[0] + p[1] * p[1] + p[2] * p[2]).sqrt();
            if !(6_300_000.0..=6_400_000.0).contains(&r) {
                return Err("rewrite_position n'est pas une position ECEF terrestre (m)".into());
            }
        }
        if !self.keep_types.is_empty() && !self.drop_types.is_empty() {
            return Err("keep_types et drop_types sont exclusifs".into());
        }
        if let Some(c) = &self.coordinate_transformation {
            c.validate()?;
            // Les messages ajoutés ne doivent pas être retirés par les règles de filtrage.
            for t in [1021u16, 1023, 1026] {
                if self.drop_types.contains(&t)
                    || (!self.keep_types.is_empty() && !self.keep_types.contains(&t))
                {
                    return Err(format!(
                        "coordinate_transformation : le type {t} est filtré par keep_types/drop_types"
                    ));
                }
            }
        }
        Ok(())
    }
}

/// Applique les règles à un flux, en gardant l'état nécessaire (décimation).
#[derive(Debug, Default)]
pub struct Transformer {
    rules: Rules,
    position: Option<[f64; 3]>,
    last_sent: BTreeMap<u16, i64>,
    transfo: Option<Emetteur>,
    pub passed: u64,
    pub dropped: u64,
    pub rewritten: u64,
    /// Jeux de messages de transformation envoyés.
    pub transfo_sent: u64,
}

impl Transformer {
    /// `reference` : position de référence de la base (pour `position_from_reference`).
    pub fn new(rules: Rules, reference: Option<[f64; 3]>) -> Self {
        let position = if rules.position_from_reference {
            reference
        } else {
            rules.rewrite_position
        };
        Self {
            rules,
            position,
            ..Default::default()
        }
    }

    /// Active les messages de transformation si les règles le demandent (sinon ne fait rien).
    /// Erreur : grille demandée mais absente, base hors de la grille, relief trop fort.
    pub fn with_transformation(mut self, base: &TransfoBase) -> Result<Self, String> {
        let Some(options) = self.rules.coordinate_transformation.clone() else {
            return Ok(self);
        };
        options.validate()?;
        let projection =
            ProjectionFrance::parse(&options.projection).ok_or("projection inconnue")?;
        let convention = options.convention()?;
        let lcc = encode_1026(&projection.lcc_1026(options.system_id))
            .map_err(|e| format!("1026 : {e}"))?;
        let hauteurs = if options.ngf_heights {
            let grille = base.geoid.as_ref().ok_or(
                "altitudes NGF demandées mais aucune grille de géoïde (RTCM_TRANSFO_GEOIDE)",
            )?;
            let e = options.grid_extent_deg.unwrap_or(ETENDUE_GRILLE_DEFAUT_DEG);
            let inverse = GeoideInverse(grille.as_ref());
            let grille: &dyn GrilleGeoide = if options.geoid_sign_reversed {
                &inverse
            } else {
                grille.as_ref()
            };
            Some(
                residus_1023(grille, (base.lat, base.lon), (e, e), options.system_id, 0)
                    .map_err(|e| format!("1023 : {e}"))?,
            )
        } else {
            None
        };
        let ecart_grille_m = hauteurs.as_ref().map(|h| h.ecart_crete_m);
        self.transfo = Some(Emetteur {
            convention,
            repere: base.frame.into(),
            // Zone de validité : origine à base − 2°, étendue 8° (voir la documentation).
            zone: Zone::robuste(base.lat, base.lon, MARGE_ZONE_DEG),
            lcc: encode_frame(&lcc),
            hauteurs: hauteurs.map(|h| h.message),
            ecart_grille_m,
            dernier_ms: None,
            options,
        });
        Ok(self)
    }

    /// Écart crête à crête de −N sur les 16 nœuds du 1023 (m), si le 1023 est envoyé : borne de
    /// l'erreur d'altitude si le récepteur lit la géométrie de la grille autrement.
    pub fn ecart_grille_m(&self) -> Option<f64> {
        self.transfo.as_ref().and_then(|e| e.ecart_grille_m)
    }

    /// Trames de transformation à ajouter au flux à l'instant `now_ms` (vide si l'option est
    /// désactivée ou si l'intervalle n'est pas écoulé) : 1021, 1026, puis 1023 s'il y a lieu.
    /// Le 1021 est recalculé à chaque envoi (paramètres dépendant du temps).
    pub fn transformation_frames(&mut self, now_ms: i64) -> Result<Vec<u8>, String> {
        let Some(e) = self.transfo.as_mut() else {
            return Ok(Vec::new());
        };
        if let Some(d) = e.dernier_ms {
            if now_ms - d < e.options.interval_s as i64 * 1000 {
                return Ok(Vec::new());
            }
        }
        e.dernier_ms = Some(now_ms);
        let annee = decimal_year(Epoch::from_unix_utc(now_ms as f64 / 1000.0));
        let mut h = helmert_1021(
            e.repere,
            annee,
            e.convention,
            e.options.system_id,
            e.zone,
            e.hauteurs.is_some(),
        );
        if let Some(v) = e.options.height_indicator {
            h.height_indicator = v;
        }
        let mut out = encode_frame(&encode_1021(&h).map_err(|x| format!("1021 : {x}"))?);
        out.extend_from_slice(&e.lcc);
        if let Some(r) = e.hauteurs.as_mut() {
            r.mjd = mjd(now_ms);
            out.extend(encode_frame(
                &encode_1023(r).map_err(|x| format!("1023 : {x}"))?,
            ));
        }
        self.transfo_sent += 1;
        Ok(out)
    }

    /// Rend la trame à émettre (éventuellement réécrite) ou `None` si elle est filtrée.
    pub fn apply(&mut self, f: &Frame, now_ms: i64) -> Option<Vec<u8>> {
        let t = f.msg_type();
        if (!self.rules.keep_types.is_empty() && !self.rules.keep_types.contains(&t))
            || self.rules.drop_types.contains(&t)
        {
            self.dropped += 1;
            return None;
        }
        if let Some(&iv) = self.rules.min_interval_s.get(&t) {
            if let Some(&last) = self.last_sent.get(&t) {
                if now_ms - last < iv as i64 * 1000 {
                    self.dropped += 1;
                    return None;
                }
            }
            self.last_sent.insert(t, now_ms);
        }
        if let (1005 | 1006, Some([x, y, z])) = (t, self.position) {
            if let Some(p) = rewrite_1005(f.payload(), x, y, z) {
                self.rewritten += 1;
                self.passed += 1;
                return Some(encode_frame(&p));
            }
        }
        self.passed += 1;
        Some(f.raw.clone())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gnss_codec::station::{decode_1005, encode_1005, StationPosition};
    use gnss_codec::Framer;

    fn frames(payloads: &[Vec<u8>]) -> Vec<Frame> {
        let mut f = Framer::new();
        for p in payloads {
            f.push(&encode_frame(p));
        }
        f.drain_frames()
    }

    #[test]
    fn reecriture_filtrage_decimation() {
        let p = StationPosition {
            msg_type: 1005,
            station_id: 3,
            itrf_year: 0,
            gps: true,
            glonass: true,
            galileo: true,
            x: 4_627_851.0,
            y: 119_640.0,
            z: 4_372_993.0,
            antenna_height: None,
            ..Default::default()
        };
        let rules: Rules = serde_json::from_str(r#"{"rewrite_position":[4627851.1,119640.2,4372993.3],"drop_types":[1230],"min_interval_s":{"1033":30}}"#).unwrap();
        rules.validate().unwrap();
        let mut t = Transformer::new(rules, None);
        let fr = frames(&[
            encode_1005(&p),
            vec![0x4C, 0xE0, 0x00],
            vec![0x40, 0x90, 0x00],
            vec![0x40, 0x90, 0x00],
        ]);
        let out0 = t.apply(&fr[0], 0).unwrap();
        let mut fm = Framer::new();
        fm.push(&out0);
        let d = decode_1005(fm.next_frame().unwrap().payload()).unwrap();
        assert!((d.x - 4_627_851.1).abs() < 1e-4 && (d.z - 4_372_993.3).abs() < 1e-4);
        assert_eq!(d.station_id, 3);
        assert!(t.apply(&fr[1], 0).is_none()); // 1230 supprimé
        assert!(t.apply(&fr[2], 0).is_some()); // 1033 premier passage
        assert!(t.apply(&fr[3], 10_000).is_none()); // 1033 trop tôt
        assert!(t.apply(&fr[3], 31_000).is_some());
        assert_eq!((t.rewritten, t.dropped), (1, 2));
    }

    fn base(geoid: bool) -> TransfoBase {
        use gnss_engine::frames::rtcm::GrilleReguliere;
        // Grille synthétique N = 48 + 0,5·(lat − 46) (aucune valeur réelle de RAF20).
        let vals: Vec<f64> = (0..11)
            .flat_map(|r| (0..11).map(move |_| 48.0 + 0.5 * (47.0 - 0.2 * r as f64 - 46.0)))
            .collect();
        let g = GrilleReguliere::new(47.0, 4.0, 0.2, 0.2, 11, 11, vals).unwrap();
        TransfoBase {
            frame: RefFrame::Itrf2020,
            lat: 46.0,
            lon: 5.0,
            geoid: geoid.then(|| Arc::new(g) as Arc<dyn GrilleGeoide>),
        }
    }

    #[test]
    fn messages_de_transformation() {
        use gnss_codec::crs::transfo::{decode_1021, decode_1023, decode_1026};
        let rules: Rules = serde_json::from_str(
            r#"{"coordinate_transformation":{"interval_s":30,"projection":"CC46","ngf_heights":true}}"#,
        )
        .unwrap();
        rules.validate().unwrap();
        let mut t = Transformer::new(rules, None)
            .with_transformation(&base(true))
            .unwrap();
        let now = 1_794_268_800_000; // 2026-11-10
        let out = t.transformation_frames(now).unwrap();
        let mut f = Framer::new();
        f.push(&out);
        let fr = f.drain_frames();
        assert_eq!(
            fr.iter().map(|x| x.msg_type()).collect::<Vec<_>>(),
            vec![1021, 1026, 1023]
        );
        let h = decode_1021(fr[0].payload()).unwrap();
        assert_eq!(
            (h.source_name.as_str(), h.target_name.as_str()),
            ("ITRF2020", "RGF93 v2b")
        );
        assert_eq!(h.height_indicator, 1);
        assert!(h.dx_m != 0.0 && h.r3_arcsec != 0.0);
        let l = decode_1026(fr[1].payload()).unwrap();
        assert!((l.lat_false_origin_deg - 46.0).abs() < 1e-7);
        assert!((l.northing_false_origin_m - 5_200_000.0).abs() < 1e-6);
        // Rotations dans la convention de la norme (« coordinate frame ») par défaut : signe
        // opposé à celui d'EPSG 10586 (R3 négatif en « vecteur position » pour ITRF2020 →
        // ETRF2000, donc positif ici).
        assert!(h.r3_arcsec > 0.0, "{}", h.r3_arcsec);
        // Zone de validité : base − 2°, étendue 8°.
        assert!(
            (h.validity_lat_deg - 44.0).abs() < 1e-3 && (h.validity_dlon_deg - 8.0).abs() < 1e-9
        );
        let r = decode_1023(fr[2].payload()).unwrap();
        assert_eq!(r.mjd, 61_354);
        // Origine au centre (la base), pas = largeur / 3 = 24″.
        assert!((r.origin_lat_deg - 46.0).abs() < 1e-9 && (r.origin_lon_deg - 5.0).abs() < 1e-9);
        assert!((r.spacing_lat_deg - ETENDUE_GRILLE_DEFAUT_DEG / 3.0).abs() < 1e-9);
        // N = 48 + 0,5·(lat − 46) : écart crête à crête 0,5 m/° × 0,02°.
        let ecart = t.ecart_grille_m().unwrap();
        assert!((ecart - 0.01).abs() < 1e-6, "{ecart}");
        let dh = r.mean_dh_m + r.points[5].dh_m;
        assert!((dh + 48.0).abs() < 0.1, "{dh}");
        // Pas avant l'intervalle, puis de nouveau.
        assert!(t.transformation_frames(now + 29_000).unwrap().is_empty());
        assert!(!t.transformation_frames(now + 30_000).unwrap().is_empty());
        assert_eq!(t.transfo_sent, 2);

        // Base déjà en RGF93 : Helmert identité ; sans altitudes : pas de 1023.
        let rules: Rules = serde_json::from_str(r#"{"coordinate_transformation":{}}"#).unwrap();
        rules.validate().unwrap();
        let mut b = base(false);
        b.frame = RefFrame::Etrf2000;
        let mut t = Transformer::new(rules, None)
            .with_transformation(&b)
            .unwrap();
        let mut f = Framer::new();
        f.push(&t.transformation_frames(now).unwrap());
        let fr = f.drain_frames();
        assert_eq!(fr.len(), 2);
        let h = decode_1021(fr[0].payload()).unwrap();
        assert_eq!((h.dx_m, h.r1_arcsec, h.height_indicator), (0.0, 0.0, 0));
    }

    /// Réglages d'essai sur récepteur : DF151 forcé, signe du géoïde inversé, convention
    /// « vecteur position ».
    #[test]
    fn reglages_d_essai() {
        use gnss_codec::crs::transfo::{decode_1021, decode_1023};
        let rules: Rules = serde_json::from_str(
            r#"{"coordinate_transformation":{"ngf_heights":true,"height_indicator":2,"geoid_sign_reversed":true,"rotation_convention":"position_vector"}}"#,
        )
        .unwrap();
        rules.validate().unwrap();
        let mut t = Transformer::new(rules, None)
            .with_transformation(&base(true))
            .unwrap();
        let mut f = Framer::new();
        f.push(&t.transformation_frames(1_794_268_800_000).unwrap());
        let fr = f.drain_frames();
        let h = decode_1021(fr[0].payload()).unwrap();
        assert_eq!(h.height_indicator, 2);
        assert!(h.r3_arcsec < 0.0, "{}", h.r3_arcsec);
        let r = decode_1023(fr[2].payload()).unwrap();
        let dh = r.mean_dh_m + r.points[5].dh_m;
        assert!((dh - 48.0).abs() < 0.1, "{dh}");
    }

    #[test]
    fn transformation_desactivee_par_defaut() {
        let rules: Rules = serde_json::from_str(r#"{"drop_types":[1230]}"#).unwrap();
        assert!(rules.coordinate_transformation.is_none());
        // Des règles existantes se réécrivent à l'identique (aucun champ nouveau).
        assert_eq!(
            serde_json::to_string(&rules).unwrap(),
            r#"{"rewrite_position":null,"position_from_reference":false,"keep_types":[],"drop_types":[1230],"min_interval_s":{}}"#
        );
        let mut t = Transformer::new(rules, None)
            .with_transformation(&base(true))
            .unwrap();
        assert!(t.transformation_frames(0).unwrap().is_empty());
        assert_eq!(t.transfo_sent, 0);
    }

    #[test]
    fn transformation_refusee() {
        for (json, motif) in [
            (r#"{"interval_s":2}"#, "interval_s"),
            (r#"{"projection":"utm31"}"#, "projection"),
            (r#"{"rotation_convention":"autre"}"#, "rotation_convention"),
            (r#"{"grid_extent_deg":2.0}"#, "grid_extent_deg"),
            (r#"{"height_indicator":3}"#, "height_indicator"),
        ] {
            let r: Rules =
                serde_json::from_str(&format!(r#"{{"coordinate_transformation":{json}}}"#))
                    .unwrap();
            let e = r.validate().unwrap_err();
            assert!(e.contains(motif), "{e}");
        }
        assert!(
            serde_json::from_str::<Rules>(r#"{"coordinate_transformation":{"inconnu":1}}"#)
                .is_err()
        );
        let r: Rules =
            serde_json::from_str(r#"{"drop_types":[1021],"coordinate_transformation":{}}"#)
                .unwrap();
        assert!(r.validate().is_err());
        // Altitudes demandées sans grille.
        let r: Rules =
            serde_json::from_str(r#"{"coordinate_transformation":{"ngf_heights":true}}"#).unwrap();
        r.validate().unwrap();
        let e = Transformer::new(r, None)
            .with_transformation(&base(false))
            .unwrap_err();
        assert!(e.contains("grille"), "{e}");
    }

    #[test]
    fn validation() {
        assert!(serde_json::from_str::<Rules>(r#"{"inconnu":1}"#).is_err());
        let r: Rules = serde_json::from_str(r#"{"rewrite_position":[1,2,3]}"#).unwrap();
        assert!(r.validate().is_err());
        let r: Rules =
            serde_json::from_str(r#"{"keep_types":[1005],"drop_types":[1006]}"#).unwrap();
        assert!(r.validate().is_err());
    }
}
