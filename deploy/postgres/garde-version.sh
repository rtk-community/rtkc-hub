#!/bin/sh
# Garde de version du service db (docker-compose.yml), avant l'entrée officielle de l'image.
#
# PostgreSQL ne lit pas les données d'une version majeure plus ancienne. Si le volume de la base
# a été créé par une autre version que celle de l'image (par exemple PostgreSQL 17 sous une image
# postgres:19), on s'arrête avec un message clair au lieu de laisser PostgreSQL échouer, et l'on
# ne réinitialise jamais rien : les données restent telles quelles.
# Procédure de montée : docs/exploitation/montee-postgresql.md (deploy/postgres/monter-postgresql.sh).
set -eu
data=${PGDATA:?PGDATA absent}
image=${PG_MAJOR:?PG_MAJOR absent de l image PostgreSQL}
if [ -L "$data" ] || [ -L "$data/PG_VERSION" ]; then
    echo "Base refusée : $data ou son PG_VERSION est un lien symbolique." >&2
    exit 1
fi
if [ -f "$data/PG_VERSION" ]; then
    volume=$(cat "$data/PG_VERSION")
    if [ "$volume" != "$image" ]; then
        cat >&2 <<MSG
Base refusée : les données ont été créées par PostgreSQL $volume, l'image est PostgreSQL $image.
Rien n'a été modifié ni réinitialisé. Pour passer les données à PostgreSQL $image, suivre
docs/exploitation/montee-postgresql.md (script deploy/postgres/monter-postgresql.sh).
Pour revenir provisoirement à l'ancienne version : HUB_POSTGRES_IMAGE=postgres:$volume dans .env.
MSG
        exit 1
    fi
elif [ -d "$data" ] && [ -n "$(ls -A "$data")" ]; then
    # Volume non vide sans PG_VERSION (montée interrompue, mauvais dossier) : jamais d'initdb ici.
    cat >&2 <<MSG
Base refusée : $data n'est pas vide mais ne contient pas de base PostgreSQL (PG_VERSION absent).
Rien n'a été modifié ni réinitialisé. Voir docs/exploitation/montee-postgresql.md (retour arrière).
MSG
    exit 1
fi
# Compose donne la même limite au conteneur et à PostgreSQL. Les commandes de
# maintenance et les appels sans réglage gardent leurs propres arguments.
if [ "${1:-}" = postgres ] && [ "${HUB_DB_MEMORY+x}" = x ]; then
    # Lecture de la valeur par l'environnement, sans l'interpréter comme du code.
    if ! mio=$(LC_ALL=C awk 'BEGIN {
        v = tolower(ENVIRON["HUB_DB_MEMORY"])
        if (v !~ /^[0-9]+([.][0-9]+)?([kmgt](i?b)?|b)?$/) exit 1
        unite = v
        sub(/^[0-9.]+/, "", unite)
        sub(/i?b$/, "", unite)
        sub(/[a-z]+$/, "", v)
        n = v + 0
        if (unite == "") n /= 1048576
        if (unite == "k") n /= 1024
        if (unite == "g") n *= 1024
        if (unite == "t") n *= 1048576
        if (n < 512 || n > 1048576) exit 1
        printf "%d", int(n)
    }'); then
        echo "HUB_DB_MEMORY invalide : choisir de 512m à 1t (exemples : 1g, 1536m)." >&2
        exit 1
    fi
    partage=$((mio / 4))
    [ "$partage" -le 8192 ] || partage=8192
    cache=$mio
    [ "$cache" -le 131072 ] || cache=131072
    set -- "$@" -c "shared_buffers=${partage}MB" -c "effective_cache_size=${cache}MB"
fi
exec /usr/local/bin/docker-entrypoint.sh "$@"
