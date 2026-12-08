-- « Prévenir le propriétaire » d'une base par courriel, PROPRE AU HUB C (données des maquettes
-- Vigie, chantier 14) : qui a prévenu le propriétaire de quelle base, quand, et si le courriel est
-- parti. Sert aussi à limiter les envois (un par base et par heure). Le texte du message n'est pas
-- gardé. Le hub Rust crée la table mais n'y écrit jamais. Le hub C n'y écrit que si un
-- administrateur a activé « Prévenir le propriétaire » (réglage « bases:vigie », désactivé par
-- défaut) ; le désactiver vide la table. Conservation : plafond du hub C (182 jours au plus).
CREATE TABLE base_owner_notices (
    id          BIGSERIAL PRIMARY KEY,
    mountpoint  TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    at          TIMESTAMPTZ NOT NULL DEFAULT now(),
    sender      BIGINT REFERENCES users(id) ON DELETE SET NULL,
    recipient   BIGINT REFERENCES users(id) ON DELETE SET NULL,
    status      TEXT NOT NULL CHECK (status IN ('pending', 'sent', 'failed'))
);
CREATE INDEX base_owner_notices_mp_at ON base_owner_notices (mountpoint, at DESC);
CREATE INDEX base_owner_notices_at ON base_owner_notices USING BRIN (at);
