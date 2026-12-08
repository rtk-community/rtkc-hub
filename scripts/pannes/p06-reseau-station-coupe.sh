#!/usr/bin/env bash
# P6 : le réseau est coupé entre la Station de EX01 et le hub pendant DUREE secondes, puis rendu.
#   DUREE=10 (P6a, défaut) ; DUREE=300 (P6b) ; DUREE=7200 (P6c, deux heures : à la demande).
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
DUREE=${DUREE:-10}
case "$DUREE" in 10) NUM=P6a ;; 300) NUM=P6b ;; 7200) NUM=P6c ;; *) NUM="P6-${DUREE}s" ;; esac
monter
chauffe 30
debut_panne "réseau coupé entre la Station de EX01 et le hub, $DUREE s"
docker network disconnect "${P}_default" "$P-station-1"
sleep "$DUREE"
# Docker refuse de rebrancher un conteneur pendant qu'il se relance (la Station, sans réseau, sort
# et repart sans arrêt) : on réessaie jusqu'à ce que le réseau soit vraiment rendu.
rendu=non
for _ in $(seq 1 200); do
  docker network connect "${P}_default" "$P-station-1" 2>/dev/null || true
  if docker inspect -f '{{json .NetworkSettings.Networks}}' "$P-station-1" | grep -q "${P}_default"; then rendu=oui; break; fi
  sleep 0.3
done
[ "$rendu" = oui ] || { echo "le réseau n'a pas pu être rendu à la Station : scénario abandonné" >&2; exit 2; }
fin_panne
attendre_retour 240 1
attendu "le rover de EX01 est coupé au plus le temps de la panne + 30 s : $(m rover1_coupure_max_s) s" le "$(m rover1_coupure_max_s)" $((DUREE + 30))
attendu "les autres bases ne sont pas touchées (rover de EX02, ≤ 3 s) : $(m rover2_coupure_max_s) s" le "$(m rover2_coupure_max_s)" 3
attendu "la Station revient seule : rover de EX01 resservi $(m rover1_retour_s) s après le retour du réseau (≤ 60 s)" le "$(m rover1_retour_s)" 60
if [ "$DUREE" -ge 300 ]; then
  attendre_fermeture base:silent:EX01 180
  a=$(alertes | awk '$1 == "base:silent:EX01"')
  attendu "une alerte « base muette » part en ≤ 120 s : ${a:-aucune}" sh -c "[ -n '$a' ] && [ '$(echo "$a" | cut -d' ' -f3)' -le 120 ]"
  attendu "l'alerte se referme seule après le retour : ${a:-aucune}" sh -c "[ -n '$a' ] && [ '$(echo "$a" | cut -d' ' -f4)' != ouverte ]"
fi
controle_donnees
note "premier signe pour le rover de EX01 : $(m rover1_premier_signe_s) s après la coupure"
conclure "$NUM" "réseau coupé entre une Station et le hub, $DUREE s"
