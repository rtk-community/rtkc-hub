-- Événements des appareils de rover (contrat R7) et données de post-traitement (R9).

-- Curseur contigu par appareil.
ALTER TABLE rover_devices ADD COLUMN event_seq BIGINT NOT NULL DEFAULT 0;

CREATE TABLE rover_events (
    device_id   TEXT NOT NULL REFERENCES rover_devices(id) ON DELETE CASCADE,
    seq         BIGINT NOT NULL,
    at          TIMESTAMPTZ NOT NULL DEFAULT now(),
    type        TEXT NOT NULL,
    severity    TEXT NOT NULL,
    session_id  BIGINT,
    mountpoint  TEXT,
    data        JSONB NOT NULL DEFAULT '{}',
    message     TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (device_id, seq)
);
CREATE INDEX rover_events_at ON rover_events USING BRIN (at);

-- Dernier état vu, par appareil et par session, pour détecter les changements.
CREATE TABLE rover_watch (
    device_id             TEXT NOT NULL REFERENCES rover_devices(id) ON DELETE CASCADE,
    session_id            BIGINT NOT NULL,
    served                TEXT,
    degraded              BOOLEAN NOT NULL DEFAULT false,
    quarantined           BOOLEAN NOT NULL DEFAULT false,
    reference_generation  BIGINT,
    out_of_coverage       BOOLEAN NOT NULL DEFAULT false,
    updated_at            TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (device_id, session_id)
);

-- RINEX de la base pour le post-traitement : refus possible par le propriétaire de la base.
ALTER TABLE bases ADD COLUMN rinex_allowed BOOLEAN NOT NULL DEFAULT true;

CREATE TABLE rinex_jobs (
    id            TEXT PRIMARY KEY,
    device_id     TEXT NOT NULL REFERENCES rover_devices(id) ON DELETE CASCADE,
    idem_key      UUID NOT NULL,
    body_sha256   TEXT NOT NULL,
    mountpoint    TEXT NOT NULL,
    from_utc      TIMESTAMPTZ NOT NULL,
    to_utc        TIMESTAMPTZ NOT NULL,
    interval_s    DOUBLE PRECISION NOT NULL,
    systems       TEXT[] NOT NULL,
    state         TEXT NOT NULL DEFAULT 'queued'
                  CHECK (state IN ('queued', 'running', 'done', 'partial', 'failed')),
    error         TEXT,
    receipt       JSONB,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    finished_at   TIMESTAMPTZ,
    UNIQUE (device_id, idem_key)
);
CREATE INDEX rinex_jobs_device ON rinex_jobs(device_id, created_at DESC);
