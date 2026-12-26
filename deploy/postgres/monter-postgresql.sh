#!/usr/bin/env bash
# Montée de version majeure de PostgreSQL pour la base du hub (volume du service db), par copie
# logique : pg_dump de l'ancienne version, pg_restore dans la nouvelle.
#
# JAMAIS lancé automatiquement (ni install.sh, ni update.sh, ni le back-office) : à lancer à la
# main, dans le dossier du hub, en répondant « oui ». Procédure : docs/exploitation/montee-postgresql.md
#
#   ./deploy/postgres/monter-postgresql.sh                  monter vers la version de docker-compose.yml
#   ./deploy/postgres/monter-postgresql.sh --retour VOLUME  remettre la copie physique VOLUME (retour arrière)
#   option --volume NOM : volume de la base, si le conteneur db n'existe plus
#   option --sans-redemarrer : ne pas relancer le hub à la fin (pour remettre d'abord l'ancien code
#     après un retour arrière, ou contrôler la base avant que le hub y écrive)
#
# Ordre : hub arrêté ; copie physique complète du volume (volume Docker <volume>-pgXX-<date>,
# comparée fichier par fichier) ; copie logique vérifiée dans backups/ ; nouvelle base construite
# et contrôlée dans un volume à part ; échange seulement ensuite. Le fichier PG_VERSION est retiré
# en premier et remis en dernier : un échange interrompu laisse un volume que la garde du service
# db refuse (deploy/postgres/garde-version.sh), jamais une base vide réinitialisée.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
# Maintenance déclarée au banc d'endurance (deploy/maintenance.sh) : le hub arrêté pendant la
# montée n'est pas un défaut logiciel.
. deploy/maintenance.sh

MODE=monter
REDEMARRER=1
VOL=""
SOURCE=""
while [ $# -gt 0 ]; do
  case "$1" in
    --retour) MODE=retour; SOURCE="${2:?--retour demande le nom du volume de sauvegarde}"; shift 2 ;;
    --volume) VOL="${2:?--volume demande un nom}"; shift 2 ;;
    --sans-redemarrer) REDEMARRER=0; shift ;;
    -h|--help) sed -n '2,18p' "${BASH_SOURCE[0]}"; exit 0 ;;
    *) echo "option inconnue : $1" >&2; exit 2 ;;
  esac
done

DATE=$(date +%Y%m%d-%H%M%S)
ETIQ="io.rtkc.pg-montee=$DATE"
SOCK="rtkc-pg-montee-socket-$DATE"
ETAPE="vérifications"
HUB_ARRETE=0
ECHANGE=0
ok() { echo "  ✓ $*"; }
die() { echo "ARRÊT : $*" >&2; exit 1; }

[ -f docker-compose.yml ] && [ -f .env ] || die "lancer depuis le dossier du hub (docker-compose.yml et .env)"
command -v docker >/dev/null || die "docker absent"

# Une seule opération à la fois, avec deploy/update.sh (même verrou).
mkdir -p backups
chmod 700 backups
if command -v flock >/dev/null 2>&1; then
  exec 9<> backups/.maj.verrou
  flock -w 5 9 || die "une mise à jour ou une autre opération est en cours"
fi

IMG=$(docker compose config --images db) || die "configuration Compose illisible"
[ -n "$IMG" ] || die "image du service db introuvable"
docker image inspect "$IMG" >/dev/null 2>&1 || docker pull -q "$IMG" >/dev/null || die "image $IMG introuvable"
CIBLE=$(docker run --rm --network none --entrypoint printenv "$IMG" PG_MAJOR) || die "PG_MAJOR absent de $IMG"

if [ -z "$VOL" ]; then
  cid=$(docker compose ps -aq db | head -n 1)
  if [ -n "$cid" ]; then
    VOL=$(docker inspect -f '{{range .Mounts}}{{if eq .Destination "/var/lib/postgresql/data"}}{{.Name}}{{end}}{{end}}' "$cid")
  else
    VOL="$(docker compose config | sed -n 's/^name: //p' | head -n 1)_db-data"
  fi
