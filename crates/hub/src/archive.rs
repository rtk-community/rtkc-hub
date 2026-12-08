//! Archive RTCM des bases locales et production de RINEX pour le post-traitement (contrat des
//! rovers, R9).
//!
//! L'archive est écrite par le contrôle qualité (`gnss-qc`), qui lit déjà chaque flux : un fichier
//! par base et par heure UTC, `<dossier>/<base>/AAAAMMJJ/HH.rtcm3`, octets tels que reçus du
//! caster. Le nom du fichier date ses messages (la semaine GNSS des messages RTCM n'y figure pas).
//! Une heure close depuis plus de deux heures est compressée en `HH.rtcm3.gz` (environ deux fois
//! moins de place) ; les lectures prennent l'une ou l'autre forme.
//! La conversion décode les observations MSM et les éphémérides (`gnss-engine`) et écrit un RINEX
//! 3.04 d'observations et de navigation.

use gnss_engine::obs::EpochObs;
use gnss_engine::products::{write_rinex_nav, write_rinex_obs, RinexObsHeader};
use gnss_engine::sat::Sys;
use gnss_engine::stream::Feeder;
use gnss_engine::time::Epoch;
use horodate::Horodate;
use std::collections::HashMap;
use std::io::Write;
use std::path::{Path, PathBuf};

/// Nom de base sûr pour un chemin de fichier.
pub fn safe_mount(mp: &str) -> bool {
    !mp.is_empty()
        && mp.len() <= 64
        && mp
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
}

fn hour_path(dir: &Path, mp: &str, t: Horodate) -> PathBuf {
    dir.join(mp)
        .join(format!("{:04}{:02}{:02}", t.year(), t.month(), t.day()))
        .join(format!("{:02}.rtcm3", t.hour()))
}

/// Heure close compressée.
fn gz_of(p: &Path) -> PathBuf {
    let mut s = p.as_os_str().to_os_string();
    s.push(".gz");
    PathBuf::from(s)
}

/// Fichier d'une heure tel qu'il est sur le disque : `HH.rtcm3`, ou `HH.rtcm3.gz` une fois
/// compressé.
fn existing_hour(dir: &Path, mp: &str, t: Horodate) -> Option<PathBuf> {
    let p = hour_path(dir, mp, t);
    if p.exists() {
        return Some(p);
    }
    let g = gz_of(&p);
    g.exists().then_some(g)
}

/// Octets d'une heure d'archive, compressée ou non ; un fichier compressé entre la recherche et la
/// lecture est relu sous sa nouvelle forme.
pub fn read_hour(p: &Path) -> std::io::Result<Vec<u8>> {
    use std::io::Read;
    let gunzip = |g: &Path| -> std::io::Result<Vec<u8>> {
        let mut v = Vec::new();
        flate2::read::GzDecoder::new(std::fs::File::open(g)?).read_to_end(&mut v)?;
        Ok(v)
    };
    if p.extension().is_some_and(|e| e == "gz") {
        return gunzip(p);
    }
    match std::fs::read(p) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => gunzip(&gz_of(p)),
        r => r,
    }
}

