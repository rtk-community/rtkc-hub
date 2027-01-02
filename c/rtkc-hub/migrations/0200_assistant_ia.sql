-- Page « Assistant IA » : le fournisseur choisi, son adresse, la clé et la limite de dépense, sur une
-- seule ligne. Rien n'est choisi d'origine et rien n'est allumé. La clé est chiffrée par le hub avec
-- le secret du serveur, et liée à l'adresse pour laquelle elle a été saisie.
-- « actif » vide : jamais réglé. Une clé posée sur le serveur (ANTHROPIC_API_KEY) continue alors de
-- marcher comme avant.
CREATE TABLE ai_reglages (
    id               INTEGER PRIMARY KEY CHECK (id = 1),
    actif            BOOLEAN,
    fournisseur      TEXT CHECK (fournisseur IN ('anthropic', 'google', 'mistral', 'openai', 'reseau', 'compatible')),
    adresse          TEXT NOT NULL DEFAULT '',
    modele           TEXT NOT NULL DEFAULT '',
    cle_scellee      TEXT,
    cle_fin          TEXT NOT NULL DEFAULT '',
    cle_saisie_le    TIMESTAMPTZ,
    limite_demandes  INTEGER NOT NULL DEFAULT 100 CHECK (limite_demandes BETWEEN 1 AND 100000),
    plafond_usd      DOUBLE PRECISION NOT NULL DEFAULT 20,
    par_demande_usd  DOUBLE PRECISION NOT NULL DEFAULT 1,
    revision         BIGINT NOT NULL DEFAULT 1,
    updated_at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    CHECK (cle_scellee IS NULL OR fournisseur IS NOT NULL)
);
-- Les plafonds déjà réglés sont repris tels quels.
INSERT INTO ai_reglages (id, plafond_usd, par_demande_usd)
SELECT 1, COALESCE((SELECT monthly_eur FROM ai_budget WHERE id = 1), 20),
       COALESCE((SELECT per_request_max_eur FROM ai_budget WHERE id = 1), 1);

-- Le fournisseur de chaque demande, et son coût en dollars quand le prix est connu.
ALTER TABLE ai_requests ADD COLUMN provider TEXT;
ALTER TABLE ai_requests ADD COLUMN cost_usd DOUBLE PRECISION;
