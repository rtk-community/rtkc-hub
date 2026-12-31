#!/usr/bin/env bash
# Essai local (Docker, sans réseau pour PostgreSQL) de deploy/postgres/monter-postgresql.sh :
# service db de docker-compose.yml en PostgreSQL 17 avec le schéma réel du hub et des données,
# refus par la garde sous PostgreSQL 19, montée, contrôle des données, retour arrière, nouvelle
# montée. Images postgres:17 et celle de docker-compose.yml déjà présentes (docker pull). Ne touche qu'aux
# conteneurs et volumes qu'il crée (projet Compose « pgmontee<pid> »).
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
fixture=$(mktemp -d "${TMPDIR:-/tmp}/pgmontee$$.XXXX")
project=$(basename "$fixture" | tr -cd 'a-z0-9')
export COMPOSE_PROJECT_NAME=$project
image=$(python3 -I "$root/tools/images_epinglees.py" image postgres)
checks=0
check() { echo "ok  $1"; checks=$((checks + 1)); }
fail() { echo "ÉCHEC : $1" >&2; exit 1; }
cleanup() {
  (cd "$fixture" && docker compose down -v --remove-orphans >/dev/null 2>&1) || true
  docker volume ls -q --filter "name=^${project}_db-data-" | xargs -r docker volume rm >/dev/null 2>&1 || true
  rm -rf -- "$fixture"
}
trap cleanup EXIT

mkdir -p "$fixture/deploy/postgres" "$fixture/backups"
cp "$root/deploy/postgres/monter-postgresql.sh" "$root/deploy/postgres/garde-version.sh" "$fixture/deploy/postgres/"
cp "$root/deploy/maintenance.sh" "$fixture/deploy/"
export RTKC_MAINTENANCE_DIR="$fixture/maintenance"
# Service db tel qu'il est livré (garde comprise), seul dans le projet d'essai.
(cd "$root" && docker compose config --no-interpolate --format json 2>/dev/null) | python3 -I -c '
import json, sys
db = json.load(sys.stdin)["services"]["db"]
db.pop("networks", None)
db["network_mode"] = "none"
print(json.dumps({"services": {"db": db}, "volumes": {"db-data": {}}}))' > "$fixture/docker-compose.yml"
printf 'DB_PASSWORD=essai-%s\nHUB_POSTGRES_IMAGE=postgres:17\n' "$(head -c 8 /dev/urandom | od -An -tx1 | tr -d ' \n')" > "$fixture/.env"
cd "$fixture"
dbpw=$(sed -n 's/^DB_PASSWORD=//p' .env)

sql() { docker compose exec -T db psql -U hub -d hub -XAtq -v ON_ERROR_STOP=1 "$@"; }
attendre() {
  for _ in $(seq 1 90); do
    [ "$(docker inspect -f '{{.State.Health.Status}}' "$(docker compose ps -q db)" 2>/dev/null)" = healthy ] && return 0
    sleep 1
  done
  docker compose logs db | tail -n 20 >&2
  return 1
}
empreinte() {
  sql <<'SQL'
SET TimeZone = 'UTC';
SELECT c.relname || ' ' || coalesce((xpath('/row/h/text()', query_to_xml(format(
  'SELECT md5(string_agg(t::text, E''\n'' ORDER BY t::text)) AS h FROM %I.%I t', n.nspname, c.relname),
  false, true, '')))[1]::text, '-')
FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
WHERE c.relkind = 'r' AND n.nspname = 'public' ORDER BY 1;
SELECT 'seq ' || sequencename || ' ' || coalesce(last_value::text, '-') FROM pg_sequences ORDER BY 1;
SQL
}

