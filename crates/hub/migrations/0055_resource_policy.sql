CREATE TABLE resource_policy (
    id integer PRIMARY KEY CHECK (id=1),
    revision bigint NOT NULL DEFAULT 0 CHECK (revision>=0),
    desired jsonb,
    updated_at timestamptz NOT NULL DEFAULT now(),
    updated_by bigint REFERENCES users(id)
);
INSERT INTO resource_policy(id) VALUES (1);
