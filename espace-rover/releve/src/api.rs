//! Opérations JSON pour l'application (pont JNI `nativeReleve`) : une requête `{"op": …}`, une
//! réponse `{"ok": true, …}` ou `{"ok": false, "erreur": "…"}`. Rien n'y lève d'exception : une
//! requête fausse rend une erreur lisible.
//!
//! | `op` | Entrée | Sortie |
//! | --- | --- | --- |
//! | `projeter` | `lat`, `lon`, `h` (ellipsoïdale, facultative), `projection` (`L93` par défaut, `CC46`…) | `e`, `n`, `k`, `convergence_deg`, `projection`, `epsg`, `fr` (bloc de [`crate::position_fr`]) |
//! | `inverse` | `projection`, `e`, `n` | `lat`, `lon` |
//! | `implanter` | `projection`, `position` (`lat`, `lon`, `h`), `cible` (`e`, `n`, `alt` ou `lat`, `lon`, `h`), `vers` (second point d'une ligne, facultatif) | `position` (`e`, `n`, `alt`), `point` ([`crate::implantation::VersPoint`]) ou `ligne` ([`crate::implantation::VersLigne`]) |
//! | `moyenne` | `epoques` ([`crate::moyenne::Epoque`]), `hauteur_instrument`, `regles` (facultatives, [`crate::moyenne::Regles`]) | `moyenne` (avec `refus`, vide si accepté), `fr` du point moyenné |
//! | `projet_ouvrir` | `chemin` du GeoPackage (créé s'il manque) | `chemin`, `couches` |
//! | `couches` | — | `couches` (définition et nombre d'objets) |
//! | `couche_creer` | `couche` (`couches::Couche`) | `couches` |
//! | `objet_ajouter` | `couche`, `sommets` (liste de listes d'époques, une par sommet), `hauteur_instrument`, `regles`, `attributs`, `base` (`point_de_montage`, `id`), `accepter_refus` | `fid`, `sommets` (moyennes) |
//! | `objets` | `couche` | `objets` (`fid`, `geometrie`, `coordonnees` [lon, lat], `proprietes`) |
//! | `objet_supprimer` | `couche`, `fid` | `supprime` |
//! | `exporter` | `couche`, `format` (`geojson`, `csv`, `kml`, `dxf`) | `texte`, `nom`, `pieces` (photos, base64) |
//! | `importer` | `couche`, `texte` CSV, `projection`, `colonne_e`, `colonne_n`, `colonne_alt`, `colonne_nom`, `champ_nom` | `importes` |
//! | `entre` | `a`, `b` (E/N ou lat/lon) | distance, gisement, écarts |
//! | `croiser` | `a`, `b`, `c`, `d` (deux droites) | intersection, angle, t, s ; erreur si parallèles |
//! | `transformer` | `lat`, `lon`, `h`, `annee`, `depuis` (`ITRF2020` ou `RGF93 v2b`) | `lat`, `lon`, `h` en RGF93 v2b, `ecart_m` |
//! | `antenne` | `lat`, `lon`, `h` (centre de phase), `hauteur_arp`, `antenne` (obligatoire avec `antex`), `radome` (vide = NONE), `antex` + `frequence` ou `pco_*_mm` | position du repère au sol |
//! | `controler` | `mesure`, `connu` (E/N ou lat/lon), `base`, `age`, `qualite` | écart horizontal, déblai ou remblai, âge, fixe ou non |

use anyhow::{anyhow, bail, Context, Result};
use serde_json::{json, Value};

use crate::geodesie::Projection;
use crate::geoide::altitude_ngf;
use crate::implantation::{intersection, vers_ligne, vers_point, Pt};

/// État d'une session de relevé : le projet ouvert.
#[derive(Default)]
pub struct Session {
    #[cfg(feature = "couches")]
    projet: Option<crate::couches::Projet>,
}

impl Session {
    pub fn new() -> Self {
        Self::default()
    }

