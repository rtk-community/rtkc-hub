#!/usr/bin/env bash
# P3b (complément ajouté après le gel de P3) : le caster reste arrêté 60 secondes, puis repart.
# P3 a montré qu'un caster tué est relancé en moins d'une seconde : trop bref pour voir ce que
# montrent /health et les alertes. Ici la panne dure assez pour le voir.
# Attendus (écrits avant de jouer ce scénario) : /health dit "caster":false en ≤ 15 s ; le rover
# est resservi seul en ≤ 30 s après le retour du caster ; les Stations se rebranchent seules.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
DUREE=${DUREE:-60}
monter
chauffe 30
debut_panne "caster arrêté $DUREE s"
dc stop -t 2 caster >/dev/null 2>&1
sleep "$(awk -v a="$T0" -v b="$(maintenant)" -v d="$DUREE" 'BEGIN { r = d - (b - a); print (r > 0 ? r : 0) }')"
dc start caster >/dev/null 2>&1
fin_panne
attendre_retour 180
attendu "/health dit caster:false en ≤ 15 s : $(m health_premier_signe_s) s" le "$(m health_premier_signe_s)" 15
attendu "le rover est resservi seul en ≤ 30 s après le retour : $(m rover1_retour_s) s (coupure totale $(m rover1_coupure_max_s) s)" le "$(m rover1_retour_s)" 30
attendu "les Stations se rebranchent seules (rover témoin de EX02) : $(m rover2_retour_s) s" le "$(m rover2_retour_s)" 30
controle_donnees
note "alertes pendant la panne : $(alertes | cut -d' ' -f1-3 | tr '\n' ';')"
conclure P3b "caster arrêté 60 s"
