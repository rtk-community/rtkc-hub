#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai du résumé horaire du contrôle qualité (QC_DETAIL_DAYS, issue #148), sur une vraie base
# PostgreSQL jetable et avec l'outil du hub C.
#
#   c/rtkc-hub/tools/essai_qc_resume.sh [chemin de mh-hubctl]     (défaut : build/mh-hubctl)
#
# Heure de référence fixe : la grappe PostgreSQL jetable (127.0.0.1) est lancée sous faketime et
# démarre le 8 décembre 2026 à 14 h 05 UTC. Avec QC_DETAIL_DAYS=2, la limite du détail tombe donc
# le 6 décembre 2026 à 14 h 00 UTC (l'heure qui contient « maintenant moins 2 jours » reste
# détaillée en entier).
#
# Données : BASES bases et JOURS jours de fenêtres toutes les 10 s, plus six bases fabriquées à
# la main pour les cas limites :
#   Q_ARRET  : une fenêtre par minute de 8 h à 10 h le 5 décembre, puis plus rien ; sa dernière
#              heure (60 fenêtres) doit rester
#              entière, photos comprises (l'API des Stations sert l'état à partir de la dernière
#              fenêtre qui a une photo, quel que soit son âge) ;
#   Q_UNE    : une seule fenêtre dans une heure ancienne, puis des fenêtres récentes : cette heure
#              devient un résumé et perd ses photos ;
#   Q_SEULE  : n'a transmis qu'une fois, il y a plus de 2 jours : c'est sa dernière fenêtre, elle
#              garde sa photo (même raison que Q_ARRET) ;
#   Q_LIMITE : fenêtres à 13:59:49 et 13:59:59 (résumées), à 14:00:00 et 14:00:10 (détaillées) ;
#   Q_RETARD : 60 fenêtres à 100 dans une heure ancienne ; après le résumé, une fenêtre à 0 de la
#              même heure arrive en retard : le résumé suivant doit donner 98 (et non 50) ;
#   Q_TROU   : photos toutes les 5 min de 8 h à 8 h 55, puis une fenêtre SANS photo à 9 h 05, puis
#              plus rien. L'API des Stations sert la fenêtre de 8 h 55 (la dernière qui a une
#              photo) : elle doit rester entière, alors que sa dernière heure est 9 h.
# Cas joués avec « hubctl purge » :
#   A. sans réglage ; B. réglage vide, nul ou illisible ; C. réglage ≥ RETENTION_DAYS :
#      rien ne change ;
#   F. QC_DETAIL_DAYS=2, purge coupée pendant qu'elle attend une ligne verrouillée : rien ne
#      change (une seule commande, annulée d'un bloc) ;
#   D. QC_DETAIL_DAYS=2 : au-delà de la limite, une ligne par base et par heure (sauf la dernière
#      heure de chaque base) ; sommes, moyennes et numéros de fenêtre conservés ; nombre de
#      mesures gardé dans le résumé ; photos effacées ; lignes protégées intactes ;
#   E. la même purge une seconde fois : aucune ligne ne change ;
#   G. arrivée en retard dans une heure déjà résumée, puis purge : moyenne pondérée juste.
# Puis il donne la taille de la table avant et après (après VACUUM FULL des deux côtés).
# Sortie 0 si tout est conforme, 1 sinon, 2 si un outil manque.
# Outils : initdb, pg_ctl, pg_isready, psql (PostgreSQL), libfaketime (paquet faketime), mh-hubctl.
# En root (conteneur), PostgreSQL est lancé sous l'utilisateur « postgres ».
set -euo pipefail
ICI="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HUBCTL="$(realpath "${1:-$ICI/../build/mh-hubctl}")"
BASES=${BASES:-3}; JOURS=${JOURS:-4}; PORT=${PORT:-54391}
REF="2026-12-08 14:05:00"; COUPE="'2026-12-06 14:00:00+00'::timestamptz"
[ -x "$HUBCTL" ] || { echo "mh-hubctl introuvable : $HUBCTL (make build/mh-hubctl)" >&2; exit 2; }
FAKELIB="$(find /usr/lib /usr/local/lib -name libfaketime.so.1 2>/dev/null | head -n 1)"
[ -n "$FAKELIB" ] || { echo "libfaketime introuvable (paquet faketime)" >&2; exit 2; }
PGBIN="$(dirname "$(command -v initdb || find /usr/lib/postgresql -name initdb | sort | tail -n 1)")"
[ -x "$PGBIN/initdb" ] || { echo "initdb introuvable (paquet postgresql)" >&2; exit 2; }
T="$(mktemp -d /tmp/essai-qc.XXXXXX)"
if [ "$(id -u)" = 0 ]; then SOUS=(runuser -u postgres --); chown postgres "$T"; else SOUS=(); fi
nettoyer() {
  jobs -p | xargs -r kill 2>/dev/null || true
  "${SOUS[@]}" "$PGBIN/pg_ctl" -D "$T/pg" -m immediate stop >/dev/null 2>&1 || true
  rm -rf "$T"
}
trap nettoyer EXIT
"${SOUS[@]}" "$PGBIN/initdb" -D "$T/pg" -U hub --auth=trust -E UTF8 >/dev/null
# libfaketime est chargée directement (le lanceur « faketime » attendrait la fin de PostgreSQL) ;
# pg_ctl n'attend pas (« -w » ne rend pas la main sous libfaketime) : on attend PostgreSQL ici.
"${SOUS[@]}" env TZ=UTC LD_PRELOAD="$FAKELIB" FAKETIME="@$REF" "$PGBIN/pg_ctl" -D "$T/pg" \
  -o "-c listen_addresses=127.0.0.1 -p $PORT -k $T -c timezone=UTC" -l "$T/pg.log" -W start >/dev/null
