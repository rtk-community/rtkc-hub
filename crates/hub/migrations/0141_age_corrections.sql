-- Âge des corrections vu par les rovers (champ 13 de leurs phrases GGA, déjà gardé une journée dans
-- gga_points.diff_age) : médiane par point de montage servi et par heure, pour l'historique de la
-- fiche d'une base. Hub C seulement (le hub Rust n'écrit ni ne lit cette table) : réglage
-- « bases:age_corrections » du back-office, ÉTEINT PAR DÉFAUT ; l'éteindre vide la table ; gardée au
-- plus jusqu'au plafond de conservation (182 jours, purge horaire de mh-poller).
CREATE TABLE corr_age_hourly (
    mountpoint  TEXT NOT NULL,
    hour        TIMESTAMPTZ NOT NULL,
    samples     INTEGER NOT NULL CHECK (samples > 0),
    median_s    REAL NOT NULL,
    PRIMARY KEY (mountpoint, hour)
);
CREATE INDEX corr_age_hourly_hour ON corr_age_hourly (hour);
