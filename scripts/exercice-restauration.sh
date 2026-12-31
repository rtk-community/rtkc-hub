#!/usr/bin/env bash
# Exercice de restauration chronométré : sauvegarde → sinistre → machine neuve → service rendu.
# Protocole et critères C1 à C9 : docs/exploitation/restauration.md (gelés avant la première mesure).
#
#   scripts/exercice-restauration.sh
#
# Tout se passe sur cette machine, dans des conteneurs jetables, sur 127.0.0.1, avec des données
# fabriquées. Rien n'est modifié dans le dépôt : l'installation est une copie (git archive HEAD)
# dans un dossier de travail, détruit à la fin.
#
# Réglages (variables d'environnement) :
#   COMPTES=60 BASES=10 JOURS=7   taille des données fabriquées (comptes, bases, jours d'historique)
#   STATIONS=3                    Stations simulées en marche (au plus BASES)
#   CONSTRUIRE=1                  1 : construit les images (docker compose build) ; 0 : images déjà là
#   PORT_H=18080 PORT_C=12101 PORT_T=18443   ports locaux (administration, caster, HTTPS des Stations)
#   RESULTATS=<dossier>           où écrire resultat.md et les journaux (défaut : affichage seul)
#   GARDER=1                      ne rien détruire à la fin (pour regarder après un échec)
#
# Sortie : 0 si tous les critères sont tenus, 1 sinon (les critères manqués sont nommés).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

COMPTES=${COMPTES:-60}; BASES=${BASES:-10}; JOURS=${JOURS:-7}; STATIONS=${STATIONS:-3}
CONSTRUIRE=${CONSTRUIRE:-1}
PORT_H=${PORT_H:-18080}; PORT_C=${PORT_C:-12101}; PORT_T=${PORT_T:-18443}
[ "$STATIONS" -le "$BASES" ] || { echo "STATIONS doit être au plus BASES" >&2; exit 2; }
for o in docker git python3 curl openssl gzip sha256sum sha384sum timeout; do
  command -v "$o" >/dev/null || { echo "outil manquant : $o" >&2; exit 2; }
done

W="$(mktemp -d /var/tmp/exercice-restauration.XXXXXX)"
chmod 700 "$W"
R="${RESULTATS:-$W/resultats}"; mkdir -p "$R"
P="exoresto$$"                      # nom du projet compose : tout ce que l'exercice crée le porte
A="$W/machine-a"; B="$W/machine-b"; HORS="$W/hors-site"; SEC="$W/secrets"
mkdir -p "$SEC"; chmod 700 "$SEC"
M="$A"                              # machine courante
IMG=rtkc-hub/hub:local
ECHECS=()

nettoyer() {
  local rc=$?
  trap - EXIT
  if [ -n "${GARDER:-}" ]; then
    echo "GARDER=1 : rien n'est détruit (projet $P, dossier $W)"; exit "$rc"
  fi
  docker ps -aq --filter "name=^$P-" | xargs -r docker rm -f -v >/dev/null 2>&1 || true
  for d in "$B" "$A"; do
    [ -f "$d/docker-compose.yml" ] && (cd "$d" && docker compose down -v --remove-orphans >/dev/null 2>&1) || true
  done
  docker volume ls -q --filter "name=^$P-" | xargs -r docker volume rm >/dev/null 2>&1 || true
  rm -rf "$W"
  exit "$rc"
}
trap nettoyer EXIT

# --- petits outils ------------------------------------------------------------------------------
maintenant() { date +%s.%N; }
depuis() { awk -v a="$1" -v b="$(maintenant)" 'BEGIN { printf "%.1f", b - a }'; }
titre() { echo; echo "== $*"; }
ok() { echo "  ok     $*"; }
note() { echo "  note   $*"; }
duree() { printf '%s\t%s\n' "$1" "$2" >> "$R/durees.tsv"; echo "  durée  $1 : $2 s"; }
critere() {  # critere C1 oui|non "texte"
  printf '%s\t%s\t%s\n' "$1" "$2" "$3" >> "$R/criteres.tsv"
  if [ "$2" = oui ]; then echo "  TENU   $1 : $3"; else echo "  MANQUÉ $1 : $3"; ECHECS+=("$1"); fi
}
manque() { printf '%s\n' "$*" >> "$R/manques-doc.txt"; echo "  hors documentation : $*"; }
perte() { printf '%s\n' "$*" >> "$R/pertes.txt"; echo "  perdu  $*"; }
gen() { openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
dc() { (cd "$M" && docker compose "$@"); }
sql() { dc exec -T db psql -U hub -d "${BASE_SQL:-hub}" -v ON_ERROR_STOP=1 -q -tA "$@"; }
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)"; }
envget() { grep -E "^$1=" "$M/.env" | tail -1 | cut -d= -f2-; }
envset() { if grep -qE "^$1=" "$M/.env"; then sed -i "s|^$1=.*|$1=$2|" "$M/.env"; else printf '%s=%s\n' "$1" "$2" >> "$M/.env"; fi; }

