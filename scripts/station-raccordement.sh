#!/usr/bin/env bash
# Prépare, sur le Pi du hub, les fichiers de raccordement d'un poste de station (PC d’un agent ou
# station RTKBase) à l'API des stations, pour UNE base :
#   - l'AC du hub (hub-ca.pem) et son empreinte SHA-256 complète (hub-ca.sha256.txt, publique) ;
#   - un jeton de lecture « status:read » (station-token, mode 0600, jamais affiché) ;
#   - avec --vpn : la configuration WireGuard du pair (wg-<base>.conf, mode 0600, jamais affichée).
# Tout est écrit dans ~/raccordement-station/<base>-<date>/ (mode 0700). Rien n'est envoyé ailleurs.
#
#   ./scripts/station-raccordement.sh STN2            # réseau local : https://<IP du Pi>:8443
#   ./scripts/station-raccordement.sh STN2 --vpn      # + pair WireGuard (adresse du hub 10.88.0.1)
#   ./scripts/station-raccordement.sh STN STN2 STN3 STN4   # plusieurs bases, une seule connexion
#
# Garde-fous : refuse --vpn si la base a déjà un pair WireGuard (le recréer couperait son tunnel
# actuel ; --remplacer-vpn pour le faire sciemment) ; jeton de 30 jours, révocable par
#   DELETE /api/v1/station-tokens/<identifiant>  (identifiant affiché, jamais le secret).
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
MPS=(); OPTS=()
VPN=0; REPLACE=0; DAYS=30
for a in "$@"; do
  case "$a" in
    --vpn) VPN=1; OPTS+=("$a") ;;
    --remplacer-vpn) VPN=1; REPLACE=1; OPTS+=("$a") ;;
    -*) echo "option inconnue : $a"; exit 2 ;;
    *) MPS+=("$a") ;;
  esac
done
[ "${#MPS[@]}" -ge 1 ] || { echo "usage : $0 MOUNTPOINT [MOUNTPOINT…] [--vpn | --remplacer-vpn]"; exit 2; }
command -v python3 >/dev/null || { echo "python3 manquant"; exit 2; }
MP="${MPS[0]}"

PORT=${HUB_HTTP_PORT:-$(grep -E "^HUB_HTTP_PORT=" .env 2>/dev/null | cut -d= -f2)}; PORT=${PORT:-80}
H="http://127.0.0.1:$PORT"
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)" 2>/dev/null; }
PW=${HUB_ADMIN_PASSWORD:-$(grep -E '^ADMIN_PASSWORD=' .env 2>/dev/null | cut -d= -f2-)}
login() { curl -fsS "$H/api/v1/auth/login" -H 'content-type: application/json' \
  -d "$(python3 -c "import json,sys; print(json.dumps({'username':'admin','password':sys.argv[1]}))" "$1")" 2>/dev/null | json 'd["token"]'; }
# Session admin transmise d'un lancement à l'autre (plusieurs bases) : jamais affichée ni écrite.
TOKEN=${HUB_ADMIN_SESSION:-}
[ -n "$TOKEN" ] || TOKEN=$(login "$PW")
if [ -z "$TOKEN" ] && [ -t 0 ]; then
  read -r -s -p "Mot de passe admin du back-office : " PW; echo
  TOKEN=$(login "$PW")
fi
unset PW
[ -n "$TOKEN" ] || { echo "connexion admin impossible"; exit 2; }
if [ "${#MPS[@]}" -gt 1 ]; then
  RC=0
  for m in "${MPS[@]}"; do
    echo "######## $m"
    HUB_ADMIN_SESSION="$TOKEN" "$0" "$m" "${OPTS[@]}" || RC=2
  done
  exit $RC
fi
api() { curl -fsS "$H/api/v1$1" -H "authorization: Bearer $TOKEN" "${@:2}"; }

api "/bases?q=$MP" | python3 -c "import sys,json; d=json.load(sys.stdin); l=d.get('items') or []; sys.exit(0 if any(b.get('mountpoint')==sys.argv[1] for b in l) else 1)" "$MP" \
  || { echo "base $MP inconnue du hub"; exit 2; }

if [ "$VPN" = 1 ]; then
  V=$(api /vpn) || { echo "lecture de l'état du VPN impossible"; exit 2; }
  [ "$(echo "$V" | json 'd["enabled"]')" = True ] || { echo "VPN désactivé sur le hub : WG_ENABLE=1 dans .env, puis ./deploy/install.sh"; exit 2; }
  [ "$(echo "$V" | json 'd["endpoint"] or ""')" != "" ] || { echo "WG_ENDPOINT non défini dans .env (sur le réseau local : <IP du Pi>:51820), puis docker compose up -d backoffice"; exit 2; }
  [ "$(echo "$V" | json 'd.get("server_public_key") or ""')" != "" ] || {
    echo "clé publique du serveur WireGuard absente sur le Pi (data/wireguard/server.pub) :"
    echo "le service WireGuard de l'hôte n'est pas installé. WG_ENABLE=1 dans .env, puis sudo ./deploy/install.sh"
    exit 2; }
  HAS=$(echo "$V" | python3 -c "import sys,json; d=json.load(sys.stdin); print(any(p['mountpoint']==sys.argv[1] for p in d['peers']))" "$MP")
  if [ "$HAS" = True ] && [ "$REPLACE" = 0 ]; then
    echo "la base $MP a déjà un pair WireGuard : le recréer couperait son tunnel actuel."
    echo "Choisir une base sans pair, ou relancer avec --remplacer-vpn en connaissance de cause."
    exit 2
  fi
fi

OUT="$HOME/raccordement-station/$MP-$(date +%Y%m%d-%H%M)"
umask 077
mkdir -p "$OUT"
chmod 700 "$HOME/raccordement-station" "$OUT"

