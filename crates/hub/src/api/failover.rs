//! Audited browser control. No caller evidence, no automatic retry after an uncertain result.
use crate::{
    auth::{AuthUser, Role},
    error::{ApiError, ApiResult, Body},
    state::AppState,
};
use axum::{extract::State, http::HeaderMap, Json};
use serde::Deserialize;
use serde_json::{json, Value};
fn safe_status(reply: Value) -> Option<Value> {
    let s = reply.get("status")?;
    let role = s.get("role")?.as_str()?;
    if !matches!(
        role,
        "standby" | "active" | "blocked" | "promoting" | "joining" | "unconfigured"
    ) {
        return None;
    }
    let generation = s.get("generation")?.as_u64()?;
    if generation > 9_007_199_254_740_991 {
        return None;
    }
    let revoked = s.get("authority_revoked")?.as_bool()?;
    Some(json!({"role":role,"generation":generation,"authority_revoked":revoked}))
}
pub async fn status(u: AuthUser) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    let s = crate::failover_control::request("status", None)
        .await
        .ok()
        .and_then(safe_status);
    Ok(Json(json!({"available":s.is_some(),"status":s})))
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Command {
    request_id: uuid::Uuid,
    command: String,
    expected_generation: u64,
}
pub async fn action(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Body(v): Body<Command>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    if !matches!(v.command.as_str(), "promote" | "rejoin")
        || v.expected_generation > 9_007_199_254_740_991
    {
        return Err(ApiError::BadRequest(
            "commande ou génération invalide".into(),
        ));
    }
    // A durable intent is mandatory, hence a read-only/unavailable DB refuses control.
    let mut tx = st.pool.begin().await?;
    let n=sqlx::query("INSERT INTO failover_requests(request_id,command,generation,actor,outcome) VALUES($1,$2,$3,$4,'pending') ON CONFLICT DO NOTHING")
        .bind(v.request_id).bind(&v.command).bind(v.expected_generation as i64).bind(u.id).execute(&mut *tx).await?.rows_affected();
    if n != 1 {
        return Err(ApiError::Conflict(
            "demande déjà enregistrée ; consulter l’état sans répéter la commande".into(),
        ));
    }
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'failover_requested',$2,jsonb_build_object('command',$3::text,'generation',$4::bigint))")
        .bind(u.id).bind(v.request_id.to_string()).bind(&v.command).bind(v.expected_generation as i64).execute(&mut *tx).await?;
    tx.commit().await?;
    let observed = crate::failover_control::request(&v.command, Some(v.expected_generation))
        .await
        .ok()
        .and_then(safe_status);
    let outcome = if observed.is_some() {
        "acknowledged"
    } else {
        "uncertain"
    };
    let mut tx = st.pool.begin().await?;
    sqlx::query(
        "UPDATE failover_requests SET outcome=$2,finished_at=clock_timestamp() WHERE request_id=$1",
    )
    .bind(v.request_id)
    .bind(outcome)
    .execute(&mut *tx)
    .await?;
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'failover_result',$2,jsonb_build_object('outcome',$3::text))").bind(u.id).bind(v.request_id.to_string()).bind(outcome).execute(&mut *tx).await?;
    tx.commit().await?;
    Ok(Json(
        json!({"request_id":v.request_id,"outcome":outcome,"status":observed,"retry_allowed":false}),
    ))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn failover_browser_status_is_allowlisted() {
        let good = json!({"status":{"role":"standby","generation":1,"authority_revoked":false,"secret":"NEVER"}});
        assert!(!safe_status(good.clone())
            .unwrap()
            .to_string()
            .contains("NEVER"));
        for field in ["generation", "role", "authority_revoked"] {
            let mut bad = good.clone();
            bad["status"][field] = Value::Null;
            assert!(safe_status(bad).is_none());
        }
        let mut bad = good;
        bad["status"]["generation"] = json!(9007199254740992u64);
        assert!(safe_status(bad).is_none());
    }
}