/// Compresse les heures closes depuis plus de deux heures (`HH.rtcm3` → `HH.rtcm3.gz`, écrit à
/// côté puis renommé : jamais de fichier à moitié écrit sous le nom final). Rend le nombre de
/// fichiers compressés et les octets gagnés.
pub fn compress_closed(dir: &Path, now: Horodate) -> (usize, u64) {
    let limit = now - horodate::Duration::hours(2);
    let (mut n, mut saved) = (0usize, 0u64);
    let Ok(bases) = std::fs::read_dir(dir) else {
        return (0, 0);
    };
    for b in bases.flatten() {
        let Ok(days) = std::fs::read_dir(b.path()) else {
            continue;
        };
        for d in days.flatten() {
            let day = d.file_name().to_string_lossy().to_string();
            let Ok(date) = horodate::parse_date(&day, "%Y%m%d") else {
                continue;
            };
            let Ok(files) = std::fs::read_dir(d.path()) else {
                continue;
            };
            for f in files.flatten() {
                let name = f.file_name().to_string_lossy().to_string();
                let Some(h) = name
                    .strip_suffix(".rtcm3")
                    .and_then(|x| x.parse::<u32>().ok())
                    .filter(|h| *h < 24)
                else {
                    continue;
                };
                let Some(start) = Horodate::from_date_hms(date, h, 0, 0) else {
                    continue;
                };
                if start + horodate::Duration::hours(1) > limit {
                    continue;
                }
                let src = f.path();
                let dst = gz_of(&src);
                if dst.exists() {
                    // Compressé puis interrompu avant l'effacement : la copie est complète.
                    let _ = std::fs::remove_file(&src);
                    continue;
                }
                let tmp = dst.with_extension("gz.tmp");
                let done = (|| -> std::io::Result<u64> {
                    let raw = std::fs::read(&src)?;
                    let mut e = flate2::write::GzEncoder::new(
                        std::fs::File::create(&tmp)?,
                        flate2::Compression::default(),
                    );
                    e.write_all(&raw)?;
                    e.finish()?.sync_all()?;
                    std::fs::rename(&tmp, &dst)?;
                    std::fs::remove_file(&src)?;
                    let after = std::fs::metadata(&dst)?.len();
                    Ok((raw.len() as u64).saturating_sub(after))
                })();
                match done {
                    Ok(s) => {
                        n += 1;
                        saved += s;
                    }
                    Err(e) => {
                        let _ = std::fs::remove_file(&tmp);
                        tracing::warn!("archive : compression de {} : {e}", src.display());
                    }
                }
            }
        }
    }
    (n, saved)
}

/// Écrivain d'archive d'une base : ouvre le fichier de l'heure courante, l'ajoute à la suite.
pub struct Archiver {
    dir: PathBuf,
    mountpoint: String,
    current: Option<(PathBuf, std::fs::File)>,
    pub bytes: u64,
    pub errors: u64,
}

impl Archiver {
    pub fn new(dir: &Path, mountpoint: &str) -> Option<Self> {
        safe_mount(mountpoint).then(|| Archiver {
            dir: dir.to_path_buf(),
            mountpoint: mountpoint.to_string(),
            current: None,
            bytes: 0,
            errors: 0,
        })
    }

    pub fn push(&mut self, data: &[u8], now: Horodate) {
        let p = hour_path(&self.dir, &self.mountpoint, now);
        if self.current.as_ref().map(|c| &c.0) != Some(&p) {
            self.current = None;
            let opened = p
                .parent()
                .map(std::fs::create_dir_all)
                .transpose()
                .and_then(|_| {
                    std::fs::OpenOptions::new()
                        .create(true)
                        .append(true)
                        .open(&p)
                });
            match opened {
                Ok(f) => self.current = Some((p, f)),
                Err(e) => {
                    self.errors += 1;
                    if self.errors % 100 == 1 {
                        tracing::warn!("archive {} : {e}", self.mountpoint);
                    }
                    return;
                }
            }
        }
        if let Some((_, f)) = self.current.as_mut() {
            if f.write_all(data).is_ok() {
                self.bytes += data.len() as u64;
            } else {
                self.errors += 1;
                self.current = None;
            }
        }
    }
}

/// Supprime les jours au-delà de `days` jours (dossiers `AAAAMMJJ` de chaque base).
pub fn purge(dir: &Path, days: i64, now: Horodate) -> usize {
    let limit = (now - horodate::Duration::days(days)).format("%Y%m%d");
    let mut n = 0;
    let Ok(bases) = std::fs::read_dir(dir) else {
        return 0;
    };
    for b in bases.flatten() {
        let Ok(days) = std::fs::read_dir(b.path()) else {
            continue;
        };
        for d in days.flatten() {
            let name = d.file_name().to_string_lossy().to_string();
            if name.len() == 8
                && name.bytes().all(|c| c.is_ascii_digit())
                && name < limit
                && std::fs::remove_dir_all(d.path()).is_ok()
            {
                n += 1;
            }
        }
    }
    n
}

/// Fichiers horaires couvrant `[from, to]`, dans l'ordre, avec le début de leur heure.
pub fn hours(dir: &Path, mp: &str, from: Horodate, to: Horodate) -> Vec<(PathBuf, Horodate)> {
    let mut v = Vec::new();
    let mut h = Horodate::from_ymd_hms(from.year(), from.month(), from.day(), from.hour(), 0, 0)
        .unwrap_or(from);
    while h <= to {
        if let Some(p) = existing_hour(dir, mp, h) {
            v.push((p, h));
        }
        h += horodate::Duration::hours(1);
    }
    v
}

