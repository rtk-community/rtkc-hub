//! Appairage d'une nouvelle base : validation automatique (demande du propriétaire, 11/11/2026).
//!
//! Désactivée par défaut. Réglée par un administrateur (clé `pairing:auto` de `settings`). Quand
//! elle est active, une demande révélée (aléa conforme à l'engagement : le code est calculé et
//! vérifié par le serveur, contrat 20) est acceptée sans attendre un humain si **tous** les
//! critères tiennent :
//! - la Station propose un nom de base libre : une base **nouvelle** (une base existante ne se
//!   relie qu'avec l'accord de l'administrateur) ;
//! - aucune règle d'exclusion ne la vise (début d'adresse IP, morceau du nom de la Station, nom
//!   de base) ;
//! - si une zone est réglée : la position approchée donnée par la Station est dans le cercle ;
//! - plafonds sur 24 h : bases validées automatiquement en tout, et par adresse IP.
//!
//! Sinon la demande attend l'administrateur, avec la liste des critères manqués. Chaque
//! acceptation automatique est journalisée (`moderation_log`), signalée par une alerte
//! « validée automatiquement : … » (envoyée par les canaux configurés) et annulable.

use super::pairing::DEFAULT_SCOPES;
use crate::alerts::{self, Level};
use crate::auth::{random_token, AuthUser, Role};
use crate::error::{ApiError, ApiResult, Body};
use crate::state::AppState;
use axum::extract::{Path, State};
use axum::Json;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

const KEY: &str = "pairing:auto";
/// Verrou des acceptations automatiques (compte des plafonds puis émission, d'un seul tenant).
const LOCK: i64 = 2047110821;

/// Zone autorisée : un cercle autour d'un point (WGS84, km).
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Zone {
    pub lat: f64,
    pub lon: f64,
    pub radius_km: f64,
}

/// Réglage de la validation automatique.
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(default)]
pub struct AutoPolicy {
    pub enabled: bool,
    /// Bases validées automatiquement sur 24 h glissantes, toutes adresses confondues.
    pub max_per_day: i64,
    /// Bases validées automatiquement sur 24 h depuis une même adresse IP.
    pub max_per_ip_per_day: i64,
    pub zone: Option<Zone>,
    /// Exclusions : début d'adresse IP (« 203.0.113. »), morceau du nom de la Station, ou nom de
    /// base ; sans distinction de casse.
    pub exclusions: Vec<String>,
}

impl Default for AutoPolicy {
    fn default() -> Self {
        Self {
            enabled: false,
            max_per_day: 3,
            max_per_ip_per_day: 1,
            zone: None,
            exclusions: Vec::new(),
        }
    }
}

impl AutoPolicy {
    /// Bornes du réglage ; message pour l'administrateur sinon.
    pub fn check(&self) -> Result<(), String> {
        if !(1..=50).contains(&self.max_per_day) {
            return Err("plafond du jour : de 1 à 50 bases".into());
        }
        if !(1..=10).contains(&self.max_per_ip_per_day) {
            return Err("plafond par adresse : de 1 à 10 bases".into());
        }
        if let Some(z) = &self.zone {
            if !(-90.0..=90.0).contains(&z.lat)
                || !(-180.0..=180.0).contains(&z.lon)
                || !(1.0..=5000.0).contains(&z.radius_km)
            {
                return Err("zone : latitude, longitude en degrés, rayon de 1 à 5 000 km".into());
            }
        }
        if self.exclusions.len() > 100 || self.exclusions.iter().any(|e| e.chars().count() > 100) {
            return Err("exclusions : 100 règles de 100 caractères au plus".into());
        }
        Ok(())
    }
}

