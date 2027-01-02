#!/usr/bin/env bash
# Répétition des migrations sur une sauvegarde, dans un PostgreSQL jetable.
#
#   scripts/repetition-migration.sh sauvegarde.sql.gz [branche]
#   scripts/repetition-migration.sh --factice 46 [branche]
#
# La branche (défaut : main) fournit les fichiers de migration. Le conteneur
# n'a aucun port publié et un nom de projet à part : une installation déjà lancée,
# ses volumes et ses images ne sont pas touchés. La sauvegarde n'est ni affichée,
# ni recopiée, ni envoyée. Le code de sortie est non nul si une migration échoue.
set -euo pipefail

ROOT=$(git rev-parse --show-toplevel 2>/dev/null) || {
  echo "à lancer depuis le dépôt rtkc-hub" >&2
  exit 1
}
cd "$ROOT"
WORKDIR=""
PROJECT=""

usage() {
  echo "usage : scripts/repetition-migration.sh <sauvegarde.sql.gz|sql|dump> [branche]" >&2
  echo "        scripts/repetition-migration.sh --factice <version> [branche]" >&2
  echo "branche par défaut : main. --factice construit une base vide arrêtée à cette version," >&2
  echo "puis la migre : aucune donnée réelle." >&2
  exit 2
}

checksum_file() {
  if command -v sha384sum >/dev/null 2>&1; then
    sha384sum "$1" | awk '{print $1}'
  else
    openssl dgst -sha384 "$1" | awk '{print $NF}'
  fi
}

compose() {
  docker compose -p "$PROJECT" -f "$WORKDIR/compose.yml" "$@"
}

# Millisecondes, y compris sur macOS (date +%s%N n'y existe pas).
maintenant_ms() {
  python3 -c 'import time; print(int(time.time() * 1000))'
}

psqlq() {
  compose exec -T db psql -U hub -d hub -v ON_ERROR_STOP=1 -q -tA -c "$1"
}

