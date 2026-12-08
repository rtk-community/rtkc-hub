#!/bin/bash
# Banc ancien ↔ nouveau : le cœur lié à MRTKLIB (C11, état de la branche
# travail/coeur-reseau-c-fin) contre le cœur sur c_port (C23), octet pour
# octet, sur des réseaux simulés et sur les fichiers de tests/.
#
#   preuves/ancien-nouveau.sh ANCIEN NOUVEAU GNSS_SIM TRAVAIL
#
# ANCIEN et NOUVEAU : dossiers qui contiennent mnet-etat, mnet-vidage et
# test-suite. GNSS_SIM : le binaire gnss-sim du dépôt (cargo build --release
# -p rtkc-hub --bin gnss-sim). Aucune connexion réseau.
# Comparés : le CSV d'état (mnet-etat --etat), la sortie d'erreur de
# mnet-etat, le vidage complet de gnss_net.h (mnet-vidage : chaque époque,
# chaque maîtresse, chaque enregistrement, réels en %a), et test-suite.
set -u

ancien="$1"
nouveau="$2"
sim="$3"
travail="$4"
mkdir -p "$travail"

cas=0
diffs=0
lignes_csv=0
octets=0
epoques=0
enreg=0

# Retire d'un RINEX 3 d'observations les types d'une bande pour un système
# (en-tête et colonnes) : réseau « sans E5a ».
retirer_bande() {
    python3 -I - "$1" "$2" "$3" <<'PY'
import sys
chemin, sysc, bande = sys.argv[1], sys.argv[2], sys.argv[3]
lignes = open(chemin, encoding="ascii").read().split("\n")
out, garde, entete = [], None, True
for l in lignes:
    if entete:
        if l[60:].startswith("SYS / # / OBS TYPES") and l[0] == sysc:
            types = l[7:60].split()
            garde = [i for i, t in enumerate(types) if t[1] != bande]
            nt = [types[i] for i in garde]
            l = (f"{sysc}  {len(nt):3d} " + " ".join(nt)).ljust(60) + "SYS / # / OBS TYPES"
        if "END OF HEADER" in l:
            entete = False
        out.append(l)
        continue
    if l[:1] == sysc and garde is not None:
        corps = l[3:]
        champs = [corps[i * 16:(i + 1) * 16] for i in range((len(corps) + 15) // 16)]
        l = l[:3] + "".join(champs[i].ljust(16) if i < len(champs) else " " * 16 for i in garde).rstrip()
    out.append(l)
open(chemin, "w", encoding="ascii").write("\n".join(out))
PY
}

comparer() {
    local nom="$1" a="$2" b="$3"
    if cmp -s "$a" "$b"; then
        return 0
    fi
    echo "DIFFÉRENT : $nom ($a / $b)"
    diff "$a" "$b" | head -5
    diffs=$((diffs + 1))
    return 1
}

un_cas() {
    local nom="$1" duree="$2" pas="$3" graine="$4" bases="$5" debut="$6" heures="$7"
    shift 7
    local d="$travail/$nom"
    if [ ! -f "$d/brdc.nav" ]; then
        "$sim" network "$d" "$duree" "$pas" "$graine" "$@" >/dev/null 2>&1 || {
            echo "gnss-sim a échoué pour $nom"
            diffs=$((diffs + 1))
            return
        }
        case "$nom" in
        *sans-e5a-tous*) for f in "$d"/*.obs; do retirer_bande "$f" E 5; done ;;
        *sans-e5a-une*) retirer_bande "$d/B002.obs" E 5 ;;
        *sans-l5*) for f in "$d"/*.obs; do retirer_bande "$f" G 5; done ;;
        esac
    fi
    local maitre="${bases%%,*}"
    for v in ancien nouveau; do
        local bin
        if [ "$v" = ancien ]; then bin="$ancien"; else bin="$nouveau"; fi
        "$bin/mnet-etat" --simule "$d" --etat "$d/$v.csv" --maitre "$maitre" --bases "$bases" \
            --debut-h "$debut" --heures "$heures" 2>"$d/$v.err"
        echo "code $?" >>"$d/$v.err"
        "$bin/mnet-vidage" "$d" "$bases" >"$d/$v.vid" 2>&1
        echo "code $?" >>"$d/$v.vid"
    done
    cas=$((cas + 1))
    comparer "$nom csv" "$d/ancien.csv" "$d/nouveau.csv"
    comparer "$nom stderr" "$d/ancien.err" "$d/nouveau.err"
    comparer "$nom gnss_net" "$d/ancien.vid" "$d/nouveau.vid"
    local l e r o
    l=$(wc -l <"$d/nouveau.csv")
    e=$(grep -c '^epoque' "$d/nouveau.vid")
    r=$(grep -c '^[0-9]' "$d/nouveau.vid")
    o=$(($(wc -c <"$d/nouveau.csv") + $(wc -c <"$d/nouveau.vid")))
    lignes_csv=$((lignes_csv + l))
    epoques=$((epoques + e))
    enreg=$((enreg + r))
    octets=$((octets + o))
    printf '%-28s %6d lignes CSV, %6d époques, %7d enregistrements gnss_net, %9d octets\n' "$nom" "$l" "$e" "$r" "$o"
}

B3=B001,B002,B003
# nom durée pas graine bases début_h heures options…
un_cas tri10-30s 3600 30 1 $B3 10 1 net=triangle:10 rover=ROV1:0,0
un_cas tri10-1s 3600 1 1 $B3 10 1 net=triangle:10 rover=ROV1:0,0
un_cas tri25-15s-2h 7200 15 2 $B3 10 2 net=triangle:25 rover=ROV1:0,0
un_cas tri42-1s-long 4500 1 3 $B3 10 2 net=triangle:42 rover=ROV1:0,0
un_cas tri50-defaut 3600 30 4 $B3 10 1
un_cas tri15-gps 3600 30 5 $B3 10 1 net=triangle:15 systems=G rover=ROV1:0,0
un_cas tri15-galileo 3600 30 6 $B3 10 1 net=triangle:15 systems=E rover=ROV1:0,0
un_cas tri20-sans-e5a-tous 3600 30 7 $B3 10 1 net=triangle:20 rover=ROV1:0,0
un_cas tri20-sans-e5a-une 3600 30 7 $B3 10 1 net=triangle:20 rover=ROV1:0,0
un_cas tri20-sans-l5 3600 10 8 $B3 10 1 net=triangle:20 rover=ROV1:0,0
un_cas grille-2x2 3600 15 9 B001,B002,B003,B004 10 1 net=grid:2x2:15 rover=ROV1:0,0
un_cas tri12-gerc 1800 5 10 $B3 10 1 net=triangle:12 systems=GERC rover=ROV1:0,0
un_cas tri30-iono-fort 3600 30 11 $B3 10 1 net=triangle:30 iono=40:2:-1:3 slips=900 rover=ROV1:0,0
un_cas tri18-bruit 3600 10 12 $B3 10 1 net=triangle:18 noise=0.6:0.004 tropo=0.2:20:10 rover=ROV1:0,0
un_cas tri10-fenetre 7200 30 13 $B3 10.5 0.75 net=triangle:10 rover=ROV1:0,0
un_cas maitre-b002 3600 30 14 B002,B001,B003 10 1 net=triangle:16 rover=ROV1:0,0
un_cas binome 3600 30 15 B001,B002 10 1 net=triangle:10 rover=ROV1:0,0
un_cas journee-30s 86400 30 16 $B3 0 24 net=triangle:20 rover=ROV1:0,0
un_cas journee-gps-60s 86400 60 17 $B3 0 24 net=triangle:35 systems=G rover=ROV1:0,0

# Fichiers de tests/ : test-suite (lecture des types, suite d'en-tête,
# Doppler), et le plan de bandes sur les deux en-têtes du dépôt.
for v in ancien nouveau; do
    if [ "$v" = ancien ]; then bin="$ancien"; else bin="$nouveau"; fi
    (cd "$(dirname "$0")/.." && "$bin/test-suite" tests/suite-obs.obs) >"$travail/suite-$v.txt" 2>&1
    echo "code $?" >>"$travail/suite-$v.txt"
done
cas=$((cas + 1))
comparer "tests/ (test-suite)" "$travail/suite-ancien.txt" "$travail/suite-nouveau.txt"

echo "cas : $cas ; lignes CSV : $lignes_csv ; époques gnss_net : $epoques ; enregistrements gnss_net : $enreg ; octets comparés : $octets ; différences : $diffs"
[ "$diffs" -eq 0 ]
