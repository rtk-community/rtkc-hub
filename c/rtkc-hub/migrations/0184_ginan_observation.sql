-- Ginan observé : ce que le hub lit réellement sur le point de montage de Ginan (hub C seulement :
-- mh-poller écrit, c/rtkc-hub/src/routes_ssr_obs.c lit ; docs/hub-c/ssr-observe.md).
--
-- Une seule ligne (id = 1), réécrite par mh-poller toutes les 30 s, SEULEMENT si le réglage
-- « ginan:observation » (settings) est allumé (éteint par défaut) ; éteindre efface la table.
-- Le hub lit le flux en client NTRIP, sur son propre caster (CASTER_HOST/CASTER_PORT), avec le
-- compte de service, 15 s au plus par contrôle.
--   etat      : 'absent' (point de montage non servi ou injoignable), 'muet' (aucun message SSR),
--               'perime' (messages SSR, aucun satellite exploitable), 'publie' ;
--   cause     : cause de l'état quand il n'est pas 'publie' (message du client NTRIP, âges…) ;
--   demande   : ce que le hub demande à Ginan au moment du contrôle (ssr_config, ginan_state) ;
--   observe   : {bytes, messages: {type: nombre}, ages} (ages : src/ssr_ages.h) ;
--   divergence, divergence_code, divergence_cause, divergence_depuis : demandé et observé ne
--               concordent pas ; `depuis` est gardé tant que la même divergence dure.
--
-- Retour arrière (hub arrêté) :
--   DROP TABLE ginan_observation;
--   DELETE FROM settings WHERE key = 'ginan:observation';
--   DELETE FROM _sqlx_migrations WHERE version = 184;
CREATE TABLE ginan_observation (
    id                 INTEGER PRIMARY KEY CHECK (id = 1),
    verifie_at         TIMESTAMPTZ NOT NULL DEFAULT now(),
    etat               TEXT NOT NULL CHECK (etat IN ('absent', 'muet', 'perime', 'publie')),
    cause              TEXT,
    demande            JSONB NOT NULL,
    observe            JSONB NOT NULL,
    divergence         BOOLEAN NOT NULL DEFAULT false,
    divergence_code    TEXT,
    divergence_cause   TEXT,
    divergence_depuis  TIMESTAMPTZ
);
