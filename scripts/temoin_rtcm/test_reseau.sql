-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Cluster de test uniquement. Rien n'est visible des lecteurs QC hors transaction.
BEGIN;
DO $$
DECLARE
    n integer;
    ligne text;
    t bigint := floor(extract(epoch FROM now()))::bigint - 15;
    b jsonb := '{"etat":"ok","recues":100,"comparees":0,"pertes":null,"lacunes":0,"pas":100,"id":23}';
    r jsonb;
    debut timestamptz;
BEGIN
    FOREACH n IN ARRAY ARRAY[1,50,500] LOOP
        INSERT INTO bases(mountpoint,origin) SELECT 'PARC'||i,'local' FROM generate_series(1,n) i
            ON CONFLICT DO NOTHING;
        INSERT INTO station_cles(station_pub,pipeline,mountpoint,created_at,last_at)
            SELECT 'cle-fictive',i::text,'PARC'||i,now()-interval '1 hour',now()-interval '1 hour'
            FROM generate_series(1,n) i ON CONFLICT DO NOTHING;
        INSERT INTO station_tokens(token_id,mountpoint,secret_hash)
            SELECT 'fictif'||i,'PARC'||i,'donnee-test-'||i FROM generate_series(1,n) i ON CONFLICT DO NOTHING;
        FOR ligne IN SELECT mountpoint FROM bases WHERE mountpoint LIKE 'PARC%' LOOP
            PERFORM vigie_relever(ligne,(t+10)*1000,b);
        END LOOP;
        debut := clock_timestamp();
        r := vigie_reseau(NULL);
        RAISE NOTICE 'Vue de % points en % ms',n,1000*extract(epoch FROM clock_timestamp()-debut);
        ASSERT jsonb_array_length(r->'items') = n;
        ASSERT (SELECT count(*) FROM jsonb_array_elements(r->'items') j
                WHERE j#>>'{hub,etat}'='ok' AND j->>'live' IS NULL) = n;
        ASSERT r::text NOT LIKE '%fictif%';
    END LOOP;
    -- Un second lecteur décalé ne doit pas doubler le temps couvert.
    ASSERT NOT vigie_relever('PARC7',(t+11)*1000,b);
    ASSERT (SELECT sum(mesure)=10 FROM vigie_rover_jour WHERE mp='PARC7');
    ASSERT vigie_relever('PARC8',(t-30)*1000,b) IS FALSE;
    -- Deux fenêtres décalées de 9 secondes ne couvrent que 19 secondes.
    DELETE FROM vigie_rover_jour WHERE mp='PARC9';
    DELETE FROM vigie_rover_incident WHERE mp='PARC9';
    ASSERT vigie_relever('PARC9',(t-9)*1000,b);
    ASSERT vigie_relever('PARC9',t*1000,b);
    ASSERT (SELECT sum(mesure)=19 AND sum(sain)=19 AND max(stable)=19
            FROM vigie_rover_jour WHERE mp='PARC9' AND voie='hub');
    -- La stabilité présentée ne peut précéder la liaison actuellement connue.
    UPDATE station_cles SET last_at=to_timestamp(t-10) WHERE mountpoint='PARC9';
    r := vigie_continuite('PARC9',true,NULL);
    ASSERT (r#>>'{witness,hub,stable}')::int=10 AND (r#>>'{witness,hub,depuis}')::bigint=t-10;
    -- Un banc externe ancien ne remplace jamais le bilan du Hub.
    ASSERT vigie_deposer('PARC7','principal',t-t%5-30,b || '{"recues":42,"comparees":42}'::jsonb);
    r := vigie_continuite('PARC7',true,NULL);
    ASSERT r->>'origine_mois'='hub';
    ASSERT r#>>'{months,0,recues}'='100' AND r#>>'{months_external,0,recues}'='42';
    UPDATE bases SET state='quarantine' WHERE mountpoint='PARC1';
    UPDATE bases SET state='archived' WHERE mountpoint='PARC2';
    UPDATE station_tokens SET expires_at=now()-interval '1 minute' WHERE mountpoint='PARC3';
    UPDATE station_cles SET revoked_at=now() WHERE mountpoint='PARC4';
    UPDATE station_tokens SET revoked_at=now() WHERE mountpoint='PARC5';
    ASSERT jsonb_array_length(vigie_reseau('{}')->'items') = 495;
    UPDATE station_cles SET last_at=now() WHERE mountpoint='PARC6';
    ASSERT (SELECT j#>>'{hub,etat}' IS NULL FROM jsonb_array_elements(vigie_reseau('{}')->'items') j
            WHERE j->>'mp'='PARC6');
END $$;
ROLLBACK;
