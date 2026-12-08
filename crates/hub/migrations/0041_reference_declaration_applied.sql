-- Document 9 : une déclaration de changement de référence est « consommée » par la première 1005
-- différente qui suit (effective dans les 7 derniers jours ou l'heure qui vient) : le hub prend
-- alors cette 1005 comme référence (ref_source = 'rtcm1005'), au lieu de garder l'ancienne
-- coordonnée ou une adoption PPP/réseau devenue sans objet. Le déclencheur de `bases` ouvre la
-- nouvelle génération de référence et émet l'événement `reference_changed` pour la station.
ALTER TABLE station_reference_declarations
    ADD COLUMN applied_at TIMESTAMPTZ;
CREATE INDEX station_reference_declarations_pending
    ON station_reference_declarations (mountpoint, effective_at DESC) WHERE applied_at IS NULL;

CREATE OR REPLACE FUNCTION base_positions_apply_declaration() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
    d RECORD;
BEGIN
    IF NEW.source <> 'rtcm1005' THEN
        RETURN NEW;
    END IF;
    SELECT id, reason INTO d FROM station_reference_declarations
     WHERE mountpoint = NEW.mountpoint AND applied_at IS NULL
       AND effective_at > now() - interval '7 days' AND effective_at < now() + interval '1 hour'
     ORDER BY effective_at DESC LIMIT 1;
    IF NOT FOUND THEN
        RETURN NEW;
    END IF;
    PERFORM set_config('hub.actor', 'station', true), set_config('hub.reason', 'reference_declared', true);
    UPDATE bases SET ref_x = NEW.x, ref_y = NEW.y, ref_z = NEW.z, ref_source = 'rtcm1005', updated_at = now()
     WHERE mountpoint = NEW.mountpoint;
    UPDATE station_reference_declarations SET applied_at = now() WHERE id = d.id;
    -- Alertes devenues sans objet : déplacement, écart attendu, écart PPP.
    UPDATE alerts SET resolved_at = now()
     WHERE resolved_at IS NULL
       AND key IN ('watch:moved:' || NEW.mountpoint, 'watch:declared:' || NEW.mountpoint, 'ppp:offset:' || NEW.mountpoint);
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'déclaration de référence (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;

CREATE TRIGGER base_positions_apply_declaration
    AFTER INSERT ON base_positions
    FOR EACH ROW EXECUTE FUNCTION base_positions_apply_declaration();
