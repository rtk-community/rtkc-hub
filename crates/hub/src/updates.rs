//! Mises à jour des stations (contrat 17) : manifeste signé (Ed25519), découpage d'un plan en
//! lots, automate du plan. Pur : la base de données et les routes sont dans `api::updates`.

use horodate::{Duration, Horodate};
use ring::signature::{Ed25519KeyPair, KeyPair, UnparsedPublicKey, ED25519};
use serde::{Deserialize, Serialize};
use serde_json::{json, Map, Value};
use std::path::Path;

pub const EDITIONS: [&str; 2] = ["station", "master"];
pub const ARCHS: [&str; 5] = [
    "aarch64-musl",
    "armv7-musl",
    "x86_64-musl",
    "aarch64-gnu",
    "x86_64-gnu",
];
/// Délai laissé à la nouvelle version pour confirmer avant retour arrière (station).
pub const CONFIRM_WITHIN_S: u64 = 300;

/// JSON canonique : clés triées à tous les niveaux, sans espace.
pub fn canonical(v: &Value) -> String {
    fn sort(v: &Value) -> Value {
        match v {
            Value::Object(m) => {
                let mut b: Vec<(&String, &Value)> = m.iter().collect();
                b.sort_by(|a, c| a.0.cmp(c.0));
                let mut out = Map::new();
                for (k, x) in b {
                    out.insert(k.clone(), sort(x));
                }
                Value::Object(out)
            }
            Value::Array(a) => Value::Array(a.iter().map(sort).collect()),
            x => x.clone(),
        }
    }
    serde_json::to_string(&sort(v)).unwrap_or_default()
}

/// Clé de signature du hub : PKCS#8 Ed25519 dans `dir/signing.key` (0600), créée au premier usage.
pub fn signing_key(dir: &Path) -> anyhow::Result<Ed25519KeyPair> {
    let p = dir.join("signing.key");
    let bytes = match std::fs::read(&p) {
        Ok(b) => b,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            std::fs::create_dir_all(dir)?;
            let rng = ring::rand::SystemRandom::new();
            let doc = Ed25519KeyPair::generate_pkcs8(&rng)
                .map_err(|_| anyhow::anyhow!("génération de la clé Ed25519"))?;
            #[cfg(unix)]
            {
                use std::io::Write;
                use std::os::unix::fs::OpenOptionsExt;
                let mut f = std::fs::OpenOptions::new()
                    .write(true)
                    .create_new(true)
                    .mode(0o600)
                    .open(&p)?;
                f.write_all(doc.as_ref())?;
            }
            #[cfg(not(unix))]
            std::fs::write(&p, doc.as_ref())?;
            doc.as_ref().to_vec()
        }
        Err(e) => return Err(e.into()),
    };
    Ed25519KeyPair::from_pkcs8(&bytes)
        .map_err(|_| anyhow::anyhow!("clé de signature illisible : {}", p.display()))
}

/// Nature de la déclaration de changement de clé (contrat 17, § 17.7 bis).
pub const ROTATION_KIND: &str = "rtkc-update-key-rotation";

/// Nouvelle clé de publication (PKCS#8), pas encore en service.
pub fn generate_pkcs8() -> anyhow::Result<Vec<u8>> {
    let rng = ring::rand::SystemRandom::new();
    Ed25519KeyPair::generate_pkcs8(&rng)
        .map(|d| d.as_ref().to_vec())
        .map_err(|_| anyhow::anyhow!("génération de la clé Ed25519"))
}

/// Déclaration de changement de clé, signée par l'ancienne clé (continuité) et par la nouvelle
/// (possession) : une station qui a épinglé `old_key` peut passer à `new_key` sans canal
/// extérieur, et seulement de proche en proche depuis la clé qu'elle a épinglée.
pub fn rotation_statement(
    old: &Ed25519KeyPair,
    new: &Ed25519KeyPair,
    hub_instance_id: &str,
    seq: i64,
    at: Horodate,
) -> Value {
    let statement = json!({
        "kind": ROTATION_KIND, "hub_instance_id": hub_instance_id, "seq": seq,
        "old_key": public_key_string(old), "new_key": public_key_string(new),
        "rotated_at_utc": at.format("%Y-%m-%dT%H:%M:%SZ"),
    });
    json!({
        "signature_old": sign(old, &statement),
        "signature_new": sign(new, &statement),
        "statement": statement,
    })
}