for _ in $(seq 1 100); do "$PGBIN/pg_isready" -q -h 127.0.0.1 -p "$PORT" && break; sleep 0.2; done
sql() { psql -h 127.0.0.1 -p "$PORT" -U hub -d hub -v ON_ERROR_STOP=1 -q -tA "$@"; }
psql -h 127.0.0.1 -p "$PORT" -U hub -d postgres -q -c "CREATE DATABASE hub"
horloge=$(psql -h 127.0.0.1 -p "$PORT" -U hub -d postgres -tA -c "SELECT now() BETWEEN '$REF+00' AND '2026-12-08 14:30:00+00'")
[ "$horloge" = t ] || { echo "faketime sans effet sur PostgreSQL : heure de référence non fixée" >&2; exit 2; }

mkdir -p "$T/d"
# Valeurs d'essai visiblement factices ; rien ne sort de la machine.
export DATABASE_URL="postgres://hub@127.0.0.1:$PORT/hub" JWT_SECRET="essai-factice-essai-factice-essai-factice" \
  ADMIN_PASSWORD="essai-factice-1" MAPI_PASSWORD="essai-factice-2" CASTER_HOST=127.0.0.1 CASTER_PORT=9 \
  CASTER_ADM_PORT=9 UPSTREAM_HOST=127.0.0.1 UPSTREAM_PORT=9 WG_ENABLE=0 VBS_ENABLE=0 MH_LOG=warn \
  MH_MIGRATIONS_DIR="${HUB_MIGRATIONS:-$ICI/../../../crates/hub/migrations}" CASTER_CONFIG_DIR="$T/d" HUB_ARCHIVE_DIR="$T/d" \
  HUB_DECIPEDE_DIR="$T/d" HUB_UPDATES_DIR="$T/d" HUB_TLS_DIR="$T/d" SURVEY_DIR="$T/d" WG_DIR="$T/d" HOME="$T"
unset QC_DETAIL_DAYS SKY_DETAIL_DAYS RETENTION_DAYS
"$HUBCTL" migrate >/dev/null

