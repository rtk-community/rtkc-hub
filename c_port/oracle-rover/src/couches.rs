//! Oracle des couches de `releve` (couches.rs, GeoPackage sur SQLite 3.54.1) : des suites
//! d'opérations engendrées (`Session::call`) jouées dans un dossier neuf, puis le contenu complet
//! des fichiers produits.
//!
//! Cas `rl_couches` : entrée = la suite (une étape par ligne), sortie = les réponses (une par
//! ligne), « -- », puis le contenu du dossier : chaque GeoPackage relu table par table
//! (identifiant d'application, `user_version`, `sqlite_master` ligne à ligne, puis chaque table
//! dans l'ordre des noms, chaque ligne dans l'ordre des rowid : entiers, flottants au bit près,
//! textes en JSON, blobs en hexadécimal), les autres fichiers en hexadécimal. Le dossier réel est
//! écrit « @D » ; les horodatages réels (`AAAA-MM-JJThh:mm:ss.mmmZ` : `horodatage`,
//! `last_change`, `cree`) sont masqués des deux côtés, rien d'autre.
//!
//! Étapes : `R<TAB>requête JSON` (« @D » remplacé par le dossier), `F<TAB>chemin<TAB>hex` (fichier
//! écrit tel quel), `M<TAB>chemin` (dossier créé).

use std::fmt::Write as _;
use std::io::Write;
use std::path::{Path, PathBuf};

use releve::api::Session;
use rusqlite::types::ValueRef;
use rusqlite::{Connection, OpenFlags};
use serde_json::{json, Map, Value};

use crate::tok::{Corpus, Rng, W};

fn hex(b: &[u8]) -> String {
    let mut s = String::with_capacity(2 * b.len());
    for x in b {
        let _ = write!(s, "{x:02x}");
    }
    s
}

fn unhex(s: &str) -> Vec<u8> {
    (0..s.len() / 2).map(|i| u8::from_str_radix(&s[2 * i..2 * i + 2], 16).unwrap()).collect()
}

/// Masque `AAAA-MM-JJThh:mm:ss.mmmZ`.
pub fn masquer(s: &str) -> String {
    const MOTIF: &[u8] = b"dddd-dd-ddTdd:dd:dd.dddZ";
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        if i + MOTIF.len() <= b.len()
            && MOTIF.iter().enumerate().all(|(k, m)| if *m == b'd' { b[i + k].is_ascii_digit() } else { b[i + k] == *m })
        {
            out.extend_from_slice(b"<horodatage>");
            i += MOTIF.len();
        } else {
            out.push(b[i]);
            i += 1;
        }
    }
    String::from_utf8(out).unwrap()
}

fn valeur(v: ValueRef<'_>) -> String {
    match v {
        ValueRef::Null => "n".into(),
        ValueRef::Integer(i) => format!("i{i}"),
        ValueRef::Real(f) => format!("r{:016x}", f.to_bits()),
        ValueRef::Text(t) => serde_json::to_string(&String::from_utf8_lossy(t)).unwrap(),
        ValueRef::Blob(b) => format!("x{}", hex(b)),
    }
}

fn lignes(conn: &Connection, sql: &str, out: &mut String) -> rusqlite::Result<()> {
    let mut st = conn.prepare(sql)?;
    let n = st.column_count();
    let mut rows = st.query([])?;
    while let Some(r) = rows.next()? {
        let mut l = Vec::with_capacity(n);
        for i in 0..n {
            l.push(valeur(r.get_ref(i)?));
        }
        out.push_str(&l.join(" "));
        out.push('\n');
    }
    Ok(())
}

/// Contenu d'un GeoPackage, ou None s'il ne se relit pas.
fn base(path: &Path) -> Option<String> {
    let conn = Connection::open_with_flags(path, OpenFlags::SQLITE_OPEN_READ_ONLY | OpenFlags::SQLITE_OPEN_NO_MUTEX).ok()?;
    let mut out = String::new();
    let f = || -> rusqlite::Result<String> {
        let mut out = String::new();
        let id: i64 = conn.query_row("PRAGMA application_id", [], |r| r.get(0))?;
        let uv: i64 = conn.query_row("PRAGMA user_version", [], |r| r.get(0))?;
        let _ = writeln!(out, "application_id {id} user_version {uv}");
        out.push_str("sqlite_master\n");
        lignes(&conn, "SELECT type, name, tbl_name, rootpage, sql FROM sqlite_master ORDER BY rowid", &mut out)?;
        let mut st = conn.prepare("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name")?;
        let noms: Vec<String> = st.query_map([], |r| r.get(0))?.collect::<rusqlite::Result<_>>()?;
        for n in noms {
            let _ = writeln!(out, "table {n}");
            lignes(&conn, &format!("SELECT * FROM \"{n}\" ORDER BY rowid"), &mut out)?;
        }
        Ok(out)
    };
    out.push_str(&f().ok()?);
    Some(out)
}

fn contenu(dir: &Path, rel: &str, out: &mut String) {
    let mut noms: Vec<String> = std::fs::read_dir(dir.join(rel))
        .map(|it| it.filter_map(|e| e.ok()).map(|e| e.file_name().to_string_lossy().into_owned()).collect())
        .unwrap_or_default();
    noms.sort();
    for n in noms {
        let r = if rel.is_empty() { n.clone() } else { format!("{rel}/{n}") };
        let p = dir.join(&r);
        if p.is_dir() {
            let _ = writeln!(out, "D {r}");
            contenu(dir, &r, out);
        } else if let Some(b) = r.ends_with(".gpkg").then(|| base(&p)).flatten() {
            let _ = writeln!(out, "B {r}");
            out.push_str(&b);
        } else {
            let _ = writeln!(out, "F {r} {}", hex(&std::fs::read(&p).unwrap_or_default()));
        }
    }
}

/// Règle de nom de couche (celle de `Couche::valider`) : minuscules, chiffres, « _ », une lettre
/// en tête, 40 au plus, hors préfixes réservés. Spécification de l'écart voulu « sécurité ».
fn nom_sur(n: &[u8]) -> bool {
    !n.is_empty()
        && n.len() <= 40
        && n[0].is_ascii_lowercase()
        && n.iter().all(|&c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'_')
        && !["gpkg_", "rtree_", "releve_", "sqlite_"].iter().any(|p| n.starts_with(p.as_bytes()))
}

fn couche_sure(c: &Connection, n: &[u8]) -> bool {
    nom_sur(n)
        && c.query_row(
            "SELECT 1 FROM gpkg_contents WHERE table_name = ?1 AND data_type = 'features'",
            [std::str::from_utf8(n).unwrap_or("")],
            |_| Ok(()),
        )
        .is_ok()
}

