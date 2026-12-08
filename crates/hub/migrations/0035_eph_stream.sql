-- Flux d'éphémérides du réseau (gnss-qc → caster) : les éphémérides de toutes les bases suivies,
-- dédoublonnées, publiées sous un point de montage pour les bases dont le récepteur n'en sort
-- pas (X20P en RTCM 3 natif), les rovers et les stations. Le mot de passe de la source est
-- généré par le back-office au démarrage (db::bootstrap), comme celui de la sortie SSR.
ALTER TABLE ssr_config ADD COLUMN IF NOT EXISTS eph_enabled BOOLEAN NOT NULL DEFAULT true;
ALTER TABLE ssr_config ADD COLUMN IF NOT EXISTS eph_mountpoint TEXT NOT NULL DEFAULT 'EPH';
ALTER TABLE ssr_config ADD COLUMN IF NOT EXISTS eph_password TEXT;
