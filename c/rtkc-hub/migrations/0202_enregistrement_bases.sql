-- Enregistrement des mesures d'une base (archive RTCM), réglé dans sa fiche : faux, elle n'est ni
-- enregistrée ni remise. Distinct de rinex_allowed, qui refuse seulement les rovers. Vrai partout :
-- rien ne change pour une installation existante. Lu et écrit par le hub C seulement.
ALTER TABLE bases ADD COLUMN enregistrement BOOLEAN NOT NULL DEFAULT true;
