// Inclus dans le module `cli` de leve.rs (copie de bin/gnss_ppp.rs) : ses fonctions privées
// (follow, ssr_reader, rtk_follow, StreamHub…) sont appelées sans changement. Seuls les corps des
// boucles de `live` et de `rtk_supervisor` (un tour de 15 s) sont recopiés ici, mot pour mot,
// `continue` devenu `return`, variables locales devenues champs de `Live`.

/// État des boucles de `live` et de `rtk_supervisor`, gardé d'une commande à l'autre.
pub(crate) struct Live {
    pool: PgPool,
    cfg: Arc<Config>,
    antex: Arc<Option<Antex>>,
    tasks: HashMap<String, (Target, SharedRef, JoinHandle<()>)>,
    ssr_task: Option<(String, Arc<SharedSsr>, JoinHandle<()>)>,
    current: Option<PppSettings>,
    hub: Arc<StreamHub>,
    rtasks: HashMap<(String, String), (SharedTarget, JoinHandle<()>)>,
    n_tick: u64,
}

impl Live {
    pub(crate) fn new(pool: PgPool, cfg: Arc<Config>) -> Self {
        Live {
            pool,
            cfg,
            antex: Arc::new(ppp::load_antex()),
            tasks: HashMap::new(),
            ssr_task: None,
            current: None,
            hub: Arc::new(StreamHub::default()),
            rtasks: HashMap::new(),
            n_tick: 0,
        }
    }

    pub(crate) fn pool(&self) -> PgPool {
        self.pool.clone()
    }
}

/// Toutes les tâches arrêtées.
pub(crate) fn arreter(b: &mut Live) {
    for (_, (_, _, h)) in b.tasks.drain() {
        h.abort();
    }
    if let Some((_, _, h)) = b.ssr_task.take() {
        h.abort();
    }
    for (_, (_, h)) in b.rtasks.drain() {
        h.abort();
    }
    for (_, s) in b.hub.streams.recover().drain() {
        s.task.abort();
    }
}

/// Couplage RTK + PPP oublié pour ces bases (fin d'un scénario).
pub(crate) fn oublier_hybride(noms: &[String]) {
    for n in noms {
        HYBRID.reset(n);
    }
}

/// Un tour de la boucle de `live`.
pub(crate) async fn pas_ppp(b: &mut Live) {
    let Live {
        pool,
        cfg,
        antex,
        tasks,
        ssr_task,
        current,
        ..
    } = b;
    let pool = &*pool;
    let settings = match ppp::settings(pool).await {
        Ok(s) => s,
        Err(e) => {
            tracing::warn!("réglages PPP : {e}");
            return;
        }
    };
    let settings_changed = current.as_ref().is_none_or(|c| {
        c.ssr_mountpoint != settings.ssr_mountpoint
            || c.interval_s != settings.interval_s
            || c.ar != settings.ar
            || c.log_interval_s != settings.log_interval_s
            || c.offset_warn_m != settings.offset_warn_m
            || c.atmo != settings.atmo
            || c.iono_constraint != settings.iono_constraint
    });
    if settings_changed {
        tracing::info!(
            "PPP : corrections SSR sur {}, cadence {} s, AR {}",
            settings.ssr_mountpoint,
            settings.interval_s,
            settings.ar
        );
        for (_, (_, _, h)) in tasks.drain() {
            h.abort();
        }
        if let Some((_, _, h)) = ssr_task.take() {
            h.abort();
        }
        *current = Some(settings.clone());
    }
    let wanted: HashMap<String, Target> = match ppp::targets(pool).await {
        Ok(v) => v.into_iter().map(|t| (t.mountpoint.clone(), t)).collect(),
        Err(e) => {
            tracing::warn!("liste des bases PPP : {e}");
            return;
        }
    };
    // Lecteur SSR : seulement s'il y a des bases à suivre.
    if wanted.is_empty() {
        if let Some((_, _, h)) = ssr_task.take() {
            h.abort();
        }
    } else if ssr_task.is_none() {
        let shared = Arc::new(SharedSsr {
            store: RwLock::new(SsrStore::default()),
            last_rx_ms: std::sync::atomic::AtomicI64::new(0),
            messages: std::sync::atomic::AtomicU64::new(0),
            mountpoint: settings.ssr_mountpoint.clone(),
        });
        let h = tokio::spawn(ssr_reader(cfg.clone(), shared.clone()));
        *ssr_task = Some((settings.ssr_mountpoint.clone(), shared, h));
    }
    tasks.retain(|mp, (t, r, h)| {
        // Même base (mountpoint, origine) : le filtre continue ; seule la référence est mise à jour.
        let keep = wanted.get(mp).is_some_and(|w| w.origin == t.origin) && !h.is_finished();
        if !keep {
            h.abort();
        } else if let Some(w) = wanted.get(mp) {
            let new_ref = w.reference();
            if *r.read_recover() != new_ref {
                *r.write_recover() = new_ref;
            }
        }
        keep
    });
    // Bases retirées : état effacé.
    let _ = sqlx::query(
        "DELETE FROM base_ppp_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE ppp_enabled)",
    )
    .execute(pool)
    .await;
    let _ = sqlx::query(
        "DELETE FROM base_hybrid_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE ppp_enabled AND rtk_enabled)",
    )
    .execute(pool)
    .await;
    if let Some((_, shared, _)) = &ssr_task {
        for (mp, t) in wanted {
            if tasks.contains_key(&mp) {
                continue;
            }
            tracing::info!("PPP de {mp} ({})", t.origin);
            let r: SharedRef = Arc::new(RwLock::new(t.reference()));
            let h = tokio::spawn(follow(
                pool.clone(),
                cfg.clone(),
                settings.clone(),
                t.clone(),
                r.clone(),
                shared.clone(),
                antex.clone(),
            ));
            tasks.insert(mp, (t, r, h));
        }
    }
}