    /// Exécute une requête JSON et rend la réponse JSON.
    pub fn call(&mut self, req: &str) -> String {
        let out = serde_json::from_str::<Value>(req)
            .context("requête JSON illisible")
            .and_then(|v| self.dispatch(&v));
        match out {
            Ok(mut v) => {
                if let Some(o) = v.as_object_mut() {
                    o.insert("ok".into(), Value::Bool(true));
                }
                v.to_string()
            }
            Err(e) => json!({ "ok": false, "erreur": format!("{e:#}") }).to_string(),
        }
    }

    fn dispatch(&mut self, v: &Value) -> Result<Value> {
        match v["op"].as_str().unwrap_or("") {
            "projeter" => projeter(v),
            "inverse" => inverse(v),
            "implanter" => implanter(v),
            "transformer" => transformer(v),
            "antenne" => antenne(v),
            "controler" => controler(v),
            "entre" => entre_deux(v),
            "croiser" => croiser(v),
            "moyenne" => {
                let m = moyenne_de(v, &v["epoques"])?;
                Ok(json!({ "fr": crate::position_fr(m.lat, m.lon, m.h), "moyenne": m }))
            }
            #[cfg(feature = "couches")]
            "projet_ouvrir" | "couches" | "couche_creer" | "objet_ajouter" | "objets"
            | "objet_supprimer" | "exporter" | "importer" => self.couches(v),
            "" => bail!("champ « op » attendu"),
            o => bail!("opération « {o} » inconnue"),
        }
    }
}

#[cfg(feature = "couches")]
impl Session {
    fn projet(&mut self) -> Result<&mut crate::couches::Projet> {
        self.projet
            .as_mut()
            .ok_or_else(|| anyhow!("aucun projet ouvert (projet_ouvrir)"))
    }

    fn couches(&mut self, v: &Value) -> Result<Value> {
        use crate::couches::{Base, Couche, Projet};
        let couche = || {
            v["couche"]
                .as_str()
                .ok_or_else(|| anyhow!("« couche » attendue"))
        };
        match v["op"].as_str().unwrap_or("") {
            "projet_ouvrir" => {
                let chemin = v["chemin"]
                    .as_str()
                    .ok_or_else(|| anyhow!("« chemin » attendu"))?;
                let p = Projet::ouvrir(std::path::Path::new(chemin))?;
                let couches = p.couches()?;
                self.projet = Some(p);
                Ok(json!({ "chemin": chemin, "couches": couches }))
            }
            "couches" => Ok(json!({ "couches": self.projet()?.couches()? })),
            "couche_creer" => {
                let c: Couche =
                    serde_json::from_value(v["couche"].clone()).context("définition de couche")?;
                let p = self.projet()?;
                p.creer_couche(&c)?;
                Ok(json!({ "couches": p.couches()? }))
            }
            "objet_ajouter" => {
                let nom = couche()?;
                let sommets = v["sommets"]
                    .as_array()
                    .ok_or_else(|| {
                        anyhow!("« sommets » attendus (une liste d'époques par sommet)")
                    })?
                    .iter()
                    .enumerate()
                    .map(|(i, e)| moyenne_de(v, e).with_context(|| format!("sommet {}", i + 1)))
                    .collect::<Result<Vec<_>>>()?;
                let base: Base = if v["base"].is_null() {
                    Base::default()
                } else {
                    serde_json::from_value(v["base"].clone()).context("base")?
                };
                let empty = serde_json::Map::new();
                let attrs = v["attributs"].as_object().unwrap_or(&empty);
                let accepter = v["accepter_refus"].as_bool().unwrap_or(false);
                let fid = self
                    .projet()?
                    .ajouter(nom, &sommets, attrs, &base, accepter)?;
                Ok(json!({ "fid": fid, "sommets": sommets }))
            }
            "objets" => Ok(json!({ "objets": self.projet()?.objets(couche()?)? })),
            "objet_supprimer" => {
                let fid = v["fid"]
                    .as_i64()
                    .ok_or_else(|| anyhow!("« fid » attendu"))?;
                Ok(json!({ "supprime": self.projet()?.supprimer(couche()?, fid)? }))
            }
            "exporter" => {
                let nom = couche()?;
                let p = self.projet()?;
                let (texte, ext) = match v["format"].as_str().unwrap_or("geojson") {
                    "geojson" => (p.geojson(nom)?, "geojson"),
                    "csv" => (p.csv(nom)?, "csv"),
                    "kml" => (p.kml(nom)?, "kml"),
                    "dxf" => (p.dxf(nom)?, "dxf"),
                    f => bail!("format « {f} » inconnu (geojson, csv, kml, dxf)"),
                };
                let pieces: Vec<Value> = p
                    .photos(nom)?
                    .into_iter()
                    .map(|(fichier, octets)| {
                        json!({
                            "nom": fichier,
                            "contenu_base64": crate::couches::encoder_base64(&octets),
                        })
                    })
                    .collect();
                Ok(json!({ "texte": texte, "nom": format!("{nom}.{ext}"), "pieces": pieces }))
            }
            "importer" => {
                let nom = couche()?;
                let texte = v["texte"]
                    .as_str()
                    .ok_or_else(|| anyhow!("« texte » du CSV attendu"))?;
                let projection = projection(v)?;
                let col = |k: &str| {
                    v[k].as_str()
                        .ok_or_else(|| anyhow!("« {k} » : nom de colonne attendu"))
                };
                let n = self.projet()?.importer_csv(
                    nom,
                    texte,
                    crate::couches::ImportCsv {
                        projection,
                        colonne_e: col("colonne_e")?,
                        colonne_n: col("colonne_n")?,
                        colonne_alt: v["colonne_alt"].as_str(),
                        colonne_nom: v["colonne_nom"].as_str(),
                        champ_nom: v["champ_nom"].as_str(),
                    },
                )?;
                Ok(json!({ "importes": n }))
            }
            o => bail!("opération « {o} » inconnue"),
        }
    }
}