fi
{ [ -n "$VOL" ] && docker volume inspect "$VOL" >/dev/null 2>&1; } \
  || die "volume de la base introuvable (${VOL:-?}) ; préciser --volume NOM (docker volume ls)"

# Outils (cat, du, df, cp, diff) pris dans l'image cible, sans réseau.
outil() { docker run --rm --network none --label "$ETIQ" --entrypoint "$1" "${@:2}"; }
version_de() { outil cat -v "$1":/v:ro "$IMG" /v/PG_VERSION 2>/dev/null || true; }
taille_ko() { outil du -v "$1":/v:ro "$IMG" -sk /v | awk '{print $1}'; }

nettoyer() {
  local code=$?
  maintenance_fin "$code"
  docker ps -aq --filter "label=$ETIQ" | xargs -r docker rm -f -v >/dev/null 2>&1 || true
  docker volume rm "$SOCK" >/dev/null 2>&1 || true
  if [ "$code" -ne 0 ]; then
    echo >&2
    echo "ÉCHEC pendant : $ETAPE (code $code)." >&2
    [ -n "${SAUV:-}" ] && echo "Copie physique de l'ancienne base : volume $SAUV (gardée)." >&2
    [ -n "${DUMP:-}" ] && [ -s "${DUMP:-/}" ] && echo "Copie logique : $DUMP (gardée)." >&2
    if [ "$ECHANGE" = 1 ]; then
      echo "L'échange du volume $VOL a été interrompu : le service db refusera de démarrer." >&2
      echo "Remettre l'ancienne base : ./deploy/postgres/monter-postgresql.sh --retour ${SAUV:-${SOURCE:-<volume>}}" >&2
    elif [ "$HUB_ARRETE" = 1 ]; then
      echo "Le volume $VOL n'a pas été échangé. Le hub reste arrêté." >&2
      [ "$MODE" = monter ] && echo "Pour repartir sur l'ancienne version : HUB_POSTGRES_IMAGE=postgres:${ANCIEN:-?} dans .env, puis docker compose up -d" >&2
    fi
  fi
}
trap nettoyer EXIT

# Échange : le contenu du volume $1 est remplacé par celui du volume $2 (lu seulement).
# PG_VERSION part en premier et revient en dernier ; l'ancien contenu reste dans un sous-dossier
# tant que la copie n'est pas vérifiée.
echanger() {
  local cible=$1 source=$2 garde="ancien-$DATE"
  ECHANGE=1
  docker run --rm --network none --label "$ETIQ" -v "$cible":/v -v "$source":/n:ro \
    -e GARDE="$garde" --entrypoint sh "$IMG" -euc '
      cd /v
      mkdir "$GARDE"
      [ ! -e PG_VERSION ] || mv PG_VERSION "$GARDE"/
      for f in * .[!.]* ..?*; do
        [ -e "$f" ] || [ -L "$f" ] || continue
        [ "$f" = "$GARDE" ] || mv "$f" "$GARDE"/
      done
      cd /n
      for f in * .[!.]* ..?*; do
        [ -e "$f" ] || [ -L "$f" ] || continue
        [ "$f" = PG_VERSION ] || cp -a "$f" /v/
      done
      diff -r --no-dereference -x "$GARDE" -x PG_VERSION /n /v >/dev/null
      cp -a /n/PG_VERSION /v/PG_VERSION
      diff -r --no-dereference -x "$GARDE" /n /v >/dev/null
      rm -rf "/v/$GARDE"'
  ECHANGE=0
}

# Copie physique d'un volume arrêté dans un nouveau volume, comparée fichier par fichier.
copier_volume() {
  local de=$1 vers=$2
  docker volume create --label "io.rtkc.pg-sauvegarde=$DATE" "$vers" >/dev/null
  docker run --rm --network none --label "$ETIQ" -v "$de":/a:ro -v "$vers":/b --entrypoint sh "$IMG" \
    -euc 'cp -a /a/. /b/ && diff -r --no-dereference /a /b >/dev/null'
}

