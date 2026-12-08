-- Sources SSR en NTRIP chiffré (TLS, souvent sur le port 443 : IGS RTS, BKG…). Le certificat du
-- caster est vérifié par les autorités publiques ; aucune option ne désactive la vérification.
ALTER TABLE ssr_sources ADD COLUMN tls BOOLEAN NOT NULL DEFAULT false;
