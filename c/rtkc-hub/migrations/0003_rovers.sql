-- Rovers : évaluation à partir du GGA (patch caster 0001), modération et blocages d'adresses.

-- Points GGA enrichis (un par minute et par session au plus).
ALTER TABLE gga_points
    ADD COLUMN alt       DOUBLE PRECISION,
    ADD COLUMN quality   SMALLINT,
    ADD COLUMN nsats     SMALLINT,
    ADD COLUMN hdop      REAL,
    ADD COLUMN diff_age  REAL,
    ADD COLUMN speed_ms  REAL;
CREATE INDEX gga_points_session ON gga_points(session_id, at);

-- Résumé d'une session client, tenu à jour par le poller.
CREATE TABLE rover_sessions (
    session_id        BIGINT PRIMARY KEY REFERENCES sessions(id) ON DELETE CASCADE,
    class             TEXT NOT NULL DEFAULT 'inconnu',   -- classe sur les 10 dernières minutes
    class_confidence  REAL NOT NULL DEFAULT 0,
    dominant_class    TEXT NOT NULL DEFAULT 'inconnu',   -- classe la plus longue de la session
    software          TEXT,
    last_quality      SMALLINT,
    last_nsats        SMALLINT,
    last_hdop         REAL,
    last_diff_age     REAL,
    last_alt          DOUBLE PRECISION,
    speed_ms          REAL,
    gga_count         BIGINT NOT NULL DEFAULT 0,
    gga_bad_count     BIGINT NOT NULL DEFAULT 0,
    first_gga_at      TIMESTAMPTZ,
    first_fix_at      TIMESTAMPTZ,
    ttff_s            REAL,
    time_fix_s        REAL NOT NULL DEFAULT 0,
    time_float_s      REAL NOT NULL DEFAULT 0,
    time_dgnss_s      REAL NOT NULL DEFAULT 0,
    time_single_s     REAL NOT NULL DEFAULT 0,
    fix_losses        INTEGER NOT NULL DEFAULT 0,
    travelled_m       DOUBLE PRECISION NOT NULL DEFAULT 0,
    max_speed_ms      REAL,
    alt_min           DOUBLE PRECISION,
    alt_max           DOUBLE PRECISION,
    distance_max_km   DOUBLE PRECISION,
    jumps             INTEGER NOT NULL DEFAULT 0,
    class_seconds     JSONB NOT NULL DEFAULT '{}',
    updated_at        TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX rover_sessions_class ON rover_sessions(dominant_class);

-- Signalements de modération : par session (GGA, saut, couverture…) ou par adresse (sessions
-- multiples, reconnexions). Un seul signalement ouvert par (code, session, adresse).
CREATE TABLE rover_flags (
    id            BIGSERIAL PRIMARY KEY,
    session_id    BIGINT REFERENCES sessions(id) ON DELETE CASCADE,
    ip            TEXT,
    code          TEXT NOT NULL,
    level         TEXT NOT NULL CHECK (level IN ('info', 'warning')),
    message       TEXT NOT NULL,
    details       JSONB,
    opened_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_seen_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    closed_at     TIMESTAMPTZ,
    acked_by      BIGINT REFERENCES users(id) ON DELETE SET NULL,
    acked_at      TIMESTAMPTZ
);
CREATE UNIQUE INDEX rover_flags_open
    ON rover_flags(code, COALESCE(session_id, 0), COALESCE(ip, '')) WHERE closed_at IS NULL;
CREATE INDEX rover_flags_opened ON rover_flags(opened_at DESC);

-- Blocages et quotas d'adresses, écrits dans la blocklist générée du caster.
CREATE TABLE ip_blocks (
    id          BIGSERIAL PRIMARY KEY,
    prefix      TEXT NOT NULL,
    quota       INTEGER NOT NULL DEFAULT 0 CHECK (quota >= 0),
    reason      TEXT NOT NULL,
    created_by  BIGINT REFERENCES users(id) ON DELETE SET NULL,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    expires_at  TIMESTAMPTZ,
    lifted_at   TIMESTAMPTZ,
    lifted_by   BIGINT REFERENCES users(id) ON DELETE SET NULL
);
CREATE INDEX ip_blocks_active ON ip_blocks(prefix) WHERE lifted_at IS NULL;

-- Journal des actions de modération.
CREATE TABLE moderation_log (
    id       BIGSERIAL PRIMARY KEY,
    at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    actor    BIGINT REFERENCES users(id) ON DELETE SET NULL,
    action   TEXT NOT NULL,
    target   TEXT NOT NULL,
    reason   TEXT,
    details  JSONB
);
CREATE INDEX moderation_log_at ON moderation_log(at DESC);
