CREATE TABLE storage_applications (
    plan_token text PRIMARY KEY CHECK(plan_token ~ '^[0-9a-f]{64}$'),
    actor bigint NOT NULL,
    created_at timestamptz NOT NULL DEFAULT clock_timestamp()
);
