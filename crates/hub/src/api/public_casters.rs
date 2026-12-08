//! Public caster catalogue and audited desired-state changes. No host commands.
use crate::{
    auth::{AuthUser, Role},
    error::{ApiError, ApiResult, Body},
    state::AppState,
};
use axum::{
    extract::{Path, Query, State},
    http::HeaderMap,
    Json,
};
use serde::Deserialize;
use serde_json::{json, Value};
use std::collections::HashSet;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Create {
    domain: String,
    plain_port: i32,
    tls_port: i32,
    contact_email: String,
}

fn validate(c: &Create) -> ApiResult<()> {
    let host = &c.domain;
    if host.len() > 253
        || !host.contains('.')
        || host.parse::<std::net::IpAddr>().is_ok()
        || host.split('.').any(|s| {
            s.is_empty()
                || s.len() > 63
                || s.starts_with('-')
                || s.ends_with('-')
                || !s
                    .bytes()
                    .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-')
        })
        || !(1024..=65535).contains(&c.plain_port)
        || !(1..=65535).contains(&c.tls_port)
        || c.tls_port == 80
        || c.plain_port == c.tls_port
    {
        return Err(ApiError::BadRequest(
            "domaine DNS minuscule et ports distincts valides requis".into(),
        ));
    }
    let email = &c.contact_email;
    if email.len() > 254
        || email.bytes().any(|b| !b.is_ascii_graphic())
        || email.matches('@').count() != 1
        || email.starts_with('@')
        || !email
            .rsplit('@')
            .next()
            .is_some_and(|s| s.contains('.') && !s.starts_with('.') && !s.ends_with('.'))
    {
        return Err(ApiError::BadRequest(
            "adresse de contact valide requise".into(),
        ));
    }
    Ok(())
}

async fn lock(tx: &mut sqlx::Transaction<'_, sqlx::Postgres>) -> ApiResult<()> {
    sqlx::query("SELECT pg_advisory_xact_lock(8162,1)")
        .execute(&mut **tx)
        .await?;
    Ok(())
}
async fn audit(
    tx: &mut sqlx::Transaction<'_, sqlx::Postgres>,
    actor: i64,
    action: &str,
    id: &str,
    detail: Value,
) -> ApiResult<()> {
    sqlx::query(
        "INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),$2,$3,$4)",
    )
    .bind(actor)
    .bind(action)
    .bind(id)
    .bind(detail)
    .execute(&mut **tx)
    .await?;
    Ok(())
}

pub async fn list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let casters:Vec<Value>=sqlx::query_scalar("SELECT to_jsonb(c) || jsonb_build_object('mountpoint_count',(SELECT count(*) FROM public_caster_mountpoints m WHERE m.caster_id=c.id)) FROM public_casters c WHERE observed_state<>'removed' ORDER BY c.domain LIMIT 64")
        .fetch_all(&st.pool).await?;
    Ok(Json(json!({"casters":casters})))
}

pub async fn readiness(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
) -> ApiResult<Json<crate::public_caster_snapshot::Readiness>> {
    u.require(Role::Operator)?;
    let exists: bool =
        sqlx::query_scalar("SELECT EXISTS(SELECT 1 FROM public_casters WHERE id=$1)")
            .bind(&id)
            .fetch_one(&st.pool)
            .await?;
    if !exists {
        return Err(ApiError::NotFound);
    }
    Ok(Json(
        crate::public_caster_snapshot::load(&st.pool, &id)
            .await?
            .readiness(),
    ))
}

/// Configured destinations only: an association never proves listener readiness.
pub async fn for_base(
    State(st): State<AppState>,
    u: AuthUser,
    Path(mp): Path<String>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let exists: bool = sqlx::query_scalar("SELECT EXISTS(SELECT 1 FROM bases WHERE mountpoint=$1)")
        .bind(&mp)
        .fetch_one(&st.pool)
        .await?;
    if !exists {
        return Err(ApiError::NotFound);
    }
    let casters: Vec<Value> = sqlx::query_scalar(
        "SELECT jsonb_build_object('id',c.id,'domain',c.domain,'plain_port',c.plain_port,
        'tls_port',c.tls_port,'desired_state',c.desired_state,'observed_state',c.observed_state,
        'revision',c.revision,'applied_revision',c.applied_revision)
        FROM public_casters c JOIN public_caster_mountpoints m ON m.caster_id=c.id
        WHERE m.mountpoint=$1 AND c.observed_state<>'removed' ORDER BY c.domain LIMIT 64",
    )
    .bind(&mp)
    .fetch_all(&st.pool)
    .await?;
    Ok(Json(json!({"mountpoint":mp,"casters":casters})))
}

