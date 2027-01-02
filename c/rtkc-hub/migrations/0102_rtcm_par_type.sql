-- Messages RTCM par type (pages Vigie, collecte « rtcm » du hub C, éteinte par défaut).
-- mh-qc ajoute, à chaque fenêtre de 10 s d'une base suivie, le nombre et les octets (trame
-- complète) des messages de chaque type à l'heure en cours, et la durée observée. Aucune donnée
-- personnelle. Éteindre la collecte efface les deux tables ; purge à la durée de conservation
-- (182 jours au plus). Le hub Rust crée les tables sans s'en servir.
CREATE TABLE IF NOT EXISTS rtcm_counts (
    hour        TIMESTAMPTZ NOT NULL,
    mountpoint  TEXT NOT NULL,
    type        INTEGER NOT NULL,
    n           BIGINT NOT NULL DEFAULT 0,
    bytes       BIGINT NOT NULL DEFAULT 0,
    PRIMARY KEY (hour, mountpoint, type)
);
CREATE TABLE IF NOT EXISTS rtcm_observed (
    hour        TIMESTAMPTZ NOT NULL,
    mountpoint  TEXT NOT NULL,
    seconds     BIGINT NOT NULL DEFAULT 0,
    windows     INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (hour, mountpoint)
);