/// Ce que le hub sait d'une demande au moment de décider.
#[derive(Debug, Default)]
pub struct Facts<'a> {
    pub ip: &'a str,
    pub name: &'a str,
    /// Premier nom de base proposé par la Station.
    pub mountpoint: Option<&'a str>,
    /// Nom libre : aucune base (même archivée) ni aucun flux du hub ne le porte.
    pub mountpoint_free: bool,
    pub lat: Option<f64>,
    pub lon: Option<f64>,
    /// Bases déjà validées automatiquement sur 24 h, en tout et depuis cette adresse.
    pub auto_today: i64,
    pub auto_today_ip: i64,
}

/// Distance sur la sphère (km).
fn distance_km(lat1: f64, lon1: f64, lat2: f64, lon2: f64) -> f64 {
    let (p1, p2) = (lat1.to_radians(), lat2.to_radians());
    let (dp, dl) = ((lat2 - lat1).to_radians(), (lon2 - lon1).to_radians());
    let a = (dp / 2.0).sin().powi(2) + p1.cos() * p2.cos() * (dl / 2.0).sin().powi(2);
    2.0 * 6371.0 * a.sqrt().min(1.0).asin()
}

/// Décision : `Ok(nom de la base)` si tous les critères tiennent, sinon la liste des critères
/// manqués (montrée à l'administrateur).
pub fn decide(p: &AutoPolicy, f: &Facts) -> Result<String, Vec<String>> {
    if !p.enabled {
        return Err(vec!["validation automatique désactivée".into()]);
    }
    let mut why = Vec::new();
    let mp = f
        .mountpoint
        .map(str::trim)
        .filter(|m| crate::castercfg::valid_mountpoint(m));
    match mp {
        None => why.push("la Station ne propose pas de nom de base valable".to_string()),
        Some(m) if !f.mountpoint_free => why.push(format!(
            "le nom « {m} » est déjà pris : une base existante ne se relie qu'avec l'accord de l'administrateur"
        )),
        _ => {}
    }
    let name = f.name.to_lowercase();
    for rule in &p.exclusions {
        let r = rule.trim().to_lowercase();
        if r.is_empty() {
            continue;
        }
        if f.ip.to_lowercase().starts_with(&r)
            || name.contains(&r)
            || mp.is_some_and(|m| m.eq_ignore_ascii_case(&r))
        {
            why.push(format!("exclue par la règle « {} »", rule.trim()));
        }
    }
    if let Some(z) = &p.zone {
        match (f.lat, f.lon) {
            (Some(la), Some(lo)) if la.is_finite() && lo.is_finite() => {
                let d = distance_km(z.lat, z.lon, la, lo);
                if d > z.radius_km {
                    why.push(format!(
                        "hors de la zone autorisée ({d:.0} km du centre, rayon {:.0} km)",
                        z.radius_km
                    ));
                }
            }
            _ => why.push(
                "position approchée absente : la zone autorisée ne peut pas être vérifiée".into(),
            ),
        }
    }
    if f.auto_today >= p.max_per_day {
        why.push(format!(
            "plafond du jour atteint ({} base(s) validée(s) automatiquement en 24 h)",
            f.auto_today
        ));
    }
    if f.auto_today_ip >= p.max_per_ip_per_day {
        why.push(format!(
            "plafond de l'adresse {} atteint ({} en 24 h)",
            f.ip, f.auto_today_ip
        ));
    }
    match (why.is_empty(), mp) {
        (true, Some(m)) => Ok(m.to_string()),
        _ => Err(why),
    }
}

/// Réglage en vigueur (désactivé s'il est absent ou illisible).
pub async fn policy(pool: &sqlx::PgPool) -> AutoPolicy {
    let v: Option<Value> = sqlx::query_scalar("SELECT value FROM settings WHERE key = $1")
        .bind(KEY)
        .fetch_optional(pool)
        .await
        .ok()
        .flatten();
    v.and_then(|v| serde_json::from_value(v).ok())
        .unwrap_or_default()
}

