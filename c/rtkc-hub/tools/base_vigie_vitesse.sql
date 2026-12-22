-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Copyright (C) 2024-2026 RTK Community
--
-- Jeu de données du banc de vitesse des pages de Vigie (docs/hub-c/vigie-vitesse-criteres.md, § 2),
-- sur une base déjà migrée par le hub. Tout est fictif (graine fixe : même base à chaque fois),
-- adresses IP de documentation (198.51.100.0/24), positions tirées en France :
--   - 50 bases actives (VV001…VV050), dont 3 muettes selon la surveillance ;
--   - 1 500 bases archivées (VA0001…VA1500), vues pour la dernière fois il y a 30 à 400 jours ;
--   - 200 rovers connectés (4 par base active), une heure de positions GGA (toutes les 10 s) ;
--   - 30 jours d'historique : 30 000 sessions de rovers terminées (25 positions chacune), trafic à
--     la minute de chaque base active, disponibilité au quart d'heure, messages RTCM par heure et par
--     type, identifiants de rovers par jour ;
--   - 500 alertes fermées et 8 ouvertes.
-- Numéros de caster négatifs (-1, -2…) : jamais ceux du hub. Lancé par tools/banc_vigie_vitesse.py.
SELECT setseed(0.2512);

-- Bases actives, puis archivées.
INSERT INTO bases (mountpoint, origin, state, identifier, country, network, lat, lon, str_line, ref_x, ref_y, ref_z,
                   ref_source, receiver, health_score, health_detail, last_seen_at, created_at, updated_at)
SELECT mp, 'local', st, 'Base fictive ' || mp, 'FRA', 'Essai', la, lo,
       'STR;' || mp || ';Base fictive ' || mp || ';RTCM 3.3;1004(1),1005(10),1077(1),1087(1),1097(1),1127(1);2;GPS+GLO+GAL+BDS;Essai;FRA;'
         || round(la::numeric, 2) || ';' || round(lo::numeric, 2) || ';0;0;Recepteur fictif;none;B;N;9600;',
       6378137 * cos(radians(la)) * cos(radians(lo)), 6378137 * cos(radians(la)) * sin(radians(lo)), 6356752 * sin(radians(la)),
       'rtcm1005', jsonb_build_object('model', 'Recepteur fictif', 'firmware', '1.' || (i % 9), 'antenna', 'ANT-FICTIVE NONE'),
       80 + (i % 20), jsonb_build_object('obs_rate_hz', 1, 'sats', 20 + i % 15, 'snr_mean', 40 + i % 8),
       vu, vu - interval '500 days', vu
  FROM (SELECT i, CASE WHEN i <= 50 THEN 'VV' || lpad(i::text, 3, '0') ELSE 'VA' || lpad((i - 50)::text, 4, '0') END AS mp,
               CASE WHEN i <= 50 THEN 'active' ELSE 'archived' END AS st,
               43.0 + random() * 6 AS la, -1.5 + random() * 8.5 AS lo,
               -- À la seconde près : silence_s (secondes entières depuis last_seen_at) avance alors
               -- en même temps pour toutes les bases, ce qui permet à tools/essai_vigie_vitesse.py de
               -- comparer exactement deux réponses de /bases prises dans la même seconde.
               date_trunc('second', CASE WHEN i <= 50 THEN now() - random() * interval '50 seconds'
                    ELSE now() - interval '30 days' - random() * interval '370 days' END) AS vu
          FROM generate_series(1, 1550) i) b;

INSERT INTO base_watch (mountpoint, verdict, confidence, summary, updated_at)
SELECT mountpoint, CASE WHEN mountpoint IN ('VV007', 'VV023', 'VV041') THEN 'silent' ELSE 'ok' END, 0.9,
       CASE WHEN mountpoint IN ('VV007', 'VV023', 'VV041') THEN 'muette' ELSE '' END, now()
  FROM bases WHERE state = 'active';

-- Rovers connectés : 4 par base active, ouverts depuis 1 à 3 heures.
INSERT INTO sessions (caster_id, kind, mountpoint, ip, port, user_agent, started_at, last_seen_at, ended_at,
                      sent_bytes, lat, lon, distance_km)
SELECT -1 - i, 'client', 'VV' || lpad((1 + i % 50)::text, 3, '0'), '198.51.100.' || (i % 250), 40000 + i,
       'NTRIP RoverFictif/' || (i % 5), now() - interval '1 hour' - random() * interval '2 hours', now(), NULL,
       (random() * 5e7)::bigint, b.lat + (random() - 0.5) * 0.2, b.lon + (random() - 0.5) * 0.2, random() * 20
  FROM generate_series(0, 199) i JOIN bases b ON b.mountpoint = 'VV' || lpad((1 + i % 50)::text, 3, '0');

-- Sessions terminées : 30 000 sur 30 jours, de 10 à 70 minutes.
INSERT INTO sessions (caster_id, kind, mountpoint, ip, port, user_agent, started_at, last_seen_at, ended_at,
                      sent_bytes, lat, lon, distance_km)
SELECT -1000 - i, 'client', 'VV' || lpad((1 + i % 50)::text, 3, '0'), '198.51.100.' || (i % 250), 40000 + i % 20000,
       'NTRIP RoverFictif/' || (i % 5), t, t + d, t + d, (random() * 5e7)::bigint,
       round((43.0 + random() * 6)::numeric, 1)::float8, round((-1.5 + random() * 8.5)::numeric, 1)::float8, random() * 30
  FROM (SELECT i, now() - interval '2 hours' - random() * interval '29 days 20 hours' AS t,
               interval '10 minutes' + random() * interval '60 minutes' AS d
          FROM generate_series(0, 29999) i) x;

