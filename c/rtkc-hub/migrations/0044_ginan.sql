-- Ginan en mode réseau (étape 2 du plan PPP-SSR régional, docs/ginan-ppp-ssr-regional.md) :
-- bases données à Ginan et leur identifiant de récepteur (4 caractères, attribué une fois par
-- gnss-ssr et gardé : les fichiers SINEX et TRO de Ginan restent cohérents d'un jour à l'autre),
-- point de montage où Ginan publie son flux SSR (source du caster, mot de passe généré par le
-- back-office comme ceux de la sortie combinée et des éphémérides), flux SSR dont Ginan part pour
-- les orbites (NULL : la sortie combinée du hub ; '' : éphémérides radiodiffusées seules).
ALTER TABLE bases ADD COLUMN IF NOT EXISTS ginan_enabled BOOLEAN NOT NULL DEFAULT false;
ALTER TABLE bases ADD COLUMN IF NOT EXISTS ginan_id TEXT UNIQUE;

ALTER TABLE ssr_config ADD COLUMN IF NOT EXISTS ginan_enabled BOOLEAN NOT NULL DEFAULT false;
ALTER TABLE ssr_config ADD COLUMN IF NOT EXISTS ginan_mountpoint TEXT NOT NULL DEFAULT 'GINAN0';
ALTER TABLE ssr_config ADD COLUMN IF NOT EXISTS ginan_password TEXT;
ALTER TABLE ssr_config ADD COLUMN IF NOT EXISTS ginan_orbit_mountpoint TEXT;

-- Dernière génération des fichiers de Ginan (écrite par gnss-ssr) : bases données, bases écartées
-- et la raison, flux publié, date du dernier fichier réécrit.
CREATE TABLE IF NOT EXISTS ginan_state (
    id              INTEGER PRIMARY KEY CHECK (id = 1),
    status          TEXT NOT NULL,          -- disabled | no_dir | written | unchanged | error
    detail          TEXT,
    stations        JSONB NOT NULL DEFAULT '[]'::jsonb,
    skipped         JSONB NOT NULL DEFAULT '[]'::jsonb,
    -- Flux publié par Ginan sur le caster (sessions de source relevées par le back-office) :
    -- {live, since, received_bytes, last_seen}.
    stream          JSONB,
    written_at      TIMESTAMPTZ,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);
