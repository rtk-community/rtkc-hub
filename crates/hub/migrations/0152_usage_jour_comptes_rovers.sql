-- Total d'usage par jour des comptes de rover, PROPRE AU HUB C : par compte, jour (UTC, début de la session) et base, le nombre de sessions, la
-- durée connectée et les octets envoyés, tirés du journal des connexions (0151) avant qu'il soit
-- purgé. Le hub Rust crée la table mais n'y écrit jamais.
--
-- RGPD : rien n'est gardé par défaut. C'est un réglage de l'administrateur (« rovers:comptes:usage »,
-- éteint par défaut, noté au journal de modération, avec le rappel de l'indiquer dans la politique
-- de confidentialité) ; l'éteindre efface aussitôt tous les totaux. Ni adresse ni position ; un
-- compte supprimé emporte ses totaux.
CREATE TABLE rover_account_usage_daily (
    account_id  BIGINT NOT NULL REFERENCES rover_accounts(id) ON DELETE CASCADE,
    day         DATE NOT NULL,
    mountpoint  TEXT NOT NULL DEFAULT '',
    sessions    BIGINT NOT NULL CHECK (sessions >= 0),
    duration_s  BIGINT NOT NULL CHECK (duration_s >= 0),
    sent_bytes  BIGINT NOT NULL CHECK (sent_bytes >= 0),
    PRIMARY KEY (account_id, day, mountpoint)
);
CREATE INDEX rover_account_usage_daily_jour ON rover_account_usage_daily(day);
