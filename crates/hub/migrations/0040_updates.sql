-- Mises à jour des stations (contrat 17) : versions publiées, plans de déploiement, état par station.
CREATE TABLE update_releases (
    id               BIGSERIAL PRIMARY KEY,
    version          TEXT NOT NULL,
    edition          TEXT NOT NULL CHECK (edition IN ('station', 'master')),
    arch             TEXT NOT NULL,
    size             BIGINT NOT NULL,
    sha256           TEXT NOT NULL,
    notes            TEXT NOT NULL DEFAULT '',
    manifest         JSONB NOT NULL,
    signature        TEXT NOT NULL,
    published_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    published_by     BIGINT,
    UNIQUE (version, edition, arch)
);

CREATE TABLE update_rollouts (
    id               BIGSERIAL PRIMARY KEY,
    release_id       BIGINT NOT NULL REFERENCES update_releases(id),
    name             TEXT NOT NULL,
    state            TEXT NOT NULL DEFAULT 'planned'
                     CHECK (state IN ('planned', 'running', 'paused', 'done', 'cancelled')),
    plan             JSONB NOT NULL,
    max_failures     INT NOT NULL DEFAULT 2,
    failures         INT NOT NULL DEFAULT 0,
    created_at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    created_by       BIGINT,
    updated_at       TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE TABLE station_updates (
    id               BIGSERIAL PRIMARY KEY,
    rollout_id       BIGINT NOT NULL REFERENCES update_rollouts(id) ON DELETE CASCADE,
    release_id       BIGINT NOT NULL REFERENCES update_releases(id),
    mountpoint       TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    batch            INT NOT NULL,
    not_before       TIMESTAMPTZ NOT NULL,
    not_after        TIMESTAMPTZ NOT NULL,
    state            TEXT NOT NULL DEFAULT 'planned'
                     CHECK (state IN ('planned', 'served', 'downloading', 'applied', 'confirmed',
                                      'failed', 'rolled_back', 'skipped', 'cancelled')),
    reason           TEXT,
    served_at        TIMESTAMPTZ,
    reported_at      TIMESTAMPTZ,
    duration_s       DOUBLE PRECISION,
    stream_gap_s     DOUBLE PRECISION,
    updated_at       TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX station_updates_mp ON station_updates(mountpoint, updated_at DESC);
CREATE INDEX station_updates_rollout ON station_updates(rollout_id, batch);

-- Version confirmée par station (flotte) : dernière confirmation ou métadonnées déclarées.
CREATE TABLE station_versions (
    mountpoint       TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    edition          TEXT,
    arch             TEXT,
    version          TEXT,
    source           TEXT NOT NULL DEFAULT 'metadata',
    updated_at       TIMESTAMPTZ NOT NULL DEFAULT now()
);