pub async fn create(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Body(c): Body<Create>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    validate(&c)?;
    let mut tx = st.pool.begin().await?;
    lock(&mut tx).await?;
    let count: i64 =
        sqlx::query_scalar("SELECT count(*) FROM public_casters WHERE observed_state<>'removed'")
            .fetch_one(&mut *tx)
            .await?;
    if count >= 64 {
        return Err(ApiError::Conflict("limite de 64 casters atteinte".into()));
    }
    let collision:bool=sqlx::query_scalar("SELECT EXISTS(SELECT 1 FROM public_casters WHERE plain_port=$1 OR tls_port=$1 OR plain_port=$2)")
        .bind(c.plain_port).bind(c.tls_port).fetch_one(&mut *tx).await?;
    if collision {
        return Err(ApiError::Conflict(
            "port déjà réservé ; le port clair doit être propre à chaque caster".into(),
        ));
    }
    let id = format!("pc_{}", crate::auth::random_token(24));
    sqlx::query("INSERT INTO public_casters(id,domain,plain_port,tls_port,contact_email) VALUES($1,$2,$3,$4,$5)")
        .bind(&id).bind(&c.domain).bind(c.plain_port).bind(c.tls_port).bind(&c.contact_email).execute(&mut *tx).await?;
    audit(
        &mut tx,
        u.id,
        "public_caster_created",
        &id,
        json!({"revision":1}),
    )
    .await?;
    tx.commit().await?;
    Ok(Json(
        json!({"id":id,"revision":1,"desired_state":"suspended","observed_state":"unconfigured"}),
    ))
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ActionKind {
    Enable,
    Suspend,
    Remove,
    Renew,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Action {
    expected_revision: i64,
    action: ActionKind,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Members {
    expected_revision: i64,
    mountpoints: Vec<String>,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct MembersPage {
    after: Option<String>,
}
pub async fn list_members(
    State(st): State<AppState>,
    u: AuthUser,
    Path(id): Path<String>,
    Query(p): Query<MembersPage>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Operator)?;
    let after = p.after.unwrap_or_default();
    if after.len() > 100 {
        return Err(ApiError::BadRequest("curseur invalide".into()));
    }
    let mut tx = st.pool.begin().await?;
    let revision: i64 =
        sqlx::query_scalar("SELECT revision FROM public_casters WHERE id=$1 FOR SHARE")
            .bind(&id)
            .fetch_one(&mut *tx)
            .await?;
    let mut rows:Vec<String>=sqlx::query_scalar("SELECT mountpoint FROM public_caster_mountpoints WHERE caster_id=$1 AND mountpoint>$2 ORDER BY mountpoint LIMIT 101")
        .bind(&id).bind(after).fetch_all(&mut *tx).await?;
    tx.commit().await?;
    let next = if rows.len() > 100 {
        rows.truncate(100);
        rows.last().cloned()
    } else {
        None
    };
    Ok(Json(
        json!({"revision":revision,"mountpoints":rows,"next":next}),
    ))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct DnsAccess {
    expected_revision: i64,
    credential_id: Option<String>,
}

pub async fn dns_access(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Path(id): Path<String>,
    Body(v): Body<DnsAccess>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    let mut tx = st.pool.begin().await?;
    // Same lock as deletion: an access cannot disappear between validation and binding.
    sqlx::query("SELECT pg_advisory_xact_lock(8165,1)")
        .execute(&mut *tx)
        .await?;
    revision(&mut tx, &id, v.expected_revision).await?;
    if let Some(ref credential) = v.credential_id {
        let zone: Option<String> =
            sqlx::query_scalar("SELECT zone FROM dns_credentials WHERE id=$1")
                .bind(credential)
                .fetch_optional(&mut *tx)
                .await?;
        let zone = zone.ok_or_else(|| ApiError::BadRequest("accès DNS absent".into()))?;
        let domain: String = sqlx::query_scalar("SELECT domain FROM public_casters WHERE id=$1")
            .bind(&id)
            .fetch_one(&mut *tx)
            .await?;
        if domain != zone && !domain.ends_with(&format!(".{zone}")) {
            return Err(ApiError::BadRequest(
                "zone DNS incompatible avec le domaine".into(),
            ));
        }
    }
    let next:i64=sqlx::query_scalar("UPDATE public_casters SET dns_credential_id=$2,revision=revision+1,updated_at=now() WHERE id=$1 RETURNING revision").bind(&id).bind(&v.credential_id).fetch_one(&mut *tx).await?;
    audit(
        &mut tx,
        u.id,
        "public_caster_dns_access_changed",
        &id,
        json!({"credential_id":v.credential_id,"revision":next}),
    )
    .await?;
    tx.commit().await?;
    Ok(Json(
        json!({"revision":next,"accepted":true,"applied":false}),
    ))
}

async fn revision(
    tx: &mut sqlx::Transaction<'_, sqlx::Postgres>,
    id: &str,
    expected: i64,
) -> ApiResult<()> {
    let current: Option<(i64, String)> =
        sqlx::query_as("SELECT revision,desired_state FROM public_casters WHERE id=$1 FOR UPDATE")
            .bind(id)
            .fetch_optional(&mut **tx)
            .await?;
    let (version, desired) = current.ok_or(ApiError::NotFound)?;
    if expected < 1 || version != expected || desired == "absent" {
        return Err(ApiError::Conflict(
            "configuration modifiée ou suppression demandée ; actualisez la page".into(),
        ));
    }
    Ok(())
}

pub async fn action(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Path(id): Path<String>,
    Body(a): Body<Action>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    let mut tx = st.pool.begin().await?;
    lock(&mut tx).await?;
    revision(&mut tx, &id, a.expected_revision).await?;
    let (desired, renew, label) = match a.action {
        ActionKind::Enable => (Some("enabled"), false, "enable"),
        ActionKind::Suspend => (Some("suspended"), false, "suspend"),
        ActionKind::Remove => (Some("absent"), false, "remove"),
        ActionKind::Renew => (None, true, "renew"),
    };
    let next:i64=sqlx::query_scalar("UPDATE public_casters SET desired_state=COALESCE($2,desired_state),renewal_requested=$3,revision=revision+1,updated_at=now() WHERE id=$1 RETURNING revision")
        .bind(&id).bind(desired).bind(renew).fetch_one(&mut *tx).await?;
    audit(
        &mut tx,
        u.id,
        "public_caster_requested",
        &id,
        json!({"action":label,"revision":next}),
    )
    .await?;
    tx.commit().await?;
    Ok(Json(
        json!({"revision":next,"accepted":true,"applied":false}),
    ))
}

pub async fn members(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Path(id): Path<String>,
    Body(m): Body<Members>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    if m.mountpoints.len() > 10000
        || m.mountpoints
            .iter()
            .any(|s| !crate::castercfg::valid_mountpoint(s))
        || m.mountpoints.iter().collect::<HashSet<_>>().len() != m.mountpoints.len()
    {
        return Err(ApiError::BadRequest(
            "liste de points de montage invalide ou dupliquée".into(),
        ));
    }
    let mut tx = st.pool.begin().await?;
    lock(&mut tx).await?;
    revision(&mut tx, &id, m.expected_revision).await?;
    sqlx::query("DELETE FROM public_caster_mountpoints WHERE caster_id=$1")
        .bind(&id)
        .execute(&mut *tx)
        .await?;
    sqlx::query(
        "INSERT INTO public_caster_mountpoints(caster_id,mountpoint) SELECT $1,unnest($2::text[])",
    )
    .bind(&id)
    .bind(&m.mountpoints)
    .execute(&mut *tx)
    .await?;
    let next:i64=sqlx::query_scalar("UPDATE public_casters SET revision=revision+1,updated_at=now() WHERE id=$1 RETURNING revision").bind(&id).fetch_one(&mut *tx).await?;
    audit(
        &mut tx,
        u.id,
        "public_caster_members_changed",
        &id,
        json!({"count":m.mountpoints.len(),"revision":next}),
    )
    .await?;
    tx.commit().await?;
    Ok(Json(
        json!({"revision":next,"accepted":true,"applied":false}),
    ))
}

#[cfg(test)]
mod tests {
    use super::*;
    fn sample() -> Create {
        Create {
            domain: "caster.example.org".into(),
            plain_port: 2101,
            tls_port: 443,
            contact_email: "admin@example.org".into(),
        }
    }
    #[test]
    fn public_caster_rejects_injection_and_ambiguous_endpoints() {
        assert!(validate(&sample()).is_ok());
        for domain in [
            "127.0.0.1",
            "example",
            "*.example.org",
            "bad;example.org",
            "x..example.org",
            "-x.example.org",
            "Caster.example.org",
            "user:pass@example.org",
        ] {
            let mut c = sample();
            c.domain = domain.into();
            assert!(validate(&c).is_err(), "{domain}");
        }
        for (plain, tls) in [(80, 443), (2101, 2101), (2101, 80), (65536, 443), (2101, 0)] {
            let mut c = sample();
            c.plain_port = plain;
            c.tls_port = tls;
            assert!(validate(&c).is_err());
        }
        for email in ["", "a@b", "a@@b.org", "a\r\n@example.org"] {
            let mut c = sample();
            c.contact_email = email.into();
            assert!(validate(&c).is_err());
        }
    }
    #[test]
    fn public_caster_unknown_actions_and_fields_are_refused() {
        assert!(
            serde_json::from_value::<Action>(json!({"expected_revision":1,"action":"shell"}))
                .is_err()
        );
        assert!(serde_json::from_value::<Action>(
            json!({"expected_revision":1,"action":"enable","command":"anything"})
        )
        .is_err());
    }
}
