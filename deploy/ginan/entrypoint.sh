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
  echo "ginan : $HUB/stations.yaml ou secret.yaml absent : Ginan activé dans le hub (Réseau › Calculs GNSS › Ginan) et HUB_GINAN_DIR défini pour le service ssr ?" >&2
  exit 1
fi
[ -s /ginan/antex/igs20.atx ] || echo "ginan : /ginan/antex/igs20.atx absent (./data/antex du hub)" >&2

cd /ginan
STATIONS="$HUB/stations.yaml"
# Compte de service du hub (NTRIP_SERVICE_PASSWORD, rover.auth du caster C23) : Ginan lit les bases
# avec lui, réservées aux comptes comprises. Le hub écrit les adresses de lecture sans identifiant
# (« …_root: "http://caster:2101/" ») ; une copie privée de stations.yaml les reçoit ici, refaite
# dès que l'original change (Ginan relit ses fichiers quand ils changent). Sans mot de passe :
# l'original, comme avant.
if [ -n "${NTRIP_SERVICE_PASSWORD:-}" ]; then
  if ! [[ "$NTRIP_SERVICE_PASSWORD" =~ ^[A-Za-z0-9]+$ ]]; then
    echo "ginan : NTRIP_SERVICE_PASSWORD hors de [A-Za-z0-9] (deploy/install.sh le tire ainsi) : lecture sans compte" >&2
  else
    PRIVE=${GINAN_PRIVE_DIR:-/tmp/rtkc-ginan}
    mkdir -p "$PRIVE" && chmod 700 "$PRIVE"
    deriver() {
      # awk lit le mot de passe dans son environnement : jamais sur une ligne de commande (ps).
      MDP="$NTRIP_SERVICE_PASSWORD" awk '
        /^    [a-z_]+_root: "http:\/\/[^"@\/]+\/"$/ { sub(/"http:\/\//, "\"http://hub-services:" ENVIRON["MDP"] "@") }
        { print }' \
        "$HUB/stations.yaml" >"$PRIVE/.stations.tmp" && chmod 600 "$PRIVE/.stations.tmp" &&
        mv -f "$PRIVE/.stations.tmp" "$PRIVE/stations.yaml"
    }
    deriver
    STATIONS="$PRIVE/stations.yaml"
    ( avant=$(stat -c %Y "$HUB/stations.yaml" 2>/dev/null)
      while sleep 15; do
        m=$(stat -c %Y "$HUB/stations.yaml" 2>/dev/null) || continue
        [ "$m" = "$avant" ] || { deriver && avant=$m; }
      done ) &
  fi
fi
CONF=("$HERE/reseau.yaml" "$STATIONS" "$HUB/secret.yaml")
if [ "${GINAN_DRY_RUN:-0}" = 1 ]; then
  exec pea --dry-run --config "${CONF[@]}"
fi
exec pea --config "${CONF[@]}" ${GINAN_EXTRA_ARGS:-}
