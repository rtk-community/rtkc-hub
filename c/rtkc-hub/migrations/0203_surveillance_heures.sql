-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Cache dérivé. Aucune lecture des mesures pendant la migration.
-- Une heure pleine conserve toutes ses latences pour la médiane exacte.
CREATE TABLE watch_hour (
    mp text NOT NULL,
    h timestamptz NOT NULL,
    pret boolean NOT NULL DEFAULT false,
    latences double precision[],
    satellites double precision,
    effectif bigint,
    PRIMARY KEY (mp,h)
);
CREATE INDEX watch_hour_attente ON watch_hour (h,mp) WHERE NOT pret;

-- Un seul marquage par heure et par base dans une écriture groupée. La ligne
-- existe aussi pour une heure vide ou en cours de construction. Le conflit
-- attend la fin d'un calcul concurrent avant d'invalider son résultat.
CREATE FUNCTION watch_invalider() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    INSERT INTO watch_hour AS w (mp,h)
    SELECT DISTINCT mountpoint, date_bin('1 hour',at,timestamptz '2000-01-01 00:00+00')
      FROM changements WHERE at >= statement_timestamp()-interval '25 hours'
    ORDER BY 1,2
    ON CONFLICT (mp,h) DO UPDATE SET pret=false, latences=NULL, satellites=NULL, effectif=NULL
    WHERE w.pret;
    RETURN NULL;
END $$;

CREATE FUNCTION watch_vider() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    DELETE FROM watch_hour;
    RETURN NULL;
END $$;

CREATE FUNCTION watch_preparer() RETURNS void LANGUAGE plpgsql AS $$
DECLARE borne timestamptz := date_bin('1 hour',now(),timestamptz '2000-01-01 00:00+00');
BEGIN
    DELETE FROM watch_hour WHERE h < borne - interval '24 hours' OR h > borne + interval '1 hour';
    IF NOT EXISTS (SELECT FROM watch_config WHERE id=1 AND enabled) THEN RETURN; END IF;
    INSERT INTO watch_hour(mp,h)
    SELECT b.mountpoint, t.h FROM bases b
    CROSS JOIN (SELECT borne-j*interval '1 hour' FROM generate_series(1,23) j) t(h)
    WHERE b.state IN ('active','degraded','quarantine')
      AND (b.origin='local' OR b.qc_enabled OR b.ppp_enabled OR b.rtk_enabled)
      AND NOT EXISTS (SELECT FROM watch_hour w WHERE w.mp=b.mountpoint AND w.h=t.h)
    ORDER BY 1,2 ON CONFLICT DO NOTHING;
END $$;

-- Toujours appelé hors transaction explicite, un lot par appel. La seconde
-- requête voit les écritures validées avant la prise de chaque verrou.
CREATE FUNCTION watch_remplir(taille integer) RETURNS integer LANGUAGE plpgsql AS $$
DECLARE
    lot watch_hour[];
    nombre integer;
BEGIN
    SELECT array_agg(x.ligne) INTO lot FROM (
        SELECT w AS ligne FROM watch_hour w
        WHERE NOT pret AND h <= now()-interval '1 hour'
        ORDER BY h,mp LIMIT greatest(1,least(taille,128)) FOR UPDATE SKIP LOCKED
    ) x;
    IF lot IS NULL THEN RETURN 0; END IF;
    UPDATE watch_hour w SET pret=true, latences=s.l, satellites=s.sat, effectif=s.n
    FROM unnest(lot) t
    CROSS JOIN LATERAL (
        SELECT array_agg(latency_ms_avg) FILTER (WHERE latency_ms_avg IS NOT NULL) l,
               sum(nb) sat, count(nb) n
        FROM (
            SELECT latency_ms_avg, CASE WHEN frames>0 THEN
                (SELECT sum(v::text::float8) FROM jsonb_each(q.sats) kv(k,v)) END nb
            FROM stream_qc q WHERE q.mountpoint=t.mp AND q.at>=t.h AND q.at<t.h+interval '1 hour'
        ) a
    ) s
    WHERE w.mp=t.mp AND w.h=t.h;
    GET DIAGNOSTICS nombre = ROW_COUNT;
    RETURN nombre;
END $$;

-- Les deux bords glissants et toute heure absente ou invalidée viennent du
-- détail, dans le même instantané que les résumés. Les bornes sont strictes.
CREATE FUNCTION watch_historique(nom text, instant timestamptz)
RETURNS TABLE(latence float8, satellites float8) LANGUAGE sql STABLE AS $$
WITH bornes AS (
    SELECT instant-interval '24 hours' debut, instant-interval '1 hour' fin,
           date_bin('1 hour',instant,timestamptz '2000-01-01 00:00+00') heure
), plages AS MATERIALIZED (
    SELECT t.h,w.pret,w.latences,w.satellites,w.effectif,debut,fin
    FROM bornes CROSS JOIN LATERAL (SELECT heure-j*interval '1 hour' FROM generate_series(1,24) j) t(h)
    LEFT JOIN watch_hour w ON w.mp=nom AND w.h=t.h AND t.h>debut AND t.h+interval '1 hour'<=fin
), parties AS MATERIALIZED (
    SELECT latences, satellites, effectif FROM plages WHERE pret
    UNION ALL
    SELECT r.* FROM plages p
    CROSS JOIN LATERAL (
        SELECT array_agg(latency_ms_avg) FILTER (WHERE latency_ms_avg IS NOT NULL),
               sum(nb), count(nb)
        FROM (
            SELECT latency_ms_avg, CASE WHEN frames>0 THEN
                (SELECT sum(v::text::float8) FROM jsonb_each(q.sats) kv(k,v)) END nb
            FROM stream_qc q WHERE q.mountpoint=nom AND q.at>=p.h AND q.at<p.h+interval '1 hour'
               AND q.at>p.debut AND q.at<p.fin
        ) a
    ) r WHERE p.pret IS NOT TRUE
)
SELECT (SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY valeur)
        FROM parties CROSS JOIN unnest(latences) u(valeur)),
       sum(satellites)/nullif(sum(effectif)::float8,0)
FROM parties
$$;

-- Prendre le verrou sur la table active en dernier. Les deux côtés d'une
-- correction comptent, même si la mesure a changé d'heure ou de nom.
CREATE TRIGGER watch_ajout AFTER INSERT ON stream_qc
REFERENCING NEW TABLE AS changements FOR EACH STATEMENT EXECUTE FUNCTION watch_invalider();
CREATE TRIGGER watch_retrait AFTER DELETE ON stream_qc
REFERENCING OLD TABLE AS changements FOR EACH STATEMENT EXECUTE FUNCTION watch_invalider();
CREATE TRIGGER watch_avant AFTER UPDATE ON stream_qc
REFERENCING OLD TABLE AS changements FOR EACH STATEMENT EXECUTE FUNCTION watch_invalider();
CREATE TRIGGER watch_apres AFTER UPDATE ON stream_qc
REFERENCING NEW TABLE AS changements FOR EACH STATEMENT EXECUTE FUNCTION watch_invalider();
CREATE TRIGGER watch_troncature AFTER TRUNCATE ON stream_qc
FOR EACH STATEMENT EXECUTE FUNCTION watch_vider();
