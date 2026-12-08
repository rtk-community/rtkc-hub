#!/usr/bin/env bash
# Réponses de l'API des stations v1 pour de vraies bases, du point de vue de chaque station :
# émet un jeton de lecture d'un jour par base, vérifie le contrat (scripts/station-api-check.py),
# enregistre les réponses JSON, puis révoque les jetons. Aucun jeton n'est affiché ni écrit ;
# les réponses ne contiennent aucune coordonnée (vérifié), seulement des écarts.
#
#   ./scripts/api-station-banc.sh STN STN2 STN4
#   ./scripts/api-station-banc.sh -c ~/client-station STN     # + client de station d’un agent (boucle locale)
#
# Résultat : essais/api-station-AAAAMMJJ-HHMM/<base>/*.json et un rapport .txt à côté.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
CLIENT=""
while [ $# -gt 0 ]; do
  case "$1" in
    -c) CLIENT="$2"; shift 2 ;;
    *) break ;;
  esac
done
[ $# -ge 1 ] || { echo "usage : $0 [-c dossier_du_client] MOUNTPOINT [...]"; exit 2; }
command -v python3 >/dev/null || { echo "python3 manquant : sudo apt-get install -y python3"; exit 2; }
OUT="essais/api-station-$(date +%Y%m%d-%H%M)"
mkdir -p "$OUT"
exec > >(tee "$OUT.txt") 2>&1
echo "== API des stations sur $(hostname) le $(date -Is) — $(git rev-parse --short HEAD 2>/dev/null) : $*"

PORT=$(grep -E '^HUB_HTTP_PORT=' .env | cut -d= -f2); PORT=${PORT:-80}
PW=${HUB_ADMIN_PASSWORD:-$(grep -E '^ADMIN_PASSWORD=' .env | cut -d= -f2-)}
H="http://127.0.0.1:$PORT"
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)" 2>/dev/null; }
login() { curl -fsS "$H/api/v1/auth/login" -H 'content-type: application/json' \
  -d "$(python3 -c "import json,sys; print(json.dumps({'username':'admin','password':sys.argv[1]}))" "$1")" 2>/dev/null | json 'd["token"]'; }
AUTH=$(curl -fsS "$H/health" 2>/dev/null | json 'd.get("auth","on")')
if [ "$AUTH" = off ]; then TOKEN=dev; else TOKEN=$(login "$PW"); fi
if [ -z "$TOKEN" ] && [ -t 0 ]; then
  read -r -s -p "Mot de passe admin du back-office : " PW; echo
  TOKEN=$(login "$PW")
fi
[ -n "$TOKEN" ] || { echo "connexion admin impossible"; exit 2; }
unset PW
api() { if [ "$TOKEN" = dev ]; then curl -fsS "$H/api/v1$1" "${@:2}"; else curl -fsS "$H/api/v1$1" -H "authorization: Bearer $TOKEN" "${@:2}"; fi; }

curl -fsS "$H/api/v1/meta" >/dev/null 2>&1 || { echo "  /api/v1/meta absent : hub antérieur à l'API des stations (git pull, update)"; exit 2; }
# Les routes de station exigent HTTPS (sauf boucle locale du conteneur) : AC du hub dans data/tls.
SH="$H"; CAF=""
TPORT=$(grep -E '^HUB_TLS_PORT=' .env | cut -d= -f2); TPORT=${TPORT:-8443}
if [ -r data/tls/ca.pem ]; then
  SH="https://127.0.0.1:$TPORT"; CAF="$PWD/data/tls/ca.pem"
  echo "  —      HTTPS : $SH, AC du hub $(api /station-ca | json 'd["ca_fingerprint_sha256"][:23]')…"
elif [ -e data/tls ]; then
  echo "  data/tls/ca.pem illisible : sudo chmod 755 data/tls, puis relancer"; exit 2
fi

FAIL=0
for m in "$@"; do
  echo "== $m"
  ST=$(api "/bases/$m/station-tokens" -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":1}' | json 'd["token"]')
  if [ -z "$ST" ]; then echo "  ÉCHEC  émission du jeton (base inconnue ?)"; FAIL=1; continue; fi
  TID=$(echo "$ST" | cut -d. -f2)
  STATION_TOKEN="$ST" STATION_CAFILE="$CAF" python3 scripts/station-api-check.py "$SH" "$m" "$OUT/$m" || FAIL=1
  if [ -n "$CLIENT" ]; then
    echo "  —      client de station (un agent) :"
    STATION_TOKEN="$ST" STATION_CAFILE="$CAF" python3 scripts/station-interop.py "$CLIENT" "$SH" "$m" | sed 's/^/         /' || FAIL=1
  fi
  api "/station-tokens/$TID" -X DELETE >/dev/null && echo "  —      jeton $TID révoqué" || { echo "  ÉCHEC  révocation du jeton $TID"; FAIL=1; }
  unset ST
done
echo "== réponses : $OUT/ ; rapport : $OUT.txt"
[ "$FAIL" = 0 ] && echo "== bilan : contrat respecté pour $*" || echo "== bilan : au moins un échec (voir ci-dessus)"
exit $FAIL
