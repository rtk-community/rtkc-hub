#!/usr/bin/env bash
# Contrôle RTK sur de vraies bases : active les lignes de base entre les bases données, attend,
# puis écrit un rapport (état des liaisons, fixation, écarts à la position déclarée, antennes,
# verdict de l'ajustement réseau). Aucune coordonnée n'est écrite, seulement des écarts.
#
#   ./scripts/rtk-reel.sh STN STN2 STN3            # banc : même antenne, ligne de base nulle
#   ./scripts/rtk-reel.sh -m 20 CT01 CT02 CT03     # 20 minutes d'attente (défaut 12)
#   ./scripts/rtk-reel.sh --off STN STN2 STN3      # désactive le contrôle RTK de ces bases
#
# Premier essai conseillé : le banc (plusieurs récepteurs sur une même antenne). La ligne de base
# y est nulle : les écarts attendus sont de quelques millimètres, quelles que soient l'antenne,
# l'atmosphère ou les orbites — un test du moteur sur données réelles sans aucune hypothèse.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
MIN=12
OFF=0
while [ $# -gt 0 ]; do
  case "$1" in
    -m) MIN="$2"; shift 2 ;;
    --off) OFF=1; shift ;;
    *) break ;;
  esac
done
[ $# -ge 2 ] || { echo "usage : $0 [-m minutes] [--off] MOUNTPOINT MOUNTPOINT [...]"; exit 2; }
MPS=("$@")
mkdir -p essais
R="essais/rtk-$(date +%Y%m%d-%H%M).txt"
exec > >(tee "$R") 2>&1
echo "== contrôle RTK sur $(hostname) le $(date -Is) — $(git rev-parse --short HEAD 2>/dev/null) : ${MPS[*]}"

command -v python3 >/dev/null || { echo "python3 manquant : sudo apt-get install -y python3"; exit 2; }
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
LIST=$(python3 -c "import json,sys; print(json.dumps(sys.argv[1:]))" "${MPS[@]}")

if [ "$OFF" = 1 ]; then
  api /bases/bulk -H 'content-type: application/json' -d "{\"mountpoints\":$LIST,\"set\":{\"rtk_enabled\":false}}" | json '"%d bases, %d modifiées" % (d["selected"], d["changed"])'
  exit 0
fi

echo "== bases"
for m in "${MPS[@]}"; do
  api "/bases/$m" > /tmp/rtk-base.json 2>/dev/null || { echo "  $m : inconnue du hub"; continue; }
  python3 - "$m" /tmp/rtk-base.json <<'EOF'
import json, sys
m, b = sys.argv[1], json.load(open(sys.argv[2]))
ant = (b.get("receiver") or {}).get("antenna") or "—"
rec = (b.get("receiver") or {}).get("receiver") or "—"
ref = "oui (%s)" % b["ref_source"] if b.get("ref_x") is not None else "NON : pas de référence, pas de contrôle possible"
print(f"  {m:12s} état {b['state']:10s} dernière donnée {b.get('last_seen_at') or '—'}")
print(f"  {'':12s} référence : {ref} ; antenne {ant} ; récepteur {rec}")
EOF
  # Ce que voit le décodeur (module ciel et signaux, même lecture que le RTK).
  api "/bases/$m/sky?hours=0.5" 2>/dev/null | python3 -c "
import json, sys
d = json.load(sys.stdin); su = d.get('suite') or {}
sats = d.get('sats') or []
sigs = sorted({s['sat'][:1] + k for s in sats for k in (s.get('cnr') or {})})
types = ' '.join('%s×%s' % (t, v.get('n', '?')) for t, v in sorted((su.get('types') or {}).items()))
print('  %-12s ciel (%s) : %d satellites, signaux %s' % ('', d.get('at') or 'aucun relevé', len(sats), ' '.join(sigs) or '—'))
print('  %-12s messages : %s ; époque « %s » toutes les %s s' % ('', types or '—', su.get('pattern') or '—', su.get('cadence_s') if su.get('cadence_s') is not None else '—'))
" 2>/dev/null || echo "  $(printf '%12s' '') ciel : indisponible"
done

echo "== activation (voisines par base : $(api /ppp | json 'd["settings"]["rtk_neighbours"]'), rayon $(api /ppp | json 'd["settings"]["rtk_max_km"]') km)"
api /bases/bulk -H 'content-type: application/json' -d "{\"mountpoints\":$LIST,\"set\":{\"rtk_enabled\":true}}" | json '"  %d bases, %d activées" % (d["selected"], d["changed"])'

echo "== attente : $MIN min (état toutes les 2 min)"
for i in $(seq 1 $((MIN / 2))); do
  sleep 120
  api /network | python3 -c "
import json, sys
d = json.load(sys.stdin); mps = set(sys.argv[1:])
ls = [l for l in d['links'] if l['mountpoint'] in mps]
fixed = sum(1 for l in ls if l['status'] == 'fixed')
print('  %2d min : %d liaisons, %d fixées' % ($i * 2, len(ls), fixed))
" "${MPS[@]}"
done

echo "== liaisons (écart de la base à sa position déclarée, calculé depuis la référence)"
api /network > /tmp/rtk-net.json
python3 - /tmp/rtk-net.json "${MPS[@]}" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1])); mps = set(sys.argv[2:])
for l in sorted((l for l in d["links"] if l["mountpoint"] in mps), key=lambda l: (l["mountpoint"], not l["is_primary"])):
    f = lambda v: "%+.3f" % v if v is not None else "  —  "
    share = "%3d %%" % round(100 * l["n_fixed"] / l["n_epochs"]) if l["n_epochs"] else "  — "
    print("  %-10s ← %-10s %5.1f km  %-10s fixées %s  E %s N %s U %s m  σU %s" % (
        l["mountpoint"], l["reference"], l["baseline_km"] or 0, l["status"], share,
        f(l["de"]), f(l["dn"]), f(l["du"]), "%.3f" % l["sigma_u"] if l["sigma_u"] is not None else "—"))
    if l.get("antennas"):
        print("  %-10s   antennes : %s" % ("", l["antennas"]))
    if l.get("detail"):
        print("  %-10s   %s" % ("", l["detail"]))
EOF

echo "== ajustement réseau"
python3 - /tmp/rtk-net.json "${MPS[@]}" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1])); mps = set(sys.argv[2:])
st = [x for x in d["stations"] if x["mountpoint"] in mps]
if not st:
    print("  pas encore d'ajustement (il faut des liaisons fixées depuis quelques minutes)")
for x in st:
    print("  %-10s %-9s E %+.3f N %+.3f U %+.3f m  liaisons %d, %d stations reliées, poids %.2f%s" % (
        x["mountpoint"], x["verdict"], x["de"], x["dn"], x["du"], x["n_links"], x["component_size"], x["prior_weight"],
        "" if x["identifiable"] else " (non identifiable : 3 stations reliées au moins)"))
EOF

echo "== charge"
docker stats --no-stream 2>/dev/null --format '{{.Name}} cpu {{.CPUPerc}} mem {{.MemUsage}}' | sed 's/rtkc-hub-//' | grep -E 'ppp|qc|backoffice' | sed 's/^/  /'
echo "== rapport : $R (le contrôle reste actif ; « $0 --off ${MPS[*]} » pour l'arrêter)"