# AC du hub (publique) et empreinte complète.
api /station-ca > "$OUT/.ca.json" || { echo "AC du hub indisponible (HTTPS non initialisé ?)"; exit 2; }
python3 - "$OUT" <<'EOF'
import json, sys, os, hashlib, base64, re
out = sys.argv[1]
d = json.load(open(os.path.join(out, ".ca.json")))
pem = d["ca_pem"]
open(os.path.join(out, "hub-ca.pem"), "w").write(pem)
# Recalcul indépendant de l'empreinte à partir du PEM, comparée à celle du hub.
der = base64.b64decode("".join(re.findall(r"^[A-Za-z0-9+/=]+$", pem, re.M)))
fp = ":".join(f"{b:02X}" for b in hashlib.sha256(der).digest())
hub = d["ca_fingerprint_sha256"].upper()
if fp != hub:
    sys.exit(f"empreinte recalculée différente de celle du hub : {fp} / {hub}")
open(os.path.join(out, "hub-ca.sha256.txt"), "w").write(fp + "\n")
os.chmod(os.path.join(out, "hub-ca.pem"), 0o644)
os.chmod(os.path.join(out, "hub-ca.sha256.txt"), 0o644)
print(fp)
EOF
FP_OK=$?
rm -f "$OUT/.ca.json"
[ "$FP_OK" = 0 ] || exit 2

# Jeton de lecture, écrit directement dans le fichier (jamais affiché).
api "/bases/$MP/station-tokens" -H 'content-type: application/json' \
  -d "{\"scopes\":[\"status:read\"],\"expires_days\":$DAYS}" \
  | python3 -c "import sys,json; t=json.load(sys.stdin)['token']; open(sys.argv[1],'w').write(t+'\n'); print(t.split('.')[1])" "$OUT/station-token" > "$OUT/.tid" \
  || { echo "émission du jeton impossible"; exit 2; }
chmod 600 "$OUT/station-token"
TID=$(cat "$OUT/.tid"); rm -f "$OUT/.tid"

# Pair WireGuard (facultatif), écrit directement dans le fichier (jamais affiché).
ADDR=""
if [ "$VPN" = 1 ]; then
  # Sans -f : en cas de refus, le message d'erreur du hub (sans secret) est affiché.
  curl -sS "$H/api/v1/bases/$MP/vpn" -X POST -H "authorization: Bearer $TOKEN" -o "$OUT/.vpn.json" -w '%{http_code}' > "$OUT/.code"
  CODE=$(cat "$OUT/.code"); rm -f "$OUT/.code"
  if [ "$CODE" != 200 ]; then
    echo "création du pair WireGuard refusée par le hub (HTTP $CODE) : $(json 'd.get("error") or d' < "$OUT/.vpn.json")"
    rm -f "$OUT/.vpn.json"
    echo "L'AC et le jeton sont prêts dans $OUT (suffisants sur le réseau local : https://<IP du Pi>:8443)."
    exit 2
  fi
  python3 -c "import sys,json; d=json.load(open(sys.argv[2])); open(sys.argv[1],'w').write(d['wireguard_config'].rstrip()+'\n'); print(d['address'])" "$OUT/wg-$MP.conf" "$OUT/.vpn.json" > "$OUT/.addr" \
    || { rm -f "$OUT/.vpn.json"; echo "réponse du hub illisible pour le pair WireGuard"; exit 2; }
  rm -f "$OUT/.vpn.json"
  chmod 600 "$OUT/wg-$MP.conf"
  ADDR=$(cat "$OUT/.addr"); rm -f "$OUT/.addr"
fi

LAN=$(hostname -I 2>/dev/null | awk '{print $1}')
TPORT=${HUB_TLS_PORT:-$(grep -E "^HUB_TLS_PORT=" .env 2>/dev/null | cut -d= -f2)}; TPORT=${TPORT:-8443}
cat > "$OUT/LISEZMOI.txt" <<EOF
Raccordement à l'API des stations du Hub de RTK Community — base $MP — $(date -Is)

Fichiers :
  hub-ca.pem          AC du hub (publique)
  hub-ca.sha256.txt   empreinte SHA-256 complète de l'AC (publique)
  station-token       jeton status:read, $DAYS jours (SECRET, 0600) — identifiant public : $TID
$( [ "$VPN" = 1 ] && echo "  wg-$MP.conf        pair WireGuard, adresse $ADDR (SECRET, 0600)" )

Adresses :
  réseau local : https://$LAN:$TPORT
$( [ "$VPN" = 1 ] && echo "  tunnel       : https://10.88.0.1:$TPORT (après wg-quick up)" )

Copier ce dossier sur le poste de la station HORS de OneDrive et de tout dossier synchronisé,
puis supprimer la copie du Pi (le hub garde seulement l'empreinte du jeton) :
  rm -r "$OUT"
Révocation du jeton : DELETE /api/v1/station-tokens/$TID
EOF
chmod 644 "$OUT/LISEZMOI.txt"

echo
echo "== fichiers prêts dans $OUT (dossier 0700)"
ls -l "$OUT" | sed 's/^/   /'
echo
echo "   empreinte SHA-256 de l'AC : $(cat "$OUT/hub-ca.sha256.txt")"
echo "   identifiant du jeton (public) : $TID"
[ "$VPN" = 1 ] && echo "   adresse du pair WireGuard : $ADDR ; hub : 10.88.0.1"
echo "   adresse locale : https://$LAN:$TPORT"
echo
echo "Ni le jeton ni la clé WireGuard ne sont affichés. Copier le dossier hors OneDrive, puis : rm -r \"$OUT\""
