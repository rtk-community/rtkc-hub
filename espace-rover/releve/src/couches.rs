//! Couches du relevé dans un **GeoPackage** (OGC 1.4, un fichier SQLite que QGIS ouvre tel
//! quel) : points, lignes et surfaces, attributs choisis par l'utilisateur, et pour chaque objet
//! sa qualité (époques, part en fixe, écarts types, précisions du récepteur, âge des corrections),
//! sa base (point de montage, identifiant RTCM) et son repère.
//!
//! Géométries en RGF93 v2b géographique 2D (EPSG:9782, longitude puis latitude) ; hauteurs,
//! Lambert-93 et altitude NGF dans des colonnes. Lignes et surfaces : un sommet par point
//! moyenné, détail de chaque sommet dans `releve_sommets`. Définition des couches et de leurs
//! champs dans `releve_couches` (JSON), lue par l'application ; ces tables annexes n'empêchent pas
//! QGIS de lire le fichier.

use std::path::{Path, PathBuf};

use anyhow::{anyhow, bail, Context, Result};
use rusqlite::{params, Connection, OptionalExtension};
use serde::{Deserialize, Serialize};
use serde_json::{json, Map, Value};

use crate::geodesie::Projection;
use crate::geoide::altitude_ngf;
use crate::moyenne::Moyenne;

/// Code EPSG des géométries : RGF93 v2b géographique 2D.
pub const SRS: i32 = 9782;
const SRS_WKT: &str = r#"GEOGCS["RGF93 v2b",DATUM["Reseau_Geodesique_Francais_1993_v2b",SPHEROID["GRS 1980",6378137,298.257222101,AUTHORITY["EPSG","7019"]],AUTHORITY["EPSG","1313"]],PRIMEM["Greenwich",0,AUTHORITY["EPSG","8901"]],UNIT["degree",0.0174532925199433,AUTHORITY["EPSG","9122"]],AUTHORITY["EPSG","9782"]]"#;
const WGS84_WKT: &str = r#"GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563,AUTHORITY["EPSG","7030"]],AUTHORITY["EPSG","6326"]],PRIMEM["Greenwich",0,AUTHORITY["EPSG","8901"]],UNIT["degree",0.0174532925199433,AUTHORITY["EPSG","9122"]],AUTHORITY["EPSG","4326"]]"#;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Geometrie {
    Point,
    Ligne,
    Surface,
}

