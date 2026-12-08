//! Agent serveur `hub-host` : relève le matériel et le système de l'hôte (processeur, température,
//! mémoire, disque, réseau, conteneurs Docker) et les envoie au back-office
//! (`POST /api/v1/host/report`, jeton `HOST_AGENT_TOKEN`). Relaie les demandes d'action de
//! l'opérateur (mise à jour système, nettoyage Docker, redémarrage) à l'hôte par un fichier que le
//! service systemd `rtkc-hub-host` exécute (voir deploy/host/).
//!
//! Tourne dans un conteneur avec `network_mode: host`, `pid: host`, `/` monté en lecture seule
//! sur `/host`, la socket Docker en lecture, et `./data/host` en écriture (`/var/lib/hub/host`).
//! Sans privilège : tout est lu dans /proc, /sys et la socket Docker ; rien n'est exécuté ici.
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use serde_json::{json, Value};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};

struct Paths {
    proc: PathBuf,
    sys: PathBuf,
    root: PathBuf,
    state: PathBuf,
    docker: PathBuf,
}

fn parse_online_cpu_ids(text: &str) -> Option<Vec<u32>> {
    if text.len() > 32768 {
        return None;
    }
    let mut ids = std::collections::BTreeSet::new();
    for part in text.trim().split(',') {
        let (first, last) = part.split_once('-').unwrap_or((part, part));
        let first = first.parse::<u32>().ok()?;
        let last = last.parse::<u32>().ok()?;
        if last < first || last > 65535 || last - first >= 4096 {
            return None;
        }
        for n in first..=last {
            if !ids.insert(n) || ids.len() > 4096 {
                return None;
            }
        }
    }
    if ids.is_empty() {
        None
    } else {
        Some(ids.into_iter().collect())
    }
}

#[cfg(test)]
#[test]
fn online_cpu_ranges_are_bounded_and_not_assumed_contiguous() {
    assert_eq!(
        parse_online_cpu_ids("0-2,8,10-11\n"),
        Some(vec![0, 1, 2, 8, 10, 11])
    );
    for invalid in ["", "3-1", "0-65535", "0,0", "0-1,1", "x", "-1"] {
        assert_eq!(parse_online_cpu_ids(invalid), None);
    }
}

