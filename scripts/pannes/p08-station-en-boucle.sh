#!/usr/bin/env bash
# P8 : la Station de EX01 redémarre en boucle pendant 2 minutes (5 s en marche, puis relancée).
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
DUREE=${DUREE:-120}
monter
chauffe 30
debut_panne "la Station de EX01 redémarre en boucle, $DUREE s"
tours=0
while [ "$(awk -v a="$T0" -v b="$(maintenant)" -v d="$DUREE" 'BEGIN { print (b - a < d) }')" = 1 ]; do
  docker restart -t 0 "$P-station-1" >/dev/null; tours=$((tours + 1)); sleep 5
done
fin_panne
attendre_retour 180 1
a=$(alertes | tr '\n' ';')
attendu "le hub n'est pas touché (/health, ≤ 3 s) : $(m health_coupure_max_s) s" le "$(m health_coupure_max_s)" 3
attendu "les autres bases ne sont pas touchées (rover de EX02, ≤ 3 s) : $(m rover2_coupure_max_s) s" le "$(m rover2_coupure_max_s)" 3
attendu "une alerte part : ${a:-aucune}" [ -n "$a" ]
attendu "la Station n'est pas bannie : rover de EX01 resservi $(m rover1_retour_s) s après la fin de la boucle (≤ 60 s)" le "$(m rover1_retour_s)" 60
controle_donnees
note "$tours redémarrages en $DUREE s ; sessions de source ouvertes pour EX01 pendant la boucle : $(sql -c "SELECT count(*) FROM sessions WHERE kind = 'source' AND mountpoint = 'EX01' AND started_at >= to_timestamp(${T0%.*})")"
conclure P8 "Station qui redémarre en boucle"
