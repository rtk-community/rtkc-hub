//! Serveur (matériel, système, réseau, conteneurs) : rapports de l'agent `hub-host`, état,
//! historique, suggestions d'optimisation et demandes d'action exécutées par l'hôte.

use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::{Query, State};
use axum::http::HeaderMap;
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};

/// Local diagnostic projection only. No promotion/rejoin/control route.
pub async fn redundancy(u: AuthUser) -> ApiResult<axum::response::Response> {
    use axum::response::IntoResponse;
    u.require_staff()?;
    let status = tokio::task::spawn_blocking(crate::redundancy::configured_status)
        .await
        .map_err(|_| ApiError::Internal(anyhow::anyhow!("controller report unavailable")))?;
    let mut response = Json(status).into_response();
    response.headers_mut().insert(
        axum::http::header::CACHE_CONTROL,
        axum::http::HeaderValue::from_static("no-store"),
    );
    Ok(response)
}

/// Événement du pare-feu de l'hôte (`deploy/pare-feu`, commande `surveiller`, jeton
/// `X-Host-Token`) : balayage de ports ou port piège essayé. Ouvre une alerte de sécurité (et
/// courriel aux administrateurs si le SMTP est réglé), avec la cause probable et quoi faire.
pub async fn security_event(
    State(st): State<AppState>,
    headers: HeaderMap,
    Body(b): Body<Value>,
) -> ApiResult<Json<Value>> {
    let expected = st
        .cfg
        .host_agent_token
        .as_deref()
        .ok_or(ApiError::Unauthorized)?;
    let given = headers
        .get("x-host-token")
        .and_then(|v| v.to_str().ok())
        .unwrap_or("");
    if given.is_empty() || !constant_eq(given, expected) {
        return Err(ApiError::Unauthorized);
    }
    let text = |k: &str, max: usize| -> String {
        b.get(k)
            .and_then(Value::as_str)
            .unwrap_or("")
            .chars()
            .filter(|c| c.is_ascii_alphanumeric() || ".:-, ".contains(*c))
            .take(max)
            .collect()
    };
    let (kind, src, ports, at) = (
        text("kind", 20),
        text("src", 64),
        text("ports", 200),
        text("at", 40),
    );
    if src.parse::<std::net::IpAddr>().is_err() {
        return Err(ApiError::BadRequest("adresse source illisible".into()));
    }
    let blocked = b.get("blocked").and_then(Value::as_bool).unwrap_or(false);
    let (level, message) = match kind.as_str() {
        "piege" => (
            crate::alerts::Level::Critical,
            format!(
                "Appareil suspect sur le réseau local : {src} a tenté le(s) port(s) piège {ports} ({at}). Aucun service n'y répond ici : seul un balayage ou un logiciel malveillant les essaie. \
Cause probable : un appareil de votre réseau est peut-être compromis, ou un outil d'inventaire. \
Que faire : identifiez l'appareil {src} (liste des appareils de la box), isolez-le ou débranchez-le s'il n'est pas à vous, puis changez les mots de passe qu'il a pu voir."
            ),
        ),
        "balayage" => (
            crate::alerts::Level::Warning,
            format!(
                "Balayage de ports depuis {src} : ports {ports} essayés en peu de temps ({at}){}. \
Cause probable : un robot d'internet qui cherche des services ouverts{}. \
Que faire : rien si l'adresse est inconnue et bloquée ; vérifiez que la box ne redirige que WireGuard (UDP 51820), que l'UPnP est coupé et qu'aucune machine n'est en DMZ.",
                if blocked { " ; adresse bloquée une heure" } else { " ; adresse du réseau local, non bloquée" },
                if blocked { "" } else { ", ou un appareil du réseau local compromis (à identifier)" }
            ),
        ),
        _ => return Err(ApiError::BadRequest("événement inconnu (piege, balayage)".into())),
    };
    let hour = horodate::Horodate::now().format("%Y%m%d%H");
    crate::securite::alerte(
        &st.pool,
        &st.cfg,
        &format!("pare-feu:{kind}:{src}:{hour}"),
        level,
        &message,
    )
    .await;
    Ok(Json(serde_json::json!({ "ok": true })))
}

