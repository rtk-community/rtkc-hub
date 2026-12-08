-- « Proposer au propriétaire » une mise à jour de la Station d'une base, PROPRE AU HUB C (fiche
-- d'une base, pages Vigie) : un opérateur ou un
-- administrateur propose une version publiée ; le propriétaire de la base l'accepte (elle devient
-- un plan de mise à jour ordinaire, update_rollouts, pour cette base seule) ou la refuse. Une seule
-- proposition en attente par base. Le hub Rust crée la table mais n'y écrit jamais. Rien n'est
-- envoyé à une Station tant que le propriétaire n'a pas accepté. Chaque étape est aussi notée au
-- journal de modération (moderation_log).
CREATE TABLE base_update_offers (
    id             BIGSERIAL PRIMARY KEY,
    mountpoint     TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    release_id     BIGINT NOT NULL REFERENCES update_releases(id) ON DELETE CASCADE,
    state          TEXT NOT NULL DEFAULT 'pending'
                   CHECK (state IN ('pending', 'accepted', 'refused', 'cancelled')),
    note           TEXT,
    proposed_by    BIGINT REFERENCES users(id) ON DELETE SET NULL,
    proposed_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    decided_by     BIGINT REFERENCES users(id) ON DELETE SET NULL,
    decided_at     TIMESTAMPTZ,
    decision_note  TEXT,
    rollout_id     BIGINT REFERENCES update_rollouts(id) ON DELETE SET NULL
);
CREATE UNIQUE INDEX base_update_offers_attente ON base_update_offers (mountpoint) WHERE state = 'pending';
CREATE INDEX base_update_offers_mp ON base_update_offers (mountpoint, proposed_at DESC);
