//! Administrator-only credential inventory. Never returns encrypted or clear secrets.
use crate::{
    auth::{AuthUser, Role},
    error::{ApiError, ApiResult, Body},
    state::AppState,
};
use axum::{
    extract::{Path, State},
    http::HeaderMap,
    Json,
};
use serde::Deserialize;
use serde_json::{json, Value};
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Create {
    provider: String,
    zone: String,
    credentials: Value,
}
fn validate(v: &Create) -> ApiResult<()> {
    let valid_zone = v.zone.len() <= 253
        && v.zone.contains('.')
        && v.zone.split('.').all(|s| {
            !s.is_empty()
                && s.len() <= 63
                && !s.starts_with('-')
                && !s.ends_with('-')
                && s.bytes()
                    .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-')
        });
    let keys: &[&str] = match v.provider.as_str() {
        "cloudflare" => &["api_token"],
        "ovh" => &["application_key", "application_secret", "consumer_key"],
        _ => return Err(ApiError::BadRequest("fournisseur invalide".into())),
    };
    let fields = v
        .credentials
        .as_object()
        .ok_or_else(|| ApiError::BadRequest("identifiants invalides".into()))?;
    if !valid_zone
        || fields.len() != keys.len()
        || !keys.iter().all(|k| {
            fields.get(*k).and_then(Value::as_str).is_some_and(|s| {
                !s.is_empty() && s.len() <= 4096 && s.bytes().all(|b| b.is_ascii_graphic())
            })
        })
    {
        return Err(ApiError::BadRequest(
            "zone ou identifiants invalides".into(),
        ));
    }
    Ok(())
}
pub async fn list(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let rows:Vec<Value>=sqlx::query_scalar("SELECT jsonb_build_object('id',id,'provider',provider,'zone',zone,'revision',revision,'created_at',created_at,'access_verified',false,'checked_at',checked_at,'check_result',check_result) FROM dns_credentials ORDER BY provider,zone LIMIT 64").fetch_all(&st.pool).await?;
    Ok(Json(json!({"credentials":rows})))
}
pub async fn create(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Body(v): Body<Create>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    validate(&v)?;
    let id = format!("dns_{}", crate::auth::random_token(24));
    let identity = format!("{}:{}:{}", id, v.provider, v.zone);
    let sealed = crate::dns_vault::seal(
        &st.cfg.jwt_secret,
        &identity,
        &serde_json::to_vec(&v.credentials).map_err(anyhow::Error::from)?,
    )?;
    let mut tx = st.pool.begin().await?;
    sqlx::query("SELECT pg_advisory_xact_lock(8165,1)")
        .execute(&mut *tx)
        .await?;
    let count: i64 = sqlx::query_scalar("SELECT count(*) FROM dns_credentials")
        .fetch_one(&mut *tx)
        .await?;
    if count >= 64 {
        return Err(ApiError::Conflict("limite de 64 accès DNS atteinte".into()));
    }
    sqlx::query("INSERT INTO dns_credentials(id,provider,zone,sealed) VALUES($1,$2,$3,$4)")
        .bind(&id)
        .bind(&v.provider)
        .bind(&v.zone)
        .bind(sealed)
        .execute(&mut *tx)
        .await?;
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_created',$2,'{}')").bind(u.id).bind(&id).execute(&mut *tx).await?;
    tx.commit().await?;
    Ok(Json(json!({"id":id,"stored":true,"access_verified":false})))
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Remove {
    expected_revision: i64,
}
pub async fn remove(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Path(id): Path<String>,
    Body(v): Body<Remove>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    let mut tx = st.pool.begin().await?;
    sqlx::query("SELECT pg_advisory_xact_lock(8165,1)")
        .execute(&mut *tx)
        .await?;
    let used: bool = sqlx::query_scalar(
        "SELECT EXISTS(SELECT 1 FROM public_casters WHERE dns_credential_id=$1)",
    )
    .bind(&id)
    .fetch_one(&mut *tx)
    .await?;
    if used {
        return Err(ApiError::Conflict(
            "accès encore associé à un caster ; dissociez-le d’abord".into(),
        ));
    }
    let n = sqlx::query("DELETE FROM dns_credentials WHERE id=$1 AND revision=$2")
        .bind(&id)
        .bind(v.expected_revision)
        .execute(&mut *tx)
        .await?
        .rows_affected();
    if n != 1 {
        return Err(ApiError::Conflict("accès absent ou modifié".into()));
    }
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_removed',$2,'{}')").bind(u.id).bind(&id).execute(&mut *tx).await?;
    tx.commit().await?;
    Ok(Json(json!({"removed":true})))
}

/// Explicit administrator action; records intent before HTTP and never retries automatically.
pub async fn check(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Path(id): Path<String>,
    Body(v): Body<Remove>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    let mut tx = st.pool.begin().await?;
    let ticket = uuid::Uuid::new_v4().to_string();
    let row:Option<(String,String,String)>=sqlx::query_as("UPDATE dns_credentials SET check_ticket=$3,check_started_at=clock_timestamp(),checked_at=NULL,check_result='pending' WHERE id=$1 AND revision=$2 AND (check_started_at IS NULL OR check_started_at < clock_timestamp()-interval '60 seconds') RETURNING provider,zone,sealed")
        .bind(&id).bind(v.expected_revision).bind(&ticket).fetch_optional(&mut *tx).await?;
    let (provider, zone, sealed) = row.ok_or_else(|| {
        ApiError::Conflict("accès absent, modifié ou vérification récente".into())
    })?;
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_check_requested',$2,'{}')").bind(u.id).bind(&id).execute(&mut *tx).await?;
    tx.commit().await?;
    let identity = format!("{id}:{provider}:{zone}");
    let result = match crate::dns_vault::open(&st.cfg.jwt_secret, &identity, &sealed) {
        Ok(bytes) => match serde_json::from_slice::<Value>(&bytes) {
            Ok(credentials) => crate::dns_probe::check(&provider, &zone, &credentials).await,
            Err(_) => Err("invalid_credentials"),
        },
        Err(_) => Err("vault_unavailable"),
    };
    let code = result.err().unwrap_or("read_access_verified");
    let mut tx = st.pool.begin().await?;
    let n=sqlx::query("UPDATE dns_credentials SET checked_at=clock_timestamp(),check_result=$3 WHERE id=$1 AND revision=$2 AND check_result='pending' AND check_ticket=$4").bind(&id).bind(v.expected_revision).bind(code).bind(&ticket).execute(&mut *tx).await?.rows_affected();
    if n != 1 {
        return Err(ApiError::Conflict(
            "accès supprimé ou modifié pendant la vérification".into(),
        ));
    }
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_checked',$2,jsonb_build_object('result',$3::text))").bind(u.id).bind(&id).bind(code).execute(&mut *tx).await?;
    tx.commit().await?;
    Ok(Json(
        json!({"read_access_verified":code=="read_access_verified","result":code,"write_access_verified":false,"public_dns_verified":false}),
    ))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn dns_credentials_schema_is_closed() {
        let good = json!({"provider":"cloudflare","zone":"example.org","credentials":{"api_token":"fixture"}});
        let v: Create = serde_json::from_value(good.clone()).unwrap();
        assert!(validate(&v).is_ok());
        for bad in [
            json!({"api_token":"a\nb"}),
            json!({"api_token":"x","url":"http://host"}),
            json!({}),
        ] {
            let mut v: Create = serde_json::from_value(good.clone()).unwrap();
            v.credentials = bad;
            assert!(validate(&v).is_err());
        }
    }
}