/// `GET /pairing/auto` (opérateur) : réglage et validations automatiques des dernières 24 h.
pub async fn get_policy(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let p = policy(&st.pool).await;
    let n: i64 = sqlx::query_scalar(
        "SELECT count(*) FROM pairing_requests WHERE decided_how = 'auto' AND decided_at > now() - interval '1 day'",
    )
    .fetch_one(&st.pool)
    .await?;
    Ok(Json(
        json!({ "policy": p, "auto_today": n, "can_edit": u.role >= Role::Admin }),
    ))
}

/// `PUT /pairing/auto` (administrateur) : enregistre le réglage ; journalisé.
pub async fn put_policy(
    State(st): State<AppState>,
    u: AuthUser,
    Body(mut p): Body<AutoPolicy>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    p.exclusions = p
        .exclusions
        .iter()
        .map(|e| e.trim().to_string())
        .filter(|e| !e.is_empty())
        .collect();
    p.check().map_err(ApiError::BadRequest)?;
    let v = serde_json::to_value(&p).map_err(|e| anyhow::anyhow!("{e}"))?;
    let mut tx = st.pool.begin().await?;
    sqlx::query(
        "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())
         ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
    )
    .bind(KEY)
    .bind(&v)
    .execute(&mut *tx)
    .await?;
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'pairing_auto_settings', 'appairage', $2)")
        .bind(u.id)
        .bind(&v)
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    Ok(Json(json!({ "policy": p })))
}

/// Nouvelle base créée par un appairage : locale, « en validation », position approchée de la
/// Station ; identifiants NTRIP de source tirés au hasard (la Station passe par son jeton).
pub(super) async fn create_base_tx(
    tx: &mut sqlx::Transaction<'_, sqlx::Postgres>,
    mp: &str,
    lat: Option<f64>,
    lon: Option<f64>,
) -> ApiResult<()> {
    if !crate::castercfg::valid_mountpoint(mp) {
        return Err(ApiError::BadRequest(
            "nom de base invalide (lettres, chiffres, _ - . ; 100 car. max)".into(),
        ));
    }
    let taken: bool =
        sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)")
            .bind(mp)
            .fetch_one(&mut **tx)
            .await?;
    if taken {
        return Err(ApiError::Conflict(format!("la base « {mp} » existe déjà")));
    }
    sqlx::query(
        "INSERT INTO bases (mountpoint, origin, state, identifier, country, lat, lon, qc_enabled, source_user, source_password)
         VALUES ($1, 'local', 'validation', $1, 'FRA', $2, $3, true, $1, $4)",
    )
    .bind(mp)
    .bind(lat)
    .bind(lon)
    .bind(random_token(16))
    .execute(&mut **tx)
    .await?;
    Ok(())
}

#[derive(sqlx::FromRow)]
struct Pending {
    name: String,
    peer_ip: String,
    proposed: Vec<String>,
    pipelines: Vec<String>,
    lat: Option<f64>,
    lon: Option<f64>,
}

/// Appelée quand une demande vient d'être révélée (`pending`) : l'accepte si la validation
/// automatique est active et que tous les critères tiennent. Vrai si la demande est acceptée.
/// Toute erreur laisse la demande à l'administrateur.
pub async fn try_accept(st: &AppState, id: &str) -> bool {
    let p = policy(&st.pool).await;
    if !p.enabled {
        return false;
    }
    match accept_inner(st, id, &p).await {
        Ok(Some(mp)) => {
            if let Err(e) = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await {
                tracing::warn!("appairage automatique {id} : caster non rechargé : {e}");
            }
            alerts::resolve(&st.pool, &format!("pairing:{id}")).await;
            let (name, ip): (String, String) =
                sqlx::query_as("SELECT name, peer_ip FROM pairing_requests WHERE id = $1")
                    .bind(id)
                    .fetch_one(&st.pool)
                    .await
                    .unwrap_or_default();
            alerts::raise(
                &st.pool,
                &format!("pairing-auto:{id}"),
                Level::Warning,
                "pairing",
                Some(&mp),
                &format!(
                    "validée automatiquement : Station « {} » ({ip}) reliée à la nouvelle base {mp}, en validation ; annulable dans Bases › Appairages",
                    if name.is_empty() { "sans nom" } else { &name }
                ),
                Some(json!({ "id": id, "mountpoint": mp })),
            )
            .await;
            true
        }
        Ok(None) => false,
        Err(e) => {
            tracing::warn!("appairage automatique {id} : laissé à l'administrateur : {e}");
            false
        }
    }
}

