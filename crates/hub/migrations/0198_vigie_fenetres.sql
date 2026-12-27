-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Fenêtres QC sans double couverture et bilans distincts par point de lecture.
-- Conserver les données existantes ainsi que les droits des deux fonctions.
CREATE OR REPLACE FUNCTION vigie_deposer(point text, canal text, debut bigint, b jsonb)
RETURNS boolean LANGUAGE plpgsql AS $$
DECLARE
    j date := (to_timestamp(debut) AT TIME ZONE 'UTC')::date;
    avant vigie_rover_jour%ROWTYPE;
    e text := b->>'etat';
    n integer := (b->>'recues')::integer;
    c integer := (b->>'comparees')::integer;
    p integer := coalesce((b->>'pertes')::integer,0);
    l integer := coalesce((b->>'lacunes')::integer,0);
    premiere timestamptz := to_timestamp((b->>'premier_ms')::bigint / 1000.0);
    continu boolean;
    s integer;
    duree integer := CASE WHEN canal='hub' THEN 10 ELSE 5 END;
    depuis bigint;
BEGIN
    IF (canal<>'hub' AND debut % 5 <> 0) OR debut > extract(epoch FROM clock_timestamp()) - duree + 1
       OR debut < extract(epoch FROM clock_timestamp()) - 90
       OR n < 0 OR c < 0 OR p NOT BETWEEN 0 AND c OR l < 0 OR (e='ok' AND (n=0 OR p>0 OR l>0))
       OR premiere >= to_timestamp(debut + duree) THEN
        RAISE EXCEPTION 'fenêtre de mesure invalide';
    END IF;
    -- Le contrôle qualité ne doit pas attendre le dépôt facultatif d'un autre lecteur.
    IF canal='hub' THEN
        IF NOT pg_try_advisory_xact_lock(hashtext(point), hashtext(canal)) THEN RETURN false; END IF;
    ELSE
        PERFORM pg_advisory_xact_lock(hashtext(point), hashtext(canal));
    END IF;
    SELECT * INTO avant FROM vigie_rover_jour WHERE mp=point AND voie=canal ORDER BY jour DESC LIMIT 1;
    -- L'arrondi de capture peut décaler le début d'une seconde. Refuser
    -- les autres chevauchements, y compris au changement de jour UTC.
    IF debut - avant.dernier < duree - (CASE WHEN canal='hub' THEN 1 ELSE 0 END) THEN RETURN false; END IF;
    continu := coalesce(abs(debut-avant.dernier-duree) <= CASE WHEN canal='hub' THEN 1 ELSE 0 END,false);
    IF continu THEN duree := least(duree,debut-avant.dernier); END IF;
    depuis := CASE WHEN continu AND avant.etat=e THEN coalesce((avant.dernier_bilan->>'depuis')::bigint,debut) ELSE debut END;
    s := CASE WHEN e='ok' THEN duree + CASE WHEN continu THEN least(avant.stable,86400-duree) ELSE 0 END ELSE 0 END;
    IF NOT continu OR avant.etat <> e THEN
        INSERT INTO vigie_rover_incident VALUES (point,canal,debut,e);
    END IF;
    INSERT INTO vigie_rover_jour AS v VALUES
        (point,canal,j,debut,premiere,e,s,duree,CASE WHEN e='ok' THEN duree ELSE 0 END,n,c,p,l,
         CASE WHEN b->>'lacunes' IS NULL THEN 1 ELSE 0 END,
         jsonb_build_object('depuis',depuis,'pas',(b->>'pas')::integer,'id',(b->>'id')::integer,
           'recues',n,'comparees',c,'pertes',CASE WHEN c>0 THEN p END,
           'lacunes',(b->>'lacunes')::integer,'intervalle_ms',(b->>'intervalle_ms')::bigint,
           'crc',(b->>'crc')::integer,'incompletes',(b->>'incompletes')::integer,
           'repetitions',(b->>'repetitions')::integer,'inversions',(b->>'inversions')::integer,
           'hors_delai',(b->>'hors_delai')::integer,'station',(b->>'station')::integer))
    ON CONFLICT (mp,voie,jour) DO UPDATE SET dernier=debut, premier=least(v.premier,excluded.premier),
        etat=e,stable=s,mesure=v.mesure+duree,sain=v.sain+excluded.sain,recues=v.recues+n,
        comparees=v.comparees+c,perdues=v.perdues+p,lacunes=v.lacunes+l,
        incertain=v.incertain+excluded.incertain,dernier_bilan=excluded.dernier_bilan;
    IF avant.jour IS DISTINCT FROM j THEN
        DELETE FROM vigie_rover_jour WHERE mp=point AND voie=canal AND jour < j-CASE WHEN canal='hub' THEN 62 ELSE 400 END;
        DELETE FROM vigie_rover_incident WHERE mp=point AND voie=canal AND instant < debut-30*86400;
    END IF;
    RETURN true;
