-- Couplage RTK + PPP des bases suivies (gnss_engine::hybrid, repris du projet un agent) : état par
-- base et historique. Jamais une référence : un contrôle indépendant entre les deux chaînes.
CREATE TABLE base_hybrid_state (
    mountpoint          TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    updated_at          TIMESTAMPTZ NOT NULL DEFAULT now(),
    at                  TIMESTAMPTZ,
    -- fused | rtk_only | ppp_only | inconsistent | refused
    mode                TEXT NOT NULL,
    detail              TEXT,
    frame               TEXT,
    x                   DOUBLE PRECISION,
    y                   DOUBLE PRECISION,
    z                   DOUBLE PRECISION,
    sigma_h             DOUBLE PRECISION,
    sigma_u             DOUBLE PRECISION,
    omega_rtk           DOUBLE PRECISION,
    score               DOUBLE PRECISION,
    threshold           DOUBLE PRECISION,
    rtk_reference       TEXT,
    de                  DOUBLE PRECISION,
    dn                  DOUBLE PRECISION,
    du                  DOUBLE PRECISION,
    n_fused             BIGINT NOT NULL DEFAULT 0,
    n_single            BIGINT NOT NULL DEFAULT 0,
    n_inconsistent      BIGINT NOT NULL DEFAULT 0,
    n_refused           BIGINT NOT NULL DEFAULT 0,
    last_fused_at       TIMESTAMPTZ,
    inconsistent_since  TIMESTAMPTZ
);

CREATE TABLE base_hybrid (
    id          BIGSERIAL PRIMARY KEY,
    mountpoint  TEXT NOT NULL,
    at          TIMESTAMPTZ NOT NULL,
    mode        TEXT NOT NULL,
    detail      TEXT,
    de          DOUBLE PRECISION,
    dn          DOUBLE PRECISION,
    du          DOUBLE PRECISION,
    sigma_h     DOUBLE PRECISION,
    sigma_u     DOUBLE PRECISION,
    score       DOUBLE PRECISION,
    omega_rtk   DOUBLE PRECISION
);
CREATE INDEX base_hybrid_mp ON base_hybrid(mountpoint, at DESC);
