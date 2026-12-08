#!/usr/bin/env bash
# P7 : la Station de EX01 redémarre avec une horloge en avance d'une heure, émet ainsi pendant
# DUREE secondes (défaut 180), puis redémarre à l'heure. L'horloge est faussée dans le conteneur de
# la Station seulement, par la bibliothèque libfaketime (paquet « libfaketime » de la machine
# d'essai : outil d'essai, rien n'est ajouté au produit). Sans elle, le scénario dit « non joué »
# et sort avec le code 2. Le saut passe par un redémarrage parce que le simulateur ne supporte pas
# que l'heure change sous lui (il envoie une heure de flux d'un coup, ou se tait une heure) : ce
# serait mesurer le simulateur, pas le hub.
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
DUREE=${DUREE:-180}
FAUX=${LIBFAKETIME:-$(find /usr/lib -name 'libfaketime.so.1' 2>/dev/null | head -n 1)}
[ -n "$FAUX" ] && [ -f "$FAUX" ] || { echo "P7 non joué : libfaketime absente (apt-get install libfaketime)" >&2; exit 2; }
monter
chauffe 30
latence() {  # latence moyenne (ms) des fenêtres de contrôle qualité de <base> entre deux instants
  sql -c "SELECT COALESCE(round(avg(latency_ms_avg))::text, 'aucune fenêtre') FROM stream_qc
          WHERE mountpoint = '$1' AND at >= to_timestamp($2) AND at < to_timestamp($3)"
}
AVANT=$(latence EX01 "$(( $(date +%s) - 30 ))" "$(date +%s)")
debut_panne "l'horloge de la Station de EX01 saute de +1 h, $DUREE s"
STATION_DOCKER=(-v "$FAUX:/faketime.so:ro" -e LD_PRELOAD=/faketime.so -e FAKETIME=+3600)
lancer_station 1
STATION_DOCKER=()
sleep "$DUREE"
note "heure dans le conteneur de la Station : $(docker exec "$P-station-1" date -u +%H:%M:%S) ; heure vraie : $(date -u +%H:%M:%S)"
FEN=$(sql -c "SELECT count(*) || ' fenêtres, dont ' || count(latency_ms_avg) || ' avec une latence' FROM stream_qc
              WHERE mountpoint = 'EX01' AND frames > 0 AND at >= to_timestamp(${T0%.*} + 20)")
PENDANT=$(latence EX01 "$(( ${T0%.*} + 20 ))" "$(date +%s)")
a_pendant=$(alertes | awk '$1 ~ /EX01/')
lancer_station 1
fin_panne
attendre_retour 120 1
sleep 30
APRES=$(latence EX01 "$(( ${T1%.*} + 20 ))" "$(date +%s)")
note "latence moyenne mesurée par le contrôle qualité pour EX01 : avant $AVANT ms ; pendant $PENDANT ms ($FEN) ; après $APRES ms"
note "rover de EX01 : plus longue coupure $(m rover1_coupure_max_s) s (les deux redémarrages de la Station compris)"
note "la sonde compte des octets : elle ne dit pas si un rover saurait se servir de corrections datées d'une heure plus tard"
attendu "une alerte part en ≤ 120 s (flux daté dans le futur) : ${a_pendant:-aucune}" \
  sh -c "[ -n '$a_pendant' ] && [ '$(echo "$a_pendant" | head -n 1 | cut -d' ' -f3)' -le 120 ]"
attendu "le hub ne plante pas : /health anormal $(m health_coupure_max_s) s, back-office $(m admin_coupure_max_s) s" \
  sh -c "[ '$(m health_coupure_max_s)' = 0 ] && [ '$(m admin_coupure_max_s)' = 0 ]"
r=$(dc ps -a --format '{{.Service}} {{.Status}}' | grep -ciE 'restarting|exited' || true)
attendu "aucun service du hub n'a redémarré ni ne s'est arrêté : $r" [ "$r" = 0 ]
attendu "les autres bases ne sont pas touchées (rover de EX02, ≤ 3 s) : $(m rover2_coupure_max_s) s" le "$(m rover2_coupure_max_s)" 3
attendu "retour seul en ≤ 120 s quand l'horloge est remise : $(m retour_s) s" le "$(m retour_s)" 120
attendu "la latence mesurée redevient normale après la remise à l'heure : $APRES ms (avant : $AVANT ms)" \
  sh -c "[ '$APRES' != 'aucune fenêtre' ] && [ '$APRES' -ge -1000 ] && [ '$APRES' -le 5000 ]"
controle_donnees
conclure P7 "l'horloge d'une Station saute de +1 h, $DUREE s"
