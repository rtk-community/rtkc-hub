#!/bin/bash
# Écart mesuré entre le cœur C et l'oracle Rust (gnss-vrs repetition
# fabrique --etat) sur les jeux déjà simulés par preuves/ancien-nouveau.sh.
# Le CSV porte quatre décimales : la résolution de la mesure est 0,1 mm.
# Compte les lignes identiques à l'octet, les entiers (wl, n1, ferme)
# différents, et l'écart maximal de chaque réel.
#
#   preuves/rust.sh MNET_ETAT GNSS_VRS TRAVAIL [cas…]
set -u
mnet="$1"
vrs="$2"
travail="$3"
shift 3
cas=("$@")
if [ ${#cas[@]} -eq 0 ]; then
    for d in "$travail"/*/; do cas+=("$(basename "$d")"); done
fi
for nom in "${cas[@]}"; do
    d="$travail/$nom"
    [ -f "$d/brdc.nav" ] || continue
    bases=B001,B002,B003
    debut=10
    heures=2
    case "$nom" in
    grille-2x2) bases=B001,B002,B003,B004 ;;
    maitre-b002) bases=B002,B001,B003 ;;
    binome) bases=B001,B002 ;;
    tri10-fenetre) debut=10.5; heures=0.75 ;;
    journee-*) debut=0; heures=24 ;;
    esac
    cible=()
    [ -f "$d/ROV1.obs" ] && cible=(--cible ROV1)
    "$vrs" repetition fabrique --simule "$d" "${cible[@]}" --etat "$d/rust.csv" --maitre "${bases%%,*}" \
        --bases "$bases" --debut-h "$debut" --heures "$heures" >/dev/null 2>&1 || {
        echo "$nom : l'oracle Rust a échoué"
        continue
    }
    "$mnet" --simule "$d" --etat "$d/c.csv" --maitre "${bases%%,*}" --bases "$bases" \
        --debut-h "$debut" --heures "$heures" 2>/dev/null
    python3 -I - "$nom" "$d/rust.csv" "$d/c.csv" <<'PY'
import sys
nom, a, b = sys.argv[1:4]
def lire(p):
    out = {}
    for l in open(p, encoding="utf-8"):
        l = l.rstrip("\n")
        if not l:
            continue
        c = l.split(",")
        out[(c[0], c[1], c[2])] = (l, c)
    return out
R, C = lire(a), lire(b)
communs = [k for k in R if k in C]
seul_r = sum(1 for k in R if k not in C)
seul_c = sum(1 for k in C if k not in R)
egales = sum(1 for k in communs if R[k][0] == C[k][0])
ent = sum(1 for k in communs if R[k][1][7:10] != C[k][1][7:10])
mx = [0.0] * 4
for k in communs:
    for i in range(4):
        mx[i] = max(mx[i], abs(float(R[k][1][3 + i]) - float(C[k][1][3 + i])))
print(f"{nom:24s} Rust {len(R):6d} C {len(C):6d} communes {len(communs):6d} identiques {egales:6d} "
      f"entiers≠ {ent:3d} seul_Rust {seul_r:4d} seul_C {seul_c:4d} "
      f"max iono {mx[0]*1000:.1f} nondisp {mx[1]*1000:.1f} sigI {mx[2]*1000:.1f} sigN {mx[3]*1000:.1f} mm")
PY
done
