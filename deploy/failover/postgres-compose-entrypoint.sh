#!/bin/sh
set -eu

# StateStore emits a compact JSON object followed by a newline.
selection=$(cat /run/rtkc-pg-selection/state.json)
prefix='{"data_directory":"'${RTKC_PG_COPY_ROOT}'/'
suffix='"}'
case "$selection" in
    "$prefix"*"$suffix") ;;
    *) echo "Invalid PostgreSQL selection" >&2; exit 1 ;;
esac
candidate=${selection#"$prefix"}
candidate=${candidate%"$suffix"}
if ! printf '%s\n' "$candidate" | grep -Eq '^storage-copy-[0-9a-f]{32}$'; then
    echo "Invalid PostgreSQL copy directory" >&2
    exit 1
fi
PGDATA=/var/lib/rtkc-pg-copies/$candidate
# Version attendue : celle de l'image (PG_MAJOR, 19 dans docker-compose.yml).
expected=${PG_MAJOR:?PG_MAJOR missing from the PostgreSQL image}
if [ -L "$PGDATA" ] || [ -L "$PGDATA/PG_VERSION" ] || [ ! -f "$PGDATA/PG_VERSION" ]; then
    echo "Selected PostgreSQL $expected cluster unavailable" >&2
    exit 1
fi
found=$(cat "$PGDATA/PG_VERSION")
if [ "$found" != "$expected" ]; then
    # Never initialise or convert here: the copy stays untouched.
    echo "Selected PostgreSQL cluster refused: copy made by PostgreSQL $found, image is PostgreSQL $expected." >&2
    echo "Copie refusée : données de PostgreSQL $found, image PostgreSQL $expected ; rien n'a été modifié." >&2
    echo "Procédure : docs/exploitation/montee-postgresql.md (deploy/postgres/monter-postgresql.sh)." >&2
    exit 1
fi
export PGDATA
# Compose conserve le montage de la garde de db avec la surcharge de stockage.
if [ "${HUB_DB_MEMORY+x}" = x ]; then
    exec /bin/sh /run/rtkc-pg-garde.sh "$@"
fi
exec /usr/local/bin/docker-entrypoint.sh "$@"
