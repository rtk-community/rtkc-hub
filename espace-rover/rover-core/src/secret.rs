//! Secrets de la configuration : jamais leur valeur dans `rover.toml`, seulement où la lire.

use std::path::{Path, PathBuf};

use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};

/// Source d'un secret : fichier (conseillé, mode 0600) ou variable d'environnement.
#[derive(Debug, Clone, Default, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Secret {
    #[serde(default)]
    pub password_file: Option<PathBuf>,
    #[serde(default)]
    pub password_env: Option<String>,
}

impl Secret {
    pub fn is_set(&self) -> bool {
        self.password_file.is_some() || self.password_env.is_some()
    }

    /// Lit le secret. L'erreur ne contient jamais sa valeur.
    pub fn load(&self, base: &Path) -> Result<Option<String>> {
        if let Some(f) = &self.password_file {
            let p = if f.is_absolute() {
                f.clone()
            } else {
                base.join(f)
            };
            warn_if_readable_by_others(&p);
            let s = std::fs::read_to_string(&p)
                .with_context(|| format!("lecture du fichier de secret {}", p.display()))?;
            return Ok(Some(s.trim_end_matches(['\r', '\n']).to_string()));
        }
        if let Some(v) = &self.password_env {
            let s = std::env::var(v).with_context(|| format!("variable {v} absente"))?;
            return Ok(Some(s));
        }
        Ok(None)
    }
}

fn warn_if_readable_by_others(p: &Path) {
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        if let Ok(m) = std::fs::metadata(p) {
            if m.permissions().mode() & 0o077 != 0 {
                tracing::warn!(
                    "le fichier de secret {} est lisible par d'autres comptes (chmod 600 conseillé)",
                    p.display()
                );
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fichier(nom: &str) -> Secret {
        Secret {
            password_file: Some(PathBuf::from(nom)),
            password_env: None,
        }
    }

    #[test]
    fn fichier_relatif_a_la_configuration_sans_la_fin_de_ligne() {
        let d = tempfile::tempdir().unwrap();
        std::fs::write(d.path().join("mdp"), " essai \r\n\n").unwrap();
        let s = fichier("mdp");
        assert!(s.is_set());
        assert_eq!(s.load(d.path()).unwrap().as_deref(), Some(" essai "));
        // Chemin absolu : le dossier de la configuration ne compte pas.
        let abs = Secret {
            password_file: Some(d.path().join("mdp")),
            password_env: None,
        };
        assert_eq!(
            abs.load(Path::new("/absent")).unwrap().as_deref(),
            Some(" essai ")
        );
    }

    #[test]
    fn secret_absent_ou_illisible() {
        let d = tempfile::tempdir().unwrap();
        assert!(!Secret::default().is_set());
        assert_eq!(Secret::default().load(d.path()).unwrap(), None);
        let e = fichier("absent").load(d.path()).unwrap_err().to_string();
        assert!(e.contains("lecture du fichier de secret"), "{e}");
        let v = Secret {
            password_file: None,
            password_env: Some("RTKC_ESSAI_VARIABLE_ABSENTE".into()),
        };
        assert!(v.is_set());
        let e = v.load(d.path()).unwrap_err().to_string();
        assert_eq!(e, "variable RTKC_ESSAI_VARIABLE_ABSENTE absente");
    }

    #[test]
    fn mot_de_passe_ecrit_dans_la_configuration_refuse() {
        assert!(toml::from_str::<Secret>("password_file = \"mdp\"").is_ok());
        assert!(toml::from_str::<Secret>("password = \"faux\"").is_err());
    }
}
