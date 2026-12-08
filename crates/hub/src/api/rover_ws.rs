//! Passerelle WebSocket des rovers (contrat R5) : pour les applications web et les environnements
//! sans socket TCP brut. La passerelle est un client NTRIP du caster comme un autre : elle relaie
//! la GGA du rover telle quelle et rend les trames RTCM 3 entières, sans les modifier.
//!
//!   POST /api/v1/rover/ws-ticket                → { ticket, expires_in_s }  (usage unique, 30 s)
//!   GET  /api/v1/rover/ntrip/{mount}?ticket=…   → WebSocket, sous-protocole `ntrip.v2.rtkc`
//!
//! Messages binaires hub → rover : une trame RTCM 3 par message. Messages texte rover → hub :
//! phrases GGA (`$..GGA,…*hh`, au plus une par seconde) ; toute autre donnée ferme la connexion
//! (1008). Fermeture avec une raison JSON `{"code": …}`. Le ticket passe dans l'URL parce qu'un
//! navigateur ne sait pas poser `Authorization` sur un WebSocket : il est consommé à l'ouverture et
//! la trace HTTP du back-office ne journalise pas les paramètres de requête.

use super::rover_devices::{gateway_forget, gateway_user_for, MaybeDevice};
use super::station::{request_id, StationError, API_VERSION};
use crate::state::AppState;
use crate::sync::Recover;
use axum::extract::ws::{CloseFrame, Message, WebSocket, WebSocketUpgrade};
use axum::extract::{Path, Query, State};
use axum::http::{HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use gnss_codec::Framer;
use serde::Deserialize;
use serde_json::json;
use std::collections::HashMap;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};
use tokio::io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader};

const TICKET_TTL: Duration = Duration::from_secs(30);
const MAX_TICKETS: usize = 10_000;
const MAX_SESSIONS: usize = 200;
const SUBPROTOCOL: &str = "ntrip.v2.rtkc";
const IDLE: Duration = Duration::from_secs(30);
const FIRST_GGA_WAIT: Duration = Duration::from_secs(10);
pub const AGENT: &str = concat!("NTRIP RtkcHub-ws/", env!("CARGO_PKG_VERSION"));

/// Tickets en attente : échéance et appareil éventuel.
type Tickets = HashMap<String, (Instant, Option<String>)>;

fn tickets() -> &'static Mutex<Tickets> {
    static T: OnceLock<Mutex<Tickets>> = OnceLock::new();
    T.get_or_init(|| Mutex::new(HashMap::new()))
}

static SESSIONS: AtomicUsize = AtomicUsize::new(0);

/// Place d'une session ouverte, rendue à la destruction (fin normale, erreur ou panique).
struct SessionSlot;

impl Drop for SessionSlot {
    fn drop(&mut self) {
        SESSIONS.fetch_sub(1, Ordering::SeqCst);
    }
}

/// Réserve une place de session si le plafond n'est pas atteint (boucle de comparaison-échange :
/// `fetch_update` est déprécié dans les versions récentes de Rust, `try_update` absent des
/// anciennes).
fn reserve_session() -> bool {
    let mut n = SESSIONS.load(Ordering::SeqCst);
    loop {
        if n >= MAX_SESSIONS {
            return false;
        }
        match SESSIONS.compare_exchange_weak(n, n + 1, Ordering::SeqCst, Ordering::SeqCst) {
            Ok(_) => return true,
            Err(actuel) => n = actuel,
        }
    }
}

/// Émet un ticket (usage unique, 30 s).
pub fn issue_ticket(device: Option<String>) -> Option<String> {
    let mut t = tickets().recover();
    let now = Instant::now();
    t.retain(|_, (exp, _)| *exp > now);
    if t.len() >= MAX_TICKETS {
        return None;
    }
    let id = crate::auth::random_token(32);
    t.insert(id.clone(), (now + TICKET_TTL, device));
    Some(id)
}

/// Consomme un ticket : `Some(appareil éventuel)` s'il existait et n'était pas expiré.
pub fn consume_ticket(id: &str) -> Option<Option<String>> {
    let mut t = tickets().recover();
    match t.remove(id) {
        Some((exp, dev)) if exp > Instant::now() => Some(dev),
        _ => None,
    }
}