/// Un tour de `rtk_supervisor`.
pub(crate) async fn pas_rtk(b: &mut Live) {
    use std::collections::HashSet;
    let Live {
        pool,
        cfg,
        antex,
        hub,
        rtasks: tasks,
        n_tick,
        ..
    } = b;
    let pool = &*pool;
    *n_tick += 1;
    let rows = match rtkc_hub::rtk::targets(pool).await {
        Ok(v) => v,
        Err(e) => {
            tracing::warn!("liaisons RTK : {e}");
            return;
        }
    };
    let enabled: HashSet<String> = rows.iter().map(|t| t.mountpoint.clone()).collect();
    let mut wanted: HashMap<(String, String), rtkc_hub::rtk::RtkTarget> = HashMap::new();
    let mut without_ref: Vec<rtkc_hub::rtk::RtkTarget> = Vec::new();
    for t in rows {
        match t.reference.clone() {
            Some(r) => {
                wanted.insert((t.mountpoint.clone(), r), t);
            }
            None => without_ref.push(t),
        }
    }
    // Une base sans voisine éligible garde ses liaisons en cours (référence momentanément
    // muette) tant qu'elle reste à contrôler.
    let has_wanted: HashSet<String> = wanted.keys().map(|k| k.0.clone()).collect();
    tasks.retain(|key, (t, h)| {
        let keep = !h.is_finished()
            && (wanted.contains_key(key)
                || (enabled.contains(&key.0) && !has_wanted.contains(&key.0)));
        if !keep {
            h.abort();
        } else if let Some(w) = wanted.get(key) {
            if *t.read_recover() != *w {
                *t.write_recover() = w.clone();
            }
        }
        keep
    });
    for t in &without_ref {
        if !tasks.keys().any(|k| k.0 == t.mountpoint) {
            rtkc_hub::rtk::set_status(pool, t, "no_reference",
                Some("aucune base voisine avec position de référence et données récentes dans le rayon rtk_max_km")).await;
        }
    }
    for (key, t) in wanted {
        if tasks.contains_key(&key) {
            continue;
        }
        tracing::info!(
            "RTK {} depuis {} ({:.1} km, rang {})",
            key.0,
            key.1,
            t.baseline_km.unwrap_or(0.0),
            t.rank.unwrap_or(0)
        );
        let shared: SharedTarget = Arc::new(RwLock::new(t));
        let h = tokio::spawn(rtk_follow(
            pool.clone(),
            cfg.clone(),
            hub.clone(),
            shared.clone(),
            antex.clone(),
        ));
        tasks.insert(key, (shared, h));
    }
    let keys: Vec<(String, String)> = tasks.keys().cloned().collect();
    rtkc_hub::rtk::prune_links(pool, &keys).await;
    hub.gc();
    if n_tick.is_multiple_of(4) {
        let warn = rtkc_hub::watch::config(pool)
            .await
            .map(|c| c.move_warn_m)
            .unwrap_or(0.05);
        match rtkc_hub::rtk::run_network(pool, warn).await {
            Ok(s) if s.links > 0 => tracing::debug!(
                "réseau : {} stations, {} liaisons, déplacées {:?}, ambiguës {:?}",
                s.stations,
                s.links,
                s.moved,
                s.ambiguous
            ),
            Ok(_) => {}
            Err(e) => tracing::warn!("ajustement réseau : {e:#}"),
        }
    }
}

/// Ce que le banc compare de l'état en mémoire : lecteur SSR (point de montage, messages,
/// satellites), bases suivies en PPP, liaisons RTK, flux partagés qui ont un abonné.
pub(crate) fn vue(b: &Live) -> String {
    let ssr = match &b.ssr_task {
        Some((_, s, _)) => format!(
            "{} {} {}",
            crate::hz(s.mountpoint.as_bytes()),
            s.messages.load(std::sync::atomic::Ordering::Relaxed),
            s.store.read_recover().sats.len()
        ),
        None => "~".into(),
    };
    let mut ppp: Vec<&String> = b.tasks.keys().collect();
    ppp.sort();
    let mut rtk: Vec<String> = b.rtasks.keys().map(|(m, r)| format!("{m}<{r}")).collect();
    rtk.sort();
    let mut fl: Vec<String> = b
        .hub
        .streams
        .recover()
        .iter()
        .filter(|(_, s)| s.tx.receiver_count() > 0)
        .map(|(m, _)| m.clone())
        .collect();
    fl.sort();
    let l = |v: Vec<String>| {
        if v.is_empty() {
            "-".to_string()
        } else {
            v.iter()
                .map(|x| crate::hz(x.as_bytes()))
                .collect::<Vec<_>>()
                .join(",")
        }
    };
    format!(
        "ssr {ssr} # ppp {} # rtk {} # flux {}",
        l(ppp.into_iter().cloned().collect()),
        l(rtk),
        l(fl)
    )
}
