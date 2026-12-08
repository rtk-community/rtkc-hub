-- Schéma initial du Hub de RTK Community.
-- PostgreSQL standard (pas d'extension) pour rester simple sur Raspberry Pi :
-- coordonnées en double precision, séries temporelles indexées en BRIN, purge par tâche.

CREATE TABLE users (
    id              BIGSERIAL PRIMARY KEY,
    username        TEXT NOT NULL UNIQUE,
    password_hash   TEXT NOT NULL,
    role            TEXT NOT NULL CHECK (role IN ('admin', 'operator', 'owner', 'viewer')),
    email           TEXT,
    disabled        BOOLEAN NOT NULL DEFAULT false,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- Banc d'essai : plusieurs récepteurs sur une même antenne (base de référence nulle).
CREATE TABLE benches (
    name            TEXT PRIMARY KEY,
    description     TEXT NOT NULL DEFAULT '',
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE TABLE bases (
    mountpoint      TEXT PRIMARY KEY,
    -- local  : la base pousse son flux vers notre caster (sourcetable et source.auth générés ici)
    -- proxy  : base d'un caster amont vue à travers la section proxy du caster (crtk.net)
    -- remote : flux lu directement sur un caster externe (mountpoint non déclaré, ex. STN3/STN4)
    origin          TEXT NOT NULL CHECK (origin IN ('local', 'proxy', 'remote')),
    state           TEXT NOT NULL DEFAULT 'active'
                    CHECK (state IN ('validation', 'active', 'degraded', 'quarantine', 'archived')),
    owner_id        BIGINT REFERENCES users(id) ON DELETE SET NULL,
    identifier      TEXT NOT NULL DEFAULT '',
    country         TEXT NOT NULL DEFAULT '',
    network         TEXT NOT NULL DEFAULT '',
    lat             DOUBLE PRECISION,
    lon             DOUBLE PRECISION,
    str_line        TEXT,
    -- Position de référence ECEF (m) et son origine : declared | rtcm1005 | ppp | manual
    ref_x           DOUBLE PRECISION,
    ref_y           DOUBLE PRECISION,
    ref_z           DOUBLE PRECISION,
    ref_source      TEXT,
    -- Identifiants de la source (bases locales). En clair : limite du caster amont (source.auth).
    source_user     TEXT,
    source_password TEXT,
    -- Caster externe (bases remote).
    remote_host     TEXT,
    remote_port     INTEGER,
    remote_user     TEXT,
    remote_password TEXT,
    bench           TEXT REFERENCES benches(name) ON DELETE SET NULL,
    qc_enabled      BOOLEAN NOT NULL DEFAULT false,
    health_score    INTEGER,
    health_detail   JSONB,
    last_qc_at      TIMESTAMPTZ,
    receiver        JSONB,
    last_seen_at    TIMESTAMPTZ,
    -- Jeton (haché) pour l'API d'inscription/télémétrie depuis la base.
    api_token_hash  TEXT,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX bases_state ON bases(state);
CREATE INDEX bases_bench ON bases(bench);

CREATE TABLE base_positions (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    source          TEXT NOT NULL,
    x               DOUBLE PRECISION NOT NULL,
    y               DOUBLE PRECISION NOT NULL,
    z               DOUBLE PRECISION NOT NULL,
    lat             DOUBLE PRECISION,
    lon             DOUBLE PRECISION,
    h               DOUBLE PRECISION
);
CREATE INDEX base_positions_mp ON base_positions(mountpoint, at DESC);

CREATE TABLE sessions (
    id                  BIGSERIAL PRIMARY KEY,
    caster_id           BIGINT NOT NULL,
    kind                TEXT NOT NULL,
    mountpoint          TEXT,
    virtual_mountpoint  TEXT,
    ip                  TEXT,
    port                INTEGER,
    user_agent          TEXT,
    started_at          TIMESTAMPTZ NOT NULL,
    last_seen_at        TIMESTAMPTZ NOT NULL,
    ended_at            TIMESTAMPTZ,
    received_bytes      BIGINT NOT NULL DEFAULT 0,
    sent_bytes          BIGINT NOT NULL DEFAULT 0,
    lat                 DOUBLE PRECISION,
    lon                 DOUBLE PRECISION,
    distance_km         DOUBLE PRECISION,
    rtt_us              BIGINT
);
CREATE UNIQUE INDEX sessions_open ON sessions(caster_id) WHERE ended_at IS NULL;
CREATE INDEX sessions_started ON sessions USING BRIN (started_at);
CREATE INDEX sessions_mp ON sessions(mountpoint, started_at DESC);

-- Trafic agrégé à la minute par mountpoint (rx = reçu des sources, tx = envoyé aux clients).
CREATE TABLE traffic (
    minute          TIMESTAMPTZ NOT NULL,
    mountpoint      TEXT NOT NULL,
    rx_bytes        BIGINT NOT NULL DEFAULT 0,
    tx_bytes        BIGINT NOT NULL DEFAULT 0,
    clients_max     INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (minute, mountpoint)
);

CREATE TABLE gga_points (
    id              BIGSERIAL PRIMARY KEY,
    session_id      BIGINT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    lat             DOUBLE PRECISION NOT NULL,
    lon             DOUBLE PRECISION NOT NULL,
    mountpoint      TEXT
);
CREATE INDEX gga_points_at ON gga_points USING BRIN (at);

CREATE TABLE stream_qc (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    window_s        INTEGER NOT NULL,
    bytes           BIGINT NOT NULL,
    frames          INTEGER NOT NULL,
    crc_errors      INTEGER NOT NULL,
    epochs          INTEGER NOT NULL,
    latency_ms_avg  DOUBLE PRECISION,
    latency_ms_max  DOUBLE PRECISION,
    msg_counts      JSONB NOT NULL,
    sats            JSONB NOT NULL,
    bands           JSONB NOT NULL,
    has_1005        BOOLEAN NOT NULL,
    has_1033        BOOLEAN NOT NULL,
    has_1230        BOOLEAN NOT NULL,
    has_eph         BOOLEAN NOT NULL,
    pos_x           DOUBLE PRECISION,
    pos_y           DOUBLE PRECISION,
    pos_z           DOUBLE PRECISION,
    pos_dev_m       DOUBLE PRECISION,
    score           INTEGER NOT NULL
);
CREATE INDEX stream_qc_mp ON stream_qc(mountpoint, at DESC);
CREATE INDEX stream_qc_at ON stream_qc USING BRIN (at);

CREATE TABLE alerts (
    id              BIGSERIAL PRIMARY KEY,
    key             TEXT NOT NULL,
    level           TEXT NOT NULL CHECK (level IN ('info', 'warning', 'critical')),
    source          TEXT NOT NULL,
    mountpoint      TEXT,
    message         TEXT NOT NULL,
    data            JSONB,
    opened_at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    resolved_at     TIMESTAMPTZ,
    acked_at        TIMESTAMPTZ,
    acked_by        TEXT,
    notified_at     TIMESTAMPTZ,
    resolve_notified_at TIMESTAMPTZ
);
-- Une seule alerte ouverte par clé (anti-doublon).
CREATE UNIQUE INDEX alerts_open ON alerts(key) WHERE resolved_at IS NULL;
CREATE INDEX alerts_opened ON alerts(opened_at DESC);

CREATE TABLE transform_rules (
    id              BIGSERIAL PRIMARY KEY,
    name            TEXT NOT NULL,
    source_mount    TEXT NOT NULL,
    target_mount    TEXT NOT NULL UNIQUE,
    rules           JSONB NOT NULL,
    enabled         BOOLEAN NOT NULL DEFAULT true,
    target_password TEXT NOT NULL,
    status          TEXT,
    status_at       TIMESTAMPTZ,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE TABLE telemetry (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    data            JSONB NOT NULL
);
CREATE INDEX telemetry_mp ON telemetry(mountpoint, at DESC);

CREATE TABLE settings (
    key             TEXT PRIMARY KEY,
    value           JSONB NOT NULL,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);