/// Rapport de l'agent (jeton `X-Host-Token`). Rend la demande d'action en attente, s'il y en a une.
pub async fn report(
    State(st): State<AppState>,
    headers: HeaderMap,
    Body(b): Body<Value>,
) -> ApiResult<Json<Value>> {
    let expected = st
        .cfg
        .host_agent_token
        .as_deref()
        .ok_or(ApiError::Unauthorized)?;
    let given = headers
        .get("x-host-token")
        .and_then(|v| v.to_str().ok())
        .unwrap_or("");
    if given.is_empty() || !constant_eq(given, expected) {
        return Err(ApiError::Unauthorized);
    }
    let f = |k: &str| b.get(k).and_then(Value::as_f64);
    sqlx::query(
        "INSERT INTO host_metrics (cpu_pct, load_1, temp_c, mem_used_pct, swap_used_pct, disk_used_pct, net_rx_bps, net_tx_bps, throttled, data)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10)",
    )
    .bind(f("cpu_pct"))
    .bind(f("load_1"))
    .bind(f("temp_c"))
    .bind(f("mem_used_pct"))
    .bind(f("swap_used_pct"))
    .bind(f("disk_used_pct"))
    .bind(f("net_rx_bps"))
    .bind(f("net_tx_bps"))
    .bind(b.get("throttled").and_then(Value::as_bool))
    .bind(b.get("data").cloned().unwrap_or(json!({})))
    .execute(&st.pool)
    .await?;
    if let Some(inv) = b.get("inventory").filter(|v| v.is_object()) {
        sqlx::query("UPDATE host_state SET inventory = $1, updated_at = now() WHERE id = 1")
            .bind(inv)
            .execute(&st.pool)
            .await?;
    }
    if let Some(up) = b
        .get("updates")
        .filter(|v| v.as_object().is_some_and(|o| !o.is_empty()))
    {
        sqlx::query("UPDATE host_state SET updates = $1 WHERE id = 1")
            .bind(up)
            .execute(&st.pool)
            .await?;
    }
    if let Some(la) = b.get("last_action").filter(|v| v.is_object()) {
        // Résultat d'une action : la demande correspondante est close.
        sqlx::query(
            "UPDATE host_state SET last_action = $1,
               request = CASE WHEN request = $1->>'action' AND requested_at < ($1->>'finished_at')::timestamptz THEN NULL ELSE request END,
               request_sent_at = CASE WHEN request = $1->>'action' AND requested_at < ($1->>'finished_at')::timestamptz THEN NULL ELSE request_sent_at END
             WHERE id = 1",
        )
        .bind(la)
        .execute(&st.pool)
        .await?;
    }
    sqlx::query("UPDATE host_state SET updated_at = now() WHERE id = 1")
        .execute(&st.pool)
        .await?;
    // Demande en attente : transmise une seule fois (l'hôte l'exécute ; son résultat la clôt) ;
    // abandonnée si l'hôte ne l'a pas exécutée en 30 min.
    sqlx::query("UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1 AND request IS NOT NULL AND requested_at < now() - interval '30 minutes'")
        .execute(&st.pool)
        .await?;
    let pending: Option<String> = sqlx::query_scalar(
        "UPDATE host_state SET request_sent_at = now() WHERE id = 1 AND request IS NOT NULL AND request_sent_at IS NULL RETURNING request",
    )
    .fetch_optional(&st.pool)
    .await?;
    check_alerts(&st, &b).await;
    Ok(Json(json!({ "ok": true, "request": pending })))
}

fn constant_eq(a: &str, b: &str) -> bool {
    let (a, b) = (a.as_bytes(), b.as_bytes());
    if a.len() != b.len() {
        return false;
    }
    a.iter().zip(b).fold(0u8, |acc, (x, y)| acc | (x ^ y)) == 0
}