/// Ticket public, ou d'appareil si un jeton `rv1` est fourni (la session sera alors visible par
/// `GET /api/v1/rover/session`).
pub async fn ws_ticket(MaybeDevice(d): MaybeDevice) -> Result<Response, StationError> {
    let Some(ticket) = issue_ticket(d.map(|d| d.id)) else {
        return Err(StationError::new(
            StatusCode::TOO_MANY_REQUESTS,
            "quota_exceeded",
            "trop de tickets en attente",
        )
        .retry(10));
    };
    let body = json!({ "ticket": ticket, "expires_in_s": TICKET_TTL.as_secs(), "subprotocol": SUBPROTOCOL });
    let mut r = (StatusCode::OK, body.to_string()).into_response();
    let h = r.headers_mut();
    h.insert("content-type", HeaderValue::from_static("application/json"));
    h.insert("cache-control", HeaderValue::from_static("no-store"));
    h.insert("api-version", HeaderValue::from_static(API_VERSION));
    if let Ok(v) = HeaderValue::from_str(&request_id()) {
        h.insert("x-request-id", v);
    }
    Ok(r)
}

#[derive(Deserialize)]
pub struct TicketQuery {
    ticket: Option<String>,
}

fn valid_mount(m: &str) -> bool {
    !m.is_empty()
        && m.len() <= 64
        && m.chars()
            .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-' || c == '.')
}

pub async fn ws_ntrip(
    State(st): State<AppState>,
    Path(mount): Path<String>,
    Query(q): Query<TicketQuery>,
    upgrade: WebSocketUpgrade,
) -> Result<Response, StationError> {
    // Contrôles sans effet d'abord : un point de montage invalide ou une passerelle saturée ne
    // coûtent pas son ticket au rover.
    if !valid_mount(&mount) {
        return Err(StationError::new(
            StatusCode::NOT_FOUND,
            "mountpoint_unknown",
            "point de montage invalide",
        ));
    }
    if !reserve_session() {
        return Err(StationError::new(
            StatusCode::SERVICE_UNAVAILABLE,
            "quota_exceeded",
            "passerelle WebSocket saturée",
        )
        .retry(30));
    }
    let Some(device) = q.ticket.as_deref().and_then(consume_ticket) else {
        SESSIONS.fetch_sub(1, Ordering::SeqCst);
        return Err(StationError::new(
            StatusCode::UNAUTHORIZED,
            "ticket_invalid",
            "ticket absent, consommé ou expiré : POST /api/v1/rover/ws-ticket",
        ));
    };
    let virtual_mount = mount == "NEAR" || (st.cfg.vbs.enabled && mount == st.cfg.vbs.mountpoint);
    let host = st.cfg.caster_host.clone();
    let port = st.cfg.caster_port;
    Ok(upgrade
        .protocols([SUBPROTOCOL])
        .max_message_size(4096)
        .on_failed_upgrade(|_| {
            SESSIONS.fetch_sub(1, Ordering::SeqCst);
        })
        .on_upgrade(move |socket| async move {
            // Place rendue quoi qu'il arrive, même si la session panique (audit du 8/11 : une
            // GGA hostile faisait planter des sessions qui gardaient leur place jusqu'à saturer).
            let _slot = SessionSlot;
            // Session d'un appareil : nom NTRIP à usage unique, rattaché en mémoire à l'appareil.
            let user = device.as_deref().map(gateway_user_for);
            let end = session(
                socket,
                &st.pool,
                &host,
                port,
                &mount,
                virtual_mount,
                user.as_deref(),
                device.as_deref(),
            )
            .await;
            if let Some(u) = &user {
                gateway_forget(u);
            }
            tracing::debug!("passerelle WebSocket {mount} : {end}");
        }))
}

async fn close(mut ws: WebSocket, code: u16, reason: &str, message: &str) -> String {
    let text = json!({ "code": reason, "error": message }).to_string();
    let _ = ws
        .send(Message::Close(Some(CloseFrame {
            code,
            reason: text.into(),
        })))
        .await;
    reason.to_string()
}