/// Point moyenné des époques `e` (liste), avec la hauteur d'instrument et les règles de `v`.
fn moyenne_de(v: &Value, e: &Value) -> Result<crate::moyenne::Moyenne> {
    let ep: Vec<crate::moyenne::Epoque> =
        serde_json::from_value(e.clone()).context("époques illisibles")?;
    let regles: crate::moyenne::Regles = if v["regles"].is_null() {
        Default::default()
    } else {
        serde_json::from_value(v["regles"].clone()).context("règles illisibles")?
    };
    let hi = opt_num(v, "hauteur_instrument").unwrap_or(0.0);
    crate::moyenne::moyenne(&ep, hi, &regles).ok_or_else(|| anyhow!("aucune époque"))
}

fn num(v: &Value, k: &str) -> Result<f64> {
    v[k].as_f64()
        .filter(|x| x.is_finite())
        .ok_or_else(|| anyhow!("« {k} » : nombre attendu"))
}

fn opt_num(v: &Value, k: &str) -> Option<f64> {
    v[k].as_f64().filter(|x| x.is_finite())
}

fn projection(v: &Value) -> Result<Projection> {
    match v["projection"].as_str() {
        None => Ok(Projection::Lambert93),
        Some(s) => Projection::parse(s).ok_or_else(|| {
            anyhow!("projection « {s} » inconnue (L93, CC42 à CC50, EPSG:2154, 3942 à 3950)")
        }),
    }
}

fn lat_lon(v: &Value) -> Result<(f64, f64)> {
    let (lat, lon) = (num(v, "lat")?, num(v, "lon")?);
    if !(-90.0..=90.0).contains(&lat) || !(-180.0..=180.0).contains(&lon) {
        bail!("latitude ou longitude hors limites");
    }
    Ok((lat, lon))
}

