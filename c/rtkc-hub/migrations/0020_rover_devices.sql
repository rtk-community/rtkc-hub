-- Appareils de rover enregistrés (contrat des rovers, R2) et rattachement des sessions NTRIP.
--
-- Le jeton d'API « rv1.<id>.<secret> » n'est gardé que par son empreinte argon2. Le nom
-- d'utilisateur NTRIP de l'appareil, aléatoire, n'est gardé que par son empreinte SHA-256 : le
-- caster le publie tel qu'annoncé par le client (patch 0005) et le hub compare les empreintes.
CREATE TABLE rover_devices (
    id               TEXT PRIMARY KEY,
    owner_id         BIGINT REFERENCES users(id) ON DELETE CASCADE,
    name             TEXT NOT NULL DEFAULT '',
    token_hash       TEXT NOT NULL,
    ntrip_user_hash  TEXT NOT NULL UNIQUE,
    scopes           TEXT[] NOT NULL DEFAULT '{session:read}',
    created_at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_used_at     TIMESTAMPTZ,
    revoked_at       TIMESTAMPTZ
);
CREATE INDEX rover_devices_owner ON rover_devices(owner_id);

-- Empreinte SHA-256 du nom d'utilisateur annoncé par un client (jamais le nom lui-même).
ALTER TABLE sessions ADD COLUMN user_hash TEXT;
CREATE INDEX sessions_user_hash_open ON sessions(user_hash) WHERE ended_at IS NULL AND user_hash IS NOT NULL;

-- Vie privée (R10) : la dernière position d'une session terminée est arrondie à 0,1° (≈ 10 km).
UPDATE sessions SET lat = round(lat::numeric, 1)::float8, lon = round(lon::numeric, 1)::float8
 WHERE ended_at IS NOT NULL AND lat IS NOT NULL;
