//! Desired local Ginan resource budget; saving is never reported as applied.
use crate::{
    auth::{AuthUser, Role},
    error::{ApiError, ApiResult, Body},
    state::AppState,
};
use axum::{extract::State, http::HeaderMap, Json};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::collections::BTreeSet;

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Budget {
    expected_revision: i64,
    cpus: f64,
    memory_mib: u64,
    cpuset: Vec<u32>,
    confirmed: bool,
}

fn validate(b: &Budget, capacity: &Value) -> ApiResult<()> {
    let fail = || {
        ApiError::BadRequest(
            "répartition invalide : conserver au moins un cœur et 2 Gio pour Hub/caster".into(),
        )
    };
    let online: Vec<u32> = capacity["online_cpu_ids"]
        .as_array()
        .ok_or_else(fail)?
        .iter()
        .map(|v| {
            v.as_u64()
                .and_then(|x| u32::try_from(x).ok())
                .ok_or_else(fail)
        })
        .collect::<Result<_, _>>()?;
    let online: BTreeSet<_> = online.into_iter().collect();
    let memory = capacity["memory_bytes"].as_u64().ok_or_else(fail)?;
    let chosen: BTreeSet<_> = b.cpuset.iter().copied().collect();
    if !b.confirmed
        || b.expected_revision < 0
        || online.len() < 2
        || online.len() > 4096
        || !b.cpus.is_finite()
        || b.cpus < 0.1
        || b.cpus > online.len() as f64 - 1.0
        || b.memory_mib < 256
        || b.memory_mib
            .checked_mul(1024 * 1024)
            .and_then(|m| m.checked_add(2 * 1024 * 1024 * 1024))
            .is_none_or(|m| m > memory)
        || b.cpuset.len() > 4096
        || chosen.len() != b.cpuset.len()
        || !chosen.is_subset(&online)
        || (!chosen.is_empty() && (chosen.len() >= online.len() || b.cpus > chosen.len() as f64))
    {
        return Err(fail());
    }
    Ok(())
}

async fn observation(st: &AppState) -> ApiResult<Option<Value>> {
    Ok(sqlx::query_scalar("SELECT jsonb_build_object('at',at,'capacity',data->'capacity','services',data->'containers','fresh',at<=now() AND at>now()-interval '120 seconds') FROM host_metrics ORDER BY at DESC LIMIT 1").fetch_optional(&st.pool).await?)
}

async fn controller_status() -> Option<Value> {
    let r = crate::local_control::request_at(
        "HOST_MAINTENANCE_SOCKET",
        json!({"command":"resource_status"}),
    )
    .await
    .ok()?;
    let v = r.get("status")?;
    let phase = v.get("phase")?.as_str()?;
    if !matches!(
        phase,
        "idle" | "intent" | "recreating" | "starting" | "applied" | "uncertain"
    ) {
        return None;
    }
    let revision = v.get("revision").and_then(Value::as_u64).unwrap_or(0);
    if revision > 9_007_199_254_740_991 {
        return None;
    }
    Some(
        json!({"phase":phase,"revision":revision,"available":v.get("available")==Some(&Value::Bool(true))}),
    )
}

pub async fn get(State(st): State<AppState>, u: AuthUser) -> ApiResult<Json<Value>> {
    u.require_staff()?;
    let policy: Value = sqlx::query_scalar("SELECT to_jsonb(r) FROM resource_policy r WHERE id=1")
        .fetch_one(&st.pool)
        .await?;
    let controller = controller_status().await;
    let available = controller.as_ref().is_some_and(|v| {
        v["available"] == true
            && matches!(v["phase"].as_str(), Some("idle" | "applied"))
            && policy["revision"]
                .as_i64()
                .zip(v["revision"].as_i64())
                .is_some_and(|(desired, applied)| desired > applied)
    });
    let application:Option<Value>=sqlx::query_scalar("SELECT jsonb_build_object('request_id',request_id,'revision',revision,'outcome',outcome) FROM resource_applications ORDER BY created_at DESC LIMIT 1").fetch_optional(&st.pool).await?;
    let available = available
        && !application
            .as_ref()
            .is_some_and(|v| matches!(v["outcome"].as_str(), Some("pending" | "uncertain")));
    Ok(Json(
        json!({"policy":policy,"controller":controller,"application":application,"observation":observation(&st).await?,"application_available":available,
        "scope":"local_host_only","reserved_cpu":1,"reserved_memory_mib":2048}),
    ))
}

