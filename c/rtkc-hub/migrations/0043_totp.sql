-- Double authentification des comptes (jalon 9) : secret TOTP chiffré (clé dérivée de JWT_SECRET),
-- secret en cours d'activation, dernier pas accepté (pas de rejeu), confirmation récente pour les
-- actions sensibles, codes de secours (empreintes argon2, usage unique).
ALTER TABLE users
    ADD COLUMN totp_secret     TEXT,
    ADD COLUMN totp_pending    TEXT,
    ADD COLUMN totp_enabled_at TIMESTAMPTZ,
    ADD COLUMN totp_last_step  BIGINT NOT NULL DEFAULT 0,
    ADD COLUMN mfa_until       TIMESTAMPTZ;

CREATE TABLE user_recovery_codes (
    id         BIGSERIAL PRIMARY KEY,
    user_id    BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    code_hash  TEXT NOT NULL,
    used_at    TIMESTAMPTZ
);
CREATE INDEX user_recovery_codes_user ON user_recovery_codes(user_id) WHERE used_at IS NULL;
