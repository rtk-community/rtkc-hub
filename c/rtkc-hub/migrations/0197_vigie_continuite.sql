-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Un seul point de lecture, celui du contrôle qualité du Hub. Les
-- éventuelles tables de l'ancien banc ne sont ni lues ni modifiées.
CREATE TABLE vigie_reception_jour (
    mp text REFERENCES bases(mountpoint) ON DELETE CASCADE,
    jour date,
    dernier bigint NOT NULL,
    premier timestamptz,
    depuis bigint NOT NULL,
    etat text NOT NULL,
    mesure integer NOT NULL CHECK (mesure BETWEEN 0 AND 86400),
    sain integer NOT NULL CHECK (sain BETWEEN 0 AND mesure),
    recues bigint NOT NULL,
    lacunes bigint NOT NULL,
    dernier_bilan jsonb NOT NULL,
    PRIMARY KEY(mp, jour)
);
CREATE TABLE vigie_reception_incident (
    mp text REFERENCES bases(mountpoint) ON DELETE CASCADE,
    creneau bigint,
    instant bigint NOT NULL,
    etat text NOT NULL,
    PRIMARY KEY(mp, creneau)
);

-- Les fenêtres d'attente d'un débit lent ne sont ni saines ni indisponibles.
-- Décompte par seconde couverte, sans doubler une seconde d'arrondi.
CREATE FUNCTION vigie_relever(point text, capture bigint, b jsonb)
RETURNS boolean LANGUAGE plpgsql STRICT AS $$
DECLARE
    debut bigint := (capture+999)/1000-10;
    j date := (to_timestamp(debut) AT TIME ZONE 'UTC')::date;
    avant vigie_reception_jour%ROWTYPE;
    e text := b->>'etat';
    n integer := (b->>'recues')::integer;
    l integer := coalesce((b->>'lacunes')::integer,0);
    premiere timestamptz := to_timestamp((b->>'premier_ms')::bigint / 1000.0);
    duree integer;
    origine bigint;
    bilan jsonb;
BEGIN
    IF debut > extract(epoch FROM clock_timestamp()) - 9 OR debut < extract(epoch FROM clock_timestamp()) - 90
       OR n IS NULL OR n < 0 OR l < 0 OR (e='ok' AND (n=0 OR l>0))
       OR e IS NULL OR e NOT IN ('ok','fige','silence','retard','invalide','degrade','pertes','inconnu',
            'irregulier','mesure','attente','horloge')
       OR premiere >= to_timestamp(debut + 10) THEN RETURN false; END IF;
    IF NOT pg_try_advisory_xact_lock(hashtext(point), hashtext('hub')) THEN RETURN false; END IF;
    SELECT * INTO avant FROM vigie_reception_jour WHERE mp=point ORDER BY jour DESC LIMIT 1;
    IF debut - avant.dernier < 9 THEN RETURN false; END IF;
    duree := CASE WHEN e IN ('mesure','attente','inconnu','horloge') THEN 0
                  WHEN debut-avant.dernier=9 THEN 9 ELSE 10 END;
    -- Entre deux corrections d'une base lente, l'attente prolonge l'état sain.
    origine := CASE WHEN (avant.etat=e OR (avant.etat IN ('ok','attente') AND e IN ('ok','attente')))
                          AND debut-avant.dernier<=11 THEN avant.depuis ELSE debut END;
    bilan := jsonb_build_object('pas',(b->>'pas')::integer,'id',(b->>'id')::integer,'recues',n,
        'lacunes',(b->>'lacunes')::integer,'intervalle_ms',(b->>'intervalle_ms')::bigint,
        'crc',(b->>'crc')::integer,'repetitions',(b->>'repetitions')::integer,
        'futures',(b->>'futures')::integer,'decalage_ms',(b->>'decalage_ms')::bigint);
    -- Au plus un début d'incident par quart d'heure, jamais pour un simple à-coup.
    IF origine=debut AND e IN ('fige','silence','pertes','invalide','retard') THEN
        INSERT INTO vigie_reception_incident VALUES (point,debut/900,debut,e) ON CONFLICT DO NOTHING;
    END IF;
    INSERT INTO vigie_reception_jour AS v VALUES
        (point,j,debut,premiere,origine,e,duree,CASE WHEN e IN ('ok','irregulier') THEN duree ELSE 0 END,n,l,bilan)
    ON CONFLICT (mp,jour) DO UPDATE SET dernier=debut, premier=least(v.premier,excluded.premier),
        depuis=origine,etat=e,mesure=least(86400,v.mesure+duree),sain=least(86400,v.sain+excluded.sain),
        recues=v.recues+n,lacunes=v.lacunes+l,dernier_bilan=bilan;
    IF avant.jour IS DISTINCT FROM j THEN
        DELETE FROM vigie_reception_jour WHERE mp=point AND jour<j-62;
        DELETE FROM vigie_reception_incident WHERE mp=point AND instant<debut-30*86400;
    END IF;
    RETURN true;
EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'Vigie, mesure ignorée (%)',SQLSTATE;
    RETURN false;
END $$;
REVOKE EXECUTE ON FUNCTION vigie_relever(text,bigint,jsonb) FROM PUBLIC;

CREATE VIEW vigie_points AS
SELECT mountpoint AS mp FROM bases WHERE origin='local' AND state IN ('active','degraded','validation');

CREATE VIEW vigie_dernier AS
SELECT DISTINCT ON (j.mp) j.mp,j.etat,j.depuis,to_timestamp(j.dernier+10) AS fin,j.dernier_bilan AS b
FROM vigie_reception_jour j JOIN vigie_points p ON p.mp=j.mp
WHERE j.jour >= (now() AT TIME ZONE 'UTC')::date-1
ORDER BY j.mp,j.jour DESC;