/// Nom porté par un flux publié par le hub (sortie SSR combinée, éphémérides, Ginan).
pub(super) async fn hub_stream_named(
    tx: &mut sqlx::Transaction<'_, sqlx::Postgres>,
    mp: &str,
) -> sqlx::Result<bool> {
    sqlx::query_scalar(
        "SELECT EXISTS (SELECT 1 FROM ssr_config WHERE $1 IN (output_mountpoint, eph_mountpoint, ginan_mountpoint))",
    )
    .bind(mp)
    .fetch_one(&mut **tx)
    .await
}

async fn accept_inner(st: &AppState, id: &str, p: &AutoPolicy) -> anyhow::Result<Option<String>> {
    let mut tx = st.pool.begin().await?;
    sqlx::query("SELECT pg_advisory_xact_lock($1)")
        .bind(LOCK)
        .execute(&mut *tx)
        .await?;
    let Some(r) = sqlx::query_as::<_, Pending>(
        "SELECT name, peer_ip, proposed, pipelines, lat, lon FROM pairing_requests
          WHERE id = $1 AND state = 'pending' AND expires_at > clock_timestamp() FOR UPDATE",
    )
    .bind(id)
    .fetch_optional(&mut *tx)
    .await?
    else {
        return Ok(None);
    };
    let (all, mine): (i64, i64) = sqlx::query_as(
        "SELECT count(*), count(*) FILTER (WHERE peer_ip = $1) FROM pairing_requests
          WHERE decided_how = 'auto' AND decided_at > now() - interval '1 day'",
    )
    .bind(&r.peer_ip)
    .fetch_one(&mut *tx)
    .await?;
    let mp = r.proposed.first().map(|m| m.trim().to_string());
    // Plusieurs récepteurs (11/11) : chaque nom proposé doit être libre, pas seulement le premier.
    let names: Vec<String> = r
        .proposed
        .iter()
        .take(r.pipelines.len().max(1))
        .map(|m| m.trim().to_string())
        .collect();
    let mut free = !names.is_empty();
    for m in &names {
        let row: bool =
            sqlx::query_scalar("SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)")
                .bind(m)
                .fetch_one(&mut *tx)
                .await?;
        free = free && !row && !hub_stream_named(&mut tx, m).await?;
    }
    let facts = Facts {
        ip: &r.peer_ip,
        name: &r.name,
        mountpoint: mp.as_deref(),
        mountpoint_free: free,
        lat: r.lat,
        lon: r.lon,
        auto_today: all,
        auto_today_ip: mine,
    };
    let mp = match decide(p, &facts) {
        Ok(mp) => mp,
        Err(why) => {
            sqlx::query("UPDATE pairing_requests SET auto_checks = $2 WHERE id = $1")
                .bind(id)
                .bind(json!({ "accepted": false, "reasons": why }))
                .execute(&mut *tx)
                .await?;
            tx.commit().await?;
            return Ok(None);
        }
    };
    let scopes: Vec<String> = DEFAULT_SCOPES.iter().map(|s| s.to_string()).collect();
    let pairs: Vec<(Option<String>, String)> = names
        .iter()
        .enumerate()
        .map(|(i, m)| (r.pipelines.get(i).cloned(), m.clone()))
        .collect();
    let links = super::pairing::link_bases(&mut tx, &pairs, true, r.lat, r.lon, &scopes, 0)
        .await
        .map_err(|e| anyhow::anyhow!("{e:?}"))?;
    let token = links[0]["token"].as_str().unwrap_or_default().to_string();
    let token_id = links[0]["token_id"]
        .as_str()
        .unwrap_or_default()
        .to_string();
    let checks = json!({ "accepted": true, "checks": {
        "zone": p.zone.is_some(), "exclusions": p.exclusions.len(),
        "auto_today": all, "auto_today_ip": mine,
        "max_per_day": p.max_per_day, "max_per_ip_per_day": p.max_per_ip_per_day } });
    let n = sqlx::query(
        "UPDATE pairing_requests SET state = 'accepted', mountpoint = $2, token = $3, token_id = $4, scopes = $5,
                decided_by = 'validation automatique', decided_how = 'auto', decided_at = now(),
                created_base = true, auto_checks = $6, links = $7, updated_at = now()
          WHERE id = $1 AND state = 'pending' AND expires_at > clock_timestamp()",
    )
    .bind(id)
    .bind(&mp)
    .bind(&token)
    .bind(&token_id)
    .bind(&scopes)
    .bind(&checks)
    .bind(Value::Array(links.clone()))
    .execute(&mut *tx)
    .await?
    .rows_affected();
    if n != 1 {
        return Ok(None); // la transaction est abandonnée : ni base ni jeton
    }
    sqlx::query("INSERT INTO moderation_log (action, target, details) VALUES ('pairing_auto_accepted', $1, $2)")
        .bind(&mp)
        .bind(json!({ "id": id, "ip": r.peer_ip, "name": r.name, "token_id": token_id }))
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    Ok(Some(mp))
}

