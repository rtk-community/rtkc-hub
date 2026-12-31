#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Réutiliser les exécutables déjà construits par la CI, sans toucher à build/.
set -eu
dir=${1:-c/rtkc-hub/build}
# L'image : les empreintes relues par la mise à jour se calculent sur les programmes allégés.
awk '/^RUN sh .*symboles-hub\.sh/{s=NR} /> \.programmes\.sha256$/{e=NR} END{exit !(s && e > s)}' deploy/docker/hub.Dockerfile || {
    echo 'hub.Dockerfile : empreintes calculées avant la séparation des symboles' >&2
    exit 1
}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bin="$work/livres"
mkdir "$bin"
for p in "$dir"/mh-*; do
    [ -f "$p" ] && [ -x "$p" ] || continue
    cp "$p" "$bin/"
done
version=$(cat c/rtkc-hub/VERSION)
archive="$work/hub-$version-$(dpkg --print-architecture)-debug.tar.gz"
sh deploy/docker/symboles-hub.sh "$bin" "$work" "$version"
sh tools/essai_symboles_hub.sh "$archive" "$bin"
# Une version candidate porte un suffixe.
mkdir "$work/candidate" "$work/sortie"
set -- "$dir"/mh-hubctl
cp "$1" "$work/candidate/"
sh deploy/docker/symboles-hub.sh "$work/candidate" "$work/sortie" 1.0.0-rc.1
[ -s "$work/sortie/hub-1.0.0-rc.1-$(dpkg --print-architecture)-debug.tar.gz" ]

refus() {
    attendu=$1
    shift
    if "$@" > "$work/journal" 2>&1; then
        printf 'Échec attendu pour %s\n' "$attendu" >&2
        exit 1
    fi
    grep -F "$attendu — " "$work/journal" || { cat "$work/journal" >&2; exit 1; }
}
set -- "$bin"/*
premier=${1##*/}
cp "$1" "$bin/programme-en-plus"
refus programme-en-plus sh tools/essai_symboles_hub.sh "$archive" "$bin"
mv "$bin/programme-en-plus" "$work/copiedutest"
mv "$1" "$work/original"
refus "$premier" sh tools/essai_symboles_hub.sh "$archive" "$bin"
printf 'invalide\n' > "$bin/$premier"
chmod 755 "$bin/$premier"
refus "$premier" sh tools/essai_symboles_hub.sh "$archive" "$bin"
mkdir "$work/sans-symboles"
cp "$work/copiedutest" "$work/sans-symboles/$premier"
refus "$premier" sh deploy/docker/symboles-hub.sh "$work/sans-symboles" "$work" "$version"