/// Vérifie une déclaration (les deux signatures, la nature) ; rend la nouvelle clé.
pub fn verify_rotation(r: &Value) -> Option<String> {
    let s = &r["statement"];
    let (old, new) = (s["old_key"].as_str()?, s["new_key"].as_str()?);
    (s["kind"] == ROTATION_KIND
        && old != new
        && verify(old, s, r["signature_old"].as_str()?)
        && verify(new, s, r["signature_new"].as_str()?))
    .then(|| new.to_string())
}

/// Clé épinglée → clé courante en suivant la chaîne des déclarations (ce que fera la station).
pub fn follow_rotations(pinned: &str, chain: &[Value]) -> String {
    let mut cur = pinned.to_string();
    for r in chain {
        if r["statement"]["old_key"].as_str() == Some(cur.as_str()) {
            match verify_rotation(r) {
                Some(n) => cur = n,
                None => break,
            }
        }
    }
    cur
}

/// Prépare la nouvelle clé (`signing.key.new-<horodatage>`, 0600) sans la mettre en service :
/// elle ne le sera qu'une fois la déclaration enregistrée (`commit_rotation`), ou au démarrage
/// suivant si le hub s'est arrêté entre les deux (`recover_rotation`).
pub fn stage_rotation(
    dir: &Path,
    new_pkcs8: &[u8],
    stamp: &str,
) -> anyhow::Result<std::path::PathBuf> {
    Ed25519KeyPair::from_pkcs8(new_pkcs8).map_err(|_| anyhow::anyhow!("nouvelle clé illisible"))?;
    let tmp = dir.join(format!("signing.key.new-{stamp}"));
    use std::io::Write;
    let mut o = std::fs::OpenOptions::new();
    o.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        o.mode(0o600);
    }
    let mut f = o.open(&tmp)?;
    f.write_all(new_pkcs8)?;
    f.sync_all()?;
    Ok(tmp)
}

/// Met en service une clé préparée : l'ancienne reste sous `signing.key.prev-<horodatage>` (lien
/// dur créé avant le remplacement, jamais de moment sans clé : `signing_key` en créerait une
/// autre), la nouvelle remplace `signing.key` par un renommage. Rend le chemin de l'ancienne.
pub fn commit_rotation(
    dir: &Path,
    staged: &Path,
    stamp: &str,
) -> anyhow::Result<std::path::PathBuf> {
    let cur = dir.join("signing.key");
    let prev = dir.join(format!("signing.key.prev-{stamp}"));
    std::fs::hard_link(&cur, &prev)
        .map_err(|e| anyhow::anyhow!("ancienne clé non conservée : {e}"))?;
    if let Err(e) = std::fs::rename(staged, &cur) {
        let _ = std::fs::remove_file(&prev);
        return Err(anyhow::anyhow!("nouvelle clé non installée : {e}"));
    }
    if let Ok(d) = std::fs::File::open(dir) {
        let _ = d.sync_all();
    }
    Ok(prev)
}

/// Préparation et mise en service d'un seul geste (essais).
pub fn install_rotation(
    dir: &Path,
    new_pkcs8: &[u8],
    stamp: &str,
) -> anyhow::Result<std::path::PathBuf> {
    let staged = stage_rotation(dir, new_pkcs8, stamp)?;
    commit_rotation(dir, &staged, stamp).inspect_err(|_| {
        let _ = std::fs::remove_file(&staged);
    })
}

