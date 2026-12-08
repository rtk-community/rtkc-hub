-- VBS (station virtuelle, millipede-vbs-service) : configuration de vbsd générée par le hub,
-- document de coordonnées, sondes de qualité, couverture calculée, état des sessions.

-- Exclusion manuelle d'une base du jeu servi à vbsd (en plus des exclusions automatiques :
-- quarantaine, archivée, relais _C, membres secondaires d'un banc, bases « remote »).
ALTER TABLE bases ADD COLUMN vbs_excluded BOOLEAN NOT NULL DEFAULT false;

-- Document de coordonnées (format de vbsd, §5.2) importé par un opérateur ou par un agent :
-- la solution de référence de chaque base. Seules les bases présentes ici sont « de confiance »
-- pour vbsd ; les autres sont ignorées par lui (ni grappe, ni densité).
CREATE TABLE vbs_coordinates (
    mountpoint      TEXT PRIMARY KEY,
    x_m             DOUBLE PRECISION NOT NULL,
    y_m             DOUBLE PRECISION NOT NULL,
    z_m             DOUBLE PRECISION NOT NULL,
    reference_frame TEXT,
    quality         TEXT,
    document        TEXT NOT NULL DEFAULT '',
    imported_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    imported_by     BIGINT REFERENCES users(id) ON DELETE SET NULL
);

-- Sondes : positions fictives depuis lesquelles gnss-qc s'abonne au mountpoint VBS (avec GGA)
-- et évalue le flux reçu comme celui d'une base.
CREATE TABLE vbs_probes (
    id              BIGSERIAL PRIMARY KEY,
    name            TEXT NOT NULL UNIQUE,
    lat             DOUBLE PRECISION NOT NULL,
    lon             DOUBLE PRECISION NOT NULL,
    alt             DOUBLE PRECISION NOT NULL DEFAULT 100,
    enabled         BOOLEAN NOT NULL DEFAULT true,
    -- État vu par le poller (session du caster) et par gnss-qc (flux reçu).
    vbs_active      BOOLEAN,
    served_kind     TEXT,            -- refused | nearest | passthrough | synthesised | down
    served_by       TEXT,            -- base physique dont la 1005 est servie (passthrough / nearest)
    station_id      INTEGER,         -- identifiant de station de la 1005 reçue
    pos_lat         DOUBLE PRECISION,
    pos_lon         DOUBLE PRECISION,
    pos_dist_km     DOUBLE PRECISION, -- distance entre la 1005 reçue et la sonde
    score           INTEGER,
    last_qc_at      TIMESTAMPTZ,
    since           TIMESTAMPTZ,
    detail          JSONB,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- Couverture : décision de vbsd (--decide) par tuile, calculée en tâche de fond sur
-- l'emprise des bases de confiance.
CREATE TABLE vbs_coverage (
    tile            TEXT PRIMARY KEY,
    clat            DOUBLE PRECISION NOT NULL,
    clon            DOUBLE PRECISION NOT NULL,
    h               DOUBLE PRECISION,
    staid           INTEGER,
    served          BOOLEAN NOT NULL,
    rule            TEXT NOT NULL,
    reason          TEXT NOT NULL DEFAULT '',
    nearest_km      DOUBLE PRECISION,
    family          TEXT,
    master          TEXT,
    naux            INTEGER,
    longest_km      DOUBLE PRECISION,
    inside_hull     BOOLEAN,
    cluster         JSONB,
    computed_at     TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX vbs_coverage_served ON vbs_coverage(served);

-- Sessions : un client servi par le VBS (patch 0003), et le nom de l'amont vbsd.
ALTER TABLE sessions ADD COLUMN vbs_active BOOLEAN NOT NULL DEFAULT false;
ALTER TABLE rover_sessions ADD COLUMN time_vbs_s REAL NOT NULL DEFAULT 0;
