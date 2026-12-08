//! API HTTP du back-office (`/api/v1`), WebSocket temps réel, sonde et métriques, front statique.

pub mod agent;
mod bases;
mod branding;
mod core;
pub mod decipede;
mod dns_credentials;
mod engine;
mod failover;
mod help;
mod host;
mod invitations;
mod mfa;
mod ops;
pub mod pairing;
pub mod pairing_auto;
pub mod password;
mod privacy;
mod public_casters;
pub(crate) mod receivers;
mod reports;
mod resources;
mod rinex_portal;
mod rover;
pub mod rover_apps;
pub mod rover_devices;
pub mod rover_events;
pub mod rover_ppk;
pub mod rover_rinex;
mod rover_ws;
mod rovers;
mod search;
pub mod station;
mod storage;
mod survey;
pub mod updates;
mod vbs;

use crate::state::AppState;
use axum::routing::{delete, get, patch, post};
use axum::Router;
use tower_http::limit::RequestBodyLimitLayer;
use tower_http::trace::TraceLayer;

/// Route inconnue sous `/api/v1` : erreur JSON du document 5, jamais une page vide.
async fn json_not_found() -> axum::response::Response {
    use axum::response::IntoResponse;
    station::StationError::new(
        axum::http::StatusCode::NOT_FOUND,
        "not_found",
        "route inconnue",
    )
    .into_response()
}

async fn json_method_not_allowed() -> axum::response::Response {
    use axum::response::IntoResponse;
    station::StationError::new(
        axum::http::StatusCode::METHOD_NOT_ALLOWED,
        "method_not_allowed",
        "méthode non permise sur cette route",
    )
    .into_response()
}

/// Routes de l'API des rovers : niveau public (R3, R4, R5), appareils (R2, R6), quotas (R11).
fn rover_routes() -> Router<AppState> {
    Router::new()
        .route("/rover/bases", get(rover::bases))
        .route("/rover/bases/{mp}", get(rover::base_one))
        .route(
            "/rover/advice",
            get(rover::advice_get).post(rover::advice_post),
        )
        .route("/rover/ws-ticket", post(rover_ws::ws_ticket))
        .route("/rover/ntrip/{mount}", get(rover_ws::ws_ntrip))
        .route(
            "/rover/devices",
            get(rover_devices::list).post(rover_devices::create),
        )
        .route("/rover/devices/{id}", delete(rover_devices::revoke))
        .route("/rover/devices/{id}/erase", post(rover_devices::erase))
        .route("/rover/session", get(rover_devices::session))
        .route("/rover/events", get(rover_events::events))
        .route("/rover/ppk/{job}", get(rover_ppk::status))
        .route("/rover/ppk/{job}/positions.csv", get(rover_ppk::positions))
        .route("/rover/rinex", post(rover_rinex::create))
        .route("/rover/rinex/{job}", get(rover_rinex::status))
        .route("/rover/rinex/{job}/files", get(rover_rinex::files))
        .route(
            "/rover/rinex/{job}/files/{name}",
            get(rover_rinex::download),
        )
        .route_layer(axum::middleware::from_fn(rover_devices::rate_limit))
}

fn pairing_routes() -> Router<AppState> {
    let stations = Router::new()
        .route("/station-enrollment/{id}", post(invitations::claim))
        .route(
            "/station-enrollment/{id}/confirm",
            post(invitations::confirm),
        )
        .route("/pairing", post(pairing::open))
        .route("/pairing/{id}", get(pairing::poll))
        .route("/pairing/{id}/reveal", post(pairing::reveal))
        .route("/pairing/{id}/confirm", post(pairing::confirm))
        .route("/pairing/{id}/withdraw", post(pairing::cancel))
        .route_layer(axum::middleware::from_fn(pairing::tls_only));
    stations
        .merge(
            Router::new()
                .route("/pairing", get(pairing::list))
                .route("/pairing/{id}/accept", post(pairing::accept))
                .route("/pairing/{id}/refuse", post(pairing::refuse))
                .route("/pairing/{id}/cancel", post(pairing_auto::cancel))
                .route(
                    "/pairing/auto",
                    get(pairing_auto::get_policy).put(pairing_auto::put_policy),
                ),
        )
        .layer(RequestBodyLimitLayer::new(16 * 1024))
}

