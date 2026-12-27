-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Banc local jetable uniquement, après création de la base fictive TEMOIN.
BEGIN;
DO $$
DECLARE
    t bigint := 5 * floor(extract(epoch FROM now()) / 5) - 25;
    b jsonb := '{"etat":"ok","recues":5,"comparees":0,"pertes":null,"lacunes":0,"extra":"exclu"}';
    v jsonb;
    ancien boolean := false;
BEGIN
    INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,peer_ip,
                                 mountpoint,created_at,expires_at,reveal_before)
        VALUES ('banc','done','exclu','exclu','exclu','exclu','127.0.0.1',
                'TEMOIN',now()-interval '1 minute',now(),now());
    ASSERT vigie_deposer('TEMOIN','principal',t,b);
    ASSERT NOT vigie_deposer('TEMOIN','principal',t,b);
    ASSERT NOT vigie_deposer('TEMOIN','principal',t-5,b);
    ASSERT vigie_deposer('TEMOIN','principal',t+5,b);
    ASSERT vigie_deposer('TEMOIN','secours',t+5,b);
    v := vigie_continuite('TEMOIN',true,0);
    ASSERT v#>>'{pairing,state}'='done' AND v#>>'{pairing,mode}'='pairing';
    ASSERT v#>>'{witness,principal,stable}'='10' AND v#>>'{witness,secours,stable}'='5';
    ASSERT v::text NOT LIKE '%exclu%';
    ASSERT (SELECT sum((m->>'observe')::int) FROM jsonb_array_elements(v->'months') AS m)=10;
    ASSERT jsonb_typeof(v#>'{months,0,pertes}')='null';
    ASSERT vigie_deposer('TEMOIN','principal',t+15,b);
    ASSERT vigie_continuite('TEMOIN',true,0)#>>'{witness,principal,stable}'='5';
    BEGIN
        PERFORM vigie_deposer('TEMOIN','principal',t-120,b);
    EXCEPTION WHEN raise_exception THEN ancien := true;
    END;
    ASSERT ancien;
    INSERT INTO station_invitation_batches(id,body_sha256) VALUES ('banc','exclu');
    INSERT INTO station_invitations(id,batch_id,station_id,mountpoint,secret_sha256,scopes,state,expires_at)
        VALUES ('banc','banc','banc','TEMOIN','exclu','{}','claimed',now()+interval '1 hour');
    v := vigie_continuite('TEMOIN',true,0);
    ASSERT v#>>'{pairing,mode}'='invitation' AND v#>>'{pairing,state}'='accepted';
    ASSERT jsonb_typeof(v->'witness')='null';
    ASSERT v::text NOT LIKE '%exclu%';
END $$;
ROLLBACK;