impl Geometrie {
    fn gpkg(self) -> &'static str {
        match self {
            Self::Point => "POINT",
            Self::Ligne => "LINESTRING",
            Self::Surface => "POLYGON",
        }
    }

    fn sommets_min(self) -> usize {
        match self {
            Self::Point => 1,
            Self::Ligne => 2,
            Self::Surface => 3,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case", tag = "type")]
pub enum TypeChamp {
    Texte,
    Nombre,
    Entier,
    /// Un choix parmi des valeurs données.
    Liste {
        valeurs: Vec<String>,
    },
    Case,
    /// Date `AAAA-MM-JJ`.
    Date,
    /// Chemin d'une photo dans le dossier du projet.
    Photo,
}

impl TypeChamp {
    fn sql(&self) -> &'static str {
        match self {
            Self::Texte | Self::Liste { .. } | Self::Photo => "TEXT",
            Self::Nombre => "REAL",
            Self::Entier => "INTEGER",
            Self::Case => "BOOLEAN",
            Self::Date => "DATE",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Champ {
    pub nom: String,
    #[serde(default)]
    pub titre: Option<String>,
    #[serde(flatten)]
    pub genre: TypeChamp,
    #[serde(default)]
    pub obligatoire: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Couche {
    /// Nom de la table : minuscules, chiffres et « _ », commençant par une lettre.
    pub nom: String,
    #[serde(default)]
    pub titre: Option<String>,
    pub geometrie: Geometrie,
    #[serde(default)]
    pub champs: Vec<Champ>,
}

/// Base qui a servi à la mesure.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
pub struct Base {
    #[serde(default)]
    pub point_de_montage: Option<String>,
    #[serde(default)]
    pub id: Option<u32>,
}

/// Colonnes de qualité, communes à toutes les couches (noms interdits aux champs).
const QUALITE: &[(&str, &str)] = &[
    ("horodatage", "DATETIME"),
    ("lat", "REAL"),
    ("lon", "REAL"),
    ("h_ellipsoide_m", "REAL"),
    ("e_l93", "REAL"),
    ("n_l93", "REAL"),
    ("altitude_m", "REAL"),
    ("systeme_altitude", "TEXT"),
    ("hauteur_instrument_m", "REAL"),
    ("qualite", "TEXT"),
    ("epoques", "INTEGER"),
    ("fixe_pct", "INTEGER"),
    ("ecart_type_e_m", "REAL"),
    ("ecart_type_n_m", "REAL"),
    ("ecart_type_u_m", "REAL"),
    ("sigma_plan_m", "REAL"),
    ("sigma_haut_m", "REAL"),
    ("age_corrections_max_s", "REAL"),
    ("satellites", "REAL"),
    ("base", "TEXT"),
    ("base_id", "INTEGER"),
    ("repere", "TEXT"),
    ("longueur_m", "REAL"),
    ("surface_m2", "REAL"),
];

fn nom_valide(n: &str) -> bool {
    let b = n.as_bytes();
    !b.is_empty()
        && b.len() <= 40
        && b[0].is_ascii_lowercase()
        && b.iter()
            .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || *c == b'_')
}

impl Couche {
    pub fn valider(&self) -> Result<()> {
        if !nom_valide(&self.nom)
            || ["gpkg_", "rtree_", "releve_", "sqlite_"]
                .iter()
                .any(|p| self.nom.starts_with(p))
        {
            bail!(
                "nom de couche « {} » : minuscules, chiffres et _, commençant par une lettre (40 au plus)",
                self.nom
            );
        }
        let mut vus = std::collections::BTreeSet::new();
        for c in &self.champs {
            if !nom_valide(&c.nom)
                || c.nom == "fid"
                || c.nom == "geom"
                || QUALITE.iter().any(|(q, _)| *q == c.nom)
            {
                bail!("nom de champ « {} » invalide ou réservé", c.nom);
            }
            if !vus.insert(c.nom.as_str()) {
                bail!("champ « {} » en double", c.nom);
            }
            if let TypeChamp::Liste { valeurs } = &c.genre {
                if valeurs.is_empty() {
                    bail!("champ « {} » : liste sans valeur", c.nom);
                }
            }
        }
        Ok(())
    }

    /// Valeur SQL d'un attribut, vérifiée selon son champ.
    fn valeur(&self, attrs: &Map<String, Value>, c: &Champ) -> Result<rusqlite::types::Value> {
        use rusqlite::types::Value as V;
        let v = attrs.get(&c.nom).filter(|v| !v.is_null() && *v != "");
        let Some(v) = v else {
            if c.obligatoire {
                bail!(
                    "« {} » est obligatoire",
                    c.titre.as_deref().unwrap_or(&c.nom)
                );
            }
            return Ok(V::Null);
        };
        let err = || anyhow!("« {} » : valeur {v} inadaptée", c.nom);
        Ok(match &c.genre {
            TypeChamp::Texte | TypeChamp::Photo => V::Text(match v {
                Value::String(s) => s.clone(),
                o => o.to_string(),
            }),
            TypeChamp::Nombre => V::Real(match v {
                Value::String(s) => s.replace(',', ".").trim().parse().map_err(|_| err())?,
                o => o.as_f64().ok_or_else(err)?,
            }),
            TypeChamp::Entier => V::Integer(match v {
                Value::String(s) => s.trim().parse().map_err(|_| err())?,
                o => o.as_i64().ok_or_else(err)?,
            }),
            TypeChamp::Case => V::Integer(i64::from(match v {
                Value::Bool(b) => *b,
                Value::String(s) => matches!(s.as_str(), "oui" | "1" | "true" | "vrai"),
                o => o.as_i64().ok_or_else(err)? != 0,
            })),
            TypeChamp::Liste { valeurs } => {
                let s = v.as_str().ok_or_else(err)?;
                if !valeurs.iter().any(|x| x == s) {
                    bail!("« {} » : « {s} » n'est pas dans la liste", c.nom);
                }
                V::Text(s.into())
            }
            TypeChamp::Date => {
                let s = v.as_str().ok_or_else(err)?;
                horodate::parse_date(s, "%Y-%m-%d").map_err(|_| err())?;
                V::Text(s.into())
            }
        })
    }
}

/// Projet de relevé ouvert : un fichier GeoPackage.
pub struct Projet {
    conn: Connection,
    pub chemin: PathBuf,
}

/// Colonnes d'un CSV à importer. Un seul argument, pour rester lisible.
pub struct ImportCsv<'a> {
    pub projection: Projection,
    pub colonne_e: &'a str,
    pub colonne_n: &'a str,
    pub colonne_alt: Option<&'a str>,
    pub colonne_nom: Option<&'a str>,
    pub champ_nom: Option<&'a str>,
}

fn maintenant() -> String {
    horodate::Horodate::now().format("%Y-%m-%dT%H:%M:%S%.3fZ")
}

/// En-tête GeoPackage d'une géométrie WKB (petit-boutiste), avec ou sans enveloppe.
fn gpkg_geom(wkb: &[u8], env: Option<[f64; 4]>) -> Vec<u8> {
    let mut g = vec![b'G', b'P', 0, if env.is_some() { 0x03 } else { 0x01 }];
    g.extend(SRS.to_le_bytes());
    if let Some(e) = env {
        for v in e {
            g.extend(v.to_le_bytes());
        }
    }
    g.extend_from_slice(wkb);
    g
}

fn wkb(geom: Geometrie, pts: &[(f64, f64)]) -> Vec<u8> {
    let mut w = vec![1u8];
    let xy = |w: &mut Vec<u8>, (lon, lat): (f64, f64)| {
        w.extend(lon.to_le_bytes());
        w.extend(lat.to_le_bytes());
    };
    match geom {
        Geometrie::Point => {
            w.extend(1u32.to_le_bytes());
            xy(&mut w, pts[0]);
        }
        Geometrie::Ligne => {
            w.extend(2u32.to_le_bytes());
            w.extend((pts.len() as u32).to_le_bytes());
            for p in pts {
                xy(&mut w, *p);
            }
        }
        Geometrie::Surface => {
            w.extend(3u32.to_le_bytes());
            w.extend(1u32.to_le_bytes());
            w.extend((pts.len() as u32 + 1).to_le_bytes());
            for p in pts.iter().chain(std::iter::once(&pts[0])) {
                xy(&mut w, *p);
            }
        }
    }
    w
}

/// Coordonnées (longitude, latitude) d'une géométrie GeoPackage écrite par [`gpkg_geom`].
fn lire_geom(b: &[u8]) -> Result<Vec<(f64, f64)>> {
    if b.len() < 8 || &b[..2] != b"GP" {
        bail!("géométrie GeoPackage attendue");
    }
    let env = match (b[3] >> 1) & 0x07 {
        0 => 0,
        1 => 32,
        2 | 3 => 48,
        4 => 64,
        _ => bail!("enveloppe inconnue"),
    };
    let w = &b[8 + env..];
    if w.first() != Some(&1) {
        bail!("WKB petit-boutiste attendu");
    }
    let u = |o: usize| -> Result<u32> {
        Ok(u32::from_le_bytes(
            w.get(o..o + 4)
                .ok_or_else(|| anyhow!("WKB tronqué"))?
                .try_into()?,
        ))
    };
    let f = |o: usize| -> Result<f64> {
        Ok(f64::from_le_bytes(
            w.get(o..o + 8)
                .ok_or_else(|| anyhow!("WKB tronqué"))?
                .try_into()?,
        ))
    };
    let pts = |n: usize, o: usize| -> Result<Vec<(f64, f64)>> {
        (0..n)
            .map(|i| Ok((f(o + 16 * i)?, f(o + 16 * i + 8)?)))
            .collect()
    };
    Ok(match u(1)? {
        1 => pts(1, 5)?,
        2 => pts(u(5)? as usize, 9)?,
        3 => {
            let mut v = pts(u(9)? as usize, 13)?;
            v.pop();
            v
        }
        t => bail!("type WKB {t} non pris en charge"),
    })
}

/// Longueur (m) d'une ligne et surface (m²) d'un polygone, dans le plan Lambert-93 corrigé de
/// l'échelle (écart avec l'ellipsoïde ≪ 1 ‰ à l'échelle d'un relevé).
fn mesures(geom: Geometrie, pts: &[(f64, f64)]) -> (Option<f64>, Option<f64>) {
    if geom == Geometrie::Point {
        return (None, None);
    }
    let pl: Vec<_> = pts
        .iter()
        .map(|(lon, lat)| Projection::Lambert93.forward(*lat, *lon))
        .collect();
    let k = pl.iter().map(|p| p.k).sum::<f64>() / pl.len() as f64;
    let ferme = geom == Geometrie::Surface;
    let n = pl.len();
    let segs = if ferme { n } else { n - 1 };
    let long = (0..segs)
        .map(|i| {
            let (a, b) = (pl[i], pl[(i + 1) % n]);
            (b.e - a.e).hypot(b.n - a.n)
        })
        .sum::<f64>()
        / k;
    let aire = ferme.then(|| {
        (0..n)
            .map(|i| {
                let (a, b) = (pl[i], pl[(i + 1) % n]);
                a.e * b.n - b.e * a.n
            })
            .sum::<f64>()
            .abs()
            / 2.0
            / (k * k)
    });
    (Some(long), aire)
}

fn r(v: Option<f64>, d: i32) -> Option<f64> {
    let m = 10f64.powi(d);
    v.map(|x| (x * m).round() / m)
}

/// Signature des 16 premiers octets d'une base SQLite.
const SIGNATURE_SQLITE: &[u8; 16] = b"SQLite format 3\0";
/// Identifiant d'application GeoPackage (« GPKG »), aussi posé à la création.
const ID_GEOPACKAGE: u32 = 0x4750_4B47;

fn chemin_compagnon(chemin: &Path, suffixe: &str) -> PathBuf {
    let mut nom = chemin.as_os_str().to_os_string();
    nom.push(suffixe);
    PathBuf::from(nom)
}

fn lire_prefixe(chemin: &Path, n: usize) -> Result<Vec<u8>> {
    let mut fichier = std::fs::File::open(chemin).with_context(|| {
        format!(
            "{} : en-tête illisible, ouverture refusée",
            chemin.display()
        )
    })?;
    let mut buf = vec![0u8; n];
    let lu = std::io::Read::read(&mut fichier, &mut buf).with_context(|| {
        format!(
            "{} : en-tête illisible, ouverture refusée",
            chemin.display()
        )
    })?;
    buf.truncate(lu);
    Ok(buf)
}

/// Octets 16 et 17 de l'en-tête, gros-boutiste. La valeur 1 veut dire 65536.
fn taille_page_base(entete: &[u8]) -> Result<u32> {
    if entete.len() < 18 {
        bail!("en-tête illisible");
    }
    let brute = u16::from_be_bytes([entete[16], entete[17]]);
    if brute == 1 {
        return Ok(65536);
    }
    if (512..=32768).contains(&brute) && brute.is_power_of_two() {
        return Ok(u32::from(brute));
    }
    bail!("en-tête illisible");
}

/// Lecture simple, sans SQLite. La table `releve_couches` (marque RTK Community)
/// n'est pas dans ces 100 octets : on la vérifie encore après l'ouverture.
fn verifier_avant_ouverture(chemin: &Path) -> Result<()> {
    if !chemin.exists() {
        return Ok(());
    }
    let entete = lire_prefixe(chemin, 100)?;
    if entete.len() < 100 {
        bail!(
            "{} : en-tête illisible, ouverture refusée",
            chemin.display()
        );
    }
    if entete.get(..16) != Some(SIGNATURE_SQLITE.as_slice()) {
        bail!(
            "{} : signature SQLite absente, ouverture refusée",
            chemin.display()
        );
    }
    let mut id_octets = [0u8; 4];
    id_octets.copy_from_slice(&entete[68..72]);
    if u32::from_be_bytes(id_octets) != ID_GEOPACKAGE {
        bail!(
            "{} : identifiant d'application GeoPackage absent, ouverture refusée",
            chemin.display()
        );
    }
    let wal = chemin_compagnon(chemin, "-wal");
    if !wal.exists() {
        return Ok(());
    }
    let entete_wal = lire_prefixe(&wal, 32)?;
    // 0 octet : pas d'en-tête, SQLite le traite comme absent. On ouvre.
    if entete_wal.is_empty() {
        return Ok(());
    }
    if entete_wal.len() < 12 {
        bail!(
            "{} : en-tête du fichier -wal illisible, ouverture refusée",
            chemin.display()
        );
    }
    let mut page_wal_octets = [0u8; 4];
    page_wal_octets.copy_from_slice(&entete_wal[8..12]);
    let page_wal = u32::from_be_bytes(page_wal_octets);
    let page_base = taille_page_base(&entete).with_context(|| {
        format!(
            "{} : en-tête illisible, ouverture refusée",
            chemin.display()
        )
    })?;
    if page_wal != page_base {
        bail!(
            "{} : la taille de page du fichier -wal ({page_wal}) diffère de celle de la base ({page_base}), ouverture refusée",
            chemin.display()
        );
    }
    Ok(())
}

impl Projet {
    /// Ouvre un projet, le crée s'il n'existe pas.
    ///
    /// `projet_ouvrir` passe par ici. L'en-tête et, s'il existe, le fichier
    /// `-wal` sont lus avant tout appel à SQLite.
    pub fn ouvrir(chemin: &Path) -> Result<Projet> {
        verifier_avant_ouverture(chemin)?;
        let neuf = !chemin.exists();
        let conn = Connection::open(chemin)
            .with_context(|| format!("ouverture de {}", chemin.display()))?;
        if neuf {
            conn.execute_batch(&format!(
                "PRAGMA application_id = 1196444487; PRAGMA user_version = 10400;
                 CREATE TABLE gpkg_spatial_ref_sys (srs_name TEXT NOT NULL, srs_id INTEGER PRIMARY KEY,
                   organization TEXT NOT NULL, organization_coordsys_id INTEGER NOT NULL,
                   definition TEXT NOT NULL, description TEXT);
                 CREATE TABLE gpkg_contents (table_name TEXT NOT NULL PRIMARY KEY, data_type TEXT NOT NULL,
                   identifier TEXT UNIQUE, description TEXT DEFAULT '',
                   last_change DATETIME NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
                   min_x DOUBLE, min_y DOUBLE, max_x DOUBLE, max_y DOUBLE,
                   srs_id INTEGER, CONSTRAINT fk_gc_r_srs_id FOREIGN KEY (srs_id) REFERENCES gpkg_spatial_ref_sys(srs_id));
                 CREATE TABLE gpkg_geometry_columns (table_name TEXT NOT NULL, column_name TEXT NOT NULL,
                   geometry_type_name TEXT NOT NULL, srs_id INTEGER NOT NULL, z TINYINT NOT NULL, m TINYINT NOT NULL,
                   CONSTRAINT pk_geom_cols PRIMARY KEY (table_name, column_name),
                   CONSTRAINT fk_gc_tn FOREIGN KEY (table_name) REFERENCES gpkg_contents(table_name),
                   CONSTRAINT fk_gc_srs FOREIGN KEY (srs_id) REFERENCES gpkg_spatial_ref_sys (srs_id));
                 INSERT INTO gpkg_spatial_ref_sys VALUES
                   ('Undefined cartesian SRS', -1, 'NONE', -1, 'undefined', 'undefined cartesian coordinate reference system'),
                   ('Undefined geographic SRS', 0, 'NONE', 0, 'undefined', 'undefined geographic coordinate reference system'),
                   ('WGS 84 geodetic', 4326, 'EPSG', 4326, '{WGS84_WKT}', 'longitude/latitude coordinates in decimal degrees on the WGS 84 spheroid'),
                   ('RGF93 v2b', {SRS}, 'EPSG', {SRS}, '{SRS_WKT}', 'RGF93 v2b (ETRF2000), repère des bases Centipède et RTK Community');
                 CREATE TABLE releve_couches (nom TEXT PRIMARY KEY, definition TEXT NOT NULL, cree TEXT NOT NULL);
                 CREATE TABLE releve_sommets (couche TEXT NOT NULL, fid INTEGER NOT NULL, ordre INTEGER NOT NULL,
                   lat REAL, lon REAL, h_ellipsoide_m REAL, e_l93 REAL, n_l93 REAL, altitude_m REAL,
                   qualite TEXT, epoques INTEGER, sigma_plan_m REAL, sigma_haut_m REAL, age_corrections_max_s REAL,
                   PRIMARY KEY (couche, fid, ordre));"
            ))
            .context("création du GeoPackage")?;
        } else {
            let id: i64 = conn.query_row("PRAGMA application_id", [], |r| r.get(0))?;
            let has: Option<String> = conn
                .query_row(
                    "SELECT name FROM sqlite_master WHERE name = 'releve_couches'",
                    [],
                    |r| r.get(0),
                )
                .optional()?;
            if id != 1_196_444_487 || has.is_none() {
                bail!(
                    "{} n'est pas un projet de relevé (GeoPackage de Rover de RTK Community)",
                    chemin.display()
                );
            }
        }
        conn.execute_batch(
            "CREATE TABLE IF NOT EXISTS releve_photos (
               couche TEXT NOT NULL, fid INTEGER NOT NULL, champ TEXT NOT NULL,
               nom TEXT NOT NULL, contenu BLOB NOT NULL,
               PRIMARY KEY (couche, fid, champ))",
        )
        .context("table des photos")?;
        Ok(Projet {
            conn,
            chemin: chemin.to_path_buf(),
        })
    }

    pub fn couche(&self, nom: &str) -> Result<Couche> {
        let def: String = self
            .conn
            .query_row(
                "SELECT definition FROM releve_couches WHERE nom = ?1",
                [nom],
                |r| r.get(0),
            )
            .optional()?
            .ok_or_else(|| anyhow!("couche « {nom} » inconnue"))?;
        Ok(serde_json::from_str(&def)?)
    }

    /// Couches du projet, avec leur nombre d'objets.
    pub fn couches(&self) -> Result<Vec<Value>> {
        let mut st = self
            .conn
            .prepare("SELECT definition FROM releve_couches ORDER BY cree")?;
        let defs: Vec<String> = st
            .query_map([], |r| r.get(0))?
            .collect::<rusqlite::Result<_>>()?;
        defs.iter()
            .map(|d| {
                let c: Couche = serde_json::from_str(d)?;
                let n: i64 = self.conn.query_row(
                    &format!("SELECT count(*) FROM \"{}\"", c.nom),
                    [],
                    |r| r.get(0),
                )?;
                let mut v = serde_json::to_value(&c)?;
                v["objets"] = json!(n);
                Ok(v)
            })
            .collect()
    }

    pub fn creer_couche(&mut self, c: &Couche) -> Result<()> {
        c.valider()?;
        let tx = self.conn.transaction()?;
        let exists: Option<String> = tx
            .query_row(
                "SELECT name FROM sqlite_master WHERE lower(name) = ?1",
                [&c.nom],
                |r| r.get(0),
            )
            .optional()?;
        if exists.is_some() {
            bail!("la couche « {} » existe déjà", c.nom);
        }
        let mut cols = vec![
            "fid INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL".to_string(),
            "geom BLOB".to_string(),
        ];
        cols.extend(
            c.champs
                .iter()
                .map(|f| format!("\"{}\" {}", f.nom, f.genre.sql())),
        );
        cols.extend(QUALITE.iter().map(|(n, t)| format!("\"{n}\" {t}")));
        tx.execute_batch(&format!(
            "CREATE TABLE \"{}\" ({});",
            c.nom,
            cols.join(", ")
        ))?;
        tx.execute(
            "INSERT INTO gpkg_contents (table_name, data_type, identifier, description, last_change, srs_id)
             VALUES (?1, 'features', ?1, ?2, ?3, ?4)",
            params![c.nom, c.titre.clone().unwrap_or_default(), maintenant(), SRS],
        )?;
        tx.execute(
            "INSERT INTO gpkg_geometry_columns VALUES (?1, 'geom', ?2, ?3, 0, 0)",
            params![c.nom, c.geometrie.gpkg(), SRS],
        )?;
        tx.execute(
            "INSERT INTO releve_couches VALUES (?1, ?2, ?3)",
            params![c.nom, serde_json::to_string(c)?, maintenant()],
        )?;
        tx.commit()?;
        Ok(())
    }

    /// Ajoute un objet : un point moyenné (couche de points) ou ses sommets (ligne, surface).
    /// Un sommet refusé par les règles de qualité refuse l'objet : rien n'est écrit.
    pub fn ajouter(
        &mut self,
        couche: &str,
        sommets: &[Moyenne],
        attrs: &Map<String, Value>,
        base: &Base,
        accepter_refus: bool,
    ) -> Result<i64> {
        let c = self.couche(couche)?;
        if sommets.len() < c.geometrie.sommets_min() {
            bail!(
                "{} : {} point(s) au moins",
                c.geometrie.gpkg(),
                c.geometrie.sommets_min()
            );
        }
        if c.geometrie == Geometrie::Point && sommets.len() != 1 {
            bail!("un point, un seul sommet");
        }
        if !accepter_refus {
            if let Some((i, s)) = sommets
                .iter()
                .enumerate()
                .find(|(_, s)| !s.refus.is_empty())
            {
                bail!(
                    "{}refusé : {}",
                    if sommets.len() > 1 {
                        format!("sommet {} ", i + 1)
                    } else {
                        String::new()
                    },
                    s.refus.join(" ; ")
                );
            }
        }
        let mut attrs = attrs.clone();
        let mut photos_brut = Vec::new();
        for f in &c.champs {
            if !matches!(f.genre, TypeChamp::Photo) {
                continue;
            }
            let Some(Value::Object(o)) = attrs.get(&f.nom).cloned() else {
                continue;
            };
            let nom = nom_photo(o.get("nom").and_then(Value::as_str).unwrap_or("photo.bin"));
            let b64 = o
                .get("contenu_base64")
                .and_then(Value::as_str)
                .ok_or_else(|| anyhow!("photo « {} » : contenu_base64 attendu", f.nom))?;
            let octets =
                b64_decode(b64).with_context(|| format!("photo « {} » illisible", f.nom))?;
            photos_brut.push((f.nom.clone(), nom, octets));
            attrs.insert(f.nom.clone(), Value::String("en-cours".into()));
        }
        for k in attrs.keys() {
            if !c.champs.iter().any(|f| &f.nom == k) {
                bail!("champ « {k} » inconnu de la couche « {couche} »");
            }
        }
        let vals: Vec<rusqlite::types::Value> = c
            .champs
            .iter()
            .map(|f| c.valeur(&attrs, f))
            .collect::<Result<_>>()?;
        let pts: Vec<(f64, f64)> = sommets.iter().map(|s| (s.lon, s.lat)).collect();
        let env = (c.geometrie != Geometrie::Point).then(|| {
            let (mut a, mut b, mut cc, mut d) = (f64::MAX, f64::MIN, f64::MAX, f64::MIN);
            for (x, y) in &pts {
                a = a.min(*x);
                b = b.max(*x);
                cc = cc.min(*y);
                d = d.max(*y);
            }
            [a, b, cc, d]
        });
        let geom = gpkg_geom(&wkb(c.geometrie, &pts), env);
        let (long, aire) = mesures(c.geometrie, &pts);
        // Résumé de qualité : premier sommet pour la position, pire qualité, plus grandes
        // dispersions et précisions.
        let s0 = &sommets[0];
        let pl = Projection::Lambert93.forward(s0.lat, s0.lon);
        let ngf = altitude_ngf(s0.lat, s0.lon, s0.h);
        let maxo =
            |f: &dyn Fn(&Moyenne) -> Option<f64>| sommets.iter().filter_map(f).reduce(f64::max);
        let pire = sommets
            .iter()
            .map(|s| s.qualite.clone())
            .min_by_key(|q| match q.as_str() {
                "fixed" => 5,
                "float" => 4,
                "dgnss" => 3,
                "autonomous" => 2,
                _ => 1,
            })
            .unwrap_or_default();
        let epoques: usize = sommets.iter().map(|s| s.epoques).sum();
        let recues: usize = sommets.iter().map(|s| s.epoques_recues).sum();
        let fixes: f64 = sommets
            .iter()
            .map(|s| s.part_fixe * s.epoques_recues as f64)
            .sum();
        let qual: Vec<rusqlite::types::Value> = {
            use rusqlite::types::Value as V;
            let f = |v: Option<f64>| v.map_or(V::Null, V::Real);
            vec![
                V::Text(maintenant()),
                V::Real(s0.lat),
                V::Real(s0.lon),
                f(r(s0.h, 4)),
                V::Real((pl.e * 1000.0).round() / 1000.0),
                V::Real((pl.n * 1000.0).round() / 1000.0),
                f(r(ngf.and_then(|a| a.h), 4)),
                ngf.map_or(V::Null, |a| {
                    V::Text(format!("{} ({})", a.systeme, a.grille))
                }),
                V::Real(s0.hauteur_instrument),
                V::Text(pire),
                V::Integer(epoques as i64),
                V::Integer(if recues > 0 {
                    (100.0 * fixes / recues as f64).round() as i64
                } else {
                    0
                }),
                f(r(maxo(&|s| s.ecart_e), 4)),
                f(r(maxo(&|s| s.ecart_n), 4)),
                f(r(maxo(&|s| s.ecart_u), 4)),
                f(r(maxo(&|s| s.sigma_h), 4)),
                f(r(maxo(&|s| s.sigma_v), 4)),
                f(r(maxo(&|s| s.age_max_s), 1)),
                f(r(
                    sommets.iter().filter_map(|s| s.satellites).reduce(f64::min),
                    1,
                )),
                base.point_de_montage.clone().map_or(V::Null, V::Text),
                base.id.map_or(V::Null, |i| V::Integer(i as i64)),
                V::Text(crate::REPERE.into()),
                f(r(long, 3)),
                f(r(aire, 2)),
            ]
        };
        let names: Vec<String> = c
            .champs
            .iter()
            .map(|f| format!("\"{}\"", f.nom))
            .chain(QUALITE.iter().map(|(n, _)| format!("\"{n}\"")))
            .collect();
        let marks: Vec<String> = (0..names.len() + 1)
            .map(|i| format!("?{}", i + 1))
            .collect();
        let mut all = vec![rusqlite::types::Value::Blob(geom)];
        all.extend(vals);
        all.extend(qual);
        // SAVEPOINT : l'import CSV a déjà ouvert BEGIN. Un second BEGIN échoue.
        let tx = self.conn.savepoint()?;
        tx.execute(
            &format!(
                "INSERT INTO \"{couche}\" (geom, {}) VALUES ({})",
                names.join(", "),
                marks.join(", ")
            ),
            rusqlite::params_from_iter(all),
        )?;
        let fid = tx.last_insert_rowid();
        if c.geometrie != Geometrie::Point {
            for (i, s) in sommets.iter().enumerate() {
                let p = Projection::Lambert93.forward(s.lat, s.lon);
                let a = altitude_ngf(s.lat, s.lon, s.h).and_then(|a| a.h);
                tx.execute(
                    "INSERT INTO releve_sommets VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14)",
                    params![
                        couche, fid, i as i64, s.lat, s.lon, r(s.h, 4), r(Some(p.e), 3), r(Some(p.n), 3),
                        r(a, 4), s.qualite, s.epoques as i64, r(s.sigma_h, 4), r(s.sigma_v, 4), r(s.age_max_s, 1)
                    ],
                )?;
            }
        }
        tx.execute(
            "UPDATE gpkg_contents SET last_change = ?1 WHERE table_name = ?2",
            params![maintenant(), couche],
        )?;
        for (champ, nom, octets) in &photos_brut {
            let rel = format!("photos/{couche}-{fid}-{champ}-{nom}");
            tx.execute(
                "INSERT INTO releve_photos (couche, fid, champ, nom, contenu) VALUES (?1, ?2, ?3, ?4, ?5)",
                params![couche, fid, champ, rel, octets],
            )?;
            tx.execute(
                &format!("UPDATE \"{couche}\" SET \"{champ}\" = ?1 WHERE fid = ?2"),
                params![rel, fid],
            )?;
        }
        tx.commit()?;
        if let Some(dir) = self.chemin.parent() {
            for (champ, nom, octets) in &photos_brut {
                let rel = format!("photos/{couche}-{fid}-{champ}-{nom}");
                let path = dir.join(&rel);
                if let Some(parent) = path.parent() {
                    std::fs::create_dir_all(parent)?;
                    std::fs::write(path, octets)?;
                }
            }
        }
        Ok(fid)
    }

    pub fn supprimer(&mut self, couche: &str, fid: i64) -> Result<bool> {
        self.couche(couche)?;
        let tx = self.conn.transaction()?;
        let n = tx.execute(&format!("DELETE FROM \"{couche}\" WHERE fid = ?1"), [fid])?;
        tx.execute(
            "DELETE FROM releve_sommets WHERE couche = ?1 AND fid = ?2",
            params![couche, fid],
        )?;
        tx.execute(
            "DELETE FROM releve_photos WHERE couche = ?1 AND fid = ?2",
            params![couche, fid],
        )?;
        tx.commit()?;
        Ok(n > 0)
    }

    /// Objets d'une couche : identifiant, coordonnées (longitude, latitude), attributs et
    /// colonnes de qualité.
    pub fn objets(&self, couche: &str) -> Result<Vec<Value>> {
        let c = self.couche(couche)?;
        let mut st = self
            .conn
            .prepare(&format!("SELECT * FROM \"{couche}\" ORDER BY fid"))?;
        let cols: Vec<String> = st.column_names().map(|s| s.to_string()).collect();
        let rows = st.query_map([], |row| {
            let mut m = Map::new();
            let mut geom = Vec::new();
            for (i, name) in cols.iter().enumerate() {
                use rusqlite::types::ValueRef as R;
                let v = match row.get_ref(i)? {
                    R::Null => Value::Null,
                    R::Integer(x) => json!(x),
                    R::Real(x) => json!(x),
                    R::Text(t) => json!(String::from_utf8_lossy(t)),
                    R::Blob(b) => {
                        geom = b.to_vec();
                        continue;
                    }
                };
                m.insert(name.clone(), v);
            }
            Ok((m, geom))
        })?;
        let mut out = Vec::new();
        for row in rows {
            let (mut m, geom) = row?;
            let pts = lire_geom(&geom)?;
            // Cases : vrai ou faux, pas 0 ou 1.
            for f in &c.champs {
                if f.genre == TypeChamp::Case {
                    if let Some(v) = m.get_mut(&f.nom) {
                        if let Some(i) = v.as_i64() {
                            *v = Value::Bool(i != 0);
                        }
                    }
                }
            }
            let fid = m.remove("fid").unwrap_or(Value::Null);
            out.push(json!({
                "fid": fid,
                "geometrie": c.geometrie,
                "coordonnees": pts.iter().map(|(x, y)| [*x, *y]).collect::<Vec<_>>(),
                "proprietes": m,
            }));
        }
        Ok(out)
    }

    /// Export GeoJSON (RFC 7946 : longitude, latitude ; le repère RGF93 v2b est dit dans les
    /// propriétés, l'écart avec WGS 84 étant de l'ordre du mètre en 2026).
    pub fn geojson(&self, couche: &str) -> Result<String> {
        let features: Vec<Value> = self
            .objets(couche)?
            .into_iter()
            .map(|o| {
                let pts: Vec<Value> = o["coordonnees"].as_array().cloned().unwrap_or_default();
                let geometry = match o["geometrie"].as_str() {
                    Some("point") => json!({"type": "Point", "coordinates": pts[0]}),
                    Some("ligne") => json!({"type": "LineString", "coordinates": pts}),
                    _ => {
                        let mut ring = pts.clone();
                        ring.push(pts[0].clone());
                        json!({"type": "Polygon", "coordinates": [ring]})
                    }
                };
                let mut props = o["proprietes"].clone();
                props["fid"] = o["fid"].clone();
                json!({"type": "Feature", "geometry": geometry, "properties": props})
            })
            .collect();
        Ok(serde_json::to_string_pretty(
            &json!({"type": "FeatureCollection", "name": couche, "features": features}),
        )? + "\n")
    }

    /// Export CSV (« ; », point décimal) : attributs puis qualité, Lambert-93 et altitude NGF.
    pub fn csv(&self, couche: &str) -> Result<String> {
        let c = self.couche(couche)?;
        let mut head: Vec<String> = vec!["fid".into()];
        head.extend(c.champs.iter().map(|f| f.nom.clone()));
        head.extend(QUALITE.iter().map(|(n, _)| n.to_string()));
        let mut s = head.join(";") + "\r\n";
        for o in self.objets(couche)? {
            let p = &o["proprietes"];
            let cells: Vec<String> = head
                .iter()
                .map(|h| {
                    let v = if h == "fid" { &o["fid"] } else { &p[h] };
                    match v {
                        Value::Null => String::new(),
                        Value::String(t) => cellule(t),
                        o => o.to_string(),
                    }
                })
                .collect();
            s += &(cells.join(";") + "\r\n");
        }
        Ok(s)
    }

    /// Photos de la couche, prêtes à voyager avec un export (nom relatif et octets).
    pub fn photos(&self, couche: &str) -> Result<Vec<(String, Vec<u8>)>> {
        self.couche(couche)?;
        let mut st = self.conn.prepare(
            "SELECT nom, contenu FROM releve_photos WHERE couche = ?1 ORDER BY fid, champ",
        )?;
        let rows = st.query_map([couche], |r| {
            Ok((r.get::<_, String>(0)?, r.get::<_, Vec<u8>>(1)?))
        })?;
        rows.collect::<rusqlite::Result<_>>().map_err(Into::into)
    }

    /// KML 2.2. Coordonnées longitude, latitude, altitude. Le repère est dit dans le dossier.
    pub fn kml(&self, couche: &str) -> Result<String> {
        let mut s = format!(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n\
             <kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><name>{}</name>\n\
             <description>RGF93 v2b, proche de WGS 84 à environ un mètre</description>\n",
            xml_texte(couche)
        );
        for o in self.objets(couche)? {
            let pts = o["coordonnees"].as_array().cloned().unwrap_or_default();
            let coords: Vec<String> = pts
                .iter()
                .map(|p| {
                    let lon = p.get(0).and_then(Value::as_f64).unwrap_or(0.0);
                    let lat = p.get(1).and_then(Value::as_f64).unwrap_or(0.0);
                    let z = o["proprietes"]["altitude_m"].as_f64().unwrap_or(0.0);
                    format!("{lon},{lat},{z}")
                })
                .collect();
            if coords.is_empty() {
                continue;
            }
            let nom = format!("objet {}", o["fid"]);
            let geom = match o["geometrie"].as_str() {
                Some("point") => format!("<Point><coordinates>{}</coordinates></Point>", coords[0]),
                Some("ligne") => {
                    format!(
                        "<LineString><coordinates>{}</coordinates></LineString>",
                        coords.join(" ")
                    )
                }
                _ => format!(
                    "<Polygon><outerBoundaryIs><LinearRing><coordinates>{} {}</coordinates></LinearRing></outerBoundaryIs></Polygon>",
                    coords.join(" "),
                    coords[0]
                ),
            };
            s.push_str(&format!(
                "<Placemark><name>{}</name>{}</Placemark>\n",
                xml_texte(&nom),
                geom
            ));
        }
        s.push_str("</Document></kml>\n");
        Ok(s)
    }

    /// DXF ASCII (R12), entités dans le plan Lambert-93. Pas de bibliothèque : le texte suffit.
    pub fn dxf(&self, couche: &str) -> Result<String> {
        let calque = if couche.bytes().all(|b| b.is_ascii_graphic()) && couche.len() <= 31 {
            couche.to_string()
        } else {
            "0".into()
        };
        let mut s = String::from("0\r\nSECTION\r\n2\r\nENTITIES\r\n");
        for o in self.objets(couche)? {
            let props = &o["proprietes"];
            let z = props["altitude_m"].as_f64().unwrap_or(0.0);
            let vide = Vec::new();
            let pts: Vec<(f64, f64)> = o["coordonnees"]
                .as_array()
                .unwrap_or(&vide)
                .iter()
                .filter_map(|p| {
                    let lon = p.get(0)?.as_f64()?;
                    let lat = p.get(1)?.as_f64()?;
                    let pl = Projection::Lambert93.forward(lat, lon);
                    Some((pl.e, pl.n))
                })
                .collect();
            if pts.is_empty() {
                continue;
            }
            match o["geometrie"].as_str() {
                Some("point") => {
                    s.push_str(&dxf_point(&calque, pts[0].0, pts[0].1, z));
                }
                _ => {
                    let mut anneau = pts.clone();
                    if o["geometrie"].as_str() != Some("ligne") {
                        anneau.push(pts[0]);
                    }
                    for w in anneau.windows(2) {
                        s.push_str(&dxf_ligne(&calque, w[0], w[1], z));
                    }
                }
            }
        }
        s.push_str("0\r\nENDSEC\r\n0\r\nEOF\r\n");
        Ok(s)
    }

    /// Points à implanter, lus dans un CSV. La première ligne nomme les colonnes.
    /// `champ_nom` : attribut texte de la couche qui reçoit la colonne du nom, s'il y en a une.
    pub fn importer_csv(
        &mut self,
        couche: &str,
        texte: &str,
        import: ImportCsv<'_>,
    ) -> Result<usize> {
        let ImportCsv {
            projection,
            colonne_e,
            colonne_n,
            colonne_alt,
            colonne_nom,
            champ_nom,
        } = import;
        let c = self.couche(couche)?;
        if c.geometrie != Geometrie::Point {
            bail!("l'import concerne une couche de points");
        }
        let (sep, lignes) = lire_csv(texte)?;
        let head = lignes.first().ok_or_else(|| anyhow!("CSV vide"))?;
        let col = |nom: &str| {
            head.iter()
                .position(|h| h == nom)
                .ok_or_else(|| anyhow!("colonne « {nom} » absente"))
        };
        let ie = col(colonne_e)?;
        let in_ = col(colonne_n)?;
        let ia = colonne_alt.map(col).transpose()?;
        let inom = colonne_nom.map(col).transpose()?;
        // Tout est lu et contrôlé avant la première écriture : une ligne fausse
        // ne laisse pas les précédentes dans la couche.
        struct Pret {
            lat: f64,
            lon: f64,
            alt: Option<f64>,
            attrs: Map<String, Value>,
        }
        let mut prets = Vec::new();
        for (i, ligne) in lignes.iter().enumerate().skip(1) {
            let numero = i + 1;
            if ligne.iter().all(|c| c.is_empty()) {
                continue;
            }
            let lire = |idx: usize| -> Result<f64> {
                nombre_csv(cellule_csv(ligne, idx)?, sep)
                    .map_err(|e| anyhow!("ligne {numero} : {e}"))
            };
            let e = lire(ie)?;
            let nord = lire(in_)?;
            let (lat, lon) = projection.inverse(e, nord);
            if !(lat.is_finite()
                && lon.is_finite()
                && (41.0..=52.0).contains(&lat)
                && (-6.0..=11.0).contains(&lon))
            {
                bail!(
                    "ligne {numero} : {e} ; {nord} hors de l'emprise de {} (France métropolitaine)",
                    projection.name()
                );
            }
            let alt = match ia {
                Some(i) => Some(lire(i)?),
                None => None,
            };
            let mut attrs = Map::new();
            if let (Some(i), Some(champ)) = (inom, champ_nom) {
                attrs.insert(
                    champ.to_string(),
                    Value::String(cellule_csv(ligne, i)?.to_string()),
                );
            }
            prets.push(Pret {
                lat,
                lon,
                alt,
                attrs,
            });
        }
        self.conn
            .execute_batch("BEGIN")
            .context("début de l'import")?;
        let mut n = 0usize;
        let mut erreur = None;
        for pret in &prets {
            match self.poser_importe(couche, pret.lat, pret.lon, pret.alt, &pret.attrs) {
                Ok(()) => n += 1,
                Err(e) => {
                    erreur = Some(e);
                    break;
                }
            }
        }
        match erreur {
            None => {
                self.conn
                    .execute_batch("COMMIT")
                    .context("fin de l'import")?;
                Ok(n)
            }
            Some(e) => {
                let _ = self.conn.execute_batch("ROLLBACK");
                Err(e)
            }
        }
    }

    /// Un point d'import, dans la transaction ouverte par `importer_csv`.
    fn poser_importe(
        &mut self,
        couche: &str,
        lat: f64,
        lon: f64,
        alt: Option<f64>,
        attrs: &Map<String, Value>,
    ) -> Result<()> {
        let sommet = crate::moyenne::Moyenne {
            lat,
            lon,
            h: None,
            hauteur_instrument: 0.0,
            epoques_recues: 0,
            epoques: 0,
            part_fixe: 0.0,
            qualite: "importe".into(),
            ecart_e: None,
            ecart_n: None,
            ecart_u: None,
            sigma_h: None,
            sigma_v: None,
            age_max_s: None,
            satellites: None,
            refus: Vec::new(),
        };
        let fid = self.ajouter(couche, &[sommet], attrs, &Base::default(), true)?;
        let pl = Projection::Lambert93.forward(lat, lon);
        self.conn.execute(
            &format!(
                "UPDATE \"{couche}\" SET e_l93 = ?1, n_l93 = ?2, altitude_m = ?3,
                 systeme_altitude = ?4, qualite = 'importe' WHERE fid = ?5"
            ),
            params![
                (pl.e * 1000.0).round() / 1000.0,
                (pl.n * 1000.0).round() / 1000.0,
                alt,
                if alt.is_some() { "NGF (import)" } else { "" },
                fid
            ],
        )?;
        Ok(())
    }
}

/// Cellule CSV : guillemets si besoin ; un texte commençant par = + - @ est neutralisé pour les
/// tableurs (comme `Survey.cell`).
fn nom_photo(s: &str) -> String {
    let t: String = s
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || c == '.' || c == '-' || c == '_' {
                c
            } else {
                '_'
            }
        })
        .take(40)
        .collect();
    if t.is_empty() || t.starts_with('.') {
        "photo.bin".into()
    } else {
        t
    }
}