echo "== Données : $BASES bases, $JOURS jours, une fenêtre toutes les 10 s"
sql <<SQL
INSERT INTO bases (mountpoint, origin, state)
  SELECT 'Q' || g, 'local', 'active' FROM generate_series(1, $BASES) g;
SQL
# Une fenêtre par base toutes les 10 s, de la plus ancienne à la plus récente (ordre des numéros
# de fenêtre), chargée heure par heure : une commande par heure, comme le fait le hub au fil du
# temps (le déclencheur station_qc met à jour l'état de la Station à chaque ligne). Photos de la
# Station de taille réaliste (quelques centaines d'octets).
for h in $(seq $((JOURS * 24)) -1 1); do
  sql <<SQL
INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max,
                       msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, pos_dev_m, score,
                       health_detail, station_snapshot, last_by_type)
  SELECT 'Q' || b, date_trunc('second', now()) - make_interval(secs => 10 * k), 10,
         4000 + (k % 7) * 10 + b, 40 + (k % 3), (k % 50 = 0)::int, 10 - (k % 97 = 0)::int,
         20 + (k % 11), 60 + (k % 13),
         '{"1005":1,"1077":10,"1087":10,"1097":10,"1127":10,"1230":1}',
         '{"G":9,"R":7,"E":8,"C":11}', '{"G":["1C","2W","5Q"],"R":["1C","2C"],"E":["1C","5Q","7Q"],"C":["2I","6I","7I"]}',
         k % 30 = 0, k % 60 = 0, false, true, 0.002 + (k % 5) * 0.001, 90 + (k % 10),
         jsonb_build_object('etat', 'ok', 'detail', repeat('x', 300)),
         jsonb_build_object('uptime_s', k, 'remplissage', repeat('y', 500)),
         '{"1005":"2026-01-01T00:00:00Z","1077":"2026-01-01T00:00:00Z"}'
    FROM generate_series($h * 360, ($h - 1) * 360 + 1, -1) k, generate_series(1, $BASES) b;
SQL
done
if [ "${2:-}" = --stockage ]; then
  # Le relevé n’inclut aucun des cas particuliers ci-dessous.
  source "$ICI/mesurer_stockage.sh"
  exit 0
fi
echo "== Cas limites : Q_ARRET, Q_UNE, Q_SEULE, Q_LIMITE, Q_RETARD, Q_TROU"
sql <<'SQL'
INSERT INTO bases (mountpoint, origin, state)
  SELECT m, 'local', 'active' FROM unnest(ARRAY['Q_ARRET', 'Q_UNE', 'Q_SEULE', 'Q_LIMITE', 'Q_TROU']) m;
-- Q_RETARD n'est pas dans « bases » : le déclencheur des Stations ne la compte pas, ce qui laisse
-- une ligne en retard s'insérer sans toucher aux numéros de fenêtre des autres bases.
CREATE FUNCTION essai_ligne(mp text, t timestamptz, sc int, lat float8, ecart float8) RETURNS void
LANGUAGE sql AS $$
  INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max,
                         msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, pos_dev_m, score,
                         health_detail, station_snapshot, last_by_type)
  VALUES (mp, t, 10, 1000 + extract(epoch FROM t)::bigint % 100, 40, 0, 10, lat, lat + 5,
          '{"1005":1,"1077":10}', '{"G":9}', '{"G":["1C"]}', true, false, false, true, ecart, sc,
          jsonb_build_object('etat', 'ok', 'detail', repeat('x', 300)),
          jsonb_build_object('state', 'online', 'remplissage', repeat('y', 500)), '{"1005":"2026-01-01T00:00:00Z"}')
$$;
SELECT essai_ligne('Q_ARRET', '2026-12-05 08:00:00+00'::timestamptz + make_interval(secs => 60 * k), 90, 20, 0.002)
  FROM generate_series(0, 119) k;                                   -- 8 h et 9 h, puis plus rien
