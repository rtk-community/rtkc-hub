//! Lecture des fichiers de produits GNSS (SP3, CLK, BIA, ANTEX, RINEX).
//!
//! Ces formats sont en ASCII, mais les commentaires d'en-tête ne le sont pas toujours : les OSB.BIA
//! officiels de CODE portent des noms d'auteurs en Latin-1 (« Jäggi »). `read_to_string` refuse
//! tout le fichier pour un octet non UTF-8 ; ici l'octet est remplacé (U+FFFD) et le reste du
//! fichier, purement ASCII là où il compte, est lu normalement.

use std::path::Path;

/// Contenu texte de `path`, les séquences non UTF-8 remplacées par U+FFFD.
pub fn read_lossy(path: impl AsRef<Path>) -> std::io::Result<String> {
    let bytes = std::fs::read(path)?;
    Ok(match String::from_utf8(bytes) {
        Ok(s) => s,
        Err(e) => String::from_utf8_lossy(e.as_bytes()).into_owned(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn latin1_de_code_accepte() {
        let d = std::env::temp_dir().join(format!("textfile-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        let p = d.join("osb.bia");
        // « Jäggi » en Latin-1 (0xE4), comme dans l'en-tête des OSB.BIA de CODE.
        std::fs::write(
            &p,
            b"%=BIA 1.00 COD\n* R. Dach, A. J\xe4ggi\n+BIAS/SOLUTION\n",
        )
        .unwrap();
        assert!(std::fs::read_to_string(&p).is_err());
        let t = read_lossy(&p).unwrap();
        assert!(t.contains("J\u{FFFD}ggi") && t.contains("+BIAS/SOLUTION"));
        std::fs::write(&p, "déjà UTF-8").unwrap();
        assert_eq!(read_lossy(&p).unwrap(), "déjà UTF-8");
        std::fs::remove_dir_all(&d).unwrap();
    }
}