pub(crate) fn encoder_base64(data: &[u8]) -> String {
    b64_encode(data)
}

fn b64_encode(data: &[u8]) -> String {
    const A: &[u8] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut s = String::new();
    for chunk in data.chunks(3) {
        let b0 = chunk[0];
        let b1 = chunk.get(1).copied().unwrap_or(0);
        let b2 = chunk.get(2).copied().unwrap_or(0);
        let n = ((b0 as u32) << 16) | ((b1 as u32) << 8) | b2 as u32;
        s.push(A[((n >> 18) & 63) as usize] as char);
        s.push(A[((n >> 12) & 63) as usize] as char);
        s.push(if chunk.len() > 1 {
            A[((n >> 6) & 63) as usize] as char
        } else {
            '='
        });
        s.push(if chunk.len() > 2 {
            A[(n & 63) as usize] as char
        } else {
            '='
        });
    }
    s
}

fn b64_decode(s: &str) -> Result<Vec<u8>> {
    fn val(c: u8) -> Result<u8> {
        Ok(match c {
            b'A'..=b'Z' => c - b'A',
            b'a'..=b'z' => c - b'a' + 26,
            b'0'..=b'9' => c - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => bail!("caractère base64 inattendu"),
        })
    }
    let bytes: Vec<u8> = s.bytes().filter(|c| !c.is_ascii_whitespace()).collect();
    if bytes.is_empty() || !bytes.len().is_multiple_of(4) {
        bail!("base64 incomplet");
    }
    let mut out = Vec::new();
    for chunk in bytes.chunks(4) {
        let (a, b) = (val(chunk[0])?, val(chunk[1])?);
        let c_pad = chunk[2] == b'=';
        let d_pad = chunk[3] == b'=';
        let c = if c_pad { 0 } else { val(chunk[2])? };
        let d = if d_pad { 0 } else { val(chunk[3])? };
        let n = ((a as u32) << 18) | ((b as u32) << 12) | ((c as u32) << 6) | d as u32;
        out.push((n >> 16) as u8);
        if !c_pad {
            out.push((n >> 8) as u8);
        }
        if !d_pad {
            out.push(n as u8);
        }
    }
    Ok(out)
}