SELECT essai_ligne('Q_UNE', '2026-12-05 10:20:00+00', 80, 30, 0.003);
SELECT essai_ligne('Q_UNE', '2026-12-08 13:50:00+00', 80, 30, 0.003);
SELECT essai_ligne('Q_SEULE', '2026-12-05 11:00:00+00', 70, 40, 0.004);
SELECT essai_ligne('Q_LIMITE', t, 60, 50, 0.005)
  FROM unnest(ARRAY['2026-12-06 13:59:49+00', '2026-12-06 13:59:59+00', '2026-12-06 14:00:00+00',
                    '2026-12-06 14:00:10+00', '2026-12-08 13:55:00+00']::timestamptz[]) t;
SELECT essai_ligne('Q_RETARD', '2026-12-05 12:00:00+00'::timestamptz + make_interval(secs => 10 * k), 100, 100, 1.0)
  FROM generate_series(0, 59) k;
SELECT essai_ligne('Q_RETARD', '2026-12-08 13:58:00+00', 100, 100, 1.0);
SELECT essai_ligne('Q_TROU', '2026-12-05 08:00:00+00'::timestamptz + make_interval(mins => 5 * k), 85, 20, 0.002)
  FROM generate_series(0, 11) k;
-- Fenêtre sans photo : ce qu'écrit le déclencheur des Stations quand il échoue (il laisse passer
-- la fenêtre, sans photo). Le déclencheur ne joue qu'à l'insertion : la photo est retirée ensuite.
SELECT essai_ligne('Q_TROU', '2026-12-05 09:05:00+00', 85, 20, 0.002);
UPDATE stream_qc SET station_snapshot = NULL WHERE mountpoint = 'Q_TROU' AND at = '2026-12-05 09:05:00+00';
SQL
sql <<SQL
VACUUM FULL stream_qc; ANALYZE stream_qc;
CREATE TABLE avant AS
  SELECT mountpoint, date_trunc('hour', at) AS h, count(*) AS n, sum(window_s) AS window_s, sum(bytes) AS bytes,
         sum(frames) AS frames, sum(crc_errors) AS crc_errors, sum(epochs) AS epochs, max(latency_ms_max) AS lmax,
         avg(latency_ms_avg) AS lavg, avg(pos_dev_m) AS ecart,
         round(avg(score)) AS score, (array_agg(seq ORDER BY at DESC, id DESC))[1] AS seq_derniere,
         (array_agg(id ORDER BY at DESC, id DESC))[1] AS id_derniere
    FROM stream_qc GROUP BY 1, 2;
-- Dernière heure de chaque base : elle n'est jamais résumée.
CREATE TABLE derniere AS SELECT mountpoint, date_trunc('hour', max(at)) AS h FROM stream_qc GROUP BY 1;
-- Fenêtre que l'API des Stations sert pour chaque base (même choix que la requête de l'API).
CREATE TABLE servie AS
  SELECT DISTINCT ON (mountpoint) mountpoint, id, date_trunc('hour', at) AS h, md5(q::text) AS m
    FROM stream_qc q WHERE seq IS NOT NULL AND station_snapshot IS NOT NULL ORDER BY mountpoint, at DESC;
CREATE TABLE etat_avant AS SELECT mountpoint, qc_seq, last_qc_at FROM station_state;
CREATE TABLE lignes_avant AS SELECT id, md5(q::text) AS m FROM stream_qc q;
-- Lignes que la purge ne doit pas toucher : récentes, dans la dernière heure de leur base, ou
-- dans l'heure de la fenêtre servie par l'API des Stations.
CREATE TABLE protegees AS
  SELECT q.id, md5(q::text) AS m FROM stream_qc q
   WHERE q.at >= $COUPE OR date_trunc('hour', q.at) = (SELECT d.h FROM derniere d WHERE d.mountpoint = q.mountpoint)
      OR date_trunc('hour', q.at) = (SELECT s.h FROM servie s WHERE s.mountpoint = q.mountpoint);
