#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai d'autonomie du dépôt Station (mission 52) : un export de la Station, mis seul dans un
# dépôt Git neuf, hors du dépôt du hub, se construit et passe ses essais sans rien lui emprunter.
#
#   scripts/separation-station/autonomie.sh [--complet] <dossier exporté>
#
# Le dossier exporté vient de exporter.sh (il n'est pas modifié : tout se passe dans une copie).
# Contrôles, dans l'ordre (chaque échec est compté, le code de retour est 1 s'il y en a un) :
#   depot    la copie est un dépôt Git à un seul commit, sans aucun dossier du hub au-dessus ;
#   liens    aucun lien interne mort dans les pages .md du dépôt (toutes, pas seulement docs/) ;
#   rust     la Station Rust de référence et ses essais compilent hors ligne
#            (cargo test --no-run ; --complet : cargo test, essais lancés) ;
#   c        toute la Station C se construit (gcc-14 puis clang, -std=c23 -Werror) ;
#   deploy   les essais du lanceur des mises à jour (deploy/station/test-station-launcher.sh) ;
#   essais   (--complet seulement) make -C c_port test : oracles, corpus, bancs sur 127.0.0.1.
# Aucun accès réseau : les dépendances Rust doivent déjà être en cache (exporter.sh les a prises).
set -uo pipefail

ICI="$(cd "$(dirname "$0")" && pwd)"
DEPOT_HUB="$(git -C "$ICI" rev-parse --show-toplevel)"
COMPLET=0
SOURCE=
while [ $# -gt 0 ]; do
  case "$1" in
    --complet) COMPLET=1; shift ;;
    -h|--help) sed -n '3,18p' "$0"; exit 0 ;;
    -*) echo "option inconnue : $1" >&2; exit 2 ;;
    *) [ -z "$SOURCE" ] || { echo "un seul dossier" >&2; exit 2; }; SOURCE="$1"; shift ;;
  esac
done
[ -n "$SOURCE" ] && [ -f "$SOURCE/EXPORT" ] || { echo "usage : $0 [--complet] <dossier exporté par exporter.sh>" >&2; exit 2; }

TRAVAIL="$(mktemp -d "${TMPDIR:-/tmp}/autonomie-station.XXXXXX")"
TRAVAIL="$(cd "$TRAVAIL" && pwd -P)"
trap 'rm -rf "$TRAVAIL"' EXIT
D="$TRAVAIL/Station"
ECHECS=0
echec() { echo "ÉCHEC $1"; ECHECS=$((ECHECS + 1)); }
bon() { echo "ok    $1"; }

# depot : copie dans un dépôt Git neuf (comme le premier envoi : l'export seul, sans historique).
cp -a "$SOURCE" "$D"
case "$D/" in "$DEPOT_HUB"/*) echo "le dossier de travail est dans le dépôt du hub" >&2; exit 2 ;; esac
git -C "$D" init -q -b main
git -C "$D" add -A
git -C "$D" -c user.name=essai -c user.email=essai@example.org commit -q -m "export" --no-gpg-sign
if [ "$(git -C "$D" rev-parse --show-toplevel)" = "$D" ] && [ "$(git -C "$D" rev-list --count HEAD)" = 1 ] \
   && ! git -C "$TRAVAIL" rev-parse --git-dir >/dev/null 2>&1; then
  bon "depot : dépôt Git autonome, un seul commit ($(git -C "$D" ls-files | wc -l) fichiers suivis)"
else
  echec "depot : la copie n'est pas un dépôt autonome"
fi

# liens : contrôleur des liens du hub (scripts/liens.py), sur toutes les pages .md de la copie.
if python3 -I - "$DEPOT_HUB/scripts" "$D" <<'FIN'
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import liens
racine = Path(sys.argv[2]).resolve()
pages = [p for p in sorted(racine.rglob('*.md')) if '.git' not in p.relative_to(racine).parts]
morts = liens.controler(racine, pages)
for m in morts:
    print('      ' + m)
print('      %d pages .md, %d lien(s) mort(s)' % (len(pages), len(morts)))
sys.exit(1 if morts else 0)
FIN
then bon "liens : aucun lien interne mort"; else echec "liens : liens internes morts (ci-dessus)"; fi

# rust : la référence Rust, hors ligne, avec la version fixée par rust-toolchain.toml.
VERSION_RUST="$(sed -n 's/^channel = "\([0-9.]*\)"$/\1/p' "$D/rust-toolchain.toml")"
export RUSTUP_TOOLCHAIN="$VERSION_RUST"
export CARGO_TARGET_DIR="$TRAVAIL/cargo"
#    Variante « oracle » : la référence Rust est dans oracle/ ; variante « racine » : à la racine.
if [ -f "$D/oracle/Cargo.toml" ]; then R="$D/oracle"; else R="$D"; fi
if [ "$COMPLET" = 1 ]; then arg_rust=(); quoi="essais lancés"; else arg_rust=(--no-run); quoi="essais compilés"; fi
if (cd "$R" && cargo test -q --locked --offline --workspace "${arg_rust[@]}") > "$TRAVAIL/rust.log" 2>&1; then
  bon "rust : Station Rust de référence, $quoi (Rust $VERSION_RUST)"
else
  grep -E '^(error|  -->|test .* FAILED|failures:)' "$TRAVAIL/rust.log" | head -n 12 | sed 's/^/      /'
  echec "rust : cargo test ${arg_rust[*]} échoue (Rust $VERSION_RUST)"
fi

# c : toute la Station C, avec les deux compilateurs de la base obligatoire.
for cc in gcc-14 clang; do
  if make -s -C "$D/c_port" -j"$(nproc)" CC="$cc" BUILD="$TRAVAIL/c-$cc" all > "$TRAVAIL/c-$cc.log" 2>&1; then
    bon "c : Station C construite avec $cc, 0 avertissement"
  else
    tail -n 8 "$TRAVAIL/c-$cc.log" | sed 's/^/      /'
    echec "c : construction avec $cc"
  fi
done

# deploy : lanceur des mises à jour A/B, sans Station ni hub. Son garde (--launcher-guard) est
# celui de la Station Rust de référence, comme dans scripts/e2e.sh du hub.
if (cd "$R" && cargo build -q --locked --offline -p rtkc-station) > "$TRAVAIL/lanceur.log" 2>&1 \
   && STATION_TEST_GUARD="$CARGO_TARGET_DIR/debug/rtkc-station" \
      bash "$D/deploy/station/test-station-launcher.sh" >> "$TRAVAIL/lanceur.log" 2>&1; then
  bon "deploy : essais du lanceur des mises à jour"
else
  grep -E 'ÉCHEC|FAIL|^error' "$TRAVAIL/lanceur.log" | head -n 8 | sed 's/^/      /'
  echec "deploy : essais du lanceur des mises à jour"
fi

if [ "$COMPLET" = 1 ]; then
  if make -C "$D/c_port" ST16CARGO="$TRAVAIL/st16" test > "$TRAVAIL/test.log" 2>&1; then
    bon "essais : make -C c_port test (oracles, corpus, bancs)"
  else
    tail -n 15 "$TRAVAIL/test.log" | sed 's/^/      /'
    echec "essais : make -C c_port test"
  fi
fi

# Rien n'a été écrit dans le dossier exporté.
if [ "$ECHECS" = 0 ]; then
  echo "autonomie du dépôt Station : bonne"
else
  echo "autonomie du dépôt Station : $ECHECS contrôle(s) en échec"; exit 1
fi