fn xml_texte(s: &str) -> String {
    s.replace('&', "&amp;")
        .replace('<', "&lt;")
        .replace('>', "&gt;")
        .replace('"', "&quot;")
}

fn dxf_point(calque: &str, e: f64, n: f64, z: f64) -> String {
    format!("0\r\nPOINT\r\n8\r\n{calque}\r\n10\r\n{e}\r\n20\r\n{n}\r\n30\r\n{z}\r\n")
}

fn dxf_ligne(calque: &str, a: (f64, f64), b: (f64, f64), z: f64) -> String {
    format!(
        "0\r\nLINE\r\n8\r\n{calque}\r\n10\r\n{}\r\n20\r\n{}\r\n30\r\n{z}\r\n11\r\n{}\r\n21\r\n{}\r\n31\r\n{z}\r\n",
        a.0, a.1, b.0, b.1
    )
}

fn lire_csv(texte: &str) -> Result<(char, Vec<Vec<String>>)> {
    let brutes: Vec<&str> = texte
        .lines()
        .map(str::trim)
        .filter(|l| !l.is_empty())
        .collect();
    let premiere = brutes.first().copied().ok_or_else(|| anyhow!("CSV vide"))?;
    let premiere = premiere.strip_prefix('\u{feff}').unwrap_or(premiere);
    let sep = if premiere.contains(';') { ';' } else { ',' };
    let mut lignes = vec![decouper_csv(premiere, sep)];
    for l in brutes.iter().skip(1) {
        lignes.push(decouper_csv(l, sep));
    }
    Ok((sep, lignes))
}

