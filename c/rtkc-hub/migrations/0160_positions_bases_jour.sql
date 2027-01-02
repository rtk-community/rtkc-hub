-- Positions journalières des bases : une position par base et par jour UTC terminé, médiane de x, y et z des lignes de
-- base_ppp du jour (rayon de 6 300 à 6 400 km, 12 lignes au moins : protocole gelé
-- docs/hub-c/mouvement-bases-protocole.md, § 1), pour que le mouvement des bases puisse être mesuré
-- au-delà des 30 jours du détail de base_ppp. Hub C seulement (le hub Rust n'écrit ni ne lit cette
-- table) : remplie par la purge horaire de mh-poller (et mh-hubctl purge) AVANT la purge du détail,
-- gardée selon le réglage « conservation:positions_bases » du back-office, de 120 à 3 650 jours,
-- 1 095 par défaut (3 ans). Position d'une base, déjà connue du hub : aucune donnée personnelle.
CREATE TABLE base_position_daily (
    mountpoint  TEXT NOT NULL,
    day         DATE NOT NULL,
    rows        INTEGER NOT NULL CHECK (rows >= 12),
    x           DOUBLE PRECISION NOT NULL,
    y           DOUBLE PRECISION NOT NULL,
    z           DOUBLE PRECISION NOT NULL,
    PRIMARY KEY (mountpoint, day)
);
CREATE INDEX base_position_daily_day ON base_position_daily (day);
