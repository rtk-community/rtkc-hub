//! Pont JNI de **Rover de RTK Community** pour Android (jalon 3, `docs/station/PLAN.md`).
//!
//! L'application Kotlin ouvre elle-même la liaison avec le récepteur (USB OTG, Bluetooth classique
//! ou basse consommation, TCP) et en passe les octets au cœur commun `rover-core`, qui lit le NMEA,
//! tient le client NTRIP (GGA envoyée au caster pour `NEAR` et la VBS) et redistribue le NMEA (serveur
//! TCP local pour SW Maps et QField). Le cœur rend les corrections à écrire vers le récepteur (trames
//! RTCM 3 valides seulement), l'état et la position en JSON ; la position fictive d'Android est
//! publiée côté Kotlin à partir de cette position.
//!
//! [`Bridge`] est la partie sans JNI, essayée sur l'ordinateur ; les fonctions `Java_…` n'en sont que
//! l'enveloppe. Le mot de passe NTRIP n'y passe jamais : la configuration ne porte que le chemin d'un
//! fichier de secret, dans le stockage privé de l'application.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{mpsc as smpsc, Arc, Mutex};
use std::time::Duration;

use anyhow::{anyhow, Context, Result};
use rover_core::transport::{LinkOffer, OfferedLinks};
use tokio::io::{AsyncReadExt, AsyncWriteExt, DuplexStream, WriteHalf};

/// Tampon entre la plateforme et le cœur, dans chaque sens (octets).
const PIPE: usize = 64 * 1024;
/// Morceaux de corrections en attente d'écriture par la plateforme ; au-delà, abandonnés (des
/// corrections vieilles de plusieurs secondes ne servent plus).
const OUTBOX: usize = 256;
/// Délai au-delà duquel le cœur est jugé bloqué (écriture des octets du récepteur, reprise).
const CORE_TIMEOUT: Duration = Duration::from_secs(3);

/// Rover embarqué dans l'application : cœur `rover-core`, liaison fournie par la plateforme.
pub struct Bridge {
    rt: tokio::runtime::Runtime,
    handle: Mutex<Option<rover_core::RoverHandle>>,
    offer: LinkOffer,
    /// Octets du récepteur vers le cœur (écrits par le fil de lecture de la plateforme).
    writer: Mutex<Option<WriteHalf<DuplexStream>>>,
    /// Corrections du cœur vers le récepteur (vidées par le fil d'écriture de la plateforme).
    outbox: Mutex<Option<smpsc::Receiver<Vec<u8>>>>,
    reader: Mutex<Option<tokio::task::JoinHandle<()>>>,
    /// Octets de corrections abandonnés faute d'écriture assez rapide par la plateforme.
    dropped: Arc<AtomicU64>,
}

impl Bridge {
    /// Démarre le cœur. `config_json` reprend `rover.toml` en JSON ; la section `receiver` est
    /// facultative (la liaison vient de la plateforme). `dir` résout les chemins relatifs (fichier
    /// du mot de passe NTRIP).
    pub fn start(config_json: &str, dir: &Path) -> Result<Bridge> {
        let mut v: serde_json::Value =
            serde_json::from_str(config_json).context("configuration JSON illisible")?;
        let obj = v
            .as_object_mut()
            .ok_or_else(|| anyhow!("configuration : objet JSON attendu"))?;
        // La section est obligatoire dans `rover.toml` ; ici elle ne sert qu'à la validation.
        obj.entry("receiver")
            .or_insert_with(|| serde_json::json!({"kind": "tcp", "address": "plateforme:0"}));
        let cfg: rover_core::config::Config =
            serde_json::from_value(v).context("configuration du rover")?;
        let rt = tokio::runtime::Builder::new_multi_thread()
            .worker_threads(2)
            .thread_name("rover-core")
            .enable_all()
            .build()
            .context("moteur asynchrone")?;
        let (conn, offer) = OfferedLinks::new("liaison de l'application");
        let handle = rt.block_on(rover_core::start_with_connector(cfg, dir, conn))?;
        Ok(Bridge {
            rt,
            handle: Mutex::new(Some(handle)),
            offer,
            writer: Mutex::new(None),
            outbox: Mutex::new(None),
            reader: Mutex::new(None),
            dropped: Default::default(),
        })
    }

