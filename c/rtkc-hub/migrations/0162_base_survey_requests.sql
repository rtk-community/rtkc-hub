-- Demande de nouvelle moyenne par la Station, PROPRE AU HUB C (décision du propriétaire du
-- 17/12/2026, contrat docs/contrat-api/23-demande-moyenne.md) : la Station d'une base demande au
-- hub un nouveau levé de sa position (moyenne de 24 h) et dit pourquoi (antenne déplacée ou
-- changée, récepteur changé, autre). Le hub ne lance rien tout seul : un opérateur accepte (le
-- levé ordinaire, abs_surveys, part comme s'il l'avait demandé lui-même) ou refuse (motif
-- facultatif). Une seule demande en attente par base : une nouvelle remplace l'ancienne (état
-- « replaced »). Chaque étape est aussi notée au journal de modération (moderation_log). Le hub
-- Rust crée la table mais n'y écrit jamais.
CREATE TABLE base_survey_requests (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    token_id        TEXT,
    reason          TEXT NOT NULL
                    CHECK (reason IN ('antenna_moved', 'antenna_replaced', 'receiver_replaced', 'other')),
    comment         TEXT,
    state           TEXT NOT NULL DEFAULT 'pending'
                    CHECK (state IN ('pending', 'accepted', 'refused', 'replaced')),
    requested_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    decided_by      BIGINT REFERENCES users(id) ON DELETE SET NULL,
    decided_at      TIMESTAMPTZ,
    refusal_reason  TEXT,
    survey_id       BIGINT REFERENCES abs_surveys(id) ON DELETE SET NULL
);
CREATE UNIQUE INDEX base_survey_requests_attente ON base_survey_requests (mountpoint) WHERE state = 'pending';
CREATE INDEX base_survey_requests_mp ON base_survey_requests (mountpoint, requested_at DESC);
