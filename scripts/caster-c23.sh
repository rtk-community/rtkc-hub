#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Construit le caster C23 de la copie épinglée caster/ (découplage) et écrit le chemin
# du programme sur la sortie standard :
#
#   CASTER="$(scripts/caster-c23.sh)"
#
# L’adaptation de migration s’applique uniquement à un dossier temporaire. Les objets,
# le moteur WebAssembly et le programme vont dans target/caster-c23/, ou dans le dossier
# CASTER_C23_DOSSIER. Le Makefile du caster suit ses en-têtes : rien n'est refait sans changement.
# Dépendances : gcc-14, libevent, OpenSSL 3, jansson, protobuf-c, libcrypt (voir caster/README.md).
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
D=${CASTER_C23_DOSSIER:-$ROOT/target/caster-c23}
mkdir -p "$D"
D=$(CDPATH='' cd -- "$D" && pwd)
travail=$(mktemp -d)
trap 'rm -rf "$travail"' EXIT
sh "$ROOT/tools/migration-caster/preparer.sh" "$ROOT/caster" "$travail" production
make -s -C "$travail" -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)" \
  B="$D" WAMR="$D/tiers" "$D/caster" >&2
printf '%s\n' "$D/caster"
