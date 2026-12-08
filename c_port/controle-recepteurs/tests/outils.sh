#!/bin/sh
# Essai des deux outils en ligne de commande sur des flux fabriqués (aucune donnée réelle).
#   sh tests/outils.sh DOSSIER_DE_CONSTRUCTION      (VALGRIND="valgrind ..." pour les passer sous valgrind)
set -u
B=$1
V=${VALGRIND:-}
T=$B/essai-outils
rm -rf "$T"
mkdir -p "$T/meme" "$T/decale" "$T/court"
echec=0
attendu() { # CODE_ATTENDU DESCRIPTION COMMANDE...
    a=$1; d=$2; shift 2
    "$@" > "$T/sortie.txt" 2> "$T/erreurs.txt"
    c=$?
    if [ "$c" -ne "$a" ]; then
        echo "échec : $d (code $c, attendu $a)"; cat "$T/erreurs.txt"; echec=1
    fi
}
printf 'epoques_min 300\n# seuils d essai\n' > "$T/seuils.txt"
attendu 0 "fabrication, même antenne" $V "$B/fabriquer-recepteurs" --sortie "$T/meme" --n 3 --duree 600
attendu 0 "fabrication, récepteur décalé" $V "$B/fabriquer-recepteurs" --sortie "$T/decale" --n 2 --duree 600 --decaler 2:0,0,1
attendu 0 "même antenne : conforme" $V "$B/controle-recepteurs" --date 2026-10-31 --seuils "$T/seuils.txt" \
    --texte "$T/meme.txt" --json "$T/meme.json" "$T/meme/recepteur1.rtcm" "$T/meme/recepteur2.rtcm" "$T/meme/recepteur3.rtcm"
grep -q "Verdict : CONFORME" "$T/meme.txt" || { echo "échec : texte sans verdict conforme"; echec=1; }
python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d["verdict"]["conforme"] is True; assert len(d["paires"])==3' \
    "$T/meme.json" || { echo "échec : JSON illisible ou non conforme"; echec=1; }
attendu 1 "récepteur décalé : anomalie" $V "$B/controle-recepteurs" --date 2026-10-31 --seuils "$T/seuils.txt" \
    "$T/decale/recepteur1.rtcm" "$T/decale/recepteur2.rtcm"
grep -q "ligne_code_m .*HORS SEUIL" "$T/sortie.txt" || { echo "échec : décalage non signalé"; echec=1; }
attendu 0 "fabrication courte" $V "$B/fabriquer-recepteurs" --sortie "$T/court" --n 2 --duree 120
attendu 3 "seuil d'époques non atteint : non concluant" $V "$B/controle-recepteurs" --date 2026-10-31 \
    "$T/court/recepteur1.rtcm" "$T/court/recepteur2.rtcm"
attendu 2 "sans date" $V "$B/controle-recepteurs" "$T/meme/recepteur1.rtcm" "$T/meme/recepteur2.rtcm"
attendu 2 "un seul fichier" $V "$B/controle-recepteurs" --date 2026-10-31 "$T/meme/recepteur1.rtcm"
attendu 2 "cinq fichiers" $V "$B/controle-recepteurs" --date 2026-10-31 "$T/meme/recepteur1.rtcm" \
    "$T/meme/recepteur1.rtcm" "$T/meme/recepteur1.rtcm" "$T/meme/recepteur1.rtcm" "$T/meme/recepteur1.rtcm"
attendu 2 "fichier absent" $V "$B/controle-recepteurs" --date 2026-10-31 "$T/meme/recepteur1.rtcm" "$T/absent.rtcm"
printf 'inconnue 3\n' > "$T/mauvais.txt"
attendu 2 "seuils refusés" $V "$B/controle-recepteurs" --date 2026-10-31 --seuils "$T/mauvais.txt" \
    "$T/meme/recepteur1.rtcm" "$T/meme/recepteur2.rtcm"
attendu 2 "fabrication sans dossier" $V "$B/fabriquer-recepteurs" --n 2
attendu 2 "fabrication, récepteur hors bornes" $V "$B/fabriquer-recepteurs" --sortie "$T" --n 2 --decaler 3:0,0,1
rm -rf "$T"
[ "$echec" -eq 0 ] && echo "outils : essais réussis"
exit "$echec"
