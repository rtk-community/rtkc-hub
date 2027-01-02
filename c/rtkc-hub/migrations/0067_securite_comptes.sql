-- Sécurité par défaut (12/11/2026, audit extérieur F-01 à F-06) :
-- - `session_gen` : génération des sessions d'un compte. Chaque jeton de session porte la
--   génération du compte au moment de la connexion ; changer ou réinitialiser le mot de passe
--   l'augmente, ce qui déconnecte toutes les sessions ouvertes du compte.
-- - `password_resets` : liens « mot de passe oublié » (courriel), à usage unique, 30 minutes ;
--   seule l'empreinte SHA-256 du jeton est gardée.
-- - `login_seen` : adresses d'où chaque compte s'est déjà connecté (alerte « adresse jamais vue »
--   pour un administrateur) ; adresse seule, aucune autre donnée.
ALTER TABLE users ADD COLUMN IF NOT EXISTS session_gen BIGINT NOT NULL DEFAULT 0;

CREATE TABLE IF NOT EXISTS password_resets (
    id          BIGSERIAL PRIMARY KEY,
    user_id     BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    token_hash  TEXT NOT NULL UNIQUE,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    expires_at  TIMESTAMPTZ NOT NULL,
    used_at     TIMESTAMPTZ
);
CREATE INDEX IF NOT EXISTS password_resets_user ON password_resets (user_id, created_at);

CREATE TABLE IF NOT EXISTS login_seen (
    user_id     BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    ip          TEXT NOT NULL,
    first_seen  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_seen   TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (user_id, ip)
);

-- Sessions du navigateur (décision du propriétaire, 12/11/2026 : « jusqu'à Se déconnecter »,
-- comme la Station) : cookie HttpOnly, SameSite=Strict, renouvellement glissant, un an au plus
-- sans activité. Seule l'empreinte SHA-256 du jeton est gardée ; révocable une par une, toutes
-- d'un coup, et au changement ou à la réinitialisation du mot de passe.
CREATE TABLE IF NOT EXISTS user_sessions (
    id          TEXT PRIMARY KEY,
    user_id     BIGINT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    token_hash  TEXT NOT NULL UNIQUE,
    ip          TEXT NOT NULL DEFAULT '',
    user_agent  TEXT NOT NULL DEFAULT '',
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_seen   TIMESTAMPTZ NOT NULL DEFAULT now(),
    revoked_at  TIMESTAMPTZ
);
CREATE INDEX IF NOT EXISTS user_sessions_user ON user_sessions (user_id) WHERE revoked_at IS NULL;