/// Au démarrage : si la dernière clé déclarée n'est pas celle en service et qu'une clé préparée
/// lui correspond (arrêt entre l'enregistrement et la mise en service), la met en service. Les
/// clés préparées qui ne correspondent à aucune déclaration sont retirées. `true` si la clé a
/// changé.
pub fn recover_rotation(dir: &Path, declared: Option<&str>) -> anyhow::Result<bool> {
    let current = signing_key(dir).map(|k| public_key_string(&k))?;
    let mut changed = false;
    let mut staged: Vec<std::path::PathBuf> = std::fs::read_dir(dir)?
        .filter_map(|e| e.ok().map(|e| e.path()))
        .filter(|p| {
            p.file_name()
                .and_then(|n| n.to_str())
                .is_some_and(|n| n.starts_with("signing.key.new-"))
        })
        .collect();
    staged.sort();
    for p in staged {
        let key = std::fs::read(&p)
            .ok()
            .and_then(|b| Ed25519KeyPair::from_pkcs8(&b).ok())
            .map(|k| public_key_string(&k));
        let stamp = p
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("")
            .trim_start_matches("signing.key.new-")
            .to_string();
        if !changed && declared.is_some_and(|d| d != current) && key.as_deref() == declared {
            commit_rotation(dir, &p, &stamp)?;
            changed = true;
        } else {
            let _ = std::fs::remove_file(&p);
        }
    }
    Ok(changed)
}

/// Remet l'ancienne clé en service ; la clé écartée est gardée (`signing.key.rejected-*`).
pub fn undo_rotation(dir: &Path, prev: &Path) -> std::io::Result<()> {
    let cur = dir.join("signing.key");
    let stamp = Horodate::now().format("%Y%m%dT%H%M%S%.6f");
    let _ = std::fs::hard_link(&cur, dir.join(format!("signing.key.rejected-{stamp}")));
    let back = dir.join(format!("signing.key.undo-{stamp}"));
    std::fs::hard_link(prev, &back)?;
    std::fs::rename(&back, cur)
}

/// Clé publique au format annoncé dans `/meta` : `ed25519:<base64>`.
pub fn public_key_string(k: &Ed25519KeyPair) -> String {
    use base64::Engine;
    format!(
        "ed25519:{}",
        base64::engine::general_purpose::STANDARD.encode(k.public_key().as_ref())
    )
}

/// Signature du manifeste (octets canoniques) : `ed25519:<base64>`.
pub fn sign(k: &Ed25519KeyPair, manifest: &Value) -> String {
    use base64::Engine;
    let sig = k.sign(canonical(manifest).as_bytes());
    format!(
        "ed25519:{}",
        base64::engine::general_purpose::STANDARD.encode(sig.as_ref())
    )
}

fn decode(prefixed: &str) -> Option<Vec<u8>> {
    use base64::Engine;
    let b64 = prefixed.strip_prefix("ed25519:")?;
    base64::engine::general_purpose::STANDARD.decode(b64).ok()
}

/// Vérification d'un manifeste avec la clé publique annoncée (`ed25519:<base64>`).
pub fn verify(public: &str, manifest: &Value, signature: &str) -> bool {
    let (Some(pk), Some(sig)) = (decode(public), decode(signature)) else {
        return false;
    };
    UnparsedPublicKey::new(&ED25519, pk)
        .verify(canonical(manifest).as_bytes(), &sig)
        .is_ok()
}

/// Manifeste d'une version publiée.
pub fn manifest(
    edition: &str,
    arch: &str,
    version: &str,
    size: u64,
    sha256: &str,
    published_at: Horodate,
    hub_instance_id: &str,
) -> Value {
    json!({
        "edition": edition, "arch": arch, "version": version, "size": size, "sha256": sha256,
        "published_at_utc": published_at.to_rfc3339_secs(),
        "hub_instance_id": hub_instance_id,
    })
}

/// Version semver simple (X.Y.Z, suffixe libre après « - »).
pub fn version_ok(v: &str) -> bool {
    let core = v.split('-').next().unwrap_or("");
    let parts: Vec<&str> = core.split('.').collect();
    parts.len() == 3
        && parts
            .iter()
            .all(|p| !p.is_empty() && p.len() <= 6 && p.bytes().all(|b| b.is_ascii_digit()))
        && v.len() <= 48
        && v.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-')
}

