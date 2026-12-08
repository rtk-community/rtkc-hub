-- Octets reçus pendant une génération de source (API des stations, document 4) : tenus à jour à
-- chaque fenêtre QC, au lieu d'être recomptés à chaque lecture d'une Station sur toutes les
-- fenêtres de la génération (jusqu'à 30 jours : 260 000 lignes par base). Cette somme faisait
-- dépasser son délai à la Station dès que le disque était occupé, par exemple pendant la
-- sauvegarde de nuit (docs/exploitation/coupure-nuit-0230.md).
ALTER TABLE station_generations ADD COLUMN bytes BIGINT;

-- Reprise de l'existant, une fois : même somme que celle que faisait la lecture.
UPDATE station_generations g
   SET bytes = (SELECT sum(q.bytes)::bigint FROM stream_qc q
                 WHERE q.mountpoint = g.mountpoint AND q.at >= g.started_at
                   AND q.at < COALESCE(g.ended_at, 'infinity'))
 WHERE g.kind = 'source';

-- Fenêtre QC : même fonction qu'en 0018, plus le cumul des octets sur la génération de source
-- qui contient l'instant de la fenêtre (même règle que l'ancienne somme).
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
    UPDATE station_generations SET bytes = COALESCE(bytes, 0) + NEW.bytes
        WHERE mountpoint = NEW.mountpoint AND kind = 'source'
          AND started_at <= NEW.at AND NEW.at < COALESCE(ended_at, 'infinity');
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
