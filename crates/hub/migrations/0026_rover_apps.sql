-- Applications de flotte (contrat des rovers, R2) : un jeton « ra1.<id>.<secret> » (empreinte
-- argon2) qui ne sert qu'à créer, lister et révoquer les appareils de l'application, avec son
-- propre quota de requêtes (R11) et un plafond d'appareils actifs.
CREATE TABLE rover_apps (
    id              TEXT PRIMARY KEY,
    name            TEXT NOT NULL,
    created_by      BIGINT REFERENCES users(id) ON DELETE SET NULL,
    token_hash      TEXT NOT NULL,
    quota_per_min   INTEGER NOT NULL DEFAULT 60 CHECK (quota_per_min BETWEEN 1 AND 600),
    max_devices     INTEGER NOT NULL DEFAULT 500 CHECK (max_devices BETWEEN 1 AND 10000),
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_used_at    TIMESTAMPTZ,
    revoked_at      TIMESTAMPTZ
);

ALTER TABLE rover_devices ADD COLUMN app_id TEXT REFERENCES rover_apps(id) ON DELETE SET NULL;
CREATE INDEX rover_devices_app ON rover_devices(app_id) WHERE app_id IS NOT NULL;
