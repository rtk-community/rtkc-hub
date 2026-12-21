-- SPDX-License-Identifier: AGPL-3.0-or-later
-- Copyright (C) 2024-2026 RTK Community
--
-- Base de mesure de la carte de densité (docs/hub-c/densite-rapide.md) : 30 jours de trafic
-- fictif, 20 bases, :sessions sessions de rovers (60 000 pour la mesure), 25 positions GGA par
-- session (toutes les 10 s ; 1,5 million pour la mesure), sur une base déjà migrée par le hub. Rien de réel : positions tirées au
-- hasard (graine fixe, même base à chaque fois) autour de 20 points de France.
--   - la moitié des sessions est immobile (bruit de quelques centimètres), l'autre roule (jusqu'à
--     environ 30 m par pas) : une à quelques cases de 0,1° par session ;
--   - départ à au plus ±1° de la base (environ 400 cases autour de chaque base) ;
--   - une session sur sept passe par un point de montage virtuel (VDENS) ;
--   - les points sont écrits dans l'ordre du temps, comme le hub les écrit.
--   - numéros de caster négatifs (-1, -2…) : jamais ceux du hub ni des autres essais.
-- Lancé par tools/base_densite.py (variable psql « sessions » : 60 000 pour la mesure, moins pour
-- l'essai essai-densite).
SELECT setseed(0.4242);

INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, ip, port, user_agent, started_at,
                      last_seen_at, ended_at, distance_km)
SELECT -1 - i, 'client', 'DENS' || lpad((1 + i % 20)::text, 2, '0'),
       CASE WHEN i % 7 = 0 THEN 'VDENS' END, '198.51.100.' || (i % 250), 5000 + i % 1000, 'banc-densite',
       t, t + interval '250 seconds', t + interval '250 seconds', (i % 40)::float8
  FROM (SELECT i, now() - interval '1 hour' - (random() * interval '29 days 22 hours') AS t
          FROM generate_series(0, :sessions - 1) i) x;

INSERT INTO rover_sessions (session_id, dominant_class, software, gga_count)
SELECT id, 'statique', 'banc-densite', 25 FROM sessions WHERE caster_id < 0;

-- Une ligne par session : départ et pas (degrés par pas de 10 s).
CREATE TEMP TABLE depart AS
SELECT s.id, s.started_at, s.mountpoint,
       43.0 + ((b * 0.37)::numeric % 6)::float8 + (random() * 2 - 1) AS lat0,
       -1.0 + ((b * 0.71)::numeric % 8)::float8 + (random() * 2 - 1) AS lon0,
       CASE WHEN random() < 0.5 THEN 0 ELSE (random() * 2 - 1) * 3e-4 END AS dlat,
       CASE WHEN random() < 0.5 THEN 0 ELSE (random() * 2 - 1) * 4e-4 END AS dlon
  FROM (SELECT id, started_at, mountpoint, substr(mountpoint, 5)::int AS b FROM sessions WHERE caster_id < 0) s;

INSERT INTO gga_points (session_id, at, lat, lon, mountpoint, quality, nsats, hdop, diff_age)
SELECT id, started_at + make_interval(secs => 10 * k),
       lat0 + k * dlat + (random() - 0.5) * 1e-6, lon0 + k * dlon + (random() - 0.5) * 1e-6,
       mountpoint, 4, 18, 0.7, 1.0
  FROM depart, generate_series(0, 24) k
 ORDER BY 2;

DROP TABLE depart;
ANALYZE;