fn projeter(v: &Value) -> Result<Value> {
    let (lat, lon) = lat_lon(v)?;
    let p = projection(v)?;
    let pl = p.forward(lat, lon);
    Ok(json!({
        "projection": p.name(), "epsg": p.epsg(),
        "e": pl.e, "n": pl.n, "k": pl.k, "convergence_deg": pl.convergence_deg,
        "fr": crate::position_fr(lat, lon, opt_num(v, "h")),
    }))
}

fn inverse(v: &Value) -> Result<Value> {
    let p = projection(v)?;
    let (lat, lon) = p.inverse(num(v, "e")?, num(v, "n")?);
    Ok(json!({ "projection": p.name(), "lat": lat, "lon": lon }))
}

/// Point dans le plan : donné en E, N (altitude `alt` facultative), ou en lat, lon (hauteur
/// ellipsoïdale `h` convertie en altitude NGF si possible).
fn plan_point(p: Projection, v: &Value) -> Result<Pt> {
    if v.is_null() {
        bail!("point attendu");
    }
    if v.get("e").is_some() {
        return Ok(Pt {
            e: num(v, "e")?,
            n: num(v, "n")?,
            alt: opt_num(v, "alt"),
        });
    }
    let (lat, lon) = lat_lon(v)?;
    let pl = p.forward(lat, lon);
    let alt = altitude_ngf(lat, lon, opt_num(v, "h")).and_then(|a| a.h);
    Ok(Pt {
        e: pl.e,
        n: pl.n,
        alt,
    })
}

fn implanter(v: &Value) -> Result<Value> {
    let p = projection(v)?;
    let pos = plan_point(p, &v["position"]).context("position")?;
    let cible = plan_point(p, &v["cible"]).context("cible")?;
    let mut out = json!({
        "projection": p.name(),
        "position": { "e": pos.e, "n": pos.n, "alt": pos.alt },
    });
    if v["vers"].is_null() {
        out["point"] = serde_json::to_value(vers_point(pos, cible))?;
    } else {
        let b = plan_point(p, &v["vers"]).context("second point de la ligne")?;
        let l = vers_ligne(pos, cible, b).ok_or_else(|| anyhow!("ligne de longueur nulle"))?;
        out["ligne"] = serde_json::to_value(l)?;
    }
    Ok(out)
}

fn transformer(v: &Value) -> Result<Value> {
    let (lat, lon) = lat_lon(v)?;
    let h = opt_num(v, "h").unwrap_or(0.0);
    let year = num(v, "annee")?;
    // L'année est l'époque des coordonnées de la base. Le contrat R3 du hub transmet
    // `reference_frame` mais pas cette époque : le propriétaire doit la fournir.
    let depuis = v["depuis"].as_str().ok_or_else(|| {
        anyhow!("« depuis » attendu (ITRF2020 ou RGF93 v2b) : pas de repère par défaut")
    })?;
    let rep = crate::repere::Repere::parse(depuis)
        .ok_or_else(|| anyhow!("repère « {depuis} » inconnu (ITRF2020, RGF93 v2b)"))?;
    let (lat2, lon2, h2, ecart) = crate::repere::deplacer(lat, lon, h, year, rep);
    Ok(json!({
        "repere": "RGF93 v2b",
        "lat": lat2, "lon": lon2, "h": h2, "ecart_m": ecart,
        "tolerance_proj_m": crate::repere::TOLERANCE_PROJ_M,
        "residu_plaque_m_par_an": crate::repere::RESIDU_PLAQUE_M_PAR_AN,
        "epoque": "coordonnées de la base, pas la date de mesure",
    }))
}

