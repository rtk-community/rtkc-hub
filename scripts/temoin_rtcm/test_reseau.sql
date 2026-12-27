-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Seulement sur le cluster migré et jetable du banc.
BEGIN;
DO $$
DECLARE
    n integer;
    ligne text;
    t bigint := floor(extract(epoch FROM now()))::bigint - 15;
    b jsonb := '{"etat":"ok","recues":100,"lacunes":0,"pas":100,"id":23,"decalage_ms":35}';
    r jsonb;
BEGIN
    FOREACH n IN ARRAY ARRAY[1,50,500] LOOP
        INSERT INTO bases(mountpoint,origin) SELECT 'PARC'||i,'local' FROM generate_series(1,n) i
            ON CONFLICT DO NOTHING;
        FOR ligne IN SELECT mountpoint FROM bases WHERE mountpoint LIKE 'PARC%' LOOP
            PERFORM vigie_relever(ligne,(t+10)*1000,b);
        END LOOP;
        r := vigie_reseau(NULL);
        ASSERT (SELECT count(*) FROM jsonb_array_elements(r->'items') j
                WHERE j->>'mp' LIKE 'PARC%' AND j#>>'{hub,etat}'='ok' AND j->>'live' IS NULL) = n;
        ASSERT r::text NOT LIKE '%token_id%' AND r::text NOT LIKE '%station_pub%';
    END LOOP;
    INSERT INTO station_tokens(token_id,mountpoint,secret_hash) VALUES ('fictif','PARC3','donnee-test');
    UPDATE bases SET state='quarantine' WHERE mountpoint='PARC1';
    UPDATE bases SET state='archived' WHERE mountpoint='PARC2';
    ASSERT (SELECT count(*) FROM jsonb_array_elements(vigie_reseau('{}')->'items') j
            WHERE j->>'mp' LIKE 'PARC%')=498;
    ASSERT NOT vigie_relever('PARC7',(t+11)*1000,b);
    ASSERT (SELECT sum(mesure)=10 FROM vigie_reception_jour WHERE mp='PARC7');
    ASSERT NOT vigie_relever('PARC8',(t-30)*1000,b);
    ASSERT NOT vigie_relever('PARC8',(t+10)*1000,b||'{"recues":0}'::jsonb);
    INSERT INTO bases(mountpoint,origin) VALUES ('TEMPS','local');
    ASSERT vigie_relever('TEMPS',(t-9)*1000,b);
    ASSERT vigie_relever('TEMPS',t*1000,b||'{"etat":"irregulier"}'::jsonb);
    ASSERT (SELECT sum(mesure)=19 AND sum(sain)=19 FROM vigie_reception_jour WHERE mp='TEMPS');
    ASSERT vigie_relever('TEMPS',(t+10)*1000,b||'{"etat":"attente","recues":0}'::jsonb);
    ASSERT (SELECT sum(mesure)=19 FROM vigie_reception_jour WHERE mp='TEMPS');
    ASSERT NOT vigie_horloge_decalee();
    UPDATE vigie_reception_jour SET etat='retard',dernier_bilan=dernier_bilan||'{"decalage_ms":4100}'::jsonb
      WHERE mp LIKE 'PARC%';
    ASSERT vigie_horloge_decalee();
    ASSERT (vigie_continuite('PARC7',true,0)->>'clock_shift')::boolean;
    UPDATE vigie_reception_jour SET dernier=dernier-80 WHERE mp LIKE 'PARC%';
    ASSERT NOT vigie_horloge_decalee();
    ASSERT (SELECT j#>>'{hub,etat}' IS NULL FROM jsonb_array_elements(vigie_reseau('{}')->'items') j
            WHERE j->>'mp'='PARC7');
END $$;
ROLLBACK;
