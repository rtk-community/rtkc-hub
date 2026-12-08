#!/bin/sh
# Rejeu sur données réelles : tous les passages d'une liste, pour un jour et une série d'heures, en parallèle.
#   sh reel/campagne.sh DOSSIER_DONNEES LISTE AAAA-MM-JJ SORTIE "HEURES" [SCENARIO] [OPTIONS…]
#   HEURES : heures de début de la fenêtre notée (temps GPS), par exemple "00 02 04 … 22". La chauffe (15 min)
#            est prise avant : un passage de 02 h commence à 01:45. L'heure 00 commence donc à 00:15.
#   SCENARIO : rangée du tableau où compter (calme par défaut ; agitee pour un jour agité ; ou une panne à
#              injecter : base-saute, derive, coupure, saut-signal…).
#   Variables : BANC (build/gcc-14/vp_banc), TACHES (7), DUREE (3600), CHAUFFE (900) ;
#               ROVER2 (dossier : les compteurs du second rover d'évaluation y sont écrits, même nom de fichier ;
#               la liste des époques fixées fausses des deux rovers va dans SORTIE, en « .fausses »).
# Un passage déjà fait (fichier présent) n'est pas rejoué. Les sorties ne vont jamais dans Git.
set -eu
D=$1; L=$2; J=$3; S=$4; H=$5; SC=${6:-calme}
[ $# -ge 6 ] && shift 6 || shift 5
BANC=${BANC:-build/gcc-14/vp_banc}; TACHES=${TACHES:-7}; DUREE=${DUREE:-3600}; CHAUFFE=${CHAUFFE:-900}
mkdir -p "$S"
ROVER2=${ROVER2:-}
[ -n "$ROVER2" ] && mkdir -p "$ROVER2"
export BANC D J S SC DUREE CHAUFFE ROVER2
OPTIONS="$*"; export OPTIONS
for h in $H; do
    grep -v '^#' "$L" | awk -v h="$h" 'NF >= 3 {print h, $1, $2, $3}'
done | xargs -P "$TACHES" -L 1 sh -c '
    h=$0; e=$1; b=$2; r=$3
    f="$S/$J-h$h-$e"
    [ -s "$f.txt" ] && exit 0
    # Début de la chauffe : CHAUFFE secondes avant l heure ; à minuit, la fenêtre glisse de la chauffe.
    m=$(( ${h#0} * 60 - CHAUFFE / 60 )); [ "$m" -lt 0 ] && m=0
    hh=$(printf %02d:%02d $((m / 60)) $((m % 60)))
    r2=""
    [ -n "$ROVER2" ] && r2="--rover2 $ROVER2/$J-h$h-$e.txt --fausses $f.fausses"
    if "$BANC" jouer --reel "$D" --date "$J" --heure "$hh" --stations "$b" --rovers "$r" --scenario "$SC" \
        --chauffe "$CHAUFFE" --duree "$DUREE" --sortie "$f.tmp" --journal $r2 $OPTIONS 2> "$f.journal"; then
        mv "$f.tmp" "$f.txt"
    else
        echo "ÉCHEC : $J $h $e (voir $f.journal)" >&2
    fi
'
echo "campagne $J : $(ls "$S"/"$J"-*.txt 2>/dev/null | wc -l) passages dans $S"
