#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Construit la vraie Station C, sous ASan et UBSan, pour les essais du hub qui la relient
# (make -C c/rtkc-hub essai-appairage-station) et écrit le chemin du programme sur la sortie
# standard (aussi en target/station-c23/rtkc-station) :
#
#   STATION="$(scripts/station-c23.sh)"
#
# Les sources viennent du dépôt public de la Station, prises par git à la version STATION_REV (un
# commit complet : git en vérifie le contenu). Pour essayer une autre version : STATION_REV=<commit> ;
# STATION_DEPOT accepte aussi une copie locale du dépôt. Tout va dans target/station-c23/, ou dans
# le dossier STATION_C23_DOSSIER. Dépendances : git, make, gcc-14, libevent, OpenSSL 3, zlib.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
DEPOT=${STATION_DEPOT:-https://github.com/rtk-community/rtkc-station}
REV=${STATION_REV:-5e9dd9d07d34f70f393413b87466d07e8570d6aa} # version 1.0.0-rc.2
D=${STATION_C23_DOSSIER:-$ROOT/target/station-c23}
case $REV in *[!0-9a-f]*) REV= ;; esac
[ "${#REV}" = 40 ] || { echo "STATION_REV : commit complet attendu (40 caractères)" >&2; exit 2; }
S=$D/$REV
mkdir -p "$S"
S=$(CDPATH='' cd -- "$S" && pwd)
if [ "$(git -C "$S" rev-parse HEAD 2>/dev/null)" != "$REV" ]; then
  git init -q "$S"
  git -C "$S" fetch -q --depth 1 "$DEPOT" "$REV" >&2
  git -C "$S" -c advice.detachedHead=false checkout -q --force "$REV" >&2
fi
B=build/e2e-asan
make -s -C "$S/c_port" -j"${STATION_C23_TACHES:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}" \
  CC=gcc-14 BUILD=$B LDFLAGS=-fsanitize=address,undefined \
  OPT='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all' \
  $B/rtkc-station >&2
# Nom fixe, pour les cibles du Makefile du hub.
ln -sfn "$S/c_port/$B/rtkc-station" "$S/../rtkc-station"
printf '%s\n' "$S/c_port/$B/rtkc-station"
