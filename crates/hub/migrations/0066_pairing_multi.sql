-- Appairage de plusieurs récepteurs en une seule démarche (demande du propriétaire, 11/11/2026) :
-- `pipelines[i]` est le récepteur de la Station proposé sous le nom `proposed[i]` ; `links` garde,
-- pour chaque récepteur relié, sa base, son jeton (en clair jusqu'à la confirmation ou l'échéance,
-- comme `token`) et l'identifiant du jeton (pour l'annulation d'une validation automatique).
ALTER TABLE pairing_requests
    ADD COLUMN IF NOT EXISTS pipelines TEXT[] NOT NULL DEFAULT '{}',
    ADD COLUMN IF NOT EXISTS links     JSONB;
