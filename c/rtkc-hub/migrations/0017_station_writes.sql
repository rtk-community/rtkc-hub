-- Écritures des stations (documents 6, 8, 9, 12) : déduplication durable par station et par clé
-- `Idempotency-Key`, liée au type d'écriture et à l'empreinte du corps. L'enregistrement de la clé
-- et l'effet sont dans la même transaction : un seul effet logique, même si le hub s'arrête entre
-- l'effet et la réponse. Conservation 7 jours (au moins 24 h annoncées).
CREATE TABLE station_idempotency (
    mountpoint   TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    idem_key     UUID NOT NULL,
    kind         TEXT NOT NULL,
    body_sha256  TEXT NOT NULL,
    http_status  INTEGER,
    response     JSONB,
    created_at   TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (mountpoint, idem_key)
);
CREATE INDEX station_idempotency_at ON station_idempotency(created_at);

-- Déclarations de changement volontaire de référence (document 9). Enregistrées seulement : la
-- nouvelle coordonnée reste lue dans la prochaine 1005.
CREATE TABLE station_reference_declarations (
    id                             BIGSERIAL PRIMARY KEY,
    mountpoint                     TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    declared_at                    TIMESTAMPTZ NOT NULL DEFAULT now(),
    effective_at                   TIMESTAMPTZ NOT NULL,
    reason                         TEXT NOT NULL,
    comment                        TEXT,
    source_generation              BIGINT NOT NULL,
    reference_generation_at_declaration BIGINT NOT NULL,
    idem_key                       UUID NOT NULL
);
CREATE INDEX station_reference_declarations_mp ON station_reference_declarations(mountpoint, declared_at DESC);