    /// Une liaison avec le récepteur vient de s'ouvrir côté plateforme : le cœur la prend.
    pub fn attach(&self) -> Result<()> {
        self.detach();
        let (core_end, platform_end) = tokio::io::duplex(PIPE);
        let (mut rd, wr) = tokio::io::split(platform_end);
        let (tx, rx) = smpsc::sync_channel::<Vec<u8>>(OUTBOX);
        let dropped = self.dropped.clone();
        let task = self.rt.spawn(async move {
            let mut buf = vec![0u8; 4096];
            loop {
                match rd.read(&mut buf).await {
                    Ok(0) | Err(_) => break,
                    Ok(n) => match tx.try_send(buf[..n].to_vec()) {
                        Ok(()) => {}
                        Err(smpsc::TrySendError::Full(_)) => {
                            dropped.fetch_add(n as u64, Ordering::Relaxed);
                        }
                        Err(smpsc::TrySendError::Disconnected(_)) => break,
                    },
                }
            }
        });
        let offer = self.offer.clone();
        self.rt
            .block_on(async {
                tokio::time::timeout(CORE_TIMEOUT, offer.offer(Box::new(core_end))).await
            })
            .map_err(|_| anyhow!("le cœur n'a pas repris la liaison"))??;
        *self.writer.lock().unwrap() = Some(wr);
        *self.outbox.lock().unwrap() = Some(rx);
        *self.reader.lock().unwrap() = Some(task);
        Ok(())
    }

    /// Octets lus du récepteur.
    pub fn feed(&self, data: &[u8]) -> Result<()> {
        let mut g = self.writer.lock().unwrap();
        let w = g.as_mut().ok_or_else(|| anyhow!("aucune liaison"))?;
        self.rt
            .block_on(async { tokio::time::timeout(CORE_TIMEOUT, w.write_all(data)).await })
            .map_err(|_| anyhow!("cœur saturé"))??;
        Ok(())
    }

    /// Corrections à écrire vers le récepteur, attendues au plus `timeout` ; `None` s'il n'y en a
    /// pas (ou pas de liaison : l'attente a lieu quand même, pour ne pas tourner à vide).
    pub fn drain(&self, timeout: Duration) -> Option<Vec<u8>> {
        let g = self.outbox.lock().unwrap();
        let Some(rx) = g.as_ref() else {
            drop(g);
            std::thread::sleep(timeout);
            return None;
        };
        let mut v = rx.recv_timeout(timeout).ok()?;
        while v.len() < 16 * 1024 {
            match rx.try_recv() {
                Ok(more) => v.extend_from_slice(&more),
                Err(_) => break,
            }
        }
        Some(v)
    }

    /// La liaison s'est fermée côté plateforme : le cœur attend la suivante.
    pub fn detach(&self) {
        self.writer.lock().unwrap().take();
        self.outbox.lock().unwrap().take();
        if let Some(t) = self.reader.lock().unwrap().take() {
            t.abort();
        }
    }

    /// Corps de `/api/v1/status` du rover (sans secret ni coordonnée).
    pub fn status(&self) -> String {
        let h = self.handle.lock().unwrap();
        match h.as_ref() {
            Some(h) => {
                let mut s = h.status();
                s["platform"] = serde_json::json!({
                    "attached": self.writer.lock().unwrap().is_some(),
                    "corrections_dropped_bytes": self.dropped.load(Ordering::Relaxed),
                });
                s.to_string()
            }
            None => "{}".into(),
        }
    }

