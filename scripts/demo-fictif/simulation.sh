#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Dans le seul conteneur de simulation. Les trois récepteurs ont un même repère
# et trois bruits distincts. Seule leur position annoncée (1005) est décalée.
set -euo pipefail
cd /fictif
umask 077
banc() {
    local nom=FICTIF-R$1
    while true; do
        gnss-sim world 127.0.0.1 2101 "$nom" "$(<"$nom")" lat=43.95 lon=4.81 h=87.3 \
            seed=38 "rcv_seed=$1" "offset_enu=$2" || :
        sleep 2
    done
}
rover() {
    local nom=FICTIF-R$1 resultat
    export GNSS_SIM_UA="NTRIP FICTIF-ROVER-$1"
    while true; do
        if resultat=$(gnss-sim rover 127.0.0.1 2101 "$nom" 43.951 4.812 6 "$2") &&
            [[ $resultat =~ :\ ([0-9]+)\ octets ]]; then
            echo "${BASH_REMATCH[1]}" > "rover$1.tmp"
            mv "rover$1.tmp" "rover$1"
        else
            sleep 2
        fi
    done
}
source() {
    local nom=FICTIF-$1
    timeout "$2" gnss-sim source 127.0.0.1 2101 "$nom" "$(<"$nom")" "$3" 4.81 87.3 || {
        [[ $? == 124 ]] || sleep 2
    }
}
banc 1 -0.01,0,0 &
banc 2 0,0.01,0 &
banc 3 0.01,-0.01,0 &
rover 1 statique &
rover 2 pieton &
rover 3 agricole &
# Coupure de 25 secondes, dérive par pas d'environ 11 cm et saut de 11 m.
(while true; do source A 45 43.96; sleep 25; done) &
(while true; do
    for pas in 0 1 2 3 4 5; do source B 15 "43.97000$pas"; done
done) &
(while true; do source C 40 43.98; source C 25 43.9801; done) &
wait -n
exit 1