attendre_sante() {  # attendre_sante <secondes>
  local i
  for i in $(seq 1 $(( $1 * 2 ))); do
    curl -fsS "http://127.0.0.1:$PORT_H/health" 2>/dev/null | grep -q '"db":true' && return 0
    sleep 0.5
  done
  return 1
}
connexion() {  # connexion <compte> <mot de passe> → jeton sur la sortie, vide si refus
  # Le hub limite les connexions à 10 par minute et par adresse (anti-force-brute) : sur un 429,
  # on attend et on réessaie, comme le ferait une personne. Un vrai refus (401) rend du vide.
  local rep i
  for i in $(seq 1 40); do
    rep=$(curl -sS -w '\n%{http_code}' "http://127.0.0.1:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' \
      -d "{\"username\":\"$1\",\"password\":\"$2\"}" 2>/dev/null) || return 0
    if [ "${rep##*$'\n'}" = 429 ]; then sleep 3; continue; fi
    printf '%s' "${rep%$'\n'*}" | json 'd.get("token","")' 2>/dev/null || true
    return 0
  done
}
api() { curl -fsS "http://127.0.0.1:$PORT_H/api/v1$1" -H "authorization: Bearer $JETON" "${@:2}"; }
admin() { JETON=$(connexion admin "$(cat "$SEC/admin")"); [ -n "$JETON" ]; }

# Empreinte d'une base : une ligne « table <tab> lignes <tab> somme MD5 des lignes triées ».
empreinte() {  # empreinte <base>
  BASE_SQL="$1" sql -F $'\t' <<'SQL'
CREATE TEMP TABLE exo_empreinte (t text, n bigint, s text);
DO $$
DECLARE r record;
BEGIN
  FOR r IN SELECT tablename FROM pg_tables WHERE schemaname = 'public' ORDER BY 1 LOOP
    EXECUTE format(
      'INSERT INTO exo_empreinte SELECT %L, count(*), md5(coalesce(string_agg(h, '''' ORDER BY h), '''')) '
      'FROM (SELECT md5(x::text) AS h FROM %I x) y', r.tablename, r.tablename);
  END LOOP;
END $$;
SELECT t, n, s FROM exo_empreinte ORDER BY 1;
SQL
}
# Tables différentes entre deux empreintes : « table (lignes avant → après) », une par ligne.
differences() {
  awk -F'\t' 'NR == FNR { n[$1] = $2; s[$1] = $3; next }
    { vu[$1] = 1; if (!($1 in n)) print $1 " (absente → " $2 ")"; else if (n[$1] != $2 || s[$1] != $3) print $1 " (" n[$1] " → " $2 ")" }
    END { for (t in n) if (!(t in vu)) print t " (" n[t] " → absente)" }' "$1" "$2" | sort
}

# Copie neuve du dépôt + ce que deploy/install.sh règle sur la machine (dossiers de données).
# Aucun caster extérieur : dans la copie seulement, le proxy du caster vers crtk.net est remplacé
# par une adresse locale fermée (même geste que scripts/ci-installation.sh).
poser_depot() {  # poser_depot <dossier>
  mkdir -p "$1"
  git -C "$ROOT" archive HEAD | tar -x -C "$1"
  python3 - "$1/deploy/caster/caster.yaml" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
t = p.read_text(encoding="utf-8")
ancien = "    host:                crtk.net\n    port:                2101\n"
if ancien not in t:
    if any(l.startswith("proxy:") for l in t.splitlines()):
        raise SystemExit("bloc proxy du caster introuvable : arrêt, pour ne joindre aucun caster extérieur")
    raise SystemExit(0)  # export : aucun proxy actif, rien à remplacer
p.write_text(t.replace(ancien, "    host:                127.0.0.1\n    port:                9\n", 1), encoding="utf-8")
PY
}
# Garde : ni le caster ni le .env de la machine courante ne citent plus crtk.net.
garde_locale() {
  if grep -v '^[[:space:]]*#' "$M/deploy/caster/caster.yaml" "$M/.env" | grep -q 'crtk\.net'; then
    echo "la copie de travail cite encore crtk.net : arrêt" >&2; exit 2
  fi
}
preparer_dossiers() {  # mêmes lignes que deploy/install.sh (§ 4, dossiers data/)
  (cd "$M" && mkdir -p backups data/host data/tls data/surveys data/archive data/updates data/records data/wireguard \
    && chown 10001 data/host data/tls data/surveys data/archive data/updates data/records \
    && chown -R 10001 data/wireguard && chmod 755 data/tls && chmod 700 data/updates)
}
# Sans le planificateur quotidien, qui pourrait écrire dans backups/ pendant l'exercice.
SERVICES="db caster backoffice qc"
rover() {  # rover <base> <lat> <lon> <secondes> → octets reçus (0 si rien)
  docker run --rm --network host "$IMG" gnss-sim rover 127.0.0.1 "$PORT_C" "$1" "$2" "$3" "$4" 2>/dev/null \
    | sed -n 's/.* \([0-9][0-9]*\) octets reçus.*/\1/p' | tail -n 1 | grep . || echo 0
}
station_api() {  # station_api <n> → « code <espace> hub_instance_id »
  local corps code
  corps=$(curl -sS --cacert "$SEC/ca-epinglee.pem" -w '\n%{http_code}' "https://127.0.0.1:$PORT_T/api/v1/station/events" \
    -H "authorization: Bearer $(cat "$SEC/station-$1.jeton")" 2>/dev/null) || { echo "000 -"; return 0; }
  code=${corps##*$'\n'}
  echo "$code $(printf '%s' "${corps%$'\n'*}" | json 'd.get("hub_instance_id","-")' 2>/dev/null || echo -)"
}
restaurer() {  # restaurer <fichier relatif> → code de sortie de deploy/restore.sh, sortie dans $R
  local nom; nom=$(basename "$1")
  (cd "$M" && echo oui | ./deploy/restore.sh "$1") > "$R/restore-$nom.log" 2>&1
}

[ -z "$(git -C "$ROOT" status --porcelain -- deploy docker-compose.yml .env.example 2>/dev/null)" ] \
  || note "deploy/ ou docker-compose.yml ont des modifications non commitées : l'exercice prend le dernier commit"

# =================================================================================================
titre "1. Installation de départ (machine A)"
poser_depot "$A"; M="$A"
cp "$A/.env.example" "$A/.env"; chmod 600 "$A/.env"
gen 20 > "$SEC/admin"; chmod 600 "$SEC/admin"
# Secrets générés comme le fait deploy/install.sh (§ 4).
sed -i -e "s/^DB_PASSWORD=.*/DB_PASSWORD=$(gen 32)/" -e "s/^MAPI_PASSWORD=.*/MAPI_PASSWORD=$(gen 32)/" \
  -e "s/^JWT_SECRET=.*/JWT_SECRET=$(gen 64)/" -e "s/^ADMIN_PASSWORD=.*/ADMIN_PASSWORD=$(cat "$SEC/admin")/" \
  -e "s/^HOST_AGENT_TOKEN=.*/HOST_AGENT_TOKEN=$(gen 40)/" "$A/.env"
# Réglages propres à l'exercice : ports locaux, boucle locale seulement, réseau Docker à part.
envset HUB_HTTP_PORT "$PORT_H"; envset CASTER_PORT_PUBLIC "$PORT_C"; envset CASTER_BIND 127.0.0.1
envset HUB_TLS_PORT "$PORT_T"; envset HUB_TLS_PUBLISH_LAN 127.0.0.1
envset FRONTAL_SUBNET_PREFIX 172.31.252; envset COMPOSE_PROJECT_NAME "$P"
# Le .env d'exemple déclare le banc STN lu sur crtk.net : retiré, rien ne sort de la machine.
envset UPSTREAM_HOST 127.0.0.1; envset UPSTREAM_PORT 9
envset BENCH_NAME ""; envset BENCH_MOUNTS_DECLARED ""; envset BENCH_MOUNTS_HIDDEN ""
garde_locale
# Machine qui ne permet pas 65 536 fichiers ouverts au caster (bac à sable) : plafond abaissé par
# un fichier compose à part, dit dans le résultat. Le docker-compose.yml du dépôt n'est pas touché.
LIMITE=$(ulimit -Hn)
if [ "$LIMITE" != unlimited ] && [ "$LIMITE" -lt 65536 ]; then
  printf 'services:\n  caster:\n    ulimits:\n      nofile: { soft: %s, hard: %s }\n' "$LIMITE" "$LIMITE" > "$W/limites.yml"
  envset COMPOSE_FILE "docker-compose.yml:$W/limites.yml"
  note "cette machine plafonne les fichiers ouverts à $LIMITE : caster lancé avec ce plafond (au lieu de 65 536)"
  echo "plafond de fichiers ouverts du caster abaissé à $LIMITE (limite de la machine d'essai)" >> "$R/ecarts-machine.txt"
fi
preparer_dossiers
if [ "$CONSTRUIRE" = 1 ]; then
  t=$(maintenant); DOCKER_BUILDKIT=1 dc build caster backoffice > "$R/construction.log" 2>&1 \
    || { tail -n 30 "$R/construction.log" >&2; echo "construction des images en échec" >&2; exit 2; }
  duree "construction des images (hors temps de restauration)" "$(depuis "$t")"
fi
# Hub essayé : l'image du back-office doit être celle du hub C (deploy/docker/hub.Dockerfile, programmes
# de c/rtkc-hub ; mh-poller n'existe que dans le hub C). Une image d'un autre hub arrête l'exercice :
# ses chiffres ne vaudraient pas pour le hub installé.
if docker run --rm --entrypoint /bin/sh "$IMG" -c 'test -x /usr/local/bin/mh-poller && test -d /usr/share/rtkc-hub/migrations' >/dev/null 2>&1; then
  HUB_ESSAYE="hub C (c/rtkc-hub, version $(cat "$ROOT/c/rtkc-hub/VERSION" 2>/dev/null || echo '?'))"
  ok "image $IMG : $HUB_ESSAYE"
else
  echo "l'image $IMG n'est pas celle du hub C (mh-poller absent) : arrêt" >&2; exit 2
fi
t=$(maintenant)
# shellcheck disable=SC2086
dc up -d --no-build $SERVICES > "$R/demarrage-a.log" 2>&1 || { tail -n 20 "$R/demarrage-a.log" >&2; exit 2; }
attendre_sante 120 || { dc logs --tail 30 backoffice >&2; echo "le hub ne répond pas" >&2; exit 2; }
duree "A : démarrage de la pile jusqu'à /health" "$(depuis "$t")"
envset ADMIN_PASSWORD ""            # comme install.sh : le mot de passe quitte .env après le premier démarrage
admin || { echo "connexion admin impossible" >&2; exit 2; }
ok "pile en marche (PostgreSQL, caster, back-office, QC), sauvegarde à la demande"

titre "2. Données fabriquées : $COMPTES comptes, $BASES bases, $JOURS jours d'historique, $STATIONS Stations simulées"
: > "$SEC/comptes.tsv"; chmod 600 "$SEC/comptes.tsv"
roles=(operator owner viewer)
for i in $(seq 1 "$COMPTES"); do
  u=$(printf 'compte%03d' "$i"); pw=$(gen 20)
  api /users -H 'content-type: application/json' \
    -d "{\"username\":\"$u\",\"password\":\"$pw\",\"role\":\"${roles[$((i % 3))]}\"}" >/dev/null
  printf '%s\t%s\n' "$u" "$pw" >> "$SEC/comptes.tsv"
done
ok "$COMPTES comptes créés par l'API (mots de passe tirés au hasard, gardés dans le dossier de travail seulement)"
for i in $(seq 1 "$BASES"); do
  mp=$(printf 'EX%02d' "$i")
  lat=$(awk -v i="$i" 'BEGIN { printf "%.4f", 43.5 + (i * 37 % 60) / 10 }')
  lon=$(awk -v i="$i" 'BEGIN { printf "%.4f", -1.0 + (i * 53 % 70) / 10 }')
  pw=$(api /bases -H 'content-type: application/json' -d "{\"mountpoint\":\"$mp\",\"lat\":$lat,\"lon\":$lon}" \
    | json 'd["source_credentials"]["password"]')
  if [ "$i" -le "$STATIONS" ]; then
    printf '%s\t%s\t%s\n' "$mp" "$lat" "$lon" > "$SEC/station-$i.base"
    api "/bases/$mp" -X PATCH -H 'content-type: application/json' -d '{"qc_enabled":true}' >/dev/null
    api "/bases/$mp/station-tokens" -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":30}' \
      | json 'd["token"]' > "$SEC/station-$i.jeton"
    chmod 600 "$SEC/station-$i.jeton"
    # Station simulée : hors de la pile du hub (réseau de l'hôte), relancée seule comme un service.
    docker run -d --restart always --network host --name "$P-station-$i" "$IMG" \
      gnss-sim source 127.0.0.1 "$PORT_C" "$mp" "$pw" "$lat" "$lon" 100 >/dev/null
  fi
done
cp "$A/data/tls/ca.pem" "$SEC/ca-epinglee.pem"       # ce que chaque Station garde chez elle
ok "$BASES bases créées, $STATIONS Stations simulées lancées (flux NTRIP + jeton de l'API des Stations + AC épinglée)"
for _ in $(seq 1 120); do [ "$(sql -c "SELECT count(*) FROM stream_qc")" -ge 3 ] && break; sleep 1; done
[ "$(sql -c "SELECT count(*) FROM stream_qc")" -ge 1 ] || { echo "le contrôle qualité n'a rien écrit" >&2; exit 2; }
t=$(maintenant)
sql -v jours="$JOURS" <<'SQL'
-- Historiques fabriqués, sans les déclencheurs (ils servent au direct, pas à un rattrapage).
SET session_replication_role = replica;
-- Contrôle qualité : une fenêtre de 10 s par base, comme en service, recopiée d'une vraie fenêtre.
INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg,
    latency_ms_max, msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y,
    pos_z, pos_dev_m, score, health_detail, station_snapshot, last_by_type)
SELECT b.mountpoint, now() - interval '1 hour' - make_interval(secs => g * 10), q.window_s,
    q.bytes + g % 97, q.frames, 0, q.epochs, 20 + g % 13, 60 + g % 41, q.msg_counts, q.sats, q.bands,
    q.has_1005, q.has_1033, q.has_1230, q.has_eph, q.pos_x, q.pos_y, q.pos_z, q.pos_dev_m,
    90 + g % 10, q.health_detail, q.station_snapshot, q.last_by_type
FROM bases b
CROSS JOIN generate_series(1, :jours * 8640) g
CROSS JOIN (SELECT * FROM stream_qc ORDER BY id LIMIT 1) q
WHERE b.mountpoint LIKE 'EX__';
-- Trafic : une ligne par minute et par base.
INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max)
SELECT date_trunc('minute', now()) - interval '1 hour' - make_interval(mins => g), b.mountpoint,
    30000 + g % 500, 30000 * (g % 5), g % 5
