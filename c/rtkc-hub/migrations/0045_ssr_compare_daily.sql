-- Écarts de chaque source SSR au combiné, jour par jour (UTC), un relevé par minute : de quoi
-- décider de mêler une source observatrice (Ginan, poids 0) sur plusieurs jours d'écarts
-- faibles plutôt que sur un instant (7/11).
CREATE TABLE IF NOT EXISTS ssr_source_daily (
    source_id   BIGINT NOT NULL REFERENCES ssr_sources(id) ON DELETE CASCADE,
    day         DATE NOT NULL,
    -- Relevés de la journée (un par minute au plus) et relevés sous les seuils.
    samples     INTEGER NOT NULL DEFAULT 0,
    ok_samples  INTEGER NOT NULL DEFAULT 0,
    -- Sommes des RMS radial, tangentiel, normal et horloge (m), pour la moyenne du jour.
    rms_sum     DOUBLE PRECISION[] NOT NULL DEFAULT '{0,0,0,0}',
    rms_max     DOUBLE PRECISION[] NOT NULL DEFAULT '{0,0,0,0}',
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (source_id, day)
);
