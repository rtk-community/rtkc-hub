-- Âges des corrections SSR par constellation, par source (hub C seulement : mh-ssr écrit,
-- c/rtkc-hub/src/routes_ssr_obs.c lit ; docs/hub-c/ssr-observe.md).
--
-- Une ligne par source SSR lue, réécrite par mh-ssr toutes les 10 s, SEULEMENT si le réglage
-- « ssr:ages_detail » (settings) est allumé (éteint par défaut) ; éteindre efface la table.
--   ages : {"thresholds": {"orbit_s", "clock_s"}, "total": G, "constellations": {"G": G, …}} avec
--          G = {"satellites", "usable", "orbit": R, "clock": R},
--          R = {"n", "median_s", "p95_s", "max_s"} (src/ssr_ages.h).
-- Les colonnes age_orbit_s et age_clock_s de ssr_source_state (minimum des âges, comme le hub
-- Rust) ne changent pas.
--
-- Retour arrière (hub arrêté) :
--   DROP TABLE ssr_source_ages;
--   DELETE FROM settings WHERE key = 'ssr:ages_detail';
--   DELETE FROM _sqlx_migrations WHERE version = 183;
CREATE TABLE ssr_source_ages (
    source_id   BIGINT PRIMARY KEY REFERENCES ssr_sources(id) ON DELETE CASCADE,
    ages        JSONB NOT NULL,
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);
