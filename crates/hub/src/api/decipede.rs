//! Stations Decipede (contrat 16, lot G) : le hub tient le rôle du serveur que le firmware attend.
//!
//!   GET  /api/v1/decipede/{jeton}/config.json?b=<id>   configuration de la base associée (< 4 Kio)
//!   POST /api/v1/decipede/{jeton}/telemetry?b=<id>     télémétrie du firmware → télémétrie de station
//!   GET  /api/v1/decipede/{jeton}/firmware.json        manifeste OTA (HUB_DECIPEDE_DIR/firmware.json)
//!   GET  /api/v1/decipede/{jeton}/firmware/{fichier}   image publiée par l'opérateur
//!   POST /api/v1/decipede/network                      (admin) jeton de réseau, CONFIG_URL rendue une fois
//!   GET  /api/v1/decipede/seen, DELETE …/seen/{id}      (opérateur) stations vues non associées
//!
//! Le jeton de réseau est le seul secret du firmware (dans `CONFIG_URL`, identique pour tout le
//! réseau) ; il est stocké haché. Un identifiant matériel inconnu est enregistré comme « vu » et
//! reçoit 404 `not_paired` ; sans jeton valable, 404 sans indice. Le mot de passe de source d'une
//! base n'est donné qu'à la station associée.