END $$;

CREATE OR REPLACE FUNCTION vigie_continuite(point text, equipe boolean, proprietaire bigint)
RETURNS jsonb LANGUAGE sql STABLE AS $$
WITH liaisons AS (
    SELECT state, created_at, updated_at, 'pairing' AS mode FROM pairing_requests
    WHERE (mountpoint=point OR links @> jsonb_build_array(jsonb_build_object('mountpoint',point)))
      AND state IN ('accepted','done')
    UNION ALL
    SELECT CASE WHEN i.state='confirmed' THEN 'done' ELSE 'accepted' END,
           i.created_at, (SELECT max(at) FROM moderation_log WHERE target=i.id AND action='station_invitation_confirmed'),
           'invitation'
    FROM station_invitations i WHERE i.mountpoint=point AND i.state IN ('claimed','confirmed')
), paire AS (
    (SELECT * FROM liaisons)
    UNION ALL
    SELECT 'done',last_at,last_at,'registre' FROM station_cles k
    WHERE mountpoint=point AND revoked_at IS NULL AND NOT EXISTS (SELECT FROM liaisons)
    ORDER BY created_at DESC LIMIT 1
), origine AS (
    SELECT coalesce((SELECT created_at FROM paire), '-infinity'::timestamptz) AS depuis
), releves AS (
    SELECT at, data FROM telemetry WHERE mountpoint=point AND at >= (SELECT depuis FROM origine)
    ORDER BY at DESC LIMIT 4
), actuel AS (
    SELECT DISTINCT ON (voie) * FROM vigie_rover_jour WHERE mp=point
    ORDER BY voie, jour DESC
), mois AS (
    SELECT date_trunc('month',jour::timestamp)::date AS periode, voie, sum(mesure) AS observe,
           sum(sain) AS bon, sum(recues) AS recues, sum(comparees) AS comparees,
           CASE WHEN sum(comparees)>0 THEN sum(perdues) END AS pertes,
           CASE WHEN sum(incertain)=0 THEN sum(lacunes) END AS lacunes
      FROM vigie_rover_jour WHERE mp=point AND voie IN ('principal','hub')
        AND jour >= (date_trunc('month',now() AT TIME ZONE 'UTC') - interval '11 months')::date
      GROUP BY 1,2
), bilans AS (
    SELECT voie,jsonb_agg((to_jsonb(m)-'voie') || jsonb_build_object('total',
        floor(extract(epoch FROM least(now() AT TIME ZONE 'UTC',periode+interval '1 month')-periode::timestamp)))
        ORDER BY periode DESC) AS serie FROM mois m GROUP BY voie
), journal AS (
    (SELECT to_timestamp(instant) AS at, voie AS canal, etat AS code
       FROM vigie_rover_incident WHERE mp=point AND instant >= extract(epoch FROM now())-2592000
         AND (equipe OR voie IN ('principal','hub')) ORDER BY instant DESC LIMIT 20)
    UNION ALL
    (SELECT at, 'acces', action FROM moderation_log WHERE equipe AND target=point
       AND at >= now()-interval '30 days'
       AND action IN ('station_token_issued','station_token_rotated','station_token_revoked',
                      'receiver_update_ordered','receiver_update_cancelled') ORDER BY at DESC LIMIT 20)
    UNION ALL
    (SELECT updated_at, 'station', state FROM station_updates WHERE equipe AND mountpoint=point
       AND updated_at >= now()-interval '30 days' ORDER BY updated_at DESC LIMIT 20)
    UNION ALL
    (SELECT updated_at, 'recepteur', state FROM receiver_updates WHERE equipe AND mountpoint=point
       AND updated_at >= now()-interval '30 days' ORDER BY updated_at DESC LIMIT 20)
)
SELECT jsonb_build_object(
    'mountpoint',point,'at',now(),'operator',equipe,
    'origine_mois',CASE WHEN EXISTS(SELECT FROM bilans WHERE voie='hub')
        OR NOT EXISTS(SELECT FROM bilans WHERE voie='principal') THEN 'hub' ELSE 'principal' END,
    'pairing',(SELECT row_to_json(p) FROM paire p),
    'last_use',(SELECT max(last_used_at) FROM station_tokens WHERE mountpoint=point
        AND last_used_at >= (SELECT depuis FROM origine) AND revoked_at IS NULL
        AND (expires_at IS NULL OR expires_at>now())),
    'first_telemetry',(SELECT min(at) FROM telemetry WHERE mountpoint=point AND at >= (SELECT depuis FROM origine)),
    'first_source',(SELECT min(started_at) FROM sessions WHERE mountpoint=point AND kind='source'
        AND started_at >= (SELECT depuis FROM origine)),
    'first_rover',(SELECT min(premier) FROM vigie_rover_jour WHERE mp=point AND voie IN ('principal','hub')
        AND premier >= (SELECT depuis FROM origine)),
    'samples',(SELECT jsonb_agg(jsonb_build_object('at',at,
        'frame',vigie_nombre(data#>'{receiver,last_byte_age_s}'),
        'crc',vigie_nombre(data#>'{receiver,crc_errors}'),
        'sessions',vigie_nombre(data#>'{network,source_sessions}'),
        'output',CASE WHEN jsonb_typeof(data#>'{network,outputs}')='array'
            THEN (data#>'{network,outputs}') @> '[{"connected":true}]'::jsonb END,
        'temp',vigie_nombre(data#>'{host,cpu_temp_c}'),'load',vigie_nombre(data#>'{host,load_1}'),
        'uptime',vigie_nombre(data#>'{host,uptime_s}'),
        'disk',coalesce(vigie_nombre(data#>'{services,disk_used_pct}'),vigie_nombre(data#>'{host,disk_used_pct}')),
        'refus',vigie_nombre(data#>'{services,telemetry_4xx}'),
        'errors',vigie_nombre(data#>'{services,telemetry_errors}'),
        'retries',vigie_nombre(data#>'{services,resumed_calls}'),
        'dropped',vigie_nombre(data#>'{services,reports_dropped}')) ORDER BY at DESC) FROM releves),
    'witness',(SELECT jsonb_object_agg(voie,dernier_bilan || jsonb_build_object(
        'at',to_timestamp(dernier+CASE WHEN voie='hub' THEN 10 ELSE 5 END),'etat',etat,
        'depuis',greatest((dernier_bilan->>'depuis')::numeric,ceil(extract(epoch FROM (SELECT depuis FROM origine)))),
        'stable',least(stable,dernier+CASE WHEN voie='hub' THEN 10 ELSE 5 END
                       -ceil(extract(epoch FROM (SELECT depuis FROM origine)))))) FROM actuel
        WHERE (equipe OR voie IN ('principal','hub')) AND to_timestamp(dernier) >= (SELECT depuis FROM origine)),
    -- Conserver le format historique des bancs sans lecteur QC.
    'months',coalesce((SELECT serie FROM bilans WHERE voie='hub'),(SELECT serie FROM bilans WHERE voie='principal')),
    'months_external',(SELECT serie FROM bilans WHERE voie='principal' AND EXISTS(SELECT FROM bilans WHERE voie='hub')),
    'history',(SELECT jsonb_agg(x ORDER BY x.at DESC) FROM (SELECT * FROM journal ORDER BY at DESC LIMIT 20) x),
    'busy',CASE WHEN equipe THEN EXISTS(SELECT 1 FROM station_updates WHERE mountpoint=point
        AND state IN ('planned','served','downloading','applied')) OR EXISTS(SELECT 1 FROM receiver_updates
        WHERE mountpoint=point AND state IN ('planned','served','downloading','running')) END,
    'confirmed',CASE WHEN equipe THEN (SELECT max(updated_at) FROM station_updates
        WHERE mountpoint=point AND state='confirmed' AND updated_at >= (SELECT depuis FROM origine)) END
) FROM bases WHERE mountpoint=point AND (equipe OR owner_id=proprietaire)
$$;
