-- Lignes de base RTK depuis plusieurs voisines et ajustement réseau des positions.

-- Nombre de voisines par base contrôlée (la plus proche est la liaison principale).
ALTER TABLE ssr_config ADD COLUMN rtk_neighbours INTEGER NOT NULL DEFAULT 2;

-- État de chaque liaison (base contrôlée, référence).
CREATE TABLE base_rtk_links (
    mountpoint      TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    reference       TEXT NOT NULL,
    is_primary      BOOLEAN NOT NULL DEFAULT false,
    baseline_km     DOUBLE PRECISION,
    status          TEXT NOT NULL,
    detail          TEXT,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    at              TIMESTAMPTZ,
    de              DOUBLE PRECISION,
    dn              DOUBLE PRECISION,
    du              DOUBLE PRECISION,
    sigma_u         DOUBLE PRECISION,
    n_sat           INTEGER,
    fixed           BOOLEAN,
    n_epochs        BIGINT NOT NULL DEFAULT 0,
    n_fixed         BIGINT NOT NULL DEFAULT 0,
    PRIMARY KEY (mountpoint, reference)
);

-- Historique : position estimée (ECEF) et position de la référence utilisée à cet instant, pour
-- recalculer les écarts quand une position déclarée change (adoption, correction).
ALTER TABLE base_rtk ADD COLUMN x DOUBLE PRECISION;
ALTER TABLE base_rtk ADD COLUMN y DOUBLE PRECISION;
ALTER TABLE base_rtk ADD COLUMN z DOUBLE PRECISION;
ALTER TABLE base_rtk ADD COLUMN ref_x DOUBLE PRECISION;
ALTER TABLE base_rtk ADD COLUMN ref_y DOUBLE PRECISION;
ALTER TABLE base_rtk ADD COLUMN ref_z DOUBLE PRECISION;
CREATE INDEX base_rtk_at ON base_rtk USING BRIN (at);

-- Résultat de l'ajustement réseau, par station (déplacement par rapport à la position déclarée).
CREATE TABLE base_network (
    mountpoint      TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    -- moved | ambiguous | stable
    verdict         TEXT NOT NULL,
    de              DOUBLE PRECISION NOT NULL,
    dn              DOUBLE PRECISION NOT NULL,
    du              DOUBLE PRECISION NOT NULL,
    -- Position corrigée (déclarée + déplacement), ECEF.
    x               DOUBLE PRECISION NOT NULL,
    y               DOUBLE PRECISION NOT NULL,
    z               DOUBLE PRECISION NOT NULL,
    prior_weight    DOUBLE PRECISION NOT NULL,
    n_links         INTEGER NOT NULL,
    n_obs           INTEGER NOT NULL,
    component_size  INTEGER NOT NULL,
    identifiable    BOOLEAN NOT NULL,
    max_link_residual DOUBLE PRECISION
);
