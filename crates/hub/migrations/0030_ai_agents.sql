-- Comptes IA (agents comme un agent) : lecture de tout ce qu'un compte lecteur voit, plus des
-- propositions d'action qu'un opérateur valide. Jeton « ai1.<id>.<secret> » (empreinte argon2),
-- avec échéance. Chaque agent a un compte du hub fantôme (rôle lecteur, connexion par mot de passe
-- impossible) pour que le journal et les actions aient un auteur.
ALTER TABLE users ADD COLUMN kind TEXT NOT NULL DEFAULT 'human' CHECK (kind IN ('human', 'agent'));

CREATE TABLE ai_agents (
    id            TEXT PRIMARY KEY,
    user_id       BIGINT NOT NULL UNIQUE REFERENCES users(id) ON DELETE CASCADE,
    name          TEXT NOT NULL,
    missions      TEXT NOT NULL DEFAULT '',
    token_hash    TEXT NOT NULL,
    created_by    BIGINT REFERENCES users(id) ON DELETE SET NULL,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    expires_at    TIMESTAMPTZ NOT NULL,
    last_used_at  TIMESTAMPTZ,
    revoked_at    TIMESTAMPTZ
);

CREATE TABLE agent_proposals (
    id             BIGSERIAL PRIMARY KEY,
    agent_id       TEXT NOT NULL REFERENCES ai_agents(id) ON DELETE CASCADE,
    created_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    kind           TEXT NOT NULL CHECK (kind IN ('note', 'set_state', 'station_message', 'engine_toggle', 'ack_alert')),
    mountpoint     TEXT,
    params         JSONB NOT NULL DEFAULT '{}'::jsonb,
    title          TEXT NOT NULL,
    rationale      TEXT NOT NULL,
    evidence       JSONB,
    status         TEXT NOT NULL DEFAULT 'pending'
                   CHECK (status IN ('pending', 'approved', 'rejected', 'failed', 'expired', 'noted')),
    decided_by     BIGINT REFERENCES users(id) ON DELETE SET NULL,
    decided_at     TIMESTAMPTZ,
    decision_note  TEXT,
    result         JSONB
);
CREATE INDEX agent_proposals_open ON agent_proposals(created_at DESC) WHERE status = 'pending';
