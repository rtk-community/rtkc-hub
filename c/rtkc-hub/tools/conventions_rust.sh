#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Construit, dans un dossier à part, des programmes d'essai du hub avec les conventions SSR du Rust, pour les comparer à ses
# relevés figés : tests/conventions-ssr-rust.patch retire les seuls écarts voulus, tout le reste est le code du hub.
#
#   tools/conventions_rust.sh dossier programme…     (programme : nom dans build/, par exemple mh-service-vg)
#
# Le correctif doit s'appliquer sans décalage de contenu : si le code qu'il vise change, l'essai s'arrête ici.
set -eu
ICI=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
ROOT=$(CDPATH='' cd -- "$ICI/../.." && pwd)
D=$1; shift
mkdir -p "$D"
D=$(CDPATH='' cd -- "$D" && pwd)
# Sources recopiées avec leurs dates : une seconde fois, seul ce qui a changé est reconstruit.
rm -rf "$D/neuf"
mkdir -p "$D/neuf" "$D/arbre"
(cd "$ROOT" && tar -cf - --exclude=build --exclude='build-*' --exclude=target --exclude=reference-rust --exclude=corpus c/rtkc-hub c_port) | tar -xf - -C "$D/neuf"
patch -d "$D/neuf" -p1 --fuzz=0 --no-backup-if-mismatch -s < "$ICI/tests/conventions-ssr-rust.patch"
(cd "$D/neuf" && find . -type f) | while read -r f; do
  if ! cmp -s "$D/neuf/$f" "$D/arbre/$f"; then
    mkdir -p "$D/arbre/$(dirname "$f")"
    cp "$D/neuf/$f" "$D/arbre/$f"
  fi
done
(cd "$D/arbre" && find c c_port -type f -not -path '*/build/*') | while read -r f; do
  [ -e "$D/neuf/$f" ] || rm -f "$D/arbre/$f"
done
rm -rf "$D/neuf"
for f in "$ROOT"/*; do
  n=$(basename "$f")
  case $n in c | c_port) ;; *) ln -sfn "$f" "$D/arbre/$n" ;; esac
done
cibles=''
for p in "$@"; do cibles="$cibles build/$p"; done
# shellcheck disable=SC2086
"${MAKE:-make}" -C "$D/arbre/c/rtkc-hub" $cibles