use crate::auth::{hash_password, random_token, verify_password, AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::{Path, Query, State};
use axum::http::{Extensions, HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::Json;
use gnss_engine::models::Geodetic;
use horodate::Horodate;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;

/// Limite du firmware pour `config.json`.
pub const CONFIG_MAX_BYTES: usize = 4096;
/// Télémétrie : objet JSON du firmware.
pub const TELEMETRY_MAX_BYTES: usize = 8 * 1024;
/// Période de grâce de l'ancien jeton après renouvellement.
const GRACE_H: i64 = 48;
/// Durée de la moyenne (mode `time`) tant que le hub n'a pas de référence.
const SURVEY_S: u32 = 300;

fn not_found() -> Response {
    StatusCode::NOT_FOUND.into_response()
}

fn err(status: StatusCode, code: &str, message: &str) -> Response {
    (status, Json(json!({ "code": code, "error": message }))).into_response()
}

/// Identifiant matériel : 16 caractères hexadécimaux (puce RP2350), normalisés en minuscules.
pub fn hardware_id(raw: &str) -> Option<String> {
    let s = raw.trim().to_ascii_lowercase();
    (s.len() == 16 && s.bytes().all(|b| b.is_ascii_hexdigit())).then_some(s)
}

/// Jeton de réseau valable (courant, ou précédent pendant la grâce).
async fn token_ok(st: &AppState, token: &str) -> Result<bool, sqlx::Error> {
    if token.len() < 16 || token.len() > 64 || !token.bytes().all(|b| b.is_ascii_alphanumeric()) {
        return Ok(false);
    }
    let Some(r) = sqlx::query(
        "SELECT secret_hash, previous_hash, previous_until FROM decipede_network WHERE id = 1",
    )
    .fetch_optional(&st.pool)
    .await?
    else {
        return Ok(false);
    };
    let current: String = r.get("secret_hash");
    let previous: Option<String> = r.get("previous_hash");
    let until: Option<Horodate> = r.get("previous_until");
    let t = token.to_string();
    let ok = tokio::task::spawn_blocking(move || {
        if verify_password(&t, &current) {
            return true;
        }
        match (previous, until) {
            (Some(p), Some(u)) if u > Horodate::now() => verify_password(&t, &p),
            _ => false,
        }
    })
    .await
    .unwrap_or(false);
    Ok(ok)
}

/// Base associée à un identifiant matériel, sinon enregistrement comme « vue ».
async fn paired_base(
    st: &AppState,
    id: &str,
    ip: Option<&str>,
) -> Result<Option<sqlx::postgres::PgRow>, sqlx::Error> {
    let row = sqlx::query(
        "SELECT b.mountpoint, b.state, b.source_user, b.source_password, b.ref_x, b.ref_y, b.ref_z,
                b.ref_source, b.decipede, COALESCE(s.reference_generation, 0) AS gen
           FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint
          WHERE b.decipede_id = $1",
    )
    .bind(id)
    .fetch_optional(&st.pool)
    .await?;
    if row.is_none() {
        sqlx::query(
            "INSERT INTO decipede_seen (hardware_id, last_ip) VALUES ($1, $2)
             ON CONFLICT (hardware_id) DO UPDATE SET last_seen_at = now(), last_ip = EXCLUDED.last_ip,
                                                  hits = decipede_seen.hits + 1",
        )
        .bind(id)
        .bind(ip)
        .execute(&st.pool)
        .await?;
    }
    Ok(row)
}

/// Hôte public du caster (`HUB_PUBLIC_CASTER_HOST`, sinon l'hôte de `HUB_PUBLIC_URL`).
pub fn public_caster(st: &AppState) -> (String, u16) {
    let host = st.cfg.public_caster_host.clone().unwrap_or_else(|| {
        st.cfg
            .public_url
            .as_deref()
            .and_then(|u| u.split("://").nth(1))
            .map(|h| h.split(['/', ':']).next().unwrap_or("").to_string())
            .filter(|h| !h.is_empty())
            .unwrap_or_else(|| st.cfg.caster_host.clone())
    });
    (
        host,
        st.cfg.public_caster_port.unwrap_or(st.cfg.caster_port),
    )
}

/// Adresse HTTPS du hub telle que les stations Decipede la joignent : `HUB_DECIPEDE_URL` si
/// donnée, sinon `https://<première adresse du certificat hors boucle locale et hors tunnel>:<port
/// de HUB_TLS_BIND>`, sinon l'adresse publique du back-office. Le firmware doit faire confiance à
/// l'AC du hub (`provision/ca.pem` = `GET /api/v1/station-ca`).
pub fn station_base_url(
    explicit: Option<&str>,
    tls_bind: Option<&str>,
    tls_sans: &[String],
    public_url: Option<&str>,
) -> String {
    if let Some(u) = explicit.filter(|u| !u.trim().is_empty()) {
        return u.trim().trim_end_matches('/').to_string();
    }
    let port = tls_bind
        .and_then(|b| b.rsplit(':').next())
        .and_then(|p| p.parse::<u16>().ok());
    let host = tls_sans.iter().map(|s| s.trim()).find(|s| {
        !s.is_empty()
            && !s.starts_with("127.")
            && *s != "::1"
            && *s != "localhost"
            && !s.starts_with("10.88.")
    });
    match (host, port) {
        (Some(h), Some(p)) => {
            let h = if h.contains(':') {
                format!("[{h}]")
            } else {
                h.to_string()
            };
            if p == 443 {
                format!("https://{h}")
            } else {
                format!("https://{h}:{p}")
            }
        }
        _ => public_url
            .unwrap_or("https://hub")
            .trim_end_matches('/')
            .to_string(),
    }
}

pub(crate) fn public_url(st: &AppState) -> String {
    station_base_url(
        st.cfg.decipede_url.as_deref(),
        st.cfg.tls_bind.as_deref(),
        &st.cfg.tls_sans,
        st.cfg.public_url.as_deref(),
    )
}

/// Les routes appelées par le firmware ne répondent qu'en HTTPS (écouteur TLS du hub), sauf
/// depuis la boucle locale (essais) ou si `HUB_STATION_HTTP=any` : le chemin porte le jeton de
/// réseau et la réponse les identifiants de la source. Le firmware Decipede retombe en HTTP pour
/// `config.json` après trois échecs TLS : le hub ne doit rien lui servir par ce chemin.
pub fn plain_refused(
    transport: super::station::Transport,
    station_plain_http: &str,
    peer: Option<std::net::IpAddr>,
) -> bool {
    transport == super::station::Transport::Plain
        && station_plain_http != "any"
        && !peer.is_some_and(|ip| ip.is_loopback())
}

/// Requêtes par minute et par adresse sur les routes du firmware, comptées avant la vérification
/// du jeton de réseau.
const PER_MIN: f64 = 300.0;

/// Quota par adresse : la vérification du jeton du chemin est un argon2 (coûteux en calcul et en
/// mémoire), que n'importe qui pouvait déclencher sans limite sur l'HTTPS publié des stations.
fn over_quota(ext: &Extensions, h: &HeaderMap) -> Option<Response> {
    let ip = crate::clientip::client_ip(ext, h)
        .map(|ip| ip.to_string())
        .unwrap_or_else(|| "inconnue".into());
    quota_reply(super::rover_devices::limiter().check(
        &format!("dcp:{ip}"),
        PER_MIN,
        std::time::Instant::now(),
    ))
}

fn quota_reply(checked: Result<(), u64>) -> Option<Response> {
    let wait = checked.err()?;
    let mut r = err(
        StatusCode::TOO_MANY_REQUESTS,
        "quota_exceeded",
        "trop de requêtes depuis cette adresse",
    );
    r.headers_mut()
        .insert("retry-after", HeaderValue::from(wait));
    Some(r)
}

fn refused(st: &AppState, ext: &Extensions) -> bool {
    let transport = ext
        .get::<super::station::Transport>()
        .copied()
        .unwrap_or(super::station::Transport::Plain);
    let peer = ext
        .get::<axum::extract::ConnectInfo<std::net::SocketAddr>>()
        .map(|c| c.0.ip());
    plain_refused(transport, &st.cfg.station_plain_http, peer)
}

/// Entrées de `config.json` (pur : testable sans base de données).
pub struct ConfigInput<'a> {
    pub hub_url: &'a str,
    pub token: &'a str,
    pub id: &'a str,
    pub caster: (&'a str, u16),
    pub mountpoint: &'a str,
    /// Identifiants de source de la base (utilisateur, mot de passe).
    pub source: (&'a str, &'a str),
    /// Référence contrôlée (ECEF) si le hub en a une.
    pub reference: Option<[f64; 3]>,
    pub settings: &'a Value,
    /// Un manifeste de firmware est publié.
    pub firmware: bool,
}

/// Contenu de `config.json` pour une base.
pub fn build_config(i: &ConfigInput<'_>) -> Value {
    let (hub_url, token, id, caster, mountpoint, source, reference, settings, firmware) = (
        i.hub_url,
        i.token,
        i.id,
        i.caster,
        i.mountpoint,
        i.source,
        i.reference,
        i.settings,
        i.firmware,
    );
    let mut c = json!({
        "ntrip_server": caster.0,
        "ntrip_port": caster.1,
        "ntrip_mountpoint": mountpoint,
        "ntrip_user": source.0,
        "ntrip_password": source.1,
        "telemetry_url": format!("{hub_url}/api/v1/decipede/{token}/telemetry?b={id}"),
        "rtcm_interval": 1,
        "signal_group": settings.get("signal_group").and_then(Value::as_u64).unwrap_or(2),
        "ota_interval_h": settings.get("ota_interval_h").and_then(Value::as_u64).unwrap_or(6),
        "download_jitter_s": settings.get("download_jitter_s").and_then(Value::as_u64).unwrap_or(3600),
        "maint_window": settings.get("maint_window").and_then(Value::as_str).unwrap_or("02:00-04:00"),
        "ntp_server": settings.get("ntp_server").and_then(Value::as_bool).unwrap_or(false),
    });
    match reference {
        Some(p) => {
            let g = Geodetic::from_ecef(&p);
            c["base_mode"] = json!("fixed");
            c["base_lat"] = json!((g.lat.to_degrees() * 1e9).round() / 1e9);
            c["base_lon"] = json!((g.lon.to_degrees() * 1e9).round() / 1e9);
            c["base_alt"] = json!((g.h * 1e4).round() / 1e4);
        }
        None => {
            c["base_mode"] = json!("time");
            c["base_duration"] = json!(SURVEY_S);
            c["base_pdop"] = json!(2);
        }
    }
    if firmware {
        c["firmware_url"] = json!(format!("{hub_url}/api/v1/decipede/{token}/firmware.json"));
    }
    c
}

fn etag_of(body: &[u8]) -> String {
    let d = ring::digest::digest(&ring::digest::SHA256, body);
    let hex: String = d.as_ref()[..12]
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect();
    format!("\"{hex}\"")
}

#[derive(Deserialize)]
pub struct IdQuery {
    b: Option<String>,
}

/// `GET /api/v1/decipede/{jeton}/config.json?b=<id>`.
pub async fn config(
    State(st): State<AppState>,
    Path(token): Path<String>,
    Query(q): Query<IdQuery>,
    ext: Extensions,
    h: HeaderMap,
) -> Response {
    if refused(&st, &ext) {
        return not_found();
    }
    if let Some(r) = over_quota(&ext, &h) {
        return r;
    }
    let Ok(true) = token_ok(&st, &token).await else {
        return not_found();
    };
    let Some(id) = q.b.as_deref().and_then(hardware_id) else {
        return err(
            StatusCode::BAD_REQUEST,
            "hardware_id",
            "paramètre b : identifiant matériel (16 hexadécimaux)",
        );
    };
    let ip = crate::clientip::client_ip(&ext, &h).map(|a| a.to_string());
    let base = match paired_base(&st, &id, ip.as_deref()).await {
        Ok(Some(b)) => b,
        Ok(None) => {
            return err(
                StatusCode::NOT_FOUND,
                "not_paired",
                "station vue, pas encore associée à une base",
            )
        }
        Err(e) => {
            tracing::error!("decipede : {e}");
            return StatusCode::SERVICE_UNAVAILABLE.into_response();
        }
    };
    let mp: String = base.get("mountpoint");
    let (Some(user), Some(pw)) = (
        base.get::<Option<String>, _>("source_user"),
        base.get::<Option<String>, _>("source_password"),
    ) else {
        return err(
            StatusCode::CONFLICT,
            "no_source",
            "la base n'a pas d'identifiants de source (base distante ?)",
        );
    };
    let reference = match (
        base.get::<Option<f64>, _>("ref_x"),
        base.get::<Option<f64>, _>("ref_y"),
        base.get::<Option<f64>, _>("ref_z"),
    ) {
        (Some(x), Some(y), Some(z)) => Some([x, y, z]),
        _ => None,
    };
    let settings: Value = base.get("decipede");
    let (host, port) = public_caster(&st);
    let firmware = st.cfg.decipede_dir.join("firmware.json").is_file();
    let c = build_config(&ConfigInput {
        hub_url: &public_url(&st),
        token: &token,
        id: &id,
        caster: (&host, port),
        mountpoint: &mp,
        source: (&user, &pw),
        reference,
        settings: &settings,
        firmware,
    });
    let body = serde_json::to_vec(&c).unwrap_or_default();
    if body.len() > CONFIG_MAX_BYTES {
        tracing::error!(
            "decipede {mp} : configuration de {} octets (> {CONFIG_MAX_BYTES})",
            body.len()
        );
        return StatusCode::INTERNAL_SERVER_ERROR.into_response();
    }
    let etag = etag_of(&body);
    let gen: i64 = base.get("gen");
    let _ = sqlx::query(
        "INSERT INTO decipede_served (mountpoint, hardware_id, reference_generation, base_mode, etag)
         VALUES ($1, $2, $3, $4, $5)",
    )
    .bind(&mp)
    .bind(&id)
    .bind(gen)
    .bind(c["base_mode"].as_str().unwrap_or("time"))
    .bind(&etag)
    .execute(&st.pool)
    .await;
    if h.get("if-none-match").and_then(|v| v.to_str().ok()) == Some(etag.as_str()) {
        return StatusCode::NOT_MODIFIED.into_response();
    }
    let mut r = (StatusCode::OK, body).into_response();
    let hd = r.headers_mut();
    hd.insert("content-type", HeaderValue::from_static("application/json"));
    hd.insert("cache-control", HeaderValue::from_static("no-store"));
    if let Ok(v) = HeaderValue::from_str(&etag) {
        hd.insert("etag", v);
    }
    r
}

/// Télémétrie du firmware → document de télémétrie de station (document 12).
pub fn telemetry_doc(mountpoint: &str, t: &Value, now: Horodate) -> Value {
    let f = |k: &str| t.get(k).and_then(Value::as_f64);
    let s = |k: &str| t.get(k).and_then(Value::as_str).map(str::to_string);
    let observed = t
        .get("ts")
        .and_then(|v| {
            v.as_i64()
                .and_then(|s| Horodate::from_timestamp(s, 0))
                .or_else(|| v.as_str().and_then(|s| s.parse::<Horodate>().ok()))
        })
        .unwrap_or(now);
    json!({
        "api_version": 1,
        "mountpoint": mountpoint,
        "observed_at_utc": observed.to_rfc3339_millis(),
        "time_scale": "UTC",
        "station": { "kind": "decipede", "hw": s("hw"), "fw": s("fw") },
        "host": { "temperature_c": f("temperature"), "humidity_pct": f("humidity") },
        "receiver": {
            "model": "UM980",
            "firmware": s("um980_fw"),
            "resets": t.get("gnss_resets").and_then(Value::as_i64),
            "rtk_stat": t.get("rtk_stat").cloned().unwrap_or(Value::Null),
            "pps": t.get("pps").and_then(Value::as_bool),
            "agc": { "l1": f("agc_l1"), "l2": f("agc_l2"), "l5": f("agc_l5") },
        },
        "antenna": { "imu": {
            "rms_max_delta": f("rms_max_delta"),
            "pitch_delta_deg": f("pitch_delta"),
            "roll_delta_deg": f("roll_delta"),
        } },
    })
}

/// Constats propres aux stations Decipede (document 10) ; `tilt_deg` : seuil d'inclinaison.
pub fn decipede_findings(doc: &Value, tilt_deg: f64) -> Vec<Value> {
    let mut out = Vec::new();
    let imu = &doc["antenna"]["imu"];
    let tilt = imu["pitch_delta_deg"]
        .as_f64()
        .unwrap_or(0.0)
        .abs()
        .max(imu["roll_delta_deg"].as_f64().unwrap_or(0.0).abs());
    if tilt > tilt_deg {
        out.push(json!({
            "code": "antenna_tilt_changed", "severity": "warning",
            "message": format!("inclinaison de l'antenne changée de {tilt:.2}° (seuil {tilt_deg}°) ; le PPP du hub confirmera ou non un déplacement"),
            "value": tilt,
        }));
    }
    if doc["receiver"]["pps"].as_bool() == Some(false) {
        out.push(json!({
            "code": "pps_lost", "severity": "warning",
            "message": "PPS du récepteur absent",
        }));
    }
    out
}

/// `POST /api/v1/decipede/{jeton}/telemetry?b=<id>`.
pub async fn telemetry(
    State(st): State<AppState>,
    Path(token): Path<String>,
    Query(q): Query<IdQuery>,
    ext: Extensions,
    h: HeaderMap,
    body: bytes::Bytes,
) -> Response {
    if refused(&st, &ext) {
        return not_found();
    }
    if let Some(r) = over_quota(&ext, &h) {
        return r;
    }
    let Ok(true) = token_ok(&st, &token).await else {
        return not_found();
    };
    let Some(id) = q.b.as_deref().and_then(hardware_id) else {
        return err(
            StatusCode::BAD_REQUEST,
            "hardware_id",
            "paramètre b : identifiant matériel (16 hexadécimaux)",
        );
    };
    if body.len() > TELEMETRY_MAX_BYTES {
        return err(
            StatusCode::PAYLOAD_TOO_LARGE,
            "too_large",
            "télémétrie de plus de 8 Kio",
        );
    }
    let Ok(t) = serde_json::from_slice::<Value>(&body) else {
        return err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "json",
            "corps JSON attendu",
        );
    };
    if !t.is_object() {
        return err(
            StatusCode::UNPROCESSABLE_ENTITY,
            "json",
            "objet JSON attendu",
        );
    }
    let ip = crate::clientip::client_ip(&ext, &h).map(|a| a.to_string());
    let base = match paired_base(&st, &id, ip.as_deref()).await {
        Ok(Some(b)) => b,
        Ok(None) => {
            return err(
                StatusCode::NOT_FOUND,
                "not_paired",
                "station vue, pas encore associée à une base",
            )
        }
        Err(e) => {
            tracing::error!("decipede : {e}");
            return StatusCode::SERVICE_UNAVAILABLE.into_response();
        }
    };
    let mp: String = base.get("mountpoint");
    let now = Horodate::now();
    let doc = telemetry_doc(&mp, &t, now);
    let observed: Horodate = doc["observed_at_utc"]
        .as_str()
        .and_then(|s| s.parse().ok())
        .unwrap_or(now);
    // Rejeu : même instant observé déjà rangé → 202 sans nouvelle ligne.
    let dup = sqlx::query_scalar::<_, bool>(
        "SELECT EXISTS (SELECT 1 FROM telemetry WHERE mountpoint = $1 AND at = $2 AND data->'station'->>'kind' = 'decipede')",
    )
    .bind(&mp)
    .bind(observed)
    .fetch_one(&st.pool)
    .await
    .unwrap_or(false);
    if !dup {
        if let Err(e) =
            sqlx::query("INSERT INTO telemetry (mountpoint, at, data) VALUES ($1, $2, $3)")
                .bind(&mp)
                .bind(observed)
                .bind(&doc)
                .execute(&st.pool)
                .await
        {
            tracing::error!("decipede {mp} : télémétrie : {e}");
            return StatusCode::SERVICE_UNAVAILABLE.into_response();
        }
    }
    let settings: Value = base.get("decipede");
    let tilt = settings
        .get("tilt_alarm_deg")
        .and_then(Value::as_f64)
        .unwrap_or(0.5);
    let findings = decipede_findings(&doc, tilt);
    (
        StatusCode::ACCEPTED,
        Json(json!({ "accepted": true, "replayed": dup, "findings": findings })),
    )
        .into_response()
}

/// `GET /api/v1/decipede/{jeton}/firmware.json` : manifeste déposé par l'opérateur.
pub async fn firmware_manifest(
    State(st): State<AppState>,
    Path(token): Path<String>,
    ext: Extensions,
    h: HeaderMap,
) -> Response {
    if refused(&st, &ext) {
        return not_found();
    }
    if let Some(r) = over_quota(&ext, &h) {
        return r;
    }
    let Ok(true) = token_ok(&st, &token).await else {
        return not_found();
    };
    let p = st.cfg.decipede_dir.join("firmware.json");
    match tokio::fs::read(&p).await {
        Ok(b) => {
            let mut r = (StatusCode::OK, b).into_response();
            r.headers_mut()
                .insert("content-type", HeaderValue::from_static("application/json"));
            r
        }
        Err(_) => not_found(),
    }
}

/// `GET /api/v1/decipede/{jeton}/firmware/{fichier}` : image publiée (nom simple, pas de chemin).
pub async fn firmware_file(
    State(st): State<AppState>,
    Path((token, name)): Path<(String, String)>,
    ext: Extensions,
    h: HeaderMap,
) -> Response {
    if refused(&st, &ext) {
        return not_found();
    }
    if let Some(r) = over_quota(&ext, &h) {
        return r;
    }
    let Ok(true) = token_ok(&st, &token).await else {
        return not_found();
    };
    if name.is_empty()
        || name.len() > 96
        || !name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-' || b == b'_')
        || name.starts_with('.')
    {
        return not_found();
    }
    let p = st.cfg.decipede_dir.join("firmware").join(&name);
    match tokio::fs::read(&p).await {
        Ok(b) => {
            let etag = etag_of(&b);
            let mut r = (StatusCode::OK, b).into_response();
            let hd = r.headers_mut();
            hd.insert(
                "content-type",
                HeaderValue::from_static("application/octet-stream"),
            );
            if let Ok(v) = HeaderValue::from_str(&etag) {
                hd.insert("etag", v);
            }
            r
        }
        Err(_) => not_found(),
    }
}

#[derive(Deserialize, Default)]
pub struct NetworkBody {
    /// Heures de grâce de l'ancien jeton (défaut 48).
    grace_h: Option<i64>,
}

/// `POST /api/v1/decipede/network` (admin) : crée ou renouvelle le jeton de réseau ; la
/// `CONFIG_URL` à mettre dans `provision/device.env` n'est rendue qu'ici.
pub async fn network_create(
    State(st): State<AppState>,
    u: AuthUser,
    h_mfa: axum::http::HeaderMap,
    Body(b): Body<NetworkBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h_mfa).await?;
    let token = random_token(32);
    let hash = hash_password(&token).map_err(|e| ApiError::BadRequest(format!("hachage : {e}")))?;
    let grace = b.grace_h.unwrap_or(GRACE_H).clamp(0, 24 * 30);
    let rotated = sqlx::query_scalar::<_, bool>(
        "INSERT INTO decipede_network (id, secret_hash, created_by) VALUES (1, $1, $2)
         ON CONFLICT (id) DO UPDATE SET previous_hash = decipede_network.secret_hash,
                                        previous_until = now() + make_interval(hours => $3::int),
                                        secret_hash = EXCLUDED.secret_hash, rotated_at = now()
         RETURNING rotated_at IS NOT NULL",
    )
    .bind(&hash)
    .bind(u.id)
    .bind(grace as i32)
    .fetch_one(&st.pool)
    .await?;
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'decipede_network_token', 'decipede', $2)")
        .bind(u.id)
        .bind(json!({ "rotated": rotated, "grace_h": grace }))
        .execute(&st.pool)
        .await?;
    let url = format!("{}/api/v1/decipede/{token}/config.json", public_url(&st));
    Ok(Json(json!({
        "config_url": url,
        "rotated": rotated,
        "grace_h": grace,
        "note": "affiché une seule fois ; à mettre dans provision/device.env (CONFIG_URL) du firmware Decipede, avec l'AC du hub dans provision/ca.pem (GET /api/v1/station-ca) : le hub ne sert les stations Decipede qu'en HTTPS",
    })))
}