/// État, décideur, jeton, base et « base créée par cette demande ».
type CancelRow = (String, Option<String>, Option<String>, Option<String>, bool);

#[derive(Deserialize, Default)]
pub struct Cancel {
    reason: Option<String>,
}

/// `POST /pairing/{id}/cancel` (opérateur) : annule une validation automatique. Le jeton de la
/// Station est révoqué ; la base créée pour l'occasion, encore en validation, est archivée ; la
/// Station lit « refusée : motif ». Journalisé ; la validation annulée compte toujours dans les
/// plafonds du jour (une suite de demandes annulées ne rouvre pas la porte).
pub async fn cancel(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
    body: axum::body::Bytes,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let b: Cancel = if body.is_empty() {
        Cancel::default()
    } else {
        serde_json::from_slice(&body)
            .map_err(|_| ApiError::BadRequest("corps attendu : {\"reason\": \"…\"}".into()))?
    };
    let reason = clean_reason(b.reason.as_deref())
        .unwrap_or_else(|| "validation automatique annulée par l'administrateur".into());
    let mut tx = st.pool.begin().await?;
    let row: Option<CancelRow> = sqlx::query_as(
        "SELECT state, decided_how, token_id, mountpoint, created_base FROM pairing_requests WHERE id = $1 FOR UPDATE",
    )
    .bind(&id)
    .fetch_optional(&mut *tx)
    .await?;
    let Some((state, how, token_id, mp, created)) = row else {
        return Err(ApiError::NotFound);
    };
    if how.as_deref() != Some("auto") || !matches!(state.as_str(), "accepted" | "done") {
        return Err(ApiError::Conflict(
            "seule une validation automatique encore en place s'annule ici".into(),
        ));
    }
    if let Some(t) = &token_id {
        sqlx::query("UPDATE station_tokens SET revoked_at = now() WHERE token_id = $1 AND revoked_at IS NULL")
            .bind(t)
            .execute(&mut *tx)
            .await?;
    }
    // Plusieurs récepteurs (11/11) : chaque jeton révoqué, chaque base créée archivée.
    sqlx::query(
        "UPDATE station_tokens SET revoked_at = now() WHERE revoked_at IS NULL AND token_id IN
           (SELECT l->>'token_id' FROM pairing_requests, jsonb_array_elements(COALESCE(links, '[]'::jsonb)) l WHERE id = $1)",
    )
    .bind(&id)
    .execute(&mut *tx)
    .await?;
    sqlx::query(
        "UPDATE bases SET state = 'archived' WHERE state = 'validation' AND mountpoint IN
           (SELECT l->>'mountpoint' FROM pairing_requests, jsonb_array_elements(COALESCE(links, '[]'::jsonb)) l
             WHERE id = $1 AND (l->>'created')::boolean)",
    )
    .bind(&id)
    .execute(&mut *tx)
    .await?;
    if let (true, Some(m)) = (created, &mp) {
        sqlx::query(
            "UPDATE bases SET state = 'archived' WHERE mountpoint = $1 AND state = 'validation'",
        )
        .bind(m)
        .execute(&mut *tx)
        .await?;
    }
    sqlx::query(
        "UPDATE pairing_requests SET state = 'refused', token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), reason = $2, decided_by = $3,
                updated_at = now() WHERE id = $1",
    )
    .bind(&id)
    .bind(&reason)
    .bind(&u.name)
    .execute(&mut *tx)
    .await?;
    sqlx::query("INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'pairing_auto_cancelled', $2, $3)")
        .bind(u.id)
        .bind(mp.as_deref().unwrap_or(""))
        .bind(json!({ "id": id, "token_id": token_id, "reason": reason }))
        .execute(&mut *tx)
        .await?;
    tx.commit().await?;
    let _ = crate::castercfg::sync(&st.pool, &st.cfg, &st.mapi).await;
    alerts::resolve(&st.pool, &format!("pairing-auto:{id}")).await;
    Ok(Json(json!({ "cancelled": true, "reason": reason })))
}

