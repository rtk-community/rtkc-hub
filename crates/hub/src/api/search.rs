//! Moteur de recherche du back-office (`GET /api/v1/search?q=…`) : une requête, des résultats
//! regroupés par nature — bases, flux RTCM (types de messages émis, récepteur et antenne annoncés
//! en 1033), caster (sourcetable, relais), moteur (PPP, liaisons RTK, sources SSR), rovers
//! (sessions, appareils, applications), alertes, rapports d'erreur, comptes —, chacun avec le lien
//! de l'écran où il se trouve. Ce qui est
//! cherché suit les droits du compte : un propriétaire ne trouve que ses bases et leurs alertes ;
//! les comptes ne sont cherchés que par un administrateur. Aucune position de rover n'est cherchée
//! ni rendue.

use crate::auth::{AuthUser, Role};
use crate::error::{ApiError, ApiResult};
use crate::state::AppState;
use axum::extract::{Query, State};
use axum::Json;
use serde::Deserialize;
use serde_json::{json, Value};
use sqlx::Row;

#[derive(Deserialize)]
pub struct SearchQuery {
    q: String,
    limit: Option<i64>,
}

/// Motif `ILIKE` : `%`, `_` et `\` pris littéralement.
pub fn like_pattern(q: &str) -> String {
    let mut s = String::with_capacity(q.len() + 2);
    s.push('%');
    for c in q.chars() {
        if matches!(c, '%' | '_' | '\\') {
            s.push('\\');
        }
        s.push(c);
    }
    s.push('%');
    s
}

fn item(title: impl Into<String>, subtitle: impl Into<String>, href: impl Into<String>) -> Value {
    json!({ "title": title.into(), "subtitle": subtitle.into(), "href": href.into() })
}