/// Alertes serveur : température, disque, bridage, mémoire.
async fn check_alerts(st: &AppState, b: &Value) {
    use crate::alerts::{self, Level};
    let findings = storage_findings(&b["data"]["storage"]);
    for category in ["fill", "smart", "placement"] {
        let rows: Vec<_> = findings
            .iter()
            .filter(|r| r["category"] == category)
            .collect();
        let bad = rows
            .iter()
            .any(|r| r["level"] == "warn" || r["level"] == "crit");
        // Unknown telemetry cannot resolve a previously observed storage fault.
        let placement_known = category != "placement"
            || b["data"]["storage"]["placements"]
                .as_array()
                .is_some_and(|p| !p.is_empty() && p.iter().all(|x| x["kind"].is_string()));
        if b["data"]["storage"]["available"] == true
            && (bad || (placement_known && !rows.iter().any(|r| r["level"] == "info")))
        {
            let critical = rows.iter().any(|r| r["level"] == "crit");
            alerts::set(
                &st.pool,
                bad,
                &format!("host:storage:{category}"),
                if critical {
                    Level::Critical
                } else {
                    Level::Warning
                },
                "serveur",
                None,
                match category {
                    "fill" => "Un volume de données est presque plein",
                    "smart" => "La santé SMART d’un disque nécessite une vérification",
                    _ => "Des données importantes sont sur SD alors qu’un SSD est disponible",
                },
                None,
            )
            .await;
        }
    }
    let f = |k: &str| b.get(k).and_then(Value::as_f64);
    if let Some(t) = f("temp_c") {
        alerts::set(
            &st.pool,
            t >= 80.0,
            "host:temp",
            Level::Critical,
            "serveur",
            None,
            &format!("température du processeur {t:.0} °C"),
            None,
        )
        .await;
    }
    if let Some(d) = f("disk_used_pct") {
        alerts::set(
            &st.pool,
            d >= 90.0,
            "host:disk",
            Level::Warning,
            "serveur",
            None,
            &format!("disque rempli à {d:.0} %"),
            None,
        )
        .await;
    }
    if let Some(m) = f("mem_used_pct") {
        alerts::set(
            &st.pool,
            m >= 92.0,
            "host:mem",
            Level::Warning,
            "serveur",
            None,
            &format!("mémoire utilisée à {m:.0} %"),
            None,
        )
        .await;
    }
    if let Some(th) = b.get("throttled").and_then(Value::as_bool) {
        alerts::set(
            &st.pool,
            th,
            "host:throttled",
            Level::Critical,
            "serveur",
            None,
            "Raspberry Pi bridé : sous-tension ou limitation thermique (vcgencmd get_throttled)",
            None,
        )
        .await;
    }
    if let Some(cs) = b["data"]["containers"].as_array() {
        for c in cs {
            let name = c["service"].as_str().or(c["name"].as_str()).unwrap_or("?");
            let bad =
                c["state"].as_str() != Some("running") || c["health"].as_str() == Some("unhealthy");
            alerts::set(
                &st.pool,
                bad,
                &format!("host:container:{name}"),
                Level::Critical,
                "serveur",
                None,
                &format!(
                    "conteneur {name} : {}",
                    c["status"].as_str().unwrap_or("arrêté")
                ),
                None,
            )
            .await;
        }
    }
}

/// Moyennes 24 h : processeur, température max, mémoire, swap max, processeur au 95ᵉ centile.
type Averages = (
    Option<f64>,
    Option<f64>,
    Option<f64>,
    Option<f64>,
    Option<f64>,
);