fn env_or(k: &str, d: &str) -> String {
    std::env::var(k)
        .ok()
        .filter(|v| !v.trim().is_empty())
        .unwrap_or_else(|| d.to_string())
}

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    rtkc_hub::config::init_tracing();
    let hub = env_or("HUB_URL", "http://127.0.0.1:80");
    let token = std::env::var("HOST_AGENT_TOKEN")
        .ok()
        .filter(|t| !t.trim().is_empty());
    let Some(token) = token else {
        anyhow::bail!("HOST_AGENT_TOKEN manquant (voir .env)");
    };
    let p = Paths {
        proc: PathBuf::from(env_or("HOST_PROC", "/proc")),
        sys: PathBuf::from(env_or("HOST_SYS", "/host/sys")),
        root: PathBuf::from(env_or("HOST_ROOT", "/host")),
        state: PathBuf::from(env_or("HOST_STATE_DIR", "/var/lib/hub/host")),
        docker: PathBuf::from(env_or("DOCKER_SOCK", "/var/run/docker.sock")),
    };
    let interval = Duration::from_secs(env_or("HOST_INTERVAL_S", "30").parse().unwrap_or(30));
    let http = reqwest::Client::builder()
        .timeout(Duration::from_secs(15))
        .build()?;
    let mut prev_cpu: Option<(u64, u64)> = None;
    let mut prev_net: Option<(u64, u64, std::time::Instant)> = None;
    let mut last_inventory = std::time::Instant::now() - Duration::from_secs(3600);
    tracing::info!(
        "agent serveur : relevés toutes les {} s vers {hub}",
        interval.as_secs()
    );
    loop {
        let mut report = json!({});
        // Processeur.
        let (cpu_pct, load_1) = cpu(&p, &mut prev_cpu);
        report["cpu_pct"] = json!(cpu_pct);
        report["load_1"] = json!(load_1);
        report["temp_c"] = json!(temperature(&p));
        let (mem, swap) = memory(&p);
        report["mem_used_pct"] = json!(mem);
        report["swap_used_pct"] = json!(swap);
        let disks = disks(&p);
        report["disk_used_pct"] = json!(disks.first().and_then(|d| d["used_pct"].as_f64()));
        let (rx, tx, ifaces) = network(&p, &mut prev_net);
        report["net_rx_bps"] = json!(rx);
        report["net_tx_bps"] = json!(tx);
        report["throttled"] = json!(throttled(&p));
        let (containers, storage_paths) = docker_stats(&p).await.unwrap_or_default();
        report["data"] = json!({ "disks": disks, "ifaces": ifaces, "containers": containers, "uptime_s": uptime(&p) });
        report["data"]["capacity"] = json!({"online_cpu_ids":read(&p.sys.join("devices/system/cpu/online")).and_then(|s|parse_online_cpu_ids(&s)),"memory_bytes":meminfo(&p).get("MemTotal")});
        // Same host namespace as HOST_ROOT/HOST_SYS, never the Hub container's disks.
        report["data"]["storage"] = rtkc_hub::storage_inventory::collect(
            &p.sys,
            &p.proc.join("1/mountinfo"),
            &p.root,
            &storage_paths,
        );
        rtkc_hub::storage_inventory::enrich_smart(
            &mut report["data"]["storage"],
            p.root == Path::new("/"),
        )
        .await;
        if p.root != Path::new("/") {
            rtkc_hub::storage_inventory::load_host_smart(
                &mut report["data"]["storage"],
                &p.state.join("storage-smart.json"),
            );
        }
        // Résultat d'action récent : relu à chaque tour pour clore la demande au plus vite.
        let result_fresh = std::fs::metadata(p.state.join("action-result.json"))
            .and_then(|m| m.modified())
            .map(|t| {
                t.elapsed()
                    .map(|e| e < Duration::from_secs(900))
                    .unwrap_or(false)
            })
            .unwrap_or(false);
        if last_inventory.elapsed() >= Duration::from_secs(600) || result_fresh {
            report["inventory"] = inventory(&p).await;
            // État de la sauvegarde chiffrée (deploy/host/rtkc-hub-backup.sh, jalon 10).
            report["inventory"]["backup"] =
                read_json(&p.state.join("backup.json")).unwrap_or(Value::Null);
            report["updates"] = read_json(&p.state.join("updates.json")).unwrap_or(json!({}));
            report["last_action"] =
                read_json(&p.state.join("action-result.json")).unwrap_or(Value::Null);
            last_inventory = std::time::Instant::now();
        }
        match http
            .post(format!("{hub}/api/v1/host/report"))
            .header("x-host-token", &token)
            .json(&report)
            .send()
            .await
        {
            Ok(r) if r.status().is_success() => {
                // Demande d'action en attente : écrite pour l'hôte.
                if let Ok(v) = r.json::<Value>().await {
                    if let Some(req) = v["request"].as_str() {
                        let f = p.state.join("request");
                        if let Err(e) = std::fs::write(&f, format!("{req}\n")) {
                            tracing::warn!("demande {req} : {e}");
                        } else {
                            tracing::info!("demande {req} transmise à l'hôte ({})", f.display());
                        }
                        // L'inventaire et le résultat seront relus au prochain tour.
                        last_inventory = std::time::Instant::now() - Duration::from_secs(600)
                            + Duration::from_secs(60);
                    }
                }
            }
            Ok(r) => tracing::warn!("rapport refusé : HTTP {}", r.status()),
            Err(e) => tracing::warn!("back-office injoignable : {e}"),
        }
        tokio::time::sleep(interval).await;
    }
}

fn read(p: &Path) -> Option<String> {
    std::fs::read_to_string(p).ok()
}

fn read_json(p: &Path) -> Option<Value> {
    serde_json::from_str(&read(p)?).ok()
}

