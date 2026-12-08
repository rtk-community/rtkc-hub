//! Suivi des rovers par le poller : à chaque tour, alimente l'évaluation (`rovers::Track`) de chaque
//! session client, écrit son résumé (`rover_sessions`), un point GGA enrichi par minute et les
//! signalements de modération (`rover_flags`), par session et par adresse.

use crate::mapi::NetSession;
use crate::rovers::{self, Class, Flag, Sample, SessionContext, Track};
use crate::state::AppState;
use horodate::Horodate;
use serde_json::json;
use std::collections::{HashMap, HashSet};

struct Watched {
    track: Track,
    sid: i64,
    ip: Option<String>,
    mountpoint: Option<String>,
    software: String,
    hint: Option<Class>,
    last_point_ms: i64,
    last_write_ms: i64,
    last_class: Class,
    flags: Vec<&'static str>,
    last_flags_write_ms: i64,
    /// Temps passé servi par le VBS (s) et date du dernier tour.
    vbs_s: f64,
    last_seen_ms: i64,
}

#[derive(Default)]
pub struct RoverWatch {
    /// Par identifiant de session du caster.
    rovers: HashMap<i64, Watched>,
    /// Adresses signalées au tour précédent, par code (absent : pas encore synchronisé depuis le
    /// démarrage, la base peut garder des signalements d'avant).
    ip_flags: HashMap<&'static str, HashSet<String>>,
    last_reconnect_check_ms: i64,
}

fn ts(ms: Option<i64>) -> Option<Horodate> {
    ms.and_then(Horodate::from_timestamp_millis)
}

/// Ouvre ou rafraîchit un signalement. Retourne vrai s'il vient d'être ouvert.
async fn upsert_flag(
    st: &AppState,
    session_id: Option<i64>,
    ip: Option<&str>,
    mountpoint: Option<&str>,
    f: &Flag,
) -> anyhow::Result<bool> {
    let mut details = f.details.clone();
    if let (Some(m), serde_json::Value::Object(o)) = (mountpoint, &mut details) {
        o.insert("mountpoint".into(), json!(m));
    }
    let inserted: bool = sqlx::query_scalar(
        "INSERT INTO rover_flags (session_id, ip, code, level, message, details) VALUES ($1, $2, $3, $4, $5, $6)
         ON CONFLICT (code, COALESCE(session_id, 0), COALESCE(ip, '')) WHERE closed_at IS NULL
         DO UPDATE SET last_seen_at = now(), level = EXCLUDED.level, message = EXCLUDED.message, details = EXCLUDED.details
         RETURNING (xmax = 0)",
    )
    .bind(session_id)
    .bind(ip)
    .bind(f.code)
    .bind(f.level)
    .bind(&f.message)
    .bind(&details)
    .fetch_one(&st.pool)
    .await?;
    if inserted {
        let _ = st.events.send(
            json!({"type": "rover_flag", "code": f.code, "level": f.level, "message": f.message,
                   "session_id": session_id, "ip": ip, "mountpoint": mountpoint, "at": Horodate::now().to_rfc3339()})
            .to_string(),
        );
    }
    Ok(inserted)
}

impl RoverWatch {
    /// La session a disparu du caster.
    pub fn forget(&mut self, caster_id: i64) {
        self.rovers.remove(&caster_id);
    }

    /// Un tour pour une session client. `sid` est l'identifiant de la session dans la base.
    pub async fn observe(
        &mut self,
        st: &AppState,
        s: &NetSession,
        sid: i64,
        started_ms: i64,
        now_ms: i64,
    ) -> anyhow::Result<()> {
        let w = self.rovers.entry(s.id).or_insert_with(|| {
            let (software, hint) = rovers::software(s.user_agent.as_deref());
            Watched {
                track: Track::new(started_ms),
                sid,
                ip: s.ip.clone(),
                mountpoint: None,
                software,
                hint,
                last_point_ms: 0,
                last_write_ms: 0,
                last_class: Class::Inconnu,
                flags: Vec::new(),
                last_flags_write_ms: 0,
                vbs_s: 0.0,
                last_seen_ms: now_ms,
            }
        });
        w.sid = sid;
        if s.vbs.as_ref().is_some_and(|v| v.active) {
            w.vbs_s += ((now_ms - w.last_seen_ms) as f64 / 1000.0).clamp(0.0, 60.0);
        }
        w.last_seen_ms = now_ms;
        w.mountpoint = s
            .virtual_mountpoint
            .clone()
            .or_else(|| s.mountpoint.clone());

        let g = s.gga.clone().unwrap_or_default();
        let prev = w.track.gga_count;
        w.track.counts(now_ms, g.count, g.bad_count);
        let mut new_sample = None;
        if g.count > prev {
            if let (Some(p), Some(q)) = (s.position, g.quality) {
                let t_ms = g
                    .date
                    .as_deref()
                    .and_then(|d| Horodate::parse_from_rfc3339(d).ok())
                    .map(|d| d.timestamp_millis())
                    .unwrap_or(now_ms);
                let sample = Sample {
                    t_ms,
                    lat: p.lat,
                    lon: p.lon,
                    alt: g.alt,
                    quality: q,
                    nsats: g.nsats,
                    hdop: g.hdop,
                    diff_age: g.diff_age,
                    utc_s: g.utc.as_deref().and_then(rovers::parse_utc),
                };
                w.track.push(sample);
                new_sample = Some(sample);
            }
        }
        if let Some(d) = s.distance_km {
            w.track.distance_max_km = Some(w.track.distance_max_km.map_or(d, |m| m.max(d)));
        }
        let (class, conf) = w.track.classify(now_ms, w.hint);
        let speed = w.track.current_speed();
        if let Some(v) = speed.filter(|v| *v < rovers::JUMP_SPEED_MS) {
            w.track.max_speed_ms = w.track.max_speed_ms.max(v);
        }

        // Point GGA enrichi : un par minute et par session au plus.
        if let Some(p) = new_sample {
            if now_ms - w.last_point_ms >= 60_000 {
                w.last_point_ms = now_ms;
                sqlx::query(
                    "INSERT INTO gga_points (session_id, lat, lon, mountpoint, alt, quality, nsats, hdop, diff_age, speed_ms)
                     VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10)",
                )
                .bind(sid)
                .bind(p.lat)
                .bind(p.lon)
                .bind(&w.mountpoint)
                .bind(p.alt)
                .bind(p.quality as i16)
                .bind(p.nsats.map(|n| n as i16))
                .bind(p.hdop.map(|h| h as f32))
                .bind(p.diff_age.map(|a| a as f32))
                .bind(speed.map(|v| v as f32))
                .execute(&st.pool)
                .await?;
            }
        }