fn decouper_csv(ligne: &str, sep: char) -> Vec<String> {
    let mut out = Vec::new();
    let mut cur = String::new();
    let mut guillemets = false;
    for c in ligne.chars() {
        if c == '"' {
            guillemets = !guillemets;
        } else if c == sep && !guillemets {
            out.push(cur.trim().to_string());
            cur.clear();
        } else {
            cur.push(c);
        }
    }
    out.push(cur.trim().to_string());
    out
}

fn cellule_csv(ligne: &[String], i: usize) -> Result<&str> {
    ligne
        .get(i)
        .map(String::as_str)
        .ok_or_else(|| anyhow!("colonne {i} absente de la ligne"))
}

fn nombre_csv(s: &str, sep: char) -> Result<f64> {
    let t = if sep == ';' {
        s.replace(',', ".")
    } else {
        s.to_string()
    };
    let v: f64 = t
        .trim()
        .parse()
        .map_err(|_| anyhow!("« {s} » n'est pas un nombre"))?;
    if !v.is_finite() {
        bail!("« {s} » n'est pas un nombre fini");
    }
    Ok(v)
}

fn cellule(t: &str) -> String {
    let mut s = t.to_string();
    if s.starts_with(['=', '+', '-', '@']) {
        s.insert(0, '\'');
    }
    if s.contains([';', '"', '\n', '\r']) {
        format!("\"{}\"", s.replace('"', "\"\""))
    } else {
        s
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::geodesie::Projection;
    use crate::moyenne::{moyenne, Epoque, Regles};

    fn point(lat: f64, lon: f64, h: f64) -> Moyenne {
        let e = Epoque {
            lat,
            lon,
            h: Some(h),
            qualite: "fixed".into(),
            sigma_lat: Some(0.006),
            sigma_lon: Some(0.008),
            sigma_h: Some(0.015),
            age: Some(1.0),
            satellites: Some(22),
        };
        moyenne(&vec![e; 6], 2.0, &Regles::default()).unwrap()
    }

    fn bornes() -> Couche {
        serde_json::from_value(json!({
            "nom": "bornes", "titre": "Bornes", "geometrie": "point",
            "champs": [
                {"nom": "numero", "type": "texte", "obligatoire": true},
                {"nom": "etat", "type": "liste", "valeurs": ["bon", "abîmé"]},
                {"nom": "profondeur", "type": "nombre"},
                {"nom": "trouvee", "type": "case"},
                {"nom": "visite", "type": "date"}
            ]
        }))
        .unwrap()
    }

    /// Dates acceptées par un champ « date » (`%Y-%m-%d`), figées avant le remplacement de
    /// chrono par time : même souplesse qu'avant (zéros facultatifs, espaces en tête).
    #[test]
    fn champ_date_accepte_les_memes_textes() {
        let c = bornes();
        let champ = c.champs.iter().find(|f| f.nom == "visite").unwrap();
        let lire = |s: &str| c.valeur(json!({"visite": s}).as_object().unwrap(), champ);
        for ok in [
            "2026-11-05",
            "2026-1-5",
            " 2026-11-05",
            "2024-02-29",
            "0000-01-01",
            "-0001-01-01",
            "+12026-01-01",
        ] {
            assert_eq!(
                lire(ok).unwrap(),
                rusqlite::types::Value::Text(ok.into()),
                "{ok:?}"
            );
        }
        for ko in [
            "2026-11-05 ",
            "2026-11-05x",
            "2026-02-29",
            "2026-00-10",
            "20261105",
            "05/11/2026",
            "abcd-ef-gh",
        ] {
            assert!(lire(ko).is_err(), "{ko:?}");
        }
    }

    #[test]
    fn horodatage_des_objets() {
        let t = maintenant();
        assert_eq!(t.len(), 24, "{t}");
        assert!(
            t.ends_with('Z') && t.as_bytes()[10] == b'T' && t.as_bytes()[19] == b'.',
            "{t}"
        );
        assert!(t.as_str() >= "2026-11-25T00:00:00.000Z", "{t}");
    }

    #[test]
    fn projet_couches_objets_et_exports() {
        let d = tempfile::tempdir().unwrap();
        let path = d.path().join("releve.gpkg");
        let mut p = Projet::ouvrir(&path).unwrap();
        p.creer_couche(&bornes()).unwrap();
        assert!(p
            .creer_couche(&bornes())
            .unwrap_err()
            .to_string()
            .contains("existe déjà"));
        let attrs = json!({"numero": "B12", "etat": "bon", "profondeur": "0,35", "trouvee": true,
                           "visite": "2026-11-05"});
        let base = Base {
            point_de_montage: Some("STN".into()),
            id: Some(42),
        };
        let fid = p
            .ajouter(
                "bornes",
                &[point(46.5, 3.0, 302.0)],
                attrs.as_object().unwrap(),
                &base,
                false,
            )
            .unwrap();
        assert_eq!(fid, 1);
        // Champ obligatoire absent, valeur hors liste, champ inconnu : refusés.
        for (a, mot) in [
            (json!({"etat": "bon"}), "obligatoire"),
            (json!({"numero": "1", "etat": "neuf"}), "liste"),
            (json!({"numero": "1", "couleur": "rouge"}), "inconnu"),
            (json!({"numero": "1", "visite": "05/11/2026"}), "visite"),
        ] {
            let e = p
                .ajouter(
                    "bornes",
                    &[point(46.5, 3.0, 300.0)],
                    a.as_object().unwrap(),
                    &base,
                    false,
                )
                .unwrap_err();
            assert!(e.to_string().contains(mot), "{a} : {e}");
        }
        // Point refusé par la qualité : rien n'est écrit, sauf choix contraire.
        let mut flottant = point(46.5, 3.0, 300.0);
        flottant
            .refus
            .push("aucune époque en RTK fixe sur 6".into());
        let a = json!({"numero": "B13"});
        let e = p
            .ajouter(
                "bornes",
                &[flottant.clone()],
                a.as_object().unwrap(),
                &base,
                false,
            )
            .unwrap_err();
        assert!(e.to_string().contains("refusé"), "{e}");
        p.ajouter("bornes", &[flottant], a.as_object().unwrap(), &base, true)
            .unwrap();

        let objs = p.objets("bornes").unwrap();
        assert_eq!(objs.len(), 2);
        let o = &objs[0]["proprietes"];
        assert_eq!(o["numero"], "B12");
        assert_eq!(o["profondeur"], 0.35);
        assert_eq!(o["trouvee"], true);
        assert_eq!(o["e_l93"], 700000.0);
        assert_eq!(o["n_l93"], 6600000.0);
        assert_eq!(o["h_ellipsoide_m"], 300.0, "hauteur d'instrument retirée");
        assert!((o["altitude_m"].as_f64().unwrap() - (300.0 - 48.153)).abs() < 1e-9);
        assert_eq!(o["systeme_altitude"], "NGF-IGN69 (RAF20)");
        assert_eq!(o["sigma_plan_m"], 0.01);
        assert_eq!(
            (o["base"].as_str(), o["base_id"].as_i64()),
            (Some("STN"), Some(42))
        );
        assert_eq!(o["repere"], "RGF93 v2b");
        assert_eq!(objs[0]["coordonnees"][0], json!([3.0, 46.5]));

        let gj: Value = serde_json::from_str(&p.geojson("bornes").unwrap()).unwrap();
        assert_eq!(
            gj["features"][0]["geometry"]["coordinates"],
            json!([3.0, 46.5])
        );
        let csv = p.csv("bornes").unwrap();
        let lines: Vec<&str> = csv.lines().collect();
        assert!(
            lines[0].starts_with("fid;numero;etat;profondeur;trouvee;visite;horodatage;lat;lon;")
        );
        assert!(
            lines[1].starts_with("1;B12;bon;0.35;true;2026-11-05;"),
            "{}",
            lines[1]
        );
        assert!(p.supprimer("bornes", 2).unwrap());
        assert!(!p.supprimer("bornes", 2).unwrap());
        drop(p);
        // Réouverture : les couches sont là.
        let p = Projet::ouvrir(&path).unwrap();
        let cs = p.couches().unwrap();
        assert_eq!((cs.len(), cs[0]["objets"].as_i64()), (1, Some(1)));
        // Un fichier SQLite quelconque n'est pas un projet, et il n'est pas ouvert.
        let other = d.path().join("autre.sqlite");
        Connection::open(&other)
            .unwrap()
            .execute_batch("CREATE TABLE t (a)")
            .unwrap();
        let avant = std::fs::read(&other).unwrap();
        let err = match Projet::ouvrir(&other) {
            Err(e) => e.to_string(),
            Ok(_) => panic!("autre.sqlite a été ouvert"),
        };
        assert!(
            err.contains("identifiant d'application GeoPackage"),
            "{err}"
        );
        assert_eq!(std::fs::read(&other).unwrap(), avant);
        assert!(!chemin_compagnon(&other, "-shm").exists());
    }

    #[test]
    fn wal_taille_de_page_differente_refusee_sans_ouvrir() {
        let d = tempfile::tempdir().unwrap();
        let path = d.path().join("releve.gpkg");
        drop(Projet::ouvrir(&path).unwrap());
        let avant = std::fs::read(&path).unwrap();
        let page = taille_page_base(&avant).unwrap();
        let mut wal = vec![0u8; 32];
        let autre: u32 = if page == 4096 { 8192 } else { 4096 };
        wal[8..12].copy_from_slice(&autre.to_be_bytes());
        let wal_path = chemin_compagnon(&path, "-wal");
        std::fs::write(&wal_path, &wal).unwrap();
        let err = match Projet::ouvrir(&path) {
            Err(e) => e.to_string(),
            Ok(_) => panic!("le -wal de taille différente a été ouvert"),
        };
        assert!(err.contains("taille de page"), "{err}");
        assert!(err.contains("ouverture refusée"), "{err}");
        assert_eq!(std::fs::read(&path).unwrap(), avant);
        assert_eq!(std::fs::read(&wal_path).unwrap(), wal);
        assert!(!chemin_compagnon(&path, "-shm").exists());
    }

    #[test]
    fn entete_illisible_refuse_sans_ouvrir() {
        let d = tempfile::tempdir().unwrap();
        let court = d.path().join("court.gpkg");
        std::fs::write(&court, b"SQLite format 3").unwrap();
        let err = match Projet::ouvrir(&court) {
            Err(e) => e.to_string(),
            Ok(_) => panic!("l'en-tête court a été ouvert"),
        };
        assert!(err.contains("illisible"), "{err}");
        assert_eq!(std::fs::read(&court).unwrap(), b"SQLite format 3");

        let path = d.path().join("releve.gpkg");
        drop(Projet::ouvrir(&path).unwrap());
        let avant = std::fs::read(&path).unwrap();
        let wal_path = chemin_compagnon(&path, "-wal");
        std::fs::write(&wal_path, [0u8; 8]).unwrap();
        let err = match Projet::ouvrir(&path) {
            Err(e) => e.to_string(),
            Ok(_) => panic!("le -wal illisible a été ouvert"),
        };
        assert!(err.contains("illisible"), "{err}");
        assert_eq!(std::fs::read(&path).unwrap(), avant);
        assert_eq!(std::fs::read(&wal_path).unwrap(), [0u8; 8]);
        assert!(!chemin_compagnon(&path, "-shm").exists());
    }

    #[test]
    fn wal_vide_accepte() {
        let d = tempfile::tempdir().unwrap();
        let path = d.path().join("releve.gpkg");
        {
            let mut p = Projet::ouvrir(&path).unwrap();
            p.creer_couche(&bornes()).unwrap();
        }
        let wal_path = chemin_compagnon(&path, "-wal");
        std::fs::write(&wal_path, []).unwrap();
        let p = Projet::ouvrir(&path).unwrap();
        assert_eq!(p.couches().unwrap().len(), 1);
    }

    #[test]
    fn wal_interrompu_rouvert_sans_perdre_de_point() {
        let d = tempfile::tempdir().unwrap();
        let path = d.path().join("releve.gpkg");
        let mut p = Projet::ouvrir(&path).unwrap();
        p.creer_couche(&bornes()).unwrap();
        p.conn.pragma_update(None, "journal_mode", "WAL").unwrap();
        p.conn.pragma_update(None, "wal_autocheckpoint", 0).unwrap();
        p.conn
            .set_db_config(
                rusqlite::config::DbConfig::SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE,
                true,
            )
            .unwrap();
        let attrs = json!({"numero": "B12"});
        let base = Base::default();
        p.ajouter(
            "bornes",
            &[point(46.5, 3.0, 302.0)],
            attrs.as_object().unwrap(),
            &base,
            false,
        )
        .unwrap();
        drop(p);

        let wal_path = chemin_compagnon(&path, "-wal");
        assert!(
            std::fs::metadata(&wal_path).unwrap().len() > 32,
            "le point doit rester dans le -wal"
        );
        let copie = d.path().join("sans-wal.gpkg");
        std::fs::copy(&path, &copie).unwrap();
        let n: i64 = Connection::open(&copie)
            .unwrap()
            .query_row("SELECT count(*) FROM bornes", [], |r| r.get(0))
            .unwrap();
        assert_eq!(n, 0, "sans le -wal, le point n'est pas dans la base");

        let p = Projet::ouvrir(&path).unwrap();
        assert_eq!(p.objets("bornes").unwrap().len(), 1);
    }

    #[test]
    fn lignes_surfaces_longueurs_et_aires() {
        let d = tempfile::tempdir().unwrap();
        let mut p = Projet::ouvrir(&d.path().join("r.gpkg")).unwrap();
        for (nom, g) in [("haie", "ligne"), ("parcelle", "surface")] {
            p.creer_couche(&serde_json::from_value(json!({"nom": nom, "geometrie": g})).unwrap())
                .unwrap();
        }
        // Carré de 10 m de côté en Lambert-93, autour de l'origine de la projection.
        let sq: Vec<Moyenne> = [(0.0, 0.0), (10.0, 0.0), (10.0, 10.0), (0.0, 10.0)]
            .iter()
            .map(|(de, dn)| {
                let (lat, lon) = Projection::Lambert93.inverse(700_000.0 + de, 6_600_000.0 + dn);
                point(lat, lon, 300.0)
            })
            .collect();
        let none = Map::new();
        p.ajouter("haie", &sq[..2], &none, &Base::default(), false)
            .unwrap();
        p.ajouter("parcelle", &sq, &none, &Base::default(), false)
            .unwrap();
        assert!(p
            .ajouter("parcelle", &sq[..2], &none, &Base::default(), false)
            .is_err());
        let h = &p.objets("haie").unwrap()[0];
        // Longueur sur l'ellipsoïde : 10 m divisés par k (0,99905 sur le 46,5° N).
        let k = Projection::Lambert93.forward(46.5, 3.0).k;
        assert!((h["proprietes"]["longueur_m"].as_f64().unwrap() - 10.0 / k).abs() < 2e-3);
        let s = &p.objets("parcelle").unwrap()[0];
        assert_eq!(
            s["coordonnees"].as_array().unwrap().len(),
            4,
            "anneau refermé à l'écriture seulement"
        );
        assert!((s["proprietes"]["surface_m2"].as_f64().unwrap() - 100.0 / (k * k)).abs() < 0.05);
        let gj: Value = serde_json::from_str(&p.geojson("parcelle").unwrap()).unwrap();
        assert_eq!(
            gj["features"][0]["geometry"]["coordinates"][0]
                .as_array()
                .unwrap()
                .len(),
            5
        );
        // Détail des sommets.
        let n: i64 = p
            .conn
            .query_row(
                "SELECT count(*) FROM releve_sommets WHERE couche = 'parcelle'",
                [],
                |r| r.get(0),
            )
            .unwrap();
        assert_eq!(n, 4);
    }

    /// Écrit un projet d'exemple pour un lecteur indépendant (GDAL) :
    /// `RELEVE_GPKG=/tmp/x.gpkg cargo test -p releve --lib couches::tests::exemple -- --ignored`.
    #[test]
    #[ignore]
    fn exemple() {
        let path = PathBuf::from(std::env::var("RELEVE_GPKG").expect("RELEVE_GPKG"));
        let _ = std::fs::remove_file(&path);
        let mut p = Projet::ouvrir(&path).unwrap();
        p.creer_couche(&bornes()).unwrap();
        for (nom, g) in [("haie", "ligne"), ("parcelle", "surface")] {
            p.creer_couche(&serde_json::from_value(json!({"nom": nom, "geometrie": g})).unwrap())
                .unwrap();
        }
        let base = Base {
            point_de_montage: Some("STN".into()),
            id: Some(42),
        };
        let a = json!({"numero": "B12", "etat": "bon", "trouvee": false});
        p.ajouter(
            "bornes",
            &[point(46.5, 3.0, 302.0)],
            a.as_object().unwrap(),
            &base,
            false,
        )
        .unwrap();
        let sq: Vec<Moyenne> = [(0.0, 0.0), (10.0, 0.0), (10.0, 10.0), (0.0, 10.0)]
            .iter()
            .map(|(de, dn)| {
                let (lat, lon) = Projection::Lambert93.inverse(700_000.0 + de, 6_600_000.0 + dn);
                point(lat, lon, 300.0)
            })
            .collect();
        p.ajouter("haie", &sq[..3], &Map::new(), &base, false)
            .unwrap();
        p.ajouter("parcelle", &sq, &Map::new(), &base, false)
            .unwrap();
    }

    #[test]
    fn noms_et_valeurs_controles() {
        let mut c = bornes();
        c.nom = "gpkg_x".into();
        assert!(c.valider().is_err());
        c.nom = "Bornes".into();
        assert!(c.valider().is_err());
        c.nom = "bornes".into();
        c.champs.push(Champ {
            nom: "qualite".into(),
            titre: None,
            genre: TypeChamp::Texte,
            obligatoire: false,
        });
        assert!(c.valider().unwrap_err().to_string().contains("réservé"));
        assert_eq!(cellule("=SOMME(A1)"), "'=SOMME(A1)");
        assert_eq!(cellule("a;b"), "\"a;b\"");
    }

    #[test]
    fn import_kml_dxf_et_photo() {
        assert_eq!(b64_decode("YQ==").unwrap(), b"a");
        assert_eq!(b64_encode(b"a"), "YQ==");
        let d = tempfile::tempdir().unwrap();
        let path = d.path().join("releve.gpkg");
        let mut p = Projet::ouvrir(&path).unwrap();
        p.creer_couche(
            &serde_json::from_value(json!({
                "nom": "cibles", "geometrie": "point",
                "champs": [
                    {"nom": "nom", "type": "texte"},
                    {"nom": "vue", "type": "photo"}
                ]
            }))
            .unwrap(),
        )
        .unwrap();
        let csv = "nom;e;n;h\nParis;652469.0227;6862035.2594;56,2\n";
        let n = p
            .importer_csv(
                "cibles",
                csv,
                ImportCsv {
                    projection: Projection::Lambert93,
                    colonne_e: "e",
                    colonne_n: "n",
                    colonne_alt: Some("h"),
                    colonne_nom: Some("nom"),
                    champ_nom: Some("nom"),
                },
            )
            .unwrap();
        assert_eq!(n, 1);
        let o = p.objets("cibles").unwrap();
        let lat = o[0]["proprietes"]["lat"].as_f64().unwrap();
        let lon = o[0]["proprietes"]["lon"].as_f64().unwrap();
        assert!((lat - 48.8566).abs() < 1e-6, "{lat}");
        assert!((lon - 2.3522).abs() < 1e-6, "{lon}");
        assert!((o[0]["proprietes"]["altitude_m"].as_f64().unwrap() - 56.2).abs() < 1e-9);
        assert_eq!(o[0]["proprietes"]["nom"], "Paris");
        let kml = p.kml("cibles").unwrap();
        assert!(kml.contains("<Point>") && kml.contains("48.856"), "{kml}");
        let dxf = p.dxf("cibles").unwrap();
        assert!(dxf.contains("POINT") && dxf.contains("652469"));
        let attrs = json!({"nom": "P", "vue": {"nom": "vue.txt", "contenu_base64": "YQ=="}});
        let fid = p
            .ajouter(
                "cibles",
                &[point(48.85, 2.35, 100.0)],
                attrs.as_object().unwrap(),
                &Base::default(),
                true,
            )
            .unwrap();
        let photos = p.photos("cibles").unwrap();
        assert_eq!(photos.len(), 1);
        assert_eq!(photos[0].1, b"a");
        let cote = d.path().join(format!("photos/cibles-{fid}-vue-vue.txt"));
        assert_eq!(std::fs::read(&cote).unwrap(), b"a");
        let rel = p.objets("cibles").unwrap()[1]["proprietes"]["vue"]
            .as_str()
            .unwrap()
            .to_string();
        assert!(rel.contains("vue.txt"), "{rel}");
    }
}
