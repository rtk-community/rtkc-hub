-- Escalade des alertes (hub C seulement, éteinte d'origine : réglage « alertes:escalade » de settings,
-- c/rtkc-hub/src/alertes_escalade.h, docs/hub-c/alertes-escalade.md). Une ligne par alerte signalée
-- à la deuxième personne : une alerte n'est escaladée qu'une fois.
-- RGPD : ni l'adresse du destinataire ni le contenu du message, seulement l'alerte, la date et le
-- canal qui a réussi. Les lignes partent avec leur alerte (purge des alertes).
-- La migration n'écrit ni ne modifie aucune ligne existante : la table naît vide et le reste tant
-- que l'escalade n'est pas allumée.
CREATE TABLE alert_escalations (
    alert_id    BIGINT PRIMARY KEY REFERENCES alerts(id) ON DELETE CASCADE,
    at          TIMESTAMPTZ NOT NULL DEFAULT now(),
    email       BOOLEAN NOT NULL DEFAULT false,
    webhook     BOOLEAN NOT NULL DEFAULT false
);
CREATE INDEX alert_escalations_at ON alert_escalations (at DESC);
