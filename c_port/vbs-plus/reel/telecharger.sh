#!/bin/sh
# Télécharge les données publiques du réseau réel dans DOSSIER (jamais dans Git).
#   sh reel/telecharger.sh DOSSIER LISTE_STATIONS JOUR…      (JOUR : AAAA-JJJ, par exemple 2026-020)
# Serveurs autorisés par le propriétaire : rgpdata.ign.fr (RGP, IGN) et igs.bkg.bund.de (BKG).
# Un fichier déjà présent n'est pas repris. Un fichier absent du serveur est noté dans
# DOSSIER/absents.txt et le téléchargement continue.
#   mesures à 1 s : RINEX 3 (quarts d'heure, pub/data_v3) si la station y est, sinon RINEX 2.11
#                   (fichiers horaires, pub/data) ;
#   éphémérides radiodiffusées : fichier journalier combiné de l'IGS (BKG) ;
#   coordonnées : combinaison hebdomadaire du RGP dans le repère IGS14, centrée au plus près du jour ;
#   antennes : igs20.atx (IGS, copie du BKG).
set -eu
D=$1; L=$2; shift 2
RGP=https://rgpdata.ign.fr/pub
BKG=https://igs.bkg.bund.de/root_ftp
mkdir -p "$D/antennes" "$D/nav" "$D/coord"
prendre() { # URL FICHIER
    [ -s "$2" ] && return 0
    if curl -sS -f -m 300 --retry 2 -A curl -o "$2.tmp" "$1" 2>/dev/null; then mv "$2.tmp" "$2"; else rm -f "$2.tmp"; echo "$1" >> "$D/absents.txt"; fi
}
prendre "$BKG/IGS/station/general/igs20.atx" "$D/antennes/igs20.atx"
for J in "$@"; do
    A=${J%-*}; N=${J#*-}; Y=$(printf %02d $((A % 100)))
    O="$D/obs/$A/$N"; mkdir -p "$O"
    prendre "$BKG/IGS/BRDC/$A/$N/BRDC00IGS_R_${A}${N}0000_01D_MN.rnx.gz" "$D/nav/BRDC00IGS_R_${A}${N}0000_01D_MN.rnx.gz"
    # Coordonnées : le dossier du jour + 3 est la combinaison centrée sur le jour ; sinon les jours voisins.
    n=$(echo "$N" | sed 's/^0*//'); [ -n "$n" ] || n=0
    for k in 3 2 4 1 5 0 6; do
        c=$(printf %03d $((n + k)))
        f="$D/coord/IGS14_${A}-${N}.CRD"
        [ -s "$f" ] && break
        nom=$(curl -sS -f -m 60 -A curl "$RGP/products/coordinates/weekly_rapid/$A/$c/" 2>/dev/null | grep -o 'href="IGS14_[0-9]*\.CRD"' | sed 's/href="//;s/"//' | head -1) || nom=""
        [ -n "$nom" ] && prendre "$RGP/products/coordinates/weekly_rapid/$A/$c/$nom" "$f"
    done
    # Listes du jour (un appel par arbre), puis les fichiers des stations demandées.
    curl -sS -f -m 120 -A curl "$RGP/data_v3/$A/$N/data_1/" 2>/dev/null | grep -o 'href="[A-Z0-9]*_[RS]_[0-9]*_15M_01S_MO\.crx\.gz"' | sed 's/href="//;s/"//' > "$O/.liste3" || :
    curl -sS -f -m 120 -A curl "$RGP/data/$A/$N/data_1/" 2>/dev/null | grep -o "href=\"[a-z0-9]*\.${Y}d\.Z\"" | sed 's/href="//;s/"//' > "$O/.liste2" || :
    grep -v '^#' "$L" | awk 'NF {print $1}' | while read -r S; do
        s=$(echo "$S" | tr A-Z a-z)
        if grep -q "^${S}" "$O/.liste3"; then
            grep "^${S}" "$O/.liste3" | sed "s|^|$RGP/data_v3/$A/$N/data_1/|"
        else
            grep "^${s}${N}[a-x]\.${Y}d\.Z" "$O/.liste2" | sed "s|^|$RGP/data/$A/$N/data_1/|" || echo "$S $J : aucune mesure" >> "$D/absents.txt"
        fi
    done > "$O/.urls"
    # Deux téléchargements à la fois, pas plus : c'est un serveur public.
    xargs -P 2 -n 1 sh -c 'f="$0/$(basename "$1")"; [ -s "$f" ] || { curl -sS -f -m 300 --retry 2 -A curl -o "$f.tmp" "$1" 2>/dev/null && mv "$f.tmp" "$f"; } || { rm -f "$f.tmp"; echo "$1" >> "$0/../../../absents.txt"; }' "$O" < "$O/.urls"
    echo "$J : $(ls "$O" | wc -l) fichiers"
done