SQL
N0=$(sql -c "SELECT count(*) FROM stream_qc"); T0=$(sql -c "SELECT coalesce((SELECT sum(pg_total_relation_size(relid)) FROM pg_partition_tree('stream_qc') WHERE isleaf), pg_total_relation_size('stream_qc'))")
echo "  $N0 lignes, $((T0 / 1024 / 1024)) Mo (index compris), dont $(sql -c 'SELECT count(*) FROM protegees') protégées"

echecs=0
verifie() { if [ "$2" = "$3" ]; then echo "  conforme : $1 ($2)"; else echo "  DÉFAUT   : $1 (obtenu « $2 », attendu « $3 »)"; echecs=$((echecs + 1)); fi; }
inchange() { sql -c "SELECT count(*) FROM (SELECT id, md5(q::text) AS m FROM stream_qc q EXCEPT SELECT id, m FROM lignes_avant) x" ; }
RESUME="(jsonb_typeof(health_detail) = 'object' AND health_detail ? 'resume_horaire_hub')"
ANCIENNE="(q.at < $COUPE AND date_trunc('hour', q.at) < (SELECT d.h FROM derniere d WHERE d.mountpoint = q.mountpoint)
           AND date_trunc('hour', q.at) IS DISTINCT FROM (SELECT s.h FROM servie s WHERE s.mountpoint = q.mountpoint))"

verifie "limite du détail calculée par PostgreSQL (heure de référence fixe)" \
  "$(sql -c "SELECT date_trunc('hour', now() - make_interval(days => 2)) = $COUPE")" t

echo "== A. Sans réglage"
"$HUBCTL" purge >/dev/null
verifie "aucune ligne supprimée" "$(sql -c 'SELECT count(*) FROM stream_qc')" "$N0"
verifie "aucune ligne modifiée" "$(inchange)" 0

echo "== B. QC_DETAIL_DAYS vide, nul ou illisible"
# L'avertissement « QC_DETAIL_DAYS illisible » est écrit par le hub (mh-poller) ; hubctl, lui, se
# tait par construction : il n'est donc pas vérifié ici.
for v in "" 0 2j -1 "2 " 36501 99999999999999999999; do
  QC_DETAIL_DAYS="$v" "$HUBCTL" purge >/dev/null
  verifie "QC_DETAIL_DAYS=« $v » : aucune ligne supprimée" "$(sql -c 'SELECT count(*) FROM stream_qc')" "$N0"
  verifie "QC_DETAIL_DAYS=« $v » : aucune ligne modifiée" "$(inchange)" 0
done

echo "== C. QC_DETAIL_DAYS=30 avec RETENTION_DAYS=30 (aucun jour de résumé possible)"
QC_DETAIL_DAYS=30 RETENTION_DAYS=30 "$HUBCTL" purge >/dev/null
verifie "aucune ligne supprimée" "$(sql -c 'SELECT count(*) FROM stream_qc')" "$N0"
verifie "aucune ligne modifiée" "$(inchange)" 0

echo "== F. QC_DETAIL_DAYS=2, purge coupée au milieu"
# Une autre session verrouille une ligne que le résumé doit supprimer ; la purge l'attend, au
# milieu de sa commande ; on coupe alors sa connexion. Rien ne doit avoir changé.
VERROU=$(sql -c "SELECT min(id) FROM stream_qc WHERE mountpoint = 'Q1' AND at < $COUPE")
sql -c "BEGIN" -c "SELECT id FROM stream_qc WHERE id = $VERROU FOR UPDATE" -c "SELECT pg_sleep(120)" -c "COMMIT" \
  >/dev/null 2>&1 &
TENEUR=$!
# La ligne est verrouillée quand la session en est à son pg_sleep.
for _ in $(seq 1 100); do
  [ "$(sql -c "SELECT count(*) FROM pg_stat_activity WHERE query = 'SELECT pg_sleep(120)' AND state = 'active'")" = 1 ] && break
  sleep 0.1