/// Charge processeur (%) depuis /proc/stat entre deux relevés, et charge à 1 min.
fn cpu(p: &Paths, prev: &mut Option<(u64, u64)>) -> (Option<f64>, Option<f64>) {
    let stat = read(&p.proc.join("stat"));
    let mut pct = None;
    if let Some(line) = stat.as_deref().and_then(|s| s.lines().next()) {
        let v: Vec<u64> = line
            .split_whitespace()
            .skip(1)
            .filter_map(|x| x.parse().ok())
            .collect();
        if v.len() >= 4 {
            let idle = v[3] + v.get(4).copied().unwrap_or(0);
            let total: u64 = v.iter().sum();
            if let Some((pt, pi)) = *prev {
                let dt = total.saturating_sub(pt);
                if dt > 0 {
                    pct = Some(
                        ((dt - idle.saturating_sub(pi).min(dt)) as f64 / dt as f64 * 1000.0)
                            .round()
                            / 10.0,
                    );
                }
            }
            *prev = Some((total, idle));
        }
    }
    let load = read(&p.proc.join("loadavg"))
        .and_then(|s| s.split_whitespace().next().and_then(|x| x.parse().ok()));
    (pct, load)
}

/// Température (°C) : zones thermiques (max), sinon hwmon.
fn temperature(p: &Paths) -> Option<f64> {
    let mut best: Option<f64> = None;
    if let Ok(rd) = std::fs::read_dir(p.sys.join("class/thermal")) {
        for e in rd.flatten() {
            if e.file_name().to_string_lossy().starts_with("thermal_zone") {
                if let Some(t) =
                    read(&e.path().join("temp")).and_then(|s| s.trim().parse::<f64>().ok())
                {
                    let c = t / 1000.0;
                    if c > -40.0 && c < 150.0 {
                        best = Some(best.map_or(c, |b: f64| b.max(c)));
                    }
                }
            }
        }
    }
    if best.is_none() {
        if let Ok(rd) = std::fs::read_dir(p.sys.join("class/hwmon")) {
            for e in rd.flatten() {
                if let Some(t) =
                    read(&e.path().join("temp1_input")).and_then(|s| s.trim().parse::<f64>().ok())
                {
                    best = Some(best.map_or(t / 1000.0, |b: f64| b.max(t / 1000.0)));
                }
            }
        }
    }
    best.map(|c| (c * 10.0).round() / 10.0)
}

fn meminfo(p: &Paths) -> HashMap<String, u64> {
    read(&p.proc.join("meminfo"))
        .map(|s| {
            s.lines()
                .filter_map(|l| {
                    let mut it = l.split(':');
                    let k = it.next()?.trim().to_string();
                    let v = it.next()?.split_whitespace().next()?.parse::<u64>().ok()?;
                    Some((k, v * 1024))
                })
                .collect()
        })
        .unwrap_or_default()
}

fn memory(p: &Paths) -> (Option<f64>, Option<f64>) {
    let m = meminfo(p);
    let pct = |used: u64, total: u64| {
        (total > 0).then(|| (used as f64 / total as f64 * 1000.0).round() / 10.0)
    };
    let total = m.get("MemTotal").copied().unwrap_or(0);
    let avail = m.get("MemAvailable").copied().unwrap_or(0);
    let st = m.get("SwapTotal").copied().unwrap_or(0);
    let sf = m.get("SwapFree").copied().unwrap_or(0);
    (
        pct(total.saturating_sub(avail), total),
        if st > 0 { pct(st - sf, st) } else { Some(0.0) },
    )
}

fn uptime(p: &Paths) -> Option<f64> {
    read(&p.proc.join("uptime")).and_then(|s| s.split_whitespace().next()?.parse().ok())
}

