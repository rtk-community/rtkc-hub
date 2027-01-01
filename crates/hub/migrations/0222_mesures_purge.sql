-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Fenêtres glissantes : retirer ensemble toutes les partitions entièrement
-- expirées. Le DELETE habituel garde la borne exacte sur le jour entamé,
-- l'historique et les éventuelles arrivées tardives.
CREATE FUNCTION mesures_entretenir(duree integer) RETURNS integer
LANGUAGE plpgsql SET search_path = pg_catalog, public AS $$
DECLARE
    maintenant date := (now() AT TIME ZONE 'UTC')::date;
    limite date := ((now() - make_interval(days => duree)) AT TIME ZONE 'UTC')::date;
    jour_ouvert date;
    tab text;
    nom text;
    retirees integer := 0;
BEGIN
    IF duree IS NULL OR duree < 1 THEN RAISE EXCEPTION 'durée absente'; END IF;
    IF NOT EXISTS (SELECT FROM mesures_jours WHERE NOT historique AND jour < limite)
       AND NOT EXISTS (SELECT FROM generate_series(0,2) i
        WHERE maintenant+i >= (SELECT jour FROM mesures_jours WHERE historique)
          AND NOT EXISTS (SELECT FROM mesures_jours WHERE jour=maintenant+i AND NOT historique))
    THEN RETURN 0; END IF;
    -- Ne pas mettre en attente la collecte si une sauvegarde lit déjà les tables.
    LOCK TABLE ONLY stream_qc, ONLY stream_sky IN ACCESS EXCLUSIVE MODE NOWAIT;
    FOR jour_ouvert IN SELECT jour FROM mesures_jours WHERE NOT historique AND jour < limite ORDER BY jour LOOP
        FOREACH tab IN ARRAY ARRAY['stream_qc','stream_sky'] LOOP
            nom := tab || '_part_' || to_char(jour_ouvert,'YYYYMMDD');
            IF NOT EXISTS (SELECT FROM pg_inherits WHERE inhparent=tab::regclass
                            AND inhrelid=to_regclass('public.'||nom)) THEN
                RAISE EXCEPTION 'partition attendue absente';
            END IF;
            EXECUTE format('DROP TABLE public.%I', nom);
        END LOOP;
        DELETE FROM mesures_jours WHERE jour=jour_ouvert AND NOT historique;
        retirees := retirees + 1;
    END LOOP;
    FOR i IN 0..2 LOOP
        PERFORM mesures_ouvrir(maintenant+i);
    END LOOP;
    RETURN retirees;
EXCEPTION WHEN lock_not_available THEN
    RETURN -1;
END $$;
-- Le modèle de restauration reçoit les jours de la copie, jamais ceux de la machine.
SELECT mesures_entretenir(182) WHERE current_database() <> 'hub_restauration';
