#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Interpréteur des recettes qui comparent le hub C à un oracle Rust, quand le hub Rust est absent
# (sortie du Rust, docs/hub-c/sortie-du-rust.md ; posé par le Makefile, jamais lancé à la main).
#
#   sans_oracle.sh sauter <cible> <marque> -c <ligne de recette>
#       ligne qui cite <marque> (chemin de l'oracle) : « SAUTÉ » écrit, rien lancé, code 0 ;
#       autre ligne (essai C seul, valgrind d'un essai unitaire) : lancée normalement.
#   sans_oracle.sh exiger <cible> <marque> -c <ligne de recette>
#       toute ligne : « impossible » écrit, code 1 (cible qui ne fait que comparer au Rust).
#
# Jamais de réussite muette : chaque ligne sautée est écrite, avec le dernier état comparé.
set -u
mode=$1 cible=$2 marque=$3
shift 3
[ "${1:-}" = -c ] && shift
ligne=${1:-}
instantane=docs/hub-c/instantane-parite.md
case "$mode" in
exiger)
  echo "$cible : impossible, hub Rust absent (crates/hub) : comparaison au Rust seulement ; dernier état comparé : $instantane" >&2
  exit 1
  ;;
sauter)
  case "$ligne" in
  *"$marque"*)
    echo "$cible : SAUTÉ, hub Rust absent (crates/hub) : comparaison à l'oracle Rust non lancée ; dernier état comparé : $instantane"
    exit 0
    ;;
  esac
  exec /bin/sh -c "$ligne"
  ;;
*)
  echo "sans_oracle.sh : mode inconnu « $mode »" >&2
  exit 2
  ;;
esac
