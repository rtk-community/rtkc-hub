-- Service PPK (contrat des rovers, R9 bis) : journal brut d'un rover + observations archivées
-- d'une base → positions du rover par ligne de base, après coup. Le journal du rover est gardé
-- avec les fichiers du travail (24 h), jamais en base de données.
CREATE TABLE ppk_jobs (
    id            TEXT PRIMARY KEY,
    device_id     TEXT NOT NULL REFERENCES rover_devices(id) ON DELETE CASCADE,
    idem_key      UUID NOT NULL,
    body_sha256   TEXT NOT NULL,
    mountpoint    TEXT NOT NULL,
    rover_bytes   BIGINT NOT NULL,
    q             DOUBLE PRECISION NOT NULL,
    from_utc      TIMESTAMPTZ,
    to_utc        TIMESTAMPTZ,
    state         TEXT NOT NULL DEFAULT 'queued'
                  CHECK (state IN ('queued', 'running', 'done', 'partial', 'failed')),
    error         TEXT,
    summary       JSONB,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    finished_at   TIMESTAMPTZ,
    UNIQUE (device_id, idem_key)
);
CREATE INDEX ppk_jobs_device ON ppk_jobs(device_id, created_at DESC);
