-- Rovers distincts par jour (pages Vigie, collecte « rovers_distincts » du hub C, éteinte par défaut).
-- Une ligne par jour UTC (début du jour), base servie et empreinte d'un rover : SHA-256 de
-- « sel | empreinte du compte d'appareil (sessions.user_hash, s'il y en a un) | adresse », le sel étant tiré à l'allumage et changé à chaque
-- extinction (réglage `collecte:rovers_distincts`). Ni compte ni adresse en clair. Éteindre la
-- collecte efface la table ; purge à la durée de conservation (182 jours au plus). Le hub Rust crée
-- la table sans s'en servir.
CREATE TABLE IF NOT EXISTS rover_ids_daily (
    day         TIMESTAMPTZ NOT NULL,
    mountpoint  TEXT NOT NULL,
    ident       TEXT NOT NULL,
    PRIMARY KEY (day, mountpoint, ident)
);
CREATE INDEX IF NOT EXISTS rover_ids_daily_mountpoint ON rover_ids_daily (mountpoint, day);
