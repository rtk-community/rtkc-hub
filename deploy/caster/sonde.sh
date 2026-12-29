#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Sonde de santé du conteneur du caster, 2e partie (deploy/docker/caster.Dockerfile, HEALTHCHECK) :
# chaque port du bloc « listen: » de la configuration effective, celle que le caster a lue à son
# démarrage, doit être à l'écoute. Un port public resté fermé (2101, ou 2102 en TLS) est donc vu,
# et un port que le réglage ferme exprès (2101 en « 443 seulement ») n'est pas demandé.
# On lit la table des sockets du noyau, sans se connecter : une connexion nue toutes les 15 s sur les
# écouteurs TLS (2102) ou à ligne PROXY (2104) y serait une erreur de protocole.
# SONDE_CONF et SONDE_TCP ne servent qu'aux essais.
set -eu
conf=${SONDE_CONF:-/etc/rtkc/generated/caster.yaml}
tcp=${SONDE_TCP:-/proc/net/tcp /proc/net/tcp6}
ports=$(awk '
  /^[ \t]*(#|$)/ { next }
  /^listen:/ { dans = 1; next }
  /^[^ \t-]/ { dans = 0 }
  dans && /^[ \t]*(-[ \t]+)?port:[ \t]*[0-9]+/ { sub(/^[^:]*:[ \t]*/, ""); print $0 + 0 }' "$conf")
if [ -z "$ports" ]; then
  echo "caster : aucun port d'écoute lu dans $conf" >&2
  exit 1
fi
# État 0A : à l'écoute. L'adresse locale est « ADRESSE:PORT » en hexadécimal. Une table peut manquer (IPv6).
# Le noyau donne les écoutes en premier, puis une ligne par client : dès que tous les ports attendus
# sont vus, la lecture s'arrête, et sa durée ne dépend pas du nombre de clients.
# shellcheck disable=SC2086 # listes de ports et de fichiers
ouverts=$(cat $tcp 2> /dev/null | awk -v attendus="$(printf '%04X ' $ports)" '
  BEGIN { n = split(attendus, p, " "); for (i = 1; i <= n; i++) manque[p[i]]; reste = 0; for (x in manque) reste++ }
  $4 == "0A" { sub(/.*:/, "", $2); print $2; if ($2 in manque) { delete manque[$2]; if (--reste == 0) exit } }')
rc=0
for p in $ports; do
  if ! printf '%s\n' "$ouverts" | grep -qx "$(printf '%04X' "$p")"; then
    echo "caster : port $p réglé mais fermé" >&2
    rc=1
  fi
done
exit "$rc"