INSERT INTO rover_sessions (session_id, class, class_confidence, dominant_class, software, last_quality, last_nsats, last_hdop,
                            last_diff_age, speed_ms, gga_count, ttff_s, time_fix_s, time_float_s, time_single_s)
SELECT id, c, 0.8, c, 'RoverFictif ' || (id % 5), 4, 18, 0.7, 1.2, CASE WHEN c = 'statique' THEN 0 ELSE 3.5 END,
       CASE WHEN ended_at IS NULL THEN 360 ELSE 25 END, 20 + (id % 40), 3000, 300, 60
  FROM (SELECT id, ended_at, (ARRAY['statique', 'pieton', 'vehicule', 'agricole'])[1 + (abs(id) % 4)] AS c
          FROM sessions WHERE caster_id < 0) s;

-- Positions GGA : une heure (toutes les 10 s) pour les rovers connectés, 25 par session terminée.
INSERT INTO gga_points (session_id, at, lat, lon, mountpoint)
SELECT s.id, now() - make_interval(secs => 10 * k), s.lat + (random() - 0.5) * 1e-4, s.lon + (random() - 0.5) * 1e-4, s.mountpoint
  FROM sessions s CROSS JOIN generate_series(0, 359) k
 WHERE s.caster_id < 0 AND s.ended_at IS NULL
 ORDER BY 2;
INSERT INTO gga_points (session_id, at, lat, lon, mountpoint)
SELECT s.id, s.started_at + make_interval(secs => 10 * k), s.lat + (random() - 0.5) * 0.05, s.lon + (random() - 0.5) * 0.05, s.mountpoint
  FROM sessions s CROSS JOIN generate_series(0, 24) k
 WHERE s.caster_id < 0 AND s.ended_at IS NOT NULL
 ORDER BY 2;

-- Trafic à la minute de chaque base active, 30 jours.
INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max)
SELECT m, b.mountpoint, 60000 + (random() * 6000)::bigint, (random() * 400000)::bigint, (random() * 8)::int
  FROM generate_series(date_trunc('minute', now()) - interval '30 days', date_trunc('minute', now()) - interval '1 minute',
                       interval '1 minute') m
 CROSS JOIN (SELECT mountpoint FROM bases WHERE state = 'active') b;

-- Disponibilité au quart d'heure, 30 jours.
INSERT INTO base_activity_15min (slot, mountpoint, polls, up_polls)
SELECT q, b.mountpoint, 15, CASE WHEN random() < 0.97 THEN 15 ELSE (random() * 15)::int END
  FROM generate_series(date_trunc('hour', now()) - interval '30 days', date_trunc('hour', now()), interval '15 minutes') q
 CROSS JOIN (SELECT mountpoint FROM bases WHERE state = 'active') b;

-- Messages RTCM par heure et par type, 30 jours.
INSERT INTO rtcm_counts (hour, mountpoint, type, n, bytes)
SELECT h, b.mountpoint, t, CASE WHEN t = 1005 THEN 360 ELSE 3600 END, CASE WHEN t = 1005 THEN 9000 ELSE 3600 * (100 + t % 200) END
  FROM generate_series(date_trunc('hour', now()) - interval '30 days', date_trunc('hour', now()), interval '1 hour') h
 CROSS JOIN (SELECT mountpoint FROM bases WHERE state = 'active') b
 CROSS JOIN unnest(ARRAY[1005, 1077, 1087, 1097, 1127, 1230]) t;
INSERT INTO rtcm_observed (hour, mountpoint, seconds, windows)
SELECT h, b.mountpoint, 3600, 60
  FROM generate_series(date_trunc('hour', now()) - interval '30 days', date_trunc('hour', now()), interval '1 hour') h
 CROSS JOIN (SELECT mountpoint FROM bases WHERE state = 'active') b;

-- Identifiants de rovers par jour (empreintes fictives).
INSERT INTO rover_ids_daily (day, mountpoint, ident)
SELECT DISTINCT date_trunc('day', started_at AT TIME ZONE 'UTC') AT TIME ZONE 'UTC', mountpoint, md5(ip || ':' || (abs(caster_id) % 300))
  FROM sessions WHERE caster_id < 0;

-- Alertes : 500 fermées sur 30 jours, 8 ouvertes.
INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, resolved_at, notified_at, resolve_notified_at, owner_notified_at)
SELECT 'base:silent:' || mp || ':' || i, CASE WHEN i % 4 = 0 THEN 'critical' ELSE 'warning' END, 'watch', mp,
       'base muette depuis ' || (5 + i % 50) || ' min', t, t + interval '20 minutes', t, t + interval '20 minutes', t
  FROM (SELECT i, 'VV' || lpad((1 + i % 50)::text, 3, '0') AS mp, now() - interval '1 hour' - random() * interval '29 days' AS t
          FROM generate_series(1, 500) i) a;
INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, notified_at, resolve_notified_at, owner_notified_at)
SELECT 'base:silent:' || mp, CASE WHEN i % 3 = 0 THEN 'critical' ELSE 'warning' END, 'watch', mp,
       'base muette depuis ' || (10 * i) || ' min', now() - make_interval(mins => 10 * i), now(), now(), now()
  FROM (SELECT i, (ARRAY['VV007', 'VV023', 'VV041', 'VV002', 'VV011', 'VV019', 'VV030', 'VV045'])[i] AS mp
          FROM generate_series(1, 8) i) a;

ANALYZE;