/// Vrai si `req` est un `projet_ouvrir` d'un projet de relevé existant dont une couche inscrite
/// (colonne `nom`, ou nom de la définition quand elle se lit) n'est pas sûre : le C refuse alors
/// de l'ouvrir. Le fichier est lu sur une copie, hors du dossier comparé.
fn ouverture_piegee(req: &str) -> bool {
    let Ok(v) = serde_json::from_str::<Value>(req) else { return false };
    if v["op"] != "projet_ouvrir" {
        return false;
    }
    let Some(chemin) = v["chemin"].as_str() else { return false };
    let Ok(octets) = std::fs::read(chemin) else { return false };
    let tmp = PathBuf::from(format!("/tmp/rover-oracle-garde-{:08}", std::process::id()));
    let _ = std::fs::remove_dir_all(&tmp);
    if std::fs::create_dir_all(&tmp).is_err() || std::fs::write(tmp.join("g.gpkg"), &octets).is_err() {
        return false;
    }
    let r = (|| {
        let c = Connection::open_with_flags(tmp.join("g.gpkg"), OpenFlags::SQLITE_OPEN_READ_ONLY).ok()?;
        let id: i64 = c.query_row("PRAGMA application_id", [], |r| r.get(0)).ok()?;
        let n: i64 = c
            .query_row("SELECT count(*) FROM sqlite_master WHERE name = 'releve_couches'", [], |r| r.get(0))
            .ok()?;
        if id != 1196444487 || n == 0 {
            return None;
        }
        let mut st = c.prepare("SELECT nom, definition FROM releve_couches").ok()?;
        let mut rows = st.query([]).ok()?;
        while let Ok(Some(row)) = rows.next() {
            let nom = match row.get_ref(0) {
                Ok(ValueRef::Text(t)) => t.to_vec(),
                _ => return Some(true),
            };
            if !couche_sure(&c, &nom) {
                return Some(true);
            }
            if let Ok(ValueRef::Text(t)) = row.get_ref(1) {
                if let Ok(def) = std::str::from_utf8(t) {
                    if let Ok(cou) = serde_json::from_str::<releve::couches::Couche>(def) {
                        if !couche_sure(&c, cou.nom.as_bytes()) {
                            return Some(true);
                        }
                    }
                }
            }
        }
        Some(false)
    })();
    let _ = std::fs::remove_dir_all(&tmp);
    r == Some(true)
}

/// Joue une suite dans `dir` (vidé puis recréé) ; rend la sortie comparée.
pub fn jouer(suite: &str, dir: &Path) -> String {
    let _ = std::fs::remove_dir_all(dir);
    std::fs::create_dir_all(dir).unwrap();
    let d = dir.to_str().unwrap();
    let mut s = Session::new();
    let mut out = String::new();
    for l in suite.split('\n') {
        let mut f = l.splitn(3, '\t');
        match (f.next(), f.next(), f.next()) {
            (Some("R"), Some(req), None) => {
                // Écart voulu (sécurité, défaut 17) : là où le Rust panique (géométrie tronquée ou
                // sans point) et là où il ouvrirait un projet dont une couche a un nom hors de la
                // règle ou absent de gpkg_contents, le C refuse proprement ; noté « S » des deux
                // côtés. Dans le second cas, le projet n'est pas ouvert (le Rust n'est pas appelé).
                let req = req.replace("@D", d);
                if ouverture_piegee(&req) {
                    out.push('S');
                } else {
                    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| s.call(&req))) {
                        Ok(r) => out.push_str(&r.replace(d, "@D")),
                        Err(_) => out.push('S'),
                    }
                }
                out.push('\n');
            }
            (Some("F"), Some(p), Some(h)) => {
                let _ = std::fs::write(dir.join(p), unhex(h));
            }
            (Some("M"), Some(p), None) => {
                let _ = std::fs::create_dir_all(dir.join(p));
            }
            _ => panic!("étape {l:?}"),
        }
    }
    drop(s);
    out.push_str("--\n");
    contenu(dir, "", &mut out);
    masquer(&out)
}

// ---- Génération -----------------------------------------------------------------------------

const NOMS_COUCHES: &[&str] = &["bornes", "regards", "reseau", "parcelles", "b2", "x_1"];
const NOMS_MAUVAIS: &[&str] = &[
    "Bornes", "1a", "gpkg_x", "releve_a", "sqlite_b", "rtree_c", "", "é", "a-b", "a b",
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "_a",
];
const NOMS_CHAMPS: &[&str] = &["numero", "etat", "profondeur", "trouvee", "visite", "photo", "note", "n2", "nb"];
const CHAMPS_MAUVAIS: &[&str] = &["fid", "geom", "lat", "horodatage", "surface_m2", "Numero", "", "9a", "a.b"];
const TYPES: &[&str] = &["texte", "nombre", "entier", "liste", "case", "date", "photo"];

fn champ(g: &mut Rng) -> Value {
    let mut m = Map::new();
    if g.below(30) != 0 {
        let n = if g.below(12) == 0 { *g.pick(CHAMPS_MAUVAIS) } else { *g.pick(NOMS_CHAMPS) };
        m.insert("nom".into(), if g.below(40) == 0 { json!(7) } else { json!(n) });
    }
    if g.below(3) == 0 {
        m.insert("titre".into(), match g.below(8) { 0 => Value::Null, 1 => json!(3), _ => json!(*g.pick(&["Numéro", "État \"x\"", "Profondeur (m)"])) });
    }
    if g.below(30) != 0 {
        m.insert(
            "type".into(),
            match g.below(30) {
                0 => json!("couleur"),
                1 => json!(3),
                2 => json!(9),
                3 => Value::Null,
                4 => json!(1.5),
                5 => json!(true),
                6 => json!(-1),
                7 => json!(["texte"]),
                _ => json!(*g.pick(TYPES)),
            },
        );
    }
    if m.get("type") == Some(&json!("liste")) || g.below(10) == 0 {
        match g.below(12) {
            0 => {}
            1 => {
                m.insert("valeurs".into(), json!([]));
            }
            2 => {
                m.insert("valeurs".into(), json!("bon"));
            }
            3 => {
                m.insert("valeurs".into(), json!(["bon", 2]));
            }
            4 => {
                m.insert("valeurs".into(), json!(["bon", 2.5]));
            }
            5 => {
                m.insert("valeurs".into(), json!([null]));
            }
            _ => {
                m.insert("valeurs".into(), json!(["bon", "abîmé", "a;b \"q\""]));
            }
        }
    }
    if g.below(3) == 0 {
        m.insert("obligatoire".into(), if g.below(10) == 0 { json!("oui") } else { json!(g.below(2) == 0) });
    }
    if g.below(15) == 0 {
        m.insert("aide".into(), json!("texte libre"));
    }
    if g.below(40) == 0 {
        return json!(*g.pick(&["numero", "x"]));
    }
    Value::Object(m)
}

