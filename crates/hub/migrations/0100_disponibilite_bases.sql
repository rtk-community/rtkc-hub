-- Disponibilité des bases par quart d'heure (pages Vigie : Accueil, Statistiques, fiche d'une base).
-- Écrite par le hub C seulement (mh-poller, à chaque relevé des sessions, toutes les 5 s), et
-- seulement si l'administrateur allume la collecte « disponibilite » (Système › Serveur ›
-- Conservation, éteinte par défaut). Aucune donnée personnelle. Purgée au plafond de conservation
-- (182 jours au plus) ; effacée en entier quand la collecte est éteinte. Le hub Rust crée la table
-- et ne s'en sert pas.
--   slot      : début du quart d'heure (UTC, multiple de 900 s)
--   polls     : relevés faits pendant le quart d'heure pour cette base (en service : active ou degraded)
--   up_polls  : relevés où la base était parmi les sources du caster
CREATE TABLE IF NOT EXISTS base_activity_15min (
    slot        TIMESTAMPTZ NOT NULL,
    mountpoint  TEXT NOT NULL,
    polls       INTEGER NOT NULL DEFAULT 0,
    up_polls    INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (slot, mountpoint)
);
CREATE INDEX IF NOT EXISTS base_activity_15min_mountpoint ON base_activity_15min (mountpoint, slot);