fn antenne(v: &Value) -> Result<Value> {
    let (lat, lon) = lat_lon(v)?;
    let h = num(v, "h")?;
    let hauteur = opt_num(v, "hauteur_arp").unwrap_or(0.0);
    let pco = if let Some(texte) = v["antex"].as_str() {
        let freq = v["frequence"].as_str().unwrap_or("");
        let type_ant = v["antenne"].as_str().unwrap_or("").trim();
        let radome = v["radome"].as_str().unwrap_or("").trim();
        if type_ant.is_empty() {
            anyhow::bail!("antenne attendue pour lire l'ANTEX (TYPE / SERIAL NO)");
        }
        crate::repere::pco_antex(texte, type_ant, radome, freq).ok_or_else(|| {
            anyhow!("PCO introuvable dans l'ANTEX pour cette antenne et cette fréquence")
        })?
    } else {
        crate::repere::Pco {
            nord_m: opt_num(v, "pco_nord_mm").unwrap_or(0.0) / 1000.0,
            est_m: opt_num(v, "pco_est_mm").unwrap_or(0.0) / 1000.0,
            haut_m: opt_num(v, "pco_haut_mm").unwrap_or(0.0) / 1000.0,
        }
    };
    let (lat2, lon2, h2) = crate::repere::au_sol(lat, lon, h, hauteur, pco);
    Ok(json!({
        "lat": lat2, "lon": lon2, "h": h2,
        "pco_m": { "nord": pco.nord_m, "est": pco.est_m, "haut": pco.haut_m },
    }))
}

fn controler(v: &Value) -> Result<Value> {
    let p = projection(v)?;
    let mesure = plan_point(p, &v["mesure"]).context("mesure")?;
    let connu = plan_point(p, &v["connu"]).context("connu")?;
    let r = crate::repere::controle(connu, mesure);
    let qualite = v["qualite"].as_str().unwrap_or("");
    Ok(json!({
        "projection": p.name(),
        "ecart_horizontal_m": r.distance_m,
        "de_m": r.de_m,
        "dn_m": r.dn_m,
        "dalt_m": r.dalt_m,
        "base": v["base"].as_str().unwrap_or(""),
        "age_s": opt_num(v, "age"),
        "qualite": qualite,
        "fixe": qualite == "fixed",
    }))
}

fn entre_deux(v: &Value) -> Result<Value> {
    let p = projection(v)?;
    let a = plan_point(p, &v["a"]).context("point a")?;
    let b = plan_point(p, &v["b"]).context("point b")?;
    Ok(json!({ "projection": p.name(), "vers": vers_point(a, b) }))
}