/// Phrase GGA valide (somme de contrôle obligatoire), normalisée avec CRLF.
pub fn accept_gga(text: &str) -> Option<String> {
    let t = text.trim();
    if t.len() > 120 || !t.starts_with('$') || !t.contains('*') {
        return None;
    }
    gnss_codec::nmea::parse_gga(t)?;
    Some(format!("{t}\r\n"))
}

#[allow(clippy::too_many_arguments)]
async fn session(
    mut ws: WebSocket,
    pool: &sqlx::PgPool,
    host: &str,
    port: u16,
    mount: &str,
    needs_gga: bool,
    user: Option<&str>,
    device: Option<&str>,
) -> String {
    // NEAR et VBS demandent une GGA avant toute donnée : on l'attend du rover.
    let mut first_gga: Option<String> = None;
    if needs_gga {
        let deadline = tokio::time::Instant::now() + FIRST_GGA_WAIT;
        loop {
            match tokio::time::timeout_at(deadline, ws.recv()).await {
                Err(_) => {
                    return close(
                        ws,
                        1008,
                        "gga_required",
                        "NEAR et VBS demandent une GGA dans les 10 s",
                    )
                    .await
                }
                Ok(None) | Ok(Some(Err(_))) | Ok(Some(Ok(Message::Close(_)))) => {
                    return "fermé par le rover".into()
                }
                Ok(Some(Ok(Message::Text(t)))) => match accept_gga(&t) {
                    Some(g) => {
                        first_gga = Some(g);
                        break;
                    }
                    None => {
                        return close(ws, 1008, "invalid_message", "GGA invalide").await;
                    }
                },
                Ok(Some(Ok(Message::Ping(_)))) | Ok(Some(Ok(Message::Pong(_)))) => continue,
                Ok(Some(Ok(_))) => {
                    return close(ws, 1008, "invalid_message", "message binaire refusé").await
                }
            }
        }
    }
    // Client NTRIP minimal (requête v1 : flux brut, sans découpage en morceaux) : lecture et
    // écriture séparées, pour relayer la GGA sans interrompre la lecture.
    let stream = match tokio::time::timeout(
        Duration::from_secs(10),
        tokio::net::TcpStream::connect((host, port)),
    )
    .await
    {
        Ok(Ok(s)) => s,
        _ => return close(ws, 1011, "caster_unavailable", "caster injoignable").await,
    };
    let (rd, mut wr) = stream.into_split();
    let auth = user
        .map(|u| {
            use base64::Engine;
            format!(
                "Authorization: Basic {}\r\n",
                base64::engine::general_purpose::STANDARD.encode(format!("{u}:-"))
            )
        })
        .unwrap_or_default();
    let req = format!(
        "GET /{mount} HTTP/1.0\r\nUser-Agent: {AGENT}\r\n{auth}Accept: */*\r\n\r\n{}",
        first_gga.as_deref().unwrap_or("")
    );
    if wr.write_all(req.as_bytes()).await.is_err() {
        return close(ws, 1011, "caster_unavailable", "caster injoignable").await;
    }
    let mut rd = BufReader::with_capacity(16 * 1024, rd);
    let mut line = String::new();
    let head = tokio::time::timeout(Duration::from_secs(15), rd.read_line(&mut line)).await;
    match head {
        Ok(Ok(n)) if n > 0 => {}
        _ => return close(ws, 1011, "caster_unavailable", "pas de réponse du caster").await,
    }
    let status = line.trim().to_string();
    if status.starts_with("SOURCETABLE") || status.contains(" 404") {
        return close(
            ws,
            4404,
            "mountpoint_unknown",
            "point de montage inconnu ou inactif",
        )
        .await;
    }
    if status.contains(" 401") {
        return close(ws, 4401, "unauthorized", "accès refusé par le caster").await;
    }
    if !status.starts_with("ICY 200") && !status.contains(" 200") {
        return close(ws, 1011, "caster_refused", "réponse inattendue du caster").await;
    }
    if !status.starts_with("ICY") {
        // Réponse HTTP : on consomme les en-têtes.
        loop {
            line.clear();
            match rd.read_line(&mut line).await {
                Ok(n) if n > 0 && line.trim().is_empty() => break,
                Ok(n) if n > 0 => continue,
                _ => return close(ws, 1011, "caster_unavailable", "en-têtes incomplets").await,
            }
        }
    }
    let mut framer = Framer::new();
    let mut buf = vec![0u8; 8192];
    let mut last_gga = Instant::now();
    let mut check = tokio::time::interval(Duration::from_secs(5));
    // Événements du hub (R7) poussés dans la même liaison, en trames texte, pour une session
    // d'appareil : seuls ceux qui surviennent pendant la session (l'historique n'est pas rejoué).
    let mut event_cursor: Option<i64> = None;
    if let Some(dev) = device {
        event_cursor = sqlx::query_scalar::<_, i64>(
            "SELECT COALESCE(max(seq), 0) FROM rover_events WHERE device_id = $1",
        )
        .bind(dev)
        .fetch_one(pool)
        .await
        .ok();
    }
    loop {
        tokio::select! {
            _ = check.tick() => {
                if device.is_some_and(super::rover_devices::device_revoked) {
                    return close(ws, 4401, "token_revoked", "appareil révoqué").await;
                }
                if let (Some(dev), Some(cur)) = (device, event_cursor) {
                    if let Ok(events) = super::rover_events::load_events(pool, dev, cur).await {
                        for e in events {
                            event_cursor = e["seq"].as_i64().or(event_cursor);
                            let text = json!({ "event": e }).to_string();
                            if ws.send(Message::Text(text.into())).await.is_err() {
                                return "rover parti".into();
                            }
                        }
                    }
                }
            }
            r = tokio::time::timeout(IDLE, rd.read(&mut buf)) => {
                let n = match r {
                    Err(_) => return close(ws, 1011, "caster_silent", "aucune donnée du caster depuis 30 s").await,
                    Ok(Ok(0)) | Ok(Err(_)) => return close(ws, 1011, "caster_closed", "le caster a fermé le flux").await,
                    Ok(Ok(n)) => n,
                };
                framer.push(&buf[..n]);
                for f in framer.drain_frames() {
                    if ws.send(Message::Binary(f.raw.into())).await.is_err() {
                        return "rover parti".into();
                    }
                }
            }
            m = ws.recv() => match m {
                None | Some(Err(_)) | Some(Ok(Message::Close(_))) => return "fermé par le rover".into(),
                Some(Ok(Message::Text(t))) => {
                    let Some(g) = accept_gga(&t) else {
                        return close(ws, 1008, "invalid_message", "seules les phrases GGA sont acceptées").await;
                    };
                    // Au plus une GGA par seconde vers le caster (R11) ; les autres sont ignorées.
                    if last_gga.elapsed() >= Duration::from_secs(1) {
                        last_gga = Instant::now();
                        if wr.write_all(g.as_bytes()).await.is_err() {
                            return close(ws, 1011, "caster_closed", "le caster a fermé le flux").await;
                        }
                    }
                }
                Some(Ok(Message::Binary(_))) => {
                    return close(ws, 1008, "invalid_message", "message binaire refusé").await;
                }
                Some(Ok(_)) => {}
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tickets_a_usage_unique() {
        let t = issue_ticket(None).unwrap();
        assert_eq!(consume_ticket(&t), Some(None));
        assert!(
            consume_ticket(&t).is_none(),
            "un ticket ne sert qu'une fois"
        );
        assert!(consume_ticket("inconnu").is_none());
        let t = issue_ticket(Some("DEV".into())).unwrap();
        assert_eq!(consume_ticket(&t), Some(Some("DEV".into())));
    }

    #[test]
    fn gga_acceptee_seulement_avec_somme_de_controle() {
        let g = gnss_codec::nmea::build_gga(45.0, 3.0, 400.0, (12, 0, 0.0));
        assert!(accept_gga(&g).unwrap().ends_with("\r\n"));
        let sans = g.split('*').next().unwrap();
        assert!(accept_gga(sans).is_none());
        assert!(accept_gga("$GPRMC,1*00").is_none());
        assert!(accept_gga("bonjour").is_none());
    }

    #[test]
    fn points_de_montage() {
        assert!(valid_mount("NEAR") && valid_mount("CT01") && valid_mount("SSRA00SIM0"));
        assert!(!valid_mount("") && !valid_mount("a/b") && !valid_mount("a b"));
    }
}