done
QC_DETAIL_DAYS=2 "$HUBCTL" purge > "$T/f.out" 2>&1 &
PURGE=$!
attente=0
for _ in $(seq 1 300); do
  attente=$(sql -c "SELECT count(*) FROM pg_stat_activity WHERE query LIKE 'WITH agg%' AND wait_event_type = 'Lock'")
  [ "$attente" = 1 ] && break
  sleep 0.1
done
verifie "la purge attend la ligne verrouillée, au milieu de sa commande" "$attente" 1
sql -c "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE query LIKE 'WITH agg%'" >/dev/null
rc=0; wait "$PURGE" || rc=$?
verifie "la purge coupée s'arrête en erreur" "$([ "$rc" != 0 ] && echo oui || echo non)" oui
sql -c "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE query = 'SELECT pg_sleep(120)'" >/dev/null
wait "$TENEUR" 2>/dev/null || true
verifie "aucune ligne supprimée" "$(sql -c 'SELECT count(*) FROM stream_qc')" "$N0"
verifie "aucune ligne modifiée" "$(inchange)" 0

echo "== D. QC_DETAIL_DAYS=2"
QC_DETAIL_DAYS=2 "$HUBCTL" purge
verifie "lignes protégées (récentes, ou dernière heure d'une base) modifiées ou disparues" \
  "$(sql -c "SELECT count(*) FROM protegees p LEFT JOIN stream_qc q ON q.id = p.id WHERE q.id IS NULL OR md5(q::text) <> p.m")" 0
verifie "heures anciennes à plus d'une ligne" \
  "$(sql -c "SELECT count(*) FROM (SELECT 1 FROM stream_qc q WHERE $ANCIENNE GROUP BY mountpoint, date_trunc('hour', at) HAVING count(*) > 1) x")" 0
verifie "heures anciennes disparues" \
  "$(sql -c "SELECT count(*) FROM avant a WHERE a.h < $COUPE AND NOT EXISTS (SELECT 1 FROM stream_qc q WHERE q.mountpoint = a.mountpoint AND date_trunc('hour', q.at) = a.h)")" 0
verifie "résumés dont une somme, le maximum ou la note a changé" \
  "$(sql -c "SELECT count(*) FROM avant a JOIN stream_qc q ON q.mountpoint = a.mountpoint AND date_trunc('hour', q.at) = a.h WHERE $ANCIENNE AND (q.window_s, q.bytes, q.frames, q.crc_errors, q.epochs, q.latency_ms_max, q.score) IS DISTINCT FROM (a.window_s::int, a.bytes::bigint, a.frames::int, a.crc_errors::int, a.epochs::int, a.lmax, a.score::int)")" 0
verifie "résumés dont une moyenne (latence, écart de position) a changé" \
  "$(sql -c "SELECT count(*) FROM avant a JOIN stream_qc q ON q.mountpoint = a.mountpoint AND date_trunc('hour', q.at) = a.h WHERE $ANCIENNE AND ((q.latency_ms_avg IS NULL) <> (a.lavg IS NULL) OR (q.pos_dev_m IS NULL) <> (a.ecart IS NULL) OR abs(q.latency_ms_avg - a.lavg) > 1e-9 OR abs(q.pos_dev_m - a.ecart) > 1e-12)")" 0
verifie "résumés qui n'ont pas gardé la dernière fenêtre de l'heure (identifiant et numéro)" \
  "$(sql -c "SELECT count(*) FROM avant a JOIN stream_qc q ON q.mountpoint = a.mountpoint AND date_trunc('hour', q.at) = a.h WHERE $ANCIENNE AND (q.id, q.seq) IS DISTINCT FROM (a.id_derniere, a.seq_derniere)")" 0
