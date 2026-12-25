-- Hub C. Mémorise le constat vu par un opérateur, sans modifier les données existantes.
-- Retour arrière, hub arrêté : DROP TABLE base_motion_seen;
-- DELETE FROM _sqlx_migrations WHERE version = 194;
CREATE TABLE base_motion_seen (
    mountpoint TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE ON UPDATE CASCADE,
    seen_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    deviation_mm_yr DOUBLE PRECISION NOT NULL CHECK (deviation_mm_yr >= 0)
);