FROM bases b CROSS JOIN generate_series(1, :jours * 1440) g
WHERE b.mountpoint LIKE 'EX__';
-- Sessions de rovers terminées : 300 par jour, adresses de documentation (RFC 5737), positions
-- arrondies à 0,1° comme le hub le fait en fin de session.
WITH b AS (SELECT array_agg(mountpoint ORDER BY mountpoint) AS a FROM bases WHERE mountpoint LIKE 'EX__'),
s AS (
  INSERT INTO sessions (caster_id, kind, mountpoint, ip, port, user_agent, started_at, last_seen_at,
      ended_at, received_bytes, sent_bytes, lat, lon, distance_km)
  SELECT 1000000 + g, 'client', b.a[1 + g % array_length(b.a, 1)], '203.0.113.' || (1 + g % 250),
      40000 + g % 20000, 'NTRIP ExerciceRover/1.0',
      now() - interval '2 hours' - make_interval(mins => g * 1440 / 300),
      now() - interval '1 hour' - make_interval(mins => g * 1440 / 300),
      now() - interval '1 hour' - make_interval(mins => g * 1440 / 300),
      1200 + g % 300, 400000 + g % 9000, round((44 + g % 50 / 10.0)::numeric, 1),
      round((g % 60 / 10.0)::numeric, 1), g % 40
  FROM b CROSS JOIN generate_series(1, :jours * 300) g
  RETURNING id)