# Serveur PostgreSQL provisoire, sans réseau, joignable seulement par le socket partagé.
SRV=""
demarrer() {  # $1 image, $2 volume, $3 nom, puis variables d'environnement
  local image=$1 volume=$2 nom=$3; shift 3
  local env=()
  for e in "$@"; do env+=(-e "$e"); done
  docker volume create "$SOCK" >/dev/null
  SRV=$(docker run -d --network none --label "$ETIQ" --name "$nom" \
    -v "$volume":/var/lib/postgresql/data -v "$SOCK":/var/run/postgresql \
    -e PGDATA=/var/lib/postgresql/data "${env[@]}" "$image" postgres -c listen_addresses='')
  local _
  for _ in $(seq 1 180); do
    # Pendant une création de base, l'image lance un serveur provisoire puis le relance :
    # on attend la fin de la création avant de se fier à pg_isready.
    if { [ -z "${ATTENDRE_INIT:-}" ] || docker logs "$SRV" 2>&1 | grep -q 'init process complete'; } \
       && docker exec "$SRV" pg_isready -q -h /var/run/postgresql -U hub -d postgres; then
      return 0
    fi
    docker inspect -f '{{.State.Running}}' "$SRV" | grep -q true || { docker logs "$SRV" 2>&1 | tail -n 20 >&2; die "PostgreSQL provisoire arrêté"; }
    sleep 1
  done
  docker logs "$SRV" 2>&1 | tail -n 20 >&2
  die "PostgreSQL provisoire pas prêt après 3 minutes"
}
arreter() {
  docker stop -t 120 "$SRV" >/dev/null
  [ "$(docker inspect -f '{{.State.ExitCode}}' "$SRV")" = 0 ] || die "arrêt non propre du PostgreSQL provisoire"
  docker logs "$SRV" 2>&1 | tail -n 5 | grep -q 'database system is shut down' || die "arrêt non confirmé"
  docker rm -v "$SRV" >/dev/null
  docker volume rm "$SOCK" >/dev/null
  SRV=""
}
psql_srv() { docker exec -i "$SRV" psql -h /var/run/postgresql -U hub -XAqt -v ON_ERROR_STOP=1 "$@"; }
# Inventaire comparé avant et après : fuseau horaire du serveur, encodage, nombre de lignes de
# chaque table, séquences.
INVENTAIRE="
SELECT 'fuseau ' || current_setting('TimeZone')
UNION ALL
SELECT 'base ' || pg_encoding_to_char(encoding) || ' ' || datcollate || ' ' || datctype FROM pg_database WHERE datname = 'hub'
UNION ALL
SELECT 'reglages_roles ' || count(*) FROM pg_db_role_setting WHERE setdatabase = 0
UNION ALL
SELECT * FROM (SELECT 'table ' || n.nspname || '.' || c.relname || ' ' ||
  (xpath('/row/n/text()', query_to_xml(format('SELECT count(*) AS n FROM %I.%I', n.nspname, c.relname), false, true, '')))[1]::text
  FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
  WHERE c.relkind IN ('r', 'p') AND n.nspname NOT IN ('pg_catalog', 'information_schema') AND n.nspname NOT LIKE 'pg_toast%'
  ORDER BY 1) t
UNION ALL
SELECT * FROM (SELECT 'sequence ' || schemaname || '.' || sequencename || ' ' || coalesce(last_value::text, '-')
  FROM pg_sequences ORDER BY 1) s;"

if [ "$MODE" = retour ]; then
  docker volume inspect "$SOURCE" >/dev/null 2>&1 || die "volume de sauvegarde $SOURCE introuvable"
  [ "$SOURCE" != "$VOL" ] || die "le volume de sauvegarde est le volume de la base"
  ANCIEN=$(version_de "$SOURCE")
  ACTUEL=$(version_de "$VOL")
  case "$ANCIEN" in ''|*[!0-9]*) die "$SOURCE ne contient pas de base PostgreSQL (PG_VERSION)" ;; esac
  cat <<EOF
