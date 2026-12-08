#!/usr/bin/env bash
# P3 : le caster est tué (kill -9 de son processus), Docker le relance comme après un plantage.
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
monter
chauffe 30
debut_panne "caster tué (kill -9)"
kill -9 "$(pid_de caster)"
for _ in $(seq 1 120); do [ "$(docker inspect -f '{{.State.Running}}' "$(dc ps -aq caster)" 2>/dev/null)" = true ] && break; sleep 0.5; done
fin_panne
attendre_retour 180
attendu "le rover est resservi seul en ≤ 30 s : $(m rover1_retour_s) s après la relance (coupure totale $(m rover1_coupure_max_s) s)" le "$(m rover1_retour_s)" 30
attendu "les Stations se rebranchent seules (rover témoin de EX02 resservi) : $(m rover2_retour_s) s" le "$(m rover2_retour_s)" 30
attendu "/health dit caster:false pendant la panne (premier signe : $(m health_premier_signe_s) s)" le "$(m health_premier_signe_s)" 15
controle_donnees
note "relance du caster par Docker : $(awk -v a="$T0" -v b="$T1" 'BEGIN { printf "%.1f", b - a }') s après le kill"
conclure P3 "caster tué puis relancé"