INSERT INTO rover_sessions (session_id, class, dominant_class, software, gga_count, time_fix_s)
SELECT id, (ARRAY['agricole','pieton','vehicule','drone'])[1 + id % 4],
    (ARRAY['agricole','pieton','vehicule','drone'])[1 + id % 4], 'ExerciceRover 1.0', 3600, 3300 FROM s;
-- Alertes passées, déjà résolues.
INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, resolved_at)
SELECT 'exercice:historique:' || g, (ARRAY['info','warning','critical'])[1 + g % 3], 'exercice', b.mountpoint,
    'alerte fabriquée pour l''exercice de restauration',
    now() - make_interval(hours => g + 2), now() - make_interval(hours => g + 1)
FROM bases b CROSS JOIN generate_series(1, :jours * 4) g
WHERE b.mountpoint LIKE 'EX__';
SQL
duree "A : fabrication des historiques" "$(depuis "$t")"
TAILLE_BASE=$(sql -c "SELECT pg_size_pretty(pg_database_size('hub'))")
LIGNES_QC=$(sql -c "SELECT count(*) FROM stream_qc")
ok "base de $TAILLE_BASE ($LIGNES_QC fenêtres de contrôle qualité)"
o=$(rover EX01 "$(cut -f2 "$SEC/station-1.base")" "$(cut -f3 "$SEC/station-1.base")" 5)
[ "$o" -gt 0 ] || { echo "aucun rover servi avant la sauvegarde" >&2; exit 2; }
ok "avant le sinistre : un rover reçoit $o octets de EX01"
INSTANCE_AVANT=$(station_api 1); INSTANCE_AVANT=${INSTANCE_AVANT#* }
[ "${#INSTANCE_AVANT}" -ge 30 ] || { echo "l'API des Stations ne répond pas avant la sauvegarde" >&2; exit 2; }
ok "avant le sinistre : l'API des Stations répond (identifiant du hub relevé)"

titre "3. Sauvegarde (deploy/backup.sh, sans modification)"
dc stop backoffice qc >/dev/null 2>&1
DONNEES=$(date +%s)
empreinte hub > "$R/empreinte-reference.tsv"
ok "empreinte de référence relevée, services d'écriture arrêtés ($(wc -l < "$R/empreinte-reference.tsv") tables)"
t=$(maintenant)
if ! (cd "$M" && timeout 600 docker compose run --rm -T --no-deps backup maintenant) > "$R/backup.log" 2>&1 \
    || ! grep -q 'sauvegarde OK' "$R/backup.log"; then
  cat "$R/backup.log" >&2; echo "la sauvegarde a échoué" >&2; exit 2
fi
duree "sauvegarde (conteneur et pg_dump compressé, base de $TAILLE_BASE)" "$(depuis "$t")"
SAUV=$(cd "$A" && ls backups/hub-2*.sql.gz | tail -n 1)
VERSION_EXO=$(git -C "$ROOT" show HEAD:c/rtkc-hub/VERSION)
BILAN="$R/reprise-${SAUV##*/}.json"
rapport() {
  local machine=$1; shift
  python3 "$ROOT/scripts/rapport-restauration.py" "$BILAN" "$machine/$SAUV" "$VERSION_EXO" "$DONNEES" "$EXERCICE" "$@"
}
EXERCICE=$(date +%s)
SHA_COPIE=$(rapport "$A")
TAILLE_SAUV=$(du -h "$A/$SAUV" | cut -f1)
ok "sauvegarde : $SAUV ($TAILLE_SAUV)"
dc start backoffice qc >/dev/null 2>&1
attendre_sante 60 || { echo "le hub ne revient pas après la sauvegarde" >&2; exit 2; }

titre "4. Vie après la sauvegarde (ce qui sera perdu)"
admin
for i in 1 2 3; do
  api /users -H 'content-type: application/json' -d "{\"username\":\"apres$i\",\"password\":\"$(gen 20)\",\"role\":\"viewer\"}" >/dev/null
done
api /bases -H 'content-type: application/json' -d '{"mountpoint":"EXAP","lat":46.1,"lon":2.2}' >/dev/null
sleep 25
QC_APRES=$(sql -c "SELECT count(*) FROM stream_qc") ; QC_APRES=$((QC_APRES - LIGNES_QC))
ok "ajoutés après la sauvegarde : 3 comptes, 1 base, $QC_APRES fenêtres de contrôle qualité"

titre "5. Sinistre : seul ce que la documentation dit de copier hors de la machine est gardé"
t=$(maintenant)
mkdir -p "$HORS/data/updates"
cp -a "$A/backups" "$HORS/backups"; cp -a "$A/.env" "$HORS/.env"; cp -a "$A/data/tls" "$HORS/data/tls"
if [ -f "$A/data/updates/signing.key" ]; then
  cp -a "$A/data/updates/signing.key" "$HORS/data/updates/signing.key"
else
  note "data/updates/signing.key n'existe pas encore (aucune version de Station publiée) : rien à copier"
fi
duree "copie hors de la machine (backups/, .env, data/tls/, signing.key)" "$(depuis "$t")"
dc down -v --remove-orphans > "$R/destruction.log" 2>&1
rm -rf "$A"
[ -z "$(docker volume ls -q --filter "name=^${P}_")" ] || { echo "des volumes ont survécu au sinistre" >&2; exit 2; }
ok "machine A détruite : conteneurs, volumes, dossier d'installation"

# =================================================================================================
titre "6. Machine neuve (machine B), en suivant docs/exploitation.md § Sauvegardes et deploy/restore.sh"
T0=$(maintenant)
EXERCICE=${T0%.*}
t=$(maintenant)
poser_depot "$B"; M="$B"
manque "obtenir le dépôt sur la machine neuve (git clone, à la même version que la sauvegarde)"
cp -a "$HORS/.env" "$B/.env"; mkdir -p "$B/data"; cp -a "$HORS/backups" "$B/backups"; cp -a "$HORS/data/tls" "$B/data/tls"
gzip -t "$B/$SAUV"
rapport "$B" --attendu "$SHA_COPIE" >/dev/null
garde_locale
preparer_dossiers
[ ! -f "$HORS/data/updates/signing.key" ] || cp -a "$HORS/data/updates/signing.key" "$B/data/updates/signing.key"
manque "créer les dossiers data/ avec leur propriétaire (10001) : fait par deploy/install.sh, que la page Sauvegardes ne cite pas ; une copie qui perd le propriétaire de data/tls empêche l'HTTPS des Stations"
duree "B : dépôt et fichiers remis en place" "$(depuis "$t")"
t=$(maintenant)
# shellcheck disable=SC2086
dc up -d --no-build $SERVICES > "$R/demarrage-b.log" 2>&1 || { tail -n 20 "$R/demarrage-b.log" >&2; exit 2; }
manque "démarrer la pile avant restore.sh (docker compose up -d, ou deploy/install.sh) : restore.sh exige une base déjà en marche et ne le dit pas"
attendre_sante 120 || { dc logs --tail 30 backoffice >&2; echo "le hub neuf ne répond pas" >&2; exit 2; }
duree "B : démarrage de la pile vide jusqu'à /health" "$(depuis "$t")"
# Pendant restore.sh, /health est interrogé 5 fois par seconde : on compte le temps sans réponse.
( while :; do
    if curl -fsS -m 1 "http://127.0.0.1:$PORT_H/health" >/dev/null 2>&1; then echo 1; else echo 0; fi
    sleep 0.2
  done ) > "$R/sante-pendant-restore.txt" 2>/dev/null &
SONDE=$!
t=$(maintenant)
restaurer "$SAUV" || { kill "$SONDE" 2>/dev/null; cat "$R/restore-$(basename "$SAUV").log" >&2; echo "restore.sh a échoué sur la bonne sauvegarde" >&2; exit 2; }
DUREE_RESTORE=$(depuis "$t")
kill "$SONDE" 2>/dev/null; wait "$SONDE" 2>/dev/null || true
duree "B : deploy/restore.sh" "$DUREE_RESTORE"
duree "B : dont hub injoignable (/health sans réponse)" "$(awk -v d="$DUREE_RESTORE" '{ n++; if ($1 == 0) z++ } END { printf "%.1f", n ? d * z / n : 0 }' "$R/sante-pendant-restore.txt")"
tail -n 2 "$R/restore-$(basename "$SAUV").log" | sed 's/^/  restore.sh : /'
t=$(maintenant)
attendre_sante 120 || { echo "le hub restauré ne répond pas" >&2; exit 2; }
duree "B : retour de /health après restore.sh" "$(depuis "$t")"
SANTE=$(depuis "$T0")
empreinte hub > "$R/empreinte-restauree.tsv"
t=$(maintenant)
for _ in $(seq 1 120); do admin && break; sleep 0.5; done
[ -n "$JETON" ] || echo "  (le compte admin ne se connecte pas)"
duree "B : première connexion de l'administrateur" "$(depuis "$t")"
t=$(maintenant); S1="000 -"
for _ in $(seq 1 240); do S1=$(station_api 1); [ "${S1% *}" = 200 ] && break; sleep 0.5; done
duree "B : premier appel réussi d'une Station (API HTTPS)" "$(depuis "$t")"
t=$(maintenant); o=0
for _ in $(seq 1 40); do
  o=$(rover EX01 "$(cut -f2 "$SEC/station-1.base")" "$(cut -f3 "$SEC/station-1.base")" 3); [ "$o" -gt 0 ] && break
done
duree "B : premier rover servi (Station revenue seule)" "$(depuis "$t")"
TOTAL=$(depuis "$T0")
RECEPTION=()
if [ "$o" -gt 0 ]; then
  RECEPTION=(--mobile "$TOTAL")
  duree "TOTAL machine neuve → premier rover servi (images déjà construites)" "$TOTAL"
else
  note "aucune correction constatée lors de la première série de mesures"
fi

titre "7. Vérifications"
# C1 : la sauvegarde rechargée à part est-elle fidèle à la référence ?
sql -d postgres -c "CREATE DATABASE exo_verif OWNER hub"
gunzip -c "$B/$SAUV" | dc exec -T db psql -U hub -d exo_verif -q -v ON_ERROR_STOP=1 >/dev/null
empreinte exo_verif > "$R/empreinte-sauvegarde.tsv"
# Sessions de rover qui avaient une heure de dernière position dans la sauvegarde (C2).
positions=$(BASE_SQL=exo_verif sql -c "SELECT coalesce(string_agg(session_id::text, ','), '') FROM rover_derniere_position")
sql -d postgres -c "DROP DATABASE exo_verif"
d=$(differences "$R/empreinte-reference.tsv" "$R/empreinte-sauvegarde.tsv")
if [ -z "$d" ]; then critere C1 oui "sauvegarde fidèle : $(wc -l < "$R/empreinte-reference.tsv") tables, 0 différente"
else critere C1 non "tables différentes dans la sauvegarde : $(echo "$d" | tr '\n' ';')"; fi
# C2 : la base restaurée, hub relancé. Toute table différente est nommée.
d=$(differences "$R/empreinte-reference.tsv" "$R/empreinte-restauree.tsv")
echo "$d" > "$R/tables-differentes-apres-restauration.txt"
# rover_derniere_position : le hub efface l'heure d'une session quand il la ferme (un rover relié au moment
# de la sauvegarde ne l'est plus sur la machine neuve), et au démarrage pour les sessions déjà fermées.
# Admise seulement si chaque heure disparue est celle d'une session toujours là et fermée.
ouvertes=0
if [ -n "$positions" ]; then
  ouvertes=$(sql -c "SELECT count(*) FROM unnest(ARRAY[$positions]::bigint[]) p(id)
    LEFT JOIN sessions s ON s.id = p.id LEFT JOIN rover_derniere_position r ON r.session_id = p.id
    WHERE r.session_id IS NULL AND (s.id IS NULL OR s.ended_at IS NULL)")
fi
admises=''
[ "$ouvertes" != 0 ] || admises='rover_derniere_position|'
# traffic_minutes, traffic_heures, vigie_reception_* : cumuls remplis avec chaque relevé de trafic et chaque
# réception (migrations 0186 et 0197).
# watch_hour : cache dérivé des heures de surveillance (migration 0203), refait par le hub relancé.
inattendues=$(echo "$d" | grep -vE '^('"$admises"'watch_hour|hub_instance|sessions|rover_sessions|user_sessions|login_seen|station_state|station_generations|station_events|base_watch|stream_qc|traffic|traffic_minutes|traffic_heures|vigie_reception_jour|vigie_reception_incident|alerts|host_state|gga_points|bases|moderation_log|error_reports|settings) ' || true)
if [ -z "$inattendues" ]; then
  critere C2 oui "base restaurée ; tables qui diffèrent de la référence (hub_instance changée exprès, les autres réécrites par le hub relancé) : $(echo "$d" | tr '\n' ';')"
else
  critere C2 non "tables différentes non prévues : $(echo "$inattendues" | tr '\n' ';') (toutes : $(echo "$d" | tr '\n' ';'))"
fi
# Une réponse /health ne suffit pas. Les deux comparaisons de tables doivent réussir.
if [ "${#ECHECS[@]}" -eq 0 ]; then
  rapport "$B" --attendu "$SHA_COPIE" --sante "$SANTE" "${RECEPTION[@]}" >/dev/null
fi
# C3 : comptes.
bons=0; essayes=0
if [ -n "$(connexion admin "$(cat "$SEC/admin")")" ]; then bons=1; fi; essayes=1
while IFS=$'\t' read -r u pw; do
  essayes=$((essayes + 1)); [ -n "$(connexion "$u" "$pw")" ] && bons=$((bons + 1))
done < <(shuf -n 20 "$SEC/comptes.tsv")
if [ "$bons" = "$essayes" ]; then critere C3 oui "$bons comptes sur $essayes se connectent avec leur mot de passe d'avant"
else critere C3 non "$bons comptes sur $essayes seulement se connectent"; fi
# C4 : Stations, sans rien changer chez elles.
bonnes=0
for i in $(seq 1 "$STATIONS"); do
  s=$(station_api "$i"); mp=$(cut -f1 "$SEC/station-$i.base")
  o=0; for _ in $(seq 1 30); do o=$(rover "$mp" "$(cut -f2 "$SEC/station-$i.base")" "$(cut -f3 "$SEC/station-$i.base")" 3); [ "$o" -gt 0 ] && break; done
  if [ "${s% *}" = 200 ] && [ "${s#* }" != "$INSTANCE_AVANT" ] && [ "${#s}" -ge 34 ] && [ "$o" -gt 0 ]; then
    bonnes=$((bonnes + 1))
  else
    note "Station $i ($mp) : API ${s% *}, identifiant du hub $([ "${s#* }" = "$INSTANCE_AVANT" ] && echo inchangé || echo changé), flux $o octets"
  fi
done
if [ "$bonnes" = "$STATIONS" ]; then critere C4 oui "$bonnes Stations sur $STATIONS : API 200 avec un nouvel identifiant de hub, flux de nouveau servi, sans geste"
else critere C4 non "$bonnes Stations sur $STATIONS seulement sont revenues seules"; fi
# C5 : rover.
o=$(rover EX01 "$(cut -f2 "$SEC/station-1.base")" "$(cut -f3 "$SEC/station-1.base")" 5)
if [ "$o" -gt 0 ]; then critere C5 oui "un rover reçoit $o octets en 5 s de EX01"; else critere C5 non "aucun octet reçu par le rover"; fi
# Ce qui est perdu.
admin || true
for i in 1 2 3; do [ "$(sql -c "SELECT count(*) FROM users WHERE username = 'apres$i'")" = 0 ] && perte "compte apres$i (créé après la sauvegarde)"; done
[ "$(sql -c "SELECT count(*) FROM bases WHERE mountpoint = 'EXAP'")" = 0 ] && perte "base EXAP (créée après la sauvegarde) : sa Station devrait être redéclarée"
perte "$QC_APRES fenêtres de contrôle qualité et tout l'historique écrit entre la sauvegarde et le sinistre"
perte "fichiers hors base que la sauvegarde quotidienne ne contient pas : data/archive/ (archive RTCM), data/records/, data/wireguard/, data/decipede/, data/updates/ (versions publiées), certificats du frontal"

titre "8. Cas pénibles"
# C9 : disque plein pendant la sauvegarde (dossier backups/ trop petit, sauvegarde précédente dedans).
octets=$(stat -c %s "$B/$SAUV"); prec=$(sha256sum "$B/$SAUV" | cut -d' ' -f1)
docker volume create --driver local --opt type=tmpfs --opt device=tmpfs --opt "o=size=$((octets * 3 / 2))" "$P-petit" >/dev/null
# « config --images backup » rendrait aussi l'image de la base, dont la sauvegarde dépend.
IMG_COPIE=$(dc config --format json | json "d['services']['backup']['image']")
# Le conteneur garde le tmpfs monté après la sortie de hub-backup, jusqu'aux vérifications.
docker run -d --name "$P-plein" --network "${P}_default" -e "PGPASSWORD=$(envget DB_PASSWORD)" -e TZ=Europe/Paris \
  -v "$P-petit:/backups" -v "$B/backups:/src:ro" -v "$B/deploy/backup.sh:/usr/local/bin/hub-backup:ro" "$IMG_COPIE" \
  sleep infinity >/dev/null
docker exec "$P-plein" cp "/src/$(basename "$SAUV")" /backups/hub-20200101-0230.sql.gz
rc=0
timeout 600 docker exec "$P-plein" /bin/sh /usr/local/bin/hub-backup maintenant > "$R/backup-disque-plein.log" 2>&1 || rc=$?
temoin=non; docker exec "$P-plein" test -f /backups/.copie-en-echec && temoin=oui
fichiers=$(docker exec "$P-plein" ls -A -I .copie-en-echec /backups) || fichiers=illisibles
apres=$(docker exec "$P-plein" sha256sum /backups/hub-20200101-0230.sql.gz | cut -d' ' -f1) || apres=
if [ "$rc" = 1 ] && grep -q ALERTE "$R/backup-disque-plein.log" && [ "$temoin" = oui ] && [ "$fichiers" = "hub-20200101-0230.sql.gz" ] && [ "$apres" = "$prec" ]; then
  critere C9 oui "disque plein : ALERTE écrite, témoin d'échec posé, aucun fichier partiel, sauvegarde précédente intacte"
else
  critere C9 non "disque plein : retour $rc, ALERTE $(grep -q ALERTE "$R/backup-disque-plein.log" && echo oui || echo non), témoin $temoin, fichiers « $fichiers », précédente $([ "$apres" = "$prec" ] && echo intacte || echo changée)"
fi
docker rm -f -v "$P-plein" >/dev/null; docker volume rm "$P-petit" >/dev/null

# C6 : sauvegardes abîmées, base au repos pour comparer les sommes.
bon="$B/$SAUV"; moitie=$((octets / 2))
head -c "$moitie" "$bon" > "$B/backups/abimee-coupee.sql.gz"
cp "$bon" "$B/backups/abimee-octets.sql.gz"
head -c 4096 /dev/urandom | dd of="$B/backups/abimee-octets.sql.gz" bs=1 seek="$moitie" conv=notrunc status=none
gunzip -c "$bon" | head -n -20 | gzip -1 > "$B/backups/abimee-sans-fin.sql.gz"
: > "$B/backups/abimee-vide.sql.gz"
dc stop backoffice qc >/dev/null 2>&1
empreinte hub > "$R/empreinte-avant-abimees.tsv"
refus=0
for f in coupee octets sans-fin vide; do
  if restaurer "backups/abimee-$f.sql.gz"; then note "abimee-$f : restore.sh a rendu 0"
  else refus=$((refus + 1)); note "abimee-$f refusée : $(tail -n 1 "$R/restore-abimee-$f.sql.gz.log")"; fi
done
empreinte hub > "$R/empreinte-apres-abimees.tsv"
d=$(differences "$R/empreinte-avant-abimees.tsv" "$R/empreinte-apres-abimees.tsv")
if [ "$refus" = 4 ] && [ -z "$d" ]; then critere C6 oui "4 sauvegardes abîmées sur 4 refusées, base inchangée (0 table différente)"
else critere C6 non "$refus refus sur 4 ; tables changées : $(echo "$d" | tr '\n' ';')"; fi

# C7 : gzip valide, fin de pg_dump présente, une instruction fausse au milieu.
gunzip -c "$bon" | awk '/^COPY public\.users / && !fait { print "CECI N EST PAS DU SQL;"; fait = 1 } { print }' | gzip -1 > "$B/backups/sql-faux.sql.gz"
rc=0; restaurer backups/sql-faux.sql.gz || rc=$?
dc stop backoffice qc >/dev/null 2>&1
empreinte hub > "$R/empreinte-apres-sql-faux.tsv"
d=$(differences "$R/empreinte-avant-abimees.tsv" "$R/empreinte-apres-sql-faux.tsv")
if [ "$rc" != 0 ] && [ -z "$d" ]; then
  critere C7 oui "SQL faux : restore.sh sort en erreur (code $rc) et la base est inchangée (0 table différente)"
  dc start backoffice qc >/dev/null 2>&1
  attendre_sante 120 || { echo "le hub ne revient pas après les sauvegardes refusées" >&2; exit 2; }
else
  critere C7 non "SQL faux : restore.sh sort avec le code $rc et laisse une base à moitié restaurée : $(echo "$d" | wc -l) tables changées, dont users ($(sql -c "SELECT count(*) FROM users") comptes au lieu de $((COMPTES + 1))) ; le hub est relancé dessus"
  # Base abîmée : retour par la copie « avant restauration » que restore.sh vient de faire, pour
  # pouvoir continuer l'exercice.
  AVANT=$(cd "$B" && ls -t backups/hub-avant-restauration-*.sql.gz | head -n 1)
  t=$(maintenant)
  if restaurer "$AVANT" && attendre_sante 120 && admin; then
    duree "retour arrière avec la copie « avant restauration » après l'échec" "$(depuis "$t")"
    ok "retour arrière réussi avec $AVANT : l'administrateur se reconnecte"
  else
    note "le retour arrière avec $AVANT a échoué (voir $R/restore-$(basename "$AVANT").log)"
  fi
fi

# C8 : sauvegarde d'une version plus ancienne (schéma arrêté 10 migrations avant la dernière).
mapfile -t MIG < <(find "$B/crates/hub/migrations" -name '[0-9]*.sql' | sort)
DERNIERE=$((10#$(basename "${MIG[-1]}" | cut -d_ -f1)))
ANCIENNE=$((10#$(basename "${MIG[$(( ${#MIG[@]} - 11 ))]}" | cut -d_ -f1)))
sql -d postgres -c "CREATE DATABASE exo_ancien OWNER hub"
BASE_SQL=exo_ancien sql -c "CREATE TABLE _sqlx_migrations (version BIGINT PRIMARY KEY, description TEXT NOT NULL,
  installed_on TIMESTAMPTZ NOT NULL DEFAULT now(), success BOOLEAN NOT NULL, checksum BYTEA NOT NULL, execution_time BIGINT NOT NULL)"
for f in "${MIG[@]}"; do
  v=$((10#$(basename "$f" | cut -d_ -f1))); [ "$v" -le "$ANCIENNE" ] || continue
  dc exec -T db psql -U hub -d exo_ancien -q -v ON_ERROR_STOP=1 -1 -f - < "$f" >/dev/null
  desc=$(basename "$f" .sql | cut -d_ -f2- | tr _ ' ')
  BASE_SQL=exo_ancien sql -c "INSERT INTO _sqlx_migrations (version, description, success, checksum, execution_time)
    VALUES ($v, '$desc', true, decode('$(sha384sum "$f" | cut -d' ' -f1)', 'hex'), 1)"
done
u=$(head -n 1 "$SEC/comptes.tsv" | cut -f1); pw=$(head -n 1 "$SEC/comptes.tsv" | cut -f2)
h=$(sql -c "SELECT password_hash FROM users WHERE username = '$u'")
BASE_SQL=exo_ancien sql -v h="$h" -v u="$u" <<'SQL'
INSERT INTO users (username, password_hash, role) VALUES (:'u', :'h', 'admin');
INSERT INTO bases (mountpoint, origin, lat, lon) VALUES ('ANC1', 'local', 45.0, 3.0);
SQL
dc exec -T db pg_dump -U hub -d exo_ancien --no-owner | gzip -1 > "$B/backups/hub-version-$ANCIENNE.sql.gz"
sql -d postgres -c "DROP DATABASE exo_ancien"
t=$(maintenant); rc=0; restaurer "backups/hub-version-$ANCIENNE.sql.gz" || rc=$?
sante=non; attendre_sante 180 && sante=oui
duree "restauration d'une sauvegarde plus ancienne (migration $ANCIENNE → $DERNIERE comprise)" "$(depuis "$t")"
version=$(sql -c "SELECT COALESCE(max(version), 0) FROM _sqlx_migrations WHERE success" 2>/dev/null || echo "?")
entre=non; for _ in $(seq 1 20); do [ -n "$(connexion "$u" "$pw")" ] && { entre=oui; break; }; sleep 0.5; done
if [ "$rc" = 0 ] && [ "$sante" = oui ] && [ "$version" = "$DERNIERE" ] && [ "$entre" = oui ]; then
  critere C8 oui "sauvegarde en version $ANCIENNE : le hub monte seul le schéma en version $DERNIERE, /health répond, le compte se connecte"
else
  critere C8 non "sauvegarde en version $ANCIENNE : restore.sh $rc, /health $sante, schéma en version $version (attendu $DERNIERE), connexion $entre"
fi

# Contrôle en plus (hors critères gelés) : la copie « avant restauration » faite par restore.sh
# ramène bien la base d'avant, avec tous ses comptes.
AVANT=$(cd "$B" && ls -t backups/hub-avant-restauration-*.sql.gz | head -n 1)
t=$(maintenant)
if restaurer "$AVANT" && attendre_sante 120 && admin && [ "$(sql -c "SELECT count(*) FROM users")" = "$((COMPTES + 1))" ]; then
  duree "retour arrière avec la copie « avant restauration »" "$(depuis "$t")"
  ok "retour arrière : $AVANT ramène la base d'avant ($((COMPTES + 1)) comptes, l'administrateur se connecte)"
else
  note "retour arrière avec $AVANT : base d'avant NON retrouvée (voir $R/restore-$(basename "$AVANT").log)"
  ECHECS+=("retour-arriere")
fi

# =================================================================================================
titre "Résultat"
{
  echo "# Exercice de restauration du $(date -u +%Y-%m-%dT%H:%MZ)"
  echo
  echo "- Commit : $(git -C "$ROOT" rev-parse --short HEAD) ; machine : $(nproc) cœurs, $(awk '/MemTotal/ { printf "%.0f Go", $2 / 1048576 }' /proc/meminfo) ; Docker $(docker version --format '{{.Server.Version}}')"
  echo "- Hub essayé : $HUB_ESSAYE"
  echo "- Données : $COMPTES comptes, $BASES bases, $JOURS jours d'historique, $STATIONS Stations simulées"
  echo "- Base : $TAILLE_BASE ; sauvegarde : $TAILLE_SAUV"
  [ ! -f "$R/ecarts-machine.txt" ] || sed 's/^/- Écart dû à la machine : /' "$R/ecarts-machine.txt"
  echo; echo "## Durées"; echo; echo "| Étape | Secondes |"; echo "| --- | ---: |"
  awk -F'\t' '{ printf "| %s | %s |\n", $1, $2 }' "$R/durees.tsv"
  echo; echo "## Critères"; echo; echo "| Critère | Tenu | Constat |"; echo "| --- | --- | --- |"
  sort "$R/criteres.tsv" | awk -F'\t' '{ printf "| %s | %s | %s |\n", $1, $2, $3 }'
  echo; echo "## Perdu entre la sauvegarde et le sinistre"; echo; sed 's/^/- /' "$R/pertes.txt"
  echo; echo "## Gestes nécessaires que la documentation ne donnait pas"; echo; sed 's/^/- /' "$R/manques-doc.txt"
} > "$R/resultat.md"
cat "$R/resultat.md"
if [ "${#ECHECS[@]}" -gt 0 ]; then
  echo; echo "CRITÈRES MANQUÉS : ${ECHECS[*]}"; exit 1
fi
echo; echo "Tous les critères sont tenus."
