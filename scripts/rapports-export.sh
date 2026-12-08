#!/usr/bin/env bash
# Exporte, sur le Pi du hub, les rapports d'erreur des derniers jours (erreurs du hub lui-même,
# rapports des stations, des rovers et des applications) en un fichier à transmettre à un agent
# pour correction. Les textes sont déjà expurgés par le hub (jetons, mots de passe, phrases NMEA,
# adresses publiques) ; aucun identifiant d'appareil en clair. Rien n'est envoyé ailleurs.
#
#   ./scripts/rapports-export.sh            # 7 derniers jours, groupes ouverts et suivis
#   ./scripts/rapports-export.sh 48         # 48 dernières heures
#
# Résultat : ~/rapports-rtkc-AAAAMMJJ-HHMM.json (et un résumé à l'écran).
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
H_SINCE=${1:-168}
PORT=${HUB_HTTP_PORT:-$(grep -E "^HUB_HTTP_PORT=" .env 2>/dev/null | cut -d= -f2)}; PORT=${PORT:-80}
H="http://127.0.0.1:$PORT"
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)" 2>/dev/null; }
PW=${HUB_ADMIN_PASSWORD:-$(grep -E '^ADMIN_PASSWORD=' .env 2>/dev/null | cut -d= -f2-)}
login() { curl -fsS "$H/api/v1/auth/login" -H 'content-type: application/json' \
  -d "$(python3 -c "import json,sys; print(json.dumps({'username':'admin','password':sys.argv[1]}))" "$1")" 2>/dev/null | json 'd["token"]'; }
TOKEN=$(login "$PW")
if [ -z "$TOKEN" ] && [ -t 0 ]; then
  read -r -s -p "Mot de passe admin du back-office : " PW; echo
  TOKEN=$(login "$PW")
fi
unset PW
[ -n "$TOKEN" ] || { echo "connexion admin impossible"; exit 2; }
OUT="$HOME/rapports-rtkc-$(date +%Y%m%d-%H%M).json"
curl -fsS "$H/api/v1/reports/export?since_h=$H_SINCE" -H "authorization: Bearer $TOKEN" > "$OUT" \
  || { echo "export impossible (hub antérieur aux rapports d'erreur ? git pull puis mise à jour)"; exit 2; }
# Dernier contrôle : aucun jeton du hub ne doit figurer dans le fichier.
if grep -Eq 'st1\.[A-Za-z0-9]{12}\.|rv1\.[A-Za-z0-9]{12}\.' "$OUT"; then
  echo "un jeton apparaît dans l'export : fichier supprimé, à signaler"; rm -f "$OUT"; exit 2
fi
python3 - "$OUT" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
g = d["groups"]
print(f"== {len(g)} groupes de rapports sur {d['since_h']} h (hub {d['hub_version']})")
for x in g[:25]:
    print(f"  {x['level']:7s} {x['origin']:7s} ×{x['count']:<5d} {x['software'][:18]:18s} {x['code'][:28]:28s} {x['message'][:70]}")
if len(g) > 25:
    print(f"  … et {len(g) - 25} autres")
PY
echo
echo "Fichier à transmettre : $OUT"