verifie "heures anciennes qui gardent une photo de la Station" \
  "$(sql -c "SELECT count(*) FROM stream_qc q WHERE $ANCIENNE AND (station_snapshot IS NOT NULL OR (health_detail IS NOT NULL AND NOT $RESUME))")" 0
verifie "résumés sans le nombre exact de mesures" \
  "$(sql -c "SELECT count(*) FROM avant a JOIN stream_qc q ON q.mountpoint = a.mountpoint AND date_trunc('hour', q.at) = a.h WHERE $ANCIENNE AND (q.health_detail #>> '{resume_horaire_hub,lignes}') IS DISTINCT FROM a.n::text")" 0
verifie "Q_UNE : la fenêtre seule de 10 h est un résumé d'une mesure, sans photo" \
  "$(sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = 'Q_UNE' AND at = '2026-12-05 10:20:00+00' AND station_snapshot IS NULL AND health_detail #>> '{resume_horaire_hub,lignes}' = '1'")" 1
verifie "Q_SEULE (une seule fenêtre en tout) : elle garde sa photo" \
  "$(sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = 'Q_SEULE' AND station_snapshot IS NOT NULL AND NOT $RESUME")" 1
verifie "Q_ARRET : sa dernière heure garde ses 60 fenêtres et leurs photos" \
  "$(sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = 'Q_ARRET' AND at >= '2026-12-05 09:00:00+00' AND station_snapshot IS NOT NULL")" 60
verifie "fenêtre servie par l'API des Stations changée ou disparue, pour une base au moins" \
  "$(sql -c "SELECT count(*) FROM servie s LEFT JOIN stream_qc q ON q.id = s.id WHERE q.id IS NULL OR md5(q::text) <> s.m")" 0
verifie "fenêtre que l'API choisirait après la purge, différente d'avant" \
  "$(sql -c "SELECT count(*) FROM servie s LEFT JOIN LATERAL (SELECT id FROM stream_qc q WHERE q.mountpoint = s.mountpoint AND q.seq IS NOT NULL AND q.station_snapshot IS NOT NULL ORDER BY at DESC LIMIT 1) n ON true WHERE n.id IS DISTINCT FROM s.id")" 0
verifie "Q_TROU : la fenêtre de 8 h 55 garde sa photo, et son heure ses 12 fenêtres" \
  "$(sql -c "SELECT count(*) FILTER (WHERE at = '2026-12-05 08:55:00+00' AND station_snapshot IS NOT NULL) || '/' || count(*) FROM stream_qc WHERE mountpoint = 'Q_TROU' AND date_trunc('hour', at) = '2026-12-05 08:00:00+00'")" 1/12
verifie "Q_ARRET : son heure précédente est résumée" \
  "$(sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = 'Q_ARRET' AND at < '2026-12-05 09:00:00+00'")" 1
verifie "Q_LIMITE : 13:59:59 est le résumé de son heure (2 mesures)" \
  "$(sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = 'Q_LIMITE' AND date_trunc('hour', at) = '2026-12-06 13:00:00+00' AND at = '2026-12-06 13:59:59+00' AND health_detail #>> '{resume_horaire_hub,lignes}' = '2'")" 1
verifie "Q_LIMITE : 13:59:49 a été fondue dans ce résumé" \
  "$(sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = 'Q_LIMITE' AND at = '2026-12-06 13:59:49+00'")" 0
verifie "Q_LIMITE : 14:00:00 et 14:00:10 restent détaillées, inchangées" \
  "$(sql -c "SELECT count(*) FROM stream_qc q JOIN lignes_avant l ON l.id = q.id AND l.m = md5(q::text) WHERE q.mountpoint = 'Q_LIMITE' AND q.at IN ('2026-12-06 14:00:00+00', '2026-12-06 14:00:10+00') AND NOT $RESUME")" 2