docker compose up -d db >/dev/null
attendre || fail "PostgreSQL 17 ne démarre pas"
[ "$(sql -c 'SHOW server_version_num' | cut -c1-2)" = 17 ] || fail "pas en 17"
for m in "$root"/crates/hub/migrations/*.sql; do sql -f - < "$m" >/dev/null; done
sql >/dev/null <<'SQL'
CREATE TABLE essai_montee (id bigserial PRIMARY KEY, texte text, quand timestamptz, mesure double precision, doc jsonb, octets bytea);
INSERT INTO essai_montee (texte, quand, mesure, doc, octets)
SELECT 'ligne é ' || i, timestamptz '2026-11-01 00:00:00+00' + i * interval '1 minute', i / 7.0,
       jsonb_build_object('i', i, 'pair', i % 2 = 0), decode(md5(i::text), 'hex')
FROM generate_series(1, 20000) i;
SQL
avant=$(empreinte)
# Fuseau horaire du serveur : le hub compte ses journées avec lui (date_trunc('day', …)).
fuseau=$(sql -c 'SHOW timezone')
[ "$fuseau" = Europe/Paris ] || fail "fuseau de départ inattendu ($fuseau)"
tables=$(grep -vc '^seq ' <<< "$avant")
[ "$tables" -gt 60 ] || fail "schéma du hub incomplet ($tables tables)"
check "base PostgreSQL 17 : schéma réel du hub ($tables tables) et 20 000 lignes d'essai"

sed -i '/^HUB_POSTGRES_IMAGE=/d' .env
docker compose up -d db >/dev/null 2>&1 || true
sleep 6
docker compose logs db 2>&1 | grep -q "Base refusée : les données ont été créées par PostgreSQL 17" \
  || fail "la garde n'a pas refusé la base 17"
v=$(docker run --rm --network none -v "${project}_db-data:/v:ro" --entrypoint cat "$image" /v/PG_VERSION)
[ "$v" = 17 ] || fail "le volume a changé ($v)"
check "image 19 sur la base 17 : refus de la garde, volume intact"

echo non | ./deploy/postgres/monter-postgresql.sh > /dev/null 2>&1 && fail "« non » accepté"
v=$(docker run --rm --network none -v "${project}_db-data:/v:ro" --entrypoint cat "$image" /v/PG_VERSION)
[ "$v" = 17 ] || fail "le volume a changé après « non »"
check "réponse autre que « oui » : rien n'est fait"

echo oui | ./deploy/postgres/monter-postgresql.sh > montee.log 2>&1 || { cat montee.log >&2; fail "montée"; }
attendre || fail "PostgreSQL 19 ne démarre pas après la montée"
[ "$(sql -c 'SHOW server_version_num' | cut -c1-2)" = 19 ] || fail "pas en 19"
[ "$(sql -c 'SHOW data_checksums')" = on ] || fail "sommes de contrôle absentes"
[ "$(empreinte)" = "$avant" ] || fail "données différentes après la montée"
[ "$(sql -c 'SHOW timezone')" = "$fuseau" ] || fail "fuseau horaire perdu à la montée : $(sql -c 'SHOW timezone') au lieu de $fuseau"
[ "$(sql -c "SELECT date_trunc('day', timestamptz '2026-11-01 00:30:00+00')")" = "2026-11-01 00:00:00+01" ] \
  || fail "les journées ne sont plus comptées en heure de Paris"
grep -q "^fuseau $fuseau\$" "$(ls backups/hub-pg17-vers-pg19-*.releve.txt | head -n 1)" || fail "fuseau absent du relevé de comparaison"
docker compose exec -T -e PGPASSWORD="$dbpw" db psql -h 127.0.0.1 -U hub -d hub -XAtc 'SELECT 1' | grep -qx 1 \
  || fail "mot de passe du compte hub perdu"
sauv=$(sed -n 's/^  Copie physique gardée : volume //p' montee.log)
dump=$(sed -n 's/^  Copie logique gardée  : //p' montee.log)
{ [ -n "$sauv" ] && docker volume inspect "$sauv" >/dev/null; } || fail "copie physique absente"
{ [ -s "$dump" ] && [ "$(stat -c %a "$dump")" = 600 ]; } || fail "copie logique absente ou lisible par tous"
check "montée 17 → 19 : mêmes données (empreinte de chaque table), même fuseau horaire ($fuseau), mot de passe gardé, copies $sauv et $dump"

echo oui | ./deploy/postgres/monter-postgresql.sh > deja.log 2>&1 || fail "seconde montée"
grep -q "déjà en PostgreSQL 19" deja.log || fail "seconde montée non idempotente"
check "relance sur une base 19 : rien à faire"

sql -c "INSERT INTO essai_montee (texte) VALUES ('écrit en 19')" >/dev/null
echo oui | ./deploy/postgres/monter-postgresql.sh --retour "$sauv" > retour.log 2>&1 || { cat retour.log >&2; fail "retour"; }
grep -qx 'HUB_POSTGRES_IMAGE=postgres:17' .env || fail ".env sans HUB_POSTGRES_IMAGE"
attendre || fail "PostgreSQL 17 ne redémarre pas après le retour"
[ "$(sql -c 'SHOW server_version_num' | cut -c1-2)" = 17 ] || fail "pas en 17 après retour"
[ "$(empreinte)" = "$avant" ] || fail "données différentes après le retour"
docker volume ls -q | grep -q "^${project}_db-data-pg19-avant-retour-" || fail "copie avant retour absente"
check "retour arrière : base 17 d'origine, HUB_POSTGRES_IMAGE=postgres:17, base 19 gardée en copie"

sed -i '/^HUB_POSTGRES_IMAGE=/d' .env
echo oui | ./deploy/postgres/monter-postgresql.sh > montee2.log 2>&1 || { cat montee2.log >&2; fail "deuxième montée"; }
attendre || fail "PostgreSQL 19 ne redémarre pas"
[ "$(empreinte)" = "$avant" ] || fail "données différentes après la deuxième montée"
[ "$(sql -c 'SHOW timezone')" = "$fuseau" ] || fail "fuseau horaire perdu à la deuxième montée"
check "nouvelle montée après retour arrière"

# Retour arrière sans relancer le hub (répétition de la bascule : relancé par le script avec le
# code nouveau, le hub remigrait l'ancienne base avant qu'on ait pu remettre l'ancien code).
en_marche() { [ -n "$(docker compose ps -q --status running db)" ]; }
sauv2=$(sed -n 's/^  Copie physique gardée : volume //p' montee2.log)
echo oui | ./deploy/postgres/monter-postgresql.sh --retour "$sauv2" --sans-redemarrer > retour2.log 2>&1 \
  || { cat retour2.log >&2; fail "retour sans redémarrage"; }
en_marche && fail "la base a été relancée malgré --sans-redemarrer"
grep -q "n'a pas été relancé" retour2.log || fail "le script ne dit pas que le hub est resté arrêté"
v=$(docker run --rm --network none -v "${project}_db-data:/v:ro" --entrypoint cat "$image" /v/PG_VERSION)
[ "$v" = 17 ] || fail "volume pas en 17 après le retour sans redémarrage ($v)"
grep -qx 'HUB_POSTGRES_IMAGE=postgres:17' .env || fail ".env sans HUB_POSTGRES_IMAGE"
docker compose up -d db >/dev/null 2>&1
attendre || fail "PostgreSQL 17 ne démarre pas après le retour sans redémarrage"
[ "$(empreinte)" = "$avant" ] || fail "données différentes après le retour sans redémarrage"
check "retour arrière --sans-redemarrer : base 17 remise, rien n'est relancé par le script"

sed -i '/^HUB_POSTGRES_IMAGE=/d' .env
echo oui | ./deploy/postgres/monter-postgresql.sh --sans-redemarrer > montee3.log 2>&1 || { cat montee3.log >&2; fail "montée sans redémarrage"; }
en_marche && fail "la base a été relancée après la montée malgré --sans-redemarrer"
grep -q "n'a pas été relancé" montee3.log || fail "le script ne dit pas que le hub est resté arrêté"
v=$(docker run --rm --network none -v "${project}_db-data:/v:ro" --entrypoint cat "$image" /v/PG_VERSION)
[ "$v" = 19 ] || fail "volume pas en 19 après la montée sans redémarrage ($v)"
docker compose up -d db >/dev/null 2>&1
attendre || fail "PostgreSQL 19 ne démarre pas après la montée sans redémarrage"
[ "$(empreinte)" = "$avant" ] || fail "données différentes après la montée sans redémarrage"
check "montée --sans-redemarrer : base 19 en place, rien n'est relancé par le script"

echo "$checks contrôles réussis"