        // Résumé de session : toutes les 15 s, ou dès que la classe change.
        if now_ms - w.last_write_ms >= 15_000 || class != w.last_class {
            w.last_write_ms = now_ms;
            w.last_class = class;
            let t = &w.track;
            let last = t.last();
            let class_seconds: serde_json::Map<String, serde_json::Value> = t
                .class_seconds
                .iter()
                .map(|(c, s)| (c.as_str().to_string(), json!(s.round())))
                .collect();
            sqlx::query(
                "INSERT INTO rover_sessions (session_id, class, class_confidence, dominant_class, software, last_quality, last_nsats,
                    last_hdop, last_diff_age, last_alt, speed_ms, gga_count, gga_bad_count, first_gga_at, first_fix_at, ttff_s,
                    time_fix_s, time_float_s, time_dgnss_s, time_single_s, fix_losses, travelled_m, max_speed_ms, alt_min, alt_max,
                    distance_max_km, jumps, class_seconds, updated_at, time_vbs_s)
                 VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21, $22, $23,
                    $24, $25, $26, $27, $28, now(), $29)
                 ON CONFLICT (session_id) DO UPDATE SET class = EXCLUDED.class, class_confidence = EXCLUDED.class_confidence,
                    dominant_class = EXCLUDED.dominant_class, software = EXCLUDED.software, last_quality = EXCLUDED.last_quality,
                    last_nsats = EXCLUDED.last_nsats, last_hdop = EXCLUDED.last_hdop, last_diff_age = EXCLUDED.last_diff_age,
                    last_alt = EXCLUDED.last_alt, speed_ms = EXCLUDED.speed_ms, gga_count = EXCLUDED.gga_count,
                    gga_bad_count = EXCLUDED.gga_bad_count, first_gga_at = EXCLUDED.first_gga_at, first_fix_at = EXCLUDED.first_fix_at,
                    ttff_s = EXCLUDED.ttff_s, time_fix_s = EXCLUDED.time_fix_s, time_float_s = EXCLUDED.time_float_s,
                    time_dgnss_s = EXCLUDED.time_dgnss_s, time_single_s = EXCLUDED.time_single_s, fix_losses = EXCLUDED.fix_losses,
                    travelled_m = EXCLUDED.travelled_m, max_speed_ms = EXCLUDED.max_speed_ms, alt_min = EXCLUDED.alt_min,
                    alt_max = EXCLUDED.alt_max, distance_max_km = EXCLUDED.distance_max_km, jumps = EXCLUDED.jumps,
                    class_seconds = EXCLUDED.class_seconds, updated_at = now(), time_vbs_s = EXCLUDED.time_vbs_s",
            )
            .bind(sid)
            .bind(class.as_str())
            .bind(conf as f32)
            .bind(t.dominant().as_str())
            .bind(&w.software)
            .bind(last.map(|l| l.quality as i16))
            .bind(last.and_then(|l| l.nsats).map(|n| n as i16))
            .bind(last.and_then(|l| l.hdop).map(|h| h as f32))
            .bind(last.and_then(|l| l.diff_age).map(|a| a as f32))
            .bind(last.and_then(|l| l.alt))
            .bind(speed.map(|v| v as f32))
            .bind(t.gga_count)
            .bind(t.gga_bad)
            .bind(ts(t.first_gga_ms))
            .bind(ts(t.first_fix_ms))
            .bind(t.ttff_s().map(|v| v as f32))
            .bind(t.time_fix_s as f32)
            .bind(t.time_float_s as f32)
            .bind(t.time_dgnss_s as f32)
            .bind(t.time_single_s as f32)
            .bind(t.fix_losses as i32)
            .bind(t.travelled_m)
            .bind((t.max_speed_ms > 0.0).then_some(t.max_speed_ms as f32))
            .bind(t.alt_min)
            .bind(t.alt_max)
            .bind(t.distance_max_km)
            .bind(t.jumps as i32)
            .bind(serde_json::Value::Object(class_seconds))
            .bind(w.vbs_s as f32)
            .execute(&st.pool)
            .await?;
        }

        // Signalements de la session : écrits quand ils changent, rafraîchis chaque minute.
        let flags = rovers::session_flags(
            &w.track,
            &SessionContext {
                now_ms,
                source_virtual: s.source_virtual.unwrap_or(false),
                distance_km: s.distance_km,
                max_distance_km: st.cfg.rover_max_distance_km,
            },
        );
        let codes: Vec<&'static str> = flags.iter().map(|f| f.code).collect();
        if codes != w.flags || now_ms - w.last_flags_write_ms >= 60_000 {
            for f in &flags {
                upsert_flag(st, Some(sid), w.ip.as_deref(), w.mountpoint.as_deref(), f).await?;
            }
            sqlx::query(
                "UPDATE rover_flags SET closed_at = now() WHERE closed_at IS NULL AND session_id = $1 AND NOT (code = ANY($2))",
            )
            .bind(sid)
            .bind(codes.iter().map(|c| c.to_string()).collect::<Vec<_>>())
            .execute(&st.pool)
            .await?;
            w.flags = codes;
            w.last_flags_write_ms = now_ms;
        }
        Ok(())
    }

    /// Règles par adresse, après un tour complet : sessions simultanées et reconnexions en rafale.
    pub async fn per_ip(
        &mut self,
        st: &AppState,
        client_ips: &[&str],
        now_ms: i64,
    ) -> anyhow::Result<()> {
        let mut by_ip: HashMap<&str, usize> = HashMap::new();
        for ip in client_ips {
            *by_ip.entry(ip).or_default() += 1;
        }
        let max = st.cfg.rover_max_sessions_per_ip;
        let over: Vec<(String, usize)> = by_ip
            .into_iter()
            .filter(|(_, n)| *n > max)
            .map(|(ip, n)| (ip.to_string(), n))
            .collect();
        let flags: Vec<(String, Flag)> = over
            .into_iter()
            .map(|(ip, n)| {
                let f = Flag {
                    code: "sessions_multiples",
                    level: "info",
                    message: format!(
                        "{n} sessions simultanées depuis cette adresse (au-delà de {max}) : identifiants partagés, robot, ou opérateur mobile qui partage ses adresses (CGNAT)"
                    ),
                    details: json!({"sessions": n}),
                };
                (ip, f)
            })
            .collect();
        self.sync_ip_flags(st, "sessions_multiples", flags).await?;

        if now_ms - self.last_reconnect_check_ms >= 60_000 {
            self.last_reconnect_check_ms = now_ms;
            let rows: Vec<(String, i64)> = sqlx::query_as(
                "SELECT ip, count(*) FROM sessions WHERE kind = 'client' AND ip IS NOT NULL
                   AND started_at > now() - interval '10 minutes' GROUP BY ip HAVING count(*) > $1",
            )
            .bind(st.cfg.rover_max_reconnects)
            .fetch_all(&st.pool)
            .await?;
            let flags = rows
                .into_iter()
                .map(|(ip, n)| {
                    let f = Flag {
                        code: "reconnexions",
                        level: "warning",
                        message: format!(
                            "{n} connexions en 10 minutes depuis cette adresse : client qui se reconnecte en boucle"
                        ),
                        details: json!({"sessions_10min": n}),
                    };
                    (ip, f)
                })
                .collect();
            self.sync_ip_flags(st, "reconnexions", flags).await?;
        }
        Ok(())
    }

    async fn sync_ip_flags(
        &mut self,
        st: &AppState,
        code: &'static str,
        flags: Vec<(String, Flag)>,
    ) -> anyhow::Result<()> {
        let now: HashSet<String> = flags.iter().map(|(ip, _)| ip.clone()).collect();
        if now.is_empty() && self.ip_flags.get(code).is_some_and(|b| b.is_empty()) {
            return Ok(());
        }
        for (ip, f) in &flags {
            upsert_flag(st, None, Some(ip), None, f).await?;
        }
        sqlx::query(
            "UPDATE rover_flags SET closed_at = now() WHERE closed_at IS NULL AND session_id IS NULL AND code = $1 AND NOT (ip = ANY($2))",
        )
        .bind(code)
        .bind(now.iter().cloned().collect::<Vec<_>>())
        .execute(&st.pool)
        .await?;
        self.ip_flags.insert(code, now);
        Ok(())
    }
}
