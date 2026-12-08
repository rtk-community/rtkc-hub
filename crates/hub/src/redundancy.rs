//! Read-only projection of a local controller report. Never grants authority.
use serde::{Deserialize, Serialize};
use std::path::Path;

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Report {
    pub schema: u64,
    pub observed_unix_ms: u64,
    pub node: String,
    pub hub: Hub,
    pub ginan: Compute,
}
#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Hub {
    pub role: HubRole,
    pub generation: u64,
    pub authority_revoked: bool,
    pub peer_healthy: Option<bool>,
    pub replication_lag_seconds: Option<f64>,
}
#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum HubRole {
    Standby,
    Active,
    Blocked,
    Promoting,
    Joining,
    Unconfigured,
}
#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Compute {
    pub phase: ComputePhase,
    pub generation: u64,
    pub worker: Option<String>,
}
#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum ComputePhase {
    Idle,
    Preparing,
    Converging,
    Publishing,
    Blocked,
    Unconfigured,
}
#[derive(Debug, Serialize)]
pub struct Status {
    pub state: &'static str,
    pub age_seconds: Option<u64>,
    pub report: Option<Report>,
    pub control_available: bool,
}

fn unavailable(state: &'static str) -> Status {
    Status {
        state,
        age_seconds: None,
        report: None,
        control_available: false,
    }
}
fn identity(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 64
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
}
fn decode(raw: &[u8], now: u64) -> Status {
    let Ok(r) = serde_json::from_slice::<Report>(raw) else {
        return unavailable("invalid");
    };
    if r.schema != 1
        || !identity(&r.node)
        || r.ginan.worker.as_deref().is_some_and(|s| !identity(s))
        || r.hub
            .replication_lag_seconds
            .is_some_and(|v| !v.is_finite() || v < 0.0)
        || r.observed_unix_ms > now
    {
        return unavailable("invalid");
    }
    let age = now - r.observed_unix_ms;
    if age > 15_000 {
        return Status {
            age_seconds: Some(age / 1000),
            ..unavailable("stale")
        };
    }
    Status {
        state: "recent",
        age_seconds: Some(age / 1000),
        report: Some(r),
        control_available: false,
    }
}

