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
exec /usr/local/bin/docker-entrypoint.sh "$@"