verifie "numéros de fenêtre des Stations changés (station_state)" \
  "$(sql -c "SELECT count(*) FROM station_state s JOIN etat_avant e USING (mountpoint) WHERE (s.qc_seq, s.last_qc_at) IS DISTINCT FROM (e.qc_seq, e.last_qc_at)")" 0
verifie "total des octets conservé" "$(sql -c "SELECT (SELECT sum(bytes) FROM stream_qc) = (SELECT sum(bytes) FROM avant)")" t
N1=$(sql -c "SELECT count(*) FROM stream_qc")
sql -c "CREATE TABLE apres_d AS SELECT id, md5(q::text) AS m FROM stream_qc q"

echo "== E. La même purge une seconde fois"
QC_DETAIL_DAYS=2 "$HUBCTL" purge > "$T/e.out"; cat "$T/e.out"
verifie "lignes changées ou disparues depuis la première purge" \
  "$(sql -c "SELECT count(*) FROM (SELECT id, m FROM apres_d EXCEPT SELECT id, md5(q::text) FROM stream_qc q) x")" 0
verifie "aucune ligne de plus supprimée" "$(sql -c 'SELECT count(*) FROM stream_qc')" "$N1"

echo "== G. Une fenêtre à 0 arrive en retard dans une heure déjà résumée (60 fenêtres à 100)"
sql -c "SELECT essai_ligne('Q_RETARD', '2026-12-05 12:30:05+00', 0, 0, 0)" >/dev/null
QC_DETAIL_DAYS=2 "$HUBCTL" purge >/dev/null
verifie "l'heure n'a plus qu'une ligne" \
  "$(sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = 'Q_RETARD' AND date_trunc('hour', at) = '2026-12-05 12:00:00+00'")" 1
verifie "note : moyenne des 61 mesures (6000 / 61, arrondi)" \
  "$(sql -c "SELECT score FROM stream_qc WHERE mountpoint = 'Q_RETARD' AND date_trunc('hour', at) = '2026-12-05 12:00:00+00'")" 98
verifie "latence moyenne : 6000 / 61" \
  "$(sql -c "SELECT round(latency_ms_avg::numeric, 4) FROM stream_qc WHERE mountpoint = 'Q_RETARD' AND date_trunc('hour', at) = '2026-12-05 12:00:00+00'")" 98.3607
verifie "écart de position moyen : 60 / 61" \
  "$(sql -c "SELECT round(pos_dev_m::numeric, 6) FROM stream_qc WHERE mountpoint = 'Q_RETARD' AND date_trunc('hour', at) = '2026-12-05 12:00:00+00'")" 0.983607
verifie "nombre de mesures gardé : 61" \
  "$(sql -c "SELECT health_detail #>> '{resume_horaire_hub,lignes}' FROM stream_qc WHERE mountpoint = 'Q_RETARD' AND date_trunc('hour', at) = '2026-12-05 12:00:00+00'")" 61
verifie "durée totale : 61 fenêtres de 10 s" \
  "$(sql -c "SELECT window_s FROM stream_qc WHERE mountpoint = 'Q_RETARD' AND date_trunc('hour', at) = '2026-12-05 12:00:00+00'")" 610

verifie "toujours avant 15 h à l'heure de référence (sinon la limite aurait bougé pendant l'essai)" \
  "$(sql -c "SELECT now() < '2026-12-08 15:00:00+00'")" t
sql -c "VACUUM FULL stream_qc"
T1=$(sql -c "SELECT coalesce((SELECT sum(pg_total_relation_size(relid)) FROM pg_partition_tree('stream_qc') WHERE isleaf), pg_total_relation_size('stream_qc'))")
echo "== Bilan"
echo "  lignes : $N0 -> $N1"
echo "  taille de stream_qc (index compris, après VACUUM FULL) : $((T0 / 1024)) ko -> $((T1 / 1024)) ko"
if [ "$echecs" = 0 ]; then echo "  RÉSULTAT : conforme"; else echo "  RÉSULTAT : $echecs défaut(s)"; exit 1; fi