fn couche(g: &mut Rng, nom: Option<&str>) -> Value {
    if g.below(40) == 0 {
        return match g.below(5) {
            0 => Value::Null,
            1 => json!("bornes"),
            2 => json!(["bornes"]),
            3 => json!(["bornes", null, "point"]),
            _ => json!(["bornes", "B", "point", [], 5]),
        };
    }
    let mut m = Map::new();
    if g.below(30) != 0 {
        let n = match nom {
            Some(n) if g.below(8) != 0 => n.to_string(),
            _ => {
                if g.below(8) == 0 {
                    g.pick(NOMS_MAUVAIS).to_string()
                } else {
                    g.pick(NOMS_COUCHES).to_string()
                }
            }
        };
        m.insert("nom".into(), json!(n));
    }
    if g.below(2) == 0 {
        m.insert("titre".into(), match g.below(10) { 0 => json!(1), 1 => Value::Null, _ => json!(*g.pick(&["Bornes", "Réseau d'eau", "<b>&\"q\""])) });
    }
    if g.below(30) != 0 {
        m.insert(
            "geometrie".into(),
            match g.below(30) {
                0 => json!("cercle"),
                1 => json!({"point": null}),
                2 => json!({"point": 1}),
                3 => json!({"point": null, "ligne": null}),
                4 => json!({}),
                5 => json!(3),
                6 => json!({"cercle": null}),
                _ => json!(*g.pick(&["point", "point", "ligne", "surface"])),
            },
        );
    }
    if g.below(6) != 0 {
        let n = g.below(6) as usize;
        let cs: Vec<Value> = (0..n).map(|_| champ(g)).collect();
        m.insert("champs".into(), if g.below(40) == 0 { json!({"a": 1}) } else { Value::Array(cs) });
    }
    if g.below(20) == 0 {
        m.insert("inconnu".into(), json!(true));
    }
    Value::Object(m)
}

const LIEUX: &[(f64, f64)] = &[(48.8358, 2.3364), (46.5, 3.0), (43.6, 1.44), (45.76, 4.83), (49.0, 7.0), (51.5, -0.1), (42.7, 9.4)];

fn epoques(g: &mut Rng, base: (f64, f64)) -> Value {
    if g.below(40) == 0 {
        return match g.below(3) {
            0 => json!([]),
            1 => json!("x"),
            _ => json!([{"lat": "x", "lon": 3, "qualite": "fixed"}]),
        };
    }
    let n = 1 + g.below(5);
    let q = *g.pick(&["fixed", "fixed", "float", "dgnss", "autonomous", "single", "x\"é"]);
    Value::Array(
        (0..n)
            .map(|_| {
                let mut m = Map::new();
                m.insert("lat".into(), json!(base.0 + g.f64_in(2e-7)));
                m.insert("lon".into(), json!(base.1 + g.f64_in(2e-7)));
                if g.below(4) != 0 {
                    m.insert("h".into(), json!(300.0 + g.f64_in(0.02)));
                }
                m.insert("qualite".into(), json!(if g.below(6) == 0 { *g.pick(&["fixed", "float"]) } else { q }));
                for k in ["sigma_lat", "sigma_lon", "sigma_h", "age"] {
                    if g.below(2) == 0 {
                        m.insert(k.into(), json!(g.f64_in(0.03).abs()));
                    }
                }
                if g.below(2) == 0 {
                    m.insert("satellites".into(), json!(g.below(30)));
                }
                Value::Object(m)
            })
            .collect(),
    )
}

fn sommets(g: &mut Rng) -> Value {
    if g.below(40) == 0 {
        return match g.below(3) {
            0 => Value::Null,
            1 => json!({"a": 1}),
            _ => json!([[]]),
        };
    }
    let n = match g.below(6) {
        0 => 0,
        1 | 2 => 1,
        3 => 2,
        4 => 3,
        _ => 2 + g.below(5),
    };
    let base = *g.pick(LIEUX);
    Value::Array(
        (0..n)
            .map(|i| { let dl = g.f64_in(5e-5); let dn = g.f64_in(1e-4); epoques(g, (base.0 + i as f64 * 1e-4 + dl, base.1 + dn)) })
            .collect(),
    )
}

fn b64(b: &[u8]) -> String {
    const A: &[u8] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut s = String::new();
    for c in b.chunks(3) {
        let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
        s.push(A[(n >> 18 & 63) as usize] as char);
        s.push(A[(n >> 12 & 63) as usize] as char);
        s.push(if c.len() > 1 { A[(n >> 6 & 63) as usize] as char } else { '=' });
        s.push(if c.len() > 2 { A[(n & 63) as usize] as char } else { '=' });
    }
    s
}