pub async fn search(
    State(st): State<AppState>,
    u: AuthUser,
    Query(q): Query<SearchQuery>,
) -> ApiResult<Json<Value>> {
    let text = q.q.trim();
    if text.chars().count() < 2 {
        return Err(ApiError::BadRequest("deux caractères au moins".into()));
    }
    let text: String = text.chars().take(80).collect();
    let pat = like_pattern(&text);
    let lim = q.limit.unwrap_or(8).clamp(1, 25);
    let owner = (u.role == Role::Owner).then_some(u.id);
    let staff = u.role != Role::Owner;
    let operator = u.role >= Role::Operator;
    let mut groups: Vec<Value> = Vec::new();
    let mut push = |key: &str, label: &str, items: Vec<Value>| {
        if !items.is_empty() {
            groups.push(json!({ "key": key, "label": label, "items": items }));
        }
    };

    // Bases (un propriétaire : les siennes).
    let rows = sqlx::query(
        "SELECT mountpoint, identifier, network, country, state, origin FROM bases
          WHERE ($3::bigint IS NULL OR owner_id = $3)
            AND (mountpoint ILIKE $1 OR identifier ILIKE $1 OR network ILIKE $1 OR country ILIKE $1)
          ORDER BY (mountpoint ILIKE $4) DESC, mountpoint LIMIT $2",
    )
    .bind(&pat)
    .bind(lim)
    .bind(owner)
    .bind(like_pattern(&text).trim_start_matches('%').to_string())
    .fetch_all(&st.pool)
    .await?;
    push(
        "bases",
        "Bases",
        rows.iter()
            .map(|r| {
                let mp: String = r.get("mountpoint");
                let parts: Vec<String> = ["identifier", "network", "country"]
                    .iter()
                    .filter_map(|c| r.get::<Option<String>, _>(*c))
                    .filter(|v| !v.is_empty())
                    .collect();
                item(
                    mp.clone(),
                    format!(
                        "{} · {} · {}",
                        r.get::<String, _>("state"),
                        r.get::<String, _>("origin"),
                        parts.join(" · ")
                    ),
                    format!("#/bases/{mp}"),
                )
            })
            .collect(),
    );

    // Flux RTCM : un numéro de message (« 1077 ») trouve les bases qui l'émettent ; un texte trouve
    // récepteur, antenne et micrologiciel annoncés en 1033.
    let msg_type: Option<u16> = text.parse().ok().filter(|t| (1001..=4095).contains(t));
    let rows = sqlx::query(
        "SELECT b.mountpoint, b.receiver, s.suite FROM bases b
           LEFT JOIN LATERAL (SELECT suite FROM stream_sky k WHERE k.mountpoint = b.mountpoint
                               AND k.at > now() - interval '1 hour' ORDER BY k.at DESC LIMIT 1) s ON true
          WHERE ($3::bigint IS NULL OR b.owner_id = $3)
            AND ($4::text IS NOT NULL AND s.suite->'types' ? $4
                 OR b.receiver->>'receiver' ILIKE $1 OR b.receiver->>'antenna' ILIKE $1
                 OR b.receiver->>'firmware' ILIKE $1)
          ORDER BY b.mountpoint LIMIT $2",
    )
    .bind(&pat)
    .bind(lim)
    .bind(owner)
    .bind(msg_type.map(|t| t.to_string()))
    .fetch_all(&st.pool)
    .await?;
    push(
        "rtcm",
        "Flux RTCM",
        rows.iter()
            .map(|r| {
                let mp: String = r.get("mountpoint");
                let rcv: Option<Value> = r.get("receiver");
                let suite: Option<Value> = r.get("suite");
                let sub = match (msg_type, &suite) {
                    (Some(t), Some(su)) => {
                        let ts = &su["types"][t.to_string()];
                        format!(
                            "émet {t} : {} en 1 min, toutes les {} s",
                            ts["n"].as_u64().unwrap_or(0),
                            ts["interval_s"]
                                .as_f64()
                                .map_or("?".into(), |v| format!("{v:.0}"))
                        )
                    }
                    _ => {
                        let g = |k: &str| {
                            rcv.as_ref()
                                .and_then(|v| v[k].as_str().map(str::to_string))
                                .unwrap_or_default()
                        };
                        format!(
                            "récepteur {} {} · antenne {}",
                            g("receiver"),
                            g("firmware"),
                            g("antenna")
                        )
                    }
                };
                item(mp.clone(), sub, format!("#/bases/{mp}"))
            })
            .collect(),
    );

    // Alertes ouvertes ou de la semaine (un propriétaire : celles de ses bases).
    let rows = sqlx::query(
        "SELECT a.key, a.level, a.message, a.mountpoint, a.resolved_at IS NULL AS open FROM alerts a
          WHERE (a.resolved_at IS NULL OR a.opened_at > now() - interval '7 days')
            AND ($3::bigint IS NULL OR a.mountpoint IN (SELECT mountpoint FROM bases WHERE owner_id = $3))
            AND (a.key ILIKE $1 OR a.message ILIKE $1 OR a.mountpoint ILIKE $1)
          ORDER BY a.resolved_at IS NULL DESC, a.opened_at DESC LIMIT $2",
    )
    .bind(&pat)
    .bind(lim)
    .bind(owner)
    .fetch_all(&st.pool)
    .await?;
    push(
        "alerts",
        "Alertes",
        rows.iter()
            .map(|r| {
                item(
                    r.get::<String, _>("message"),
                    format!(
                        "{} · {}{}",
                        r.get::<String, _>("level"),
                        r.get::<Option<String>, _>("mountpoint").unwrap_or_default(),
                        if r.get::<bool, _>("open") {
                            " · ouverte"
                        } else {
                            " · résolue"
                        }
                    ),
                    "#/alertes",
                )
            })
            .collect(),
    );

    if staff {
        // Sessions en cours ou des dernières 24 h (sans position).
        let id_exact: Option<i64> = text.parse().ok();
        let rows = sqlx::query(
            "SELECT id, kind, mountpoint, virtual_mountpoint, user_agent, ip, ended_at IS NULL AS open FROM sessions
              WHERE (ended_at IS NULL OR ended_at > now() - interval '24 hours')
                AND (id = $3 OR mountpoint ILIKE $1 OR virtual_mountpoint ILIKE $1 OR user_agent ILIKE $1 OR ip ILIKE $1)
              ORDER BY ended_at IS NULL DESC, started_at DESC LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .bind(id_exact)
        .fetch_all(&st.pool)
        .await?;
        push(
            "sessions",
            "Sessions",
            rows.iter()
                .map(|r| {
                    let id: i64 = r.get("id");
                    let kind: String = r.get("kind");
                    let open: bool = r.get("open");
                    let mp = r
                        .get::<Option<String>, _>("virtual_mountpoint")
                        .or(r.get("mountpoint"))
                        .unwrap_or_default();
                    item(
                        format!("session n° {id} · {mp}"),
                        format!(
                            "{} · {} · {}",
                            if kind == "source" { "source" } else { "client" },
                            r.get::<Option<String>, _>("user_agent").unwrap_or_default(),
                            if open { "en cours" } else { "terminée" }
                        ),
                        if kind == "client" && open {
                            format!("#/rovers/{id}")
                        } else {
                            "#/sessions".to_string()
                        },
                    )
                })
                .collect(),
        );

        // Rapports d'erreur de la semaine.
        let rows = sqlx::query(
            "SELECT DISTINCT ON (fingerprint) fingerprint, origin, software, code, message FROM error_reports
              WHERE last_at > now() - interval '7 days'
                AND (message ILIKE $1 OR code ILIKE $1 OR software ILIKE $1 OR reporter ILIKE $1)
              ORDER BY fingerprint, last_at DESC LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .fetch_all(&st.pool)
        .await?;
        push(
            "reports",
            "Rapports d'erreur",
            rows.iter()
                .map(|r| {
                    item(
                        r.get::<String, _>("message"),
                        format!(
                            "{} · {} · {}",
                            r.get::<String, _>("origin"),
                            r.get::<String, _>("software"),
                            r.get::<String, _>("code")
                        ),
                        "#/rapports",
                    )
                })
                .collect(),
        );

        // Caster : points de montage de la sourcetable générée (bases, relais, sorties SSR, VBS).
        let st_path = st.cfg.caster_config_dir.join("sourcetable.dat");
        let needle = text.to_lowercase();
        let caster_items: Vec<Value> = tokio::fs::read_to_string(&st_path)
            .await
            .unwrap_or_default()
            .lines()
            .filter_map(ntrip::parse_str_line)
            .filter(|l| {
                [
                    &l.mountpoint,
                    &l.identifier,
                    &l.format,
                    &l.format_details,
                    &l.network,
                ]
                .iter()
                .any(|f| f.to_lowercase().contains(&needle))
            })
            .take(lim as usize)
            .map(|l| {
                item(
                    l.mountpoint.clone(),
                    format!(
                        "sourcetable · {} · {} · {}",
                        l.identifier, l.format, l.format_details
                    ),
                    "#/caster",
                )
            })
            .collect();
        push("caster", "Caster (sourcetable)", caster_items);
        let rows = sqlx::query(
            "SELECT name, source_mount, target_mount, enabled, status FROM transform_rules
              WHERE name ILIKE $1 OR source_mount ILIKE $1 OR target_mount ILIKE $1
              ORDER BY name LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .fetch_all(&st.pool)
        .await?;
        push(
            "relays",
            "Transformations",
            rows.iter()
                .map(|r| {
                    item(
                        r.get::<String, _>("name"),
                        format!(
                            "{} → {} · {}",
                            r.get::<String, _>("source_mount"),
                            r.get::<String, _>("target_mount"),
                            r.get::<Option<String>, _>("status").unwrap_or_default()
                        ),
                        "#/relais",
                    )
                })
                .collect(),
        );

        // Moteur : PPP des bases et liaisons RTK (par base, référence ou état : « fixed », « down »…).
        let rows = sqlx::query(
            "SELECT 'PPP' AS kind, mountpoint, NULL::text AS reference, status, detail FROM base_ppp_state
              WHERE mountpoint ILIKE $1 OR status ILIKE $1
             UNION ALL
             SELECT 'RTK', mountpoint, reference, status, detail FROM base_rtk_links
              WHERE mountpoint ILIKE $1 OR reference ILIKE $1 OR status ILIKE $1
             ORDER BY 2 LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .fetch_all(&st.pool)
        .await?;
        push(
            "engine",
            "Calculs GNSS (PPP, RTK)",
            rows.iter()
                .map(|r| {
                    let kind: String = r.get("kind");
                    let mp: String = r.get("mountpoint");
                    let title = match r.get::<Option<String>, _>("reference") {
                        Some(rf) => format!("{kind} {mp} ← {rf}"),
                        None => format!("{kind} {mp}"),
                    };
                    item(
                        title,
                        format!(
                            "{} {}",
                            r.get::<String, _>("status"),
                            r.get::<Option<String>, _>("detail").unwrap_or_default()
                        ),
                        format!("#/bases/{mp}"),
                    )
                })
                .collect(),
        );

        // Sources SSR.
        let rows = sqlx::query(
            "SELECT name, kind, host, mountpoint, tls FROM ssr_sources
              WHERE name ILIKE $1 OR host ILIKE $1 OR mountpoint ILIKE $1 OR notes ILIKE $1
              ORDER BY name LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .fetch_all(&st.pool)
        .await?;
        push(
            "ssr",
            "Sources SSR",
            rows.iter()
                .map(|r| {
                    item(
                        r.get::<String, _>("name"),
                        format!(
                            "{} · {}{} / {}",
                            r.get::<String, _>("kind"),
                            r.get::<Option<String>, _>("host")
                                .unwrap_or_else(|| "caster local".into()),
                            if r.get::<bool, _>("tls") {
                                " (TLS)"
                            } else {
                                ""
                            },
                            r.get::<String, _>("mountpoint")
                        ),
                        "#/moteur",
                    )
                })
                .collect(),
        );
    }

    if operator {
        // Appareils et applications de rovers.
        let rows = sqlx::query(
            "SELECT id, name, revoked_at IS NOT NULL AS revoked FROM rover_devices
              WHERE id ILIKE $1 OR name ILIKE $1 ORDER BY created_at DESC LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .fetch_all(&st.pool)
        .await?;
        push(
            "devices",
            "Appareils de rovers",
            rows.iter()
                .map(|r| {
                    item(
                        r.get::<String, _>("name"),
                        format!(
                            "{}{}",
                            r.get::<String, _>("id"),
                            if r.get::<bool, _>("revoked") {
                                " · révoqué"
                            } else {
                                ""
                            }
                        ),
                        "#/rovers/appareils",
                    )
                })
                .collect(),
        );
        let rows = sqlx::query(
            "SELECT id, name, revoked_at IS NOT NULL AS revoked FROM rover_apps
              WHERE id ILIKE $1 OR name ILIKE $1 ORDER BY created_at DESC LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .fetch_all(&st.pool)
        .await?;
        push(
            "apps",
            "Applications de flotte",
            rows.iter()
                .map(|r| {
                    item(
                        r.get::<String, _>("name"),
                        format!(
                            "{}{}",
                            r.get::<String, _>("id"),
                            if r.get::<bool, _>("revoked") {
                                " · révoquée"
                            } else {
                                ""
                            }
                        ),
                        "#/rovers/appareils",
                    )
                })
                .collect(),
        );
    }

    if u.role == Role::Admin {
        let rows = sqlx::query(
            "SELECT username, role, disabled FROM users
              WHERE username ILIKE $1 OR email ILIKE $1 ORDER BY username LIMIT $2",
        )
        .bind(&pat)
        .bind(lim)
        .fetch_all(&st.pool)
        .await?;
        push(
            "accounts",
            "Comptes",
            rows.iter()
                .map(|r| {
                    item(
                        r.get::<String, _>("username"),
                        format!(
                            "{}{}",
                            r.get::<String, _>("role"),
                            if r.get::<bool, _>("disabled") {
                                " · désactivé"
                            } else {
                                ""
                            }
                        ),
                        "#/comptes",
                    )
                })
                .collect(),
        );
    }

    let total: usize = groups
        .iter()
        .map(|g| g["items"].as_array().map_or(0, |a| a.len()))
        .sum();
    Ok(Json(json!({ "q": text, "total": total, "groups": groups })))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn motif_litteral() {
        assert_eq!(like_pattern("STN"), "%STN%");
        assert_eq!(like_pattern("100%_x\\"), "%100\\%\\_x\\\\%");
    }
}