/// État du serveur : dernier relevé, inventaire, mises à jour, demande en cours, suggestions.
pub async fn get(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let last: Option<Value> = sqlx::query_scalar(
        "SELECT row_to_json(m) FROM (SELECT at, cpu_pct, load_1, temp_c, mem_used_pct, swap_used_pct, disk_used_pct, net_rx_bps, net_tx_bps, throttled, data FROM host_metrics ORDER BY at DESC LIMIT 1) m",
    )
    .fetch_optional(&st.pool)
    .await?;
    let state: Value = sqlx::query_scalar(
        "SELECT row_to_json(h) FROM (SELECT updated_at, inventory, updates, request, requested_by, requested_at, request_sent_at, last_action FROM host_state WHERE id = 1) h",
    )
    .fetch_one(&st.pool)
    .await?;
    // Moyennes 24 h pour les suggestions.
    let avg: Option<Averages> = sqlx::query_as(
        "SELECT avg(cpu_pct), max(temp_c), avg(mem_used_pct), max(swap_used_pct), percentile_cont(0.95) WITHIN GROUP (ORDER BY cpu_pct)
           FROM host_metrics WHERE at > now() - interval '24 hours'",
    )
    .fetch_optional(&st.pool)
    .await?;
    let db: Value = sqlx::query_scalar(
        "SELECT json_build_object('size_bytes', pg_database_size(current_database()),
            'tables', (SELECT json_agg(json_build_object('table', relname, 'bytes', pg_total_relation_size(oid), 'rows', reltuples::bigint) ORDER BY pg_total_relation_size(oid) DESC)
                       FROM pg_class WHERE relkind = 'r' AND relnamespace = 'public'::regnamespace))",
    )
    .fetch_one(&st.pool)
    .await?;
    let suggestions = suggest(last.as_ref(), &state, avg, &db, &st.cfg);
    let stale = last
        .as_ref()
        .and_then(|l| l["at"].as_str())
        .and_then(|s| horodate::Horodate::parse_from_rfc3339(s).ok())
        .map(|t| (horodate::Horodate::now() - t).whole_seconds() > 120)
        .unwrap_or(true);
    Ok(Json(
        json!({ "last": last, "stale": stale, "state": state, "db": db, "suggestions": suggestions,
        "agent_configured": st.cfg.host_agent_token.is_some(), "retention_days": st.cfg.retention_days }),
    ))
}