fn croiser(v: &Value) -> Result<Value> {
    let p = projection(v)?;
    let a = plan_point(p, &v["a"]).context("première droite")?;
    let b = plan_point(p, &v["b"]).context("première droite")?;
    let c = plan_point(p, &v["c"]).context("seconde droite")?;
    let d = plan_point(p, &v["d"]).context("seconde droite")?;
    let q = intersection(a, b, c, d).ok_or_else(|| anyhow!("droites parallèles"))?;
    Ok(json!({
        "projection": p.name(),
        "e": q.point.e, "n": q.point.n, "alt": q.point.alt,
        "angle_deg": q.angle_deg, "t": q.t, "s": q.s,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn call(s: &mut Session, v: Value) -> Value {
        serde_json::from_str(&s.call(&v.to_string())).unwrap()
    }

    #[test]
    fn operations_et_erreurs() {
        let mut s = Session::new();
        let r = call(
            &mut s,
            json!({"op": "projeter", "lat": 48.8566, "lon": 2.3522, "h": 100.0}),
        );
        assert_eq!(r["ok"], true);
        assert!((r["e"].as_f64().unwrap() - 652469.0227).abs() < 1e-4);
        assert_eq!(r["epsg"], 2154);
        assert_eq!(r["fr"]["altitude"]["systeme"], "NGF-IGN69");
        let r = call(
            &mut s,
            json!({"op": "projeter", "lat": 48.8566, "lon": 2.3522, "projection": "CC49"}),
        );
        assert!((r["e"].as_f64().unwrap() - 1652467.8689).abs() < 1e-4);
        let r = call(
            &mut s,
            json!({"op": "inverse", "projection": "L93", "e": 700000.0, "n": 6600000.0}),
        );
        assert!((r["lat"].as_f64().unwrap() - 46.5).abs() < 1e-10);
        // Implantation : cible donnée en Lambert-93 à 3 m à l'est et 4 m au nord.
        let r = call(
            &mut s,
            json!({"op": "implanter",
            "position": {"lat": 46.5, "lon": 3.0},
            "cible": {"e": 700003.0, "n": 6600004.0, "alt": 250.0}}),
        );
        assert_eq!(r["ok"], true, "{r}");
        assert!((r["point"]["distance_m"].as_f64().unwrap() - 5.0).abs() < 1e-6);
        assert!(r["point"]["dalt_m"].is_null(), "position sans hauteur");
        // Ligne : de la cible vers un second point.
        let r = call(
            &mut s,
            json!({"op": "implanter",
            "position": {"e": 700004.0, "n": 6599998.5},
            "cible": {"e": 700000.0, "n": 6600000.0}, "vers": {"e": 700010.0, "n": 6600000.0}}),
        );
        assert!(
            (r["ligne"]["ecart_m"].as_f64().unwrap() - 1.5).abs() < 1e-9,
            "{r}"
        );
        for (req, mot) in [
            (json!({"op": "voler"}), "inconnue"),
            (json!({"lat": 1}), "op"),
            (json!({"op": "projeter", "lat": "x", "lon": 2.0}), "lat"),
            (
                json!({"op": "projeter", "lat": 46.0, "lon": 2.0, "projection": "UTM31"}),
                "UTM31",
            ),
            (
                json!({"op": "implanter", "position": {"e": 1.0, "n": 1.0}}),
                "cible",
            ),
        ] {
            let r = call(&mut s, req.clone());
            assert_eq!(r["ok"], false, "{req}");
            assert!(r["erreur"].as_str().unwrap().contains(mot), "{req} : {r}");
        }
        assert_eq!(
            serde_json::from_str::<Value>(&s.call("{")).unwrap()["ok"],
            false
        );
        let r = call(
            &mut s,
            json!({"op": "entre", "a": {"e": 0.0, "n": 0.0}, "b": {"e": 3.0, "n": 4.0}}),
        );
        assert!(
            (r["vers"]["distance_m"].as_f64().unwrap() - 5.0).abs() < 1e-12,
            "{r}"
        );
        let r = call(
            &mut s,
            json!({
                "op": "croiser",
                "a": {"e": 0.0, "n": 0.0}, "b": {"e": 2.0, "n": 2.0},
                "c": {"e": 0.0, "n": 2.0}, "d": {"e": 2.0, "n": 0.0}
            }),
        );
        assert!((r["e"].as_f64().unwrap() - 1.0).abs() < 1e-12, "{r}");
        let r = call(
            &mut s,
            json!({
                "op": "croiser",
                "a": {"e": 0.0, "n": 0.0}, "b": {"e": 1.0, "n": 0.0},
                "c": {"e": 0.0, "n": 1.0}, "d": {"e": 1.0, "n": 1.0}
            }),
        );
        assert!(r["erreur"].as_str().unwrap().contains("parallèles"), "{r}");
    }

    /// Parcours de l'application : projet, couche, mesure d'un point refusé puis accepté, objets,
    /// export.
    #[test]
    #[cfg(feature = "couches")]
    fn projet_et_couches_par_l_api() {
        let d = tempfile::tempdir().unwrap();
        let mut s = Session::new();
        let r = call(&mut s, json!({"op": "objets", "couche": "x"}));
        assert!(
            r["erreur"].as_str().unwrap().contains("aucun projet"),
            "{r}"
        );
        let chemin = d.path().join("chantier.gpkg");
        let r = call(&mut s, json!({"op": "projet_ouvrir", "chemin": chemin}));
        assert_eq!(r["couches"], json!([]), "{r}");
        let r = call(
            &mut s,
            json!({"op": "couche_creer", "couche": {
            "nom": "regards", "geometrie": "point",
            "champs": [{"nom": "type", "type": "liste", "valeurs": ["EU", "EP"], "obligatoire": true}]}}),
        );
        assert_eq!(r["couches"][0]["nom"], "regards", "{r}");
        let fixe = json!({"lat": 46.5, "lon": 3.0, "h": 301.5, "qualite": "fixed", "age": 1.0});
        let flottant = json!({"lat": 46.5, "lon": 3.0, "h": 301.5, "qualite": "float"});
        // Aperçu pendant la mesure : refus dit.
        let r = call(
            &mut s,
            json!({"op": "moyenne", "epoques": [flottant, flottant], "hauteur_instrument": 1.5}),
        );
        assert_eq!(r["ok"], true, "{r}");
        assert!(
            r["moyenne"]["refus"][0]
                .as_str()
                .unwrap()
                .contains("RTK fixe"),
            "{r}"
        );
        let r = call(
            &mut s,
            json!({"op": "objet_ajouter", "couche": "regards",
            "sommets": [[flottant, flottant]], "attributs": {"type": "EU"}}),
        );
        assert!(r["erreur"].as_str().unwrap().contains("refusé"), "{r}");
        let r = call(
            &mut s,
            json!({"op": "objet_ajouter", "couche": "regards",
            "sommets": [vec![fixe.clone(); 5]], "hauteur_instrument": 1.5,
            "attributs": {"type": "EU"}, "base": {"point_de_montage": "STN", "id": 42}}),
        );
        assert_eq!(r["fid"], 1, "{r}");
        assert_eq!(r["sommets"][0]["h"], 300.0);
        let r = call(&mut s, json!({"op": "objets", "couche": "regards"}));
        assert_eq!(r["objets"][0]["proprietes"]["base"], "STN");
        let r = call(
            &mut s,
            json!({"op": "exporter", "couche": "regards", "format": "csv"}),
        );
        assert_eq!(r["nom"], "regards.csv");
        assert!(r["texte"].as_str().unwrap().contains("EU;"));
        let r = call(
            &mut s,
            json!({"op": "objet_supprimer", "couche": "regards", "fid": 1}),
        );
        assert_eq!(r["supprime"], true);
    }

    #[test]
    fn repere_antenne_et_controle() {
        let mut s = Session::new();
        let r = call(
            &mut s,
            json!({"op": "transformer", "lat": 45.0, "lon": 4.0, "h": 200.0, "annee": 2026.84, "depuis": "RGF93 v2b"}),
        );
        assert_eq!(r["ok"], true, "{r}");
        assert!((r["ecart_m"].as_f64().unwrap()).abs() < 1e-9, "{r}");
        let r = call(
            &mut s,
            json!({"op": "transformer", "lat": 45.0, "lon": 4.0, "h": 200.0, "annee": 2026.84, "depuis": "NAD83"}),
        );
        assert!(r["erreur"].as_str().unwrap().contains("NAD83"), "{r}");
        let r = call(
            &mut s,
            json!({"op": "transformer", "lat": 45.0, "lon": 4.0, "annee": 2026.84}),
        );
        assert!(r["erreur"].as_str().unwrap().contains("depuis"), "{r}");
        let r = call(
            &mut s,
            json!({
                "op": "antenne", "lat": 45.0, "lon": 4.0, "h": 50.0,
                "hauteur_arp": 1.8, "pco_haut_mm": 60.0
            }),
        );
        assert!((r["h"].as_f64().unwrap() - 48.14).abs() < 1e-9, "{r}");
        let r = call(
            &mut s,
            json!({
                "op": "controler",
                "mesure": {"e": 1000.03, "n": 2000.04, "alt": 99.98},
                "connu": {"e": 1000.0, "n": 2000.0, "alt": 100.0},
                "base": "BASE0", "age": 1.5, "qualite": "float"
            }),
        );
        assert!(
            (r["ecart_horizontal_m"].as_f64().unwrap() - 0.05).abs() < 1e-9,
            "{r}"
        );
        assert!((r["dalt_m"].as_f64().unwrap() - -0.02).abs() < 1e-9, "{r}");
        assert_eq!(r["base"], "BASE0");
        assert_eq!(r["fixe"], false);
        assert_eq!(r["age_s"], 1.5);
    }
}
