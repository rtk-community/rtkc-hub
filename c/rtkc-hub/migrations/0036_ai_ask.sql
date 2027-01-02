-- « Demander à l’assistant IA » : escalade vers un modèle d’IA, à la demande d'un opérateur, avec un
-- budget mensuel (coût estimé) et un journal de chaque appel (question, contexte envoyé, réponse,
-- jetons, coût). La clé d'API reste dans l'environnement du serveur (ANTHROPIC_API_KEY), jamais ici.
CREATE TABLE ai_requests (
    id             BIGSERIAL PRIMARY KEY,
    created_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    created_by     BIGINT REFERENCES users(id) ON DELETE SET NULL,
    kind           TEXT NOT NULL DEFAULT 'ask' CHECK (kind IN ('ask', 'review', 'incident')),
    mountpoint     TEXT,
    question       TEXT NOT NULL,
    model          TEXT NOT NULL,
    context_chars  INTEGER NOT NULL DEFAULT 0,
    status         TEXT NOT NULL DEFAULT 'pending' CHECK (status IN ('pending', 'done', 'failed', 'refused')),
    answer         TEXT,
    error          TEXT,
    input_tokens   INTEGER,
    output_tokens  INTEGER,
    cost_eur       DOUBLE PRECISION,
    finished_at    TIMESTAMPTZ
);
CREATE INDEX ai_requests_month ON ai_requests(created_at DESC);

-- Budget mensuel (ligne unique), modifiable par un administrateur.
CREATE TABLE ai_budget (
    id                  INTEGER PRIMARY KEY CHECK (id = 1),
    monthly_eur         DOUBLE PRECISION NOT NULL DEFAULT 20,
    per_request_max_eur DOUBLE PRECISION NOT NULL DEFAULT 1,
    model               TEXT NOT NULL DEFAULT 'claude-sonnet-5-5',
    updated_at          TIMESTAMPTZ NOT NULL DEFAULT now()
);
INSERT INTO ai_budget (id) VALUES (1) ON CONFLICT (id) DO NOTHING;
