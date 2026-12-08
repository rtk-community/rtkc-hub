#!/bin/bash
# Parité au bit près avec l'oracle Rust séparé (c/rtkc-net/oracle) : état complet, chaque
# base prise comme maîtresse, réels en bits. Sur les jeux déjà simulés par
# preuves/ancien-nouveau.sh (TRAVAIL), fenêtre de chaque cas.
#
#   preuves/oracle.sh MNET_ETAT MNET_ORACLE TRAVAIL [cas…]
set -u
mnet="$1"
oracle="$2"
travail="$3"
shift 3
ici="$(cd "$(dirname "$0")" && pwd)"
cas=("$@")
if [ ${#cas[@]} -eq 0 ]; then
    for d in "$travail"/*/; do cas+=("$(basename "$d")"); done
fi
echec=0
for nom in "${cas[@]}"; do
    d="$travail/$nom"
    [ -f "$d/brdc.nav" ] || continue
    bases=B001,B002,B003
    debut=10
    heures=2
    case "$nom" in
    grille-2x2) bases=B001,B002,B003,B004 ;;
    maitre-b002) bases=B002,B001,B003 ;;
    binome) continue ;; # l'oracle (comme fabrique) exige trois bases
    tri10-fenetre) debut=10.5; heures=0.75 ;;
    journee-*) debut=0; heures=24 ;;
    esac
    "$oracle" "$d" "$bases" "$debut" "$heures" "$d/oracle.bits" 2>/dev/null || {
        echo "$nom : l'oracle a échoué"
        echec=1
        continue
    }
    "$mnet" --simule "$d" --etat /dev/null --bits "$d/c.bits" --maitre "${bases%%,*}" \
        --bases "$bases" --debut-h "$debut" --heures "$heures" 2>/dev/null
    python3 -I "$ici/bits.py" "$d/oracle.bits" "$d/c.bits" "$nom" || echec=1
done
exit $echec