fn attribut(g: &mut Rng, nom: &str) -> Value {
    let _ = nom;
    match g.below(40) {
        0 => Value::Null,
        1 => json!(""),
        2 => json!(true),
        3 => json!(false),
        4 => json!(0),
        5 => json!(-12),
        6 => json!(18446744073709551615u64),
        7 => json!(1.5),
        8 => json!("0,35"),
        9 => json!(" 12 "),
        10 => json!("+7"),
        11 => json!("1e3"),
        12 => json!("inf"),
        13 => json!("NaN"),
        14 => json!("oui"),
        15 => json!("vrai"),
        16 => json!("bon"),
        17 => json!("abîmé"),
        18 => json!("neuf"),
        19 => json!("2026-11-05"),
        20 => json!("2026-02-29"),
        21 => json!("2024-02-29"),
        22 => json!("05/11/2026"),
        23 => json!(" 2026-1-5"),
        24 => json!("+12026-01-01"),
        25 => json!("-0044-03-15"),
        26 => json!("2026-13-01"),
        27 => json!("2026-11-05x"),
        28 => json!([1, 2]),
        29 => json!({"a": 1}),
        30 | 31 => {
            let nom = *g.pick(&["IMG 0001.jpg", "../x", ".cache", "", "été.png", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"]);
            let n = g_len(g);
            let b = b64(&g.bytes(n));
            json!({"nom": nom, "contenu_base64": b})
        }
        32 => json!({"contenu_base64": "AQID\nBA=="}),
        33 => json!({"nom": "x.jpg", "contenu_base64": *g.pick(&["abc", "a$==", "", "====", "QQ=Q"])}),
        34 => json!({"nom": 3}),
        35 => json!("=SOMME(A1)"),
        36 => json!("a;b \"c\"\nd"),
        37 => json!("12abc"),
        _ => json!(g.below(1000) as f64 / 8.0),
    }
}

fn g_len(g: &mut Rng) -> usize {
    g.below(12) as usize
}

fn attributs(g: &mut Rng) -> Value {
    if g.below(30) == 0 {
        return json!([1]);
    }
    let mut m = Map::new();
    let n = g.below(5);
    for _ in 0..n {
        let k = if g.below(15) == 0 { "inconnu" } else { *g.pick(NOMS_CHAMPS) };
        let v = attribut(g, k);
        m.insert(k.into(), v);
    }
    Value::Object(m)
}

fn csv(g: &mut Rng) -> String {
    let sep = if g.below(2) == 0 { ';' } else { ',' };
    let mut cols = vec!["E", "N"];
    if g.below(2) == 0 {
        cols.push("Z");
    }
    if g.below(2) == 0 {
        cols.push("Nom");
    }
    if g.below(3) == 0 {
        cols.swap(0, 1);
    }
    let mut s = String::new();
    if g.below(10) == 0 {
        s.push('\u{feff}');
    }
    s.push_str(&cols.join(&sep.to_string()));
    s.push_str(if g.below(2) == 0 { "\r\n" } else { "\n" });
    let n = g.below(6);
    for i in 0..n {
        if g.below(8) == 0 {
            s.push_str("\n  \n");
        }
        let cells: Vec<String> = cols
            .iter()
            .map(|c| {
                let x = match *c {
                    "E" => 650_000.0 + g.f64_in(50_000.0),
                    "N" => 6_860_000.0 + g.f64_in(50_000.0),
                    "Z" => 100.0 + g.f64_in(50.0),
                    _ => return match g.below(4) {
                        0 => format!("\"P{i};x\""),
                        1 => String::new(),
                        _ => format!("P{i}"),
                    },
                };
                match g.below(14) {
                    0 => "abc".into(),
                    1 => String::new(),
                    2 => "inf".into(),
                    3 => "1e400".into(),
                    4 => "100000000".into(),
                    _ => {
                        let t = format!("{x:.3}");
                        if sep == ';' && g.below(2) == 0 {
                            t.replace('.', ",")
                        } else {
                            t
                        }
                    }
                }
            })
            .collect();
        let mut l = cells.join(&sep.to_string());
        if g.below(12) == 0 {
            l = l.split(sep).take(1).collect::<Vec<_>>().join("");
        }
        s.push_str(&l);
        s.push_str(if g.below(2) == 0 { "\r\n" } else { "\n" });
    }
    if g.below(15) == 0 {
        return g.pick(&["", "\n\n", "E;N"]).to_string();
    }
    s
}

fn requete(g: &mut Rng, couches: &[String]) -> Value {
    let c = |g: &mut Rng| -> Value {
        match g.below(12) {
            0 => json!("inconnue"),
            1 => Value::Null,
            2 => json!(3),
            _ => {
                if couches.is_empty() {
                    json!(*g.pick(NOMS_COUCHES))
                } else {
                    json!(*g.pick(couches))
                }
            }
        }
    };
    match g.below(20) {
        0 | 1 | 2 => json!({"op": "couche_creer", "couche": couche(g, None)}),
        3..=8 => {
            let mut m = Map::new();
            m.insert("op".into(), json!("objet_ajouter"));
            m.insert("couche".into(), c(g));
            m.insert("sommets".into(), sommets(g));
            if g.below(2) == 0 {
                m.insert("attributs".into(), attributs(g));
            }
            if g.below(3) == 0 {
                m.insert(
                    "base".into(),
                    match g.below(10) {
                        0 => json!("STN"),
                        1 => json!({"id": -1}),
                        2 => json!({"id": 5_000_000_000u64}),
                        3 => json!({"id": 1.5, "point_de_montage": 3}),
                        4 => json!(["STN", 42]),
                        5 => json!(["STN", 42, 1]),
                        6 => Value::Null,
                        _ => json!({"point_de_montage": "STN", "id": 42}),
                    },
                );
            }
            if g.below(3) == 0 {
                m.insert("accepter_refus".into(), json!(g.below(2) == 0));
            }
            if g.below(4) == 0 {
                m.insert("regles".into(), json!({"epoques_min": g.below(4), "fixe_seulement": g.below(2) == 0}));
            }
            if g.below(3) == 0 {
                m.insert("hauteur_instrument".into(), json!(1.0 + g.below(20) as f64 / 10.0));
            }
            Value::Object(m)
        }
        9 | 10 => json!({"op": "objets", "couche": c(g)}),
        11 => json!({"op": "couches"}),
        12 => json!({"op": "objet_supprimer", "couche": c(g), "fid": match g.below(6) { 0 => json!("1"), 1 => Value::Null, _ => json!(g.below(5)) }}),
        13 | 14 | 15 => {
            let f = match g.below(12) {
                0 => json!("xyz"),
                1 => json!(3),
                2 => Value::Null,
                _ => json!(*g.pick(&["geojson", "csv", "kml", "dxf"])),
            };
            json!({"op": "exporter", "couche": c(g), "format": f})
        }
        16 | 17 => {
            let mut m = Map::new();
            m.insert("op".into(), json!("importer"));
            m.insert("couche".into(), c(g));
            if g.below(20) != 0 {
                m.insert("texte".into(), json!(csv(g)));
            }
            if g.below(2) == 0 {
                m.insert("projection".into(), json!(*g.pick(&["L93", "CC49", "EPSG:2154", "X"])));
            }
            if g.below(20) != 0 {
                m.insert("colonne_e".into(), json!(if g.below(15) == 0 { "X" } else { "E" }));
            }
            if g.below(20) != 0 {
                m.insert("colonne_n".into(), json!("N"));
            }
            if g.below(2) == 0 {
                m.insert("colonne_alt".into(), json!("Z"));
            }
            if g.below(2) == 0 {
                m.insert("colonne_nom".into(), json!("Nom"));
            }
            if g.below(2) == 0 {
                m.insert("champ_nom".into(), json!(*g.pick(&["numero", "note", "inconnu"])));
            }
            Value::Object(m)
        }
        18 => json!({"op": "projet_ouvrir", "chemin": *g.pick(&["@D/p.gpkg", "@D/p.gpkg", "@D/q.gpkg", "@D/absent/p.gpkg", "@D", "@D/p\u{0}.gpkg", "@D/sous/p.gpkg"])}),
        _ => json!({"op": *g.pick(&["projet_ouvrir", "couches", "objets", "exporter", "importer"])}),
    }
}

/// Base SQLite étrangère (vraie, écrite par rusqlite) : identifiant d'application au choix, avec
/// ou sans releve_couches.
fn base_sqlite(id: i64, releve: bool) -> Vec<u8> {
    let p = PathBuf::from(format!("/tmp/rover-oracle-base-{}-{id}-{releve}.db", std::process::id()));
    let _ = std::fs::remove_file(&p);
    {
        let c = Connection::open(&p).unwrap();
        c.execute_batch(&format!("PRAGMA application_id = {id}; CREATE TABLE t (a INTEGER);")).unwrap();
        if releve {
            c.execute_batch("CREATE TABLE releve_couches (nom TEXT PRIMARY KEY, definition TEXT NOT NULL, cree TEXT NOT NULL);")
                .unwrap();
        }
    }
    let b = std::fs::read(&p).unwrap();
    let _ = std::fs::remove_file(&p);
    b
}

fn entete_wal(page: u32) -> Vec<u8> {
    let mut w = vec![0x37, 0x7f, 0x06, 0x82, 0, 0x2d, 0xe2, 0x18];
    w.extend(page.to_be_bytes());
    w.extend([0u8; 20]);
    w
}

fn suite(g: &mut Rng) -> String {
    let mut st: Vec<String> = Vec::new();
    let mut couches: Vec<String> = Vec::new();
    // Préparation éventuelle du dossier.
    match g.below(25) {
        0 => { let k = g.below(150) as usize; st.push(format!("F\tp.gpkg\t{}", hex(&g.bytes(k)))) }
        1 => {
            let mut h = b"SQLite format 3\0".to_vec();
            h.extend(g.bytes(84));
            h[68..72].copy_from_slice(b"GPKG");
            st.push(format!("F\tp.gpkg\t{}", hex(&h)));
        }
        2 => st.push(format!("F\tp.gpkg\t{}", hex(&base_sqlite(1196444487, false)))),
        3 => st.push(format!("F\tp.gpkg\t{}", hex(&base_sqlite(7, true)))),
        4 => {
            st.push(format!("F\tp.gpkg\t{}", hex(&base_sqlite(1196444487, true))));
            let w = match g.below(4) {
                0 => Vec::new(),
                1 => vec![1, 2, 3, 4, 5],
                2 => entete_wal(4096),
                _ => entete_wal(1024),
            };
            st.push(format!("F\tp.gpkg-wal\t{}", hex(&w)));
        }
        5 => st.push("M\tsous".into()),
        6..=8 => {
            let (b, noms) = projet_altere(g);
            st.push(format!("F\tp.gpkg\t{}", hex(&b)));
            st.push(format!("R\t{}", json!({"op": "projet_ouvrir", "chemin": "@D/p.gpkg"})));
            st.push(format!("R\t{}", json!({"op": "couches"})));
            for n in &noms {
                st.push(format!("R\t{}", json!({"op": "objets", "couche": n})));
                for f in ["geojson", "csv", "kml", "dxf"] {
                    st.push(format!("R\t{}", json!({"op": "exporter", "couche": n, "format": f})));
                }
            }
            return st.join("\n");
        }
        _ => {}
    }
    if g.below(15) != 0 {
        st.push(format!("R\t{}", json!({"op": "projet_ouvrir", "chemin": "@D/p.gpkg"})));
    }
    // Couches valides d'abord (le plus souvent), retenues avec leur géométrie et leurs champs.
    let mut defs: Vec<Def> = Vec::new();
    if g.below(8) != 0 {
        for _ in 0..1 + g.below(3) {
            let (v, d) = couche_valide(g, &defs);
            st.push(format!("R\t{}", json!({"op": "couche_creer", "couche": v})));
            couches.push(d.nom.clone());
            defs.push(d);
        }
    }
    let n = 2 + g.below(14);
    for _ in 0..n {
        let r = if !defs.is_empty() && g.below(10) < 6 {
            let k = g.below(defs.len() as u64) as usize;
            requete_valide(g, &defs[k])
        } else {
            requete(g, &couches)
        };
        if r["op"] == "couche_creer" {
            if let Some(nom) = r["couche"]["nom"].as_str() {
                couches.push(nom.to_string());
            }
        }
        st.push(format!("R\t{r}"));
    }
    if g.below(5) == 0 {
        st.push(format!("R\t{}", json!({"op": "projet_ouvrir", "chemin": "@D/p.gpkg"})));
        st.push(format!("R\t{}", json!({"op": "couches"})));
    }
    st.join("\n")
}

/// GeoPackage écrit par releve puis altéré par SQL (géométries tronquées ou d'un autre type,
/// définitions illisibles ou étrangères, noms à guillemet, textes non UTF-8) ; rend ses octets et
/// les noms de couches à interroger.
fn projet_altere(g: &mut Rng) -> (Vec<u8>, Vec<String>) {
    let dir = PathBuf::from(format!("/tmp/rover-oracle-altere-{:08}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("p.gpkg");
    let mut defs = Vec::new();
    {
        let mut s = Session::new();
        s.call(&json!({"op": "projet_ouvrir", "chemin": path.to_str().unwrap()}).to_string());
        for _ in 0..1 + g.below(2) {
            let (v, d) = couche_valide(g, &defs);
            s.call(&json!({"op": "couche_creer", "couche": v}).to_string());
            for _ in 0..1 + g.below(3) {
                let r = requete_valide(g, &d);
                if r["op"] == "objet_ajouter" {
                    s.call(&r.to_string());
                }
            }
            defs.push(d);
        }
    }
    let mut noms: Vec<String> = defs.iter().map(|d| d.nom.clone()).collect();
    {
        let c = Connection::open(&path).unwrap();
        let n0 = noms[0].clone();
        let geoms: &[&[u8]] = &[
            b"GP",
            b"GP\x00\x03\x8e\x26\x00\x00",
            b"GP\x00\x09\x8e\x26\x00\x00\x01",
            b"GP\x00\x01\x8e\x26\x00\x00\x00",
            b"GP\x00\x01\x8e\x26\x00\x00\x01\x02\x00\x00\x00\x00\x00\x00\x00",
            b"GP\x00\x01\x8e\x26\x00\x00\x01\x02\x00\x00\x00\xff\xff\xff\xff",
            b"GP\x00\x01\x8e\x26\x00\x00\x01\x03\x00\x00\x00\x01\x00\x00\x00\x00\x00\x00\x00",
            b"GP\x00\x01\x8e\x26\x00\x00\x01\x07\x00\x00\x00",
            b"XX\x00\x01\x8e\x26\x00\x00\x01\x01\x00\x00\x00",
            b"GP\x00\x01\x8e\x26\x00\x00\x01\x01\x00\x00\x00\x00\x00",
        ];
        for _ in 0..1 + g.below(3) {
            if g.below(4) == 0 {
                // Fichiers piégés : la couche n0 renommée partout (table, releve_couches, définition,
                // gpkg_contents, gpkg_geometry_columns) sous un nom dangereux.
                let t: String = match g.below(7) {
                    0 => format!("../{n0}"),
                    1 => format!("../../{n0}"),
                    2 => "a\"b".into(),
                    3 => format!("{n0};x"),
                    4 => format!("{n0}\";DROP TABLE releve_couches;--"),
                    5 => format!("..\\{n0}"),
                    _ => format!("{n0}\u{1}"),
                };
                let id = t.replace('"', "\"\"");
                let lit = t.replace('\'', "''");
                let tj = serde_json::to_string(&t).unwrap().replace('\'', "''");
                for sql in [
                    "PRAGMA foreign_keys = OFF".to_string(),
                    format!("ALTER TABLE \"{n0}\" RENAME TO \"{id}\""),
                    format!(
                        "UPDATE releve_couches SET nom = '{lit}', definition = replace(definition, '\"nom\":\"{n0}\"', '\"nom\":{tj}') WHERE nom = '{n0}'"
                    ),
                    format!("UPDATE gpkg_contents SET table_name = '{lit}', identifier = '{lit}' WHERE table_name = '{n0}'"),
                    format!("UPDATE gpkg_geometry_columns SET table_name = '{lit}' WHERE table_name = '{n0}'"),
                ] {
                    let _ = c.execute_batch(&sql);
                }
                noms.push(t);
                continue;
            }
            let sql = match g.below(10) {
                0..=3 => {
                    let b = *g.pick(geoms);
                    format!("UPDATE \"{n0}\" SET geom = X'{}' WHERE fid = (SELECT min(fid) FROM \"{n0}\")", hex(b))
                }
                4 => format!("UPDATE \"{n0}\" SET geom = NULL"),
                5 => "UPDATE releve_couches SET definition = 'pas du JSON' WHERE rowid = 1".into(),
                6 => {
                    noms.push("fantome".into());
                    "INSERT INTO releve_couches VALUES ('fantome', '{\"nom\":\"fantome\",\"geometrie\":\"point\"}', 'x')".into()
                }
                7 => {
                    noms.push("a\"b".into());
                    "INSERT INTO releve_couches VALUES ('a\"b', '{\"nom\":\"a\\\"b\",\"geometrie\":\"point\"}', 'y')".into()
                }
                8 => format!("UPDATE \"{n0}\" SET qualite = CAST(X'66ff00e9' AS TEXT), repere = 3.5"),
                _ => format!(
                    "UPDATE releve_couches SET definition = '{{\"nom\":\"{n0}\",\"geometrie\":\"{}\"}}' WHERE nom = '{n0}'",
                    g.pick(&["point", "ligne", "surface"])
                ),
            };
            let _ = c.execute_batch(&sql);
        }
    }
    let b = std::fs::read(&path).unwrap();
    let _ = std::fs::remove_dir_all(&dir);
    (b, noms)
}

/// Couche valide créée par la suite : nom, géométrie, champs (nom, type, obligatoire).
struct Def {
    nom: String,
    geo: &'static str,
    champs: Vec<(String, &'static str, bool)>,
}

fn couche_valide(g: &mut Rng, deja: &[Def]) -> (Value, Def) {
    let mut nom = g.pick(NOMS_COUCHES).to_string();
    while deja.iter().any(|d| d.nom == nom) {
        nom.push('2');
    }
    let geo = *g.pick(&["point", "point", "ligne", "surface"]);
    let mut cs = Vec::new();
    let mut champs = Vec::new();
    for (i, t) in TYPES.iter().enumerate() {
        if g.below(3) != 0 {
            let mut c = json!({"nom": NOMS_CHAMPS[i], "type": t});
            if *t == "liste" {
                c["valeurs"] = json!(["bon", "abîmé", "a;b \"q\""]);
            }
            let ob = g.below(8) == 0;
            if ob {
                c["obligatoire"] = json!(true);
            }
            if g.below(3) == 0 {
                c["titre"] = json!(format!("Titre {i}"));
            }
            cs.push(c);
            champs.push((NOMS_CHAMPS[i].to_string(), *t, ob));
        }
    }
    let titre = if g.below(3) == 0 { Value::Null } else { json!("Couche <&>") };
    (
        json!({"nom": nom, "titre": titre, "geometrie": geo, "champs": cs}),
        Def { nom, geo, champs },
    )
}

fn attr_valide(g: &mut Rng, t: &str) -> Value {
    if g.below(15) == 0 {
        return attribut(g, t);
    }
    match t {
        "texte" => json!(*g.pick(&["B12", "=x", "-3", "a;b", "é\"q\"", "  ", "x\u{0}y"])),
        "nombre" => match g.below(4) {
            0 => json!("0,35"),
            1 => json!(-1.25),
            _ => json!(g.below(100000) as f64 / 64.0),
        },
        "entier" => match g.below(3) {
            0 => json!("-7"),
            _ => json!(g.below(1000)),
        },
        "liste" => json!(*g.pick(&["bon", "abîmé", "a;b \"q\""])),
        "case" => match g.below(5) {
            0 => json!("oui"),
            1 => json!("non"),
            2 => json!(1),
            _ => json!(g.below(2) == 0),
        },
        "date" => json!(*g.pick(&["2026-11-05", "2024-02-29", "1999-12-31", "+2026-01-01"])),
        _ => {
            let n = 1 + g.below(20) as usize;
            let b = b64(&g.bytes(n));
            json!({"nom": *g.pick(&["IMG 1.jpg", "p.png", "été.jpg"]), "contenu_base64": b})
        }
    }
}

/// CSV lisible : E, N, Z, Nom en Lambert-93 autour de Paris, séparateur et décimale au choix.
fn csv_propre(g: &mut Rng) -> String {
    let sep = if g.below(2) == 0 { ";" } else { "," };
    let mut s = format!("Nom{sep}E{sep}N{sep}Z\n");
    for i in 0..1 + g.below(6) {
        let e = 650_000.0 + g.f64_in(30_000.0);
        let n = 6_860_000.0 + g.f64_in(30_000.0);
        let z = 50.0 + g.f64_in(40.0);
        let mut l = format!("P{i}{sep}{e:.3}{sep}{n:.3}{sep}{z:.2}");
        if sep == ";" && g.below(2) == 0 {
            l = l.replace('.', ",");
        }
        s.push_str(&l);
        s.push_str(if g.below(2) == 0 { "\r\n" } else { "\n" });
    }
    s
}

fn requete_valide(g: &mut Rng, d: &Def) -> Value {
    match g.below(10) {
        0..=4 => {
            let base = *g.pick(LIEUX);
            let n = match (d.geo, g.below(10)) {
                (_, 0) => 1 + g.below(4) as usize,
                ("point", _) => 1,
                ("ligne", _) => 2 + g.below(3) as usize,
                _ => 3 + g.below(3) as usize,
            };
            let mut ss = Vec::new();
            for i in 0..n {
                let dl = g.f64_in(5e-5);
                let dn = g.f64_in(1e-4);
                let mut e = epoques(g, (base.0 + i as f64 * 1e-4 + dl, base.1 + dn + i as f64 * 7e-5 * (i % 2) as f64));
                if g.below(4) != 0 {
                    if let Some(a) = e.as_array_mut() {
                        for x in a.iter_mut() {
                            if x.is_object() {
                                x["qualite"] = json!("fixed");
                            }
                        }
                    }
                }
                ss.push(e);
            }
            let mut attrs = Map::new();
            for (nom, t, ob) in &d.champs {
                if *ob || g.below(3) != 0 {
                    attrs.insert(nom.clone(), attr_valide(g, t));
                }
            }
            if g.below(20) == 0 {
                attrs.insert("inconnu".into(), json!(1));
            }
            let mut m = Map::new();
            m.insert("op".into(), json!("objet_ajouter"));
            m.insert("couche".into(), json!(d.nom));
            m.insert("sommets".into(), Value::Array(ss));
            m.insert("attributs".into(), Value::Object(attrs));
            if g.below(2) == 0 {
                m.insert("base".into(), json!({"point_de_montage": *g.pick(&["STN", "MILLI"]), "id": g.below(4096)}));
            }
            if g.below(3) == 0 {
                m.insert("accepter_refus".into(), json!(true));
            }
            if g.below(3) == 0 {
                m.insert("hauteur_instrument".into(), json!(1.0 + g.below(20) as f64 / 10.0));
            }
            Value::Object(m)
        }
        5 => json!({"op": "objets", "couche": d.nom}),
        6 => json!({"op": "exporter", "couche": d.nom, "format": *g.pick(&["geojson", "csv", "kml", "dxf"])}),
        7 => json!({"op": "objet_supprimer", "couche": d.nom, "fid": 1 + g.below(4)}),
        8 => {
            let mut m = Map::new();
            m.insert("op".into(), json!("importer"));
            m.insert("couche".into(), json!(d.nom));
            m.insert("texte".into(), json!(if g.below(3) == 0 { csv(g) } else { csv_propre(g) }));
            m.insert("colonne_e".into(), json!("E"));
            m.insert("colonne_n".into(), json!("N"));
            if g.below(2) == 0 {
                m.insert("colonne_alt".into(), json!("Z"));
            }
            if g.below(2) == 0 {
                m.insert("colonne_nom".into(), json!("Nom"));
                if let Some((n, _, _)) = d.champs.iter().find(|c| c.1 == "texte") {
                    m.insert("champ_nom".into(), json!(n));
                }
            }
            if g.below(4) == 0 {
                m.insert("projection".into(), json!("CC49"));
            }
            Value::Object(m)
        }
        _ => json!({"op": "couches"}),
    }
}

pub fn tout<O: Write>(c: &mut Corpus<O>, veut: &dyn Fn(&str) -> bool) {
    if !veut("couches") {
        return;
    }
    let dir: PathBuf = std::env::var_os("RV_ORACLE_GPKG")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from(format!("/tmp/rover-gpkg-o-{:08}", std::process::id())));
    let mut g = Rng(0xC0_0C4E5);
    let n: usize = std::env::var("RV_ORACLE_COUCHES").ok().and_then(|s| s.parse().ok()).unwrap_or(2000);
    for _ in 0..n {
        let s = suite(&mut g);
        let o = jouer(&s, &dir);
        let mut i = W::new();
        i.x(s.as_bytes());
        let mut w = W::new();
        w.x(o.as_bytes());
        c.case("rl_couches", &i, &w);
    }
    // Fichiers piégés, géométries : enveloppe plus longue que le blob, polygone sans point
    // (le Rust panique, le C refuse : « S »). Projet écrit par releve, puis géométries altérées.
    let mut g = Rng(0x6E0_5EC);
    let n2: usize = std::env::var("RV_ORACLE_COUCHES_GEOM").ok().and_then(|s| s.parse().ok()).unwrap_or(300);
    for _ in 0..n2 {
        let s = suite_geom(&mut g);
        let o = jouer(&s, &dir);
        let mut i = W::new();
        i.x(s.as_bytes());
        let mut w = W::new();
        w.x(o.as_bytes());
        c.case("rl_couches", &i, &w);
    }
    let _ = std::fs::remove_dir_all(&dir);
}


fn suite_geom(g: &mut Rng) -> String {
    let dir = PathBuf::from(format!("/tmp/rover-oracle-geom-{:08}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("p.gpkg");
    let mut defs = Vec::new();
    {
        let mut s = Session::new();
        s.call(&json!({"op": "projet_ouvrir", "chemin": path.to_str().unwrap()}).to_string());
        for _ in 0..1 + g.below(2) {
            let (v, d) = couche_valide(g, &defs);
            s.call(&json!({"op": "couche_creer", "couche": v}).to_string());
            for _ in 0..2 + g.below(3) {
                let r = requete_valide(g, &d);
                if r["op"] == "objet_ajouter" {
                    s.call(&r.to_string());
                }
            }
            defs.push(d);
        }
    }
    let noms: Vec<String> = defs.iter().map(|d| d.nom.clone()).collect();
    {
        let c = Connection::open(&path).unwrap();
        for _ in 0..1 + g.below(2) {
            let n = g.pick(&noms).clone();
            let mut b: Vec<u8> = b"GP\x00".to_vec();
            match g.below(6) {
                0 => { b.push(0x03); b.extend([0x8e, 0x26, 0, 0]); { let k = g.below(32) as usize; b.extend(g.bytes(k)) } }
                1 => { b.push(0x05); b.extend([0x8e, 0x26, 0, 0]); { let k = g.below(48) as usize; b.extend(g.bytes(k)) } }
                2 => { b.push(0x09); b.extend([0x8e, 0x26, 0, 0]); { let k = g.below(64) as usize; b.extend(g.bytes(k)) } }
                3 => { b.push(0x07); b.extend([0x8e, 0x26, 0, 0]); { let k = g.below(48) as usize; b.extend(g.bytes(k)) } }
                4 => { b.push(0x01); b.extend([0x8e, 0x26, 0, 0]); b.extend([1, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0]) }
                _ => {
                    b.push(0x01);
                    b.extend([0x8e, 0x26, 0, 0]);
                    b.extend([1, 3, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]);
                    b.extend(g.bytes(16));
                }
            }
            let sql = format!("UPDATE \"{n}\" SET geom = X'{}' WHERE fid = (SELECT max(fid) FROM \"{n}\")", hex(&b));
            let _ = c.execute_batch(&sql);
        }
    }
    let b = std::fs::read(&path).unwrap();
    let _ = std::fs::remove_dir_all(&dir);
    let mut st = vec![
        format!("F\tp.gpkg\t{}", hex(&b)),
        format!("R\t{}", json!({"op": "projet_ouvrir", "chemin": "@D/p.gpkg"})),
    ];
    for n in &noms {
        st.push(format!("R\t{}", json!({"op": "objets", "couche": n})));
        for f in ["geojson", "csv", "kml", "dxf"] {
            st.push(format!("R\t{}", json!({"op": "exporter", "couche": n, "format": f})));
        }
    }
    st.join("\n")
}

/// Démonstration (hors corpus) du défaut 17 sur le Rust : projet créé par `releve`, couche à
/// photo renommée « ../../evade » par SQL, puis `objet_ajouter` avec une photo. Rend vrai si le
/// fichier a été écrit hors du dossier du projet. Tout se passe dans un dossier temporaire.
pub fn faille_photos() -> bool {
    let racine = PathBuf::from(format!("/tmp/rover-faille-{:08}", std::process::id()));
    let _ = std::fs::remove_dir_all(&racine);
    let projet = racine.join("a/b/projet");
    std::fs::create_dir_all(&projet).unwrap();
    let chemin = projet.join("p.gpkg");
    let ch = chemin.to_str().unwrap();
    {
        let mut s = Session::new();
        eprintln!("{}", s.call(&json!({"op": "projet_ouvrir", "chemin": ch}).to_string()));
        let couche = json!({"nom": "cibles", "geometrie": "point", "champs": [{"nom": "vue", "type": "photo"}]});
        eprintln!("{}", s.call(&json!({"op": "couche_creer", "couche": couche}).to_string()));
    }
    {
        let c = Connection::open(&chemin).unwrap();
        c.execute_batch("PRAGMA foreign_keys = OFF").unwrap();
        let t = "../../evade";
        for sql in [
            format!("ALTER TABLE \"cibles\" RENAME TO \"{t}\""),
            format!("UPDATE releve_couches SET nom = '{t}', definition = replace(definition, '\"nom\":\"cibles\"', '\"nom\":\"{t}\"') WHERE nom = 'cibles'"),
            format!("UPDATE gpkg_contents SET table_name = '{t}', identifier = '{t}' WHERE table_name = 'cibles'"),
            format!("UPDATE gpkg_geometry_columns SET table_name = '{t}' WHERE table_name = 'cibles'"),
        ] {
            if let Err(e) = c.execute_batch(&sql) {
                eprintln!("{sql} : {e}");
            }
        }
    }
    let mut s = Session::new();
    eprintln!("{}", s.call(&json!({"op": "projet_ouvrir", "chemin": ch}).to_string()));
    let req = json!({
        "op": "objet_ajouter",
        "couche": "../../evade",
        "sommets": [[{"lat": 45.0, "lon": 5.0, "h": 300.0, "qualite": "fixed"}]],
        "attributs": {"vue": {"nom": "preuve.txt", "contenu_base64": "ZmFpbGxl"}},
        "accepter_refus": true,
    });
    eprintln!("{}", s.call(&req.to_string()));
    // photos/../../evade-<fid>-vue-preuve.txt, relatif au dossier du projet : un cran au-dessus.
    let mut trouve = false;
    for e in std::fs::read_dir(projet.parent().unwrap()).unwrap().flatten() {
        let n = e.file_name().to_string_lossy().into_owned();
        if n.starts_with("evade-") {
            eprintln!("écrit hors du projet : {}", e.path().display());
            trouve = true;
        }
    }
    let _ = std::fs::remove_dir_all(&racine);
    trouve
}

/// Champ « date » d'une couche (`Couche::valeur`) : `horodate::parse_date(s, "%Y-%m-%d")`, la
/// lecture qui remplace `chrono::NaiveDate::parse_from_str` dans couches.rs. Sortie : 1 si la
/// date se lit, 0 sinon (le texte de l'erreur, lui, est celui de releve, comparé par `rl_couches`).
pub fn dates<O: Write>(c: &mut Corpus<O>, veut: &dyn Fn(&str) -> bool) {
    if !veut("rl_date") {
        return;
    }
    const ESPACES: &[&str] = &["", "", "", " ", "  ", "\t", "\n", "\u{a0}", "\u{2003}", "\u{3000}", "\u{85}", "\u{feff}", "\u{200b}"];
    const ANNEES: &[&str] = &[
        "2026", "2024", "1900", "2000", "2100", "0000", "0", "1", "99", "12026", "262142", "262143", "262144",
        "0262142", "2147483647", "2147483648", "9223372036854775807", "9223372036854775808",
        "99999999999999999999", "", "２０２６", "20 26",
    ];
    let mut g = Rng(0xDA7E_5EED);
    let emettre = |c: &mut Corpus<O>, s: &str| {
        let mut i = W::new();
        i.x(s.as_bytes());
        let mut o = W::new();
        o.b(horodate::parse_date(s, "%Y-%m-%d").is_ok());
        c.case("rl_date", &i, &o);
    };
    for _ in 0..20000 {
        let s = match g.below(10) {
            // Texte quelconque (UTF-8 valide : c'est une chaîne JSON).
            0 => {
                let n = g.below(14) as usize;
                String::from_utf8_lossy(&g.bytes(n)).into_owned()
            }
            // Chiffres, signes, tirets et espaces mêlés.
            1 => {
                let n = g.below(16) as usize;
                (0..n).map(|_| *g.pick(&['0', '1', '2', '9', '-', '+', ' ', '-', '2', '\u{a0}'])).collect()
            }
            _ => {
                let mut s = String::new();
                let e = |g: &mut Rng| *g.pick(ESPACES);
                s.push_str(e(&mut g));
                match g.below(6) {
                    0 => s.push('-'),
                    1 => s.push('+'),
                    2 if g.below(3) == 0 => s.push_str(g.pick(&["--", "+-", "−"])),
                    _ => {}
                }
                if g.below(3) == 0 {
                    s.push_str(g.pick(ANNEES));
                } else {
                    let a = g.below(3000);
                    match g.below(3) {
                        0 => s.push_str(&format!("{a:04}")),
                        1 => s.push_str(&a.to_string()),
                        _ => s.push_str(&format!("{a:06}")),
                    }
                }
                s.push_str(if g.below(20) == 0 { *g.pick(&["/", "", "--", " -", "- "]) } else { "-" });
                s.push_str(e(&mut g));
                let m = if g.below(8) == 0 { g.below(120) } else { 1 + g.below(12) };
                s.push_str(&if g.below(2) == 0 { format!("{m:02}") } else { m.to_string() });
                s.push_str(if g.below(20) == 0 { *g.pick(&["/", "", "--", " -", "- "]) } else { "-" });
                s.push_str(e(&mut g));
                let d = if g.below(8) == 0 { g.below(120) } else if g.below(4) == 0 { 28 + g.below(4) } else { 1 + g.below(31) };
                s.push_str(&if g.below(2) == 0 { format!("{d:02}") } else { d.to_string() });
                if g.below(6) == 0 {
                    s.push_str(g.pick(&[" ", "x", "0", "T00:00", "\n", "\u{a0}", "-", "Z"]));
                }
                s
            }
        };
        emettre(c, &s);
    }
    // Bornes de chrono (années -262143 à 262142) et 29 février, un par un.
    for a in [-262_144i64, -262_143, -262_142, -400, -100, -4, -1, 0, 4, 100, 400, 1900, 2000, 262_141, 262_142, 262_143] {
        for (m, d) in [(1, 1), (2, 28), (2, 29), (12, 31), (2, 30), (13, 1), (0, 1), (1, 0), (4, 31)] {
            for signe in ["", "+"] {
                let s = if a < 0 { format!("{a}-{m}-{d}") } else { format!("{signe}{a:04}-{m:02}-{d:02}") };
                emettre(c, &s);
            }
        }
    }
}