Retour arrière de la base du hub :
  - volume de la base : $VOL (PostgreSQL ${ACTUEL:-?}), copié d'abord dans $VOL-pg${ACTUEL:-x}-avant-retour-$DATE
  - remis à la place : copie $SOURCE (PostgreSQL $ANCIEN)
  - .env : HUB_POSTGRES_IMAGE=postgres:$ANCIEN
  Les données écrites depuis la montée restent dans la copie « avant-retour », pas dans la base.
EOF
  if [ "$REDEMARRER" = 1 ]; then
    cat <<EOF
  ATTENTION : le hub sera relancé avec le code présent dans ce dossier. S'il est plus récent que
  la base remise, il la migrera aussitôt, et un code plus ancien ne pourra plus la lire.
  Pour remettre aussi l'ancien code : relancer avec --sans-redemarrer, changer de version, puis
  docker compose up -d.
EOF
  else
    echo "  Le hub ne sera pas relancé (--sans-redemarrer)."
  fi
  read -r -p "Écrire « oui » pour continuer : " rep
  [ "$rep" = oui ] || die "abandon, rien n'a été changé"
  docker image inspect "postgres:$ANCIEN" >/dev/null 2>&1 || docker pull -q "postgres:$ANCIEN" >/dev/null
  maintenance_debut "retour arrière PostgreSQL (monter-postgresql.sh --retour)"
  ETAPE="arrêt du hub"; HUB_ARRETE=1
  docker compose stop
  ETAPE="copie de la base actuelle"
  copier_volume "$VOL" "$VOL-pg${ACTUEL:-x}-avant-retour-$DATE"; ok "copie $VOL-pg${ACTUEL:-x}-avant-retour-$DATE"
  ETAPE="échange du volume"
  echanger "$VOL" "$SOURCE"; ok "volume $VOL remis en PostgreSQL $ANCIEN"
  ETAPE=".env"
  sed -i '/^HUB_POSTGRES_IMAGE=/d' .env
  echo "HUB_POSTGRES_IMAGE=postgres:$ANCIEN" >> .env
  if [ "$REDEMARRER" = 0 ]; then
    echo "Retour arrière terminé : la base est remise en PostgreSQL $ANCIEN (HUB_POSTGRES_IMAGE dans .env)."
    echo "Le hub n'a pas été relancé (--sans-redemarrer). Remettre la version voulue du code, puis : docker compose up -d"
    exit 0
  fi
  ETAPE="redémarrage du hub"
  docker compose up -d
  echo "Retour arrière terminé : la base tourne en PostgreSQL $ANCIEN (HUB_POSTGRES_IMAGE dans .env)."
  exit 0
fi

ANCIEN=$(version_de "$VOL")
case "$ANCIEN" in ''|*[!0-9]*) die "le volume $VOL ne contient pas de base PostgreSQL (PG_VERSION absent)" ;; esac
if [ "$ANCIEN" = "$CIBLE" ]; then
  echo "La base est déjà en PostgreSQL $CIBLE : rien à faire."
  grep -q '^HUB_POSTGRES_IMAGE=' .env && echo "(HUB_POSTGRES_IMAGE est réglé dans .env : le retirer pour suivre docker-compose.yml.)"
  exit 0
fi
[ "$ANCIEN" -lt "$CIBLE" ] || die "la base ($ANCIEN) est plus récente que l'image ($CIBLE)"
ANC_IMG="postgres:$ANCIEN"
docker image inspect "$ANC_IMG" >/dev/null 2>&1 || docker pull -q "$ANC_IMG" >/dev/null || die "image $ANC_IMG introuvable"

