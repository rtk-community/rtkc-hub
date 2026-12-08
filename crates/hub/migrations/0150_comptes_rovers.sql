-- Comptes des rovers gérés depuis le back-office, PROPRES AU HUB C : le hub C en tire le fichier des comptes du caster (rover.auth, rover_auth_file du
-- caster C23) et le recharge à chaud. Le hub Rust crée les tables mais n'y écrit jamais.
--
-- RGPD : le strict nécessaire seulement. Un identifiant choisi par l'administrateur, l'empreinte
-- du mot de passe (jamais le mot de passe), les droits, le plafond de sessions et les dates. Ni
-- nom, ni courriel, ni position. Les changements sont notés au journal de modération
-- (moderation_log, cible « rover_account:<id> »), purgé au plafond de conservation du hub.
CREATE TABLE rover_accounts (
    id            BIGSERIAL PRIMARY KEY,
    -- Identifiant NTRIP : lettres, chiffres et « . _ @ + - », 1 à 64 (jamais « : » ni espace).
    username      TEXT NOT NULL UNIQUE CHECK (username ~ '^[A-Za-z0-9._@+-]{1,64}$'),
    -- Empreinte SHA-512 crypt « $6$rounds=N$sel$… » (format lu par le caster C23).
    password_hash TEXT NOT NULL CHECK (password_hash LIKE '$6$%'),
    -- Sessions simultanées au plus : -1 sans limite, 1 à 1000.
    max_sessions  INTEGER NOT NULL DEFAULT 1 CHECK (max_sessions = -1 OR max_sessions BETWEEN 1 AND 1000),
    -- Droits : toutes les bases, ou la liste des points de montage.
    all_mounts    BOOLEAN NOT NULL DEFAULT false,
    mounts        TEXT[] NOT NULL DEFAULT '{}',
    expires_at    TIMESTAMPTZ,
    suspended     BOOLEAN NOT NULL DEFAULT false,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    -- Au moins un droit (toutes les bases ou une liste), 500 points de montage au plus.
    CHECK (all_mounts OR cardinality(mounts) > 0),
    CHECK (cardinality(mounts) <= 500)
);

-- Points de montage réservés aux comptes : servis seulement à un compte qui y a droit. Tous les
-- autres restent ouverts à tous, comme avant (compatibilité : table vide, rien ne change).
CREATE TABLE rover_reserved_mounts (
    mountpoint TEXT PRIMARY KEY CHECK (mountpoint ~ '^[A-Za-z0-9_.-]{1,100}$'),
    created_at TIMESTAMPTZ NOT NULL DEFAULT now()
);
