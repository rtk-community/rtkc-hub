CREATE TABLE resource_applications (
    request_id uuid PRIMARY KEY,
    revision bigint NOT NULL UNIQUE CHECK(revision>0),
    actor bigint NOT NULL,
    outcome text NOT NULL CHECK(outcome IN ('pending','applied','uncertain')),
    created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    finished_at timestamptz
);
