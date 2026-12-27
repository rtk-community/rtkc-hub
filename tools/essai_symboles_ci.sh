#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Réutiliser les exécutables déjà construits par la CI, sans toucher à build/.
set -eu
dir=${1:-c/rtkc-hub/build}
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
