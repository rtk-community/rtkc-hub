-- Retrait d'un message aux rovers (hub C seulement ; chantier 16 des données de la maquette Vigie).
-- Tables écrites par le hub C, et seulement quand le réglage « retrait des messages » est allumé
-- dans le back-office (éteint par défaut) ; le hub Rust ne les lit ni ne les écrit. L'éteindre
-- efface tout. Purge au plafond de conservation (182 jours au plus).

-- Un message publié par POST /api/v1/rover-messages.
CREATE TABLE rover_messages (
    id            BIGSERIAL PRIMARY KEY,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    created_by    BIGINT REFERENCES users(id) ON DELETE SET NULL,
    message       TEXT NOT NULL,
    severity      TEXT NOT NULL,
    scope         TEXT NOT NULL,
    mountpoints   TEXT[] NOT NULL DEFAULT '{}',
    sent_to       INTEGER NOT NULL DEFAULT 0,
    withdrawn_at  TIMESTAMPTZ,
    withdrawn_by  BIGINT REFERENCES users(id) ON DELETE SET NULL,
    withdrawn_to  INTEGER
);
CREATE INDEX rover_messages_created ON rover_messages(created_at);

-- Appareils qui ont reçu le message, avec le numéro de l'événement (rover_events.seq).
CREATE TABLE rover_message_targets (
    message_id  BIGINT NOT NULL REFERENCES rover_messages(id) ON DELETE CASCADE,
    device_id   TEXT NOT NULL REFERENCES rover_devices(id) ON DELETE CASCADE,
    seq         BIGINT NOT NULL,
    PRIMARY KEY (message_id, device_id)
);
