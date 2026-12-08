-- Écarts des sources SSR au combiné, minute par minute (pages Vigie, collecte « ssr_ecarts » du hub
-- C, éteinte par défaut). mh-poller recopie chaque minute les RMS radial, tangentiel, normal et
-- d'horloge (m) de ssr_source_state.rms pour chaque source comparée dans les 2 dernières minutes.
-- Aucune donnée personnelle. Éteindre la collecte efface la table ; purge à la durée de
-- conservation (182 jours au plus). Le hub Rust crée la table sans s'en servir.
CREATE TABLE IF NOT EXISTS ssr_deviation (
    minute       TIMESTAMPTZ NOT NULL,
    source_id    BIGINT NOT NULL REFERENCES ssr_sources(id) ON DELETE CASCADE,
    radial       DOUBLE PRECISION NOT NULL,
    along        DOUBLE PRECISION NOT NULL,
    cross_track  DOUBLE PRECISION NOT NULL,
    clock        DOUBLE PRECISION NOT NULL,
    PRIMARY KEY (minute, source_id)
);
