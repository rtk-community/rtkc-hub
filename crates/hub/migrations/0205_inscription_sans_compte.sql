-- Bases créées par une inscription sans compte et encore en validation. Sert à leurs places, comptées
-- par réseau et séparées de celles des Stations, et à effacer celles dont aucun flux n'est jamais venu.
-- La ligne (avec son adresse) part dès que la base quitte la validation. Lu et écrit par le hub C seulement.
CREATE TABLE base_inscription (
    mountpoint TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    peer_ip TEXT NOT NULL,
    since TIMESTAMPTZ NOT NULL DEFAULT now()
);
