-- État de station figé par fenêtre (document 3, accord du 1/11/2026) : deux lectures de la même
-- fenêtre rendent un contenu strictement identique. Tout ce que `/station/status` montre est donc
-- photographié à l'écriture de la fenêtre QC : état de la base, référence, générations, dernière
-- trame, détail du score.
ALTER TABLE stream_qc ADD COLUMN health_detail JSONB;
ALTER TABLE stream_qc ADD COLUMN station_snapshot JSONB;

CREATE OR REPLACE FUNCTION station_on_qc() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE st station_state%ROWTYPE; b bases%ROWTYPE;
BEGIN
    -- Sondes VBS et autres flux qui ne sont pas des bases : pas de compteurs.
    SELECT * INTO b FROM bases WHERE mountpoint = NEW.mountpoint;
    IF NOT FOUND THEN
        RETURN NEW;
    END IF;
    INSERT INTO station_state (mountpoint) VALUES (NEW.mountpoint) ON CONFLICT DO NOTHING;
    SELECT * INTO st FROM station_state WHERE mountpoint = NEW.mountpoint FOR UPDATE;
    IF b.origin IS DISTINCT FROM 'local'
       AND (st.last_qc_at IS NULL OR NEW.at - st.last_qc_at > interval '60 seconds') THEN
        PERFORM station_new_generation(NEW.mountpoint, 'source', 'stream_resumed');
    ELSIF b.origin = 'local' AND st.source_generation = 0 THEN
        PERFORM station_new_generation(NEW.mountpoint, 'source', 'first_seen');
    END IF;
    UPDATE station_state SET qc_seq = qc_seq + 1, last_qc_at = NEW.at
        WHERE mountpoint = NEW.mountpoint RETURNING * INTO st;
    NEW.seq := st.qc_seq;
    NEW.station_snapshot := jsonb_build_object(
        'state', b.state,
        'ref_source', b.ref_source,
        'has_ref', b.ref_x IS NOT NULL,
        'source_generation', st.source_generation,
        'reference_generation', st.reference_generation,
        -- Fenêtre avec trames : dernière trame à la fin de la fenêtre ; sinon dernière vue connue.
        'last_frame_at', CASE WHEN NEW.frames > 0 THEN NEW.at ELSE b.last_seen_at END,
        'source_since', (SELECT started_at FROM station_generations
                          WHERE mountpoint = NEW.mountpoint AND kind = 'source'
                            AND generation = st.source_generation));
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
