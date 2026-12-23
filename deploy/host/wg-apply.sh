# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Pose l'outil rtkc-hub-wg-apply (lancé en root par rtkc-hub-wg.service). Sourcé par
# deploy/install.sh et deploy/update.sh : une installation existante reçoit le même outil.
#
# peers.conf est écrit par le back-office, un conteneur sans privilèges. L'outil ne recopie donc
# que les lignes d'une liste de pairs : une autre ligne (une section [Interface] avec PostUp, par
# exemple, que wg-quick exécuterait en root) fait refuser le fichier, et l'ancienne configuration
# reste en place.
#
#   poser_wg_apply <dossier du hub> [destination] [dossier WireGuard]
poser_wg_apply() {
  local hub="$1" dest="${2:-/usr/local/sbin/rtkc-hub-wg-apply}" wg="${3:-/etc/wireguard}"
  cat > "$dest.nouveau" <<EOF
#!/bin/bash
# Assemble wghub.conf (interface + pairs générés par le back-office) et l'applique à chaud.
set -eu
umask 077
PAIRS="$hub/data/wireguard/peers.conf"
WG="$wg"
EOF
  cat >> "$dest.nouveau" <<'EOF'
refus() { echo "rtkc-hub-wg-apply : $* ; ancienne configuration gardée" >&2; exit 1; }
[ -f "$PAIRS" ] && [ ! -L "$PAIRS" ] || refus "$PAIRS absent, ou lien symbolique"
tmp="$(mktemp "$WG/.wghub.XXXXXX")"
trap 'rm -f "$tmp" "$tmp.pairs"' EXIT
# Une seule lecture : le fichier contrôlé est celui qui est recopié.
cat "$PAIRS" > "$tmp.pairs"
if LC_ALL=C grep -Evq \
  -e '^[[:space:]]*$' -e '^#[^[:cntrl:]]*$' -e '^\[Peer\]$' \
  -e '^(PublicKey|PresharedKey) = [A-Za-z0-9+/]{43}=$' \
  -e '^AllowedIPs = [0-9A-Fa-f:./, ]+$' \
  -e '^Endpoint = [A-Za-z0-9.:_-]+$' -e '^Endpoint = \[[0-9A-Fa-f:]+\]:[0-9]+$' \
  -e '^PersistentKeepalive = [0-9]+$' "$tmp.pairs"; then
  refus "ligne inattendue dans $PAIRS"
fi
cat "$WG/wghub.base" "$tmp.pairs" > "$tmp"
mv -f "$tmp" "$WG/wghub.conf"
if ip link show wghub >/dev/null 2>&1; then
  wg syncconf wghub <(wg-quick strip wghub)
else
  systemctl restart wg-quick@wghub
fi
EOF
  chmod 0755 "$dest.nouveau"
  mv -f "$dest.nouveau" "$dest"
}
