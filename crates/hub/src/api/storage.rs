//! Authenticated, audited local storage jobs. No host paths from the browser.
use crate::{
    auth::{AuthUser, Role},
    error::{ApiError, ApiResult, Body},
    state::AppState,
};
use axum::{extract::State, http::HeaderMap, Json};
use serde_json::{json, Value};
pub async fn action(
    State(st): State<AppState>,
    u: AuthUser,
    h: HeaderMap,
    Body(c): Body<crate::storage_control::Command>,
) -> ApiResult<Json<Value>> {
    u.require(Role::Admin)?;
    c.body()
        .map_err(|_| ApiError::BadRequest("commande stockage invalide".into()))?;
    if c.command != "status" {
        super::mfa::step_up(&st, &u, &h).await?;
        let mut tx = st.pool.begin().await?;
        if c.command == "apply" {
            let n=sqlx::query("INSERT INTO storage_applications(plan_token,actor) VALUES($1,$2) ON CONFLICT DO NOTHING").bind(&c.plan_token).bind(u.id).execute(&mut *tx).await?.rows_affected();
            if n != 1 {
                return Err(ApiError::Conflict(
                    "plan déjà demandé ; consulter l’état sans répéter".into(),
                ));
            }
        }
        sqlx::query("INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'storage.requested','local',$2)").bind(u.id).bind(json!({"command":c.command,"dataset":c.dataset,"target":c.target,"plan_token":c.plan_token})).execute(&mut *tx).await?;
        tx.commit().await?;
    }
    let result = crate::storage_control::request(&c).await;
    match result {
        Ok(value) => Ok(Json(value)),
        Err(_) => Err(ApiError::Conflict(
            "contrôleur indisponible ou résultat incertain ; consulter l’état sans répéter".into(),
        )),
    }
}