/// Demande de conversion.
#[derive(Debug, Clone)]
pub struct Request {
    pub mountpoint: String,
    pub from: Horodate,
    pub to: Horodate,
    pub interval_s: f64,
    pub systems: Vec<Sys>,
    pub approx_xyz: Option<[f64; 3]>,
    pub antenna_type: String,
    pub antenna_height_m: f64,
    pub receiver_type: String,
}

#[derive(Debug, Clone)]
pub struct Product {
    pub obs: String,
    pub nav: String,
    pub epochs: usize,
    pub expected: usize,
    pub gaps: Vec<(Horodate, Horodate)>,
    pub ephemerides: usize,
}

fn to_utc(e: Epoch) -> Horodate {
    let s = e.to_unix_utc();
    Horodate::from_timestamp_millis((s * 1000.0).round() as i64).unwrap_or_default()
}

/// Décode les fichiers horaires et produit les RINEX de la période demandée.
pub fn build(files: &[(PathBuf, Horodate)], r: &Request) -> anyhow::Result<Product> {
    let mut feeder = Feeder::replay();
    let mut epochs: Vec<EpochObs> = Vec::new();
    let from = Epoch::from_unix_utc(r.from.timestamp_millis() as f64 / 1000.0);
    let to = Epoch::from_unix_utc(r.to.timestamp_millis() as f64 / 1000.0);
    let step = r.interval_s.max(1.0);
    for (path, hour) in files {
        let bytes = read_hour(path)?;
        // Date de référence : le début de l'heure du fichier, puis les époques elles-mêmes.
        let mut now = Epoch::from_unix_utc(hour.timestamp() as f64 + 1800.0);
        for chunk in bytes.chunks(4096) {
            for mut e in feeder.push(chunk, now) {
                now = e.t;
                if e.t.diff(from) < -1e-3 || e.t.diff(to) > 1e-3 {
                    continue;
                }
                // Décimation sur la grille du pas demandé (secondes GPS entières).
                let (_, tow) = e.t.to_gps();
                let rem = tow.rem_euclid(step);
                if rem > 0.05 && step - rem > 0.05 {
                    continue;
                }
                e.sats.retain(|s| r.systems.contains(&s.sat.sys));
                if e.sats.is_empty() {
                    continue;
                }
                if epochs.last().is_some_and(|l| l.t.diff(e.t).abs() < 1e-3) {
                    continue;
                }
                epochs.push(e);
            }
        }
    }
    while let Some(e) = feeder.flush() {
        if e.t.diff(from) >= -1e-3
            && e.t.diff(to) <= 1e-3
            && epochs.last().is_none_or(|l| l.t.diff(e.t).abs() > 1e-3)
        {
            let mut e = e;
            e.sats.retain(|s| r.systems.contains(&s.sat.sys));
            if !e.sats.is_empty() {
                epochs.push(e);
            }
        }
    }
    epochs.sort_by(|a, b| a.t.diff(b.t).total_cmp(&0.0));
    let span = to.diff(from).max(0.0);
    let expected = (span / step).floor() as usize + 1;
    // Trous : écarts de plus de deux pas, plus le début et la fin manquants.
    let mut gaps = Vec::new();
    if let Some(first) = epochs.first() {
        if first.t.diff(from) > 2.0 * step {
            gaps.push((r.from, to_utc(first.t)));
        }
    }
    for w in epochs.windows(2) {
        if w[1].t.diff(w[0].t) > 2.0 * step {
            gaps.push((to_utc(w[0].t), to_utc(w[1].t)));
        }
    }
    if let Some(last) = epochs.last() {
        if to.diff(last.t) > 2.0 * step {
            gaps.push((to_utc(last.t), r.to));
        }
    } else {
        gaps.push((r.from, r.to));
    }
    let mut types: HashMap<Sys, Vec<String>> = HashMap::new();
    for e in &epochs {
        for so in &e.sats {
            let t = types.entry(so.sat.sys).or_default();
            for sg in &so.signals {
                for k in ['C', 'L'] {
                    let name = format!("{k}{}{}", sg.sig.band, sg.sig.attr);
                    if !t.contains(&name) {
                        t.push(name);
                    }
                }
            }
        }
    }
    for v in types.values_mut() {
        v.sort();
    }
    let header = RinexObsHeader {
        version: 3.04,
        marker: r.mountpoint.chars().take(60).collect(),
        receiver_type: r.receiver_type.clone(),
        antenna_type: r.antenna_type.clone(),
        antenna_serial: String::new(),
        approx_xyz: r.approx_xyz,
        antenna_delta_hen: [r.antenna_height_m, 0.0, 0.0],
        interval: Some(step),
        obs_types: types,
        glo_channels: feeder
            .nav
            .sats()
            .into_iter()
            .filter_map(|s| feeder.nav.glo_channel(s).map(|c| (s, c)))
            .collect(),
        ..Default::default()
    };
    Ok(Product {
        obs: write_rinex_obs(&header, &epochs),
        nav: write_rinex_nav(&feeder.nav),
        epochs: epochs.len(),
        expected,
        gaps,
        ephemerides: feeder.nav.len(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn chemins_et_purge() {
        let d = tempfile::tempdir().unwrap();
        let t = Horodate::from_ymd_hms(2026, 11, 2, 7, 30, 0).unwrap();
        let mut a = Archiver::new(d.path(), "CT01").unwrap();
        a.push(b"abc", t);
        a.push(b"def", t + horodate::Duration::hours(1));
        assert!(d.path().join("CT01/20261102/07.rtcm3").exists());
        assert!(d.path().join("CT01/20261102/08.rtcm3").exists());
        assert_eq!(a.bytes, 6);
        let h = hours(d.path(), "CT01", t, t + horodate::Duration::minutes(40));
        assert_eq!(h.len(), 2);
        let old = t - horodate::Duration::days(40);
        let mut b = Archiver::new(d.path(), "CT01").unwrap();
        b.push(b"x", old);
        assert_eq!(purge(d.path(), 30, t), 1);
        assert!(!d
            .path()
            .join(format!("CT01/{}", old.format("%Y%m%d")))
            .exists());
        assert!(Archiver::new(d.path(), "../etc").is_none());
    }

    /// Heures closes compressées, heure en cours et heure récente laissées ; lecture identique ;
    /// reprise d'une compression interrompue.
    #[test]
    fn heures_closes_compressees() {
        let d = tempfile::tempdir().unwrap();
        let now = Horodate::from_ymd_hms(2026, 11, 2, 10, 20, 0).unwrap();
        let data: Vec<u8> = (0..20_000u32)
            .flat_map(|i| (i % 97).to_le_bytes())
            .collect();
        let mut a = Archiver::new(d.path(), "CT01").unwrap();
        for back in [4, 3, 1, 0] {
            a.push(&data, now - horodate::Duration::hours(back));
        }
        let (n, saved) = compress_closed(d.path(), now);
        // 06 h et 07 h closes depuis plus de 2 h ; 09 h (close depuis 20 min) et 10 h gardées.
        assert_eq!(n, 2);
        assert!(saved > 0);
        let day = d.path().join("CT01/20261102");
        for h in ["06", "07"] {
            assert!(!day.join(format!("{h}.rtcm3")).exists());
            assert!(day.join(format!("{h}.rtcm3.gz")).exists());
        }
        assert!(day.join("09.rtcm3").exists() && day.join("10.rtcm3").exists());
        let files = hours(d.path(), "CT01", now - horodate::Duration::hours(5), now);
        assert_eq!(files.len(), 4);
        for (p, _) in &files {
            assert_eq!(read_hour(p).unwrap(), data, "{}", p.display());
        }
        // Chemin trouvé avant la compression, lu après : relu dans le .gz.
        assert_eq!(read_hour(&day.join("06.rtcm3")).unwrap(), data);
        // Interrompue après le renommage : l'original restant est effacé, rien n'est perdu.
        std::fs::write(day.join("07.rtcm3"), &data).unwrap();
        assert_eq!(compress_closed(d.path(), now).0, 0);
        assert!(!day.join("07.rtcm3").exists());
        assert_eq!(read_hour(&day.join("07.rtcm3.gz")).unwrap(), data);
    }
}
