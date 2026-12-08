//! État partagé du back-office.

use crate::config::Config;
use crate::mapi::Mapi;
use sqlx::PgPool;
use std::sync::Arc;
use tokio::sync::broadcast;

#[derive(Clone)]
pub struct AppState {
    pub pool: PgPool,
    pub cfg: Arc<Config>,
    pub mapi: Mapi,
    pub vpn: crate::vpn::VpnConfig,
    /// Événements temps réel diffusés aux clients WebSocket (JSON sérialisé).
    pub events: broadcast::Sender<String>,
    /// Recalcul de la couverture VBS demandé.
    pub vbs_refresh: Arc<std::sync::atomic::AtomicBool>,
}
