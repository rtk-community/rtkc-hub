#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai du mécanisme des écarts connus de l'essai de bout en bout (scripts/ecarts-connus.sh,
# liste scripts/ecarts-connus.txt). Un écart connu n'est jamais sauté : son contrôle tourne
# toujours.
#   1. écart déclaré, contrôle qui échoue : signalé comme connu, l'essai continue ;
#   2. écart déclaré, contrôle qui passe : l'essai échoue (déclaration à retirer) ;
#   3. écart non déclaré : l'essai échoue ;
#   4. contrôle non déclaré qui échoue, hors du mécanisme : l'essai échoue comme toujours (fail) ;
#   5. la liste réelle : chaque écart a une raison, et e2e.sh appelle chaque écart déclaré.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
rouge=0
echec() { echo "ÉCHEC : $*" >&2; rouge=1; }
W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
printf '# essai\nfaux-ecart\tla raison factice\n' > "$W/liste.txt"
lancer() { # $1 : identifiant ; $2 : contrôle (true/false) ; sortie, code
  ( ECARTS_CONNUS="$W/liste.txt"
    fail() { echo "FAIL : $*"; exit 1; }
    # shellcheck source=/dev/null
    . "$ROOT/scripts/ecarts-connus.sh" || exit 9
    connu "$1" "contrôle d'essai" "$2"
    echo "SUITE" ) 2>&1
}
s=$(lancer faux-ecart false); c=$?
{ [ "$c" = 0 ] && grep -q "ÉCART CONNU" <<< "$s" && grep -q "la raison factice" <<< "$s" && grep -q SUITE <<< "$s"; } \
  || echec "1. écart déclaré qui échoue : pas signalé comme connu, ou l'essai s'arrête ($c) : $s"
s=$(lancer faux-ecart true); c=$?
{ [ "$c" != 0 ] && grep -q "a disparu" <<< "$s" && ! grep -q SUITE <<< "$s"; } \
  || echec "2. écart déclaré qui passe : l'essai ne s'arrête pas ($c) : $s"
s=$(lancer autre-ecart false); c=$?
{ [ "$c" != 0 ] && grep -q "absent" <<< "$s" && ! grep -q SUITE <<< "$s"; } \
  || echec "3. écart non déclaré : l'essai ne s'arrête pas ($c) : $s"
s=$( ( fail() { echo "FAIL : $*"; exit 1; }; false || fail "contrôle ordinaire"; echo SUITE ) 2>&1 ); c=$?
{ [ "$c" != 0 ] && ! grep -q SUITE <<< "$s"; } || echec "4. contrôle ordinaire qui échoue : l'essai continue"
L="$ROOT/scripts/ecarts-connus.txt"
if [ -f "$L" ]; then
  while IFS=$'\t' read -r id raison; do
    case "$id" in ''|'#'*) continue ;; esac
    [ -n "${raison:-}" ] || echec "5. écart « $id » sans raison"
    grep -qE "connu $id " "$ROOT/scripts/e2e.sh" || echec "5. écart « $id » déclaré mais jamais essayé par e2e.sh"
  done < "$L"
else
  echec "5. scripts/ecarts-connus.txt absent"
fi
if [ "$rouge" = 0 ]; then echo "essai des écarts connus : vert"; else echo "essai des écarts connus : ROUGE" >&2; fi
exit "$rouge"