TAILLE=$(taille_ko "$VOL")
LIBRE=$(outil df -v "$VOL":/v:ro "$IMG" -Pk /v | awk 'NR == 2 {print $4}')
LIBRE_SAUV=$(df -Pk backups | awk 'NR == 2 {print $4}')
BESOIN=$((TAILLE * 4 + 262144))
SAUV="$VOL-pg$ANCIEN-$DATE"
NEUF="$VOL-pg$CIBLE-neuf-$DATE"
DUMP="backups/hub-pg$ANCIEN-avant-montee-$DATE.dump"
RELEVE="backups/hub-pg$ANCIEN-vers-pg$CIBLE-$DATE.releve.txt"
cat <<EOF
Montée de la base du hub : PostgreSQL $ANCIEN → PostgreSQL $CIBLE ($IMG)
  - volume de la base : $VOL ($((TAILLE / 1024)) Mio)
  - le hub entier est arrêté pendant l'opération (caster compris)
  - copie physique de l'ancienne base : volume $SAUV (gardée, sert au retour arrière)
  - copie logique : $DUMP (et les comptes dans un fichier .globals.sql à côté)
  - relevé de la comparaison : $RELEVE
  - place libre : $((LIBRE / 1024)) Mio pour Docker (besoin : $((BESOIN / 1024)) Mio), $((LIBRE_SAUV / 1024)) Mio dans backups/
EOF
[ "$LIBRE" -ge "$BESOIN" ] || die "place insuffisante pour Docker ; rien n'a été changé"
[ "$LIBRE_SAUV" -ge "$((TAILLE + 65536))" ] || die "place insuffisante dans backups/ ; rien n'a été changé"
read -r -p "Écrire « oui » pour continuer : " rep
[ "$rep" = oui ] || die "abandon, rien n'a été changé"

maintenance_debut "montée PostgreSQL (monter-postgresql.sh)"
ETAPE="arrêt du hub"; HUB_ARRETE=1
docker compose stop
ok "hub arrêté"

ETAPE="copie physique de l'ancienne base"
copier_volume "$VOL" "$SAUV"
ok "copie physique $SAUV identique au volume"

ETAPE="copie logique de l'ancienne base"
demarrer "$ANC_IMG" "$VOL" "rtkc-pg-ancien-$DATE"
INV_AVANT=$(psql_srv -d hub <<< "$INVENTAIRE")
HASH=$(psql_srv -d postgres <<< "SELECT rolpassword FROM pg_authid WHERE rolname = 'hub';")
# Fuseau horaire du serveur (écrit dans postgresql.conf à la création de la base) : la base neuve
# doit avoir le même. Le hub compte ses journées avec lui, et une base créée sans lui est en UTC.
FUSEAU=$(psql_srv -d postgres <<< "SHOW timezone;")
[[ "$FUSEAU" =~ ^[A-Za-z0-9_+/-]{1,64}$ ]] || die "fuseau horaire de l'ancienne base illisible"
[[ "$HASH" =~ ^(SCRAM-SHA-256\$[0-9]+:[A-Za-z0-9+/=]+\$[A-Za-z0-9+/=]+:[A-Za-z0-9+/=]+|md5[0-9a-f]{32})$ ]] \
  || die "mot de passe du compte hub illisible"
# Copie faite avec pg_dump de la NOUVELLE version (recommandé par PostgreSQL), par le socket.
(
  umask 077
  docker run --rm --network none --label "$ETIQ" -v "$SOCK":/var/run/postgresql "$IMG" \
    pg_dump -h /var/run/postgresql -U hub -d hub -Fc --create > "$DUMP.tmp"
  docker run --rm --network none --label "$ETIQ" -v "$SOCK":/var/run/postgresql "$IMG" \
    pg_dumpall -h /var/run/postgresql -U hub --globals-only > "$DUMP.globals.sql"
  docker run --rm -i --network none --label "$ETIQ" "$IMG" pg_restore -l < "$DUMP.tmp" > /dev/null
  mv "$DUMP.tmp" "$DUMP"
)
arreter
ok "copie logique $DUMP ($(du -h "$DUMP" | cut -f1)), $(grep -c '^table ' <<< "$INV_AVANT") tables inventoriées"