/// `GET /api/v1/decipede/network` : état (jamais le jeton).
pub async fn network_get(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let r = sqlx::query(
        "SELECT created_at, rotated_at, previous_until FROM decipede_network WHERE id = 1",
    )
    .fetch_optional(&st.pool)
    .await?;
    let (host, port) = public_caster(&st);
    Ok(Json(match r {
        Some(r) => json!({
            "configured": true,
            "created_at": r.get::<Horodate, _>("created_at"),
            "rotated_at": r.get::<Option<Horodate>, _>("rotated_at"),
            "previous_valid_until": r.get::<Option<Horodate>, _>("previous_until"),
            "ntrip_server": host, "ntrip_port": port,
            "firmware_manifest": st.cfg.decipede_dir.join("firmware.json").is_file(),
        }),
        None => json!({ "configured": false, "ntrip_server": host, "ntrip_port": port }),
    }))
}

/// `GET /api/v1/decipede/seen` : stations vues, non associées.
pub async fn seen_list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let rows = sqlx::query(
        "SELECT s.hardware_id, s.first_seen_at, s.last_seen_at, s.last_ip, s.hits
           FROM decipede_seen s LEFT JOIN bases b ON b.decipede_id = s.hardware_id
          WHERE b.mountpoint IS NULL ORDER BY s.last_seen_at DESC LIMIT 200",
    )
    .fetch_all(&st.pool)
    .await?;
    Ok(Json(json!(rows
        .iter()
        .map(|r| json!({
            "hardware_id": r.get::<String, _>("hardware_id"),
            "first_seen_at": r.get::<Horodate, _>("first_seen_at"),
            "last_seen_at": r.get::<Horodate, _>("last_seen_at"),
            "last_ip": r.get::<Option<String>, _>("last_ip"),
            "hits": r.get::<i64, _>("hits"),
        }))
        .collect::<Vec<_>>())))
}

