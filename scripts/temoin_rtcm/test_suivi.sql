-- SPDX-License-Identifier: AGPL-3.0-or-later
BEGIN;
DO $$
DECLARE
    t bigint := floor(extract(epoch FROM now()))::bigint - 15;
    b jsonb := '{"etat":"fige","recues":0,"lacunes":null,"extra":"exclu"}';
    v jsonb;
BEGIN
    INSERT INTO bases(mountpoint,origin) VALUES ('SUIVI6','local');
    ASSERT vigie_continuite('ABSENT6',true,0) IS NULL;
    ASSERT vigie_continuite('SUIVI6',false,-1) IS NULL;
    ASSERT NOT (vigie_continuite('SUIVI6',true,0)->>'ever_source')::boolean;
    ASSERT vigie_relever('SUIVI6',t*1000,b);
    ASSERT vigie_relever('SUIVI6',(t+10)*1000,b);
    ASSERT NOT vigie_relever('SUIVI6',(t+10)*1000,b);
    v := vigie_continuite('SUIVI6',true,0);
    ASSERT v#>>'{witness,hub,etat}'='fige';
    ASSERT v::text NOT LIKE '%exclu%' AND NOT (v->'witness' ? 'secours');
    ASSERT (SELECT sum((m->>'observe')::int) FROM jsonb_array_elements(v->'months') AS m)=20;
    ASSERT (SELECT count(*) FROM vigie_reception_incident WHERE mp='SUIVI6')=1;
    ASSERT (v->>'ever_source')::boolean;
    -- Même si l'état change souvent, au plus une ligne par créneau de 15 minutes.
    INSERT INTO bases(mountpoint,origin) VALUES ('ALTERN6','local');
    FOR i IN 0..5 LOOP
        ASSERT vigie_relever('ALTERN6',(t-50+i*10)*1000,
                 b || jsonb_build_object('etat',CASE WHEN i%2=0 THEN 'silence' ELSE 'fige' END));
    END LOOP;
    ASSERT (SELECT count(*) BETWEEN 1 AND 2 FROM vigie_reception_incident WHERE mp='ALTERN6');
    -- Une base lente alterne entre ok et attente sans perdre la date de début.
    INSERT INTO bases(mountpoint,origin) VALUES ('LENTE6','local');
    FOR i IN 0..5 LOOP
        ASSERT vigie_relever('LENTE6',(t-50+i*10)*1000, CASE WHEN i%3=0
                 THEN '{"etat":"ok","recues":1,"lacunes":0}'::jsonb
                 ELSE '{"etat":"attente","recues":0,"lacunes":null}'::jsonb END);
    END LOOP;
    ASSERT (SELECT dernier-depuis FROM vigie_reception_jour WHERE mp='LENTE6' ORDER BY jour DESC LIMIT 1)=50;
    ASSERT vigie_relever('LENTE6',(t+10)*1000,b);
    ASSERT (SELECT dernier=depuis FROM vigie_reception_jour WHERE mp='LENTE6' ORDER BY jour DESC LIMIT 1);
END $$;
ROLLBACK;