/// Systèmes de fichiers de l'hôte (racine en premier) : utilisation par statvfs sur /host/<point>.
fn disks(p: &Paths) -> Vec<Value> {
    let mut out = Vec::new();
    let mounts = read(&p.proc.join("mounts")).unwrap_or_default();
    let mut seen = std::collections::BTreeSet::new();
    for l in mounts.lines() {
        let f: Vec<&str> = l.split_whitespace().collect();
        if f.len() < 3 {
            continue;
        }
        let (dev, mnt, fs) = (f[0], f[1], f[2]);
        if !dev.starts_with("/dev/")
            || !matches!(fs, "ext4" | "ext3" | "xfs" | "btrfs" | "vfat" | "f2fs")
            || mnt.starts_with("/host") && mnt != "/host"
        {
            continue;
        }
        // Dans le conteneur, la racine de l'hôte est montée sur /host ; ses autres points de montage
        // apparaissent sous /host/<point>.
        let local = if mnt == "/" || mnt == "/host" {
            p.root.clone()
        } else {
            p.root.join(mnt.trim_start_matches('/'))
        };
        let key = if mnt == "/host" {
            "/".to_string()
        } else {
            mnt.to_string()
        };
        if !seen.insert(key.clone()) {
            continue;
        }
        if let Some((total, free)) = statvfs(&local) {
            if total > 0 {
                out.push(json!({ "mount": key, "device": dev, "fs": fs, "total_bytes": total, "free_bytes": free,
                                 "used_pct": ((total - free) as f64 / total as f64 * 1000.0).round() / 10.0 }));
            }
        }
    }
    out.sort_by_key(|d| if d["mount"] == "/" { 0 } else { 1 });
    out
}

fn statvfs(path: &Path) -> Option<(u64, u64)> {
    use std::ffi::CString;
    use std::os::unix::ffi::OsStrExt;
    let c = CString::new(path.as_os_str().as_bytes()).ok()?;
    let mut st: libc::statvfs = unsafe { std::mem::zeroed() };
    // SAFETY : appel système sur un chemin C valide et une structure allouée.
    let r = unsafe { libc::statvfs(c.as_ptr(), &mut st) };
    if r != 0 {
        return None;
    }
    let total = st.f_blocks as u64 * st.f_frsize as u64;
    let free = st.f_bavail as u64 * st.f_frsize as u64;
    Some((total, free))
}

/// Débits réseau (octets/s, toutes interfaces physiques) et détail par interface.
fn network(
    p: &Paths,
    prev: &mut Option<(u64, u64, std::time::Instant)>,
) -> (Option<f64>, Option<f64>, Vec<Value>) {
    let dev = read(&p.proc.join("net/dev")).unwrap_or_default();
    let mut rx_total = 0u64;
    let mut tx_total = 0u64;
    let mut ifaces = Vec::new();
    for l in dev.lines().skip(2) {
        let Some((name, rest)) = l.split_once(':') else {
            continue;
        };
        let name = name.trim();
        if name == "lo" || name.starts_with("veth") || name.starts_with("br-") || name == "docker0"
        {
            continue;
        }
        let v: Vec<u64> = rest
            .split_whitespace()
            .filter_map(|x| x.parse().ok())
            .collect();
        if v.len() < 16 {
            continue;
        }
        rx_total += v[0];
        tx_total += v[8];
        let oper = read(&p.sys.join("class/net").join(name).join("operstate"))
            .map(|s| s.trim().to_string());
        ifaces.push(json!({ "name": name, "rx_bytes": v[0], "tx_bytes": v[8], "rx_errors": v[2], "tx_errors": v[10], "rx_dropped": v[3], "state": oper }));
    }
    let now = std::time::Instant::now();
    let rates = prev.map(|(prx, ptx, pt)| {
        let dt = now.duration_since(pt).as_secs_f64().max(0.001);
        (
            (rx_total.saturating_sub(prx) as f64 / dt).round(),
            (tx_total.saturating_sub(ptx) as f64 / dt).round(),
        )
    });
    *prev = Some((rx_total, tx_total, now));
    (rates.map(|r| r.0), rates.map(|r| r.1), ifaces)
}

/// Raspberry Pi : état de bridage (sous-tension, limitation thermique) écrit par le script hôte
/// (`vcgencmd get_throttled`) ; sinon inconnu.
fn throttled(p: &Paths) -> Option<bool> {
    read_json(&p.state.join("updates.json")).and_then(|v| v["throttled"].as_bool())
}

