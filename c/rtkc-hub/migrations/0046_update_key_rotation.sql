-- Changement de la clé de publication (contrat 17, § 17.7 bis) : déclarations signées par
-- l'ancienne et la nouvelle clé, publiées dans /meta pour que les stations suivent la chaîne.
CREATE TABLE update_key_rotations (
    seq            BIGSERIAL PRIMARY KEY,
    old_key        TEXT NOT NULL,
    new_key        TEXT NOT NULL UNIQUE,
    statement      JSONB NOT NULL,
    signature_old  TEXT NOT NULL,
    signature_new  TEXT NOT NULL,
    reason         TEXT NOT NULL DEFAULT '',
    rotated_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    rotated_by     BIGINT REFERENCES users(id) ON DELETE SET NULL
);