/// Motif saisi par l'administrateur : une ligne, 300 caractères au plus ; vide → `None`.
pub(super) fn clean_reason(s: Option<&str>) -> Option<String> {
    let r: String = s
        .unwrap_or_default()
        .chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .take(300)
        .collect();
    let r = r.trim().to_string();
    (!r.is_empty()).then_some(r)
}

/// Phrase rendue à la Station pour chaque état (contrat de l'appairage, champ `message`).
pub fn station_message(state: &str, how: Option<&str>, reason: Option<&str>) -> String {
    match (state, how) {
        ("opened", _) => "demande reçue : en attente du code".into(),
        ("pending", _) => "en attente de validation par l'administrateur".into(),
        ("accepted" | "done", Some("auto")) => "validée automatiquement".into(),
        ("accepted" | "done", _) => "validée par l'administrateur".into(),
        ("refused", _) => format!("refusée : {}", reason.unwrap_or("sans motif donné")),
        ("expired", _) => "expirée : relancer la demande".into(),
        (s, _) => s.to_string(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn on() -> AutoPolicy {
        AutoPolicy {
            enabled: true,
            ..AutoPolicy::default()
        }
    }
    fn facts() -> Facts<'static> {
        Facts {
            ip: "203.0.113.7",
            name: "Station de Lussas",
            mountpoint: Some("LUSSAS"),
            mountpoint_free: true,
            lat: Some(44.61),
            lon: Some(4.47),
            ..Facts::default()
        }
    }

    #[test]
    fn desactivee_par_defaut() {
        let p = AutoPolicy::default();
        assert!(!p.enabled);
        assert_eq!(
            decide(&p, &facts()),
            Err(vec!["validation automatique désactivée".to_string()])
        );
        // Réglage illisible ou absent : désactivé aussi (désérialisation partielle → défauts).
        let p: AutoPolicy = serde_json::from_value(json!({})).unwrap();
        assert!(!p.enabled);
    }

    #[test]
    fn acceptee_quand_tout_tient() {
        let mut p = on();
        p.zone = Some(Zone {
            lat: 44.9,
            lon: 4.9,
            radius_km: 100.0,
        });
        p.exclusions = vec!["198.51.100.".into(), "essai".into()];
        assert_eq!(decide(&p, &facts()), Ok("LUSSAS".to_string()));
    }

    #[test]
    fn refusee_hors_criteres() {
        let p = on();
        // Base existante : jamais automatique.
        let f = Facts {
            mountpoint_free: false,
            ..facts()
        };
        assert!(decide(&p, &f).unwrap_err()[0].contains("déjà pris"));
        // Pas de nom proposé, ou nom invalide.
        for m in [None, Some("pas valable !")] {
            let f = Facts {
                mountpoint: m,
                ..facts()
            };
            assert!(decide(&p, &f).unwrap_err()[0].contains("nom de base"));
        }
        // Hors zone, ou position absente avec une zone réglée.
        let mut z = on();
        z.zone = Some(Zone {
            lat: 48.85,
            lon: 2.35,
            radius_km: 50.0,
        });
        assert!(decide(&z, &facts()).unwrap_err()[0].contains("hors de la zone"));
        let f = Facts {
            lat: None,
            ..facts()
        };
        assert!(decide(&z, &f).unwrap_err()[0].contains("position approchée absente"));
        // Plafonds.
        let f = Facts {
            auto_today: 3,
            ..facts()
        };
        assert!(decide(&p, &f).unwrap_err()[0].contains("plafond du jour"));
        let f = Facts {
            auto_today_ip: 1,
            ..facts()
        };
        assert!(decide(&p, &f).unwrap_err()[0].contains("plafond de l'adresse"));
    }

    #[test]
    fn exclusions_adresse_nom_base() {
        for rule in ["203.0.113.", "LUSSAS", "lussas", "station de"] {
            let mut p = on();
            p.exclusions = vec![rule.into()];
            let e = decide(&p, &facts()).unwrap_err();
            assert_eq!(e.len(), 1, "{rule} : {e:?}");
            assert!(e[0].contains("exclue"), "{rule}");
        }
        let mut p = on();
        p.exclusions = vec!["  ".into(), "203.0.114.".into()];
        assert!(decide(&p, &facts()).is_ok());
    }

    #[test]
    fn bornes_du_reglage() {
        assert!(on().check().is_ok());
        for bad in [
            AutoPolicy {
                max_per_day: 0,
                ..on()
            },
            AutoPolicy {
                max_per_ip_per_day: 11,
                ..on()
            },
            AutoPolicy {
                zone: Some(Zone {
                    lat: 95.0,
                    lon: 0.0,
                    radius_km: 10.0,
                }),
                ..on()
            },
            AutoPolicy {
                zone: Some(Zone {
                    lat: 45.0,
                    lon: 0.0,
                    radius_km: 0.0,
                }),
                ..on()
            },
        ] {
            assert!(bad.check().is_err(), "{bad:?}");
        }
    }

    #[test]
    fn distance() {
        // Paris – Lyon ≈ 392 km.
        let d = distance_km(48.8566, 2.3522, 45.764, 4.8357);
        assert!((d - 392.0).abs() < 5.0, "{d}");
    }

    #[test]
    fn phrases_pour_la_station() {
        assert_eq!(
            station_message("pending", None, None),
            "en attente de validation par l'administrateur"
        );
        assert_eq!(
            station_message("accepted", Some("auto"), None),
            "validée automatiquement"
        );
        assert_eq!(
            station_message("done", Some("admin"), None),
            "validée par l'administrateur"
        );
        assert_eq!(
            station_message("refused", Some("admin"), Some("base inconnue")),
            "refusée : base inconnue"
        );
        assert_eq!(clean_reason(Some("  \n ")), None);
        assert_eq!(clean_reason(Some(" doublon\n")).as_deref(), Some("doublon"));
    }
}
