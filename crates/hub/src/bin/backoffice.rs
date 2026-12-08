//! Back-office : API REST + WebSocket, collecte des sessions, configuration du caster, alertes.
// Hors essais, pas d'`unwrap()` : une donnée inattendue devient une erreur, pas une panique.
#![cfg_attr(not(test), deny(clippy::unwrap_used))]

use rtkc_hub::{alerts, api, config, db, mapi::Mapi, poller, state::AppState, vpn};
use std::sync::Arc;

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    let _storage_leases = rtkc_hub::storage_lease::ProducerLeases::from_environment()?;
    config::init_tracing();
    let cfg = Arc::new(config::Config::from_env()?);
    let pool = db::connect(&cfg.database_url, 10).await?;
    rtkc_hub::reports::spawn_writer(pool.clone(), "backoffice");
    db::migrate(&pool).await?;
    db::bootstrap(&pool, &cfg).await?;
    let mapi = Mapi::new(
        &cfg.caster_host,
        cfg.caster_adm_port,
        &cfg.mapi_user,
        &cfg.mapi_password,
    )?;
    let (events, _) = tokio::sync::broadcast::channel::<String>(256);
    let state = AppState {
        pool: pool.clone(),
        cfg: cfg.clone(),
        mapi,
        vpn: vpn::VpnConfig::from_env(),
        events: events.clone(),
        vbs_refresh: Arc::new(std::sync::atomic::AtomicBool::new(false)),
    };
    if state.vpn.enabled {
        if let Err(e) = vpn::write_peers(&state.pool, &state.vpn).await {
            tracing::warn!("liste des pairs WireGuard : {e:#}");
        }
    }

    // Première génération de la configuration du caster (le caster peut démarrer après nous).
    if let Err(e) = rtkc_hub::castercfg::sync(&state.pool, &state.cfg, &state.mapi).await {
        tracing::warn!("configuration initiale du caster différée : {e:#}");
    }

    // Relais des événements PostgreSQL (QC, relais) vers les WebSocket.
    let url = cfg.database_url.clone();
    let tx = events.clone();
    tokio::spawn(async move {
        loop {
            match sqlx::postgres::PgListener::connect(&url).await {
                Ok(mut l) => {
                    if l.listen(alerts::CHANNEL).await.is_ok() {
                        while let Ok(n) = l.recv().await {
                            let _ = tx.send(n.payload().to_string());
                        }
                    }
                }
                Err(e) => tracing::warn!("écoute des événements : {e}"),
            }
            tokio::time::sleep(std::time::Duration::from_secs(5)).await;
        }
    });

    api::pairing::spawn_expiry(pool.clone());
    poller::spawn_all(state.clone());
    rtkc_hub::vbs::spawn_coverage(state.clone());
    rtkc_hub::api::rover_events::spawn(state.clone());
    // Frontal public (R12) : certificat servi sur 443 surveillé (échéance, certificat provisoire).
    rtkc_hub::frontal::spawn(state.pool.clone());

    let app = api::router(state);
    // HTTPS de l'API des stations (document 13) : AC du hub, certificat renouvelé automatiquement.
    // Refus de l'AC (état partiel, clé non concordante…) : le HTTPS ne démarre pas, le reste du hub
    // oui ; jamais d'AC régénérée en silence.
    let tls_material = match cfg.tls_bind.as_ref() {
        Some(_) => match rtkc_hub::tls::ensure(&cfg.tls_dir, &cfg.tls_sans) {
            Ok(m) => Some(m),
            Err(e) => {
                tracing::error!("{e:#}");
                None
            }
        },
        None => None,
    };
    if let (Some(tls_bind), Some(m)) = (cfg.tls_bind.clone(), tls_material) {
        let _ = rustls::crypto::ring::default_provider().install_default();
        let rc = axum_server::tls_rustls::RustlsConfig::from_pem(
            m.server_cert_pem.clone().into_bytes(),
            m.server_key_pem.clone().into_bytes(),
        )
        .await?;
        let addr: std::net::SocketAddr = tls_bind.parse()?;
        tracing::info!(
            "HTTPS des stations sur {addr} ({}), empreinte SHA-256 de l'AC {}",
            m.meta.sans.join(", "),
            m.ca_fingerprint_sha256
        );
        let (dir, sans, reload) = (cfg.tls_dir.clone(), cfg.tls_sans.clone(), rc.clone());
        tokio::spawn(async move {
            loop {
                tokio::time::sleep(std::time::Duration::from_secs(6 * 3600)).await;
                match rtkc_hub::tls::ensure(&dir, &sans) {
                    Ok(m) if m.renewed => {
                        match reload
                            .reload_from_pem(
                                m.server_cert_pem.into_bytes(),
                                m.server_key_pem.into_bytes(),
                            )
                            .await
                        {
                            Ok(()) => tracing::info!("certificat serveur renouvelé et rechargé"),
                            Err(e) => tracing::warn!("rechargement du certificat : {e}"),
                        }
                    }
                    Ok(_) => {}
                    Err(e) => tracing::warn!("renouvellement du certificat : {e:#}"),
                }
            }
        });
        let tls_app = app
            .clone()
            .layer(axum::Extension(api::station::Transport::Tls));
        tokio::spawn(async move {
            if let Err(e) = axum_server::bind_rustls(addr, rc)
                .serve(tls_app.into_make_service_with_connect_info::<std::net::SocketAddr>())
                .await
            {
                tracing::error!("HTTPS des stations : {e}");
            }
        });
    }
    let app = app.layer(axum::Extension(api::station::Transport::Plain));
    let listener = tokio::net::TcpListener::bind(&cfg.bind).await?;
    tracing::info!("back-office à l'écoute sur {}", cfg.bind);
    if cfg.auth_off {
        tracing::warn!(
            "HUB_AUTH=off : MODE SANS CONNEXION (choix explicite) ; administrateur sans mot de passe pour le réseau local déclaré {:?}, jamais le tunnel WireGuard ni Docker. Réservé à un réseau de test isolé : retirer HUB_AUTH=off pour revenir aux comptes.",
            cfg.admin_nets.allow
        );
    }
    let published: Vec<String> = std::env::var("HUB_PUBLISHED_ADMIN")
        .unwrap_or_default()
        .split(',')
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .collect();
    for (key, msg) in rtkc_hub::securite::verifier_demarrage(cfg.auth_off, &published) {
        tracing::warn!("{msg}");
        rtkc_hub::securite::alerte(
            &pool,
            &cfg,
            &key,
            rtkc_hub::alerts::Level::Critical,
            &msg,
        )
        .await;
    }
    axum::serve(
        listener,
        app.into_make_service_with_connect_info::<std::net::SocketAddr>(),
    )
    .with_graceful_shutdown(shutdown())
    .await?;
    Ok(())
}

async fn shutdown() {
    let ctrl_c = async {
        let _ = tokio::signal::ctrl_c().await;
    };
    #[cfg(unix)]
    let term = async {
        if let Ok(mut s) = tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())
        {
            s.recv().await;
        }
    };
    #[cfg(not(unix))]
    let term = std::future::pending::<()>();
    tokio::select! { _ = ctrl_c => {}, _ = term => {} }
    tracing::info!("arrêt demandé");
}
