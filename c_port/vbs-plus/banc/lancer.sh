#!/bin/sh
# Banc VBS+ : tous les passages (scénarios × réseaux × graines), en parallèle, puis le bilan.
#
#   BANC=build/gcc-14/vp_banc sh banc/lancer.sh
#   Variables : GRAINES ("1 2 3"), TACHES (4), SORTIE (resultats/brut), SCENARIOS (tous),
#               OPTIONS (options de plus pour « jouer », par exemple "--verite-reseau").
#               TEMOIN (1 : une station témoin à la moitié du côté du réseau, garde active).
#   Un passage déjà fait (fichier présent) n'est pas rejoué : effacer SORTIE pour tout refaire.
#
# Trois réseaux de sept bases, en triangles équilatéraux. Les rovers sont à une distance choisie
# de la base centrale (la plus proche d'eux), au plus au centre d'un triangle (côté / √3) :
#   30 km : 2,5  7,5  12,5  17 km          (tranches 0–5, 5–10, 10–15, 15–20)
#   60 km : 2,5  7,5  17,5  25  34 km      (0–5, 5–10, 15–20, 20–30, 30–40)
#   95 km : 25  35  45  53 km              (20–30, 30–40, 40–50, 50–75)
set -eu
BANC=${BANC:-build/gcc-14/vp_banc}
GRAINES=${GRAINES:-1 2 3}
TACHES=${TACHES:-4}
SORTIE=${SORTIE:-resultats/brut}
SCENARIOS=${SCENARIOS:-$("$BANC" scenarios)}
OPTIONS=${OPTIONS:-}
TEMOIN=${TEMOIN:-}
export BANC SORTIE OPTIONS TEMOIN
mkdir -p "$SORTIE"
for sc in $SCENARIOS; do
    for g in $GRAINES; do
        echo "$sc 30 $g 2.5,7.5,12.5,17"
        echo "$sc 60 $g 2.5,7.5,17.5,25,34"
        echo "$sc 95 $g 25,35,45,53"
    done
done | xargs -P "$TACHES" -L 1 sh -c '
    f="$SORTIE/$0-m$1-g$2"
    [ -s "$f.txt" ] && exit 0
    t=""
    [ -n "$TEMOIN" ] && t="--temoin $(($1 / 2))"
    if "$BANC" jouer --scenario "$0" --maille "$1" --graine "$2" --distances "$3" --sortie "$f.tmp" --journal $OPTIONS $t \
        2> "$f.journal"; then
        mv "$f.tmp" "$f.txt"
    else
        echo "ÉCHEC : $0, maille $1 km, graine $2 (voir $f.journal)" >&2
        exit 1
    fi
'
"$BANC" bilan --par-scenario "$SORTIE"/*.txt > "$SORTIE/bilan.md"
echo "bilan : $SORTIE/bilan.md"