/// Garde du navigateur (audit extérieur F-02) : `Host` attendu (contre la réassociation DNS) et,
/// pour toute écriture ou ouverture de WebSocket, `Origin` du hub ou déclarée. Une requête de
/// l'API des rovers qui porte son propre jeton (`Authorization`) n'est pas concernée par
/// l'origine : elle n'utilise aucun droit implicite (sauf en mode sans connexion).
async fn garde_navigateur(
    axum::extract::State(st): axum::extract::State<AppState>,
    req: axum::extract::Request,
    next: axum::middleware::Next,
) -> axum::response::Response {
    use axum::response::IntoResponse;
    let refuse = |code: &'static str, msg: String| {
        station::StationError::new(axum::http::StatusCode::FORBIDDEN, code, msg).into_response()
    };
    let h = req.headers();
    if let Some(host) = h
        .get(axum::http::header::HOST)
        .and_then(|v| v.to_str().ok())
    {
        if !crate::garde::host_allowed(host, &st.cfg.allowed_hosts) {
            tracing::warn!(
                "requête refusée : nom d'hôte « {} » inattendu (à déclarer dans HUB_ALLOWED_HOSTS s'il est à vous)",
                crate::garde::host_name(host)
            );
            return refuse(
                "host_refused",
                "nom d'hôte inattendu : à déclarer dans HUB_ALLOWED_HOSTS s'il désigne bien ce hub"
                    .into(),
            );
        }
    }
    if crate::garde::is_write(req.method(), h) {
        let own_token = !st.cfg.auth_off
            && req.uri().path().starts_with("/api/v1/rover/")
            && h.contains_key(axum::http::header::AUTHORIZATION);
        if !own_token {
            if let Err(code) = crate::garde::origin_allowed(h, &st.cfg.allowed_origins) {
                return refuse(
                    code,
                    "écriture refusée : page d'un autre site (origine à déclarer dans HUB_ALLOWED_ORIGINS si elle est à vous)".into(),
                );
            }
        }
    }
    // CORS : seulement l'API publique des rovers (applications tierces), sans cookie ni droit
    // implicite, et jamais en mode sans connexion (F-02).
    let cors = !st.cfg.auth_off
        && req.uri().path().starts_with("/api/v1/rover/")
        && req.headers().contains_key("origin");
    if cors && req.method() == axum::http::Method::OPTIONS {
        return (
            axum::http::StatusCode::NO_CONTENT,
            [
                ("access-control-allow-origin", "*"),
                ("access-control-allow-methods", "GET, POST, DELETE"),
                (
                    "access-control-allow-headers",
                    "authorization, content-type",
                ),
                ("access-control-max-age", "600"),
            ],
        )
            .into_response();
    }
    let mut resp = next.run(req).await;
    if cors {
        resp.headers_mut().insert(
            "access-control-allow-origin",
            axum::http::HeaderValue::from_static("*"),
        );
    }
    resp
}