    /// Corps de `/api/v1/position` : solution, précisions, état des corrections.
    pub fn position(&self) -> String {
        let h = self.handle.lock().unwrap();
        h.as_ref()
            .map(|h| h.position().to_string())
            .unwrap_or_else(|| "{}".into())
    }

    /// Arrête le cœur et toutes ses tâches.
    pub fn stop(self) {
        self.detach();
        self.handle.lock().unwrap().take();
        self.rt.shutdown_timeout(Duration::from_secs(2));
    }
}

// ------------------------------------------------------------------------------------------ JNI

use jni::objects::{JByteArray, JClass, JString};
use jni::sys::{jboolean, jbyteArray, jint, jlong, jstring, JNI_FALSE, JNI_TRUE};
use jni::JNIEnv;

/// Dernière erreur, rendue par `nativeLastError` (jamais de secret dedans : la configuration ne
/// porte que des chemins).
static LAST_ERROR: Mutex<String> = Mutex::new(String::new());

fn set_error(e: impl std::fmt::Display) {
    *LAST_ERROR.lock().unwrap() = e.to_string();
}

/// Exécute `f` sans laisser une panique traverser la frontière JNI.
fn guarded<T>(fallback: T, f: impl FnOnce() -> Result<T>) -> T {
    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)) {
        Ok(Ok(v)) => v,
        Ok(Err(e)) => {
            set_error(format!("{e:#}"));
            fallback
        }
        Err(_) => {
            set_error("erreur interne du cœur du rover");
            fallback
        }
    }
}

