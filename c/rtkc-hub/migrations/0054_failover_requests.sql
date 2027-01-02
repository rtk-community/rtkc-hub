CREATE TABLE failover_requests (
    request_id uuid PRIMARY KEY,
    command text NOT NULL CHECK(command IN ('promote','rejoin')),
    generation bigint NOT NULL CHECK(generation>=0),
    actor bigint NOT NULL,
    outcome text NOT NULL CHECK(outcome IN ('pending','acknowledged','uncertain')),
    created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    finished_at timestamptz,
    UNIQUE(command,generation)
);
