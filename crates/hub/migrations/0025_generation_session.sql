-- Document 4 : session du caster qui a ouvert une génération de source (identifiant interne du
-- caster, sans adresse), pour rapprocher une génération des sessions vues par l'opérateur.
ALTER TABLE station_generations ADD COLUMN caster_session_id BIGINT;

CREATE OR REPLACE FUNCTION station_on_session() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE g BIGINT;
BEGIN
    IF NEW.kind = 'source' AND NEW.mountpoint IS NOT NULL
       AND EXISTS (SELECT 1 FROM bases WHERE mountpoint = NEW.mountpoint AND origin = 'local') THEN
        g := station_new_generation(NEW.mountpoint, 'source', 'source_connected');
        UPDATE station_generations SET caster_session_id = NEW.caster_id
         WHERE mountpoint = NEW.mountpoint AND kind = 'source' AND generation = g;
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
