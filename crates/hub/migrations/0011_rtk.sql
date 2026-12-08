-- Contrôle d'une base par ligne de base RTK depuis une base voisine (éphémérides radiodiffusées,
-- sans SSR) : service gnss-ppp (superviseur rtk).
ALTER TABLE bases ADD COLUMN rtk_enabled BOOLEAN NOT NULL DEFAULT false;
-- Référence imposée (sinon la base active la plus proche ayant une position de référence).
ALTER TABLE bases ADD COLUMN rtk_reference TEXT;
ALTER TABLE ssr_config ADD COLUMN rtk_max_km DOUBLE PRECISION NOT NULL DEFAULT 60;

CREATE TABLE base_rtk_state (
    mountpoint      TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    reference       TEXT,
    baseline_km     DOUBLE PRECISION,
    status          TEXT NOT NULL,          -- connecting | waiting | float | fixed | down | error | no_reference
    detail          TEXT,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    since           TIMESTAMPTZ NOT NULL DEFAULT now(),
    at              TIMESTAMPTZ,
    x               DOUBLE PRECISION,
    y               DOUBLE PRECISION,
    z               DOUBLE PRECISION,
    de              DOUBLE PRECISION,
    dn              DOUBLE PRECISION,
    du              DOUBLE PRECISION,
    sigma_e         DOUBLE PRECISION,
    sigma_n         DOUBLE PRECISION,
    sigma_u         DOUBLE PRECISION,
    n_sat           INTEGER,
    fixed           BOOLEAN,
    ratio           DOUBLE PRECISION,
    n_epochs        BIGINT NOT NULL DEFAULT 0,
    n_fixed         BIGINT NOT NULL DEFAULT 0,
    -- Moyenne glissante des solutions fixées (ECEF) et leur nombre.
    mean_x          DOUBLE PRECISION,
    mean_y          DOUBLE PRECISION,
    mean_z          DOUBLE PRECISION,
    mean_n          INTEGER
);

CREATE TABLE base_rtk (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    reference       TEXT,
    de              DOUBLE PRECISION,
    dn              DOUBLE PRECISION,
    du              DOUBLE PRECISION,
    sigma_e         DOUBLE PRECISION,
    sigma_n         DOUBLE PRECISION,
    sigma_u         DOUBLE PRECISION,
    n_sat           INTEGER,
    fixed           BOOLEAN NOT NULL,
    ratio           DOUBLE PRECISION
);
CREATE INDEX base_rtk_mp_at ON base_rtk(mountpoint, at DESC);
