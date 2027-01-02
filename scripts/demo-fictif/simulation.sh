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
    local nom=$2 resultat
    export GNSS_SIM_UA="NTRIP FICTIF-ROVER-$1"
    while true; do
        if resultat=$(gnss-sim rover 127.0.0.1 2101 "$nom" "$3" 4.812 6 "$4") &&
            [[ $resultat =~ :\ ([0-9]+)\ octets ]]; then
            echo "${BASH_REMATCH[1]}" > "rover$1.tmp"
            mv "rover$1.tmp" "rover$1"
        else
            sleep 2
        fi
    done
}
continue_normale() {
    while true; do
        gnss-sim source 127.0.0.1 2101 "$1" "$(<"$1")" "$2" 4.81 87.3 || :
        sleep 2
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
# Coupure de 25 secondes, dérive par pas d'environ 11 cm et saut de 11 m.
(while true; do source A 45 43.96; sleep 25; done) &
(while true; do
    for pas in 0 1 2 3 4 5; do source B 15 "43.97000$pas"; done
done) &
(while true; do source C 40 43.98; source C 25 43.9801; done) &
montages=()
latitudes=()
while read -r nom latitude; do
    montages+=("$nom")
    latitudes+=("$latitude")
    if (( ${#montages[@]} > 6 )); then
        continue_normale "$nom" "$latitude" &
    fi
done < sources

# Tour à tour sur chaque base, y compris celles des pannes. Décaler les
# lectures pour ne pas connecter tous les rovers à la même milliseconde.
profils=(statique pieton agricole)
nombre=$(<nombre-rovers)
for ((i=0; i<nombre; i++)); do
    j=$((i % ${#montages[@]}))
    rover "$((i+1))" "${montages[j]}" "${latitudes[j]}" "${profils[i%3]}" &
    sleep 0.02
done
wait -n
exit 1
