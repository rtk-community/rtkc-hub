//! Per-caster consistent DB projection. Private credentials never implement Serialize/Debug.
use anyhow::{bail, Result};
use serde::Serialize;
use sqlx::PgPool;
#[derive(sqlx::FromRow)]
pub struct Member {
    mountpoint: String,
    origin: String,
    state: String,
    str_line: Option<String>,
    source_user: Option<String>,
    source_password: Option<String>,
}
pub struct Snapshot {
    pub revision: i64,
    members: Vec<Member>,
}
#[derive(Serialize)]
pub struct Readiness {
    pub revision: i64,
    pub members: usize,
    pub eligible: bool,
    pub problems: Vec<Problem>,
}
#[derive(Serialize)]
pub struct Problem {
    mountpoint: String,
    code: &'static str,
}
fn problem(m: &Member) -> Option<&'static str> {
    if !crate::castercfg::valid_mountpoint(&m.mountpoint) || m.mountpoint == "admin" {
        return Some("invalid_mountpoint");
    }
    if m.origin != "local" {
        return Some("remote_base_requires_relay");
    }
    if !matches!(m.state.as_str(), "validation" | "active" | "degraded") {
        return Some("base_not_publishable");
    }
    let Some(line) = m.str_line.as_ref() else {
        return Some("sourcetable_missing");
    };
    if line.len() > 4096
        || line.contains(['\n', '\r', '\0'])
        || !line.starts_with(&format!("STR;{};", m.mountpoint))
        || line.split(';').count() < 19
    {
        return Some("sourcetable_invalid");
    }
    let u = m.source_user.as_deref().unwrap_or(&m.mountpoint);
    let valid = |v: &str| {
        !v.is_empty()
            && v.len() <= 512
            && v.bytes()
                .all(|b| b.is_ascii_graphic() && b != b':' && b != b';')
    };
    if !valid(u) || !m.source_password.as_deref().is_some_and(valid) {
        return Some("source_credentials_missing_or_invalid");
    }
    None
}
impl Snapshot {
    pub fn readiness(&self) -> Readiness {
        let problems = self
            .members
            .iter()
            .filter_map(|m| {
                problem(m).map(|code| Problem {
                    mountpoint: m.mountpoint.clone(),
                    code,
                })
            })
            .collect::<Vec<_>>();
        Readiness {
            revision: self.revision,
            members: self.members.len(),
            eligible: problems.is_empty(),
            problems,
        }
    }
    /// Private worker-only files; no admin credential is inherited from another caster.
    pub fn project(&self, admin_secret: &str) -> Result<(String, String)> {
        if !self.readiness().eligible {
            bail!("caster membership projection refused");
        }
        if admin_secret.len() < 32
            || admin_secret.len() > 512
            || !admin_secret
                .bytes()
                .all(|b| b.is_ascii_graphic() && b != b':' && b != b';')
        {
            bail!("dedicated admin credential required");
        }
        let mut table = String::new();
        let mut auth = format!(
            "admin:admin:{}\n",
            crate::castercfg::auth_secret(true, "admin", "admin", admin_secret)
        );
        for m in &self.members {
            let Some(line) = m.str_line.as_ref() else {
                bail!("ligne de sourcetable absente pour {}", m.mountpoint);
            };
            table.push_str(line);
            table.push('\n');
            let user = m.source_user.as_deref().unwrap_or(&m.mountpoint);
            let hashed = crate::castercfg::auth_secret(
                true,
                &m.mountpoint,
                user,
                m.source_password.as_ref().ok_or_else(|| {
                    anyhow::anyhow!("mot de passe de source absent pour {}", m.mountpoint)
                })?,
            );
            if !hashed.starts_with("$6$") {
                bail!("credential hashing failed");
            }
            auth.push_str(&format!("{}:{user}:{hashed}\n", m.mountpoint));
        }
        if table.len() > 16 * 1024 * 1024 || auth.len() > 4 * 1024 * 1024 {
            bail!("projection budget exceeded");
        }
        Ok((table, auth))
    }
}
pub async fn load(pool: &PgPool, id: &str) -> Result<Snapshot> {
    let mut tx = pool.begin().await?;
    sqlx::query("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY")
        .execute(&mut *tx)
        .await?;
    let revision: i64 = sqlx::query_scalar("SELECT revision FROM public_casters WHERE id=$1")
        .bind(id)
        .fetch_one(&mut *tx)
        .await?;
    let members:Vec<Member>=sqlx::query_as("SELECT b.mountpoint,b.origin,b.state,b.str_line,b.source_user,b.source_password FROM bases b JOIN public_caster_mountpoints m ON m.mountpoint=b.mountpoint WHERE m.caster_id=$1 ORDER BY b.mountpoint LIMIT 10001").bind(id).fetch_all(&mut *tx).await?;
    if members.len() > 10000 {
        bail!("projection membership budget exceeded");
    }
    tx.commit().await?;
    Ok(Snapshot { revision, members })
}
#[cfg(test)]
mod tests {
    use super::*;
    fn member() -> Member {
        Member {
            mountpoint: "ONE".into(),
            origin: "local".into(),
            state: "active".into(),
            str_line: Some(
                "STR;ONE;Fixture;RTCM 3.3;;2;GPS;TEST;FRA;0;0;0;0;fixture;none;N;N;;".into(),
            ),
            source_user: None,
            source_password: Some("fixture-only-password".into()),
        }
    }
    #[test]
    fn snapshot_no_secrets_in_readiness() {
        let s = Snapshot {
            revision: 2,
            members: vec![member()],
        };
        let text = serde_json::to_string(&s.readiness()).unwrap();
        assert!(!text.contains("password"));
        assert!(s.readiness().eligible);
    }
    #[test]
    fn snapshot_refuses_injection_and_remote() {
        let mut m = member();
        m.str_line.as_mut().unwrap().push_str("\nSTR;OTHER;bad");
        assert_eq!(problem(&m), Some("sourcetable_invalid"));
        let mut m = member();
        m.origin = "proxy".into();
        assert_eq!(problem(&m), Some("remote_base_requires_relay"));
    }
    #[test]
    fn snapshot_private_hash_projection() {
        let s = Snapshot {
            revision: 2,
            members: vec![member()],
        };
        let (t, a) = s
            .project("synthetic-dedicated-admin-password-012345")
            .unwrap();
        assert!(t.contains("STR;ONE;"));
        assert!(!t.contains("OTHER"));
        assert!(!a.contains("fixture-only-password"));
        assert_eq!(a.lines().count(), 2);
        assert!(a.lines().all(|v| v.contains(":$6$")));
    }
    #[test]
    fn snapshot_refuses_invalid_or_missing_auth() {
        let mut m = member();
        m.source_password = None;
        let s = Snapshot {
            revision: 2,
            members: vec![m],
        };
        assert!(!s.readiness().eligible);
        assert!(s
            .project("synthetic-dedicated-admin-password-012345")
            .is_err());
    }
}