-- Indice collectif uniquement. Trois bases au moins et 80 % des observations
-- récentes hors tolérance avec le même décalage à une seconde près.
CREATE FUNCTION vigie_horloge_decalee() RETURNS boolean LANGUAGE sql STABLE AS $$
WITH mesures AS MATERIALIZED (
    SELECT (b->>'decalage_ms')::bigint AS age FROM vigie_dernier
    WHERE fin BETWEEN now()-interval '25 seconds' AND now()+interval '1 second'
      AND (b->>'recues')::int>0 AND b->>'decalage_ms' IS NOT NULL
), centre AS (SELECT percentile_disc(0.5) WITHIN GROUP (ORDER BY age) AS mediane FROM mesures)
SELECT count(*)>=3 AND 5*count(*) FILTER(WHERE (age < -1500 OR age > 3000)
       AND abs(age-mediane)<=1000)>=4*count(*) FROM mesures CROSS JOIN centre
$$;

CREATE FUNCTION vigie_reseau(sources text[]) RETURNS jsonb LANGUAGE sql STABLE AS $$
SELECT jsonb_build_object('installed',true,'at',now(),'caster_up',sources IS NOT NULL,
    'clock_shift',vigie_horloge_decalee(),
    'items',coalesce(jsonb_agg(jsonb_build_object('mp',p.mp,'live',p.mp=ANY(sources),
        'hub',coalesce(d.b || jsonb_build_object('depuis',d.depuis,'at',d.fin,
          'etat',CASE WHEN d.fin BETWEEN now()-interval '25 seconds' AND now()+interval '1 second'
              THEN d.etat END),'{}'::jsonb)) ORDER BY p.mp),'[]'::jsonb))
FROM vigie_points p LEFT JOIN vigie_dernier d USING(mp)
$$;
REVOKE ALL ON vigie_points,vigie_dernier FROM PUBLIC;
REVOKE EXECUTE ON FUNCTION vigie_horloge_decalee(),vigie_reseau(text[]) FROM PUBLIC;

CREATE FUNCTION vigie_nombre(v jsonb) RETURNS numeric LANGUAGE sql IMMUTABLE STRICT AS $$
    SELECT CASE WHEN jsonb_typeof(v)='number' THEN
        CASE WHEN v::numeric BETWEEN -100 AND 9007199254740991 THEN v::numeric END END
$$;

CREATE FUNCTION vigie_continuite(point text, equipe boolean, proprietaire bigint)
RETURNS jsonb LANGUAGE sql STABLE AS $$
WITH releves AS (
    SELECT at,data FROM telemetry WHERE mountpoint=point ORDER BY at DESC LIMIT 2
), mois AS (
    SELECT date_trunc('month',jour::timestamp)::date AS periode,sum(mesure) AS observe,
           sum(sain) AS bon,sum(recues) AS recues,sum(lacunes) AS lacunes
    FROM vigie_reception_jour WHERE mp=point GROUP BY 1
), lien AS (
    SELECT max(last_used_at) AS utilise FROM station_tokens WHERE mountpoint=point AND revoked_at IS NULL
       AND (expires_at IS NULL OR expires_at>now())
)
SELECT jsonb_build_object(
    'mountpoint',point,'at',now(),'operator',equipe,'clock_shift',vigie_horloge_decalee(),
    'last_use',(SELECT utilise FROM lien),
    'ever_source',last_seen_at IS NOT NULL OR EXISTS(SELECT FROM sessions WHERE mountpoint=point AND kind='source')
                 OR EXISTS(SELECT FROM vigie_reception_jour WHERE mp=point AND etat NOT IN ('silence','mesure')),
    'first_rover',(SELECT min(premier) FROM vigie_reception_jour WHERE mp=point),
    'first_telemetry',(SELECT min(at) FROM telemetry WHERE mountpoint=point),
    'first_source',(SELECT min(started_at) FROM sessions WHERE mountpoint=point AND kind='source'),
    'samples',(SELECT jsonb_agg(jsonb_build_object('at',at,
        'frame',vigie_nombre(data#>'{receiver,last_byte_age_s}'),
        'crc',vigie_nombre(data#>'{receiver,crc_errors}'),
        'output',CASE WHEN jsonb_typeof(data#>'{network,outputs}')='array'
            THEN (data#>'{network,outputs}') @> '[{"connected":true}]'::jsonb END,
        'temp',vigie_nombre(data#>'{host,cpu_temp_c}'),'load',vigie_nombre(data#>'{host,load_1}'),
        'uptime',vigie_nombre(data#>'{host,uptime_s}'),
        'disk',coalesce(vigie_nombre(data#>'{services,disk_used_pct}'),vigie_nombre(data#>'{host,disk_used_pct}')),
        'refus',vigie_nombre(data#>'{services,telemetry_4xx}'),
        'errors',vigie_nombre(data#>'{services,telemetry_errors}'),
        'retries',vigie_nombre(data#>'{services,resumed_calls}')) ORDER BY at DESC) FROM releves),
    'witness',(SELECT jsonb_build_object('hub',b || jsonb_build_object(
        'at',fin,'etat',etat,'depuis',depuis)) FROM vigie_dernier WHERE mp=point),
    'months',(SELECT jsonb_agg(to_jsonb(m) || jsonb_build_object('total',
        floor(extract(epoch FROM least(now() AT TIME ZONE 'UTC',periode+interval '1 month')-periode::timestamp)))
        ORDER BY periode DESC) FROM mois m)
) FROM bases WHERE mountpoint=point AND (equipe OR owner_id=proprietaire)
$$;
REVOKE EXECUTE ON FUNCTION vigie_continuite(text,boolean,bigint) FROM PUBLIC;