# Applique les fichiers dont la version est > départ et, si JUSQUA est posé, <= JUSQUA.
# Vérifie aussi que les versions déjà en base ont la même empreinte que la branche.
appliquer() {
  local dir=$1
  local depart=$2
  local jusqua=${3:-}
  local f base ver desc sum dbsum start end ms n=0
  local -a files=()
  while IFS= read -r f; do
    files+=("$f")
  done < <(find "$dir" -name '[0-9]*.sql' -type f | sort)
  [ "${#files[@]}" -gt 0 ] || { echo "aucune migration dans $dir" >&2; return 1; }

  if [ "$(psqlq "SELECT to_regclass('_sqlx_migrations') IS NOT NULL")" = "t" ]; then
    local sale
    sale=$(psqlq "SELECT version FROM _sqlx_migrations WHERE NOT success ORDER BY version LIMIT 1")
    if [ -n "$sale" ]; then
      echo "migration $sale déjà marquée en échec dans la sauvegarde : on s'arrête" >&2
      return 1
    fi
  else
    psqlq "CREATE TABLE _sqlx_migrations (
      version BIGINT PRIMARY KEY,
      description TEXT NOT NULL,
      installed_on TIMESTAMPTZ NOT NULL DEFAULT now(),
      success BOOLEAN NOT NULL,
      checksum BYTEA NOT NULL,
      execution_time BIGINT NOT NULL)"
  fi

  for f in "${files[@]}"; do
    base=$(basename "$f" .sql)
    ver=$((10#${base%%_*}))
    desc=${base#*_}
    case "$desc" in
      *[!A-Za-z0-9_]*) echo "nom de migration refusé : $base" >&2; return 1 ;;
    esac
    sum=$(checksum_file "$f")
    if [ "$ver" -le "$depart" ]; then
      dbsum=$(psqlq "SELECT encode(checksum, 'hex') FROM _sqlx_migrations WHERE version = $ver AND success")
      if [ -z "$dbsum" ]; then
        echo "la sauvegarde n'a pas la version $ver, pourtant une version plus haute est posée" >&2
        return 1
      fi
      if [ "$dbsum" != "$sum" ]; then
        echo "empreinte différente pour la migration $ver ($desc) : la branche n'est pas celle qui a migré cette base" >&2
        return 1
      fi
      continue
    fi
    if [ -n "$jusqua" ] && [ "$ver" -gt "$jusqua" ]; then
      continue
    fi
    start=$(maintenant_ms)
    # Le SQL et les lignes de données restent dans le fichier : l'écran ne reçoit
    # que la première ligne d'erreur, sans l'instruction qui a échoué.
    if ! compose exec -T db psql -U hub -d hub -v ON_ERROR_STOP=1 -q -1 -f - <"$f" >"$WORKDIR/mig.err" 2>&1; then
      echo "échec de la migration $ver ($desc)" >&2
      grep -E '^(ERROR|FATAL|psql:)' "$WORKDIR/mig.err" | head -n 3 >&2 || true
      return 1
    fi
    end=$(maintenant_ms)
    ms=$(( end - start ))
    psqlq "INSERT INTO _sqlx_migrations (version, description, success, checksum, execution_time)
           VALUES ($ver, '$desc', true, decode('$sum', 'hex'), $ms)"
    if [ "$ms" -lt 1000 ]; then
      echo "migration $ver $desc : ${ms} ms"
    else
      echo "migration $ver $desc : $((ms / 1000)).$((ms % 1000 / 100)) s"
    fi
    n=$((n + 1))
  done
  if [ "$n" -eq 0 ]; then
    echo "aucune migration nouvelle"
  fi
}

version_max() {
  if [ "$(psqlq "SELECT to_regclass('_sqlx_migrations') IS NOT NULL")" != "t" ]; then
    echo 0
    return
  fi
  psqlq "SELECT COALESCE(MAX(version), 0) FROM _sqlx_migrations WHERE success"
}

plus_haut_fichier() {
  local dir=$1 f base ver max=0
  while IFS= read -r f; do
    base=$(basename "$f" .sql)
    ver=$((10#${base%%_*}))
    if [ "$ver" -gt "$max" ]; then
      max=$ver
    fi
  done < <(find "$dir" -name '[0-9]*.sql' -type f)
  echo "$max"
}

demarrer() {
  PROJECT=$1
  local pw image
  pw=$(openssl rand -hex 16)
  image=$(python3 -I "$ROOT/tools/images_epinglees.py" image postgres) # celle du hub livré
  # Volume nommé préfixé par le projet Compose : il n'existe que pour cette répétition.
  # Aucun port publié.
  cat >"$WORKDIR/compose.yml" <<EOF
services:
  db:
    image: $image
    environment:
      # Emplacement historique des données (PostgreSQL 18+ : /var/lib/postgresql/<version>/docker).
      PGDATA: /var/lib/postgresql/data
      POSTGRES_DB: hub
      POSTGRES_USER: hub
      POSTGRES_PASSWORD: "$pw"
    healthcheck:
      test: ["CMD-SHELL", "pg_isready -h 127.0.0.1 -U hub -d hub"]
      interval: 2s
      timeout: 3s
      retries: 30
    volumes:
      - data:/var/lib/postgresql/data
volumes:
  data: {}
EOF
  compose up -d >/dev/null
  local i=0 ok=0
  while [ "$i" -lt 60 ]; do
    if compose exec -T db pg_isready -h 127.0.0.1 -U hub -d hub >/dev/null 2>&1; then
      ok=1
      break
    fi
    i=$((i + 1))
    sleep 1
  done
  [ "$ok" = 1 ] || { echo "PostgreSQL isolé n'a pas démarré" >&2; return 1; }
  local cid publies
  cid=$(compose ps -q db)
  publies=$(docker port "$cid" 2>/dev/null || true)
  if [ -n "$publies" ]; then
    echo "le conteneur publie un port : abandon" >&2
    return 1
  fi
}

arreter() {
  if [ -n "${PROJECT:-}" ] && [ -f "${WORKDIR:-}/compose.yml" ]; then
    docker compose -p "$PROJECT" -f "$WORKDIR/compose.yml" down -v --remove-orphans >/dev/null 2>&1 || true
  fi
}

sauvegarde_complete() {
  tail -n 5 | grep -q 'PostgreSQL database dump complete'
}

restaurer() {
  local dump=$1
  [ -f "$dump" ] || { echo "sauvegarde introuvable" >&2; return 1; }
  case "$dump" in
    *.gz)
      gzip -t "$dump" || { echo "sauvegarde gzip illisible" >&2; return 1; }
      gunzip -c "$dump" | sauvegarde_complete \
        || { echo "sauvegarde incomplète (fin de copie absente)" >&2; return 1; }
      # -o /dev/null : les SELECT du dump (setval, etc.) ne s'affichent pas. Les erreurs restent sur stderr.
      gunzip -c "$dump" | compose exec -T db psql -U hub -d hub -v ON_ERROR_STOP=1 -q -o /dev/null
      ;;
    *)
      local magic
      magic=$(od -An -N5 -tx1 "$dump" | tr -d ' \n')
      if [ "$magic" = "5047444d50" ]; then
        compose exec -T db pg_restore -U hub -d hub --no-owner --exit-on-error >/dev/null <"$dump"
      else
        sauvegarde_complete <"$dump" \
          || { echo "sauvegarde incomplète (fin de copie absente)" >&2; return 1; }
        compose exec -T db psql -U hub -d hub -v ON_ERROR_STOP=1 -q -o /dev/null <"$dump"
      fi
      ;;
  esac
}

migrations_de() {
  local ref=$1 dest=$2
  if [ "$ref" = "main" ]; then
    git -C "$ROOT" fetch --no-tags origin main \
      || { echo "fetch origin main impossible" >&2; return 1; }
    ref="origin/main"
    echo "migrations de $(git -C "$ROOT" rev-parse --short "$ref")"
  elif git -C "$ROOT" rev-parse --verify --quiet "refs/heads/$ref" >/dev/null; then
    :
  elif git -C "$ROOT" rev-parse --verify --quiet "refs/remotes/origin/$ref" >/dev/null; then
    ref="origin/$ref"
    echo "migrations de $(git -C "$ROOT" rev-parse --short "$ref")"
  else
    echo "branche introuvable : $1" >&2
    return 1
  fi
  mkdir -p "$dest"
  local source=c/rtkc-hub/migrations
  if ! git -C "$ROOT" cat-file -e "$ref:$source" 2>/dev/null; then
    source=crates/hub/migrations  # branche antérieure au déplacement
  fi
  git -C "$ROOT" archive "$ref:$source" | tar -x -C "$dest"
}

nettoyer() {
  arreter
  if [ -n "${WORKDIR:-}" ]; then
    rm -rf "$WORKDIR"
  fi
}
trap nettoyer EXIT

FACTION=0
if [ "${1:-}" = "--factice" ]; then
  FACTION=1
  JUSQUA=${2:?version manquante}
  BRANCHE=${3:-main}
  case "$JUSQUA" in
    ''|*[!0-9]*) usage ;;
  esac
