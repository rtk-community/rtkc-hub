-- Stations Decipede (contrat 16) : appairage par identifiant matériel, secret de réseau, stations vues.
ALTER TABLE bases ADD COLUMN IF NOT EXISTS decipede_id TEXT UNIQUE;
ALTER TABLE bases ADD COLUMN IF NOT EXISTS decipede JSONB NOT NULL DEFAULT '{}'::jsonb;

-- Un seul réseau par hub : le jeton de CONFIG_URL (haché), et l'ancien pendant la période de grâce.
CREATE TABLE decipede_network (
    id              SMALLINT PRIMARY KEY DEFAULT 1 CHECK (id = 1),
    secret_hash     TEXT NOT NULL,
    previous_hash   TEXT,
    previous_until  TIMESTAMPTZ,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    rotated_at      TIMESTAMPTZ,
    created_by      BIGINT
);

-- Stations qui se sont présentées avec un bon jeton mais sans base associée.
CREATE TABLE decipede_seen (
    hardware_id     TEXT PRIMARY KEY,
    first_seen_at   TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_seen_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_ip         TEXT,
    hits            BIGINT NOT NULL DEFAULT 1
);

-- Configurations servies (quoi, quand, pour quelle génération de référence).
CREATE TABLE decipede_served (
    id                   BIGSERIAL PRIMARY KEY,
    mountpoint           TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    hardware_id          TEXT NOT NULL,
    served_at            TIMESTAMPTZ NOT NULL DEFAULT now(),
    reference_generation BIGINT NOT NULL DEFAULT 0,
    base_mode            TEXT NOT NULL,
    etag                 TEXT NOT NULL
);
CREATE INDEX decipede_served_mp ON decipede_served(mountpoint, served_at DESC);
