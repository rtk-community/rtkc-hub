#!/bin/bash
# Appels de l'API des rovers du Hub de RTK Community en curl (pack API rover, LISEZMOI.md).
#
#   HUB=https://hub.example.org bash exemples.sh
#   HUB=… RTKC_TOKEN=rv1.… bash exemples.sh        # avec les routes d'appareil
#
# Le jeton est lu dans l'environnement et passé dans l'en-tête Authorization, jamais dans l'URL.
set -euo pipefail
: "${HUB:?HUB=https://votre-hub requis}"
LAT=${LAT:-45.12}
LON=${LON:-3.45}
UA="MonApplication/1.0 (exemples.sh)"
j() { if command -v jq >/dev/null; then jq "$@"; else cat; fi; }

echo "== Méta (ce que ce hub sait faire)"
curl -fsS -A "$UA" "$HUB/api/v1/meta" | j '.rover'

echo "== Bases publiques (premières lignes)"
curl -fsS -A "$UA" "$HUB/api/v1/rover/bases" | j '[.bases[:5][] | {mountpoint, kind, state, health, fresh}]'

echo "== Base conseillée pour $LAT, $LON"
curl -fsS -A "$UA" "$HUB/api/v1/rover/advice?lat=$LAT&lon=$LON" | j '{recommended, reasons, warnings}'

echo "== Base conseillée pour une zone de mission"
curl -fsS -A "$UA" -X POST "$HUB/api/v1/rover/advice" -H 'content-type: application/json' \
  -d '{"zone":{"type":"Polygon","coordinates":[[[3.40,45.10],[3.50,45.10],[3.50,45.15],[3.40,45.15],[3.40,45.10]]]}}' \
  | j '{recommended, zone, zone_area_km2, warnings}'

if [ -n "${RTKC_TOKEN:-}" ]; then
  AUTH=(-H "Authorization: Bearer $RTKC_TOKEN")
  echo "== Ma session vue du hub"
  curl -fsS -A "$UA" "${AUTH[@]}" "$HUB/api/v1/rover/session" | j '.sessions'
  echo "== Mes événements (attente 5 s au plus)"
  curl -fsS -A "$UA" "${AUTH[@]}" "$HUB/api/v1/rover/events?after=0&wait_s=5" | j '{last_seq, events}'
  echo "== Ticket WebSocket (30 s, usage unique)"
  curl -fsS -A "$UA" "${AUTH[@]}" -X POST "$HUB/api/v1/rover/ws-ticket" | j .
fi