fn suggest(
    last: Option<&Value>,
    state: &Value,
    avg: Option<Averages>,
    db: &Value,
    cfg: &crate::config::Config,
) -> Vec<Value> {
    let mut v = Vec::new();
    let push = |v: &mut Vec<Value>, level: &str, title: &str, detail: String| {
        v.push(json!({ "level": level, "title": title, "detail": detail }))
    };
    let Some(l) = last else {
        push(&mut v, "info", "Agent serveur absent", "Aucun relevé : vérifier le service « host » (docker compose ps host) et HOST_AGENT_TOKEN dans .env.".into());
        return v;
    };
    v.extend(storage_findings(&l["data"]["storage"]));
    let (cpu_avg, temp_max, mem_avg, swap_max, cpu_p95) = avg.unwrap_or_default();
    if let Some(t) = temp_max {
        if t >= 75.0 {
            push(&mut v, "warn", "Refroidissement", format!("température maximale {t:.0} °C sur 24 h : ajouter un ventilateur ou un dissipateur, dégager le boîtier (le Pi se bride à 80–85 °C)."));
        }
    }
    if state["updates"]["throttled"].as_bool() == Some(true) {
        push(&mut v, "crit", "Alimentation ou bridage", "vcgencmd signale une sous-tension ou une limitation : utiliser l'alimentation officielle 27 W (Pi 5) et un câble court.".into());
    }
    if let Some(s) = swap_max {
        if s >= 30.0 {
            push(&mut v, "warn", "Mémoire vive", format!("swap utilisé jusqu'à {s:.0} % : réduire shared_buffers de PostgreSQL ou le nombre de bases suivies en QC/PPP, ou passer à un Pi avec plus de mémoire."));
        }
    }
    if let (Some(a), Some(p)) = (cpu_avg, cpu_p95) {
        if p >= 85.0 {
            push(&mut v, "warn", "Processeur", format!("charge à {a:.0} % en moyenne, {p:.0} % au 95ᵉ centile : limiter le PPP temps réel aux bases utiles (il coûte environ 3 % de processeur par base à 1 Hz) ou réduire la cadence des flux."));
        }
    }
    if let Some(d) = l["disk_used_pct"].as_f64() {
        if d >= 80.0 {
            push(&mut v, "warn", "Disque", format!("disque rempli à {d:.0} % : réduire RETENTION_DAYS (actuellement {}), lancer le nettoyage Docker, purger les enregistrements RTCM de data/records.", cfg.retention_days));
        }
    }
    if let Some(size) = db["size_bytes"].as_u64() {
        if size > 4 * 1024 * 1024 * 1024 {
            push(&mut v, "info", "Base de données", format!("{:.1} Go : la rétention de {} jours pèse surtout sur stream_qc (les traces GGA des rovers sont effacées après ROVER_TRACK_HOURS heures) ; RETENTION_DAYS=14 divise l'espace par deux.", size as f64 / 1e9, cfg.retention_days));
        }
    }
    if let Some(m) = mem_avg {
        if m < 40.0 {
            push(&mut v, "info", "Marge mémoire", format!("mémoire utilisée à {m:.0} % en moyenne : PostgreSQL peut recevoir shared_buffers=512MB (docker-compose.yml) pour accélérer les requêtes d'historique."));
        }
    }
    if let Some(cs) = l["data"]["containers"].as_array() {
        for c in cs {
            if c["restarts"].as_u64().unwrap_or(0) >= 3 {
                push(
                    &mut v,
                    "warn",
                    "Conteneur instable",
                    format!(
                        "{} redémarré {} fois : consulter docker compose logs {}.",
                        c["name"].as_str().unwrap_or("?"),
                        c["restarts"],
                        c["service"].as_str().unwrap_or("")
                    ),
                );
            }
        }
    }
    backup_advice(
        &state["inventory"]["backup"],
        horodate::Horodate::now(),
        &mut |lvl, t, m| push(&mut v, lvl, t, m),
    );
    if let Some(n) = state["updates"]["apt_count"].as_u64() {
        if n > 0 {
            push(&mut v, "info", "Mises à jour système", format!("{n} paquet{} à mettre à jour : bouton « Mettre à jour le système » (apt-get upgrade par l'hôte).", if n > 1 { "s" } else { "" }));
        }
    }
    if state["updates"]["reboot_required"].as_bool() == Some(true) {
        push(&mut v, "warn", "Redémarrage requis", "Un noyau ou une bibliothèque système mis à jour attend un redémarrage (à faire hors des créneaux d'usage).".into());
    }
    if let Some(b) = state["updates"]["hub_behind"].as_u64() {
        if b > 0 {
            push(&mut v, "info", "Mise à jour du hub", format!("{b} commit{} en retard sur la branche {} : bouton « Mettre à jour le hub » (deploy/update.sh).", if b > 1 { "s" } else { "" }, state["updates"]["hub_branch"].as_str().unwrap_or("")));
        }
    }
    if v.is_empty() {
        push(
            &mut v,
            "good",
            "Rien à signaler",
            "Aucun dépassement détecté dans les mesures disponibles ; les données absentes ne sont pas validées.".into(),
        );
    }
    v
}

fn storage_findings(storage: &Value) -> Vec<Value> {
    let mut out = Vec::new();
    let mut add = |category: &str, level: &str, title: &str, detail: String| {
        out.push(json!({"category":category,"level":level,"title":title,"detail":detail}))
    };
    if storage["available"] != true {
        add(
            "fill",
            "info",
            "Inventaire disque incomplet",
            "La capacité et la santé des disques ne sont pas vérifiées.".into(),
        );
        return out;
    }
    if storage["disks"]
        .as_array()
        .is_none_or(|d| d.is_empty() || d.len() > 64)
    {
        add(
            "fill",
            "info",
            "Inventaire disque incomplet",
            "Liste des disques absente ou au-delà de la limite.".into(),
        );
        add(
            "smart",
            "info",
            "SMART inconnu",
            "Liste des disques incomplète.".into(),
        );
    }
    for d in storage["disks"].as_array().into_iter().flatten().take(64) {
        let device = d["device"].as_str().unwrap_or("disque");
        match d["smart"].as_str() {
            Some("failed") => add("smart", "crit", "Défaut SMART", device.into()),
            Some("warning") => add("smart", "warn", "Avertissement SMART", device.into()),
            Some("passed") => (),
            _ => add("smart", "info", "SMART inconnu", device.into()),
        }
        if d["volumes"]
            .as_array()
            .is_none_or(|v| v.is_empty() || v.len() > 256)
        {
            add("fill", "info", "Capacité disque inconnue", device.into());
        }
        for volume in d["volumes"].as_array().into_iter().flatten().take(256) {
            match volume["total_bytes"]
                .as_u64()
                .zip(volume["free_bytes"].as_u64())
                .filter(|(t, f)| *t > 0 && f <= t)
            {
                Some((total, free)) => {
                    let used = 100.0 * (total - free) as f64 / total as f64;
                    if used >= 90.0 {
                        add(
                            "fill",
                            if used >= 95.0 { "crit" } else { "warn" },
                            "Disque presque plein",
                            format!("{device} : {used:.1} %"),
                        );
                    }
                }
                None => add("fill", "info", "Capacité disque inconnue", device.into()),
            }
        }
    }
    for p in storage["placements"]
        .as_array()
        .into_iter()
        .flatten()
        .take(256)
    {
        if p["sd_with_ssd_available"] == true {
            add(
                "placement",
                "warn",
                "Données sur carte SD",
                format!(
                    "{} : un SSD est disponible",
                    p["data"].as_str().unwrap_or("données")
                ),
            );
        }
    }
    out
}

