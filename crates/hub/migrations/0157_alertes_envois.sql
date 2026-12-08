-- Historique des envois des notifications d'alerte (« Prévenu par » de la page Vigie « Alertes ») :
-- une ligne par envoi tenté, par canal. Hub C seulement (le hub Rust n'écrit ni ne lit cette table).
-- RGPD : seulement le nom du canal, jamais l'adresse du destinataire, le jeton ni le contenu.
-- Purge horaire de mh-poller : durée réglée par l'administrateur (clé « alertes:envois_jours » de
-- settings), 90 jours par défaut, 182 au plus.
CREATE TABLE alert_deliveries (
    id          BIGSERIAL PRIMARY KEY,
    alert_id    BIGINT NOT NULL REFERENCES alerts(id) ON DELETE CASCADE,
    channel     TEXT NOT NULL CHECK (channel IN ('email', 'telegram', 'webhook')),
    owner       BOOLEAN NOT NULL DEFAULT false,
    resolution  BOOLEAN NOT NULL DEFAULT false,
    ok          BOOLEAN NOT NULL,
    at          TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX alert_deliveries_alert ON alert_deliveries (alert_id);
CREATE INDEX alert_deliveries_at ON alert_deliveries (at);
