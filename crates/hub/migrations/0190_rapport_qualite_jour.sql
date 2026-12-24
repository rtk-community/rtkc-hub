-- Rapport de qualité journalier de chaque base (hub C seulement, éteint d'origine : réglage
-- « bases:rapport_qualite » de settings, c/rtkc-hub/src/rapport_qualite.h,
-- docs/hub-c/rapport-qualite-jour.md).
-- La migration n'écrit ni ne modifie aucune ligne existante. Tant que les rapports ne sont pas allumés,
-- la table reste vide.
-- Une ligne par base et par jour UTC terminé, écrite une fois et jamais modifiée : verdict (réussi,
-- échoué, ne peut pas juger), puis chaque critère avec son seuil, sa pire valeur et son heure.
-- RGPD : des mesures de bases seulement, ni compte ni rover. Les lignes partent avec leur base, et au
-- plafond de conservation (182 jours au plus).
CREATE TABLE base_quality_daily (
    mountpoint  TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE ON UPDATE CASCADE,
    day         DATE NOT NULL,
    verdict     TEXT NOT NULL CHECK (verdict IN ('passed', 'failed', 'unknown')),
    report      JSONB NOT NULL,
    computed_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (mountpoint, day)
);
CREATE INDEX base_quality_daily_day ON base_quality_daily (day DESC);
