#!/bin/sh
# Depuis le hub C, avec un oracle Rust compilé sur la même révision.
set -eu
: "${1:?indiquer le chemin absolu de hub-auth-oracle}"
cd "$(dirname "$0")/.."
b=$(mktemp -d)
trap 'rm -rf "$b"' EXIT
cc=${CC:-gcc-14}
gcov=${GCOV:-gcov-14}
make B="$b" CC="$cc" SAN='--coverage -O1 -g' "$b/mh-auth-cli-san"
for pilote in json rovers reports watch; do
    python3 -I "tools/compare_$pilote.py" --oracle "$1" --c "$b/mh-auth-cli-san"
done
# Le même nom d'objet et les mêmes options conservent les compteurs gcov
# du module fleet entre le banc comparatif et la vérification ciblée en C.
for module in fleet buf text; do
    "$cc" -std=c23 -D_POSIX_C_SOURCE=200809L -O1 -g --coverage -ffp-contract=off -Isrc -Iinclude -I"$(pg_config --includedir)" \
        -c "src/$module.c" -o "$b/mh-auth-cli-san-$module.o"
done
"$cc" -std=c23 -O1 -g --coverage -Isrc -Iinclude -I"$(pg_config --includedir)" tests/migration_lot01_fleet.c \
    "$b/mh-auth-cli-san-fleet.o" "$b/mh-auth-cli-san-buf.o" "$b/mh-auth-cli-san-text.o" \
    -ljansson -lm -o "$b/contexte"
"$b/contexte"
for module in json rovers reports watch fleet; do
    LC_ALL=C "$gcov" -n "$b/mh-auth-cli-san-$module.gcno" > "$b/couverture"
    awk -v file="File 'src/$module.c'" '
        $0 == file && getline > 0 && /^Lines executed:/ {
            sub(/^Lines executed:/, "")
            print file, $0
            ok = ($0 + 0 >= 80)
        }
        END { exit !ok }
    ' "$b/couverture"
done