#[cfg(unix)]
fn read_private(path: &Path) -> std::io::Result<Vec<u8>> {
    use std::ffi::CString;
    use std::fs::File;
    use std::io::Read;
    use std::os::fd::{AsRawFd, FromRawFd};
    use std::os::unix::ffi::OsStrExt;
    use std::os::unix::fs::MetadataExt;
    use std::path::Component;
    let bad = || std::io::Error::other("invalid controller report");
    if !path.is_absolute() {
        return Err(bad());
    }
    let parts: Vec<_> = path.components().collect();
    if parts.len() < 2 {
        return Err(bad());
    }
    let mut current = File::open("/")?;
    for (i, part) in parts.iter().enumerate().skip(1) {
        let Component::Normal(name) = part else {
            return Err(bad());
        };
        let name = CString::new(name.as_bytes()).map_err(|_| bad())?;
        let flags = libc::O_RDONLY
            | libc::O_NOFOLLOW
            | libc::O_CLOEXEC
            | libc::O_NONBLOCK
            | if i + 1 < parts.len() {
                libc::O_DIRECTORY
            } else {
                0
            };
        // SAFETY: current owns a live directory fd; name is a NUL-terminated local component.
        let fd = unsafe { libc::openat(current.as_raw_fd(), name.as_ptr(), flags) };
        if fd < 0 {
            return Err(std::io::Error::last_os_error());
        }
        // SAFETY: openat returned a new, uniquely owned descriptor.
        current = unsafe { File::from_raw_fd(fd) };
    }
    let before = current.metadata()?;
    // SAFETY: geteuid has no pointer arguments or side effects.
    let uid = unsafe { libc::geteuid() };
    if !before.is_file()
        || before.nlink() != 1
        || before.uid() != uid
        || before.mode() & 0o777 != 0o600
        || before.len() > 16384
    {
        return Err(bad());
    }
    let mut raw = Vec::new();
    (&mut current).take(16385).read_to_end(&mut raw)?;
    let after = current.metadata()?;
    if raw.len() > 16384
        || raw.len() as u64 != before.len()
        || (
            before.len(),
            before.mtime(),
            before.mtime_nsec(),
            before.ctime(),
            before.ctime_nsec(),
        ) != (
            after.len(),
            after.mtime(),
            after.mtime_nsec(),
            after.ctime(),
            after.ctime_nsec(),
        )
    {
        return Err(bad());
    }
    Ok(raw)
}
#[cfg(not(unix))]
fn read_private(_: &Path) -> std::io::Result<Vec<u8>> {
    Err(std::io::Error::other("unsupported platform"))
}
pub fn read_status(path: Option<&Path>, now: u64) -> Status {
    let Some(path) = path else {
        return unavailable("unconfigured");
    };
    match read_private(path) {
        Ok(raw) => decode(&raw, now),
        Err(_) => unavailable("unavailable"),
    }
}
pub fn configured_status() -> Status {
    let path = std::env::var_os("FAILOVER_STATUS_FILE");
    let now = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .ok()
        .and_then(|d| u64::try_from(d.as_millis()).ok());
    match now {
        Some(now) => read_status(path.as_deref().map(Path::new), now),
        None => unavailable("invalid"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn sample() -> serde_json::Value {
        serde_json::json!({"schema":1,"observed_unix_ms":1000,"node":"hub-a",
            "hub":{"role":"active","generation":2,"authority_revoked":false,"peer_healthy":true,"replication_lag_seconds":0.5},
            "ginan":{"phase":"converging","generation":3,"worker":"worker-a"}})
    }
    #[test]
    fn recent_is_observation_only_and_stale_hides_roles() {
        let raw = serde_json::to_vec(&sample()).unwrap();
        let current = decode(&raw, 16000);
        assert_eq!(current.state, "recent");
        assert!(!current.control_available);
        let stale = decode(&raw, 16001);
        assert_eq!(stale.state, "stale");
        assert!(stale.report.is_none());
        assert_eq!(decode(&raw, 999).state, "invalid");
    }
    #[test]
    fn secrets_unknown_fields_and_wrong_types_are_not_projected() {
        for (pointer, value) in [
            ("/password", serde_json::json!("PRIVATE")),
            ("/schema", serde_json::json!(true)),
            ("/node", serde_json::json!("https://private@host")),
            ("/ginan/generation", serde_json::json!(true)),
            ("/hub/role", serde_json::json!("secret")),
            ("/hub/replication_lag_seconds", serde_json::json!(-1)),
        ] {
            let mut v = sample();
            if pointer == "/password" {
                v["password"] = value;
            } else {
                *v.pointer_mut(pointer).unwrap() = value;
            }
            let result = decode(&serde_json::to_vec(&v).unwrap(), 1000);
            assert_eq!(result.state, "invalid");
            assert!(result.report.is_none());
        }
    }
    #[cfg(unix)]
    #[test]
    fn bounded_private_file_and_no_follow_parents() {
        use std::os::unix::fs::{symlink, PermissionsExt};
        let d = tempfile::tempdir().unwrap();
        let p = d.path().join("report");
        std::fs::write(&p, serde_json::to_vec(&sample()).unwrap()).unwrap();
        std::fs::set_permissions(&p, std::fs::Permissions::from_mode(0o600)).unwrap();
        assert_eq!(read_status(Some(&p), 1000).state, "recent");
        let link = d.path().join("alias");
        symlink(&p, &link).unwrap();
        assert_eq!(read_status(Some(&link), 1000).state, "unavailable");
        let dirlink = d.path().join("parent");
        symlink(d.path(), &dirlink).unwrap();
        assert_eq!(
            read_status(Some(&dirlink.join("report")), 1000).state,
            "unavailable"
        );
        std::fs::set_permissions(&p, std::fs::Permissions::from_mode(0o644)).unwrap();
        assert_eq!(read_status(Some(&p), 1000).state, "unavailable");
        std::fs::set_permissions(&p, std::fs::Permissions::from_mode(0o600)).unwrap();
        std::fs::write(&p, vec![b'x'; 16385]).unwrap();
        assert_eq!(read_status(Some(&p), 1000).state, "unavailable");
        assert_eq!(read_status(None, 1000).state, "unconfigured");
    }
}
