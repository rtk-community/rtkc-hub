#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Le témoin doit déjà être vert (prérequis de falsifier-preuves).
set -euo pipefail
entrees=$(realpath "$1")
correctif=$(realpath "$2")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp"/{engine,vrs,rover,tools}
cp -R src include tests gel Makefile "$tmp/"
cp -R engine/{src,tests} "$tmp/engine/"
cp -R vrs/{src,tests} "$tmp/vrs/"
cp rover/rover.mk "$tmp/rover/"
cp tools/{preuves,gel_sommes,contrats_c,corpus_igs_norme}.py tools/preuves_conventions.sh \
    tools/rinex-historique.patch "$tmp/tools/"
cd "$tmp"
essai() {
    local fichier=$1 substitution=$2 corpus=$3
    cp "$fichier" original
    sed -i "$substitution" "$fichier"
    if cmp -s original "$fichier"; then echo "Mutation sans effet sur $fichier"; exit 1; fi
    if make BUILD=build GEL_ENTREES="$entrees" SSR_RUST_PATCH="$correctif" preuves-moteur > journal 2>&1; then
        echo "Faute non détectée dans $fichier"; exit 1
    fi
    # Une erreur de compilation ou de lancement ne prouve rien.
    grep -F "ÉCART $corpus.sommes ligne " journal || { tail journal; exit 1; }
    cp original "$fichier"
}
essai src/gc_geo.c 's/298\.257223563/298.257223564/' corpus
essai engine/src/ge_tides.c 's/51544\.5/51544.0/' corpus-engine
essai vrs/src/gv_geometrie.c 's|double wb = (px \* vy - py \* vx) / det;|double wb = (px * vy - py * vx) / det * (1.0 + 0x1p-52);|' corpus-vrs
