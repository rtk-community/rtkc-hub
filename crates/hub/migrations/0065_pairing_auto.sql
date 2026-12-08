-- Appairage d'une nouvelle base (demande du propriétaire, 11/11/2026) : ce que la Station dit d'elle
-- (position approchée, récepteurs), qui a décidé (administrateur ou validation automatique), le
-- motif d'un refus, et ce que la validation automatique a vérifié. Réglage de la validation
-- automatique : clé « pairing:auto » de la table settings (désactivée tant qu'elle est absente).
ALTER TABLE pairing_requests
    ADD COLUMN IF NOT EXISTS lat          DOUBLE PRECISION,
    ADD COLUMN IF NOT EXISTS lon          DOUBLE PRECISION,
    ADD COLUMN IF NOT EXISTS receivers    TEXT[] NOT NULL DEFAULT '{}',
    ADD COLUMN IF NOT EXISTS decided_how  TEXT CHECK (decided_how IN ('admin', 'auto')),
    ADD COLUMN IF NOT EXISTS decided_at   TIMESTAMPTZ,
    ADD COLUMN IF NOT EXISTS reason       TEXT,
    ADD COLUMN IF NOT EXISTS created_base BOOLEAN NOT NULL DEFAULT false,
    ADD COLUMN IF NOT EXISTS auto_checks  JSONB;
CREATE INDEX IF NOT EXISTS pairing_requests_auto ON pairing_requests (decided_at) WHERE decided_how = 'auto';