elif [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ] || [ $# -lt 1 ]; then
  usage
else
  DUMP=$1
  BRANCHE=${2:-main}
fi

WORKDIR=$(mktemp -d)
mkdir -p "$WORKDIR/mig"
migrations_de "$BRANCHE" "$WORKDIR/mig"

if [ "$FACTION" = 1 ]; then
  echo "base factice vide, schéma arrêté à la version $JUSQUA, puis migration vers $BRANCHE"
  demarrer "rtkc-migcheck-factice-$$"
  appliquer "$WORKDIR/mig" 0 "$JUSQUA"
  compose exec -T db pg_dump -U hub -d hub --no-owner >"$WORKDIR/factice.sql"
  arreter
  DUMP=$WORKDIR/factice.sql
fi

demarrer "rtkc-migcheck-$$"
echo "restauration (le contenu de la sauvegarde n'est pas affiché)"
restaurer "$DUMP"
DEPART=$(version_max)
echo "version de départ : $DEPART"
HAUT=$(plus_haut_fichier "$WORKDIR/mig")
if [ "$DEPART" -gt "$HAUT" ]; then
  echo "la sauvegarde est à la version $DEPART, la branche $BRANCHE s'arrête à $HAUT" >&2
  exit 1
fi
appliquer "$WORKDIR/mig" "$DEPART"
echo "version d'arrivée : $(version_max)"
echo "projet isolé supprimé"
