#!/usr/bin/env bash
# P1 (et P2 par p02-postgresql-10min.sh) : PostgreSQL arrêté DUREE secondes, puis relancé.
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
DUREE=${DUREE:-30}; NUM=${NUM:-P1}
monter
chauffe 30
debut_panne "PostgreSQL arrêté $DUREE s"
dc stop -t 5 db >/dev/null 2>&1
sleep "$(awk -v a="$T0" -v b="$(maintenant)" -v d="$DUREE" 'BEGIN { r = d - (b - a); print (r > 0 ? r : 0) }')"
dc start db >/dev/null 2>&1
fin_panne
attendre_retour 180
attendu "le rover n'est pas coupé (≤ 3 s) : $(m rover1_coupure_max_s) s" le "$(m rover1_coupure_max_s)" 3
attendu "/health signale la panne en ≤ 15 s : $(m health_premier_signe_s) s" le "$(m health_premier_signe_s)" 15
if [ "$NUM" = P1 ]; then
  attendu "tout revient seul en ≤ 30 s : $(m retour_s) s" le "$(m retour_s)" 30
else
  attendu "tout revient seul en ≤ 60 s : $(m retour_s) s" le "$(m retour_s)" 60
  attendu "une alerte part pendant la panne : $(alertes | cut -d' ' -f1 | tr '\n' ' ')" sh -c "[ -n \"\$(cat)\" ]" < <(alertes)
fi
controle_donnees
note "fenêtres de contrôle qualité de EX02 écrites pendant la panne : $(fenetres_qc EX02) (une par 10 s en temps normal, soit $((DUREE / 10)))"
note "administrateur : back-office sans réponse normale pendant $(m admin_coupure_max_s) s ; propriétaire (API des Stations) : $(m station_coupure_max_s) s"
conclure "$NUM" "PostgreSQL arrêté $DUREE s"