pub async fn save(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Body(b): Body<Budget>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    let obs = observation(&st)
        .await?
        .ok_or_else(|| ApiError::Conflict("observation machine absente".into()))?;
    if obs["fresh"] != true {
        return Err(ApiError::Conflict("observation machine périmée".into()));
    }
    validate(&b, &obs["capacity"])?;
    let desired =
        json!({"service":"ginan","cpus":b.cpus,"memory_mib":b.memory_mib,"cpuset":b.cpuset});
    let mut tx = st.pool.begin().await?;
    sqlx::query("SELECT id FROM resource_policy WHERE id=1 FOR UPDATE")
        .execute(&mut *tx)
        .await?;
    let busy:bool=sqlx::query_scalar("SELECT EXISTS(SELECT 1 FROM resource_applications WHERE outcome IN ('pending','uncertain'))").fetch_one(&mut *tx).await?;
    if busy {
        return Err(ApiError::Conflict(
            "application en cours ou incertaine ; réconciliation requise".into(),
        ));
    }
    let revision:Option<i64>=sqlx::query_scalar("UPDATE resource_policy SET desired=$1,revision=revision+1,updated_by=NULLIF($2,0),updated_at=now() WHERE id=1 AND revision=$3 RETURNING revision")
        .bind(&desired).bind(u.id).bind(b.expected_revision).fetch_optional(&mut *tx).await?;
    let revision = revision
        .ok_or_else(|| ApiError::Conflict("révision modifiée, relire avant confirmation".into()))?;
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.desired','ginan',$2)")
        .bind(u.id).bind(json!({"revision":revision,"desired":desired,"applied":false})).execute(&mut *tx).await?;
    tx.commit().await?;
    Ok(Json(
        json!({"accepted":true,"revision":revision,"applied":false,"application_available":false}),
    ))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Apply {
    request_id: uuid::Uuid,
    expected_revision: i64,
    confirmed: bool,
}

pub async fn apply(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Body(b): Body<Apply>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    if !b.confirmed || b.expected_revision < 1 {
        return Err(ApiError::BadRequest(
            "confirmation et révision requises".into(),
        ));
    }
    let c = controller_status()
        .await
        .ok_or_else(|| ApiError::Conflict("contrôleur local indisponible".into()))?;
    if c["available"] != true || !matches!(c["phase"].as_str(), Some("idle" | "applied")) {
        return Err(ApiError::Conflict(
            "réconciliation du contrôleur requise".into(),
        ));
    }
    let mut tx = st.pool.begin().await?;
    let desired: Option<Value> = sqlx::query_scalar(
        "SELECT desired FROM resource_policy WHERE id=1 AND revision=$1 FOR UPDATE",
    )
    .bind(b.expected_revision)
    .fetch_optional(&mut *tx)
    .await?;
    let desired = desired.ok_or_else(|| ApiError::Conflict("révision modifiée".into()))?;
    let obs = observation(&st)
        .await?
        .ok_or_else(|| ApiError::Conflict("observation absente".into()))?;
    if obs["fresh"] != true {
        return Err(ApiError::Conflict("observation périmée".into()));
    }
    let budget = Budget {
        expected_revision: b.expected_revision,
        confirmed: true,
        cpus: serde_json::from_value(desired["cpus"].clone())
            .map_err(|_| ApiError::Conflict("budget invalide".into()))?,
        memory_mib: serde_json::from_value(desired["memory_mib"].clone())
            .map_err(|_| ApiError::Conflict("budget invalide".into()))?,
        cpuset: serde_json::from_value(desired["cpuset"].clone())
            .map_err(|_| ApiError::Conflict("budget invalide".into()))?,
    };
    validate(&budget, &obs["capacity"])?;
    let busy:bool=sqlx::query_scalar("SELECT EXISTS(SELECT 1 FROM resource_applications WHERE outcome IN ('pending','uncertain'))").fetch_one(&mut *tx).await?;
    if busy {
        return Err(ApiError::Conflict("application à réconcilier".into()));
    }
    let n=sqlx::query("INSERT INTO resource_applications(request_id,revision,actor,outcome) VALUES($1,$2,$3,'pending') ON CONFLICT DO NOTHING").bind(b.request_id).bind(b.expected_revision).bind(u.id).execute(&mut *tx).await?.rows_affected();
    if n != 1 {
        return Err(ApiError::Conflict(
            "demande déjà enregistrée ; ne pas répéter".into(),
        ));
    }
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.apply_requested','ginan',$2)").bind(u.id).bind(json!({"request_id":b.request_id,"revision":b.expected_revision})).execute(&mut *tx).await?;
    tx.commit().await?;
    let response=crate::local_control::request_at("HOST_MAINTENANCE_SOCKET",json!({"command":"resource_apply","revision":b.expected_revision,"budget":{"cpus":budget.cpus,"memory_mib":budget.memory_mib,"cpuset":budget.cpuset}})).await;
    let applied = response.ok().is_some_and(|r| {
        r["status"]["phase"] == "applied"
            && r["status"]["revision"] == b.expected_revision
            && r["status"]["publication_allowed"] == false
            && r["status"]["budget"]
                == json!({"cpus":budget.cpus,"memory_mib":budget.memory_mib,"cpuset":budget.cpuset})
    });
    let outcome = if applied { "applied" } else { "uncertain" };
    let mut tx = st.pool.begin().await?;
    sqlx::query("UPDATE resource_applications SET outcome=$2,finished_at=clock_timestamp() WHERE request_id=$1").bind(b.request_id).bind(outcome).execute(&mut *tx).await?;
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.apply_result','ginan',$2)").bind(u.id).bind(json!({"request_id":b.request_id,"outcome":outcome})).execute(&mut *tx).await?;
    tx.commit().await?;
    Ok(Json(
        json!({"request_id":b.request_id,"revision":b.expected_revision,"outcome":outcome,"applied":applied,"retry_allowed":false}),
    ))
}

pub async fn reconcile(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Body(b): Body<Apply>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    super::mfa::step_up(&st, &u, &h).await?;
    if !b.confirmed || b.expected_revision < 1 {
        return Err(ApiError::BadRequest("confirmation requise".into()));
    }
    let mut tx = st.pool.begin().await?;
    let desired: Option<Value> = sqlx::query_scalar(
        "SELECT desired FROM resource_policy WHERE id=1 AND revision=$1 FOR UPDATE",
    )
    .bind(b.expected_revision)
    .fetch_optional(&mut *tx)
    .await?;
    let desired = desired.ok_or_else(|| ApiError::Conflict("révision modifiée".into()))?;
    let outcome: Option<String> = sqlx::query_scalar(
        "SELECT outcome FROM resource_applications WHERE request_id=$1 AND revision=$2 FOR UPDATE",
    )
    .bind(b.request_id)
    .bind(b.expected_revision)
    .fetch_optional(&mut *tx)
    .await?;
    if !matches!(outcome.as_deref(), Some("pending" | "uncertain")) {
        return Err(ApiError::Conflict(
            "aucune demande incertaine correspondante".into(),
        ));
    }
    let response = crate::local_control::request_at(
        "HOST_MAINTENANCE_SOCKET",
        json!({"command":"resource_status"}),
    )
    .await
    .map_err(|_| ApiError::Conflict("contrôleur indisponible ; aucun nouvel essai".into()))?;
    let r = &response["status"];
    if r["phase"] != "applied"
        || r["revision"] != b.expected_revision
        || r["publication_allowed"] != false
        || r["budget"]
            != json!({"cpus":desired["cpus"],"memory_mib":desired["memory_mib"],"cpuset":desired["cpuset"]})
    {
        return Err(ApiError::Conflict(
            "application non prouvée ; réconciliation manuelle de l’installation requise".into(),
        ));
    }
    sqlx::query("UPDATE resource_applications SET outcome='applied',finished_at=clock_timestamp() WHERE request_id=$1").bind(b.request_id).execute(&mut *tx).await?;
    sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.reconciled','ginan',$2)").bind(u.id).bind(json!({"request_id":b.request_id,"revision":b.expected_revision})).execute(&mut *tx).await?;
    tx.commit().await?;
    Ok(Json(
        json!({"applied":true,"reconciled":true,"retry_allowed":false}),
    ))
}

#[cfg(test)]
mod tests {
    use super::*;
    fn budget() -> Budget {
        Budget {
            expected_revision: 0,
            cpus: 3.0,
            memory_mib: 4096,
            cpuset: vec![0, 2, 4],
            confirmed: true,
        }
    }
    fn machine() -> Value {
        json!({"online_cpu_ids":[0,2,4,6],"memory_bytes":8_u64*1024*1024*1024})
    }
    #[test]
    fn resources_reserve_and_sparse_cpu_ids() {
        assert!(validate(&budget(), &machine()).is_ok());
        let mut b = budget();
        b.cpuset = vec![0, 1, 2];
        assert!(validate(&b, &machine()).is_err());
        b = budget();
        b.cpus = 4.;
        assert!(validate(&b, &machine()).is_err());
        b = budget();
        b.memory_mib = 6144;
        assert!(validate(&b, &machine()).is_ok());
        b.memory_mib += 1;
        assert!(validate(&b, &machine()).is_err());
    }
    #[test]
    fn resources_refuse_unconfirmed_unknown_or_overflow() {
        let mut b = budget();
        b.confirmed = false;
        assert!(validate(&b, &machine()).is_err());
        b = budget();
        b.memory_mib = u64::MAX;
        assert!(validate(&b, &machine()).is_err());
        b = budget();
        b.cpus = f64::NAN;
        assert!(validate(&b, &machine()).is_err());
        assert!(validate(&budget(), &json!({})).is_err());
        b = budget();
        b.cpuset = vec![0, 0, 2];
        assert!(validate(&b, &machine()).is_err());
    }
}
