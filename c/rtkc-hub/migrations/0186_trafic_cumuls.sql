-- Cumuls du trafic (hub C seulement : Statistiques et Accueil de Vigie, routes
-- GET /api/v1/stats/network, /api/v1/stats/network/concurrent et /api/v1/stats/network/peaks ;
-- docs/hub-c/vigie-vitesse-criteres.md). Ces routes relisaient chaque ligne de `traffic` (une par
-- minute et par point de montage : plus de 2 millions pour 50 bases et 30 jours de conservation) ;
-- elles lisent maintenant ces deux tables, avec le même résultat au bit près :
--   - traffic_minutes : une ligne par minute, sommes sur tous les points de montage (octets reçus,
--     envoyés, clients_max) ;
--   - traffic_heures : une ligne par heure UTC et par point de montage (octets envoyés, plus grand
--     clients_max) ; l'heure entamée au début d'une fenêtre est relue dans `traffic`.
-- `lignes` : nombre de lignes de `traffic` résumées (une ligne de cumul vit tant qu'il en reste une).
-- Les sommes d'octets sont en NUMERIC, comme sum() sur `traffic` : plusieurs lignes proches de la
-- limite d'un BIGINT ne doivent jamais faire échouer l'écriture du trafic (dépassement), et le
-- résultat reste celui de sum() au bit près.
--
-- Tenues à jour par la base elle-même (déclencheurs ci-dessous), quel que soit le programme qui écrit
-- `traffic` (relève du hub C, hub Rust, essais) : chaque ajout, suppression (purge à la durée de
-- conservation) ou modification ajoute son écart aux sommes ; un plus grand clients_max qui disparaît
-- est relu dans `traffic` ; un vidage vide les cumuls. Rien de personnel : des sommes par minute et par point de montage, effacées avec les
-- lignes qu'elles résument.
CREATE TABLE traffic_minutes (
    minute      TIMESTAMPTZ PRIMARY KEY,
    rx_bytes    NUMERIC NOT NULL,
    tx_bytes    NUMERIC NOT NULL,
    clients     BIGINT NOT NULL,
    lignes      BIGINT NOT NULL
);

CREATE TABLE traffic_heures (
    heure       TIMESTAMPTZ NOT NULL,
    mountpoint  TEXT NOT NULL,
    tx_bytes    NUMERIC NOT NULL,
    clients_max INTEGER NOT NULL,
    lignes      BIGINT NOT NULL,
    PRIMARY KEY (heure, mountpoint)
);

CREATE FUNCTION traffic_cumuls_suivre() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
    -- Écarts apportés par l'instruction, une entrée par ligne de `traffic` : ligne retirée (valeurs
    -- négatives, n = -1) ou ajoutée (valeurs positives, n = 1). Tableaux parallèles.
    dm  TIMESTAMPTZ[];
    dp  TEXT[];
    drx BIGINT[];
    dtx BIGINT[];
    dcl BIGINT[];
    dn  BIGINT[];