/// `DELETE /api/v1/decipede/seen/{id}`.
pub async fn seen_delete(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let id = hardware_id(&id).ok_or(ApiError::NotFound)?;
    let n = sqlx::query("DELETE FROM decipede_seen WHERE hardware_id = $1")
        .bind(&id)
        .execute(&st.pool)
        .await?
        .rows_affected();
    Ok(Json(json!({ "deleted": n })))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn quota_avant_le_jeton() {
        assert!(quota_reply(Ok(())).is_none());
        let r = quota_reply(Err(7)).unwrap();
        assert_eq!(r.status(), StatusCode::TOO_MANY_REQUESTS);
        assert_eq!(r.headers()["retry-after"], "7");
        // Le quota est compté par adresse (ici inconnue), jusqu'à PER_MIN par minute.
        let (ext, h) = (Extensions::new(), HeaderMap::new());
        let refused = (0..PER_MIN as usize + 5)
            .filter(|_| over_quota(&ext, &h).is_some())
            .count();
        assert!((1..=5).contains(&refused), "{refused}");
    }

    #[test]
    fn adresse_https_des_stations() {
        let sans = vec![
            "127.0.0.1".to_string(),
            "10.88.0.1".into(),
            "192.168.1.7".into(),
        ];
        assert_eq!(
            station_base_url(
                None,
                Some("0.0.0.0:8443"),
                &sans,
                Some("http://192.168.1.7")
            ),
            "https://192.168.1.7:8443"
        );
        assert_eq!(
            station_base_url(
                Some("https://hub.example/"),
                Some("0.0.0.0:8443"),
                &sans,
                None
            ),
            "https://hub.example"
        );
        assert_eq!(
            station_base_url(None, Some("0.0.0.0:443"), &sans, None),
            "https://192.168.1.7"
        );
        let local = vec!["127.0.0.1".to_string(), "10.88.0.1".into()];
        assert_eq!(
            station_base_url(None, Some("0.0.0.0:8443"), &local, Some("https://hub.lan")),
            "https://hub.lan"
        );
        let v6 = vec!["fd00::8".to_string()];
        assert_eq!(
            station_base_url(None, Some("[::]:8443"), &v6, None),
            "https://[fd00::8]:8443"
        );
    }

    #[test]
    fn http_refuse_hors_boucle_locale() {
        use super::super::station::Transport;
        let lan: std::net::IpAddr = "192.168.1.50".parse().unwrap();
        let lo: std::net::IpAddr = "127.0.0.1".parse().unwrap();
        assert!(plain_refused(Transport::Plain, "loopback", Some(lan)));
        assert!(plain_refused(Transport::Plain, "loopback", None));
        assert!(!plain_refused(Transport::Plain, "loopback", Some(lo)));
        assert!(!plain_refused(Transport::Tls, "loopback", Some(lan)));
        assert!(!plain_refused(Transport::Plain, "any", Some(lan)));
    }

    #[test]
    fn identifiant_materiel() {
        assert_eq!(
            hardware_id(" E66138528B3C6F2A "),
            Some("e66138528b3c6f2a".into())
        );
        assert_eq!(hardware_id("e66138528b3c6f2"), None);
        assert_eq!(hardware_id("e66138528b3c6f2g"), None);
    }

    #[test]
    fn configuration_sous_4_kio_et_reference() {
        let settings = json!({ "signal_group": 3, "ntp_server": true });
        let c = build_config(&ConfigInput {
            hub_url: "https://hub.example",
            token: "AbCdEfGhJkLmNpQrStUvWxYz23456789",
            id: "e66138528b3c6f2a",
            caster: ("caster.example", 2101),
            mountpoint: "TEST00FRA0",
            source: ("TEST00FRA0", "motdepasse"),
            reference: Some([4511752.746, 236450.942, 4487701.962]),
            settings: &settings,
            firmware: true,
        });
        let body = serde_json::to_vec(&c).unwrap();
        assert!(body.len() < CONFIG_MAX_BYTES, "{}", body.len());
        assert_eq!(c["base_mode"], "fixed");
        assert!(
            (c["base_lat"].as_f64().unwrap() - 45.0).abs() < 1e-6,
            "{}",
            c["base_lat"]
        );
        assert!(
            (c["base_lon"].as_f64().unwrap() - 3.0).abs() < 1e-6,
            "{}",
            c["base_lon"]
        );
        assert!(
            (c["base_alt"].as_f64().unwrap() - 500.0).abs() < 0.01,
            "{}",
            c["base_alt"]
        );
        assert_eq!(c["signal_group"], 3);
        assert_eq!(c["ntp_server"], true);
        assert_eq!(c["ntrip_user"], "TEST00FRA0");
        assert!(c["telemetry_url"].as_str().unwrap().ends_with(
            "/api/v1/decipede/AbCdEfGhJkLmNpQrStUvWxYz23456789/telemetry?b=e66138528b3c6f2a"
        ));
        assert!(c["firmware_url"]
            .as_str()
            .unwrap()
            .ends_with("/firmware.json"));
        // Sans référence : moyenne de 300 s, pas d'URL de firmware sans manifeste.
        let vide = json!({});
        let c2 = build_config(&ConfigInput {
            hub_url: "https://hub.example",
            token: "t0000000000000000",
            id: "e66138528b3c6f2a",
            caster: ("caster.example", 2101),
            mountpoint: "TEST00FRA0",
            source: ("TEST00FRA0", "x"),
            reference: None,
            settings: &vide,
            firmware: false,
        });
        assert_eq!(c2["base_mode"], "time");
        assert_eq!(c2["base_duration"], 300);
        assert!(c2.get("firmware_url").is_none());
        assert_eq!(c2["signal_group"], 2);
    }

    #[test]
    fn telemetrie_et_constats() {
        let t = json!({ "hw": "w5500-evb-pico2", "fw": "1.2.0", "um980_fw": "R4.10Build11833",
            "ts": 1793800000, "temperature": 41.5, "humidity": 38.0, "agc_l1": 61.0, "agc_l2": 58.0,
            "agc_l5": 57.0, "rms_max_delta": 0.02, "pitch_delta": 0.9, "roll_delta": -0.1,
            "pps": false, "rtk_stat": "base", "gnss_resets": 0 });
        let doc = telemetry_doc("TEST00FRA0", &t, Horodate::now());
        assert_eq!(doc["time_scale"], "UTC");
        assert_eq!(doc["station"]["kind"], "decipede");
        assert_eq!(doc["receiver"]["agc"]["l1"], 61.0);
        assert_eq!(doc["observed_at_utc"], "2026-11-04T13:46:40.000Z");
        let f = decipede_findings(&doc, 0.5);
        let codes: Vec<&str> = f.iter().map(|x| x["code"].as_str().unwrap()).collect();
        assert_eq!(codes, ["antenna_tilt_changed", "pps_lost"]);
        assert!(decipede_findings(&doc, 1.0)
            .iter()
            .all(|x| x["code"] != "antenna_tilt_changed"));
    }
}
