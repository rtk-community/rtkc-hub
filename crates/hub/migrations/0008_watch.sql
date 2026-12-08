-- Surveillance automatique des bases : diagnostic (mouvement d'antenne, réseau, équipement),
-- actions automatiques et notification des propriétaires.

CREATE TABLE watch_config (
    id                  INTEGER PRIMARY KEY CHECK (id = 1),
    enabled             BOOLEAN NOT NULL DEFAULT true,
    -- Mouvement d'antenne (écart PPP soutenu à la référence) : seuils en mètres.
    move_warn_m         DOUBLE PRECISION NOT NULL DEFAULT 0.05,
    move_crit_m         DOUBLE PRECISION NOT NULL DEFAULT 0.20,
    -- Durée pendant laquelle l'écart doit persister (minutes de solutions fixées).
    sustain_min         INTEGER NOT NULL DEFAULT 10,
    -- Actions automatiques sur les bases actives.
    auto_degrade        BOOLEAN NOT NULL DEFAULT true,
    auto_quarantine     BOOLEAN NOT NULL DEFAULT false,
    -- Retour automatique à l'état actif quand la base rentre dans l'ordre (si c'est nous qui l'avions rétrogradée).
    auto_restore        BOOLEAN NOT NULL DEFAULT true,
    notify_owner        BOOLEAN NOT NULL DEFAULT true,
    updated_at          TIMESTAMPTZ NOT NULL DEFAULT now()
);
INSERT INTO watch_config (id) VALUES (1);

CREATE TABLE base_watch (
    mountpoint      TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    -- ok | moved | network | equipment | silent | unknown
    verdict         TEXT NOT NULL DEFAULT 'unknown',
    confidence      DOUBLE PRECISION NOT NULL DEFAULT 0,
    summary         TEXT NOT NULL DEFAULT '',
    -- Indices retenus (JSON) : écart PPP, reconnexions, latence, erreurs CRC, satellites…
    evidence        JSONB NOT NULL DEFAULT '{}'::jsonb,
    since           TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    -- Dernière action automatique : degraded | quarantine | restored, et son horodatage.
    last_action     TEXT,
    action_at       TIMESTAMPTZ,
    -- État dans lequel la base était avant notre action (pour la restaurer).
    prior_state     TEXT
);

-- Canaux de notification des propriétaires (en plus des canaux globaux du hub).
ALTER TABLE users ADD COLUMN telegram_chat_id TEXT;
ALTER TABLE users ADD COLUMN webhook_url TEXT;

-- Notification du propriétaire (ses propres canaux), indépendante des canaux globaux.
ALTER TABLE alerts ADD COLUMN owner_notified_at TIMESTAMPTZ;
UPDATE alerts SET owner_notified_at = now();
