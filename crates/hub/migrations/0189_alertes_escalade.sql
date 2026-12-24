-- Escalade des alertes (hub C seulement, éteinte d'origine : réglage « alertes:escalade » de settings,
-- c/rtkc-hub/src/alertes_escalade.h, docs/hub-c/alertes-escalade.md).
-- La migration n'écrit ni ne modifie aucune ligne existante. Tant que l'escalade n'est pas allumée, les
-- deux tables restent vides et le déclencheur ne change rien.
-- RGPD : ni l'adresse du destinataire ni le contenu du message. Les lignes partent avec leur alerte
-- (purge des alertes).

-- Une ligne par alerte signalée à la deuxième personne : la date, le niveau signalé et le canal qui a
-- réussi. Une alerte n'est signalée qu'une fois par niveau (de nouveau si elle devient critique).
CREATE TABLE alert_escalations (
    alert_id    BIGINT PRIMARY KEY REFERENCES alerts(id) ON DELETE CASCADE,
    at          TIMESTAMPTZ NOT NULL DEFAULT now(),
    level       TEXT NOT NULL CHECK (level IN ('warning', 'critical')),
    email       BOOLEAN NOT NULL DEFAULT false,
    webhook     BOOLEAN NOT NULL DEFAULT false
);
CREATE INDEX alert_escalations_at ON alert_escalations (at DESC);

-- Date du dernier passage d'une alerte ouverte à un niveau plus haut : le délai de l'escalade repart de là.
CREATE TABLE alert_level_rises (
    alert_id    BIGINT PRIMARY KEY REFERENCES alerts(id) ON DELETE CASCADE,
    at          TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- Escalade allumée seulement : une alerte qui monte à un niveau concerné par l'escalade est à acquitter
-- de nouveau (la réponse donnée à l'avertissement ne vaut pas pour l'alerte critique).
CREATE FUNCTION alert_level_rise() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
    r JSONB;
BEGIN
    SELECT value INTO r FROM settings WHERE key = 'alertes:escalade';
    IF r->'enabled' = 'true'::jsonb AND (NEW.level = 'critical' OR r->'critical_only' = 'false'::jsonb) THEN
        INSERT INTO alert_level_rises (alert_id) VALUES (NEW.id)
            ON CONFLICT (alert_id) DO UPDATE SET at = now();
        NEW.acked_at := NULL;
        NEW.acked_by := NULL;
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'escalade ne doit jamais empêcher d'enregistrer une alerte.
    RAISE WARNING 'escalade des alertes (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
CREATE TRIGGER alert_level_rise BEFORE UPDATE OF level ON alerts
    FOR EACH ROW
    WHEN (OLD.resolved_at IS NULL AND NEW.resolved_at IS NULL
          AND CASE NEW.level WHEN 'critical' THEN 3 WHEN 'warning' THEN 2 ELSE 1 END
              > CASE OLD.level WHEN 'critical' THEN 3 WHEN 'warning' THEN 2 ELSE 1 END)
    EXECUTE FUNCTION alert_level_rise();