/// Un lot du plan (contrat 17.3).
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Batch {
    pub at_utc: Horodate,
    /// Part cumulée de l'effectif (0 < share ≤ 1) ; ignorée si `mountpoints` est donné.
    #[serde(default)]
    pub share: Option<f64>,
    #[serde(default)]
    pub min: Option<usize>,
    #[serde(default)]
    pub mountpoints: Option<Vec<String>>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Plan {
    pub batches: Vec<Batch>,
    #[serde(default = "default_window")]
    pub window_min: i64,
    #[serde(default = "default_jitter")]
    pub jitter_min: i64,
}

fn default_window() -> i64 {
    120
}
fn default_jitter() -> i64 {
    15
}

/// Affectation d'une station à un lot, avec sa fenêtre.
#[derive(Debug, Clone, PartialEq)]
pub struct Slot {
    pub mountpoint: String,
    pub batch: usize,
    pub not_before: Horodate,
    pub not_after: Horodate,
}

/// Décalage aléatoire stable par station et par plan (secondes dans [0, jitter_min × 60)).
fn jitter_s(mountpoint: &str, salt: u64, jitter_min: i64) -> i64 {
    if jitter_min <= 0 {
        return 0;
    }
    let mut h: u64 = 0xcbf2_9ce4_8422_2325 ^ salt;
    for b in mountpoint.bytes() {
        h ^= b as u64;
        h = h.wrapping_mul(0x0100_0000_01b3);
    }
    (h % (jitter_min as u64 * 60)) as i64
}

/// Découpe l'effectif (trié, dédoublonné) en lots selon le plan. Les parts sont cumulées : un lot
/// prend les stations non encore affectées jusqu'à `share × n` (au moins `min`) ; le dernier lot à
/// `share = 1` prend le reste ; une liste explicite affecte ces stations-là. Les stations qu'aucun
/// lot ne couvre ne sont pas planifiées.
pub fn assign(plan: &Plan, mountpoints: &[String], salt: u64) -> Result<Vec<Slot>, String> {
    if plan.batches.is_empty() {
        return Err("au moins un lot".into());
    }
    if !(1..=24 * 60 * 7).contains(&plan.window_min) || !(0..=24 * 60).contains(&plan.jitter_min) {
        return Err("window_min de 1 à 10080, jitter_min de 0 à 1440".into());
    }
    let mut all: Vec<String> = mountpoints.to_vec();
    all.sort();
    all.dedup();
    let n = all.len();
    let mut taken = vec![false; n];
    let mut out = Vec::new();
    let mut prev_at: Option<Horodate> = None;
    for (bi, b) in plan.batches.iter().enumerate() {
        if let Some(p) = prev_at {
            if b.at_utc < p {
                return Err(format!(
                    "lot {} : heure antérieure au lot précédent",
                    bi + 1
                ));
            }
        }
        prev_at = Some(b.at_utc);
        let picks: Vec<usize> = if let Some(list) = &b.mountpoints {
            all.iter()
                .enumerate()
                .filter(|(i, m)| !taken[*i] && list.contains(m))
                .map(|(i, _)| i)
                .collect()
        } else {
            let share = b.share.unwrap_or(1.0);
            if !(0.0..=1.0).contains(&share) || share <= 0.0 {
                return Err(format!("lot {} : share entre 0 et 1", bi + 1));
            }
            let target = ((share * n as f64).ceil() as usize)
                .max(b.min.unwrap_or(1))
                .min(n);
            let already = taken.iter().filter(|t| **t).count();
            let want = target.saturating_sub(already);
            all.iter()
                .enumerate()
                .filter(|(i, _)| !taken[*i])
                .map(|(i, _)| i)
                .take(want)
                .collect()
        };
        for i in picks {
            taken[i] = true;
            let nb = b.at_utc + Duration::seconds(jitter_s(&all[i], salt, plan.jitter_min));
            out.push(Slot {
                mountpoint: all[i].clone(),
                batch: bi,
                not_before: nb,
                not_after: nb + Duration::minutes(plan.window_min),
            });
        }
    }
    Ok(out)
}

/// États d'une entrée de station qui comptent comme un échec du plan.
pub fn is_failure(state: &str) -> bool {
    matches!(state, "failed" | "rolled_back")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn changement_de_cle_enchaine() {
        let dir = std::env::temp_dir().join(format!("rotation-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let k1 = signing_key(&dir).unwrap();
        let p1 = public_key_string(&k1);
        let n2 = generate_pkcs8().unwrap();
        let k2 = Ed25519KeyPair::from_pkcs8(&n2).unwrap();
        let r1 = rotation_statement(&k1, &k2, "hub-essai", 1, Horodate::now());
        assert_eq!(
            verify_rotation(&r1).as_deref(),
            Some(public_key_string(&k2).as_str())
        );
        let prev = install_rotation(&dir, &n2, "20261107T200000Z").unwrap();
        // La clé en service est la nouvelle, l'ancienne est gardée à part.
        assert_eq!(
            public_key_string(&signing_key(&dir).unwrap()),
            public_key_string(&k2)
        );
        assert_eq!(
            public_key_string(&Ed25519KeyPair::from_pkcs8(&std::fs::read(&prev).unwrap()).unwrap()),
            p1
        );
        // Seconde rotation : la station épinglée sur la première clé suit la chaîne entière.
        let n3 = generate_pkcs8().unwrap();
        let k3 = Ed25519KeyPair::from_pkcs8(&n3).unwrap();
        let r2 = rotation_statement(&k2, &k3, "hub-essai", 2, Horodate::now());
        let p3 = public_key_string(&k3);
        assert_eq!(follow_rotations(&p1, &[r1.clone(), r2.clone()]), p3);
        assert_eq!(
            follow_rotations(&public_key_string(&k2), &[r1.clone(), r2.clone()]),
            p3
        );
        // Une clé étrangère n'est jamais rattachée ; une déclaration retouchée est refusée.
        let other = Ed25519KeyPair::from_pkcs8(&generate_pkcs8().unwrap()).unwrap();
        let po = public_key_string(&other);
        assert_eq!(follow_rotations(&po, &[r1.clone(), r2.clone()]), po);
        let mut forged = r2.clone();
        forged["statement"]["new_key"] = json!(po);
        assert!(verify_rotation(&forged).is_none());
        assert_eq!(
            follow_rotations(&p1, &[r1.clone(), forged]),
            public_key_string(&k2)
        );
        // Signée par la nouvelle clé seulement (sans l'ancienne) : refusée.
        let mut half = r1.clone();
        half["signature_old"] = half["signature_new"].clone();
        assert!(verify_rotation(&half).is_none());
        // Arrêt entre l'enregistrement de la déclaration et la mise en service : le démarrage
        // suivant met en service la clé préparée qui correspond à la déclaration (audit du 8/11).
        let n4 = generate_pkcs8().unwrap();
        let p4 = public_key_string(&Ed25519KeyPair::from_pkcs8(&n4).unwrap());
        stage_rotation(&dir, &n4, "20261108T040000Z").unwrap();
        let stray = generate_pkcs8().unwrap();
        stage_rotation(&dir, &stray, "20261108T040001Z").unwrap();
        assert!(recover_rotation(&dir, Some(&p4)).unwrap());
        assert_eq!(public_key_string(&signing_key(&dir).unwrap()), p4);
        // La clé préparée sans déclaration est retirée ; rien à faire au démarrage suivant.
        assert!(!dir.join("signing.key.new-20261108T040001Z").exists());
        assert!(!recover_rotation(&dir, Some(&p4)).unwrap());
        // Retour arrière : l'ancienne clé revient en service.
        let prev2 = install_rotation(&dir, &n3, "20261107T200100Z").unwrap();
        undo_rotation(&dir, &prev2).unwrap();
        assert_eq!(public_key_string(&signing_key(&dir).unwrap()), p4);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn canonique_et_signature() {
        let dir = tempfile::tempdir().unwrap();
        let k = signing_key(dir.path()).unwrap();
        let k2 = signing_key(dir.path()).unwrap();
        assert_eq!(
            public_key_string(&k),
            public_key_string(&k2),
            "clé relue identique"
        );
        let m = manifest(
            "station",
            "aarch64-musl",
            "0.6.0",
            123,
            "ab",
            Horodate::now(),
            "hub1",
        );
        let s = sign(&k, &m);
        assert!(verify(&public_key_string(&k), &m, &s));
        let mut altered = m.clone();
        altered["size"] = json!(124);
        assert!(!verify(&public_key_string(&k), &altered, &s));
        assert!(!verify("ed25519:AAAA", &m, &s));
        assert_eq!(
            canonical(&json!({"b": 1, "a": {"d": 2, "c": [3]}})),
            r#"{"a":{"c":[3],"d":2},"b":1}"#
        );
    }

    #[test]
    fn versions() {
        assert!(version_ok("0.6.0"));
        assert!(version_ok("1.2.3-rc1"));
        assert!(!version_ok("1.2"));
        assert!(!version_ok("v1.2.3"));
        assert!(!version_ok("1.2.3 "));
    }

    #[test]
    fn lots_par_part_et_par_liste() {
        let t0 = Horodate::now();
        let mps: Vec<String> = (1..=10).map(|i| format!("CT{i:02}")).collect();
        let plan = Plan {
            batches: vec![
                Batch {
                    at_utc: t0,
                    share: Some(0.05),
                    min: Some(1),
                    mountpoints: None,
                },
                Batch {
                    at_utc: t0 + Duration::hours(24),
                    share: Some(0.3),
                    min: None,
                    mountpoints: None,
                },
                Batch {
                    at_utc: t0 + Duration::hours(48),
                    share: Some(1.0),
                    min: None,
                    mountpoints: None,
                },
            ],
            window_min: 120,
            jitter_min: 15,
        };
        let s = assign(&plan, &mps, 7).unwrap();
        assert_eq!(s.len(), 10);
        let per_batch = |b: usize| s.iter().filter(|x| x.batch == b).count();
        assert_eq!((per_batch(0), per_batch(1), per_batch(2)), (1, 2, 7));
        for x in &s {
            let base = plan.batches[x.batch].at_utc;
            assert!(
                x.not_before >= base && x.not_before < base + Duration::minutes(15),
                "{x:?}"
            );
            assert_eq!(x.not_after - x.not_before, Duration::minutes(120));
        }
        assert_eq!(assign(&plan, &mps, 7).unwrap(), s, "aléa stable");
        // Liste explicite puis le reste.
        let plan2 = Plan {
            batches: vec![
                Batch {
                    at_utc: t0,
                    share: None,
                    min: None,
                    mountpoints: Some(vec!["CT05".into(), "CT09".into()]),
                },
                Batch {
                    at_utc: t0 + Duration::hours(1),
                    share: Some(1.0),
                    min: None,
                    mountpoints: None,
                },
            ],
            window_min: 60,
            jitter_min: 0,
        };
        let s2 = assign(&plan2, &mps, 1).unwrap();
        let b0: Vec<&str> = s2
            .iter()
            .filter(|x| x.batch == 0)
            .map(|x| x.mountpoint.as_str())
            .collect();
        assert_eq!(b0, ["CT05", "CT09"]);
        assert_eq!(s2.iter().filter(|x| x.batch == 1).count(), 8);
        // Lots dans le désordre refusés.
        let bad = Plan {
            batches: vec![
                Batch {
                    at_utc: t0 + Duration::hours(1),
                    share: Some(0.5),
                    min: None,
                    mountpoints: None,
                },
                Batch {
                    at_utc: t0,
                    share: Some(1.0),
                    min: None,
                    mountpoints: None,
                },
            ],
            window_min: 60,
            jitter_min: 0,
        };
        assert!(assign(&bad, &mps, 1).is_err());
    }
}
