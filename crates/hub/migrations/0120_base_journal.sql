-- Journal des bases, PROPRE AU HUB C (données des maquettes Vigie, chantier 13) : qui a validé la
-- position de référence d'une base, qui a changé son état. Le hub Rust crée la table mais n'y
-- écrit jamais. Le hub C n'y écrit que si un administrateur l'a activé (Système › Serveur ›
-- Conservation, réglage « bases:vigie », désactivé par défaut) ; le désactiver vide la table.
-- Conservation : plafond de conservation du hub C (182 jours au plus), purge de mh-poller.
CREATE TABLE base_journal (
    id          BIGSERIAL PRIMARY KEY,
    mountpoint  TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    at          TIMESTAMPTZ NOT NULL DEFAULT now(),
    kind        TEXT NOT NULL,
    actor       BIGINT REFERENCES users(id) ON DELETE SET NULL,
    message     TEXT NOT NULL,
    details     JSONB NOT NULL DEFAULT '{}'::jsonb
);
CREATE INDEX base_journal_mp_at ON base_journal (mountpoint, at DESC);
CREATE INDEX base_journal_at ON base_journal USING BRIN (at);
