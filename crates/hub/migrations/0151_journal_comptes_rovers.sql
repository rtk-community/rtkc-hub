-- Journal des connexions par compte de rover, PROPRE AU HUB C (décision du propriétaire du
-- 15/12/2026, U2) : une ligne par session NTRIP ouverte avec un compte (rover_accounts), relevée
-- par mh-poller dans la liste des sessions du caster (champ « user »). Le hub Rust crée la table
-- mais n'y écrit jamais.
--
-- RGPD : le strict nécessaire. Ni adresse IP, ni position, ni logiciel : la base servie, le début,
-- la dernière fois vue ouverte et les octets envoyés. Conservation courte par défaut (7 jours) ;
-- l'administrateur peut l'allonger (réglage « rovers:comptes:journal », éteint par défaut, noté au
-- journal de modération) ; l'éteindre efface aussitôt ce qui dépasse 7 jours. Supprimer un compte
-- efface son journal.
CREATE TABLE rover_account_connections (
    -- sessions.id (sans clé étrangère : les sessions ont leur propre purge).
    session_id   BIGINT PRIMARY KEY,
    account_id   BIGINT NOT NULL REFERENCES rover_accounts(id) ON DELETE CASCADE,
    mountpoint   TEXT,
    started_at   TIMESTAMPTZ NOT NULL,
    last_seen_at TIMESTAMPTZ NOT NULL,
    sent_bytes   BIGINT NOT NULL DEFAULT 0 CHECK (sent_bytes >= 0)
);
CREATE INDEX rover_account_connections_compte ON rover_account_connections(account_id, started_at DESC);
CREATE INDEX rover_account_connections_vue ON rover_account_connections(last_seen_at);
