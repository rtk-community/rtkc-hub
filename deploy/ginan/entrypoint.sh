#!/bin/bash
# Conteneur « ginan » du hub (profil compose « ginan ») : tables fixes, attente des fichiers
# écrits par le hub, puis Ginan en mode réseau. Ginan relit ses fichiers de configuration quand
# ils changent (bases ajoutées ou retirées dans le hub) ; les tables sont rafraîchies chaque jour.
set -uo pipefail
HERE=/opt/rtkc
HUB=${GINAN_HUB_DIR:-/ginan/hub}
PRODUCTS=${GINAN_PRODUCTS:-/ginan/products}

"$HERE/produits.sh" "$PRODUCTS" || echo "ginan : tables incomplètes, Ginan démarre quand même" >&2
( while sleep 86400; do "$HERE/produits.sh" "$PRODUCTS" >/dev/null || true; done ) &

for _ in $(seq 1 120); do
  [ -s "$HUB/stations.yaml" ] && [ -s "$HUB/secret.yaml" ] && break
  sleep 5
done
if ! [ -s "$HUB/stations.yaml" ] || ! [ -s "$HUB/secret.yaml" ]; then
  echo "ginan : $HUB/stations.yaml ou secret.yaml absent : Ginan activé dans le hub (Moteur GNSS → Ginan) et HUB_GINAN_DIR défini pour le service ssr ?" >&2
  exit 1
fi
[ -s /ginan/antex/igs20.atx ] || echo "ginan : /ginan/antex/igs20.atx absent (./data/antex du hub)" >&2

cd /ginan
CONF=("$HERE/reseau.yaml" "$HUB/stations.yaml" "$HUB/secret.yaml")
if [ "${GINAN_DRY_RUN:-0}" = 1 ]; then
  exec pea --dry-run --config "${CONF[@]}"
fi
exec pea --config "${CONF[@]}" ${GINAN_EXTRA_ARGS:-}
