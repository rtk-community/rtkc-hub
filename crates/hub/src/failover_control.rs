//! Validated Hub failover commands over the shared private local transport.
pub async fn request(command: &str, generation: Option<u64>) -> anyhow::Result<serde_json::Value> {
    anyhow::ensure!(
        matches!(
            (command, generation),
            ("status", None) | ("promote" | "rejoin", Some(_))
        ),
        "invalid failover command"
    );
    let mut body = serde_json::json!({"command":command});
    if let Some(generation) = generation {
        body["expected_generation"] = generation.into();
    }
    crate::local_control::request_at("FAILOVER_CONTROL_SOCKET", body).await
}
