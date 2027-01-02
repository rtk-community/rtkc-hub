-- Document 11 : constats du document 10 connus par base (pour advice_changed), et auteur et motif
-- des changements d'état (by, reason) posés par le hub dans la transaction (hub.actor, hub.reason).
CREATE TABLE station_advice_state (
    mountpoint TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    codes      JSONB NOT NULL,
    at         TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE OR REPLACE FUNCTION station_on_base_update() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE g BIGINT; sev TEXT;
BEGIN
    IF NEW.state IS DISTINCT FROM OLD.state THEN
        sev := CASE NEW.state WHEN 'quarantine' THEN 'critical' WHEN 'degraded' THEN 'warning'
                              WHEN 'archived' THEN 'warning' ELSE 'info' END;
        PERFORM station_event(NEW.mountpoint, 'state_changed', sev,
            'état de la base : ' || OLD.state || ' → ' || NEW.state,
            jsonb_build_object('from', OLD.state, 'to', NEW.state,
                               'by', COALESCE(NULLIF(current_setting('hub.actor', true), ''), 'hub'),
                               'reason', NULLIF(current_setting('hub.reason', true), '')));
    END IF;
    IF (NEW.ref_x, NEW.ref_y, NEW.ref_z, NEW.ref_source)
       IS DISTINCT FROM (OLD.ref_x, OLD.ref_y, OLD.ref_z, OLD.ref_source) THEN
        g := station_new_generation(NEW.mountpoint, 'reference', COALESCE(NEW.ref_source, 'none'));
        PERFORM station_event(NEW.mountpoint, 'reference_changed', 'info',
            'nouvelle référence retenue par le hub (' || COALESCE(NEW.ref_source, 'aucune') || ')',
            jsonb_build_object('reference_generation', g, 'source', NEW.ref_source));
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;

-- Document 12 : antenne retenue par le hub. La 1033 d'abord, si elle nomme une antenne réelle ;
-- à défaut (absente, vide, ADVNULLANTENNA, NONE), le type IGS et le radôme déclarés par la station,
-- au format ANTEX (type sur 16 caractères, radôme sur 4).
CREATE FUNCTION base_antenna(mp TEXT, rcv JSONB) RETURNS TEXT LANGUAGE sql STABLE AS $$
    SELECT CASE
        WHEN COALESCE(split_part(upper(btrim(rcv->>'antenna')), ' ', 1), '') NOT IN ('', 'ADVNULLANTENNA', 'NONE')
            THEN rcv->>'antenna'
        ELSE COALESCE(
            (SELECT rpad(btrim(m.doc->'antenna'->>'igs_type'), 16)
                    || lpad(COALESCE(NULLIF(btrim(m.doc->'antenna'->>'radome'), ''), 'NONE'), 4)
               FROM station_metadata m
              WHERE m.mountpoint = mp AND btrim(COALESCE(m.doc->'antenna'->>'igs_type', '')) <> ''),
            rcv->>'antenna')
    END
$$;
