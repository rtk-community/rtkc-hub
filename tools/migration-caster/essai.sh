#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Scénario autonome sur la copie préparée, sans modifier la copie épinglée du Hub.
set -eu
ici=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
origine=$(CDPATH='' cd -- "$ici/../../caster" && pwd -P)
travail=$(mktemp -d)
trap 'rm -rf "$travail"' EXIT
mkdir "$travail/essais" "$travail/refus"
sh "$ici/preparer.sh" "$origine" "$travail/essais" essais

# Une source déjà modifiée doit être refusée avant toute application.
if sh "$ici/preparer.sh" "$travail/essais" "$travail/refus" production > "$travail/rejeu" 2>&1; then
    echo "La préparation a accepté une autre version" >&2
    exit 1
fi
# L'empreinte doit avoir détecté la divergence avant même le premier changement.
cmp "$travail/essais/src/main.c" "$travail/refus/src/main.c"
(cd "$origine" && sha256sum --check --strict --quiet "$ici/src-avant.sha256" "$ici/tests-avant.sha256")

(
    cd "$travail/essais"
    # Essais unitaires : tous ceux que l'adaptation change (tests.patch), et le schéma des réglages.
    unitaires=$(sed -n 's#^.*  tests/\(test_[a-z0-9_]*\)\.c$#build/test/\1#p' "$ici/tests-apres.sha256")
    unitaires="$unitaires build/test/test_schema"
    # shellcheck disable=SC2086 # une liste de noms sans espace
    make -s -j2 build/test/caster build/test/caster-reprise $unitaires build/test/resolveur.so build/test/minuterie.so
    for u in $unitaires; do "$u"; done
    for cc in "${CC_GCC:-gcc-14}" "${CC_CLANG:-clang-18}"; do
        "$cc" -std=c23 -Wall -Wextra -Wpedantic -Werror -O1 -g -Isrc \
            "$ici/essai_file.c" src/journal/journal.c src/commun/erreur.c \
            -pthread -Wl,--wrap=write -lcrypto -o "$travail/essai-file"
        dossier=$(mktemp -d "$travail/file.XXXXXXXX")
        (cd "$dossier" && "$travail/essai-file")
    done
    sh tests/binaire.sh build/test/caster
    python3 -I "$ici/essai_temoin_vbs.py"
    python3 -I "$ici/essai_temoin_table.py"
    # La configuration livrée passe le contrôle, et une clé ajoutée au schéma y est connue.
    build/test/caster -c "$ici/../../deploy/caster/caster.yaml" --check-migration > "$travail/livree"
    grep -q ' : near_respect_rights — active$' "$travail/livree"
    grep -q ' : max_clients_per_address — active$' "$travail/livree"
    grep -q ' : ban_address_failures — active$' "$travail/livree"
    for cle in connections_memory_max http_request_max_size dead_peer_timeout session_takeover start_without_bad_lines log_private \
        vbs_connections_per_client vbs_new_tiles_per_client vbs_new_tile_delay; do
        grep -q " : $cle — active\$" "$travail/livree"
    done
    python3 -I tests/reprise.py build/test/caster-reprise build/test/caster
    # Service entier du caster adapté, et tous les scénarios NEAR, MSM, VBS et d'accès de ce dossier. Ils
    # attendent surtout : ensemble, sur des ports distincts, environ six minutes.
    port=${CASTER_ESSAI_PORT:-}
    if [ -z "$port" ]; then
        # Premier bloc de 800 ports libre, à l'écart des ports fixes des autres essais du caster (24xxx).
        # Le verrou, gardé jusqu'à la fin, l'ôte aux autres exécutions.
        for port in $(seq 25600 800 31200) aucun; do
            [ "$port" != aucun ] || { echo "Aucun bloc de 800 ports libre" >&2; exit 1; }
            verrou="${TMPDIR:-/tmp}/caster-essai-ports-$port"
            (: >> "$verrou") 2> /dev/null || continue
            exec 9>> "$verrou"
            flock -n 9 && python3 -I "$ici/ports_libres.py" "$port" 800 && break
        done
    fi
    echo "ports à partir de $port"
    lancer() {
        CASTER_ESSAI_PORT=$1 python3 -I "$2" "$3" > "$travail/sortie.$1" 2>&1 &
        lances="$lances $!:$1"
    }
    lances=''
    lancer $((port + 770)) "$ici/essai_silence.py" "$travail/essais"
    lancer $((port + 790)) "$ici/essai_taille.py" "$travail/essais"
    lancer $((port + 780)) "$ici/essai_journal.py" "$travail/essais"
    lancer "$port" "$ici/essai_continuite.py" "$travail/essais" # et les ports suivants, dix par scénario
    lancer $((port + 480)) "$ici/essai_selection.py" "$travail/essais"
    lancer $((port + 490)) tests/service.py build/test/caster
    lancer $((port + 500)) "$ici/essai_acces.py" "$travail/essais" # et les ports suivants, dix par scénario
    code=0
    for l in $lances; do
        wait "${l%%:*}" || code=1
        cat "$travail/sortie.${l#*:}"
    done
    exit "$code"
)
