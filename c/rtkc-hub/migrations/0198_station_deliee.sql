-- Délier retire tous les accès. Seul un nouvel accord humain peut rendre
-- le nom à cette même clé et à ce même récepteur. Les autres révocations
-- (suspension, remplacement, accès retiré) ne donnent pas cette possibilité.
ALTER TABLE station_cles ADD COLUMN deliee boolean NOT NULL DEFAULT false;
ALTER TABLE station_cles ADD CONSTRAINT station_deliee_sans_acces
    CHECK (NOT deliee OR revoked_at IS NOT NULL);
CREATE INDEX station_cles_deliees ON station_cles(mountpoint) WHERE deliee;

-- Le nettoyage périodique des demandes ne doit pas faire disparaître le
-- nom de la Station dans la liste des liaisons encore actives.
ALTER TABLE station_cles ADD COLUMN station_name text NOT NULL DEFAULT '';
UPDATE station_cles c SET station_name = p.name
FROM (SELECT DISTINCT ON (station_pub) station_pub,name FROM pairing_requests
      WHERE state='done' ORDER BY station_pub,updated_at DESC,id) p
WHERE p.station_pub=c.station_pub AND c.revoked_at IS NULL;