pub fn router(state: AppState) -> Router {
    // Connexion des comptes : refusée par l'HTTPS des stations hors tunnel (HUB_TLS_ADMIN=vpn).
    let auth_routes = Router::new()
        .route("/auth/login", post(core::login))
        .route(
            "/auth/forgot",
            get(password::options).post(password::forgot),
        )
        .route("/auth/reset", post(password::reset))
        .route("/auth/logout", post(core::logout))
        .route("/auth/totp", get(mfa::status))
        .route("/auth/totp/setup", post(mfa::setup))
        .route("/auth/totp/enable", post(mfa::enable))
        .route("/auth/totp/disable", post(mfa::disable))
        .route("/auth/totp/recovery", post(mfa::recovery))
        .route("/users/{id}/totp/reset", post(mfa::admin_reset))
        .route_layer(axum::middleware::from_fn_with_state(
            state.clone(),
            crate::auth::tls_admin_guard,
        ));
    let api = Router::new()
        // Public
        .merge(auth_routes)
        .merge(pairing_routes())
        .route("/register", post(bases::register))
        .route("/ingest/telemetry", post(bases::telemetry))
        // API des stations v1 (jeton de station, lecture seule)
        .route("/meta", get(station::meta))
        // Sous-titre de l'en-tête : lu sans connexion (page de connexion), changé par l'administrateur.
        .route("/branding", get(branding::get).put(branding::put))
        // Rapports d'erreur (document 15) : envoi par les stations, rovers et applications ;
        // consultation, suivi et export par les opérateurs.
        .route("/reports", get(reports::list).post(reports::post))
        .route("/reports/export", get(reports::export))
        .route("/reports/{fingerprint}", patch(reports::set_status))
        // API des rovers (docs/contrat-api-rover), avec ses quotas (R11).
        .merge(rover_routes())
        // Stations Decipede (contrat 16) : jeton de réseau dans le chemin, identifiant matériel en `b`.
        .route(
            "/decipede/network",
            get(decipede::network_get).post(decipede::network_create),
        )
        .route("/decipede/seen", get(decipede::seen_list))
        .route("/decipede/seen/{id}", delete(decipede::seen_delete))
        .route("/decipede/{token}/config.json", get(decipede::config))
        .route("/decipede/{token}/telemetry", post(decipede::telemetry))
        .route(
            "/decipede/{token}/firmware.json",
            get(decipede::firmware_manifest),
        )
        .route(
            "/decipede/{token}/firmware/{name}",
            get(decipede::firmware_file),
        )
        // Mises à jour des stations (contrat 17).
        .route("/updates/releases", get(updates::release_list))
        .route("/updates/releases/{id}", delete(updates::release_delete))
        .route(
            "/updates/releases/{id}/signed.json",
            get(updates::release_signed),
        )
        .route(
            "/updates/releases/{id}/binary",
            get(updates::release_binary),
        )
        .route("/updates/signing-key/rotate", post(updates::rotate_key))
        .route(
            "/updates/rollouts",
            get(updates::rollout_list).post(updates::rollout_create),
        )
        .route("/updates/rollouts/{id}", get(updates::rollout_get))
        .route(
            "/updates/rollouts/{id}/cancel",
            post(updates::rollout_cancel),
        )
        .route(
            "/updates/rollouts/{id}/resume",
            post(updates::rollout_resume),
        )
        .route("/updates/fleet", get(updates::fleet))
        .route("/receivers/firmwares", get(receivers::firmware_list))
        .route(
            "/receivers/firmwares/{id}",
            delete(receivers::firmware_delete),
        )
        .route(
            "/receivers/updates",
            get(receivers::order_list).post(receivers::order_create),
        )
        .route(
            "/receivers/updates/{id}/cancel",
            post(receivers::order_cancel),
        )
        .route("/station/receiver-update", get(receivers::station_order))
        .route(
            "/station/receiver-update/{id}/file",
            get(receivers::station_file),
        )
        .route(
            "/station/receiver-update/{id}/report",
            post(receivers::station_report),
        )
        .route("/station/update", get(updates::station_update))
        .route("/station/update/{id}/binary", get(updates::station_binary))
        .route("/station/update/{id}/report", post(updates::station_report))
        .route("/station/status", get(station::status))
        .route("/station/generations", get(station::generations))
        .route("/station/position-check", get(station::position_check))
        .route(
            "/station/position-check/history",
            get(station::position_history),
        )
        .route("/station/stream-advice", get(station::stream_advice))
        .route("/station/fleet-context", get(station::fleet_context))
        .route("/station/events", get(station::events))
        .route(
            "/station/metadata",
            get(station::metadata).put(station::metadata_put),
        )
        .route("/station/telemetry", post(station::telemetry))
        .route("/station/reference-change", post(station::reference_change))
        .route("/station/operations/{key}", get(station::operation))
        .route(
            "/bases/{mp}/station-tokens",
            get(station::list_tokens).post(station::issue_token),
        )
        .route("/station-tokens/{id}", delete(station::revoke_token))
        .route("/station-tokens/{id}/rotate", post(station::rotate_token))
        .route(
            "/station-invitations",
            get(invitations::list).post(invitations::create),
        )
        .route("/station-invitations/{id}", delete(invitations::revoke))
        .route(
            "/public-casters",
            get(public_casters::list).post(public_casters::create),
        )
        .route("/public-casters/{id}/actions", post(public_casters::action))
        .route(
            "/public-casters/{id}/readiness",
            get(public_casters::readiness),
        )
        .route(
            "/public-casters/{id}/dns-access",
            post(public_casters::dns_access),
        )
        .route(
            "/dns-credentials",
            get(dns_credentials::list).post(dns_credentials::create),
        )
        .route(
            "/dns-credentials/{id}/remove",
            post(dns_credentials::remove),
        )
        .route("/dns-credentials/{id}/check", post(dns_credentials::check))
        .route("/bases/{mp}/public-casters", get(public_casters::for_base))
        .route(
            "/public-casters/{id}/members",
            get(public_casters::list_members).post(public_casters::members),
        )
        .route("/station-ca", get(station::station_ca))
        .route(
            "/bases/{mp}/station-message",
            post(station::operator_message),
        )
        // Session
        .route("/me", get(core::me))
        .route("/me/password", post(core::change_password))
        .route("/me/sessions", get(core::my_sessions))
        .route("/me/sessions/revoke-all", post(core::close_all_sessions))
        .route("/me/sessions/{id}", delete(core::close_session))
        .route(
            "/me/channels",
            get(core::my_channels).patch(core::set_my_channels),
        )
        .route("/host", get(host::get))
        .route("/host/resources", get(resources::get).post(resources::save))
        .route("/host/resources/apply", post(resources::apply))
        .route("/host/resources/reconcile", post(resources::reconcile))
        .route("/host/storage", post(storage::action))
        .route("/host/redundancy", get(host::redundancy))
        .route(
            "/host/redundancy/control",
            get(failover::status).post(failover::action),
        )
        .route("/host/history", get(host::history))
        .route("/host/report", post(host::report))
        .route("/host/security-event", post(host::security_event))
        .route(
            "/host/request",
            post(host::request).delete(host::cancel_request),
        )
        .route("/watch", get(engine::watch_get).patch(engine::watch_patch))
        .route("/network", get(engine::network))
        .route("/network/adopt", post(engine::network_adopt))
        .route("/watch/bases", get(engine::watch_bases))
        .route("/users", get(core::list_users).post(core::create_user))
        .route(
            "/users/{id}",
            patch(core::update_user).delete(core::delete_user),
        )
        .route("/overview", get(core::overview))
        .route("/caster/status", get(core::caster_status))
        .route("/caster/reload", post(core::caster_reload))
        .route("/ws", get(core::ws))
        // Bases et bancs
        .route("/bases", get(bases::list).post(bases::create))
        .route("/monitoring", get(bases::monitoring))
        .route(
            "/bases/{mp}/surveys",
            get(survey::list).post(survey::create),
        )
        .route("/surveys/{id}/cancel", post(survey::cancel))
        .route("/surveys/{id}/adopt", post(survey::adopt))
        .route("/antex/antennas", get(survey::antennas))
        .route("/bases/bulk", post(bases::bulk))
        .route(
            "/bases/{mp}",
            get(bases::get_one)
                .patch(bases::update)
                .delete(bases::archive),
        )
        .route("/bases/{mp}/state", post(bases::set_state))
        // Document 3 : santé d'un flux pour les comptes humains.
        .route("/streams/{mp}/health", get(station::stream_health))
        // R7 : message de l'opérateur aux rovers.
        .route("/rover-messages", post(rover_events::operator_message))
        // Moteur de recherche du back-office.
        .route("/search", get(search::search))
        // Comptes IA : propositions validées par un opérateur.
        .route("/agents", get(agent::list).post(agent::create))
        .route("/agents/{id}", delete(agent::revoke))
        .route("/agent/brief", get(agent::brief))
        .route("/fleet/agents", get(agent::fleet_agents))
        .route(
            "/agent/proposals",
            get(agent::proposals).post(agent::propose),
        )
        .route("/agent/proposals/{id}/approve", post(agent::approve))
        .route("/agent/proposals/{id}/reject", post(agent::reject))
        // « Demander à l’assistant IA » : escalade dans un budget, journalisée.
        .route(
            "/ai/budget",
            get(agent::ai_budget).patch(agent::ai_set_budget),
        )
        .route("/ai/ask", post(agent::ai_ask))
        .route("/ai/requests", get(agent::ai_requests))
        // R2 : applications de flotte (jetons ra1).
        .route(
            "/rover-apps",
            get(rover_apps::list).post(rover_apps::create),
        )
        .route("/rover-apps/{id}", delete(rover_apps::revoke))
        .route(
            "/bases/{mp}/credentials",
            post(bases::regenerate_credentials),
        )
        .route("/bases/{mp}/qc", get(bases::qc_series))
        .route("/bases/{mp}/sky", get(bases::sky))
        .route("/bases/{mp}/rinex", get(rinex_portal::get))
        .route("/bases/{mp}/rtk", get(bases::rtk_series))
        .route("/bases/{mp}/hybrid", get(bases::hybrid_series))
        .route("/bases/{mp}/network", get(bases::network_series))
        .route("/stats/rtcm", get(ops::stats_rtcm))
        .route("/bases/{mp}/positions", get(bases::positions))
        .route("/bases/{mp}/receiver", get(receivers::base_receiver))
        .route(
            "/bases/{mp}/vpn",
            post(bases::vpn_create).delete(bases::vpn_delete),
        )
        .route("/vpn", get(bases::vpn_list))
        .route(
            "/benches",
            get(bases::list_benches).post(bases::create_bench),
        )
        .route("/benches/{name}", get(bases::get_bench))
        // Exploitation
        .route("/sessions", get(ops::sessions))
        .route("/sessions/{caster_id}", delete(ops::drop_session))
        .route("/rovers", get(rovers::list))
        .route("/rovers/map", get(ops::rovers_map))
        .route("/rovers/stats", get(rovers::stats))
        .route("/rovers/{id}", get(rovers::get_one))
        .route("/rovers/{id}/drop", post(rovers::drop_rover))
        .route("/moderation/flags", get(rovers::flags))
        .route("/moderation/flags/summary", get(rovers::flags_summary))
        .route("/moderation/flags/{id}/ack", post(rovers::ack_flag))
        .route(
            "/moderation/blocks",
            get(rovers::list_blocks).post(rovers::create_block),
        )
        .route("/moderation/blocks/{id}", delete(rovers::lift_block))
        .route("/moderation/journal", get(rovers::journal))
        // VBS (station virtuelle)
        .route("/vbs", get(vbs::status))
        .route("/vbs/bases", get(vbs::bases))
        .route(
            "/vbs/coordinates",
            get(vbs::list_coordinates).put(vbs::import_coordinates),
        )
        .route("/vbs/coordinates/{mp}", delete(vbs::delete_coordinates))
        .route("/vbs/reload", post(vbs::reload))
        .route("/vbs/decide", get(vbs::decide))
        .route("/vbs/coverage", get(vbs::coverage))
        .route("/vbs/coverage/refresh", post(vbs::coverage_refresh))
        .route("/vbs/probes", get(vbs::probes).post(vbs::create_probe))
        .route(
            "/vbs/probes/{id}",
            patch(vbs::update_probe).delete(vbs::delete_probe),
        )
        .route("/vbs/rovers", get(vbs::rovers))
        .route("/vbs/stats", get(vbs::stats))
        // Rovers de contrôle : le service tel que le reçoit un client (chemin public).
        .merge(crate::service_probe_api::routes())
        // Moteur GNSS : PPP sur les bases, combinaison SSR
        .route(
            "/ppp",
            get(engine::ppp_status).patch(engine::ppp_update_settings),
        )
        .route("/ppp/bases/{mp}", get(engine::ppp_base))
        .route("/ppp/bases/{mp}/history", get(engine::ppp_history))
        .route("/ppp/bases/{mp}/adopt", post(engine::ppp_adopt))
        .route(
            "/ssr",
            get(engine::ssr_status).patch(engine::ssr_update_config),
        )
        .route("/ssr/sources", post(engine::ssr_create_source))
        .route("/ssr/sourcetable", post(engine::ssr_sourcetable))
        .route(
            "/ssr/sources/{id}",
            patch(engine::ssr_update_source).delete(engine::ssr_delete_source),
        )
        .route("/stats/network", get(ops::stats_network))
        .route("/stats/bases/{mp}", get(ops::stats_base))
        .route("/stats/export.csv", get(ops::stats_export))
        .route("/alerts", get(ops::alerts))
        .route("/alerts/{id}/ack", post(ops::ack_alert))
        .route(
            "/transforms",
            get(ops::list_transforms).post(ops::create_transform),
        )
        .route(
            "/transforms/{id}",
            patch(ops::update_transform).delete(ops::delete_transform),
        )
        .route("/rtcm/inspect/{mp}", get(ops::inspect));

    Router::new()
        .nest(
            "/api/v1",
            api.fallback(json_not_found)
                .method_not_allowed_fallback(json_method_not_allowed),
        )
        .route("/health", get(core::health))
        .route("/.well-known/rtkc-hub", get(core::well_known))
        .route("/metrics", get(core::metrics))
        .route("/", get(core::index))
        .route("/rover", get(core::rover_page))
        .route("/rover-app.js", get(core::rover_app))
        .route("/rover-links.js", get(core::rover_links))
        .route("/rover.webmanifest", get(core::rover_manifest))
        .route("/rover-icon.svg", get(core::rover_icon))
        .route("/rover-sw.js", get(core::rover_sw))
        .route("/i18n/{name}", get(core::i18n))
        .route("/charte.css", get(core::charte))
        .route("/vendor/leaflet/{*name}", get(core::vendor_leaflet))
        .route("/aide", get(help::aide))
        .route("/help", get(help::help))
        .route("/vie-privee", get(privacy::page))
        .layer(RequestBodyLimitLayer::new(256 * 1024))
        // Dépôt d'un journal de rover pour le PPK : seule route à corps volumineux, avec sa
        // propre limite et le quota des rovers.
        .route(
            "/api/v1/rover/ppk",
            post(rover_ppk::create)
                .route_layer(axum::middleware::from_fn(rover_devices::rate_limit))
                .route_layer(axum::extract::DefaultBodyLimit::max(rover_ppk::MAX_ROVER_BYTES + 4096))
                .layer(RequestBodyLimitLayer::new(rover_ppk::MAX_ROVER_BYTES + 4096)),
        )
        // Publication d'une version de la Station (contrat 17) : binaire en corps.
        .route(
            "/api/v1/updates/releases/upload",
            post(updates::release_create)
                .route_layer(axum::extract::DefaultBodyLimit::max(updates::MAX_RELEASE_BYTES + 4096))
                .layer(RequestBodyLimitLayer::new(updates::MAX_RELEASE_BYTES + 4096)),
        )
        // Dépôt d'un firmware de récepteur (contrat 18) : fichier en corps.
        .route(
            "/api/v1/receivers/firmwares/upload",
            post(receivers::firmware_upload)
                .route_layer(axum::extract::DefaultBodyLimit::max(receivers::MAX_FIRMWARE_BYTES + 4096))
                .layer(RequestBodyLimitLayer::new(receivers::MAX_FIRMWARE_BYTES + 4096)),
        )
        // Host attendu et Origin du hub pour toute écriture (F-02) ; en-têtes du navigateur.
        .layer(axum::middleware::from_fn_with_state(
            state.clone(),
            garde_navigateur,
        ))
        // Trace sans les paramètres de requête : une position de rover (R10) ou tout autre
        // paramètre ne finit jamais dans un journal, même en niveau debug.
        .layer(TraceLayer::new_for_http().make_span_with(|req: &axum::http::Request<_>| {
            tracing::debug_span!("requête", method = %req.method(), path = %req.uri().path())
        }))
        .with_state(state)
}