BEGIN
    IF TG_OP = 'TRUNCATE' THEN
        DELETE FROM traffic_minutes;
        DELETE FROM traffic_heures;
        RETURN NULL;
    END IF;
    IF TG_OP = 'INSERT' THEN
        SELECT array_agg(minute), array_agg(mountpoint), array_agg(rx_bytes), array_agg(tx_bytes),
               array_agg(clients_max::bigint), array_agg(1::bigint)
          INTO dm, dp, drx, dtx, dcl, dn FROM traffic_cumuls_nouv;
    ELSIF TG_OP = 'DELETE' THEN
        SELECT array_agg(minute), array_agg(mountpoint), array_agg(-rx_bytes), array_agg(-tx_bytes),
               array_agg(-clients_max::bigint), array_agg(-1::bigint)
          INTO dm, dp, drx, dtx, dcl, dn FROM traffic_cumuls_anc;
    ELSE
        SELECT array_agg(minute), array_agg(mountpoint), array_agg(rx), array_agg(tx), array_agg(cl), array_agg(n)
          INTO dm, dp, drx, dtx, dcl, dn
          FROM (SELECT minute, mountpoint, -rx_bytes AS rx, -tx_bytes AS tx, -clients_max::bigint AS cl, -1::bigint AS n
                  FROM traffic_cumuls_anc
                UNION ALL
                SELECT minute, mountpoint, rx_bytes, tx_bytes, clients_max::bigint, 1::bigint
                  FROM traffic_cumuls_nouv) x;
    END IF;
    IF dm IS NULL THEN
        RETURN NULL;
    END IF;
    -- Sommes : écarts ajoutés sous le verrou de chaque ligne de cumul (prises dans l'ordre de la clé),
    -- dans n'importe quel ordre (un INSERT … ON CONFLICT DO UPDATE déclenche l'ajout ET la
    -- modification).
    INSERT INTO traffic_minutes AS c (minute, rx_bytes, tx_bytes, clients, lignes)
    SELECT minute, sum(rx), sum(tx), sum(cl), sum(n)
      FROM unnest(dm, drx, dtx, dcl, dn) AS d(minute, rx, tx, cl, n)
     GROUP BY minute ORDER BY minute
    ON CONFLICT (minute) DO UPDATE SET rx_bytes = c.rx_bytes + EXCLUDED.rx_bytes,
        tx_bytes = c.tx_bytes + EXCLUDED.tx_bytes, clients = c.clients + EXCLUDED.clients,
        lignes = c.lignes + EXCLUDED.lignes;
    DELETE FROM traffic_minutes WHERE minute = ANY (dm) AND lignes = 0;
    -- Par heure et point de montage : sommes de même, plus grand clients_max des lignes ajoutées.
    INSERT INTO traffic_heures AS c (heure, mountpoint, tx_bytes, clients_max, lignes)
    SELECT date_trunc('hour', minute, 'UTC'), mountpoint, sum(tx), COALESCE(max(cl) FILTER (WHERE n > 0), 0), sum(n)
      FROM unnest(dm, dp, dtx, dcl, dn) AS d(minute, mountpoint, tx, cl, n)
     GROUP BY 1, 2 ORDER BY 1, 2
    ON CONFLICT (heure, mountpoint) DO UPDATE SET tx_bytes = c.tx_bytes + EXCLUDED.tx_bytes,
        clients_max = GREATEST(c.clients_max, EXCLUDED.clients_max), lignes = c.lignes + EXCLUDED.lignes;
    DELETE FROM traffic_heures WHERE heure = ANY (SELECT date_trunc('hour', x, 'UTC') FROM unnest(dm) x) AND lignes = 0;
    -- Une ligne retirée qui portait le plus grand clients_max de son heure (et que rien d'aussi grand
    -- ne remplace) : ce plus grand est relu dans `traffic` (la relève du hub, qui ne fait que monter
    -- clients_max, n'y passe jamais).
    UPDATE traffic_heures c SET clients_max = x.mx
      FROM (SELECT k.heure, k.mountpoint,
                   (SELECT COALESCE(max(t.clients_max), 0) FROM traffic t
                     WHERE t.mountpoint = k.mountpoint AND t.minute >= k.heure
                       AND t.minute < k.heure + interval '1 hour') AS mx
              FROM (SELECT date_trunc('hour', minute, 'UTC') AS heure, mountpoint,
                           max(-cl) FILTER (WHERE n < 0) AS retire, max(cl) FILTER (WHERE n > 0) AS ajoute
                      FROM unnest(dm, dp, dcl, dn) AS d(minute, mountpoint, cl, n)
                     GROUP BY 1, 2) k
              JOIN traffic_heures h ON h.heure = k.heure AND h.mountpoint = k.mountpoint
             WHERE k.retire >= h.clients_max AND (k.ajoute IS NULL OR k.ajoute < k.retire)) x
     WHERE c.heure = x.heure AND c.mountpoint = x.mountpoint AND c.clients_max <> x.mx;
    RETURN NULL;
END
$$;

-- Écritures arrêtées le temps de remplir les cumuls avec le trafic déjà là (une seule transaction :
-- la migration).
LOCK TABLE traffic IN SHARE ROW EXCLUSIVE MODE;

INSERT INTO traffic_minutes (minute, rx_bytes, tx_bytes, clients, lignes)
SELECT minute, sum(rx_bytes), sum(tx_bytes), sum(clients_max), count(*) FROM traffic GROUP BY minute;
INSERT INTO traffic_heures (heure, mountpoint, tx_bytes, clients_max, lignes)
SELECT date_trunc('hour', minute, 'UTC'), mountpoint, sum(tx_bytes), max(clients_max), count(*) FROM traffic GROUP BY 1, 2;

CREATE TRIGGER traffic_cumuls_ajout AFTER INSERT ON traffic
    REFERENCING NEW TABLE AS traffic_cumuls_nouv FOR EACH STATEMENT EXECUTE FUNCTION traffic_cumuls_suivre();
CREATE TRIGGER traffic_cumuls_retrait AFTER DELETE ON traffic
    REFERENCING OLD TABLE AS traffic_cumuls_anc FOR EACH STATEMENT EXECUTE FUNCTION traffic_cumuls_suivre();
CREATE TRIGGER traffic_cumuls_modif AFTER UPDATE ON traffic
    REFERENCING OLD TABLE AS traffic_cumuls_anc NEW TABLE AS traffic_cumuls_nouv
    FOR EACH STATEMENT EXECUTE FUNCTION traffic_cumuls_suivre();
CREATE TRIGGER traffic_cumuls_vidage AFTER TRUNCATE ON traffic
    FOR EACH STATEMENT EXECUTE FUNCTION traffic_cumuls_suivre();
