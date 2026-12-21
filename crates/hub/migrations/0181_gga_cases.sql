-- Cases de 0,1° des positions GGA, par session (hub C seulement : carte de densité de
-- GET /api/v1/rovers/stats, c/rtkc-hub/src/rovers_carte_sql.h ; docs/hub-c/densite-rapide.md).
--
-- Une ligne par (session, case) : la case est exactement celle que calcule la carte du hub Rust,
-- round(lat::numeric, 1) et round(lon::numeric, 1), et `points` le nombre de lignes de gga_points de
-- cette session dans cette case. La carte compte alors les sessions par case sur cette table (des
-- dizaines de milliers de lignes) au lieu de relire et d'arrondir chaque point (des millions).
--
-- Tenue à jour par la base elle-même (déclencheurs ci-dessous), quel que soit le programme qui écrit
-- gga_points (hub C, hub Rust, essais) : insertion, suppression (purge horaire, effacement d'un
-- appareil), modification et vidage. La table ne garde rien de plus que gga_points (RGPD) : une
-- ligne disparaît dans la même transaction que le dernier point de sa session dans sa case, elle est
-- moins précise que les points (case de 0,1°, comme les positions arrondies des sessions closes) et
-- ne survit jamais à ses points.
--
-- Concurrence (lecture validée, celle du hub) : chaque déclencheur verrouille les lignes qu'il
-- touche dans l'ordre de la clé (pas d'interblocage entre deux écritures massives) ; le compteur
-- `points` est changé sous ce verrou, sur la dernière version de la ligne, et une ligne n'est retirée
-- que quand son compteur tombe à 0 : un point écrit pendant une purge garde sa case.
CREATE TABLE gga_cases (
    session_id  BIGINT NOT NULL,
    lat         NUMERIC NOT NULL,
    lon         NUMERIC NOT NULL,
    points      BIGINT NOT NULL,
    PRIMARY KEY (session_id, lat, lon)
);

CREATE FUNCTION gga_cases_suivre() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    IF TG_OP = 'TRUNCATE' THEN
        DELETE FROM gga_cases;
        RETURN NULL;
    END IF;
    IF TG_OP IN ('INSERT', 'UPDATE') THEN
        INSERT INTO gga_cases AS c (session_id, lat, lon, points)
        SELECT n.session_id, round(n.lat::numeric, 1), round(n.lon::numeric, 1), count(*)
          FROM gga_cases_nouv n GROUP BY 1, 2, 3 ORDER BY 1, 2, 3
        ON CONFLICT (session_id, lat, lon) DO UPDATE SET points = c.points + EXCLUDED.points;
    END IF;
    IF TG_OP IN ('DELETE', 'UPDATE') THEN
        -- Compteurs diminués sous verrou (pris dans l'ordre de la clé), calculés sur la dernière
        -- version de chaque ligne (condition sur la clé seulement : une écriture concurrente déjà
        -- validée est relue, pas sautée).
        WITH d AS (SELECT a.session_id, round(a.lat::numeric, 1) AS lat, round(a.lon::numeric, 1) AS lon,
                          count(*) AS n
                     FROM gga_cases_anc a GROUP BY 1, 2, 3),
             v AS (SELECT c.session_id, c.lat, c.lon, d.n FROM gga_cases c
                     JOIN d ON d.session_id = c.session_id AND d.lat = c.lat AND d.lon = c.lon
                    ORDER BY 1, 2, 3 FOR UPDATE OF c)
        UPDATE gga_cases c SET points = c.points - v.n FROM v
         WHERE c.session_id = v.session_id AND c.lat = v.lat AND c.lon = v.lon;
        -- Puis les cases vidées (nouvelle lecture : ces lignes sont à nous jusqu'à la fin).
        DELETE FROM gga_cases
         WHERE points <= 0 AND session_id = ANY (ARRAY(SELECT DISTINCT a.session_id FROM gga_cases_anc a));
    END IF;
    RETURN NULL;
END
$$;

-- Écritures arrêtées le temps de remplir la table avec les points déjà là (une seule transaction :
-- la migration).
LOCK TABLE gga_points IN SHARE ROW EXCLUSIVE MODE;

INSERT INTO gga_cases (session_id, lat, lon, points)
SELECT session_id, round(lat::numeric, 1), round(lon::numeric, 1), count(*)
  FROM gga_points GROUP BY 1, 2, 3;

CREATE TRIGGER gga_cases_ajout AFTER INSERT ON gga_points
    REFERENCING NEW TABLE AS gga_cases_nouv FOR EACH STATEMENT EXECUTE FUNCTION gga_cases_suivre();
CREATE TRIGGER gga_cases_retrait AFTER DELETE ON gga_points
    REFERENCING OLD TABLE AS gga_cases_anc FOR EACH STATEMENT EXECUTE FUNCTION gga_cases_suivre();
CREATE TRIGGER gga_cases_modif AFTER UPDATE ON gga_points
    REFERENCING OLD TABLE AS gga_cases_anc NEW TABLE AS gga_cases_nouv
    FOR EACH STATEMENT EXECUTE FUNCTION gga_cases_suivre();
CREATE TRIGGER gga_cases_vidage AFTER TRUNCATE ON gga_points
    FOR EACH STATEMENT EXECUTE FUNCTION gga_cases_suivre();