#[derive(Deserialize)]
pub struct HistoryQuery {
    hours: Option<f64>,
}

pub async fn history(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<HistoryQuery>,
) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let hours = q.hours.unwrap_or(6.0).clamp(0.5, 24.0 * 31.0);
    let bucket_s = (hours * 3600.0 / 360.0).max(30.0).ceil();
    let v: Value = sqlx::query_scalar(
        "SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (
           SELECT to_timestamp(floor(extract(epoch FROM at) / $2) * $2) AS at,
                  avg(cpu_pct) AS cpu_pct, max(temp_c) AS temp_c, avg(mem_used_pct) AS mem_used_pct, avg(swap_used_pct) AS swap_used_pct,
                  avg(disk_used_pct) AS disk_used_pct, avg(net_rx_bps) AS net_rx_bps, avg(net_tx_bps) AS net_tx_bps, avg(load_1) AS load_1
             FROM host_metrics WHERE at > now() - make_interval(secs => $1) GROUP BY 1) t",
    )
    .bind(hours * 3600.0)
    .bind(bucket_s)
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(json!({ "bucket_s": bucket_s, "points": v })))
}

#[derive(Deserialize)]
pub struct RequestBody {
    action: String,
}

/// Demande d'action exécutée par l'hôte (script rtkc-hub-host.sh) : upgrade, hub-update,
/// prune, reboot. Administrateur.
pub async fn request(
    State(st): State<AppState>,
    u: AuthUser,
    Body(b): Body<RequestBody>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    if !matches!(
        b.action.as_str(),
        "upgrade" | "hub-update" | "prune" | "reboot"
    ) {
        return Err(ApiError::BadRequest(
            "action inconnue (upgrade, hub-update, prune, reboot)".into(),
        ));
    }
    if st.cfg.host_agent_token.is_none() {
        return Err(ApiError::BadRequest(
            "agent serveur non configuré (HOST_AGENT_TOKEN)".into(),
        ));
    }
    sqlx::query("UPDATE host_state SET request = $1, requested_by = $2, requested_at = now(), request_sent_at = NULL WHERE id = 1")
        .bind(&b.action)
        .bind(&u.name)
        .execute(&st.pool)
        .await?;
    tracing::warn!(user = %u.name, action = %b.action, "demande d'action serveur");
    Ok(Json(
        json!({ "ok": true, "action": b.action, "note": "transmise à l'agent au prochain relevé (≤ 30 s), exécutée par l'hôte au prochain passage du minuteur (≤ 5 min)" }),
    ))
}

pub async fn cancel_request(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    sqlx::query("UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1")
        .execute(&st.pool)
        .await?;
    Ok(Json(json!({ "ok": true })))
}