/// Pont désigné par la poignée rendue par `nativeStart` (0 : aucun).
fn bridge<'a>(h: jlong) -> Result<&'a Bridge> {
    if h == 0 {
        return Err(anyhow!("rover arrêté"));
    }
    // SAFETY : la poignée vient de `Box::into_raw` dans `nativeStart` et reste valide jusqu'à
    // `nativeStop`, que l'application n'appelle qu'une fois, après ses fils de lecture et d'écriture.
    Ok(unsafe { &*(h as *const Bridge) })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeStart(
    mut env: JNIEnv,
    _class: JClass,
    config: JString,
    dir: JString,
) -> jlong {
    guarded(0, || {
        let config: String = env.get_string(&config)?.into();
        let dir: String = env.get_string(&dir)?.into();
        let b = Bridge::start(&config, &PathBuf::from(dir))?;
        Ok(Box::into_raw(Box::new(b)) as jlong)
    })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeAttach(
    _env: JNIEnv,
    _class: JClass,
    h: jlong,
) -> jboolean {
    guarded(JNI_FALSE, || {
        bridge(h)?.attach()?;
        Ok(JNI_TRUE)
    })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeFeed(
    env: JNIEnv,
    _class: JClass,
    h: jlong,
    data: JByteArray,
    len: jint,
) -> jboolean {
    guarded(JNI_FALSE, || {
        let mut v = env.convert_byte_array(&data)?;
        v.truncate(len.max(0) as usize);
        bridge(h)?.feed(&v)?;
        Ok(JNI_TRUE)
    })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeDrain(
    env: JNIEnv,
    _class: JClass,
    h: jlong,
    timeout_ms: jint,
) -> jbyteArray {
    guarded(std::ptr::null_mut(), || {
        let t = Duration::from_millis(timeout_ms.clamp(0, 5000) as u64);
        match bridge(h)?.drain(t) {
            Some(v) => Ok(env.byte_array_from_slice(&v)?.into_raw()),
            None => Ok(std::ptr::null_mut()),
        }
    })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeDetach(
    _env: JNIEnv,
    _class: JClass,
    h: jlong,
) {
    guarded((), || {
        bridge(h)?.detach();
        Ok(())
    })
}

fn json_string(env: &JNIEnv, s: String) -> Result<jstring> {
    Ok(env.new_string(s)?.into_raw())
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeStatus(
    env: JNIEnv,
    _class: JClass,
    h: jlong,
) -> jstring {
    guarded(std::ptr::null_mut(), || {
        json_string(&env, bridge(h)?.status())
    })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativePosition(
    env: JNIEnv,
    _class: JClass,
    h: jlong,
) -> jstring {
    guarded(std::ptr::null_mut(), || {
        json_string(&env, bridge(h)?.position())
    })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeStop(
    _env: JNIEnv,
    _class: JClass,
    h: jlong,
) {
    guarded((), || {
        if h != 0 {
            // SAFETY : voir `bridge` ; la poignée n'est plus utilisée après cet appel.
            let b = unsafe { Box::from_raw(h as *mut Bridge) };
            b.stop();
        }
        Ok(())
    })
}

/// Session de relevé (géodésie française, implantation, couches) : indépendante du rover, elle
/// sert aussi rover arrêté (préparer une implantation, exporter un relevé).
static RELEVE: Mutex<Option<releve::api::Session>> = Mutex::new(None);

/// Requête JSON du relevé (`releve::api`) ; la réponse dit elle-même ses erreurs.
pub fn releve_call(req: &str) -> String {
    let mut g = RELEVE.lock().unwrap_or_else(|e| e.into_inner());
    g.get_or_insert_with(releve::api::Session::new).call(req)
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeReleve(
    mut env: JNIEnv,
    _class: JClass,
    req: JString,
) -> jstring {
    guarded(std::ptr::null_mut(), || {
        let req: String = env.get_string(&req)?.into();
        json_string(&env, releve_call(&req))
    })
}

#[no_mangle]
pub extern "system" fn Java_fr_rtkc_rover_Core_nativeLastError(
    env: JNIEnv,
    _class: JClass,
) -> jstring {
    let msg = LAST_ERROR.lock().unwrap().clone();
    env.new_string(msg)
        .map(|s| s.into_raw())
        .unwrap_or(std::ptr::null_mut())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Faux caster NTRIP v1 : répond `ICY 200 OK` puis diffuse deux trames RTCM toutes les 200 ms.
    fn fake_caster(rt: &tokio::runtime::Runtime) -> u16 {
        rt.block_on(async {
            let l = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
            let port = l.local_addr().unwrap().port();
            tokio::spawn(async move {
                loop {
                    let Ok((s, _)) = l.accept().await else { return };
                    tokio::spawn(async move {
                        let (mut rd, mut wr) = s.into_split();
                        let mut req = Vec::new();
                        let mut buf = [0u8; 1024];
                        while !req.windows(4).any(|w| w == b"\r\n\r\n") {
                            match rd.read(&mut buf).await {
                                Ok(0) | Err(_) => return,
                                Ok(n) => req.extend_from_slice(&buf[..n]),
                            }
                        }
                        tokio::spawn(async move {
                            while let Ok(n) = rd.read(&mut buf).await {
                                if n == 0 {
                                    break;
                                }
                            }
                        });
                        if wr.write_all(b"ICY 200 OK\r\n\r\n").await.is_err() {
                            return;
                        }
                        loop {
                            let mut out = gnss_codec::encode_frame(&[0x3E, 0xD0, 0x01, 0x02]);
                            out.extend(gnss_codec::encode_frame(&[
                                0x43, 0x50, 0x05, 0x06, 0x07, 0x08,
                            ]));
                            if wr.write_all(&out).await.is_err() {
                                return;
                            }
                            tokio::time::sleep(Duration::from_millis(200)).await;
                        }
                    });
                }
            });
            port
        })
    }

    fn gga() -> Vec<u8> {
        rover_core::nmea::with_checksum(
            "GNGGA,123519.00,4850.14800,N,00220.18400,E,4,12,0.58,67.012,M,46.123,M,1.0,0042",
        )
        .into_bytes()
    }

    /// Le relevé répond par le pont sans rover démarré.
    #[test]
    fn releve_sans_rover() {
        let r: serde_json::Value =
            serde_json::from_str(&releve_call(r#"{"op":"projeter","lat":46.5,"lon":3.0}"#))
                .unwrap();
        assert_eq!(r["ok"], true);
        assert_eq!(r["e"], 700000.0);
        let r: serde_json::Value = serde_json::from_str(&releve_call("{}")).unwrap();
        assert_eq!(r["ok"], false);
    }
    #[test]
    fn liaison_de_la_plateforme_corrections_et_position() {
        let side = tokio::runtime::Runtime::new().unwrap();
        let port = fake_caster(&side);
        let dir = tempfile::tempdir().unwrap();
        let cfg = serde_json::json!({
            "ntrip": {"host": "127.0.0.1", "port": port, "mountpoint": "NEAR", "version": 1,
                      "gga_interval_s": 1, "wait_position_s": 5},
            "nmea": [{"kind": "tcp_server", "listen": "127.0.0.1:0"}],
            "api": {"enabled": false},
        });
        let b = Bridge::start(&cfg.to_string(), dir.path()).unwrap();
        // Sans liaison : pas de correction, l'attente a lieu quand même.
        let t0 = std::time::Instant::now();
        assert!(b.drain(Duration::from_millis(50)).is_none());
        assert!(t0.elapsed() >= Duration::from_millis(45));
        assert!(b.feed(&gga()).is_err());

        b.attach().unwrap();
        let mut rtcm = Vec::new();
        for _ in 0..50 {
            b.feed(&gga()).unwrap();
            if let Some(v) = b.drain(Duration::from_millis(200)) {
                rtcm.extend(v);
            }
            if rtcm.len() >= 20 {
                break;
            }
        }
        assert!(
            rtcm.len() >= 20,
            "corrections reçues : {} octets",
            rtcm.len()
        );
        assert_eq!(
            rtcm[0], 0xD3,
            "seules des trames RTCM 3 arrivent au récepteur"
        );
        let pos: serde_json::Value = serde_json::from_str(&b.position()).unwrap();
        assert_eq!(pos["fix"]["quality"], "fixed", "{pos}");
        assert!((pos["fix"]["lat"].as_f64().unwrap() - 48.8358).abs() < 1e-3);
        assert_eq!(pos["corrections"]["mountpoint"], "NEAR");
        let st: serde_json::Value = serde_json::from_str(&b.status()).unwrap();
        assert_eq!(st["platform"]["attached"], true);
        assert!(st["nmea_outputs"][0]["address"]
            .as_str()
            .unwrap()
            .starts_with("127.0.0.1:"));

        // Liaison perdue puis rouverte : le cœur reprend la nouvelle.
        b.detach();
        assert!(b.feed(&gga()).is_err());
        b.attach().unwrap();
        let mut again = 0;
        for _ in 0..30 {
            b.feed(&gga()).unwrap();
            again += b.drain(Duration::from_millis(200)).map_or(0, |v| v.len());
            if again > 0 {
                break;
            }
        }
        assert!(again > 0, "corrections après reprise");
        b.stop();
    }

    #[test]
    fn configuration_refusee_sans_planter() {
        let dir = tempfile::tempdir().unwrap();
        assert!(Bridge::start("pas du json", dir.path()).is_err());
        let e = Bridge::start(
            r#"{"ntrip": {"host": "", "port": 2101, "mountpoint": "X"}}"#,
            dir.path(),
        )
        .err()
        .unwrap();
        assert!(format!("{e:#}").contains("host"), "{e:#}");
        assert_eq!(guarded(7, || Err(anyhow!("essai"))), 7);
        assert_eq!(LAST_ERROR.lock().unwrap().as_str(), "essai");
        assert_eq!(guarded(0, || -> Result<i32> { panic!("boum") }), 0);
        assert!(bridge(0).is_err());
    }
}
