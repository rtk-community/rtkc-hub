#!/bin/bash
# Conteneurs « ginan » et « ginan-mongo » du hub : la commande donnée ne tourne que si Ginan est allumé dans
# le hub (Réseau › SSR et PPP › Ginan). Éteint, elle est arrêtée : ni calcul, ni base, ni accès à internet.
#
# Le hub (gnss-ssr) écrit stations.yaml et secret.yaml quand Ginan est allumé, et « eteint » quand il ne l'est pas.
set -uo pipefail
HUB=${GINAN_HUB_DIR:-/ginan/hub}
PAUSE=${GINAN_PAUSE:-5}
DELAI=${GINAN_ARRET_S:-30}
pid=
[ "$#" -gt 0 ] || { echo "lanceur.sh : commande absente" >&2; exit 2; }

allume() { [ -s "$HUB/stations.yaml" ] && [ -s "$HUB/secret.yaml" ] && [ ! -e "$HUB/eteint" ]; }
vivant() { kill -0 -- "-$pid" 2>/dev/null; }

# Arrête la commande et tout ce qu'elle a lancé (son propre groupe de processus).
arreter() {
  [ -n "$pid" ] || return 0
  kill -TERM -- "-$pid" 2>/dev/null
  for _ in $(seq 1 "$DELAI"); do vivant || break; sleep 1; done
  kill -KILL -- "-$pid" 2>/dev/null
  wait "$pid" 2>/dev/null
  pid=
}
trap 'arreter; exit 0' TERM INT

dit=
while :; do
  if allume; then
    dit=
    if [ -z "$pid" ]; then
      echo "ginan : allumé dans le hub, démarrage"
      setsid "$@" &
      pid=$!
    elif ! kill -0 "$pid" 2>/dev/null; then
      wait "$pid"; code=$?
      arreter
      echo "ginan : arrêt inattendu (code $code), Docker relance le conteneur" >&2
      exit "$((code ? code : 1))"
    fi
  else
    if [ -n "$pid" ]; then
      echo "ginan : éteint dans le hub, arrêt"
      arreter
    fi
    [ -n "$dit" ] || echo "ginan : au repos, éteint dans le hub (Réseau › SSR et PPP › Ginan)"
    dit=1
  fi
  sleep "$PAUSE" &
  wait $! # interrompu par TERM, contrairement à un sleep au premier plan
done