/// Inventaire : noyau, système, modèle (Raspberry Pi), processeurs, mémoire, version du hub.
async fn inventory(p: &Paths) -> Value {
    let os = read(&p.root.join("etc/os-release")).and_then(|s| {
        s.lines()
            .find(|l| l.starts_with("PRETTY_NAME="))
            .map(|l| l[12..].trim_matches('"').to_string())
    });
    let model = read(&p.proc.join("device-tree/model"))
        .map(|s| s.trim_end_matches('\0').trim().to_string())
        .or_else(|| {
            read(&p.sys.join("firmware/devicetree/base/model"))
                .map(|s| s.trim_end_matches('\0').trim().to_string())
        });
    let kernel = read(&p.proc.join("sys/kernel/osrelease")).map(|s| s.trim().to_string());
    let hostname = read(&p.proc.join("sys/kernel/hostname")).map(|s| s.trim().to_string());
    let ncpu = read(&p.proc.join("cpuinfo"))
        .map(|s| s.lines().filter(|l| l.starts_with("processor")).count())
        .unwrap_or(0);
    let mem_total = meminfo(p).get("MemTotal").copied();
    let docker = docker_version(p).await;
    json!({ "hostname": hostname, "os": os, "kernel": kernel, "model": model, "cpus": ncpu, "mem_total_bytes": mem_total,
            "docker": docker, "hub_version": env!("CARGO_PKG_VERSION"), "arch": std::env::consts::ARCH })
}

/// Requête HTTP/1.1 minimale sur la socket Docker (lecture seule).
async fn docker_get(p: &Paths, path: &str) -> anyhow::Result<Value> {
    let mut s = tokio::net::UnixStream::connect(&p.docker).await?;
    s.write_all(
        format!("GET {path} HTTP/1.1\r\nHost: docker\r\nConnection: close\r\n\r\n").as_bytes(),
    )
    .await?;
    let mut buf = Vec::new();
    tokio::time::timeout(Duration::from_secs(10), s.read_to_end(&mut buf)).await??;
    let text = String::from_utf8_lossy(&buf);
    let (head, body) = text
        .split_once("\r\n\r\n")
        .ok_or_else(|| anyhow::anyhow!("réponse Docker invalide"))?;
    let body = if head
        .to_ascii_lowercase()
        .contains("transfer-encoding: chunked")
    {
        dechunk(body)
    } else {
        body.to_string()
    };
    Ok(serde_json::from_str(&body)?)
}

fn dechunk(s: &str) -> String {
    let mut out = String::new();
    let mut rest = s;
    while let Some((len, after)) = rest.split_once("\r\n") {
        let n = usize::from_str_radix(len.trim().split(';').next().unwrap_or("0"), 16).unwrap_or(0);
        if n == 0 || after.len() < n {
            break;
        }
        out.push_str(&after[..n]);
        rest = after[n..].trim_start_matches("\r\n");
    }
    out
}

async fn docker_version(p: &Paths) -> Option<String> {
    docker_get(p, "/version")
        .await
        .ok()
        .and_then(|v| v["Version"].as_str().map(String::from))
}

/// Conteneurs du projet : état, processeur (%), mémoire, redémarrages.
fn data_mount(info: &Value, key: &str, default: &str) -> Option<PathBuf> {
    use std::path::Component;
    let prefix = format!("{key}=");
    let settings: Vec<_> = info["Config"]["Env"]
        .as_array()
        .into_iter()
        .flatten()
        .filter_map(Value::as_str)
        .filter_map(|s| s.strip_prefix(&prefix))
        .collect();
    if settings.len() > 1 {
        return None;
    }
    let setting = settings.first().copied().unwrap_or(default);
    if setting.len() > 4096 {
        return None;
    }
    let target = Path::new(setting);
    let ordinary = |p: &Path| {
        p.is_absolute()
            && p.components()
                .all(|c| matches!(c, Component::RootDir | Component::Normal(_)))
    };
    if !ordinary(target) {
        return None;
    }
    let mut matches = Vec::new();
    for mount in info["Mounts"].as_array().into_iter().flatten().take(256) {
        if !matches!(mount["Type"].as_str(), Some("bind" | "volume")) {
            continue;
        }
        let destination = Path::new(mount["Destination"].as_str()?);
        let source = Path::new(mount["Source"].as_str()?);
        if ordinary(destination) && ordinary(source) {
            if let Ok(relative) = target.strip_prefix(destination) {
                matches.push((destination.components().count(), source.join(relative)));
            }
        }
    }
    matches.sort_by_key(|(depth, _)| *depth);
    let best = matches.pop()?;
    if matches.last().is_some_and(|other| other.0 == best.0) {
        return None;
    }
    Some(best.1)
}