/// Conseil sur la sauvegarde chiffrée de l'hôte (jalon 10) : non configurée, en échec, ou trop
/// ancienne (plus de 48 h : minuteur arrêté, hôte éteint la nuit).
fn backup_advice(
    b: &Value,
    now: horodate::Horodate,
    push: &mut dyn FnMut(&'static str, &'static str, String),
) {
    const T: &str = "Sauvegarde chiffrée";
    if b.is_null() {
        return;
    }
    if b["configured"].as_bool() != Some(true) {
        push("info", T, "non configurée : déposer les clés publiques age du propriétaire dans data/backup/recipients.txt (copie locale et dépôt distant dans data/backup/backup.conf, docs/exploitation.md).".into());
        return;
    }
    let at = b["at_utc"]
        .as_str()
        .and_then(|s| horodate::Horodate::parse_from_rfc3339(s).ok());
    if b["ok"].as_bool() != Some(true) {
        push(
            "crit",
            T,
            format!(
                "dernière tentative en échec : {} (journalctl -u rtkc-hub-backup).",
                b["error"].as_str().unwrap_or("?")
            ),
        );
    } else if let Some(at) = at.filter(|a| now - *a > horodate::Duration::hours(48)) {
        push(
            "warn",
            T,
            format!(
                "dernière sauvegarde le {} : vérifier systemctl status rtkc-hub-backup.timer.",
                at.format("%d/%m/%Y %H:%M UTC")
            ),
        );
    }
}

#[cfg(test)]
mod storage_tests {
    use super::*;
    #[test]
    fn physical_critical_disk_and_unknown_smart_are_not_all_healthy() {
        let v = storage_findings(
            &json!({"available":true,"disks":[{"device":"/dev/test","smart":"unknown","volumes":[{"total_bytes":1000,"free_bytes":40}]}],"placements":[{"data":"archives","sd_with_ssd_available":true}]}),
        );
        assert!(v
            .iter()
            .any(|r| r["category"] == "fill" && r["level"] == "crit"));
        assert!(v
            .iter()
            .any(|r| r["category"] == "smart" && r["level"] == "info"));
        assert!(v
            .iter()
            .any(|r| r["category"] == "placement" && r["level"] == "warn"));
        let invalid = storage_findings(
            &json!({"available":true,"disks":[{"smart":"passed","volumes":[{"total_bytes":10,"free_bytes":20}]}]}),
        );
        assert!(invalid
            .iter()
            .any(|r| r["category"] == "fill" && r["level"] == "info"));
    }
    #[test]
    fn physical_missing_empty_and_smart_fault_are_distinct() {
        assert!(!storage_findings(&Value::Null).is_empty());
        assert!(!storage_findings(&json!({"available":true,"disks":[]})).is_empty());
        let v = storage_findings(
            &json!({"available":true,"disks":[{"smart":"failed","volumes":[{"total_bytes":100,"free_bytes":80}]}]}),
        );
        assert!(v
            .iter()
            .any(|r| r["category"] == "smart" && r["level"] == "crit"));
        assert!(!v.iter().any(|r| r["category"] == "fill"));
    }
}

#[cfg(test)]
mod backup_tests {
    use super::*;

    #[test]
    fn conseils_de_sauvegarde() {
        let now = horodate::Horodate::parse_from_rfc3339("2026-11-05T03:30:00Z").unwrap();
        let run = |b: Value| {
            let mut v = Vec::new();
            backup_advice(&b, now, &mut |l, _, m| v.push((l, m)));
            v
        };
        assert!(run(Value::Null).is_empty());
        assert_eq!(run(json!({ "configured": false }))[0].0, "info");
        assert!(
            run(json!({ "configured": true, "ok": true, "at_utc": "2026-11-05T03:15:00Z" }))
                .is_empty()
        );
        assert_eq!(
            run(json!({ "configured": true, "ok": true, "at_utc": "2026-11-02T03:15:00Z" }))[0].0,
            "warn"
        );
        let e = run(
            json!({ "configured": true, "ok": false, "at_utc": "2026-11-05T03:15:00Z", "error": "envoi vers s3:x" }),
        );
        assert_eq!(e[0].0, "crit");
        assert!(e[0].1.contains("envoi vers s3:x"));
    }
}
