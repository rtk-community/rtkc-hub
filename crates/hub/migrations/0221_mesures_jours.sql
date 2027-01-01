-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Chaque ancienne table reste en place avec ses index. La borne est commune aux
-- deux historiques et exclut le premier jour du nouveau calendrier UTC.
-- Toute cette migration passe dans une transaction du lanceur.
SET LOCAL lock_timeout = '2s';
LOCK TABLE stream_qc, stream_sky IN ACCESS EXCLUSIVE MODE;

CREATE TABLE mesures_jours (
    jour date NOT NULL CHECK (jour BETWEEN date '0001-01-01' AND date '9999-12-30'),
    historique boolean NOT NULL,
    PRIMARY KEY (jour, historique)
);
CREATE UNIQUE INDEX mesures_jours_pivot ON mesures_jours (historique) WHERE historique;
INSERT INTO mesures_jours
SELECT greatest((now() AT TIME ZONE 'UTC')::date,
                (SELECT (max(at) AT TIME ZONE 'UTC')::date + 1 FROM stream_qc),
                (SELECT (max(at) AT TIME ZONE 'UTC')::date + 1 FROM stream_sky)), true;

ALTER TABLE stream_qc RENAME TO stream_qc_part_avant;
ALTER TABLE stream_sky RENAME TO stream_sky_part_avant;
DROP TRIGGER station_qc ON stream_qc_part_avant;
DROP TRIGGER watch_ajout ON stream_qc_part_avant;
DROP TRIGGER watch_retrait ON stream_qc_part_avant;
DROP TRIGGER watch_avant ON stream_qc_part_avant;
DROP TRIGGER watch_apres ON stream_qc_part_avant;
DROP TRIGGER watch_troncature ON stream_qc_part_avant;

-- Les séquences d'origine restent les seules sources d’identifiants. PostgreSQL
-- n'accepte pas de clé primaire globale sans la clé de partition. On garde la
-- clé sur id de l’historique et la même clé dans chaque partition nouvelle.
CREATE TABLE stream_qc (LIKE stream_qc_part_avant INCLUDING DEFAULTS) PARTITION BY RANGE (at);
CREATE TABLE stream_sky (LIKE stream_sky_part_avant INCLUDING DEFAULTS) PARTITION BY RANGE (at);
ALTER SEQUENCE stream_qc_id_seq OWNED BY stream_qc.id;
ALTER SEQUENCE stream_sky_id_seq OWNED BY stream_sky.id;
CREATE INDEX qc_jours_mp ON stream_qc(mountpoint,at DESC);
CREATE INDEX qc_jours_at ON stream_qc USING BRIN(at);
CREATE INDEX qc_jours_couverture ON stream_qc(mountpoint,at DESC)
    INCLUDE (bytes,msg_counts,pos_dev_m,latency_ms_avg,frames,crc_errors,window_s,epochs,sats);
CREATE INDEX qc_jours_recent ON stream_qc(at DESC);
CREATE INDEX ciel_jours_mp ON stream_sky(mountpoint,at DESC);
CREATE INDEX ciel_jours_at ON stream_sky USING BRIN(at);
DO $$
DECLARE borne timestamptz;
BEGIN
    SELECT jour::timestamp AT TIME ZONE 'UTC' INTO STRICT borne FROM mesures_jours WHERE historique;
    EXECUTE format('ALTER TABLE stream_qc ATTACH PARTITION stream_qc_part_avant FOR VALUES FROM (MINVALUE) TO (%L)', borne);
    EXECUTE format('ALTER TABLE stream_sky ATTACH PARTITION stream_sky_part_avant FOR VALUES FROM (MINVALUE) TO (%L)', borne);
END $$;

-- Une panne du passage horaire, une horloge en avance ou une insertion tardive
-- ne doivent jamais empêcher l’écriture. Cette réserve est distincte des
-- anciennes données pour que l'ajout d'un jour ne relise pas l'historique.
CREATE TABLE stream_qc_part_reste PARTITION OF stream_qc DEFAULT;
ALTER TABLE stream_qc_part_reste ADD PRIMARY KEY(id);
CREATE TABLE stream_sky_part_reste PARTITION OF stream_sky DEFAULT;
ALTER TABLE stream_sky_part_reste ADD PRIMARY KEY(id);

CREATE TRIGGER station_qc BEFORE INSERT ON stream_qc FOR EACH ROW EXECUTE FUNCTION station_on_qc();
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

-- Un jour ouvert l'est pour les deux séries. L’appelant possède le verrou
-- des deux parents. Ne jamais déplacer les fenêtres déjà passées par la réserve.
CREATE FUNCTION mesures_ouvrir(j date) RETURNS void LANGUAGE plpgsql SET search_path = pg_catalog, public AS $$
DECLARE
    tab text;
    nom text;
    a timestamptz := j::timestamp AT TIME ZONE 'UTC';
    b timestamptz := (j+1)::timestamp AT TIME ZONE 'UTC';
BEGIN
    IF j < (SELECT jour FROM mesures_jours WHERE historique)
       OR EXISTS (SELECT FROM mesures_jours WHERE jour=j AND NOT historique)
       OR EXISTS (SELECT FROM stream_qc_part_reste WHERE at>=a AND at<b)
       OR EXISTS (SELECT FROM stream_sky_part_reste WHERE at>=a AND at<b)
    THEN RETURN; END IF;
    INSERT INTO mesures_jours VALUES (j, false);
    FOREACH tab IN ARRAY ARRAY['stream_qc','stream_sky'] LOOP
        nom := tab || '_part_' || to_char(j,'YYYYMMDD');
        EXECUTE format('CREATE TABLE public.%I PARTITION OF public.%I FOR VALUES FROM (%L) TO (%L)', nom,tab,a,b);
        EXECUTE format('ALTER TABLE public.%I ADD PRIMARY KEY(id)', nom);
    END LOOP;
END $$;

-- La récupération d'une copie ne rejoue que les migrations locales. Reconstituer
-- leur calendrier vide dans le modèle temporaire avant de contrôler chaque COPY.
CREATE FUNCTION mesures_modele(pivot date, jours date[]) RETURNS void LANGUAGE plpgsql SET search_path = pg_catalog, public AS $$
DECLARE
    tab text;
    j date;
BEGIN
    IF current_database() <> 'hub_restauration' OR EXISTS (SELECT FROM stream_qc)
        OR EXISTS (SELECT FROM stream_sky) OR EXISTS (SELECT FROM mesures_jours WHERE NOT historique)
    THEN RAISE EXCEPTION 'modèle non vide ou hors restauration'; END IF;
    UPDATE mesures_jours SET jour = pivot WHERE historique;
    FOREACH tab IN ARRAY ARRAY['stream_qc','stream_sky'] LOOP
        EXECUTE format('ALTER TABLE public.%I DETACH PARTITION public.%I',tab,tab||'_part_avant');
        EXECUTE format('ALTER TABLE public.%I ATTACH PARTITION public.%I FOR VALUES FROM (MINVALUE) TO (%L)',
                       tab,tab||'_part_avant',pivot::timestamp AT TIME ZONE 'UTC');
    END LOOP;
    FOREACH j IN ARRAY jours LOOP
        PERFORM mesures_ouvrir(j);
    END LOOP;
    IF (SELECT count(*) FROM mesures_jours WHERE NOT historique) <> cardinality(jours)
    THEN RAISE EXCEPTION 'calendrier incohérent'; END IF;
END $$;