ETAPE="construction de la nouvelle base"
docker volume create --label "io.rtkc.pg-montee=$DATE" "$NEUF" >/dev/null
ATTENDRE_INIT=1 demarrer "$IMG" "$NEUF" "rtkc-pg-neuf-$DATE" \
  POSTGRES_USER=hub POSTGRES_DB=postgres "POSTGRES_PASSWORD=$(head -c 24 /dev/urandom | od -An -tx1 | tr -d ' \n')" \
  "TZ=$FUSEAU"
docker run --rm -i --network none --label "$ETIQ" -v "$SOCK":/var/run/postgresql "$IMG" \
  pg_restore -h /var/run/postgresql -U hub -d postgres --create --exit-on-error < "$DUMP"
printf "ALTER ROLE hub PASSWORD '%s';\n" "$HASH" | psql_srv -d postgres
psql_srv -d hub <<< "ANALYZE;"
INV_APRES=$(psql_srv -d hub <<< "$INVENTAIRE")
VERSION_NEUVE=$(psql_srv -d postgres <<< "SHOW server_version_num;")
arreter
NB_TABLES=$(grep -c '^table ' <<< "$INV_APRES" || true)
NB_LIGNES=$(awk '$1 == "table" { n += $NF } END { printf "%d", n }' <<< "$INV_APRES")
# Relevé gardé dans backups/ : la preuve de la comparaison (noms de tables et nombres de lignes,
# aucune donnée), avec les deux inventaires en cas de différence.
(
  umask 077
  {
    echo "Montée de la base du hub : PostgreSQL $ANCIEN → $CIBLE ($VERSION_NEUVE), $DATE"
    echo "Volume : $VOL ; copie physique : $SAUV ; copie logique : $DUMP"
    if [ "$INV_AVANT" = "$INV_APRES" ]; then
      echo "Résultat : inventaire identique, $NB_TABLES tables, $NB_LIGNES lignes comparées"
      echo
      echo "$INV_APRES"
    else
      echo "Résultat : INVENTAIRE DIFFÉRENT, montée arrêtée, volume $VOL non modifié"
      echo
      diff <(echo "$INV_AVANT") <(echo "$INV_APRES") || true
      echo
      echo "== avant (PostgreSQL $ANCIEN)"; echo "$INV_AVANT"
      echo "== après (PostgreSQL $CIBLE)"; echo "$INV_APRES"
    fi
  } > "$RELEVE"
)
if [ "$INV_AVANT" != "$INV_APRES" ]; then
  diff <(echo "$INV_AVANT") <(echo "$INV_APRES") >&2 || true
  die "inventaire différent entre l'ancienne et la nouvelle base ; volume $VOL non modifié (relevé : $RELEVE)"
fi
[ "${VERSION_NEUVE:0:2}" = "$CIBLE" ] || die "version inattendue de la nouvelle base : $VERSION_NEUVE"
ok "nouvelle base PostgreSQL $VERSION_NEUVE : inventaire identique, $NB_TABLES tables, $NB_LIGNES lignes comparées, fuseau horaire $FUSEAU"
ok "relevé $RELEVE"

ETAPE="échange du volume"
echanger "$VOL" "$NEUF"
docker volume rm "$NEUF" >/dev/null
ok "volume $VOL en PostgreSQL $CIBLE"

if [ "$REDEMARRER" = 1 ]; then
  ETAPE="redémarrage du hub"
  docker compose up -d
else
  echo "Le hub n'a pas été relancé (--sans-redemarrer). Pour le relancer : docker compose up -d"
fi
HUB_ARRETE=0
cat <<EOF

Montée terminée : PostgreSQL $ANCIEN → $CIBLE.
  Copie physique gardée : volume $SAUV
  Copie logique gardée  : $DUMP
  Relevé de comparaison : $RELEVE ($NB_TABLES tables, $NB_LIGNES lignes)
  Retour arrière : ./deploy/postgres/monter-postgresql.sh --retour $SAUV
Quand tout va bien depuis quelques jours : docker volume rm $SAUV
EOF
