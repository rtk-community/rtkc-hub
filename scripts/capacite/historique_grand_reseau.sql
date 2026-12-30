-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Dans la seule grappe jetable du banc. Appeler avec psql -X -v ON_ERROR_STOP=1.
-- L'appelant crée au préalable la table temporaire grand_reseau(mp text primary key).
BEGIN;
SET LOCAL TIME ZONE 'UTC';
DO $$
BEGIN
    IF inet_server_addr() IS DISTINCT FROM inet '127.0.0.1'
       OR current_database() <> 'banc_grand_reseau'
       OR NOT EXISTS (SELECT FROM pg_temp.grand_reseau)
       OR EXISTS (SELECT FROM pg_temp.grand_reseau WHERE mp !~ '^C[0-9]{5}$' OR mp IS NULL)
       OR EXISTS (SELECT FROM stream_qc) THEN
        RAISE EXCEPTION 'jeu ou grappe de démonstration non conforme';
    END IF;
END $$;
CREATE TEMP TABLE borne ON COMMIT DROP AS
SELECT date_bin(interval '10 seconds', now(), timestamptz '2000-01-01') AS fin;
INSERT INTO stream_qc(mountpoint, at, window_s, bytes, frames, crc_errors, epochs,
    latency_ms_avg, latency_ms_max, msg_counts, sats, bands,
    has_1005, has_1033, has_1230, has_eph, score)
SELECT mp, fin - k * interval '10 seconds', 10, 5000 * (1 + (num - 1) % 3), 30, 0, 10,
       150, 300, jsonb_build_object('1005', 1, CASE WHEN num % 2 = 1 THEN '1074' ELSE '1077' END, 29),
       '{}', '{}', true, false, false, false, 100
FROM (SELECT mp, substr(mp,2)::int AS num FROM pg_temp.grand_reseau) s
CROSS JOIN borne CROSS JOIN generate_series(1,8640) AS g(k);
DO $$
BEGIN
    IF EXISTS (SELECT mp FROM pg_temp.grand_reseau CROSS JOIN borne
               LEFT JOIN stream_qc ON mountpoint = mp
               GROUP BY mp, fin HAVING count(at) <> 8640 OR count(DISTINCT at) <> 8640
               OR min(at) <> fin - interval '24 hours' OR max(at) <> fin - interval '10 seconds') THEN
        RAISE EXCEPTION 'historique incomplet';
    END IF;
END $$;
COMMIT;