async fn docker_stats(p: &Paths) -> anyhow::Result<(Vec<Value>, Vec<(&'static str, PathBuf)>)> {
    let list = docker_get(p, "/containers/json?all=true").await?;
    let mut out = Vec::new();
    let mut storage_paths = Vec::new();
    for c in list.as_array().into_iter().flatten() {
        let id = c["Id"].as_str().unwrap_or("").to_string();
        if id.len() != 64 || !id.bytes().all(|b| b.is_ascii_hexdigit()) {
            continue;
        }
        let name = c["Names"][0]
            .as_str()
            .unwrap_or("")
            .trim_start_matches('/')
            .to_string();
        let service = c["Labels"]["com.docker.compose.service"]
            .as_str()
            .map(String::from);
        let state = c["State"].as_str().unwrap_or("").to_string();
        let mut item = json!({ "name": name, "service": service, "state": state, "status": c["Status"], "image": c["Image"] });
        if state == "running" && !id.is_empty() {
            if let Ok(st) = docker_get(
                p,
                &format!("/containers/{id}/stats?stream=false&one-shot=false"),
            )
            .await
            {
                let cpu_delta = st["cpu_stats"]["cpu_usage"]["total_usage"]
                    .as_f64()
                    .unwrap_or(0.0)
                    - st["precpu_stats"]["cpu_usage"]["total_usage"]
                        .as_f64()
                        .unwrap_or(0.0);
                let sys_delta = st["cpu_stats"]["system_cpu_usage"].as_f64().unwrap_or(0.0)
                    - st["precpu_stats"]["system_cpu_usage"]
                        .as_f64()
                        .unwrap_or(0.0);
                let ncpu = st["cpu_stats"]["online_cpus"].as_f64().unwrap_or(1.0);
                let cpu_pct = if sys_delta > 0.0 {
                    (cpu_delta / sys_delta * ncpu * 1000.0).round() / 10.0
                } else {
                    0.0
                };
                let mem = st["memory_stats"]["usage"].as_f64().unwrap_or(0.0)
                    - st["memory_stats"]["stats"]["inactive_file"]
                        .as_f64()
                        .unwrap_or(0.0);
                item["cpu_pct"] = json!(cpu_pct);
                item["mem_bytes"] = json!(mem.max(0.0));
                item["mem_limit_bytes"] = st["memory_stats"]["limit"].clone();
            }
        }
        if let Ok(info) = docker_get(p, &format!("/containers/{id}/json")).await {
            let placement = match service.as_deref() {
                Some("db" | "postgres") => data_mount(&info, "PGDATA", "/var/lib/postgresql/data")
                    .map(|p| ("local_database_volume", p)),
                Some("backoffice") => data_mount(&info, "HUB_ARCHIVE_DIR", "/var/lib/hub/archive")
                    .map(|p| ("archives", p)),
                _ => None,
            };
            if let Some(placement) = placement {
                if storage_paths.len() < 256 {
                    storage_paths.push(placement);
                }
            }
            let nano = info["HostConfig"]["NanoCpus"].as_f64().filter(|n| *n > 0.0);
            let quota = info["HostConfig"]["CpuQuota"].as_f64().filter(|n| *n > 0.0);
            let period = info["HostConfig"]["CpuPeriod"]
                .as_f64()
                .filter(|n| *n > 0.0);
            item["cpu_limit"] = json!(nano
                .map(|n| n / 1e9)
                .or_else(|| quota.zip(period).map(|(q, p)| q / p)));
            item["cpuset"] = info["HostConfig"]["CpusetCpus"].clone();
            item["restarts"] = info["RestartCount"].clone();
            item["started_at"] = info["State"]["StartedAt"].clone();
            item["health"] = info["State"]["Health"]["Status"].clone();
        }
        out.push(item);
    }
    out.sort_by(|a, b| a["name"].as_str().cmp(&b["name"].as_str()));
    Ok((out, storage_paths))
}

#[cfg(test)]
#[test]
fn data_mount_matches_configured_path_without_exposing_environment() {
    let mut info = json!({"Config":{"Env":["SECRET=do-not-export","PGDATA=/pg/current"]},"Mounts":[{"Type":"volume","Source":"/host/volume","Destination":"/pg"},{"Type":"bind","Source":"/host/override","Destination":"/pg/current"}]});
    assert_eq!(
        data_mount(&info, "PGDATA", "/default"),
        Some(PathBuf::from("/host/override"))
    );
    info["Mounts"].as_array_mut().unwrap().pop();
    assert_eq!(
        data_mount(&info, "PGDATA", "/default"),
        Some(PathBuf::from("/host/volume/current"))
    );
    info["Config"]["Env"] = json!(["PGDATA=/pg/../other"]);
    assert_eq!(data_mount(&info, "PGDATA", "/default"), None);
    info["Config"]["Env"] = json!(["PGDATA=/pg2/current"]);
    assert_eq!(data_mount(&info, "PGDATA", "/default"), None);
    info["Config"]["Env"] = json!(["PGDATA=/pg/current"]);
    let duplicate = info["Mounts"][0].clone();
    info["Mounts"].as_array_mut().unwrap().push(duplicate);
    assert_eq!(data_mount(&info, "PGDATA", "/default"), None);
}

#[cfg(all(test, unix))]
#[tokio::test]
async fn stopped_database_volume_is_inspected_without_exporting_secrets() {
    let tmp = tempfile::tempdir().unwrap();
    let socket = tmp.path().join("docker.sock");
    let listener = tokio::net::UnixListener::bind(&socket).unwrap();
    let id = "a".repeat(64);
    let server = tokio::spawn(async move {
        for n in 0..2 {
            let (mut stream, _) = listener.accept().await.unwrap();
            let mut req = Vec::new();
            let mut buf = [0; 1024];
            while !req.windows(4).any(|w| w == b"\r\n\r\n") {
                let count = stream.read(&mut buf).await.unwrap();
                assert!(count > 0);
                req.extend_from_slice(&buf[..count]);
                assert!(req.len() < 8192);
            }
            let body = if n == 0 {
                assert!(String::from_utf8_lossy(&req).contains("/containers/json?all=true"));
                json!([{"Id":id,"Names":["/fixture-db"],"State":"exited","Labels":{"com.docker.compose.service":"db"}}])
            } else {
                assert!(String::from_utf8_lossy(&req).contains(&format!("/containers/{id}/json")));
                json!({"Config":{"Env":["PGDATA=/pg/main","PASSWORD=never-export"]},"Mounts":[{"Type":"volume","Source":"/synthetic/database","Destination":"/pg"}]})
            };
            let raw = serde_json::to_vec(&body).unwrap();
            stream
                .write_all(
                    format!(
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        raw.len()
                    )
                    .as_bytes(),
                )
                .await
                .unwrap();
            stream.write_all(&raw).await.unwrap();
        }
    });
    let p = Paths {
        proc: tmp.path().to_path_buf(),
        sys: tmp.path().to_path_buf(),
        root: tmp.path().to_path_buf(),
        state: tmp.path().to_path_buf(),
        docker: socket,
    };
    let (containers, paths) = docker_stats(&p).await.unwrap();
    server.await.unwrap();
    assert_eq!(
        paths,
        vec![(
            "local_database_volume",
            PathBuf::from("/synthetic/database/main")
        )]
    );
    assert_eq!(containers[0]["state"], "exited");
    assert!(!serde_json::to_string(&containers)
        .unwrap()
        .contains("never-export"));
}
