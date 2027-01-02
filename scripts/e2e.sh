#!/usr/bin/env bash
# Essai de bout en bout sans Docker : caster (fork) + PostgreSQL + back-office + QC + relais + VBS
# (doublure ou vrai vbsd) + moteur GNSS (post-traitement, combinaison SSR, PPP temps réel), une base
# simulée, une base « monde » physiquement cohérente et des rovers simulés (profils de mouvement).
# Utilisé par la CI ; lançable en local (≈ 15 min).
#
#   DATABASE_URL=postgres://hub:hubtest@127.0.0.1/hub ./scripts/e2e.sh
#
# Prérequis : base PostgreSQL vide accessible par DATABASE_URL, dépendances du caster installées,
# binaires construits (cargo build) — le script les construit au besoin.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
W="$(mktemp -d)"
PIDS=()
cleanup() {
  local rc=$?
  for p in "${PIDS[@]:-}"; do pkill -P "$p" 2>/dev/null || true; kill "$p" 2>/dev/null || true; done
  # Programmes lancés depuis $W (station OTA relancée par le lanceur sur bin/9.9.9) : hors de
  # PIDS, ils survivaient à l'essai et tenaient leur port au suivant. Repérés par leur exécutable.
  for e in /proc/[0-9]*/exe; do
    case "$(readlink "$e" 2>/dev/null)" in "$W"/*) p=${e#/proc/}; kill "${p%/exe}" 2>/dev/null || true ;; esac
  done
  # Doublures de récepteurs et stations lancées hors de PIDS (blocs firmware) : leur ligne de
  # commande cite le dossier unique de l'essai. Après un échec, elles tenaient 18077 au suivant.
  for c in /proc/[0-9]*/cmdline; do
    p=${c#/proc/}; p=${p%/cmdline}; [ "$p" = $$ ] && continue
    { tr '\0' ' ' < "$c"; } 2>/dev/null | grep -qF -- "$W/" && kill "$p" 2>/dev/null || true
  done
  # Réussite : le dossier de travail (≈ 0,5 Go par essai) est effacé ; en échec il reste pour les
  # journaux (E2E_KEEP=1 le garde toujours). On attend d'abord la fin de ceux qui y écrivent encore :
  # un programme du hub met parfois plus d'une seconde à s'arrêter, et l'effacement échouait alors.
  if [ "$rc" = 0 ] && [ -z "${E2E_KEEP:-}" ]; then
    attendre_fin_essai "$W" || true
    rm -rf "$W" || { sleep 2; rm -rf "$W"; }
  fi
}
# Programmes qui tiennent encore le dossier $1 : exécutable, dossier courant ou fichier ouvert.
tiennent_dossier() {
  { find /proc/[0-9]*/exe /proc/[0-9]*/cwd /proc/[0-9]*/fd -maxdepth 1 -lname "$1/*" -print 2>/dev/null || true; } \
    | cut -d/ -f3 | sort -u | { grep -vxF -e "$$" -e "$BASHPID" || true; }
}
# Au plus 15 s d'arrêt normal, puis arrêt forcé de ce qui reste, nommé dans le journal.
attendre_fin_essai() {
  local restent="" p fin=$((SECONDS + 15))
  while restent=$(tiennent_dossier "$1"); [ -n "$restent" ] && [ "$SECONDS" -lt "$fin" ]; do sleep 0.5; done
  for p in $restent; do
    echo "  arrêt forcé : $p ($(cat "/proc/$p/comm" 2>/dev/null || true))" >&2
    kill -9 "$p" 2>/dev/null || true
  done
  sleep 1
}
trap cleanup EXIT
fail() {
  echo "ÉCHEC : $*" >&2; echo "--- journaux dans $W" >&2; tail -n 30 "$W"/*.log >&2 || true
  # En CI : le message et la fin des journaux utiles en annotation (les journaux ne sont pas lisibles autrement).
  if [ -n "${GITHUB_ACTIONS:-}" ]; then
    m="$* | backoffice: $(tail -n 6 "$W/backoffice.log" 2>/dev/null | tr '\n' ' ') | qc: $(tail -n 4 "$W/qc.log" 2>/dev/null | tr '\n' ' ')"
    [ -f "$W/ppp.log" ] && m="$m | ppp: $(tail -n 4 "$W/ppp.log" 2>/dev/null | tr '\n' ' ') | ssr: $(tail -n 4 "$W/ssr.log" 2>/dev/null | tr '\n' ' ')"
    echo "::error title=e2e::$(printf '%s' "$m" | cut -c1-3500 | sed 's/%/%25/g')"
  fi
  exit 1
}
ok() { echo "  ok  $*"; }
# Écarts connus : contrôle toujours lancé, signalé comme connu (scripts/ecarts-connus.sh).
# shellcheck source=scripts/ecarts-connus.sh
. "$ROOT/scripts/ecarts-connus.sh"
# Comme grep -q, mais lit toute l'entrée : avec pipefail, grep -q qui sort tôt casse le tube.
has() { grep "$@" >/dev/null; }
# Station de RTK Community : plus de code d'action (#136). Toute écriture exige
# d'être connecté (401 login_required, ou login_setup_required tant qu'aucun mot de passe n'est
# choisi) ; le mot de passe se crée une fois depuis le réseau local, puis un script le donne en
# HTTP Basic (le nom est ignoré). st_setup <hôte:port> <dossier> le crée sur une station neuve.
ST_PW='mot de passe e2e'
ST_AUTH=(-u "e2e:$ST_PW")
ST_BAD=(-u "e2e:pas le bon mot de passe")
st_setup() {
  local c
  c=$(curl -s -o "$2/login.json" -w '%{http_code}' -X POST "$1/api/login/setup" -H 'content-type: application/json' -d "{\"password\":\"$ST_PW\"}")
  [ "$c" = 200 ] || fail "station $1 : création du mot de passe ($c) : $(cat "$2/login.json")"
  [ "$(stat -c %a "$2/secrets/ui-password")" = 600 ] || fail "station $1 : secrets/ui-password absent ou lisible"
  grep -qF "$ST_PW" "$2/secrets/ui-password" && fail "station $1 : mot de passe gardé en clair"
  return 0
}

: "${DATABASE_URL:?DATABASE_URL requis (base vide)}"
PORT_C=12101; PORT_CADM=12103; PORT_CPROXY=12104; PORT_H=18080; PORT_V=12102
B="$ROOT/target/debug"
# Hub essayé (sortie du Rust du hub, étape 2 : docs/hub-c/sortie-du-rust.md) :
#   E2E_HUB=rust (défaut tant que crates/hub existe) : programmes Rust de target/debug ;
#   E2E_HUB=c : programmes C de c/rtkc-hub, sous les noms des programmes Rust (comme dans
#   l'image livrée), avec leurs données prises dans le dépôt.
E2E_HUB=${E2E_HUB:-rust}
case "$E2E_HUB" in rust|c) ;; *) fail "E2E_HUB : rust ou c" ;; esac
HB="$B"

echo "== construction"
# Caster C23 de la copie épinglée caster/, construit hors de la copie.
CASTER_BIN="$("$ROOT/scripts/caster-c23.sh")" || fail "construction du caster C23 (scripts/caster-c23.sh)"
# E2E_SKIP_BUILD=1 : binaires déjà construits (développement, sources en cours d'édition).
if [ "$E2E_HUB" = rust ]; then
  [ "${E2E_SKIP_BUILD:-0}" = 1 ] || (cd "$ROOT" && cargo build -q --bins)
else
  # Station et autres programmes Rust (pas le hub Rust), puis le hub C.
  [ "${E2E_SKIP_BUILD:-0}" = 1 ] || (cd "$ROOT" && cargo build -q --workspace --exclude rtkc-hub --bins)
  # Programmes C sous les noms Rust, données lues à l'exécution (scripts/hub-c-programmes.sh).
  . "$ROOT/scripts/hub-c-programmes.sh"
  HB="$W/hub-c"
  export MH_LOG=info
  HUB_C_SANS_CONSTRUCTION="${E2E_SKIP_BUILD:-0}" hub_c_programmes "$HB" "$W/hub-c-construction.log" \
    || fail "construction du hub C ($W/hub-c-construction.log)"
  # Même hub, qui accepte la clé de publication tirée par cet essai (contrat 17).
  [ "${E2E_SKIP_BUILD:-0}" = 1 ] || make -s -C "$ROOT/c/rtkc-hub" build/mh-backoffice-essai >> "$W/hub-c-construction.log" 2>&1 \
    || fail "construction du hub C d'essai ($W/hub-c-construction.log)"
  ln -sfn "$ROOT/c/rtkc-hub/build/mh-backoffice-essai" "$HB/backoffice"
  echo "  hub essayé : hub C ($HB)"
fi

echo "== Station vers caster C et client Rover (boucle locale)"
python3 "$ROOT/scripts/station-caster-rover-local.py" \
  --station "$B/rtkc-station" --caster "$CASTER_BIN" \
  > "$W/station-caster-rover.log" 2>&1 || fail "interop Station/caster/Rover"
ok "Station/caster/Rover : v1, v2, fragmentation, reconnexion et refus d'authentification"
mkdir -p "$W/caster-recharge"
python3 -I "$ROOT/scripts/caster-recharge-check.py" "$CASTER_BIN" "$W/caster-recharge" \
  > "$W/caster-recharge.log" 2>&1 || fail "caster : $(grep ÉCHEC "$W/caster-recharge.log" | head -3)"
ok "caster : no_adm et proxy_protocol relus au rechargement, X-Forwarded-For ignoré derrière PROXY"

mkdir -p "$W/gen"
cp "$ROOT/deploy/caster/sourcetable.header" "$W/sourcetable.header"
cp "$W/sourcetable.header" "$W/gen/sourcetable.dat"
echo "admin:admin:e2e-mapi-password" > "$W/gen/source.auth"
printf '127.0.0.1 -1\n' > "$W/blocklist"; cp "$W/blocklist" "$W/gen/blocklist"; echo "# vide" > "$W/host.auth"
cat > "$W/caster.yaml" <<EOF
listen:
  - port: $PORT_C
    ip: 127.0.0.1
    no_adm: true
  - port: $PORT_CADM
    ip: 127.0.0.1
  # Écouteur du frontal public (R12) : ligne PROXY (v1) avec l'adresse du client (patch 0010).
  - port: $PORT_CPROXY
    ip: 127.0.0.1
    no_adm: true
    proxy_protocol: true
trusted_http_proxy:
  - 127.0.0.1/32
host_auth_file: $W/host.auth
blocklist_file: $W/gen/blocklist
source_auth_file: $W/gen/source.auth
sourcetable_file: $W/gen/sourcetable.dat
access_log: $W/access.log
log: $W/caster.log
log_level: INFO
admin_user: admin
# VBS : la doublure de vbsd (gnss-sim vbsd) ; fenêtre large pour exercer le 404 (la doublure
# refuse au-delà de 60 km).
vbs:
  - host: 127.0.0.1
    port: $PORT_V
    vbs_min_km: 13
    vbs_max_km: 100
    hysteresis_m: 500
    vbs_mountpoint: VBS
EOF
export CASTER_HOST=127.0.0.1 CASTER_PORT=$PORT_C CASTER_ADM_PORT=$PORT_CADM MAPI_USER=admin MAPI_PASSWORD=e2e-mapi-password
export VBS_ENABLE=1 VBS_ADMIN=1 VBS_CONFIG_DIR="$W/vbs" VBS_MOUNTPOINT=VBS
export CASTER_CONFIG_DIR="$W/gen" SOURCETABLE_HEADER="$W/sourcetable.header"
export JWT_SECRET=e2e-jwt-secret-0123456789abcdef0123456789 ADMIN_PASSWORD=e2e-admin-password
export HUB_BIND=127.0.0.1:$PORT_H BENCH_NAME=STN BENCH_MOUNTS_DECLARED=STN,STN2 BENCH_MOUNTS_HIDDEN=STN3,STN4
export UPSTREAM_HOST=127.0.0.1 UPSTREAM_PORT=$PORT_C ALERT_SILENT_AFTER_S=20 RUST_LOG=info
export WG_ENABLE=1 WG_DIR="$W/wg" WG_ENDPOINT=192.0.2.8:51820
PORT_T=18443
export HUB_TLS_BIND=127.0.0.1:$PORT_T HUB_TLS_DIR="$W/tls" HUB_TLS_SANS=127.0.0.1
export BLOCKLIST_BASE="$W/blocklist" ROVER_MAX_SESSIONS_PER_IP=5
# Traces des rovers : éteintes par défaut (RGPD) ; allumées ici pour exercer le détail d'un rover (trace + session).
export ROVER_TRACK_HOURS=24
export HUB_ARCHIVE_DIR="$W/archive" HUB_ARCHIVE_DAYS=2
export HUB_UPDATES_DIR="$W/updates"
export HUB_RECEIVER_FIRMWARE=on  # fermé par défaut ; le bloc du contrat 18 l'exerce
export HUB_DECIPEDE=on  # éteint par défaut ; le bloc du contrat 16 crée un jeton de réseau
# Ginan (mode réseau) : configuration écrite par gnss-ssr, régénérée toutes les 5 s pour l'essai.
export HUB_GINAN_DIR="$W/ginan" HUB_GINAN_INTERVAL_S=5
# Caster SSR en TLS (IGS RTS, BKG… : NTRIP chiffré sur 443) : AC d'essai ajoutée aux autorités
# publiques par SSR_TLS_CA_FILE, certificat serveur pour « localhost ».
mkdir -p "$W/ssrtls"
( cd "$W/ssrtls"
  openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=AC essai SSR" -keyout ca.key -out ca.pem \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null
  openssl req -newkey rsa:2048 -nodes -subj "/CN=localhost" -keyout srv.key -out srv.csr 2>/dev/null
  printf 'subjectAltName=DNS:localhost\nextendedKeyUsage=serverAuth\nbasicConstraints=CA:FALSE\n' > ext.cnf
  openssl x509 -req -in srv.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 2 -extfile ext.cnf -out srv.pem 2>/dev/null ) \
  || fail "certificats d'essai TLS (openssl)"
export SSR_TLS_CA_FILE="$W/ssrtls/ca.pem"
# Compte réservé à une autre machine : le hub doit refuser de s'en servir.
export SSR_RESERVED_ACCOUNTS="reserve-e2e, autre@exemple.net"
# Bases simulées : vérité du simulateur en ITRF2020 (le réseau réel est en ETRF2000 par défaut).
export REF_FRAME=ITRF2020
# Levés absolus : pas de téléchargement de produits pendant l'essai (dépôt manuel seulement).
export SURVEY_DIR="$W/surveys" SURVEY_DOWNLOAD=0
PORT_SSRTLS=12443
# ANTEX réduit pour la vérification du type d'antenne déclaré (document 12) ; le moteur PPP n'en
# dépend pas (HUB_ANTEX, pas PPP_ANTEX).
mkdir -p "$W/antex"
python3 - "$W/antex/test.atx" <<'EOF2'
import sys
blk = lambda name: ("                                                            START OF ANTENNA\n"
    f"{name:<20}                                        TYPE / SERIAL NO\n"
    "     5.0                                                    DAZI\n"
    "   0.0  90.0   5.0                                          ZEN1 / ZEN2 / DZEN\n"
    "     1                                                      # OF FREQUENCIES\n"
    "   G01                                                      START OF FREQUENCY\n"
    "      1.00      2.00    100.00                              NORTH / EAST / UP\n"
    "   NOAZI" + "    0.00" * 19 + "\n"
    "                                                            END OF FREQUENCY\n"
    "                                                            END OF ANTENNA\n")
head = ("     1.4            M                                       ANTEX VERSION / SYST\n"
        "A                                                           PCV TYPE / REFANT\n"
        "                                                            END OF HEADER\n")
open(sys.argv[1], "w").write(head + blk("TWIVC6050       NONE") + blk("TRM59800.00     NONE"))
EOF2
export HUB_ANTEX="$W/antex/test.atx" STATION_ANTEX_EXPECTED=1
# Quota des routes de station relevé pour les essais d'écriture en rafale (défaut : 30/min).
export HUB_STATION_QUOTA_PER_MIN=60
# Noms publics du frontal d'essai (deploy/frontal/banc-frontal.py) : déclarés, comme PUBLIC_API_NAME
# en production (contrôle de l'en-tête Host, #154).
export HUB_ALLOWED_HOSTS=api.essai.test,ntrip.essai.test
mkdir -p "$W/wg" && echo "aGVsbG9oZWxsb2hlbGxvaGVsbG9oZWxsb2hlbGxvaGU=" > "$W/wg/server.pub"

# Clé de publication du projet, tirée pour cet essai : le hub refuse une version sans sa signature.
openssl genpkey -algorithm ed25519 -out "$W/projet.pem" 2>/dev/null || fail "clé de publication d'essai"
ESSAI_PUBLICATION="ed25519:$(openssl pkey -in "$W/projet.pem" -pubout -outform DER | tail -c 32 | base64 -w0)"
export ESSAI_PUBLICATION
# preuve_projet <programme> <version> <architecture> : manifeste officiel signé, en base64.
preuve_projet() {
  python3 - "$1" "$2" "$3" "$W/projet.pem" <<'EOF2'
import base64, hashlib, json, subprocess, sys, tempfile
b = open(sys.argv[1], "rb").read()
m = dict(version=sys.argv[2], edition="station", arch=sys.argv[3], sha256=hashlib.sha256(b).hexdigest(), size=len(b),
         archive_sha256="1" * 64, archive_size=100, severity="normal", notes={"fr": ["Essai."], "en": ["Test."]})
with tempfile.NamedTemporaryFile() as f:
    f.write(json.dumps(m, sort_keys=True, ensure_ascii=False, separators=(",", ":")).encode()); f.flush()
    s = subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", sys.argv[4], "-in", f.name], check=True, capture_output=True).stdout
print(base64.b64encode(json.dumps({"manifest": m, "signature": "ed25519:" + base64.b64encode(s).decode()}).encode()).decode())
EOF2
}

echo "== démarrage"
"$CASTER_BIN" -c "$W/caster.yaml" > "$W/caster.out.log" 2>&1 & PIDS+=($!)
sleep 1
"$HB/backoffice" > "$W/backoffice.log" 2>&1 & BO_PID=$!; PIDS+=($BO_PID)
for _ in $(seq 1 30); do curl -fsS "localhost:$PORT_H/health" >/dev/null 2>&1 && break; sleep 1; done
curl -fsS "localhost:$PORT_H/health" | has '"caster":true' || fail "health"
ok "back-office et caster joignables"
"$HB/gnss-sim" vbsd $PORT_V 127.0.0.1 $PORT_C 13 60 5 > "$W/vbsd.log" 2>&1 & PIDS+=($!)
"$HB/gnss-qc" > "$W/qc.log" 2>&1 & PIDS+=($!)
"$HB/gnss-transform" > "$W/transform.log" 2>&1 & PIDS+=($!)

api() { curl -fsS "localhost:$PORT_H/api/v1$1" -H "authorization: Bearer $TOKEN" "${@:2}"; }
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)"; }

TOKEN=$(curl -fsS "localhost:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' \
  -d '{"username":"admin","password":"e2e-admin-password"}' | json 'd["token"]')
ok "connexion admin"

PW=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"CT01","lat":43.9493,"lon":4.8055}' | json 'd["source_credentials"]["password"]')
grep -q '^STR;CT01;' "$W/gen/sourcetable.dat" || fail "CT01 absent de la sourcetable générée"
# Mots de passe de source.auth en empreintes SHA-512 (patch caster 0007), aucun en clair.
awk -F: '!/^#/ && NF >= 3 && $3 !~ /^\$6\$/ { bad = 1 } END { exit bad }' "$W/gen/source.auth" \
  || fail "source.auth contient un mot de passe en clair"
ok "source.auth : mots de passe en empreintes SHA-512"
grep -q '^STR;VBS;' "$W/gen/sourcetable.dat" || fail "mountpoint VBS absent de la sourcetable générée"
ok "base locale créée, sourcetable et source.auth générés"
# L'API d'administration n'est servie que sur l'écouteur interne (no_adm sur le port public).
code=$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$PORT_C/adm/api/v1/net?user=admin&password=e2e-mapi-password")
[ "$code" = 404 ] || fail "API d'administration servie sur le port public (HTTP $code)"
curl -fsS "http://127.0.0.1:$PORT_CADM/adm/api/v1/net?user=admin&password=e2e-mapi-password" >/dev/null || fail "API d'administration absente de l'écouteur interne"
ok "API d'administration : refusée sur le port public, servie sur l'écouteur interne"

"$HB/gnss-sim" source 127.0.0.1 $PORT_C CT01 "$PW" > "$W/sim.log" 2>&1 & PIDS+=($!)
sleep 3
"$HB/gnss-sim" rover 127.0.0.1 $PORT_C NEAR 43.95 4.81 8 | has -E 'reçus en' || fail "rover NEAR"
ok "rover servi par NEAR"

# Rovers simulés, un par profil, pendant que le QC tourne (le classement demande ~1 min de GGA).
PROFILES="statique pieton agricole vehicule drone fige saut"
i=0
for p in $PROFILES; do
  "$HB/gnss-sim" rover 127.0.0.1 $PORT_C NEAR "43.9$i" 4.80 110 "$p" > "$W/rover-$p.log" 2>&1 & PIDS+=($!)
  i=$((i + 1))
done
ROVERS_T0=$(date +%s)

api /transforms -H 'content-type: application/json' \
  -d '{"name":"CT01 corrigé","source_mount":"CT01","target_mount":"CT01_C","rules":{"position_from_reference":true,"drop_types":[1230]}}' >/dev/null

echo "== attente QC (45 s)"
sleep 45
SCORE=$(api /bases/CT01 | json 'd["health_score"]') || fail "lecture de CT01"
[ "${SCORE:-0}" -ge 90 ] || fail "score QC de CT01 = $SCORE"
ok "QC CT01 : score $SCORE"
api /bases/CT01 | json 'd["ref_source"]' | has rtcm1005 || fail "position de référence non adoptée"
ok "position de référence prise dans la 1005"

for _ in $(seq 1 30); do
  api /transforms | json 'd[0]["status"]' | has '^actif' && break
  sleep 2
done
api /transforms | json 'd[0]["status"]' | has '^actif' || fail "relais non actif : $(api /transforms | json 'd[0]["status"]')"
INSPECT=$(api "/rtcm/inspect/CT01_C?seconds=11") || fail "inspection de CT01_C"
echo "$INSPECT" | json '[f["type"] for f in d["frames"]]' | has 1074 || fail "relais : pas de MSM"
echo "$INSPECT" | json '[f["type"] for f in d["frames"]]' | has 1230 && fail "relais : 1230 non filtré"
ok "relais CT01_C actif, 1230 filtré"
grep -q '^STR;CT01_C;.*;no-near$' "$W/gen/sourcetable.dat" || fail "relais CT01_C sans marque no-near dans la sourcetable"
ok "relais CT01_C marqué no-near (jamais servi par NEAR)"

api /alerts?open=true | json '[a["key"] for a in d]' | has 'qc:unreachable:STN3' || fail "alerte d'injoignabilité STN3 absente"
ok "alertes QC ouvertes pour le banc absent"

api /bases/CT01/vpn -X POST | json 'd["wireguard_config"]' | has 'AllowedIPs = 10.88.0.1/32' || fail "configuration WireGuard"
grep -q 'AllowedIPs = 10.88.0.2/32' "$W/wg/peers.conf" || fail "pair WireGuard non écrit"
ok "pair WireGuard généré"

CODE=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/bases")
[ "$CODE" = 401 ] || fail "accès sans jeton : HTTP $CODE"
ok "API protégée"

curl -fsS "localhost:$PORT_H/metrics" | has 'rtkc_hub_base_health_score{mountpoint="CT01"}' || fail "métriques"
ok "métriques Prometheus"

echo "== VBS (caster patché + doublure de vbsd)"
# Un rover à 30 km de CT01 sur VBS (servi par la doublure), un autre à 80 km (refusé : repli NEAR).
"$HB/gnss-sim" rover 127.0.0.1 $PORT_C VBS 44.22 4.80 150 statique > "$W/rover-vbs30.log" 2>&1 & PIDS+=($!)
"$HB/gnss-sim" rover 127.0.0.1 $PORT_C VBS 44.67 4.80 150 statique > "$W/rover-vbs80.log" 2>&1 & PIDS+=($!)
[ -s "$W/vbs/base_cache.json" ] || fail "base_cache.json non généré"
python3 - "$W/vbs/base_cache.json" <<'EOF' || fail "base_cache.json"
import json, sys
d = json.load(open(sys.argv[1]))
mps = {b["mp"]: b for b in d["bases"]}
assert "CT01" in mps and "CT01_C" not in mps, list(mps)
b = mps["CT01"]
assert abs(b["xyz"][0] - 4583281.3) < 2 and b["frame"] and "live" in b, b
EOF
ok "base_cache.json : CT01 présent (position de référence), relais CT01_C exclu"
api "/vbs/coordinates?name=essai" -X PUT -H 'content-type: application/json' \
  -d '{"sources":{"CT01":{"x_m":4583281.297,"y_m":385314.209,"z_m":4404099.526,"reference_frame":"ETRF2000","calculation_quality":"FINAL"},"ZZZZ":{"x_m":1,"y_m":2,"z_m":3}}}' \
  | json 'd["applied"] == 1 and d["refused"] == ["ZZZZ"]' | has True || fail "import du document de coordonnées"
sleep 2
python3 -c "import json,sys; d=json.load(open('$W/vbs/coordinates.json')); assert d['sources']['CT01']['calculation_quality']=='FINAL'" || fail "coordinates.json"
api /vbs/bases | json '[b for b in d if b["mountpoint"]=="CT01"][0]["trusted"]' | has True || fail "CT01 non marquée de confiance"
api /vbs/bases | json '[b["mountpoint"] for b in d]' | has CT01_C && fail "le relais CT01_C ne doit pas être proposé à vbsd"
ok "document de coordonnées importé, CT01 de confiance"
api /vbs/probes -H 'content-type: application/json' -d '{"name":"p30","lat":44.23,"lon":4.81}' >/dev/null || fail "création d'une sonde"
sleep 40
api /vbs/rovers > "$W/vbs-rovers.json"
python3 - "$W/vbs-rovers.json" <<'EOF' || fail "rovers VBS : $(cat "$W/vbs-rovers.json" | cut -c1-600)"
import json, sys
rs = json.load(open(sys.argv[1]))
near = [r for r in rs if r["lat"] is not None and abs(r["lat"] - 44.22) < 0.02]
far = [r for r in rs if r["lat"] is not None and abs(r["lat"] - 44.67) < 0.02]
assert near and near[0]["vbs_active"] is True, near
# Le relais CT01_C (même position que CT01) porte « no-near » : NEAR sert la base d'origine (patch 0006)
assert far and far[0]["vbs_active"] is False and far[0]["virtual_mountpoint"] == "CT01", far
EOF
ok "rover à 30 km servi par le VBS, rover à 80 km refusé et replié sur CT01"
api /vbs | json 'd["sessions"]["vbsd_feeds"] >= 1 and d["bases"]["trusted"] == 1 and d["enabled"]' | has True || fail "état VBS : $(api /vbs | cut -c1-400)"
ok "état VBS : tirages de vbsd visibles, base de confiance, VBS actif"
# Amont du caster vers le service VBS : contrôle toujours lancé, écart connu du caster C23
# (scripts/ecarts-connus.txt) ; s'il se met à passer, l'essai échoue jusqu'au retrait de l'écart.
amont_vbs_visible() { api /vbs | json 'd["sessions"]["upstreams"] >= 1' | has True; }
connu etat-vbs-amont "état VBS : amont du caster visible" amont_vbs_visible
if [ -n "${VBSD_BIN:-}" ]; then
  # Le vrai vbsd lit les fichiers générés par le hub : une seule base de confiance → R0 (densité).
  api "/vbs/decide?lat=44.2&lon=4.8" > "$W/decide.json" || fail "vbsd --decide : $(cat "$W/decide.json" 2>/dev/null | cut -c1-300)"
  python3 - "$W/decide.json" <<'EOF' || fail "decide : $(cat "$W/decide.json" | cut -c1-600)"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["tile"] and d["rule"] == "R0" and d["served"] is False, d
# une seule base, de famille inconnue (simulateur) : refus R0 (densité) ; la base la plus proche est CT01 à ≈ 28 km
assert d["nearest_km"] is not None and 20 < d["nearest_km"] < 40, d
EOF
  ok "vbsd --decide sur les fichiers du hub : $(python3 -c "import json; d=json.load(open('$W/decide.json')); print(d['tile'], d['rule'], d['reason'][:60])")"
  api /vbs/coverage/refresh -X POST >/dev/null || fail "demande de couverture"
  for _ in $(seq 1 30); do
    api /vbs/coverage | json 'len(d["tiles"]) > 0' | has True && break
    sleep 5
  done
  api /vbs/coverage | json 'len(d["tiles"]) > 0 and all(not t["served"] for t in d["tiles"])' | has True || fail "couverture VBS : $(api /vbs/coverage | cut -c1-300)"
  ok "couverture VBS calculée avec vbsd : $(api /vbs/coverage | json 'len(d["tiles"])') tuiles, aucune servie (une seule base)"
else
  CODE=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/vbs/decide?lat=44.2&lon=4.8" -H "authorization: Bearer $TOKEN")
  [ "$CODE" = 502 ] || [ "$CODE" = 503 ] || fail "decide sans vbsd : HTTP $CODE"
  ok "decide sans binaire vbsd : refus propre (HTTP $CODE)"
fi
for _ in $(seq 1 20); do
  api /vbs/probes | json 'd[0].get("score") is not None and d[0].get("served_kind") == "synthesised"' | has True && break
  sleep 5
done
api /vbs/probes > "$W/vbs-probes.json"
python3 - "$W/vbs-probes.json" <<'EOF' || fail "sonde VBS : $(cat "$W/vbs-probes.json" | cut -c1-500)"
import json, sys
p = json.load(open(sys.argv[1]))[0]
assert p["served_kind"] == "synthesised" and p["vbs_active"] is True and p["score"] is not None, p
assert p["pos_dist_km"] is not None and p["pos_dist_km"] < 6, p
EOF
ok "sonde VBS : flux synthétique reçu (1005 à la tuile), score QC"
api /vbs/stats | json 'd["sessions"] >= 2' | has True || fail "statistiques VBS"
ok "statistiques VBS"

echo "== rovers (GGA du caster patché)"
while [ $(( $(date +%s) - ROVERS_T0 )) -lt 85 ]; do sleep 2; done
api /rovers > "$W/rovers.json"
cls() { python3 -c "
import json,sys
rs=[r for r in json.load(open('$W/rovers.json')) if r.get('user_agent','').startswith('NTRIP RtkcHub/')]
print(' '.join(sorted((r.get('class') or '?') for r in rs)))"; }
python3 - "$W/rovers.json" <<'EOF' || fail "rovers : $(cls)"
import json, sys
rs = json.load(open(sys.argv[1]))
assert len(rs) >= 7, f"{len(rs)} rovers"
for r in rs:
    assert r["lat"] is not None and r["served"] and r["quality"] is not None, r
classes = sorted(r["class"] for r in rs)
for c in ["statique", "pieton", "agricole", "vehicule", "drone", "position_fixe"]:
    assert c in classes, f"classe {c} absente : {classes}"
codes = {f["code"] for r in rs for f in r["flags"]}
for c in ["saut_position", "position_fixe", "sessions_multiples"]:
    assert c in codes, f"signalement {c} absent : {codes}"
# le rover statique du profil (lat 43.90), pas ceux du VBS lancés ensuite
fix = [r for r in rs if r["class"] == "statique" and abs(r["lat"] - 43.90) < 0.005][0]
assert fix["quality"] == 4 and fix["ttff_s"] is not None and fix["fix_pct"] > 30, fix
EOF
ok "rovers évalués : $(cls)"

api /rovers/stats | json 'd["sessions"] >= 7 and len(d["by_class"]) >= 5 and d["fix_pct"] is not None' | has True || fail "statistiques rovers"
ok "statistiques rovers"

FIGE=$(python3 -c "import json; print([r['session_id'] for r in json.load(open('$W/rovers.json')) if r['class']=='position_fixe'][0])")
api "/rovers/$FIGE" | json 'len(d["track"]) >= 1 and d["session"]["software"] != None' | has True || fail "détail d'un rover"
api "/rovers/$FIGE/drop" -H 'content-type: application/json' -d '{"reason":"essai"}' >/dev/null || fail "coupure d'un rover"
ok "détail et coupure d'un rover"

CODE=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/moderation/blocks" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"prefix":"127.0.0.0/8","reason":"essai"}')
[ "$CODE" = 400 ] || fail "blocage du hub lui-même accepté (HTTP $CODE)"
BID=$(api /moderation/blocks -H 'content-type: application/json' -d '{"prefix":"192.0.2.0/24","reason":"essai e2e","hours":1}' | json 'd["id"]')
grep -q '^192.0.2.0/24 0$' "$W/gen/blocklist" || fail "blocklist générée sans le blocage"
# Au travers du frontal (écouteur PROXY du caster) : le blocage porte sur le vrai client.
R=$(python3 - "$PORT_CPROXY" <<'EOF2'
import socket, sys, time
def req(client):
    s = socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=5)
    s.sendall(f"PROXY TCP4 {client} 127.0.0.1 40000 443\r\nGET / HTTP/1.1\r\nHost: x\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP e2e\r\nConnection: close\r\n\r\n".encode())
    out = b""
    try:
        while (c := s.recv(4096)):
            out += c
    except OSError:
        pass
    return out
for _ in range(20):
    if req("192.0.2.7") == b"":
        break
    time.sleep(0.5)
assert req("192.0.2.7") == b"", "client bloqué servi au travers du frontal"
assert req("198.51.100.9").startswith(b"HTTP/1.1 200"), "client non bloqué refusé"
s = socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=5)
s.sendall(b"GET / HTTP/1.1\r\nHost: x\r\n\r\n")
assert s.recv(64).startswith(b"HTTP/1.1 400"), "requête sans ligne PROXY acceptée"
print("ok")
EOF2
) || fail "blocage au travers du frontal (ligne PROXY) : $R"
api "/moderation/blocks/$BID" -X DELETE >/dev/null
grep -q '^192.0.2.0/24' "$W/gen/blocklist" && fail "blocage non levé"
api /moderation/journal | json '[e["action"] for e in d]' | has bloquer || fail "journal de modération"
ok "blocage, levée et journal de modération ; blocage appliqué au vrai client derrière le frontal (ligne PROXY)"

echo "== moteur GNSS : post-traitement"
# 2 h : le seuil de variance des ambiguïtés (0,25 cycle², contre les fausses fixations) place la
# première fixation vers 30 min ; sur 1 h, « plus de la moitié des époques fixées » ne tenait plus
# (56/121 en SSR), sur 2 h il reste large (174/241 en SSR, 187/241 en précis).
"$HB/gnss-sim" files "$W/post" 7200 30 21 > "$W/files.log" 2>&1 || fail "gnss-sim files"
TRUTH=$(python3 -c "import json; print(','.join('%.4f' % v for v in json.load(open('$W/post/truth.json'))['ecef']))")
"$HB/gnss-ppp" post --obs "$W/post/sim.obs" --nav "$W/post/sim.nav" --sp3 "$W/post/sim.sp3" --clk "$W/post/sim.clk" --bia "$W/post/sim.bia" \
  --ref "$TRUTH" --csv "$W/post/out.csv" > "$W/post/precise.json" || fail "gnss-ppp post (précis)"
python3 - "$W/post/precise.json" <<'EOF2' || fail "post-traitement précis : $(cut -c1-400 "$W/post/precise.json")"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["errors"] == 0 and d["fixed"] > d["epochs"] / 2, d
e = d["fixed_mean_enu_vs_ref"]
assert all(abs(v) < 0.02 for v in e), e
EOF2
ok "PPP-AR post-traité (SP3/CLK/BIA) : $(python3 -c "import json; d=json.load(open('$W/post/precise.json')); print('%d/%d fixées, écart ENU %s mm' % (d['fixed'], d['epochs'], [round(v*1000,1) for v in d['fixed_mean_enu_vs_ref']]))")"
# L'enregistrement RTCM ne porte que la seconde de semaine : la date approchée (--near, début du
# monde simulé, samedi 31/10/2026 10:00 UTC) lève la semaine quel que soit le jour de l'essai.
"$HB/gnss-ppp" post --rtcm "$W/post/sim.rtcm" --near 1793440800 --ref "$TRUTH" --quiet --json "$W/post/rtcm.json" || fail "gnss-ppp post (RTCM)"
python3 -c "
import json; d=json.load(open('$W/post/rtcm.json'))['summary']
assert d['provider']=='SSR' and d['fixed'] > d['epochs']/2 and all(abs(v) < 0.03 for v in d['fixed_mean_enu_vs_ref']), d" || fail "post-traitement RTCM/SSR : $(python3 -c "import json; print(json.load(open('$W/post/rtcm.json'))['summary'])" | cut -c1-400)"
ok "PPP-AR post-traité depuis un enregistrement RTCM (SSR)"
[ "$(wc -l < "$W/post/out.csv")" -gt 100 ] || fail "CSV de sortie"
# Levé absolu depuis des RINEX (outil de validation sur données réelles), produits fournis. Sans aucune antenne de
# satellite dans la table, le levé est refusé : table aux décalages et variations nuls, comme dans le monde simulé.
python3 -c "import sys; sys.path.insert(0, 'c/rtkc-hub/tools'); import essai_antenne_satellite as e; print(e.table(0), end='')" \
  > "$W/post/satellites.atx" || fail "table d'antennes de satellite"
"$HB/gnss-ppp" survey --obs "$W/post/sim.obs" --nav "$W/post/sim.nav" --sp3 "$W/post/sim.sp3" --clk "$W/post/sim.clk" \
  --bia "$W/post/sim.bia" --atx "$W/post/satellites.atx" --json "$W/post/survey.json" 2> "$W/post/survey.log" || fail "gnss-ppp survey : $(tail -2 "$W/post/survey.log")"
python3 - "$W/post/survey.json" "$W/post/truth.json" <<'EOF2' || fail "levé depuis RINEX : $(cut -c1-500 "$W/post/survey.json")"
import json, sys
d = json.load(open(sys.argv[1])); t = json.load(open(sys.argv[2]))["ecef"]
a = d["itrf2020"]["arp"]
assert all(abs(a[i] - t[i]) < 0.02 for i in range(3)), (a, t)
assert d["etrf2000"]["arp"] != a and d["solution"].startswith("fixée"), d
EOF2
ok "levé absolu depuis RINEX (gnss-ppp survey) : écart à la vérité $(python3 -c "import json; d=json.load(open('$W/post/survey.json'))['itrf2020']['arp']; t=json.load(open('$W/post/truth.json'))['ecef']; print([round((d[i]-t[i])*1000,1) for i in range(3)])") mm"

echo "== moteur GNSS : base simulée, combinaison SSR et PPP temps réel"
PW_SIM=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SIM0","lat":45.0,"lon":3.0,"identifier":"monde simule"}' | json 'd["source_credentials"]["password"]')
PW_S0=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SSRA00SIM0","lat":45.0,"lon":3.0,"identifier":"SSR simule 0"}' | json 'd["source_credentials"]["password"]')
PW_S1=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SSRA01SIM0","lat":45.0,"lon":3.0,"identifier":"SSR simule 1 (bruite, horloge +0,5 m)"}' | json 'd["source_credentials"]["password"]')
# La 1005 est décalée de la vérité de (+0,10 E, −0,05 N, +0,20 U) m : le PPP doit le voir.
# Origine commune des mondes (t0) : la constellation est tirée à partir de t0 ; des mondes lancés
# de part et d'autre d'un changement d'heure (le rover RVR0 arrive ~40 min plus tard) auraient
# sinon des satellites différents sous les mêmes numéros, et aucune ligne de base ne tiendrait.
T0=$(( $(date +%s) / 3600 * 3600 ))
"$HB/gnss-sim" world 127.0.0.1 $PORT_C SIM0 "$PW_SIM" "ssr=SSRA00SIM0:$PW_S0" "ssr=SSRA01SIM0:$PW_S1:0.01:0.01:0.5" \
  lat=45.0 lon=3.0 h=500 offset_enu=0.10,-0.05,0.20 systems=GERC t0=$T0 "truth=$W/world-truth.json" > "$W/world.log" 2>&1 & PIDS+=($!)
# Seconde base simulée à ~10 km (mêmes satellites : même seed ; récepteur différent), position
# déclarée exacte : contrôlée par ligne de base RTK depuis SIM0.
PW_SIM1=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SIM1","lat":45.09,"lon":3.0,"identifier":"voisine simulee"}' | json 'd["source_credentials"]["password"]')
"$HB/gnss-sim" world 127.0.0.1 $PORT_C SIM1 "$PW_SIM1" lat=45.09 lon=3.0 h=480 systems=GERC t0=$T0 rcv_seed=2 clk_us=-37 "truth=$W/world1-truth.json" > "$W/world1.log" 2>&1 & PIDS+=($!)
# Troisième base (≈ 10 km à l'est de SIM0, 15 km de SIM1) : le réseau de trois stations permet de
# dire laquelle a bougé.
PW_SIM2=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SIM2","lat":45.0,"lon":3.13,"identifier":"seconde voisine simulee"}' | json 'd["source_credentials"]["password"]')
"$HB/gnss-sim" world 127.0.0.1 $PORT_C SIM2 "$PW_SIM2" lat=45.0 lon=3.13 h=450 systems=GERC t0=$T0 rcv_seed=3 clk_us=80 "truth=$W/world2-truth.json" > "$W/world2.log" 2>&1 & PIDS+=($!)
api /ssr -X PATCH -H 'content-type: application/json' \
  -d '{"enabled":true,"output_mountpoint":"SSRA00RTK0","update_interval_s":5,"min_providers":1,"phase_bias_from":"sim0"}' | json 'd["enabled"]' | has True || fail "configuration SSR"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"sim0","mountpoint":"SSRA00SIM0","notes":"vérité"}' >/dev/null || fail "source SSR sim0"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"sim1","mountpoint":"SSRA01SIM0","weight":1}' >/dev/null || fail "source SSR sim1"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"eph","kind":"eph","mountpoint":"SIM0"}' >/dev/null || fail "source eph"
CODE=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/ssr/sources" -H "authorization: Bearer $TOKEN" -H 'content-type: application/json' -d '{"name":"mauvais","mountpoint":"X","auth_env":"user:secret"}')
[ "$CODE" = 400 ] || fail "des identifiants acceptés dans auth_env (HTTP $CODE)"
# Collisions dans les deux sens, et une configuration refusée n'est appliquée en rien.
code=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH "localhost:$PORT_H/api/v1/ssr" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"update_interval_s":7,"eph_mountpoint":"SSRA00RTK0"}')
[ "$code" = 400 ] || fail "SSR : éphémérides sur la sortie combinée acceptées ($code)"
api /ssr | json 'd["config"]["update_interval_s"]' | has 5 || fail "SSR : configuration refusée appliquée à moitié"
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/bases" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"mountpoint":"SSRA00RTK0","lat":45.0,"lon":3.0}')
[ "$code" = 409 ] || fail "base créée sur le point de montage de la sortie SSR ($code)"
grep -q '^STR;SSRA00RTK0;' "$W/gen/sourcetable.dat" || fail "sortie SSR combinée absente de la sourcetable"
grep -q '^SSRA00RTK0:hub:' "$W/gen/source.auth" || fail "sortie SSR combinée absente de source.auth"
ok "sources SSR déclarées (identifiants jamais stockés), sortie combinée dans la sourcetable"
api /bases/SIM0 -X PATCH -H 'content-type: application/json' -d '{"ppp_enabled":true}' | json 'd["mountpoint"]' | has SIM0 || fail "ppp_enabled"
# Références 1005 adoptées par le QC (SIM1 et SIM2 exactes, SIM0 décalée), puis contrôle RTK des
# trois bases depuis leurs deux voisines.
for m in SIM0 SIM1 SIM2; do
  for _ in $(seq 1 20); do api /bases/$m | json 'd["ref_x"] is not None' | has True && break; sleep 3; done
done
api /bases/bulk -H 'content-type: application/json' -d '{"mountpoints":["SIM0","SIM1","SIM2"],"set":{"rtk_enabled":true}}' | json 'd["selected"]' | has 3 || fail "rtk_enabled (action groupée)"
api /ppp -X PATCH -H 'content-type: application/json' -d '{"rtk_neighbours":2}' | json 'd["rtk_neighbours"]' | has 2 || fail "rtk_neighbours"
api /ppp -X PATCH -H 'content-type: application/json' -d '{"ppp_interval_s":1,"ppp_log_interval_s":5,"ppp_offset_warn_m":0.05,"atmo_enabled":true}' | json 'd["ssr_mountpoint"] if d["atmo"] else "non"' | has SSRA00RTK0 || fail "réglages PPP"
"$HB/gnss-ssr" > "$W/ssr.log" 2>&1 & PIDS+=($!)
PPP_SYSTEMS=G,E,C "$HB/gnss-ppp" live > "$W/ppp.log" 2>&1 & PIDS+=($!)
# Le simulateur n'annonce son repère (RTCM 1300) qu'une émission sur six, soit toutes les 30 s :
# on l'attend ici aussi, sinon le contrôle du repère plus bas peut passer avant la première annonce.
for _ in $(seq 1 40); do
  api /ssr | json 'd["state"]["status"] == "publishing" and d["state"]["n_sats"] >= 8 and d["state"]["n_providers"] >= 2 and any(s["name"] == "eph" and (s["state"] or {}).get("n_eph", 0) > 0 for s in d["sources"]) and any(s["name"] == "sim0" and (s["state"] or {}).get("crs_announced") for s in d["sources"])' | has True && break
  sleep 3
done
api /ssr > "$W/ssr-status.json"
python3 - "$W/ssr-status.json" <<'EOF2' || fail "combinaison SSR : $(cut -c1-700 "$W/ssr-status.json")"
import json, sys
d = json.load(open(sys.argv[1]))
st = d["state"]
assert st["status"] == "publishing" and st["n_sats"] >= 8 and st["n_providers"] == 2 and st["n_eph"] > 0, st
src = {s["name"]: s for s in d["sources"]}
assert src["sim0"]["state"]["status"] == "up" and src["sim0"]["state"]["n_orbit"] >= 8, src["sim0"]
assert src["eph"]["state"]["n_eph"] > 0, src["eph"]
# Repère annoncé par la source (RTCM 1300), comparé au repère supposé (IGS20 ≈ ITRF2020).
assert src["sim0"]["state"].get("crs_announced") == "IGS20" and src["sim0"]["state"].get("crs_check") == "ok", src["sim0"]["state"]
# sim1 porte un décalage d'horloge de +0,5 m : la combinaison l'estime (par rapport à sim0).
o0 = {o["sys"]: o["m"] for o in src["sim0"]["state"]["clock_offset"]}
o1 = {o["sys"]: o["m"] for o in src["sim1"]["state"]["clock_offset"]}
for sys_ in o0:
    assert abs((o1[sys_] - o0[sys_]) - 0.5) < 0.1, (sys_, o0, o1)
assert d["sources"][0]["auth_present"] is None, d["sources"][0]
# Relevé quotidien des écarts au combiné (un par minute) : la journée en cours a au moins un relevé.
day = src["sim0"].get("daily") or []
assert day and day[0]["samples"] >= 1 and len(day[0]["rms_mean"]) == 4 and day[0]["ok_samples"] <= day[0]["samples"], src["sim0"].get("daily")
EOF2
ok "flux SSR combiné publié : $(python3 -c "import json; d=json.load(open('$W/ssr-status.json'))['state']; print('%d satellites, %d fournisseurs, dispersion orbite %.3f m' % (d['n_sats'], d['n_providers'], d['spread_orbit_m']))")"
"$HB/gnss-sim" rover 127.0.0.1 $PORT_C SSRA00RTK0 45.0 3.0 8 | has -E 'reçus en' || fail "flux combiné illisible par un client"
ok "flux combiné servi aux clients"

echo "== pack API rover : client Python d'exemple contre le hub"
PACK="$ROOT/docs/rover/pack-api/exemples/rtkc_rover.py"
python3 -I "$PACK" --hub "http://127.0.0.1:$PORT_H" meta | json 'd["rover"]["levels"]' | has public || fail "pack rover : meta"
python3 -I "$PACK" --hub "http://127.0.0.1:$PORT_H" bases | has '^SIM0 ' || fail "pack rover : bases"
python3 -I "$PACK" --hub "http://127.0.0.1:$PORT_H" conseil 45.0 3.0 | json 'd["recommended"]["mountpoint"]' | has -x NEAR || fail "pack rover : conseil"
# NEAR est parfois encore vide (0 octet) au premier essai. On réessaie jusqu'à une trame
# 1074 ou 1077, au plus 60 s. Le contrôle ne change pas : au moins une trame, de l'un de ces types.
ntrip_debut=$(date +%s)
ntrip_ok=0
while [ $(( $(date +%s) - ntrip_debut )) -lt 60 ]; do
  reste=$(( 60 - ($(date +%s) - ntrip_debut) ))
  [ "$reste" -gt 6 ] && reste=6
  [ "$reste" -lt 1 ] && break
  if python3 -I "$PACK" --hub "http://127.0.0.1:$PORT_H" ntrip NEAR 45.0 3.0 \
      --hote 127.0.0.1 --port "$PORT_C" --secondes "$reste" > "$W/pack-ntrip.json" \
    && json 'd["trames"] > 0 and any(t in d["types"] for t in ("1077", "1074"))' < "$W/pack-ntrip.json" | has True
  then
    ntrip_ok=1
    break
  fi
done
[ "$ntrip_ok" = 1 ] || fail "pack rover : NTRIP : $(cat "$W/pack-ntrip.json")"
# Trames coupées en plusieurs lectures (NTRIP 1 et 2) : octets écrits identiques à ceux reçus
# (le reste d'une trame était réécrit).
python3 -I "$ROOT/scripts/rover-fragmentation-check.py" "$ROOT" > "$W/pack-fragments.json" || fail "pack rover : trames coupées : $(cat "$W/pack-fragments.json")"
ok "pack API rover : meta, bases, conseil (NEAR) et NTRIP 2 avec GGA par le client d'exemple ($(json 'd["trames"]' < "$W/pack-ntrip.json") trames)"

echo "== Ginan (mode réseau) : configuration générée par gnss-ssr, flux accepté par le caster"
code=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH "localhost:$PORT_H/api/v1/ssr" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"ginan_mountpoint":"SIM0"}')
[ "$code" = 400 ] || fail "Ginan : mountpoint d'une base accepté ($code)"
api /ssr -X PATCH -H 'content-type: application/json' -d '{"ginan_enabled":true,"ginan_mountpoint":"GINAN0"}' \
  | json 'd["ginan_enabled"] and d["ginan_mountpoint"] == "GINAN0" and d["ginan_orbit_mountpoint"] is None and "ginan_password" not in d' | has True || fail "Ginan : activation"
# SIM0 et SIM1 données à Ginan ; SSRA00SIM0 (flux SSR, sans position de référence) écartée avec sa raison.
api /bases/bulk -H 'content-type: application/json' -d '{"mountpoints":["SIM0","SIM1","SSRA00SIM0"],"set":{"ginan_enabled":true}}' | json 'd["selected"]' | has 3 || fail "Ginan : action groupée"
grep -q '^STR;GINAN0;.*;RTCM 3 SSR;' "$W/gen/sourcetable.dat" || fail "Ginan : ligne STR absente"
grep -q '^GINAN0:ginan:\$6\$' "$W/gen/source.auth" || fail "Ginan : entrée source.auth absente ou en clair"
for _ in $(seq 1 30); do
  grep -q 'SIM1: \["SIM1"\]' "$W/ginan/stations.yaml" 2>/dev/null && grep -q 'SIM0: \["SIM0"\]' "$W/ginan/stations.yaml" && break; sleep 2
done
api /bases/SIM1 > "$W/ginan-sim1.json"
python3 - "$W/ginan" "$W/ginan-sim1.json" <<'EOF2' || fail "Ginan : fichiers générés : $(head -c 1500 "$W/ginan/stations.yaml" 2>/dev/null)"
import json, os, re, stat, sys
d = sys.argv[1]
y = open(os.path.join(d, "stations.yaml")).read()
sec = open(os.path.join(d, "secret.yaml")).read()
b = json.load(open(sys.argv[2]))
assert b["ginan_enabled"] and b["ginan_id"] == "SIM1", b
assert 'satellite_data_root: "http://127.0.0.1:12101/"' in y and '- "EPH"\n        - "SSRA00RTK0"' in y, y
assert 'SIM0: ["SIM0"]' in y and 'SIM1: ["SIM1"]' in y and "SSRA00SIM0: [" not in y, y
assert "#   - SSRA00SIM0 : " in y, y
# ARP en ITRF2020 (REF_FRAME=ITRF2020, antenne réelle annoncée : la 1005 donne l'ARP) = référence du hub.
m = re.search(r"  SIM1:\n    aliases: \[RTKC\]\n    antenna_type: \"(.{20})\"\n(?:    receiver_type: .*\n)?    apriori_position: \[([^\]]+)\]", y)
assert m, y
p = [float(v) for v in m.group(2).split(",")]
assert all(abs(p[i] - b[k]) < 1e-3 for i, k in enumerate(("ref_x", "ref_y", "ref_z"))), (p, b)
assert 'url: "http://<USER>:<PASS>@127.0.0.1:12101/GINAN0"' in y and "rtcm_1060: { udi: 5 }" in y, y
assert stat.S_IMODE(os.stat(os.path.join(d, "secret.yaml")).st_mode) == 0o600
pw = re.search(r'pass: "([^"]+)"', sec).group(1)
assert 'user: "ginan"' in sec and len(pw) >= 16 and pw not in y
open(os.path.join(d, "..", "ginan-pw"), "w").write(pw)
EOF2
api /ssr > "$W/ginan-ssr.json"
python3 - "$W/ginan-ssr.json" "$W/ginan-pw" <<'EOF2' || fail "Ginan : état : $(head -c 1200 "$W/ginan-ssr.json")"
import json, sys
d = json.load(open(sys.argv[1]))
pw = open(sys.argv[2]).read()
g = d["ginan"]
assert g["status"] in ("written", "unchanged") and g["written_at"], g
assert sorted(s["id"] for s in g["stations"]) == ["SIM0", "SIM1"], g
assert [k["mountpoint"] for k in g["skipped"]] == ["SSRA00SIM0"] and ("antenne" in g["skipped"][0]["reason"] or "référence" in g["skipped"][0]["reason"]), g
src = [s for s in d["sources"] if s["name"] == "ginan"]
assert len(src) == 1 and not src[0]["enabled"] and src[0]["mountpoint"] == "GINAN0", src
assert pw not in json.dumps(d) and "ginan_password" not in d["config"], d["config"]
EOF2
# Ginan publie en NTRIP 2 (POST, transfert par morceaux) : quelques secondes du flux combiné, rejouées
# sous le compte de la source Ginan, sont servies sur GINAN0 ; un mauvais mot de passe est refusé.
curl -s --max-time 6 -H 'Ntrip-Version: Ntrip/2.0' -A 'NTRIP e2e' "http://127.0.0.1:$PORT_C/SSRA00RTK0" -o "$W/ginan-ssr.bin" || true
[ -s "$W/ginan-ssr.bin" ] || fail "Ginan : flux combiné non capturé"
# Corps d'un octet : le caster répond 401 et ferme ; curl a déjà tout envoyé et lit la réponse.
code=$(curl -s -o /dev/null -w '%{http_code}' --max-time 4 -X POST -H 'Ntrip-Version: Ntrip/2.0' -H 'Expect:' -H 'Transfer-Encoding: chunked' \
  -u "ginan:mauvais" --data-binary 'x' "http://127.0.0.1:$PORT_C/GINAN0" || true)
[ "$code" = 401 ] || fail "Ginan : mauvais mot de passe accepté ($code)"
( for _ in $(seq 1 15); do cat "$W/ginan-ssr.bin"; sleep 2; done ) | curl -s -o "$W/ginan-post.out" -w '%{http_code}' --max-time 34 -X POST \
  -H 'Ntrip-Version: Ntrip/2.0' -H 'Expect:' -u "ginan:$(cat "$W/ginan-pw")" -T - "http://127.0.0.1:$PORT_C/GINAN0" > "$W/ginan-post.code" 2>/dev/null & GP=$!
sleep 3
"$HB/gnss-sim" rover 127.0.0.1 $PORT_C GINAN0 45.0 3.0 4 > "$W/ginan-rover.log" 2>&1 || true
# Le hub voit la source (sessions relevées par le back-office, état écrit par gnss-ssr).
for _ in $(seq 1 12); do api /ssr | json '((d["ginan"] or {}).get("stream") or {}).get("live") is True' | has True && break; sleep 2; done
api /ssr | json '((d["ginan"] or {}).get("stream") or {}).get("live") is True' | has True || fail "Ginan : publication non vue par le hub : $(api /ssr | json 'd["ginan"]')"
wait $GP || true
[ "$(cat "$W/ginan-post.code")" = 200 ] || fail "Ginan : publication refusée par le caster ($(cat "$W/ginan-post.code"))"
has -E 'reçus en' "$W/ginan-rover.log" || fail "Ginan : flux de GINAN0 illisible : $(tail -3 "$W/ginan-rover.log")"
# Garde-fou : la source « ginan » dans la combinaison alors que Ginan part des orbites combinées.
GID=$(api /ssr | json '[s["id"] for s in d["sources"] if s["name"] == "ginan"][0]')
api /ssr | json '[s for s in d["sources"] if s["name"] == "ginan"][0]["weight"]' | has -x 0.0 || fail "Ginan : source déclarée avec un poids non nul"
code=$(curl -s -o "$W/ginan-mix.json" -w '%{http_code}' -X PATCH "localhost:$PORT_H/api/v1/ssr/sources/$GID" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"enabled":true,"weight":1}')
[ "$code" = 409 ] && grep -q "deux fois" "$W/ginan-mix.json" || fail "Ginan : mêler une source qui part des orbites combinées doit être refusé ($code $(cat "$W/ginan-mix.json"))"
api /ssr/sources/$GID -X PATCH -H 'content-type: application/json' -d '{"enabled":true,"weight":0}' >/dev/null || fail "Ginan : activation en observatrice"
api /ssr/sources/$GID -X PATCH -H 'content-type: application/json' -d '{"enabled":false,"weight":0}' >/dev/null || fail "Ginan : désactivation de la source"
# Retrait d'une base : réécrite sans elle, son identifiant reste attribué.
api /bases/SIM1 -X PATCH -H 'content-type: application/json' -d '{"ginan_enabled":false}' >/dev/null || fail "Ginan : retrait de SIM1"
for _ in $(seq 1 15); do grep -q 'SIM1: \["SIM1"\]' "$W/ginan/stations.yaml" || break; sleep 2; done
! grep -q 'SIM1: \["SIM1"\]' "$W/ginan/stations.yaml" || fail "Ginan : SIM1 toujours donnée après retrait"
api /bases/SIM1 | json 'd["ginan_id"]' | has SIM1 || fail "Ginan : identifiant de SIM1 perdu"
ok "Ginan : stations.yaml (ARP ITRF2020 = référence, base sans référence écartée), secret.yaml en 0600, source déclarée désactivée, publication NTRIP 2 acceptée, servie et vue par le hub, mauvais mot de passe refusé (401), mêler une source en écho des orbites refusé (409), retrait pris en compte"
# Caster SSR en TLS : relais TLS devant le caster d'essai, sourcetable lue en TLS (flux SSR proposés),
# source SSR en TLS en secours de sim1 (même groupe de bascule, priorité 2).
python3 - "$W/ssrtls" $PORT_SSRTLS $PORT_C > "$W/ssrtls/proxy.log" 2>&1 <<'EOF2' &
import asyncio, ssl, sys
d, port, up = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{d}/srv.pem", f"{d}/srv.key")
async def pipe(r, w):
    try:
        while (b := await r.read(65536)):
            w.write(b); await w.drain()
    except Exception:
        pass
    finally:
        w.close()
async def handle(r, w):
    ur, uw = await asyncio.open_connection("127.0.0.1", up)
    await asyncio.gather(pipe(r, uw), pipe(ur, w))
async def main():
    srv = await asyncio.start_server(handle, "127.0.0.1", port, ssl=ctx)
    async with srv: await srv.serve_forever()
asyncio.run(main())
EOF2
PIDS+=($!)
sleep 1
api /ssr/sourcetable -H 'content-type: application/json' -d "{\"host\":\"localhost\",\"port\":$PORT_SSRTLS,\"tls\":true}" > "$W/ssr-st.json" \
  || fail "sourcetable du caster SSR en TLS : $(cat "$W/ssr-st.json" | head -c 300)"
python3 -c "
import json,sys; d=json.load(open('$W/ssr-st.json')); c={s['mountpoint']: s['category'] for s in d['streams']}
assert d['tls'] and c.get('SSRA00SIM0') == 'ssr' and c.get('SSRA01SIM0') == 'ssr' and c.get('SIM0') in ('obs', 'eph'), c
assert d['streams'][0]['category'] == 'ssr', d['streams'][:2]" || fail "sourcetable TLS : flux mal classés $(head -c 400 "$W/ssr-st.json")"
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/ssr/sourcetable" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d "{\"host\":\"localhost\",\"port\":$PORT_SSRTLS,\"tls\":false}")
[ "$code" = 400 ] || fail "sourcetable lue en clair sur le port TLS ($code)"
code=$(curl -s -o "$W/reserve.json" -w '%{http_code}' "localhost:$PORT_H/api/v1/ssr/sources" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"name":"vol","host":"products.exemple.net","mountpoint":"X","username":"Reserve-E2E","password":"x"}')
[ "$code" = 400 ] && has -q 'réservé' "$W/reserve.json" || fail "compte réservé accepté ($code) : $(cat "$W/reserve.json")"
RID=$(api /ssr/sources -H 'content-type: application/json' -d '{"name":"vol2","host":"h.exemple.net","mountpoint":"X","enabled":false}' | json 'd["id"]')
code=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH "localhost:$PORT_H/api/v1/ssr/sources/$RID" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"enabled":true,"username":"reserve-e2e","password":"x"}')
[ "$code" = 400 ] || fail "compte réservé accepté en modification ($code)"
api "/ssr/sources/$RID" -X DELETE >/dev/null || fail "suppression de la source vol2"
ok "compte NTRIP réservé refusé (création et modification)"
SIM1_ID=$(api /ssr | json '[s["id"] for s in d["sources"] if s["name"]=="sim1"][0]')
api "/ssr/sources/$SIM1_ID" -X PATCH -H 'content-type: application/json' -d '{"failover_group":"s1"}' >/dev/null || fail "groupe de bascule de sim1"
api /ssr/sources -H 'content-type: application/json' \
  -d "{\"name\":\"sim1-tls\",\"host\":\"localhost\",\"port\":$PORT_SSRTLS,\"tls\":true,\"mountpoint\":\"SSRA01SIM0\",\"failover_group\":\"s1\",\"priority\":2}" >/dev/null \
  || fail "source SSR en TLS"
for _ in $(seq 1 20); do
  api /ssr | json '[s for s in d["sources"] if s["name"]=="sim1-tls"][0]["state"] or {}' > "$W/ssr-tls-state.json"
  python3 -c "import json,sys; s=eval(open('$W/ssr-tls-state.json').read()); sys.exit(0 if s.get('status')=='up' and s.get('messages',0)>0 else 1)" 2>/dev/null && break
  sleep 3
done
python3 -c "import json,sys; s=eval(open('$W/ssr-tls-state.json').read()); sys.exit(0 if s.get('status')=='up' and s.get('messages',0)>0 and not s.get('active') else 1)" \
  || fail "source SSR en TLS non reçue : $(cat "$W/ssr-tls-state.json" | head -c 300)"
ok "caster SSR en TLS : sourcetable lue (flux SSR proposés en tête), source chiffrée reçue et tenue en secours de sim1"
# Le relevé attend une fixation resserrée (σ plan < 1 cm, σ hauteur < 3 cm), pas le premier statut
# « fixed » : celui-ci tombe dès σ plan < 2 cm et σ hauteur < 5 cm, souvent sur une fixation
# partielle dont la hauteur n'est pas encore séparée du ZWD, où les tolérances du relevé (3 cm en
# plan, 10 cm en hauteur) ne valent que 1,5 à 2 σ. Cette étape rejouée en mémoire, sans charge, sur
# 216 lancements (trois jours, toutes les 20 min) : premier « fixed » de 6 min 56 s à 10 min 13 s
# après le lancement du monde, médiane 8 min 26 s. L'attente de 6 min, réglée quand le premier
# fixe venait en 2 à 3 min (avant le seuil de variance flottante de 0,25 cycle²), finissait à
# 8 min 16 s : six fois sur dix avant lui, relevé en flottant (σ hauteur de 5 à 8 cm pour 10 cm de
# tolérance), et 3 échecs sur 216 sans autre cause (CI du 10/11 à 12:43 : hauteur à 10,2 cm).
# Fixation resserrée : de 7 min 16 s à 10 min 16 s (médiane 8 min 41 s), écarts d'au plus 1,3 cm
# en plan et 5,8 cm en hauteur sur les 216 lancements.
echo "   attente de la convergence PPP (jusqu'à 10 min)…"
for _ in $(seq 1 120); do
  api /ppp/bases/SIM0 | json 'd["status"] == "fixed" and (d["sigma_e"]**2 + d["sigma_n"]**2)**0.5 < 0.01 and d["sigma_u"] < 0.03' | has True && break
  sleep 5
done
api /ppp/bases/SIM0 > "$W/ppp-sim0.json"
python3 - "$W/ppp-sim0.json" <<'EOF2' || fail "PPP temps réel : $(cut -c1-800 "$W/ppp-sim0.json")"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["status"] in ("fixed", "float"), d["status"]
assert d["ssr_mountpoint"] == "SSRA00RTK0" and d["n_sat"] >= 8 and d["feed"]["processed"] > 30, d
# La référence (1005) est décalée de (+0,10, −0,05, +0,20) : l'écart solution − référence est l'opposé.
# Sans fixation resserrée au bout de l'attente : tolérance du flottant en plan.
tol = 0.03 if d["status"] == "fixed" else 0.15
assert abs(d["de"] + 0.10) < tol and abs(d["dn"] - 0.05) < tol and abs(d["du"] + 0.20) < 0.10, (d["de"], d["dn"], d["du"], d["status"])
EOF2
ok "PPP temps réel SIM0 : $(python3 -c "import json; d=json.load(open('$W/ppp-sim0.json')); print('%s, écart à la 1005 déclarée E %+.3f N %+.3f U %+.3f m (attendu −0,10 / +0,05 / −0,20), σ %.1f mm, %d sat' % (d['status'], d['de'], d['dn'], d['du'], 1000*(d['sigma_e']**2+d['sigma_n']**2)**0.5, d['n_sat']))")"
api /ppp | json '[b["mountpoint"] for b in d["bases"]]' | has SIM0 || fail "vue PPP"
api "/ppp/bases/SIM0/history?hours=1" | json 'len(d) >= 3' | has True || fail "historique PPP"

echo "== ajustement réseau (SIM0 déclarée à tort : c'est elle, pas ses voisines)"
# Les liaisons SIM1 ← SIM0 et SIM2 ← SIM0 voient l'erreur de SIM0 comme un déplacement de SIM1 et
# SIM2 ; seul l'ajustement des six liaisons attribue l'écart à SIM0 : (−0,10, +0,05, −0,20) m.
# L'ajustement ne prend que des liaisons fixées à σ verticale < 3 cm, trois époques au moins :
# selon la géométrie du moment, la ligne de base met 3 à 8 min à y descendre après son départ.
for _ in $(seq 1 100); do
  api /network | json 'any(x["mountpoint"] == "SIM0" and x["verdict"] == "moved" for x in d["stations"]) and sum(1 for x in d["stations"] if x["mountpoint"] in ("SIM1", "SIM2") and x["verdict"] == "stable") == 2' | has True && break
  sleep 5
done
api /network > "$W/network.json"
python3 - "$W/network.json" <<'EOF2' || fail "ajustement réseau : $(python3 -c "import json; d=json.load(open('$W/network.json')); print([(x['mountpoint'], x['verdict'], round(x['de'],3), round(x['dn'],3), round(x['du'],3), round(x['prior_weight'],2)) for x in d['stations']], len(d['links']))")"
import json, sys
d = json.load(open(sys.argv[1]))
st = {x["mountpoint"]: x for x in d["stations"]}
assert len([l for l in d["links"] if l["mountpoint"] in ("SIM0", "SIM1", "SIM2")]) >= 6, d["links"]
s0 = st["SIM0"]
assert s0["verdict"] == "moved" and s0["identifiable"], s0
assert abs(s0["de"] + 0.10) < 0.03 and abs(s0["dn"] - 0.05) < 0.03 and abs(s0["du"] + 0.20) < 0.05, s0
for m in ("SIM1", "SIM2"):
    x = st[m]
    assert x["verdict"] == "stable" and abs(x["de"]) < 0.02 and abs(x["dn"]) < 0.02 and abs(x["du"]) < 0.04, x
EOF2
ok "réseau : $(python3 -c "import json; d=json.load(open('$W/network.json')); print(', '.join('%s %s (E %+.3f N %+.3f U %+.3f)' % (x['mountpoint'], x['verdict'], x['de'], x['dn'], x['du']) for x in d['stations'] if x['mountpoint'].startswith('SIM')))")"
api /bases/SIM1 | json 'len(d["rtk_links"]) >= 2 and d["network"]["verdict"] == "stable" and isinstance(d["network_name"], str)' | has True || fail "liaisons de SIM1 et verdict réseau dans le détail"
# La surveillance s'appuie sur le réseau : SIM1 et SIM2 ne sont jamais jugées déplacées (alors que
# leur liaison principale, depuis SIM0, montre 22 cm), SIM0 l'est.
for _ in $(seq 1 18); do
  api /watch/bases | json 'any(w["mountpoint"] == "SIM0" and w["verdict"] == "moved" and "réseau" in w["summary"] for w in d)' | has True && break; sleep 5
done
api /watch/bases > "$W/watch.json"
python3 - "$W/watch.json" <<'EOF2' || fail "surveillance : $(python3 -c "import json; print([(w['mountpoint'], w['verdict'], w['state'], w['summary'][:70]) for w in json.load(open('$W/watch.json')) if w['mountpoint'].startswith('SIM')])")"
import json, sys
w = {x["mountpoint"]: x for x in json.load(open(sys.argv[1]))}
assert w["SIM0"]["verdict"] == "moved" and "réseau" in w["SIM0"]["summary"], w["SIM0"]
for m in ("SIM1", "SIM2"):
    assert w[m]["verdict"] != "moved" and w[m]["state"] == "active", w[m]
EOF2
ok "surveillance : SIM0 déplacée (par le réseau), SIM1 et SIM2 restées actives"

echo "== correction du hub appliquée par Station de RTK Community (document 9) : connexion, déclaration, station.toml réécrit, relance, référence du hub"
# Une Station Master relit SIM0 depuis le caster et redéclare sa position (celle, fausse, de la
# 1005 simulée) vers une sortie TCP locale ; son jeton est celui de SIM0. Le hub lui suggère
# l'écart (≈ −0,10 / +0,05 / −0,20) ; l'application exige d'être connecté, déclare au hub,
# réécrit station.toml (copie gardée) et relance la station (code 76). Une 1005 à la nouvelle
# position, vue ensuite par le hub, devient sa référence (déclencheur sur base_positions).
mkdir -p "$W/fix"
FX=$(api /bases/SIM0/station-tokens -H 'content-type: application/json' \
  -d '{"scopes":["status:read","reference:declare"],"expires_days":1}' | json 'd["token"]')
printf '%s' "$FX" > "$W/fix/jeton"; chmod 600 "$W/fix/jeton"
api /bases/SIM0 > "$W/fix/sim0.json"
python3 - "$W/fix/sim0.json" "$W/fix/station.toml" "$PORT_H" "$PORT_C" <<'EOF2'
import json, sys
b = json.load(open(sys.argv[1])); assert b["ref_source"] == "rtcm1005", b["ref_source"]
open(sys.argv[2], "w").write(f"""# Station d'essai : coordonnée déclarée fausse (celle de la 1005 simulée).
[station]
name = "Essai correction"
[api]
listen = "127.0.0.1:18096"
[hub]
url = "http://127.0.0.1:{sys.argv[3]}"
token_file = "jeton"
telemetry = false
[[pipeline]]
id = "base"
[pipeline.station]
station_id = 7
ecef = [{b["ref_x"]:.4f}, {b["ref_y"]:.4f}, {b["ref_z"]:.4f}] # 1005 simulée
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = {sys.argv[4]}
mountpoint = "SIM0"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15096"
""")
EOF2
( set +e; n=0; while true; do STATION_BASE_DIR="$W/fix" "$ROOT/deploy/station/station-launcher.sh" "$B/rtkc-station-master" --config "$W/fix/station.toml" >> "$W/fix/station.log" 2>&1; rc=$?; echo "sortie $rc" >> "$W/fix/exits.log"; n=$((n+1)); { [ "$rc" -eq 75 ] || [ "$rc" -eq 76 ]; } && [ "$n" -lt 5 ] || break; sleep 1; done ) & FX_PID=$!
for _ in $(seq 1 40); do
  sleep 3
  curl -fsS 127.0.0.1:18096/api/status > "$W/fix/status.json" 2>/dev/null || continue
  python3 -c "import json,sys; h=json.load(open('$W/fix/status.json'))['hub']; sys.exit(0 if h['state']=='ok' and isinstance(h['resources'].get('position_check',{}).get('body',{}).get('suggested_delta_enu_m'), list) else 1)" && break
done
FX_SUG=$(python3 -c "import json; print(json.dumps(json.load(open('$W/fix/status.json'))['hub']['resources']['position_check']['body']['suggested_delta_enu_m']))" 2>/dev/null) \
  || fail "station d'essai : pas d'écart suggéré par le hub : $(python3 -c "import json; h=json.load(open('$W/fix/status.json'))['hub']; print(h['state'], h.get('last_error'), sorted(h['resources']), h['resources'].get('position_check',{}).get('body',{}).get('verdict'))" 2>/dev/null)"
python3 -c "
import json; d=json.load(open('$W/fix/status.json'))['hub']['resources']['position_check']['body']
s=d['suggested_delta_enu_m']; assert d['suggested_delta_basis']=='network', d['suggested_delta_basis']
assert abs(s[0]+0.10)<0.03 and abs(s[1]-0.05)<0.03 and abs(s[2]+0.20)<0.05, s
assert json.load(open('$W/fix/status.json'))['pipelines'][0]['position_declared'] is True" || fail "écart suggéré : $FX_SUG"
# Sans mot de passe choisi, puis sans connexion ou avec un mauvais mot de passe : refus (401).
fx_apply() { curl -s -o "$W/fix/r.json" -w '%{http_code}' -X POST 127.0.0.1:18096/api/correction/apply -H 'content-type: application/json' "${@:2}" -d "$1"; }
[ "$(fx_apply "{\"pipeline\":\"base\",\"delta_enu_m\":$FX_SUG}")" = 401 ] && json 'd["code"]' < "$W/fix/r.json" | has -x login_setup_required || fail "correction appliquée sans mot de passe choisi : $(cat "$W/fix/r.json")"
st_setup 127.0.0.1:18096 "$W/fix"
[ "$(fx_apply "{\"pipeline\":\"base\",\"delta_enu_m\":$FX_SUG}")" = 401 ] && json 'd["code"]' < "$W/fix/r.json" | has -x login_required || fail "correction appliquée sans connexion : $(cat "$W/fix/r.json")"
[ "$(fx_apply "{\"pipeline\":\"base\",\"delta_enu_m\":$FX_SUG}" "${ST_BAD[@]}")" = 401 ] || fail "mauvais mot de passe accepté : $(cat "$W/fix/r.json")"
[ "$(fx_apply '{"pipeline":"base","delta_enu_m":[0.5,0,0]}' "${ST_AUTH[@]}")" = 409 ] || fail "écart différent de la suggestion accepté : $(cat "$W/fix/r.json")"
psql "$DATABASE_URL" -tAc "SELECT count(*) FROM station_reference_declarations WHERE mountpoint = 'SIM0'" | has '^0$' || fail "déclaration enregistrée avant l'application"
fx_apply "{\"pipeline\":\"base\",\"delta_enu_m\":$FX_SUG}" "${ST_AUTH[@]}" | has '^2' || fail "application de la correction refusée : $(cat "$W/fix/r.json")"
R=$(cat "$W/fix/r.json")
echo "$R" | json 'd["applied"] and d["declaration_id"] >= 1 and d["backup"].startswith("station.toml.avant-correction-")' | has True || fail "réponse de l'application : $R"
FX_BACKUP="$W/fix/$(echo "$R" | json 'd["backup"]')"
[ -f "$FX_BACKUP" ] || fail "copie de sauvegarde absente : $FX_BACKUP"
grep -q "1005 simulée" "$W/fix/station.toml" && grep -q "^station_id = 7" "$W/fix/station.toml" || fail "station.toml réécrit : commentaire ou reste perdu"
python3 - "$W/fix/station.toml" "$W/world-truth.json" "$FX_BACKUP" <<'EOF2' || fail "coordonnée corrigée : $(grep ecef "$W/fix/station.toml")"
import json, sys, tomllib
new = tomllib.load(open(sys.argv[1], "rb"))["pipeline"][0]["station"]["ecef"]
old = tomllib.load(open(sys.argv[3], "rb"))["pipeline"][0]["station"]["ecef"]
t = json.load(open(sys.argv[2]))["ecef"]
d_new = sum((a - b) ** 2 for a, b in zip(new, t)) ** 0.5
d_old = sum((a - b) ** 2 for a, b in zip(old, t)) ** 0.5
assert d_old > 0.20 and d_new < 0.04, (d_old, d_new)
EOF2
# Relance : code 76, nouvelle instance, journal des corrections exposé.
for _ in $(seq 1 20); do sleep 2; grep -q "sortie 76" "$W/fix/exits.log" 2>/dev/null && break; done
grep -q "sortie 76" "$W/fix/exits.log" || fail "la station ne s'est pas arrêtée avec le code 76 : $(cat "$W/fix/exits.log" 2>/dev/null)"
for _ in $(seq 1 20); do
  sleep 2
  curl -fsS 127.0.0.1:18096/api/status > "$W/fix/status2.json" 2>/dev/null || continue
  python3 -c "import json,sys; s=json.load(open('$W/fix/status2.json')); sys.exit(0 if s['uptime_s'] < 60 and s['corrections'] and s['corrections'][-1]['pipeline']=='base' and 'ecef' not in json.dumps(s['corrections']) else 1)" && break
done
python3 -c "import json,sys; s=json.load(open('$W/fix/status2.json')); sys.exit(0 if s['corrections'] and s['corrections'][-1]['declaration_id'] else 1)" || fail "station relancée sans journal de correction : $(cut -c1-300 "$W/fix/status2.json")"
grep -q "$FX" "$W/fix/station.log" && fail "jeton de la station dans son journal"
grep -qF "$ST_PW" "$W/fix/station.log" && fail "mot de passe de la station dans son journal"
# Côté hub : déclaration enregistrée, puis une 1005 à la nouvelle position (celle que la station
# émet désormais, injectée ici comme le ferait le relevé du caster) devient la référence.
psql "$DATABASE_URL" -tAc "SELECT reason || ' ' || (applied_at IS NULL) FROM station_reference_declarations WHERE mountpoint = 'SIM0'" | has '^network_suggestion true$' || fail "déclaration absente ou déjà consommée"
api /bases/SIM0 | json 'd["ref_source"]' | has rtcm1005 || fail "référence de SIM0 avant la nouvelle 1005"
FX_NEW=$(python3 -c "import tomllib; e=tomllib.load(open('$W/fix/station.toml','rb'))['pipeline'][0]['station']['ecef']; print('%.4f, %.4f, %.4f' % tuple(e))")
psql "$DATABASE_URL" -qtAc "INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES ('SIM0', 'rtcm1005', $FX_NEW)" >/dev/null
api /bases/SIM0 > "$W/fix/sim0-after.json"
python3 - "$W/fix/sim0-after.json" "$W/world-truth.json" <<'EOF2' || fail "référence du hub après la 1005 déclarée : $(cut -c1-300 "$W/fix/sim0-after.json")"
import json, sys
b = json.load(open(sys.argv[1])); t = json.load(open(sys.argv[2]))["ecef"]
assert b["ref_source"] == "rtcm1005", b["ref_source"]
d = ((b["ref_x"]-t[0])**2 + (b["ref_y"]-t[1])**2 + (b["ref_z"]-t[2])**2) ** 0.5
assert d < 0.04, d
EOF2
psql "$DATABASE_URL" -tAc "SELECT applied_at IS NOT NULL FROM station_reference_declarations WHERE mountpoint = 'SIM0'" | has '^t$' || fail "déclaration non consommée"
psql "$DATABASE_URL" -tAc "SELECT count(*) FROM alerts WHERE key = 'watch:moved:SIM0' AND resolved_at IS NULL" | has '^0$' || fail "alerte de déplacement non levée"
curl -fsS "localhost:$PORT_H/api/v1/station/generations" -H "authorization: Bearer $FX" | json 'd["reference_generation"] >= 2' | has True || fail "génération de référence non ouverte"
kill "$FX_PID" 2>/dev/null || true; pkill -f "config $W/fix/station.toml" 2>/dev/null || true
ok "correction appliquée par la station : connexion exigée (401 sans mot de passe, sans connexion ou avec un mauvais ; 409 si l'écart n'est plus celui du hub), déclaration #$(echo "$R" | json 'd["declaration_id"]'), station.toml corrigé à $(python3 -c "
import json,tomllib; e=tomllib.load(open('$W/fix/station.toml','rb'))['pipeline'][0]['station']['ecef']; t=json.load(open('$W/world-truth.json'))['ecef']
print('%.0f' % (1000*sum((a-b)**2 for a,b in zip(e,t))**0.5))") mm de la vérité, relancée (code 76), 1005 corrigée devenue référence du hub"
if python3 -c "import json; d=json.load(open('$W/ppp-sim0.json')); exit(0 if d['status']=='fixed' else 1)"; then
  # Ouverte, ou déjà résolue : la surveillance peut avoir corrigé la position déclarée entre-temps
  # (elle résout alors ppp:offset), selon l'ordre des tâches (CI du 3/11, 13 h 30).
  api "/alerts?mountpoint=SIM0&limit=500" | json '[a["key"] for a in d]' | has 'ppp:offset:SIM0' || fail "alerte d'écart PPP absente"
  for _ in $(seq 1 30); do
    # Le hub C n'adopte que si la dernière solution est encore fixe au moment de la demande.
    api /ppp/bases/SIM0 | json '(d["mean_n"] or 0) >= 40 and d["status"] == "fixed"' | has True && break
    sleep 5
  done
  # Hub C : minimum de solutions exigé par le serveur (60 par défaut, que min_n ne peut pas abaisser,
  # docs/hub-c/adoption-ppp.md) ramené par l'administrateur au seuil de cet essai.
  if [ "$E2E_HUB" = c ]; then
    api /ppp/adoption/settings -X PUT -H 'content-type: application/json' -d '{"min_n": 20}' | json 'd["min_n"]' | has '^20$' || fail "réglage du minimum d'adoption PPP"
  fi
  api "/ppp/bases/SIM0/adopt?min_n=20" -X POST | json 'd["adopted"]' | has True || fail "adoption de la référence PPP : $(api /ppp/bases/SIM0 | json 'd["mean_n"]') solutions moyennées"
  api /bases/SIM0 > "$W/sim0.json"
  python3 - "$W/sim0.json" "$W/world-truth.json" <<'EOF2' || fail "référence adoptée : $(cut -c1-300 "$W/sim0.json")"
import json, sys
b = json.load(open(sys.argv[1])); t = json.load(open(sys.argv[2]))["ecef"]
assert b["ref_source"] == "ppp", b["ref_source"]
d = ((b["ref_x"]-t[0])**2 + (b["ref_y"]-t[1])**2 + (b["ref_z"]-t[2])**2) ** 0.5
assert d < 0.08, d
EOF2
  ok "écart signalé, solution PPP adoptée comme référence (à $(python3 -c "
import json; b=json.load(open('$W/sim0.json')); t=json.load(open('$W/world-truth.json'))['ecef']
print('%.1f' % (1000*((b['ref_x']-t[0])**2+(b['ref_y']-t[1])**2+(b['ref_z']-t[2])**2)**0.5))") mm de la vérité)"
else
  echo "  (solution flottante seulement dans le délai : adoption non essayée)"
fi
echo "== ligne de base RTK SIM1 ← SIM0 (sans SSR)"
# Avant adoption, la position déclarée de SIM0 était décalée de (+0,10, −0,05, +0,20) : le réseau l'a
# désignée et la surveillance l'a rétrogradée (SIM1 se rattachait alors en principal à SIM2). Après
# adoption, le réseau la juge stable, la surveillance la rétablit, et SIM0 redevient la référence
# principale de SIM1 (la plus proche). Le changement de référence relance le filtre de la ligne de
# base : on attend que sa σ verticale formelle repasse sous 2 cm (une à deux minutes après
# l'adoption), sans quoi le résultat dépend du moment du contrôle.
#
# Ce qui est contrôlé ici est la ligne de base, pas la référence. Une ligne de base place SIM1 par
# rapport à SIM0 : l'écart de SIM1 à sa position déclarée (exacte) est l'erreur de la ligne de base
# plus, telle quelle, celle de la référence de SIM0 (moteur : essai
# erreur_de_la_reference_reportee_sur_le_controle). Or cette référence est, selon le déroulement,
# la 1005 corrigée par la station (à 2 mm de la vérité) ou la moyenne PPP adoptée ci-dessus, admise
# jusqu'à 8 cm de la vérité : une quarantaine de solutions prises dès la première fixation, quand
# la hauteur PPP vaut encore 3 à 5 cm (σ). L'écart brut suivait donc la référence adoptée, pas le
# RTK — CI du 10/11 : référence à 33, 32, 36 puis 49 mm de la vérité, écart vertical brut de +29,
# +32, +31 puis −47 mm (échec, pour 40 mm tolérés), contre 11 mm au plus sur les 37 essais sans
# adoption des 9 et 10/11. L'erreur de la référence, connue (vérité du simulateur), est donc
# retirée avant de juger la ligne de base, aux mêmes tolérances.
# Reste hors de ce contrôle : si le PPP s'écarte ensuite de plus de 5 cm de sa moyenne adoptée, la
# surveillance tient à raison SIM0 pour déplacée (seuil move_warn_m) et ne la rétablit pas ; jamais
# vu sur les 68 adoptions de la CI (49 mm de la vérité au plus).
cat > "$W/baseline-check.py" <<'EOF2'
# baseline-check.py <base SIM1> <base SIM0> <vérité de SIM0> <σ verticale maximale> [bilan]
import json, math, sys
k = json.load(open(sys.argv[1])).get("rtk") or {}
b = json.load(open(sys.argv[2])); t = json.load(open(sys.argv[3]))
# Erreur de la référence de SIM0 (position de référence du hub − vérité), en ENU. À 10 km, les axes
# locaux de SIM1 tournent de 1,6 mrad par rapport à ceux de SIM0 : moins de 0,2 mm sur 8 cm.
la, lo = math.radians(t["lat"]), math.radians(t["lon"])
x, y, z = (b[c] - v for c, v in zip(("ref_x", "ref_y", "ref_z"), t["ecef"]))
ref = (-math.sin(lo) * x + math.cos(lo) * y,
       -math.sin(la) * (math.cos(lo) * x + math.sin(lo) * y) + math.cos(la) * z,
       math.cos(la) * (math.cos(lo) * x + math.sin(lo) * y) + math.sin(la) * z)
assert k.get("status") == "fixed" and k.get("at") is not None, k.get("status")
assert k["reference"] == "SIM0" and 9.0 < k["baseline_km"] < 11.0, (k["reference"], k["baseline_km"])
raw = (k["de"], k["dn"], k["du"])
bl = tuple(r - e for r, e in zip(raw, ref))
if len(sys.argv) > 5:
    print("%.1f km, fixé, ligne de base à E %+.3f N %+.3f U %+.3f m de la vérité (écart brut de SIM1 E %+.3f N %+.3f U %+.3f, "
          "dont erreur de la référence de SIM0 E %+.3f N %+.3f U %+.3f), σ %.1f mm, %d sat, %d/%d époques fixées"
          % (k["baseline_km"], *bl, *raw, *ref, 1000 * k["sigma_u"], k["n_sat"], k["n_fixed"], k["n_epochs"]))
assert abs(bl[0]) < 0.02 and abs(bl[1]) < 0.02 and abs(bl[2]) < 0.04, ("ligne de base", bl, "brut", raw, "référence", ref)
# σ verticale formelle sous 3 cm : le critère « utilisable » du moteur (rtk.rs) ; l'attente vise 2 cm.
assert k["n_fixed"] > 60 and k["n_sat"] >= 8 and k["sigma_u"] < float(sys.argv[4]), (k["n_fixed"], k["n_sat"], k["sigma_u"])
EOF2
for _ in $(seq 1 60); do
  api /bases/SIM1 > "$W/sim1.json" && api /bases/SIM0 > "$W/sim0-ref.json" \
    && python3 "$W/baseline-check.py" "$W/sim1.json" "$W/sim0-ref.json" "$W/world-truth.json" 0.02 2>/dev/null && break
  sleep 5
done
api /bases/SIM0 | json 'd["state"]' | has active || fail "SIM0 non rétablie après adoption : $(api /watch/bases | json '[(w["mountpoint"], w["verdict"], w["state"], w["last_action"]) for w in d if w["mountpoint"] == "SIM0"]')"
# Bilan sur les derniers états lus par l'attente (SIM1 et la référence de SIM0 du même instant).
python3 "$W/baseline-check.py" "$W/sim1.json" "$W/sim0-ref.json" "$W/world-truth.json" 0.03 bilan > "$W/baseline-check.txt" 2> "$W/baseline-check.err" \
  || fail "ligne de base RTK de SIM1 : $(tail -n 1 "$W/baseline-check.err" | cut -c1-400) ; $(python3 -c "import json; print(json.load(open('$W/sim1.json'))['rtk'])" | cut -c1-500)"
ok "RTK SIM1 ← SIM0 : $(cat "$W/baseline-check.txt")"
api /bases/SIM1/rtk?hours=1 | json 'len(d["points"]) >= 1' | has True || fail "historique RTK vide"
api /bases/SIM1 | json '[l["antennas"] for l in d["rtk_links"]]' | has 'inconnue\|corrigée\|ANTEX' || fail "note d'antennes des liaisons"
R=$(api /network/adopt -H 'content-type: application/json' -d '{}') || fail "alignement des références sur le réseau"
T_ALIGN=$(date +%s)
echo "$R" | json 'd["adopted"] >= 3' | has True || fail "alignement : $R"
api /bases/SIM1 | json 'd["ref_source"]' | has 'réseau' || fail "référence de SIM1 non alignée"
# Couplage RTK + PPP de SIM0 (PPP par les SSR simulées, RTK depuis SIM1 ou SIM2, même époque) :
# époques couplées, cohérence χ² sous le seuil, écart à la référence alignée au centimètre, et la
# position couplée reste une sortie de contrôle (jamais une référence).
# Le RTK de SIM0 (← SIM1, ← SIM2) converge après le PPP : les premières époques sont « PPP seul ».
# L'alignement vient de changer les références : gnss-ppp les relit toutes les 15 s, puis le
# coupleur de SIM0 repart de zéro (la référence de sa liaison RTK a changé). L'état lu aussitôt
# après l'alignement est donc celui d'avant, avec ses époques couplées déjà comptées et un écart
# pris depuis la référence d'avant l'alignement : la moyenne PPP adoptée plus haut, admise jusqu'à
# 8 cm de la vérité. Il passait ou non selon cette erreur (essais locaux du 11/11 : référence à 6 cm
# de la vérité en hauteur, +0,060 m dans un état écrit 4 s avant l'alignement, pour 0,04 toléré ;
# référence à 4,7 cm comme à la CI du 10/11, +0,009 m sur les 24 époques couplées depuis
# l'alignement). On attend donc un état écrit 20 s au moins après l'alignement (références
# relues), vingt époques couplées, dans les tolérances du contrôle.
for _ in $(seq 1 60); do
  api /bases/SIM0 > "$W/sim0h.json" && python3 - "$W/sim0h.json" "$T_ALIGN" 2>/dev/null <<'EOF2' && break
import datetime, json, sys
h = json.load(open(sys.argv[1])).get("hybrid") or {}
ok = h.get("mode") == "fused" and h["n_fused"] >= 20 \
    and datetime.datetime.fromisoformat(h["updated_at"]).timestamp() >= int(sys.argv[2]) + 20 \
    and abs(h["de"]) < 0.02 and abs(h["dn"]) < 0.02 and abs(h["du"]) < 0.04
sys.exit(0 if ok else 1)
EOF2
  sleep 5
done
python3 - "$W/sim0h.json" "$T_ALIGN" <<'EOF2' || fail "couplage RTK + PPP de SIM0 : $(python3 -c "import json; print(json.load(open('$W/sim0h.json')).get('hybrid'))" | cut -c1-600)"
import datetime, json, sys
h = json.load(open(sys.argv[1]))["hybrid"]
assert h["mode"] == "fused", h
assert h["score"] < h["threshold"], h
assert h["rtk_reference"] in ("SIM1", "SIM2"), h
assert datetime.datetime.fromisoformat(h["updated_at"]).timestamp() >= int(sys.argv[2]) + 20, (h["updated_at"], sys.argv[2])
assert abs(h["de"]) < 0.02 and abs(h["dn"]) < 0.02 and abs(h["du"]) < 0.04, h
assert h["sigma_h"] < 0.02 and h["sigma_u"] < 0.05, h
assert 0.0 <= h["omega_rtk"] <= 1.0, h
assert h["n_fused"] >= 20 and h["inconsistent_since"] is None, h
assert h["frame"] in ("ETRF2000", "ITRF2020"), h
EOF2
# Historique (un instantané toutes les 30 s) : des époques couplées, jamais incohérentes.
api /bases/SIM0/hybrid?hours=1 | json 'len(d["points"]) >= 1 and any(p["fused_ratio"] > 0 for p in d["points"]) and all(p["inconsistent_ratio"] == 0 for p in d["points"])' | has True || fail "historique du couplage : $(api /bases/SIM0/hybrid?hours=1 | cut -c1-400)"
ok "couplage RTK + PPP de SIM0 : $(python3 -c "import json; h=json.load(open('$W/sim0h.json'))['hybrid']; print('couplées (RTK depuis %s, χ² %.1f < %.1f, poids RTK %d %%), écart E %+.3f N %+.3f U %+.3f m, σh %.1f mm, %d époques couplées / %d seules / %d refusées' % (h['rtk_reference'], h['score'], h['threshold'], round(100*h['omega_rtk']), h['de'], h['dn'], h['du'], 1000*h['sigma_h'], h['n_fused'], h['n_single'], h['n_refused']))")"
ok "références alignées sur le réseau ($(echo "$R" | json 'd["adopted"]') stations)"
# Mouvement rapide (hub) : SIM3, à 17 km de SIM0 et 20 km de SIM2 (hors des deux plus proches
# voisines des autres bases), contrôlée depuis ces deux voisines ; son antenne glisse de 5 cm vers
# l'est 16 min plus tard. Vérifié à la fin de l'essai.
PW_SIM3=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SIM3","lat":44.85,"lon":3.0,"identifier":"base qui glisse (mouvement rapide)"}' | json 'd["source_credentials"]["password"]')
STEP_AT=$(( $(date +%s) - T0 + 960 ))
"$HB/gnss-sim" world 127.0.0.1 $PORT_C SIM3 "$PW_SIM3" lat=44.85 lon=3.0 h=400 systems=GERC t0=$T0 rcv_seed=4 clk_us=21 "motion=step:$STEP_AT:0.05,0,0" > "$W/world3.log" 2>&1 & PIDS+=($!)
for _ in $(seq 1 30); do api /bases/SIM3 | json 'd["ref_x"] is not None' | has True && break; sleep 3; done
api /bases/SIM3 -X PATCH -H 'content-type: application/json' -d '{"rtk_enabled":true}' | json 'd["mountpoint"]' | has SIM3 || fail "contrôle RTK de SIM3"
ok "SIM3 lancée : référence adoptée, contrôle RTK depuis ses deux voisines, glissement de 5 cm prévu dans 16 min"

echo "== atmosphère régionale (ZWD, STEC de la base fixée → champ VTEC publié)"
for _ in $(seq 1 24); do
  api /ssr | json 'd["state"]["atmo"] is not None and d["state"]["atmo"].get("n_stations", 0) >= 1' | has True && break
  sleep 5
done
api /ssr > "$W/ssr-atmo.json"
python3 - "$W/ssr-atmo.json" <<'EOF2' || fail "atmosphère régionale : $(python3 -c "import json; print(json.load(open('$W/ssr-atmo.json'))['state'].get('atmo'))" | cut -c1-500)"
import json, sys
a = json.load(open(sys.argv[1]))["state"]["atmo"]
assert a and a["n_stations"] >= 1 and "SIM0" in a["stations"], a
# VTEC du simulateur : 15 ± 8 TECU selon l'heure locale. Le ZWD n'est publié qu'une fois convergé
# (σ ≤ 3 cm, quelques minutes après un départ du PPP) : vérifié en fin d'essai.
assert 2.0 < a["vtec_tecu"] < 40.0 and a["sigma_tecu"] < 2.0, a
assert a.get("zwd_m") is None or a["zwd_sigma_m"] <= 0.03, a
EOF2
ok "champ régional publié : $(python3 -c "import json; a=json.load(open('$W/ssr-atmo.json'))['state']['atmo']; print('%d base, VTEC %.1f TECU (σ %.2f), biais %s' % (a['n_stations'], a['vtec_tecu'], a['sigma_tecu'], ['%s %s %.1f' % (b['station'], b['sys'], b['tecu']) for b in a['station_bias']]))")"

echo "== API des stations v1 (jeton de station, lecture seule)"
ST=$(api /bases/SIM1/station-tokens -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":1}' | json 'd["token"]')
[ -n "$ST" ] || fail "émission d'un jeton de station"
api /bases/SIM1/station-tokens | has '"token_id"' || fail "liste des jetons"
api /bases/SIM1/station-tokens | has "${ST##*.}" && fail "secret de jeton visible dans la liste"
STATION_TOKEN="$ST" python3 "$ROOT/scripts/station-api-check.py" "http://localhost:$PORT_H" SIM1 "$W/station-api" > "$W/station-api.log" 2>&1 \
  || fail "API des stations : $(tail -n 3 "$W/station-api.log")"
sed 's/^  ok     /  ok  station : /' "$W/station-api.log" | grep -v '^  —' || true
# Document 3 : même contenu pour un compte humain (/streams/{mp}/health), à fenêtre égale.
for _ in 1 2 3; do
  api /streams/SIM1/health > "$W/health-h.json" || fail "santé du flux (compte humain)"
  curl -fsS "localhost:$PORT_H/api/v1/station/status" -H "authorization: Bearer $ST" > "$W/health-s.json" || fail "état (station)"
  cmp -s "$W/health-h.json" "$W/health-s.json" && break
done
cmp -s "$W/health-h.json" "$W/health-s.json" || fail "santé du flux : contenu différent de /station/status"
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/streams/INCONNU/health" -H "authorization: Bearer $TOKEN")
[ "$code" = 404 ] || fail "santé d'un flux inconnu : $code"
ok "santé du flux pour un compte humain : contenu identique à /station/status (seq $(json 'd["seq"]' < "$W/health-h.json")), 404 hors base"
# Message de l'opérateur → événement rendu à une lecture longue en attente.
LAST=$(STATION_TOKEN="$ST" python3 -c "
import json, os, urllib.request
r = urllib.request.Request('http://localhost:$PORT_H/api/v1/station/events?after=0&wait_s=0', headers={'Authorization': 'Bearer ' + os.environ['STATION_TOKEN']})
print(json.load(urllib.request.urlopen(r))['last_seq'])")
( sleep 2; api /bases/SIM1/station-message -H 'content-type: application/json' -d '{"message":"essai de message opérateur"}' >/dev/null ) &
STATION_TOKEN="$ST" python3 - "http://localhost:$PORT_H" "$LAST" <<'EOF2' || fail "événement de message opérateur"
import json, os, sys, time, urllib.request
# Une alerte du hub (ex. qc:duplicate) peut arriver dans la même fenêtre que le message :
# on suit les lectures longues jusqu'au message, sans exiger qu'il soit le premier événement.
t0 = time.time()
after, found, d = int(sys.argv[2]), None, None
while found is None and time.time() - t0 < 6:
    wait = max(1, int(6 - (time.time() - t0)))
    r = urllib.request.Request(f"{sys.argv[1]}/api/v1/station/events?after={after}&wait_s={wait}",
                               headers={"Authorization": "Bearer " + os.environ["STATION_TOKEN"]})
    d = json.load(urllib.request.urlopen(r, timeout=30))
    found = next((e for e in d["events"] if e["type"] == "operator_message"), None)
    after = d["next_after"]
assert found and found["seq"] > int(sys.argv[2]) and found["message"] == "essai de message opérateur", d
assert time.time() - t0 < 6, time.time() - t0
EOF2
ok "station : message de l'opérateur rendu à la lecture longue en attente"
# Changement d'état par l'opérateur : auteur et motif dans l'événement (document 11).
api /bases/SIM1/state -H 'content-type: application/json' -d '{"state":"degraded"}' >/dev/null || fail "état dégradé"
api /bases/SIM1/state -H 'content-type: application/json' -d '{"state":"active"}' >/dev/null || fail "retour à l'état actif"
STATION_TOKEN="$ST" python3 - "http://localhost:$PORT_H" "$LAST" <<'EOF2' || fail "auteur des changements d'état"
import json, os, sys, urllib.request
r = urllib.request.Request(f"{sys.argv[1]}/api/v1/station/events?after={sys.argv[2]}&wait_s=0",
                           headers={"Authorization": "Bearer " + os.environ["STATION_TOKEN"]})
ev = [e for e in json.load(urllib.request.urlopen(r))["events"] if e["type"] == "state_changed"]
assert [(e["data"]["from"], e["data"]["to"]) for e in ev[-2:]] == [("active", "degraded"), ("degraded", "active")], ev
assert all(e["data"]["by"] == "operator" and e["data"]["reason"] == "manual" for e in ev[-2:]), ev
EOF2
ok "station : changements d'état rendus avec leur auteur (operator, manual)"
TID=$(echo "$ST" | cut -d. -f2)
api "/station-tokens/$TID" -X DELETE >/dev/null || fail "révocation du jeton"
code=$(curl -s -o "$W/revoked.json" -w '%{http_code}' "localhost:$PORT_H/api/v1/station/status" -H "authorization: Bearer $ST")
[ "$code" = 401 ] && has token_revoked "$W/revoked.json" || fail "jeton révoqué encore accepté ($code)"
ok "station : jeton révoqué refusé (401 token_revoked)"
# Rotation (document 2) : nouveau jeton, ancien valable 24 h au plus, avis à la station (document 11).
SR=$(api /bases/SIM1/station-tokens -H 'content-type: application/json' -d '{"expires_days":30}' | json 'd["token"]')
SRID=$(echo "$SR" | cut -d. -f2)
api "/station-tokens/$SRID/rotate" -X POST > "$W/rotation.json" || fail "rotation du jeton"
SN=$(json 'd["token"]' < "$W/rotation.json")
python3 - "$W/rotation.json" <<'EOF2' || fail "rotation : $(cat "$W/rotation.json" | cut -c1-300)"
import json, sys, datetime
d = json.load(open(sys.argv[1]))
until = datetime.datetime.fromisoformat(d["old_valid_until_utc"].replace("Z", "+00:00"))
left = (until - datetime.datetime.now(datetime.timezone.utc)).total_seconds()
assert 23 * 3600 < left <= 24 * 3600 + 60, left
assert d["replaces"] and d["token"].startswith("st1.") and d["scopes"] == ["status:read"]
EOF2
for t in "$SR" "$SN"; do
  curl -fsS "localhost:$PORT_H/api/v1/station/generations" -H "authorization: Bearer $t" >/dev/null || fail "rotation : un des deux jetons refusé pendant le chevauchement"
done
curl -fsS "localhost:$PORT_H/api/v1/station/events?after=0&wait_s=0" -H "authorization: Bearer $SN" | has 'token_rotation_due' \
  || fail "rotation : événement token_rotation_due absent"
CODE=$(curl -sS -o /dev/null -w '%{http_code}' -X POST "localhost:$PORT_H/api/v1/station-tokens/$SRID/rotate" -H "authorization: Bearer $TOKEN")
[ "${CODE:0:1}" = 4 ] || fail "rotation : un jeton déjà remplacé est remplacé une seconde fois (HTTP $CODE)"
# Liste des jetons (onglet « Liaison Station de RTK Community » du tiroir) : l'ancien porte son remplaçant.
SNID=$(echo "$SN" | cut -d. -f2)
api /bases/SIM1/station-tokens | json "[t.get('rotated_to') for t in d['tokens'] if t['token_id'] == '$SRID'] == ['$SNID']" | has True || fail "liste des jetons : remplaçant absent"
if [ "$E2E_HUB" = rust ]; then
  curl -fsS "localhost:$PORT_H/" | has -F 'Liaison Station de RTK Community' || fail "tiroir : liaison Station de RTK Community absente"
else
  # Hub C : « / » renvoie vers Vigie (écart voulu, banc/ecarts_c.json « interface (index.html) ») ;
  # l'ancien tiroir n'existe pas, la liste des jetons est vérifiée ci-dessus par l'API.
  LOC=$(curl -sS -o /dev/null -w '%{http_code} %{redirect_url}' "localhost:$PORT_H/")
  [ "$LOC" = "302 http://localhost:$PORT_H/vigie/accueil.html" ] || fail "interface : « / » ne renvoie pas vers Vigie ($LOC)"
fi
ok "station : rotation du jeton (ancien valable 24 h, avis token_rotation_due)"
# Quota (document 7) : 30 requêtes par minute et par jeton.
python3 - "localhost:$PORT_H" "$SN" <<'EOF2' || fail "quota des routes de station non appliqué"
import sys, urllib.request, urllib.error
from concurrent.futures import ThreadPoolExecutor
host, tok = sys.argv[1], sys.argv[2]
def c(_):
    r = urllib.request.Request(f"http://{host}/api/v1/station/generations")
    r.add_header("Authorization", "Bearer " + tok)
    try:
        urllib.request.urlopen(r, timeout=40); return 200, None
    except urllib.error.HTTPError as e:
        import json
        return e.code, (json.loads(e.read()).get("code"), e.headers.get("Retry-After"))
# Le quota est compté après la vérification du jeton (argon2) : sur un runner chargé, une rafale
# peut s'étaler au rythme du remplissage. Deux rafales au plus, plus larges ; un 429 reste exigé.
over, res = [], []
for _ in range(2):
    with ThreadPoolExecutor(32) as ex:
        res = list(ex.map(c, range(160)))
    over = [x for x in res if x[0] == 429]
    if over:
        break
assert over and over[0][1][0] == "quota_exceeded" and over[0][1][1], (len(res), res[:3])
EOF2
ok "station : quota par jeton appliqué (429 quota_exceeded, Retry-After ; 60/min pour l'essai, 30 par défaut)"
# Écritures : idempotence durable, refus ; puis réponse perdue et arrêt brutal du hub.
SW=$(api /bases/SIM1/station-tokens -H 'content-type: application/json' \
  -d '{"scopes":["status:read","telemetry:write","reference:declare","metadata:write","operations:read"],"expires_days":1}' | json 'd["token"]')
STATION_TOKEN="$SW" python3 "$ROOT/scripts/station-api-writes.py" check "http://localhost:$PORT_H" SIM1 "$W/station-writes" > "$W/station-writes.log" 2>&1 \
  || fail "écritures des stations : $(tail -n 3 "$W/station-writes.log")"
sed 's/^  ok     /  ok  station : /' "$W/station-writes.log"
STATION_TOKEN="$SW" python3 "$ROOT/scripts/station-api-writes.py" lost "http://localhost:$PORT_H" SIM1 "$W/station-writes" >/dev/null || fail "envoi à réponse perdue"
sleep 0.5
kill -9 "$BO_PID" 2>/dev/null || true
"$HB/backoffice" > "$W/backoffice-2.log" 2>&1 & BO_PID=$!; PIDS+=($BO_PID)
for _ in $(seq 1 30); do curl -fsS "localhost:$PORT_H/health" >/dev/null 2>&1 && break; sleep 1; done
KEY=$(STATION_TOKEN="$SW" python3 "$ROOT/scripts/station-api-writes.py" replay "http://localhost:$PORT_H" SIM1 "$W/station-writes" | tail -n 1) \
  || fail "rejeu après arrêt brutal du hub"
if command -v psql >/dev/null; then
  N=$(psql "$DATABASE_URL" -tAc "SELECT count(*) FROM telemetry WHERE data->>'sample_id' = '$KEY'")
  [ "$N" = 1 ] || fail "arrêt brutal du hub : $N effets pour une même clé"
  ok "station : réponse perdue, hub tué (kill -9) et relancé, rejeu : un seul effet"
  # Acquittement perdu puis changement de génération de source (reconnexion) : le rejeu de la clé
  # acceptée rend la réponse enregistrée ; une clé nouvelle avec l'ancienne génération est refusée.
  STATION_TOKEN="$SW" python3 "$ROOT/scripts/station-api-writes.py" ack "http://localhost:$PORT_H" SIM1 "$W/station-writes" >/dev/null || fail "écriture avant changement de génération"
  psql "$DATABASE_URL" -qtAc "SELECT station_new_generation('SIM1', 'source', 'essai_reconnexion')" >/dev/null
  STATION_TOKEN="$SW" python3 "$ROOT/scripts/station-api-writes.py" after-gen "http://localhost:$PORT_H" SIM1 "$W/station-writes" > "$W/station-gen.log" 2>&1 \
    || fail "rejeu après changement de génération : $(tail -n 2 "$W/station-gen.log")"
  sed 's/^  ok     /  ok  station : /' "$W/station-gen.log"
else
  ok "station : réponse perdue, hub tué (kill -9) et relancé, rejeu accepté (psql absent : effet non compté)"
fi
# HTTPS (document 13) : AC du hub remise par l'opérateur, contrat vérifié en TLS.
api /station-ca > "$W/station-ca.json" || fail "AC du hub"
python3 -c "import json,sys; d=json.load(open(sys.argv[1])); assert d['enabled'] and 'BEGIN CERTIFICATE' in d['ca_pem'] and 'PRIVATE' not in json.dumps(d), d; open(sys.argv[2],'w').write(d['ca_pem'])" "$W/station-ca.json" "$W/ca-recue.pem" \
  || fail "AC du hub : $(cut -c1-300 "$W/station-ca.json")"
ST3=$(api /bases/SIM1/station-tokens -H 'content-type: application/json' -d '{"expires_days":1}' | json 'd["token"]')
STATION_TOKEN="$ST3" STATION_CAFILE="$W/ca-recue.pem" python3 "$ROOT/scripts/station-api-check.py" "https://127.0.0.1:$PORT_T" SIM1 "$W/station-api-tls" > "$W/station-tls.log" 2>&1 \
  || fail "API des stations en HTTPS : $(tail -n 3 "$W/station-tls.log")"
ok "station : contrat vérifié en HTTPS avec l'AC du hub ($(python3 -c "import json; print(json.load(open('$W/station-ca.json'))['ca_fingerprint_sha256'][:23])")…)"
python3 - "$PORT_T" <<'EOF2' || fail "HTTPS : certificat non vérifié refusé"
import ssl, socket, sys
try:
    ssl.create_default_context().wrap_socket(socket.create_connection(("127.0.0.1", int(sys.argv[1]))), server_hostname="127.0.0.1")
    sys.exit(1)
except ssl.SSLCertVerificationError:
    pass
EOF2
ok "station : HTTPS sans l'AC du hub refusé (magasin système)"
# Station de RTK Community (édition Master) reliée au hub en HTTPS avec l'AC remise : lectures, événements,
# télémétrie et rapports d'erreur (documents 3, 8, 11, 15), sans écrire dans le caster.
mkdir -p "$W/ms"
SM=$(api /bases/SIM1/station-tokens -H 'content-type: application/json' \
  -d '{"scopes":["status:read","telemetry:write"],"expires_days":1}' | json 'd["token"]')
printf '%s' "$SM" > "$W/ms/jeton"; chmod 600 "$W/ms/jeton"; cp "$W/ca-recue.pem" "$W/ms/hub-ca.pem"
cat > "$W/ms/station.toml" <<EOF2
[station]
name = "Essai e2e"
[api]
listen = "127.0.0.1:18097"
[hub]
url = "https://127.0.0.1:$PORT_T"
ca_file = "hub-ca.pem"
token_file = "jeton"
telemetry = true
[[pipeline]]
id = "base"
failover_after_s = 5
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM1"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "INCONNU"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15097"
EOF2
"$B/rtkc-station-master" --config "$W/ms/station.toml" > "$W/ms/station.log" 2>&1 & MS_PID=$!; PIDS+=($MS_PID)
( sleep 20; api /bases/SIM1/station-message -H 'content-type: application/json' -d '{"message":"essai e2e vers Station de RTK Community"}' >/dev/null ) &
MS_OK=""
for _ in $(seq 1 30); do
  sleep 3
  curl -fsS 127.0.0.1:18097/api/status > "$W/ms/status.json" 2>/dev/null || continue
  if python3 - "$W/ms/status.json" <<'EOF2'
import json, sys
h = json.load(open(sys.argv[1]))["hub"]
r = h["resources"]
need = {"meta", "status", "generations", "position_check", "stream_advice", "metadata"}
ok = (h["state"] == "ok" and need <= set(r) and h["events_state"] == "ok"
      and h["telemetry_sent"] >= 1 and h["reports_sent"] >= 1
      and any(e["type"] == "operator_message" for e in h["events"]))
sys.exit(0 if ok else 1)
EOF2
  then MS_OK=1; break; fi
done
curl -fsS "127.0.0.1:18097/api/hub/exchanges?n=400" > "$W/ms/exchanges.json" || fail "échanges avec le hub illisibles"
grep -q "$SM" "$W/ms/exchanges.json" && fail "jeton de la station dans le journal des échanges"
python3 - "$W/ms/exchanges.json" <<'EOF2' || fail "journal des échanges : $(cut -c1-600 "$W/ms/exchanges.json")"
import json, sys
x = json.load(open(sys.argv[1]))["exchanges"]
paths = {e["path"] for e in x}
assert len(x) >= 8, len(x)
assert "/api/v1/station/status" in paths and any(p.startswith("/api/v1/station/events") for p in paths), paths
assert any(e["method"] == "POST" and "telemetry" in e["path"] and e["status"] in (200, 201, 202, 204) for e in x), [e for e in x if e["method"] == "POST"]
ok = [e for e in x if e["status"] == 200]
assert ok and all(isinstance(e["ms"], int) and e["received"] > 0 for e in ok), ok[:2]
assert all(isinstance(e["body"], (dict, list, str)) for e in x)
print("%d échanges, %d chemins" % (len(x), len(paths)))
EOF2
ok "échanges avec le hub journalisés (GET /api/hub/exchanges) : lectures, événements, télémétrie, corps gardés, jeton absent"
# Agents de la station en corrélation avec le hub : fonctions annoncées, contexte du réseau lu,
# diagnostics rendus dans la télémétrie, vue des opérateurs.
for _ in $(seq 1 40); do
  sleep 2
  curl -fsS 127.0.0.1:18097/api/status > "$W/ms/status2.json" 2>/dev/null || continue
  json '"fleet_context" in d["hub"]["resources"]' < "$W/ms/status2.json" | has True || continue
  api /fleet/agents > "$W/ms/fleet.json" 2>/dev/null || continue
  json 'any(s["mountpoint"] == "SIM1" for s in d["stations"])' < "$W/ms/fleet.json" | has True && break
done
json 'set(d["hub"]["resources"]["status"]["body"]["features"]) >= {"agents", "fleet_context"} and "reporting" in d["hub"]["resources"]["fleet_context"]["body"]' < "$W/ms/status2.json" | has True || fail "agents et hub : fonctions annoncées ou contexte du réseau absents : $(json 'sorted(d["hub"]["resources"])' < "$W/ms/status2.json")"
json 'd["external_ai"] is False and d["reporting"] >= 1 and any(s["mountpoint"] == "SIM1" for s in d["stations"])' < "$W/ms/fleet.json" | has True || fail "agents et hub : vue des opérateurs : $(cut -c1-600 "$W/ms/fleet.json")"
# Le contexte est repris au pas suivant des agents (30 s).
for _ in $(seq 1 25); do curl -fsS 127.0.0.1:18097/api/agents 2>/dev/null | json 'd["running"] and d["fleet"] is not None' 2>/dev/null | has True && break; sleep 2; done
curl -fsS 127.0.0.1:18097/api/agents | json 'd["running"] and d["fleet"] is not None and "reporting" in d["fleet"]' | has True || fail "agents de la station : contexte du réseau non repris : $(curl -s 127.0.0.1:18097/api/agents | json 'd["fleet"], d["agents"][-1]')"
api /agent/brief | json '"internal_agents" in d and d["internal_agents"] is not None' | has True || fail "résumé de situation sans les agents internes"
ok "agents en corrélation avec le hub : fonctions annoncées (status.features), contexte du réseau lu par la station, diagnostics rendus dans la télémétrie et visibles des opérateurs (/fleet/agents), repris dans le résumé de situation"
kill "$MS_PID" 2>/dev/null || true
[ -n "$MS_OK" ] || fail "Station de RTK Community reliée au hub : $(python3 -c "import json; h=json.load(open('$W/ms/status.json'))['hub']; print({k: h[k] for k in ('state','events_state','telemetry_sent','reports_sent','reports_dropped','last_error')}, sorted(h['resources']), [e['type'] for e in h['events']])" 2>/dev/null)"
grep -q "$SM" "$W/ms/station.log" && fail "jeton de la station dans son journal"
[ -f "$W/ms/hub-events.json" ] && python3 -c "import json,sys; c=json.load(open('$W/ms/hub-events.json')); sys.exit(0 if c['after'] >= 1 and c['hub_instance_id'] else 1)" \
  || fail "curseur d'événements non conservé"
api "/reports?origin=station&since_h=1" | python3 -c "
import json,sys; g=json.load(sys.stdin)['groups']
sys.exit(0 if any(x['software']=='rtkc-station-master' and 'INCONNU' in x['message'] for x in g) else 1)" \
  || fail "rapport d'erreur de Station de RTK Community absent du hub"
ok "Station de RTK Community Master reliée en HTTPS : 6 ressources lues, message de l'opérateur reçu, curseur conservé, télémétrie et rapport d'erreur reçus par le hub"

echo "== mises à jour de la Station (contrat 17) : version signée, plan par lot, bascule A/B, retour arrière"
# Garde du lanceur : la Station construite par ce banc (le défaut de l'essai est la Station C de
# c_port, que ce banc ne construit pas).
STATION_TEST_GUARD="$B/rtkc-station" bash "$ROOT/deploy/station/test-station-launcher.sh" > "$W/launcher.log" 2>&1 \
  || fail "lanceur A/B : $(grep ÉCHEC "$W/launcher.log" | head -3)$(grep -q ÉCHEC "$W/launcher.log" || tail -3 "$W/launcher.log")"
ok "lanceur A/B : relance, compteur de démarrages, retour arrière (nombre et âge), binaire installé prioritaire quand il change"
ARCH_E2E="$(uname -m)-gnu"
strip -o "$W/ms/station-v999" "$B/rtkc-station" 2>/dev/null || cp "$B/rtkc-station" "$W/ms/station-v999"
if [ "$E2E_HUB" = c ]; then
  code=$(curl -s -o "$W/ms/sans-preuve.json" -w '%{http_code}' -X POST "localhost:$PORT_H/api/v1/updates/releases/upload" \
    -H "authorization: Bearer $TOKEN" -H "X-Version: 9.9.9" -H "X-Edition: station" -H "X-Arch: $ARCH_E2E" --data-binary "@$W/ms/station-v999")
  [ "$code" = 400 ] || fail "version sans signature du projet acceptée : HTTP $code"
fi
R=$(curl -fsS -X POST "localhost:$PORT_H/api/v1/updates/releases/upload" -H "authorization: Bearer $TOKEN" \
  -H "X-Version: 9.9.9" -H "X-Edition: station" -H "X-Arch: $ARCH_E2E" -H "X-Notes: essai e2e" \
  -H "X-Project-Manifest: $(preuve_projet "$W/ms/station-v999" 9.9.9 "$ARCH_E2E")" \
  --data-binary "@$W/ms/station-v999") || fail "publication de la version 9.9.9"
REL_OK=$(echo "$R" | json 'd["id"]'); echo "$R" | json 'd["signing_key"].startswith("ed25519:") and len(d["sha256"]) == 64' | has True || fail "version publiée : $R"
curl -fsS "localhost:$PORT_H/api/v1/meta" | json 'd["update_signing_key"].startswith("ed25519:")' | has True || fail "clé de signature absente de /meta"
# Clé de publication épinglée hors bande dans la station OTA : obligatoire depuis 0091 (plus jamais lue
# dans /meta par la station).
OSK=$(curl -fsS "localhost:$PORT_H/api/v1/meta" | json 'd["update_signing_key"]')
# Fichiers pour une mise à jour manuelle (page de la Station) : binaire et {manifest, signature}.
echo "$R" > "$W/ms/rel-999.json"
curl -fsS "localhost:$PORT_H/api/v1/updates/releases/$REL_OK/signed.json" -H "authorization: Bearer $TOKEN" -o "$W/ms/rel-999.signed.json" || fail "manifeste signé de la version"
curl -fsS "localhost:$PORT_H/api/v1/updates/releases/$REL_OK/binary" -H "authorization: Bearer $TOKEN" -o "$W/ms/rel-999.bin" -D "$W/ms/rel-999.h" || fail "binaire de la version"
python3 - "$W/ms" <<'EOF2' || fail "fichiers de mise à jour manuelle"
import hashlib, json, sys, os
d = sys.argv[1]
pub = json.load(open(os.path.join(d, "rel-999.json")))
sig = json.load(open(os.path.join(d, "rel-999.signed.json")))
assert set(sig) == {"manifest", "signature"}, sig
assert sig["manifest"] == pub["manifest"] and sig["signature"] == pub["signature"], (sig, pub)
b = open(os.path.join(d, "rel-999.bin"), "rb").read()
assert hashlib.sha256(b).hexdigest() == pub["sha256"] == sig["manifest"]["sha256"]
assert open(os.path.join(d, "station-v999"), "rb").read() == b
assert "rtkc-station-station-9.9.9-" in open(os.path.join(d, "rel-999.h")).read()
EOF2
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/updates/releases/$REL_OK/signed.json")
[ "$code" = 401 ] || fail "manifeste signé sans authentification : HTTP $code"
# Version corrompue sur le disque du hub après publication : jamais installée (SHA-256).
R=$(curl -fsS -X POST "localhost:$PORT_H/api/v1/updates/releases/upload" -H "authorization: Bearer $TOKEN" \
  -H "X-Version: 9.9.8" -H "X-Edition: station" -H "X-Arch: $ARCH_E2E" \
  -H "X-Project-Manifest: $(preuve_projet "$W/ms/station-v999" 9.9.8 "$ARCH_E2E")" --data-binary "@$W/ms/station-v999") || fail "publication de la version 9.9.8"
REL_BAD=$(echo "$R" | json 'd["id"]')
# Mêmes taille et en-tête, 8 octets changés au milieu : seul le SHA-256 peut le voir (un fichier
# allongé est refusé plus tôt, taille annoncée dépassée : response_too_large).
python3 - "$W/updates/station/9.9.8/$ARCH_E2E/rtkc-station" <<'EOF2'
import os, sys
with open(sys.argv[1], "r+b") as f:
    f.seek(os.path.getsize(sys.argv[1]) // 2)
    f.write(b"corrompu")
EOF2
api /updates/releases | json 'len(d["releases"])' | has 2 || fail "liste des versions"
cat > "$W/ms/station.toml" <<EOF2
[station]
name = "Essai e2e OTA"
[api]
listen = "127.0.0.1:18098"
[hub]
url = "https://127.0.0.1:$PORT_T"
ca_file = "hub-ca.pem"
token_file = "jeton"
telemetry = true
update_min_uptime_s = 5
update_signing_key = "$OSK"
[[pipeline]]
id = "base"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM1"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15098"
EOF2
rm -rf "$W/ms/bin"
# Boucle de relance (rôle de systemd) : le code 75 demande une relance par le lanceur.
( set +e; while true; do STATION_BASE_DIR="$W/ms" STATION_UPDATE_MAX_AGE_S=120 "$ROOT/deploy/station/station-launcher.sh" "$B/rtkc-station" --config "$W/ms/station.toml" >> "$W/ms/station-ota.log" 2>&1; rc=$?; [ "$rc" -eq 75 ] || break; sleep 1; done ) & MS2_PID=$!
PIDS+=($MS2_PID)
# Le hub ne retient une base qu'après un appel de sa Station au service de mise à jour.
if [ "$E2E_HUB" = c ]; then
  for _ in $(seq 1 45); do
    api "/updates/releases?preview=true" | json 'any(s["mountpoint"] == "SIM1" and s["eligible"] for s in d["preview"]["stations"])' | has True && break
    sleep 2
  done
  api "/updates/releases?preview=true" | json 'any(s["mountpoint"] == "SIM1" and s["eligible"] and s["path"] == "tunnel" for s in d["preview"]["stations"])' | has True \
    || fail "SIM1 non retenue : $(api "/updates/releases?preview=true" | json 'd["preview"]')"
fi
NOW_UTC=$(date -u +%Y-%m-%dT%H:%M:%SZ)
R=$(api /updates/rollouts -H 'content-type: application/json' -d "{\"release_id\":$REL_BAD,\"name\":\"corrompue\",\"select\":{\"mountpoints\":[\"SIM1\"]},\"batches\":[{\"at_utc\":\"$NOW_UTC\",\"share\":1.0}],\"window_min\":30,\"jitter_min\":0,\"max_failures\":0}") || fail "plan corrompu"
ROLL_BAD=$(echo "$R" | json 'd["id"]'); echo "$R" | json 'd["stations"][0]["mountpoint"] == "SIM1" and d["stations"][0]["state"] == "planned"' | has True || fail "plan corrompu : $R"
for _ in $(seq 1 60); do
  sleep 3
  api /updates/rollouts/$ROLL_BAD | json 'd["stations"][0]["state"] == "failed" and d["state"] == "paused"' | has True && break
done
api /updates/rollouts/$ROLL_BAD > "$W/ms/roll-bad.json"
python3 - "$W/ms/roll-bad.json" "$E2E_HUB" "$W/ms/bin" <<'EOF2' || fail "plan corrompu : $(cut -c1-500 "$W/ms/roll-bad.json")"
import json, os, sys
d = json.load(open(sys.argv[1]))
s = d["stations"][0]
# Le hub C relit le fichier et refuse de le servir (409) ; avec le hub Rust, la Station s'en aperçoit.
assert s["state"] == "failed" and {"c": "409", "rust": "checksum"}[sys.argv[2]] in (s["reason"] or ""), s
assert not os.path.exists(os.path.join(sys.argv[3], "9.9.8")), "version corrompue posée sur la Station"
assert d["state"] == "paused" and d["failures"] == 1, d
EOF2
ok "mise à jour corrompue sur le disque du hub : jamais installée (SHA-256), plan mis en pause au premier échec"
R=$(api /updates/rollouts -H 'content-type: application/json' -d "{\"release_id\":$REL_OK,\"name\":\"9.9.9 sur SIM1\",\"select\":{\"mountpoints\":[\"SIM1\"]},\"batches\":[{\"at_utc\":\"$NOW_UTC\",\"share\":1.0}],\"window_min\":30,\"jitter_min\":0}") || fail "plan 9.9.9"
ROLL_OK=$(echo "$R" | json 'd["id"]')
for _ in $(seq 1 80); do
  sleep 3
  api /updates/rollouts/$ROLL_OK | json 'd["stations"][0]["state"] == "confirmed" and d["state"] == "done"' | has True && break
done
api /updates/rollouts/$ROLL_OK > "$W/ms/roll-ok.json"
python3 - "$W/ms/roll-ok.json" "$W/ms" <<'EOF2' || fail "plan 9.9.9 : $(cut -c1-600 "$W/ms/roll-ok.json") ; $(tail -n 5 "$W/ms/station-ota.log")"
import json, os, sys
d = json.load(open(sys.argv[1])); base = sys.argv[2]
s = d["stations"][0]
assert s["state"] == "confirmed" and d["state"] == "done", (s, d["state"])
assert s["duration_s"] is not None and s["duration_s"] < 120, s
assert os.readlink(os.path.join(base, "bin", "current")) == "9.9.9", "lien current"
# Depuis 0113 (un agent) : copie instantanée du programme en service, jamais l'ancien dossier « system ».
prev = os.readlink(os.path.join(base, "bin", "previous"))
assert prev.startswith("system-") and os.path.isfile(os.path.join(base, "bin", prev, "rtkc-station")), ("lien previous", prev)
assert not os.path.exists(os.path.join(base, "bin", "pending.json")), "marqueur effacé"
assert os.listdir(os.path.join(base, "bin", "history")), "historique"
EOF2
api /updates/fleet | json 'any(f["edition"] == "station" and f["stations"] >= 1 for f in d)' | has True || fail "flotte par version"
api /bases/SIM1 -H 'accept: application/json' > /dev/null
curl -fsS 127.0.0.1:18098/api/status | json 'd["hub"]["update"]["state"]' | has confirmed || fail "état local de la mise à jour : $(curl -s 127.0.0.1:18098/api/status | json 'd["hub"]["update"]')"
kill "$MS2_PID" 2>/dev/null || true; pkill -P "$MS2_PID" 2>/dev/null || true
ok "mise à jour 9.9.9 : lue dans la fenêtre, téléchargée et vérifiée (taille, SHA-256, signature Ed25519), bascule A/B par le lanceur, relancée et confirmée ; flotte à jour"

echo "== firmware d'un récepteur Septentrio depuis la Station (lot H) : doublure, fichier accepté, fichier corrompu"
mkdir -p "$W/fw"; head -c 300000 /dev/urandom > "$W/fw/mosaic-x5-9.9.9.suf"
printf '[station]\nname = "fw"\n[[pipeline]]\nid = "base"\n[[pipeline.input]]\nkind = "tcp"\naddress = "127.0.0.1:1"\n' > "$W/fw/station.toml"
"$B/rtkc-station-master" --config "$W/fw/station.toml" --simulate-septentrio 127.0.0.1:18077 "$W/fw/mosaic-x5-9.9.9.suf" 4.14.10.1 9.9.9 > "$W/fw/sim1.log" 2>&1 & FW_SIM=$!
sleep 1
"$B/rtkc-station-master" --config "$W/fw/station.toml" --upgrade-firmware "$W/fw/mosaic-x5-9.9.9.suf" --tcp 127.0.0.1:18077 --expect-version 9.9.9 --yes > "$W/fw/up1.log" 2>&1 \
  || fail "mise à jour Septentrio simulée : $(tail -n 3 "$W/fw/up1.log")"
grep -q "4.14.10.1 → 9.9.9" "$W/fw/up1.log" || fail "version relue : $(tail -n 3 "$W/fw/up1.log")"
kill "$FW_SIM" 2>/dev/null || true; wait "$FW_SIM" 2>/dev/null || true
# Fichier corrompu (même taille) : la doublure revient en mode normal, version inchangée, code 7.
# L'octet est inversé : le contenu est tiré au hasard, une valeur fixe pourrait déjà s'y trouver (1 fois sur 256).
python3 -c '
import sys
d = bytearray(open(sys.argv[1], "rb").read()); d[150000] ^= 0xFF; open(sys.argv[2], "wb").write(d)' "$W/fw/mosaic-x5-9.9.9.suf" "$W/fw/corrompu.suf"
"$B/rtkc-station-master" --config "$W/fw/station.toml" --simulate-septentrio 127.0.0.1:18077 "$W/fw/mosaic-x5-9.9.9.suf" 4.14.10.1 9.9.9 > "$W/fw/sim2.log" 2>&1 & FW_SIM=$!
sleep 1
set +e
"$B/rtkc-station-master" --config "$W/fw/station.toml" --upgrade-firmware "$W/fw/corrompu.suf" --tcp 127.0.0.1:18077 --expect-version 9.9.9 --yes > "$W/fw/up2.log" 2>&1; rc=$?
set -e
[ "$rc" = 7 ] || fail "fichier corrompu : code $rc attendu 7 : $(tail -n 3 "$W/fw/up2.log")"
grep -q "version attendue 9.9.9, version relue 4.14.10.1" "$W/fw/up2.log" || fail "fichier corrompu : $(tail -n 2 "$W/fw/up2.log")"
kill "$FW_SIM" 2>/dev/null || true; wait "$FW_SIM" 2>/dev/null || true
# Mauvaise extension : refus avant tout envoi.
"$B/rtkc-station-master" --config "$W/fw/station.toml" --upgrade-firmware "$W/fw/station.toml" --tcp 127.0.0.1:18077 --yes > "$W/fw/up3.log" 2>&1 && fail "fichier non .suf accepté"
python3 -c "
import json; ls=[json.loads(l) for l in open('$W/fw/firmware.jsonl')]
assert len(ls)==2 and ls[0]['ok'] and ls[0]['after']=='9.9.9' and not ls[1]['ok'] and ls[1]['after']=='4.14.10.1' and ls[0]['sha256']!=ls[1]['sha256'], ls" || fail "journal firmware.jsonl"
ok "firmware Septentrio : identification avant, « Ready for SUF download », 300 000 octets envoyés, version 9.9.9 relue ; fichier corrompu refusé par le récepteur (version inchangée, code 7) ; fichier non .suf refusé ; journal"
# Unicore UM980 : paquet .pkg (en-tête magique + produit), chargeur série XMODEM-1K (doublure).
python3 - "$W/fw" <<'EOF2'
import os, sys
d = sys.argv[1]
def pkg(product, n, seed):
    h = bytearray(0xC0); h[0:4] = bytes([0xA5, 0xA4, 0xA3, 0xA2]); h[0x9C:0x9C+len(product)] = product.encode()
    body = bytes((i * seed % 251) for i in range(n))
    return bytes(h) + body
open(f"{d}/UM980_R4.10Build20739.pkg", "wb").write(pkg("UM980", 150000, 13))
open(f"{d}/UM982_R4.10Build20739.pkg", "wb").write(pkg("UM982", 150000, 13))
b = bytearray(pkg("UM980", 150000, 13)); b[70000] ^= 0xFF
open(f"{d}/UM980_corrompu.pkg", "wb").write(bytes(b))
EOF2
"$B/rtkc-station-master" --config "$W/fw/station.toml" --simulate-unicore 127.0.0.1:18078 "$W/fw/UM980_R4.10Build20739.pkg" R4.10Build11833 R4.10Build20739 > "$W/fw/usim1.log" 2>&1 & FW_SIM=$!
sleep 1
"$B/rtkc-station-master" --config "$W/fw/station.toml" --upgrade-firmware "$W/fw/UM980_R4.10Build20739.pkg" --tcp 127.0.0.1:18078 --expect-version 20739 --yes > "$W/fw/uup1.log" 2>&1 \
  || fail "mise à jour Unicore simulée : $(tail -n 3 "$W/fw/uup1.log")"
grep -q "R4.10Build11833 → R4.10Build20739" "$W/fw/uup1.log" && grep -q "147 paquets (0 renvoyés)" "$W/fw/uup1.log" || fail "Unicore : $(tail -n 4 "$W/fw/uup1.log")"
kill "$FW_SIM" 2>/dev/null || true; wait "$FW_SIM" 2>/dev/null || true
"$B/rtkc-station-master" --config "$W/fw/station.toml" --simulate-unicore 127.0.0.1:18078 "$W/fw/UM980_R4.10Build20739.pkg" R4.10Build11833 R4.10Build20739 > "$W/fw/usim2.log" 2>&1 & FW_SIM=$!
sleep 1
set +e
"$B/rtkc-station-master" --config "$W/fw/station.toml" --upgrade-firmware "$W/fw/UM980_corrompu.pkg" --tcp 127.0.0.1:18078 --expect-version 20739 --yes > "$W/fw/uup2.log" 2>&1; rc=$?
set -e
[ "$rc" = 7 ] || fail "Unicore corrompu : code $rc attendu 7 : $(tail -n 3 "$W/fw/uup2.log")"
grep -q "backup succeed" "$W/fw/uup2.log" && grep -q "après : UM980 R4.10Build11833" "$W/fw/uup2.log" || fail "Unicore corrompu : $(tail -n 3 "$W/fw/uup2.log")"
kill "$FW_SIM" 2>/dev/null || true; wait "$FW_SIM" 2>/dev/null || true
"$B/rtkc-station-master" --config "$W/fw/station.toml" --simulate-unicore 127.0.0.1:18078 "$W/fw/UM980_R4.10Build20739.pkg" > "$W/fw/usim3.log" 2>&1 & FW_SIM=$!
sleep 1
set +e
"$B/rtkc-station-master" --config "$W/fw/station.toml" --upgrade-firmware "$W/fw/UM982_R4.10Build20739.pkg" --tcp 127.0.0.1:18078 --yes > "$W/fw/uup3.log" 2>&1; rc=$?
set -e
[ "$rc" = 6 ] || fail "paquet UM982 sur un UM980 : code $rc attendu 6 : $(tail -n 2 "$W/fw/uup3.log")"
kill "$FW_SIM" 2>/dev/null || true; wait "$FW_SIM" 2>/dev/null || true
python3 -c "
import json; ls=[json.loads(l) for l in open('$W/fw/firmware.jsonl')]
u=[l for l in ls if l['file'].endswith('.pkg')]
assert len(u)==3 and u[0]['ok'] and u[0]['packets']==147 and not u[1]['ok'] and not u[1]['verified'] and not u[2]['ok'] and u[2]['bytes_sent']==0 and u[2]['product']=='UM982', u" || fail "journal firmware.jsonl (Unicore)"
ok "firmware Unicore UM980 : VERSIONA, RESET et menu du chargeur, 147 paquets XMODEM-1K acquittés, « backup succeed », build 20739 relu ; paquet corrompu refusé par le chargeur (version inchangée, code 7) ; paquet UM982 refusé avant envoi (code 6) ; journal"

echo "== configuration u-blox : aperçu différentiel (VALGET) puis profil envoyé (VALSET) sur doublure"
printf '[station]\nname = "ubx"\n[[pipeline]]\nid = "base"\n[pipeline.station]\nstation_id = 1\nllh = [45.0, 3.0, 400.0]\n[[pipeline.input]]\nkind = "tcp"\naddress = "127.0.0.1:1"\n' > "$W/fw/ubx.toml"
"$B/rtkc-station-master" --config "$W/fw/ubx.toml" --simulate-ublox 127.0.0.1:18079 > "$W/fw/ubxsim.log" 2>&1 & UBX_SIM=$!
sleep 1
set +e
"$B/rtkc-station-master" --config "$W/fw/ubx.toml" --diff-profile ublox_x20p --tcp 127.0.0.1:18079 > "$W/fw/ubxdiff1.log" 2>&1; rc=$?
set -e
[ "$rc" = 3 ] || fail "aperçu u-blox avant envoi : code $rc attendu 3 : $(tail -n 3 "$W/fw/ubxdiff1.log")"
grep -q "14 clé(s) sur 15 changent" "$W/fw/ubxdiff1.log" && grep -q "≠ CFG-TMODE-ECEF_X (cm)" "$W/fw/ubxdiff1.log" || fail "aperçu u-blox : $(grep -c '≠' "$W/fw/ubxdiff1.log") lignes ≠"
kill "$UBX_SIM" 2>/dev/null || true; wait "$UBX_SIM" 2>/dev/null || true
"$B/rtkc-station-master" --config "$W/fw/ubx.toml" --simulate-ublox 127.0.0.1:18079 > "$W/fw/ubxsim2.log" 2>&1 & UBX_SIM=$!
sleep 1
# La doublure garde sa configuration d'une connexion à l'autre : envoi, puis retour arrière.
"$B/rtkc-station-master" --config "$W/fw/ubx.toml" --apply-profile ublox_x20p --tcp 127.0.0.1:18079 --yes > "$W/fw/ubxapply.log" 2>&1 \
  || fail "profil u-blox sur doublure : $(tail -n 3 "$W/fw/ubxapply.log")"
grep -q "profil appliqué et vérifié" "$W/fw/ubxapply.log" && grep -q "1005×" "$W/fw/ubxapply.log" || fail "profil u-blox : $(tail -n 3 "$W/fw/ubxapply.log")"
UBX_BACKUP=$(ls "$W"/fw/ubx-config-avant-*.json 2>/dev/null | head -n1)
[ -n "$UBX_BACKUP" ] || fail "sauvegarde de la configuration u-blox absente"
"$B/rtkc-station-master" --config "$W/fw/ubx.toml" --diff-profile ublox_x20p --tcp 127.0.0.1:18079 > "$W/fw/ubxdiff2.log" 2>&1 \
  || fail "aperçu après envoi : $(tail -n 2 "$W/fw/ubxdiff2.log")"
"$B/rtkc-station-master" --config "$W/fw/ubx.toml" --restore-profile "$UBX_BACKUP" --tcp 127.0.0.1:18079 --yes > "$W/fw/ubxrestore.log" 2>&1 \
  || fail "retour arrière u-blox : $(tail -n 3 "$W/fw/ubxrestore.log")"
grep -q "retour arrière fait : 15 valeurs relues conformes" "$W/fw/ubxrestore.log" || fail "retour arrière : $(tail -n 2 "$W/fw/ubxrestore.log")"
set +e
"$B/rtkc-station-master" --config "$W/fw/ubx.toml" --diff-profile ublox_x20p --tcp 127.0.0.1:18079 > "$W/fw/ubxdiff3.log" 2>&1; rc=$?
set -e
[ "$rc" = 3 ] && grep -q "14 clé(s) sur 15 changent" "$W/fw/ubxdiff3.log" || fail "après retour arrière, le récepteur devrait être revenu à son état initial (code $rc)"
kill "$UBX_SIM" 2>/dev/null || true; wait "$UBX_SIM" 2>/dev/null || true
ok "u-blox : aperçu VALGET (14 clés sur 15 changent, code 3), configuration en vigueur sauvegardée, profil VALSET accusé, RTCM vérifié, conforme ensuite ; retour arrière (15 valeurs relues), état initial retrouvé"

echo "== assistant web : « Configurer mon récepteur » sur un F9P neuf (doublure u-blox), sortie brute, retour arrière"
mkdir -p "$W/rxweb"
"$B/rtkc-station" --simulate-ublox 127.0.0.1:18085 > "$W/rxweb/sim.log" 2>&1 & RX_SIM=$!; PIDS+=($RX_SIM)
STATION_LISTEN=127.0.0.1:18086 "$B/rtkc-station" --config "$W/rxweb/station.toml" > "$W/rxweb/setup.log" 2>&1 & RX_SETUP=$!; PIDS+=($RX_SETUP)
for _ in $(seq 1 50); do grep -q "code [A-Z0-9]\{5\}-" "$W/rxweb/setup.log" 2>/dev/null && break; sleep 0.2; done
RX_CODE=$(grep -o "code [A-Z0-9]\{5\}-[A-Z0-9]\{5\}" "$W/rxweb/setup.log" | tail -n1 | cut -d' ' -f2)
[ -n "$RX_CODE" ] || fail "assistant : code de mise en route absent du journal"
rx() { curl -s -o "$W/rxweb/r.json" -w '%{http_code}' -X POST "localhost:18086/api/setup/$1" -H "x-setup-code: $RX_CODE" -H 'content-type: application/json' -d "$2"; }
RX_IN='"input":{"kind":"tcp","address":"127.0.0.1:18085"},"model":"ublox_brut","port":"usb"'
[ "$(rx receiver/preview "{$RX_IN}")" = 200 ] || fail "aperçu : $(cat "$W/rxweb/r.json")"
json 'd["diff"]["changed"] == 7 and len(d["commands"]) == 1 and d["restore"]' < "$W/rxweb/r.json" | has True || fail "aperçu VALGET : $(cat "$W/rxweb/r.json")"
[ "$(rx receiver/apply "{$RX_IN}")" = 400 ] || fail "envoi sans confirmation accepté"
[ "$(curl -s -o /dev/null -w '%{http_code}' -X POST localhost:18086/api/setup/receiver/apply -H 'x-setup-code: ZZZZZ-ZZZZZ' -H 'content-type: application/json' -d "{$RX_IN,\"confirm\":true}")" = 403 ] || fail "envoi sans le code de l'assistant accepté"
[ "$(rx receiver/apply "{$RX_IN,\"confirm\":true}")" = 200 ] || fail "envoi : $(cat "$W/rxweb/r.json")"
json 'd["completed"] and d["verification"]["ok"] and d["verification"]["ubx_rawx"] > 0 and d["backup"].startswith("ubx-config-avant-")' < "$W/rxweb/r.json" | has True || fail "envoi : $(cat "$W/rxweb/r.json")"
RX_BACKUP=$(json 'd["backup"]' < "$W/rxweb/r.json")
[ -s "$W/rxweb/$RX_BACKUP" ] || fail "sauvegarde u-blox absente à côté de station.toml"
[ "$(rx detect '{"kind":"tcp","address":"127.0.0.1:18085"}')" = 200 ] || fail "écoute après envoi"
json 'd["protocol"]' < "$W/rxweb/r.json" | has -x ubx_brut || fail "après envoi, la station devrait reconnaître l'UBX brut : $(cat "$W/rxweb/r.json")"
[ "$(rx receiver/restore "{\"input\":{\"kind\":\"tcp\",\"address\":\"127.0.0.1:18085\"},\"backup\":\"$RX_BACKUP\",\"confirm\":true}")" = 200 ] || fail "retour arrière : $(cat "$W/rxweb/r.json")"
json 'd["conform"]' < "$W/rxweb/r.json" | has True || fail "retour arrière non conforme : $(cat "$W/rxweb/r.json")"
[ "$(rx receiver/preview "{$RX_IN}")" = 200 ] && json 'd["diff"]["changed"]' < "$W/rxweb/r.json" | has -x 7 || fail "après retour arrière, état initial attendu : $(cat "$W/rxweb/r.json")"
[ ! -e "$W/rxweb/station.toml" ] || fail "l'assistant ne doit pas écrire station.toml en configurant le récepteur"
kill "$RX_SETUP" "$RX_SIM" 2>/dev/null || true; wait "$RX_SETUP" "$RX_SIM" 2>/dev/null || true
ok "assistant web : aperçu VALGET (7 valeurs), refus sans confirmation ni code, sortie brute RAWX/SFRBX/NAV-PVT/MON-RF accusée et vérifiée, valeurs d'avant sauvegardées, UBX brut reconnu à l'écoute, retour arrière relu conforme"

echo "== maintenance du récepteur depuis la station en service (lot S2) : pause de l'entrée, jeton, port imposé, configuration, mesure, reprise"
mkdir -p "$W/mnt"
"$B/rtkc-station" --simulate-ublox 127.0.0.1:18091 > "$W/mnt/sim.log" 2>&1 & MN_SIM=$!; PIDS+=($MN_SIM)
cat > "$W/mnt/station.toml" <<'EOF2'
[station]
name = "Maintenance"
[api]
listen = "127.0.0.1:18092"
[[pipeline]]
id = "base"
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:18091"
EOF2
"$B/rtkc-station" --config "$W/mnt/station.toml" > "$W/mnt/station.log" 2>&1 & MN_ST=$!; PIDS+=($MN_ST)
for _ in $(seq 1 50); do curl -fsS -o "$W/mnt/st.json" 127.0.0.1:18092/api/status 2>/dev/null && break; sleep 0.2; done
# MN_A : arguments de connexion (vide : aucun).
MN_A=()
mn() { curl -s -o "$W/mnt/r.json" -w '%{http_code}' -X POST "127.0.0.1:18092/api/$1" -H 'content-type: application/json' ${MN_TOK:+-H "x-setup-code: $MN_TOK"} "${MN_A[@]}" -d "$2"; }
[ "$(mn maintenance/open '{"pipeline":"base"}')" = 401 ] || fail "maintenance : ouverte sans mot de passe choisi : $(cat "$W/mnt/r.json")"
st_setup 127.0.0.1:18092 "$W/mnt"
[ "$(mn maintenance/open '{"pipeline":"base"}')" = 401 ] || fail "maintenance : ouverte sans connexion : $(cat "$W/mnt/r.json")"
MN_A=("${ST_BAD[@]}")
[ "$(mn maintenance/open '{"pipeline":"base"}')" = 401 ] || fail "maintenance : mauvais mot de passe accepté : $(cat "$W/mnt/r.json")"
MN_A=()
[ "$(mn setup/receiver/preview '{"input":{"kind":"tcp","address":"127.0.0.1:18091"},"model":"ublox_brut","port":"usb"}')" = 403 ] || fail "maintenance : assistant ouvert sans maintenance"
MN_A=("${ST_AUTH[@]}")
[ "$(mn maintenance/open '{"pipeline":"base"}')" = 200 ] || fail "maintenance : ouverture : $(cat "$W/mnt/r.json")"
MN_A=()
MN_TOK=$(json 'd["token"]' < "$W/mnt/r.json")
json 'd["input"]["kind"] == "tcp" and d["expires_in_s"] == 1200' < "$W/mnt/r.json" | has True || fail "maintenance : réponse d'ouverture : $(cat "$W/mnt/r.json")"
curl -fsS 127.0.0.1:18092/api/status | json 'd["pipelines"][0]["inputs"][0]["state"]' | has -x maintenance || fail "maintenance : entrée pas en pause"
MN_A=("${ST_AUTH[@]}")
[ "$(mn maintenance/open '{"pipeline":"base"}')" = 409 ] || fail "maintenance : deuxième ouverture acceptée"
MN_A=()
[ "$(mn setup/receiver/preview '{"input":{"kind":"tcp","address":"127.0.0.1:18085"},"model":"ublox_brut","port":"usb"}')" = 403 ] || fail "maintenance : autre port accepté"
json 'd["code"]' < "$W/mnt/r.json" | has -x port_not_in_maintenance || fail "maintenance : refus attendu : $(cat "$W/mnt/r.json")"
MN_IN='"input":{"kind":"tcp","address":"127.0.0.1:18091"},"model":"ublox_brut","port":"usb"'
[ "$(mn setup/receiver/preview "{$MN_IN}")" = 200 ] || fail "maintenance : aperçu : $(cat "$W/mnt/r.json")"
json 'd["diff"]["changed"] == 7' < "$W/mnt/r.json" | has True || fail "maintenance : aperçu VALGET : $(cat "$W/mnt/r.json")"
[ "$(mn setup/receiver/apply "{$MN_IN}")" = 400 ] || fail "maintenance : envoi sans confirmation accepté"
[ "$(mn setup/receiver/apply "{$MN_IN,\"confirm\":true}")" = 200 ] || fail "maintenance : envoi : $(cat "$W/mnt/r.json")"
json 'd["completed"] and d["verification"]["ok"] and d["verification"]["ubx_rawx"] > 0' < "$W/mnt/r.json" | has True || fail "maintenance : envoi vérifié : $(cat "$W/mnt/r.json")"
[ "$(mn setup/survey '{"input":{"kind":"tcp","address":"127.0.0.1:18091"},"seconds":30}')" = 200 ] || fail "maintenance : mesure : $(cat "$W/mnt/r.json")"
for _ in $(seq 1 30); do sleep 1; curl -s -H "x-setup-code: $MN_TOK" 127.0.0.1:18092/api/setup/survey > "$W/mnt/sv.json"; json 'd["samples"] >= 3' < "$W/mnt/sv.json" | has True && break; done
json 'd["samples"] >= 3 and d["mean"] is not None and d["from"] == "ubx"' < "$W/mnt/sv.json" | has True || fail "maintenance : moyenne : $(cat "$W/mnt/sv.json")"
curl -s -o /dev/null -X DELETE -H "x-setup-code: $MN_TOK" 127.0.0.1:18092/api/setup/survey
printf 'pas un firmware' > "$W/mnt/x.bin"
code=$(curl -s -o "$W/mnt/r.json" -w '%{http_code}' -X POST "127.0.0.1:18092/api/maintenance/firmware?name=x.bin&confirm=true" -H "x-setup-code: $MN_TOK" --data-binary @"$W/mnt/x.bin")
[ "$code" = 422 ] || fail "maintenance : fichier de firmware inconnu accepté ($code)"
code=$(curl -s -o "$W/mnt/r.json" -w '%{http_code}' -X POST "127.0.0.1:18092/api/maintenance/firmware?name=x.bin" -H "x-setup-code: $MN_TOK" --data-binary @"$W/mnt/x.bin")
[ "$code" = 400 ] && grep -q not_confirmed "$W/mnt/r.json" || fail "maintenance : firmware envoyé sans confirmation ($code)"
[ "$(mn maintenance/close '{"token":"ZZZZZ-ZZZZZ"}')" = 403 ] || fail "maintenance : fermeture sans jeton acceptée"
[ "$(mn maintenance/close "{\"token\":\"$MN_TOK\"}")" = 200 ] || fail "maintenance : fermeture : $(cat "$W/mnt/r.json")"
[ "$(mn setup/receiver/preview "{$MN_IN}")" = 403 ] || fail "maintenance : jeton encore valable après la fermeture"
# Lecture reprise : nouvelle connexion de l'entrée (la doublure ne sert qu'un client à la fois).
for _ in $(seq 1 30); do sleep 0.5; curl -fsS 127.0.0.1:18092/api/status > "$W/mnt/st2.json"; json '(lambda i: i["state"] != "maintenance" and i["connections"] >= 2)(d["pipelines"][0]["inputs"][0])' < "$W/mnt/st2.json" | has True && break; done
json '(lambda i: i["state"] != "maintenance" and i["connections"] >= 2)(d["pipelines"][0]["inputs"][0])' < "$W/mnt/st2.json" | has True || fail "maintenance : lecture pas reprise : $(cut -c1-400 "$W/mnt/st2.json")"
grep -q "maintenance du récepteur ouverte" "$W/mnt/station.log" && grep -q "maintenance du récepteur terminée" "$W/mnt/station.log" || fail "maintenance : journal de la station"
grep -q "$MN_TOK" "$W/mnt/station.log" && fail "maintenance : jeton dans le journal"
# Page Système sur la même station : informations, journal (sans mot de passe ni jeton), actions gardées.
curl -fsS 127.0.0.1:18092/api/system > "$W/mnt/sys.json" || fail "système illisible"
json 'd["edition"] == "station" and d["version"] and d["supervisor"] and d["power_helper"] is False and d["maintenance"]["open"] is False' < "$W/mnt/sys.json" | has True || fail "système : $(cat "$W/mnt/sys.json")"
curl -fsS "127.0.0.1:18092/api/system/logs?n=2000&level=info" > "$W/mnt/logs.json" || fail "journal illisible"
json 'any("maintenance du récepteur ouverte" in l["message"] for l in d["lines"]) and any("mot de passe de la station créé" in l["message"] for l in d["lines"])' < "$W/mnt/logs.json" | has True || fail "journal de la page : $(cut -c1-600 "$W/mnt/logs.json")"
curl -fsS 127.0.0.1:18092/api/system/logs.txt > "$W/mnt/logs.txt" || fail "journal texte"
grep -qF "$ST_PW" "$W/mnt/logs.json" "$W/mnt/logs.txt" "$W/mnt/station.log" && fail "système : mot de passe de la station dans le journal"
grep -q "$MN_TOK" "$W/mnt/logs.json" "$W/mnt/logs.txt" && fail "système : jeton de maintenance dans le journal de la page"
[ "$(mn system/restart '{}')" = 401 ] || fail "système : redémarrage sans connexion accepté"
MN_A=("${ST_AUTH[@]}")
[ "$(mn system/power '{"action":"reboot"}')" = 409 ] || fail "système : redémarrage de la machine sans service système : $(cat "$W/mnt/r.json")"
MN_A=()
json 'd["code"]' < "$W/mnt/r.json" | has -x power_unavailable || fail "système : refus attendu : $(cat "$W/mnt/r.json")"
[ ! -e "$W/mnt/power/request" ] || fail "système : demande déposée sans service système"
# Le journal a quitté Système pour l'onglet Diagnostics (110481d) : même garde, même masquage.
curl -fsS 127.0.0.1:18092/ui/system.js | has "api/system/restart" || fail "script Système absent"
curl -fsS 127.0.0.1:18092/ui/diag.js | has "api/diagnostics/logs" || fail "script Diagnostics (journal) absent"
curl -fsS "127.0.0.1:18092/api/diagnostics/logs.txt" > "$W/mnt/diag-logs.txt" || fail "journal des diagnostics illisible"
grep -q "maintenance du récepteur ouverte" "$W/mnt/diag-logs.txt" || fail "journal des diagnostics : $(head -c 400 "$W/mnt/diag-logs.txt")"
grep -qF -e "$ST_PW" -e "$MN_TOK" "$W/mnt/diag-logs.txt" && fail "journal des diagnostics : mot de passe ou jeton de maintenance en clair"
# Connexion depuis la page (plus de double authentification geste par geste, #136) : mauvais mot
# de passe refusé, le bon ouvre une session (cookie HttpOnly) qui suffit aux écritures sans rien
# redemander, jusqu'à « Se déconnecter » ; une seconde création du mot de passe est refusée.
curl -s 127.0.0.1:18092/api/login | json 'd["configured"] and not d["logged_in"] and not d["setup_allowed"]' | has True || fail "connexion : état : $(curl -s 127.0.0.1:18092/api/login)"
[ "$(curl -s -o "$W/mnt/r.json" -w '%{http_code}' -X POST 127.0.0.1:18092/api/login/setup -H 'content-type: application/json' -d '{"password":"un autre mot de passe"}')" = 409 ] || fail "connexion : second mot de passe créé : $(cat "$W/mnt/r.json")"
[ "$(curl -s -o "$W/mnt/r.json" -w '%{http_code}' -X POST 127.0.0.1:18092/api/login -H 'content-type: application/json' -d '{"password":"pas le bon mot de passe"}')" = 403 ] || fail "connexion : mauvais mot de passe accepté : $(cat "$W/mnt/r.json")"
curl -s -c "$W/mnt/jar" -o "$W/mnt/r.json" -X POST 127.0.0.1:18092/api/login -H 'content-type: application/json' -d "{\"password\":\"$ST_PW\"}"
json 'd["logged_in"]' < "$W/mnt/r.json" | has True || fail "connexion : $(cat "$W/mnt/r.json")"
grep -qi httponly "$W/mnt/jar" || fail "connexion : cookie de session sans HttpOnly"
MN_A=(-b "$W/mnt/jar")
[ "$(mn system/power '{"action":"reboot"}')" = 409 ] && json 'd["code"]' < "$W/mnt/r.json" | has -x power_unavailable || fail "connexion : session refusée : $(cat "$W/mnt/r.json")"
[ "$(mn logout '')" = 200 ] || fail "connexion : déconnexion : $(cat "$W/mnt/r.json")"
[ "$(mn system/power '{"action":"reboot"}')" = 401 ] || fail "connexion : session encore valable après « Se déconnecter » : $(cat "$W/mnt/r.json")"
MN_A=()
grep -qF "$ST_PW" "$W/mnt/station.log" && fail "connexion : mot de passe dans le journal"
kill "$MN_ST" "$MN_SIM" 2>/dev/null || true; wait "$MN_ST" "$MN_SIM" 2>/dev/null || true
ok "maintenance du récepteur : connexion exigée (401 sans mot de passe, sans connexion ou avec un mauvais), entrée en pause (port libéré pour la doublure), jeton propre à la maintenance, autre port refusé, aperçu VALGET, envoi confirmé et vérifié (RAWX), moyenne NAV-PVT, fichier de firmware inconnu refusé, firmware sans confirmation refusé, fermeture, jeton périmé, lecture reprise (nouvelle connexion) ; page Système : informations, journal sans mot de passe ni jeton, redémarrage gardé par la connexion, machine refusée sans service système ; connexion : mot de passe faux refusé, session par cookie HttpOnly suffisante, fermée par « Se déconnecter », second mot de passe refusé, mot de passe jamais journalisé"

echo "== page Réglages (lot S1) : caster ajouté depuis la station en service, connexion, commentaires gardés, secret en 0600, relance"
mkdir -p "$W/regl"
cat > "$W/regl/station.toml" <<'EOF2'
# Station d'essai des réglages
[station]
name = "Réglages"
[api]
listen = "127.0.0.1:18087"
[[pipeline]]
id = "base"
[pipeline.station]
station_id = 5 # identifiant RTCM
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:18089"
EOF2
# Entrée sur un port sans serveur (18089) : la station attend, c'est voulu ; surtout pas la
# doublure u-blox 18085, qui compte ses connexions.
( set +e; n=0; while true; do "$B/rtkc-station" --config "$W/regl/station.toml" >> "$W/regl/station.log" 2>&1; rc=$?; echo "sortie $rc" >> "$W/regl/exits.log"; n=$((n+1)); [ "$rc" -eq 76 ] && [ "$n" -lt 6 ] || break; sleep 1; done ) & RG_PID=$!
PIDS+=($RG_PID)
for _ in $(seq 1 50); do curl -fsS -o "$W/regl/s.json" 127.0.0.1:18087/api/settings 2>/dev/null && break; sleep 0.2; done
[ -s "$W/regl/s.json" ] || fail "réglages : station injoignable : $(tail -n 5 "$W/regl/station.log")"
json 'd["edition"] == "station" and d["max_outputs"] == 3 and len(d["pipelines"]) == 1 and d["pipelines"][0]["outputs"] == [] and "ports" in d' < "$W/regl/s.json" | has True || fail "réglages : vue : $(cat "$W/regl/s.json")"
grep -q "secrets/" "$W/regl/s.json" && fail "réglages : un chemin de secret est exposé"
RG_A=()
rg() { curl -s -o "$W/regl/r.json" -w '%{http_code}' -X POST 127.0.0.1:18087/api/settings/apply -H 'content-type: application/json' "${RG_A[@]}" -d "$1"; }
RG_SET='"change":{"op":"caster_set","pipeline":"base","host":"caster.example.org","port":2101,"mountpoint":"ESSAI","version":2,"user":"ESSAI","password":"mdp-tres-secret","name":"essai","tls":false}'
[ "$(rg "{$RG_SET}")" = 401 ] || fail "réglages : changement accepté sans mot de passe choisi : $(cat "$W/regl/r.json")"
st_setup 127.0.0.1:18087 "$W/regl"
[ "$(rg "{$RG_SET}")" = 401 ] || fail "réglages : changement accepté sans connexion : $(cat "$W/regl/r.json")"
RG_A=("${ST_BAD[@]}")
[ "$(rg "{$RG_SET}")" = 401 ] || fail "réglages : mauvais mot de passe accepté : $(cat "$W/regl/r.json")"
RG_A=("${ST_AUTH[@]}")
[ "$(rg '{"change":{"op":"receiver_remove","id":"base"}}')" = 422 ] || fail "réglages : retrait de la dernière chaîne accepté : $(cat "$W/regl/r.json")"
json 'd["code"] == "settings_refused" and "dernière chaîne" in d["error"]' < "$W/regl/r.json" | has True || fail "réglages : refus attendu : $(cat "$W/regl/r.json")"
grep -q "sortie" "$W/regl/exits.log" 2>/dev/null && fail "réglages : la station a redémarré sur un refus"
[ "$(rg "{$RG_SET}")" = 202 ] || fail "réglages : ajout du caster : $(cat "$W/regl/r.json")"
json 'd["applied"] and d["backup"].startswith("station.toml.avant-reglage-") and "caster.example.org:2101/ESSAI" in d["what"]' < "$W/regl/r.json" | has True || fail "réglages : réponse : $(cat "$W/regl/r.json")"
grep -q "mdp-tres-secret" "$W/regl/r.json" "$W/regl/station.toml" "$W/regl/station.log" "$W/regl/reglages.jsonl" && fail "réglages : le mot de passe apparaît en clair"
grep -q "# identifiant RTCM" "$W/regl/station.toml" || fail "réglages : commentaire perdu dans station.toml"
grep -q 'password_file = "secrets/caster-base-caster_example_org-essai"' "$W/regl/station.toml" || fail "réglages : password_file absent : $(cat "$W/regl/station.toml")"
[ "$(cat "$W/regl/secrets/caster-base-caster_example_org-essai")" = "mdp-tres-secret" ] || fail "réglages : secret mal écrit"
[ "$(stat -c %a "$W/regl/secrets/caster-base-caster_example_org-essai")" = 600 ] || fail "réglages : secret pas en 0600"
ls "$W/regl"/station.toml.avant-reglage-* >/dev/null 2>&1 || fail "réglages : copie d'avant absente"
for _ in $(seq 1 20); do sleep 1; grep -q "sortie 76" "$W/regl/exits.log" 2>/dev/null && break; done
grep -q "sortie 76" "$W/regl/exits.log" || fail "réglages : pas de relance (code 76) : $(cat "$W/regl/exits.log" 2>/dev/null)"
for _ in $(seq 1 50); do sleep 0.3; curl -fsS -o "$W/regl/s2.json" 127.0.0.1:18087/api/settings 2>/dev/null && json 'len(d["pipelines"][0]["outputs"])' < "$W/regl/s2.json" | has -x 1 && break; done
json '(lambda o: o["host"] == "caster.example.org" and o["mountpoint"] == "ESSAI" and o["has_password"] and o["name"] == "essai" and "password" not in str(o).replace("has_password", "") and len(d["journal"]) == 1)(d["pipelines"][0]["outputs"][0])' < "$W/regl/s2.json" | has True || fail "réglages après relance : $(cat "$W/regl/s2.json")"
# Suspendre la sortie : gardée dans station.toml (enabled = false), état « disabled » après relance.
[ "$(rg '{"change":{"op":"output_enable","pipeline":"base","index":0,"enabled":false}}')" = 202 ] || fail "réglages : suspension : $(cat "$W/regl/r.json")"
grep -q "enabled = false" "$W/regl/station.toml" || fail "réglages : enabled = false absent"
for _ in $(seq 1 40); do sleep 0.5; curl -fsS -o "$W/regl/s3.json" 127.0.0.1:18087/api/status 2>/dev/null && json 'd["pipelines"][0]["outputs"][0]["state"]' < "$W/regl/s3.json" | has -x disabled && break; done
json 'd["pipelines"][0]["outputs"][0]["state"]' < "$W/regl/s3.json" | has -x disabled || fail "réglages : sortie pas suspendue après relance : $(cut -c1-400 "$W/regl/s3.json")"
curl -fsS 127.0.0.1:18087/ | has 'id="settings"' || fail "réglages : section absente de la page"
curl -fsS 127.0.0.1:18087/ui/settings.js | has "api/settings/apply" || fail "réglages : script absent"
# L'enfant d'abord (la boucle le relancerait sinon, et il serait orphelin après le kill du sous-shell).
pkill -P "$RG_PID" 2>/dev/null || true; kill "$RG_PID" 2>/dev/null || true; wait "$RG_PID" 2>/dev/null || true
ok "page Réglages : vue sans secret, connexion exigée (401 sans mot de passe, sans connexion ou avec un mauvais), dernière chaîne gardée (422, sans relance), caster ajouté (202) avec commentaires gardés, secret en 0600 hors du fichier, copie d'avant, relance 76, journal, sortie suspendue (enabled = false, état disabled)"

echo "== agents internes : alertes envoyées, chien de garde, connexion, copies, agents (caster qui refuse)"
mkdir -p "$W/aud/secrets"
cat > "$W/aud/doublures.py" <<'EOF2'
# Doublures : ntfy et webhook (18112, tout est noté), caster qui refuse la source (18113, 401),
# socket de notification systemd (datagrammes notés).
import http.server, json, os, socket, sys, threading
out = sys.argv[1]
class Recv(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get("content-length") or 0)
        body = self.rfile.read(n).decode("utf-8", "replace")
        with open(os.path.join(out, "recus.jsonl"), "a") as f:
            f.write(json.dumps({"path": self.path, "headers": {k.lower(): v for k, v in self.headers.items()}, "body": body}, ensure_ascii=False) + "\n")
        self.send_response(200); self.send_header("content-length", "2"); self.end_headers(); self.wfile.write(b"ok")
    def log_message(self, *a): pass
class Refuse(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def refuse(self):
        self.send_response(401); self.send_header("www-authenticate", 'Basic realm="essai"')
        self.send_header("content-length", "0"); self.send_header("connection", "close"); self.end_headers()
    do_POST = do_GET = refuse
    def log_message(self, *a): pass
def notify_sock():
    p = os.path.join(out, "notify.sock")
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); s.bind(p)
    while True:
        d = s.recv(4096).decode("utf-8", "replace")
        with open(os.path.join(out, "notify.log"), "a") as f:
            f.write(d + "\n")
threading.Thread(target=notify_sock, daemon=True).start()
threading.Thread(target=http.server.ThreadingHTTPServer(("127.0.0.1", 18113), Refuse).serve_forever, daemon=True).start()
http.server.ThreadingHTTPServer(("127.0.0.1", 18112), Recv).serve_forever()
EOF2
python3 "$W/aud/doublures.py" "$W/aud" > "$W/aud/doublures.log" 2>&1 & AUD_DB=$!; PIDS+=($AUD_DB)
printf 'mot-de-passe-refuse' > "$W/aud/secrets/refus"; chmod 600 "$W/aud/secrets/refus"
printf 'communaute-e2e\n' > "$W/aud/secrets/snmp-community"; chmod 600 "$W/aud/secrets/snmp-community"
cat > "$W/aud/station.toml" <<EOF2
[station]
name = "Audit"
[api]
listen = "127.0.0.1:18111"
[snmp]
listen = "127.0.0.1:18116"
community_file = "secrets/snmp-community"
[notify]
ntfy = "http://127.0.0.1:18112/sujet"
webhook = "http://127.0.0.1:18112/hook"
min_level = "warning"
quiet_s = 0
[[pipeline]]
id = "base"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM1"
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = 18113
mountpoint = "REFUS"
version = 2
user = "REFUS"
password_file = "secrets/refus"
drop_types = [1230]
EOF2
for _ in $(seq 1 30); do [ -S "$W/aud/notify.sock" ] && break; sleep 0.2; done
[ -S "$W/aud/notify.sock" ] || fail "audit : doublures absentes : $(cat "$W/aud/doublures.log")"
# Envoi RINEX vers un dépôt avec identifiants : refusé à la vérification.
sed 's/^drop_types = \[1230\]$/drop_types = [1230]\n[[pipeline.output]]\nkind = "rinex"\ndir = "rinex"\npush = ":sftp,pass=secret:dir"/' "$W/aud/station.toml" > "$W/aud/mauvais.toml"
"$B/rtkc-station" --config "$W/aud/mauvais.toml" --check > "$W/aud/mauvais.txt" 2>&1 && fail "audit : envoi RINEX avec identifiants accepté"
grep -q "rclone.conf" "$W/aud/mauvais.txt" || fail "audit : refus de l'envoi : $(tail -n 3 "$W/aud/mauvais.txt")"
( set +e; n=0; while true; do NOTIFY_SOCKET="$W/aud/notify.sock" STATION_AGENTS_STEP_S=2 "$B/rtkc-station" --config "$W/aud/station.toml" >> "$W/aud/station.log" 2>&1; rc=$?; echo "sortie $rc" >> "$W/aud/exits.log"; n=$((n+1)); [ "$rc" -eq 76 ] && [ "$n" -lt 8 ] || break; sleep 1; done ) & AUD_PID=$!
PIDS+=($AUD_PID)
# Agents : le caster refuse les identifiants ; diagnostic levé, envoyé à ntfy et au webhook.
for _ in $(seq 1 60); do
  sleep 1
  curl -fsS 127.0.0.1:18111/api/agents > "$W/aud/agents.json" 2>/dev/null || continue
  json 'any(x["class"] == "flux.caster_auth" for x in d["diagnoses"])' < "$W/aud/agents.json" | has True && grep -q "mot de passe refusé" "$W/aud/recus.jsonl" 2>/dev/null && break
done
json 'd["running"] and d["external_ai"] is False and len(d["agents"]) == 6 and [a["id"] for a in d["agents"]][-1] == "coordinateur"' < "$W/aud/agents.json" | has True || fail "agents : rapport : $(cut -c1-600 "$W/aud/agents.json")"
json '(lambda x: x["level"] == "critical" and x["confidence"] > 0.9 and x["actions"] and x["agents"] == ["flux"] and x["family"] == "flux.caster_refused")([x for x in d["diagnoses"] if x["class"] == "flux.caster_auth"][0])' < "$W/aud/agents.json" | has True || fail "agents : diagnostic du caster : $(cut -c1-800 "$W/aud/agents.json")"
python3 - "$W/aud/recus.jsonl" <<'EOF2' || fail "alertes envoyées : $(cut -c1-800 "$W/aud/recus.jsonl" 2>/dev/null)"
import json, sys
r = [json.loads(l) for l in open(sys.argv[1])]
nt = [x for x in r if x["path"] == "/sujet"]
wh = [x for x in r if x["path"] == "/hook"]
# L'alerte de la surveillance part (critique, priorité haute) ; le diagnostic des agents qui la
# redit n'est pas envoyé une seconde fois.
assert any("mot de passe refusé par le caster" in x["body"] and x["body"].startswith("[CRITIQUE]") and x["headers"].get("priority") == "high" for x in nt), nt
h = [json.loads(x["body"]) for x in wh]
assert any(x["event"] == "raised" and x["key"] == "output:base:0" and x["station"] == "Audit" and x["level"] == "critical" for x in h), h
assert not any(x["key"] == "agents:flux.caster_auth@base" for x in h), "doublon envoyé"
assert not any("station démarrée" in x["body"] for x in nt), "information envoyée sous le niveau minimal"
assert not any("mot-de-passe-refuse" in x["body"] for x in r)
EOF2
# SNMP (lecture seule, v2c) : état de surveillance pour Zabbix/Nagios ; mauvaise communauté sans réponse.
python3 - <<'EOF2' || fail "SNMP : $(grep -i snmp "$W/aud/station.log" | tail -3)"
import socket
def ln(n):
    if n < 128: return bytes([n])
    b = n.to_bytes((n.bit_length() + 7) // 8, "big"); return bytes([0x80 | len(b)]) + b
def tlv(t, b): return bytes([t]) + ln(len(b)) + b
def integer(v): return tlv(2, v.to_bytes(max(1, (v.bit_length() + 8) // 8), "big", signed=True))
def oid(s):
    a = [int(x) for x in s.split(".")]; out = b""
    for v in [a[0] * 40 + a[1]] + a[2:]:
        enc = [v & 0x7f]; v >>= 7
        while v: enc.append(0x80 | (v & 0x7f)); v >>= 7
        out += bytes(reversed(enc))
    return tlv(6, out)
def req(comm, pdu, rid, a, b, oids):
    vbl = b"".join(tlv(0x30, oid(o) + b"\x05\x00") for o in oids)
    return tlv(0x30, integer(1) + tlv(4, comm) + tlv(pdu, integer(rid) + integer(a) + integer(b) + tlv(0x30, vbl)))
def parse(b):
    out = []
    while b:
        t, l, i = b[0], b[1], 2
        if l & 0x80: n = l & 0x7f; l = int.from_bytes(b[2:2 + n], "big"); i = 2 + n
        out.append((t, b[i:i + l])); b = b[i + l:]
    return out
def oid_str(b):
    arcs, v = [], 0
    for x in b:
        v = (v << 7) | (x & 0x7f)
        if not x & 0x80: arcs.append(v); v = 0
    return ".".join(map(str, [arcs[0] // 40, arcs[0] % 40] + arcs[1:]))
def ask(comm, pdu, a, b, oids, wait=2.0):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(wait)
    s.sendto(req(comm, pdu, 77, a, b, oids), ("127.0.0.1", 18116))
    try: d = s.recv(1500)
    except socket.timeout: return None
    msg = parse(parse(d)[0][1]); pdu_ = parse(msg[2][1])
    vbs = [parse(vb[1]) for vb in parse(pdu_[3][1])]
    return int.from_bytes(pdu_[1][1], "big"), {oid_str(v[0][1]): (v[1][0], v[1][1]) for v in vbs}
R = "1.3.6.1.4.1.8072.9999.9999.1"
r = None
for _ in range(20):
    r = ask(b"communaute-e2e", 0xA0, 0, 0, ["1.3.6.1.2.1.1.1.0", R + ".1.2.0", R + ".1.3.0"])
    if r: break
assert r, "aucune réponse"
st, v = r
assert st == 0 and v["1.3.6.1.2.1.1.1.0"][1].startswith(b"Station de RTK Community"), v
assert int.from_bytes(v[R + ".1.2.0"][1], "big") >= 1 and v[R + ".1.3.0"] == (2, b"\x02"), v
st, v = ask(b"communaute-e2e", 0xA5, 0, 50, [R])
assert st == 0 and v[R + ".2.1.1.1"][1] == b"base", v
assert any(val == b"output:base:0" for k, (t, val) in v.items() if k.startswith(R + ".3.1.1.")), v
assert ask(b"public", 0xA0, 0, 0, ["1.3.6.1.2.1.1.1.0"], wait=1.0) is None, "réponse à une mauvaise communauté"
EOF2
grep -q "mot-de-passe-refuse\|communaute-e2e" "$W/aud/station.log" && fail "SNMP : secret dans le journal"
grep -v '^community_file = "secrets/snmp-community"$' "$W/aud/station.toml" > "$W/aud/snmp-sans.toml"
"$B/rtkc-station" --config "$W/aud/snmp-sans.toml" --check > "$W/aud/snmp-sans.txt" 2>&1 && fail "SNMP : configuration sans communauté acceptée"
grep -q "communauté requise" "$W/aud/snmp-sans.txt" || fail "SNMP : refus : $(tail -n 2 "$W/aud/snmp-sans.txt")"
ok "SNMP (v2c, lecture seule) : système, alertes (pire niveau critique), tables des chaînes et des alertes par GETBULK, mauvaise communauté sans réponse, configuration sans communauté refusée"
[ "$(curl -s -o "$W/aud/t.json" -w '%{http_code}' -X POST 127.0.0.1:18111/api/notify/test -H 'content-type: application/json' -d '{}')" = 401 ] || fail "alertes : essai accepté sans mot de passe choisi : $(cat "$W/aud/t.json")"
st_setup 127.0.0.1:18111 "$W/aud"
head -c 14 "$W/aud/secrets/ui-password" | has -F 'pbkdf2-sha256$' || fail "connexion : mot de passe non haché"
[ "$(curl -s -o "$W/aud/t.json" -w '%{http_code}' "${ST_BAD[@]}" -X POST 127.0.0.1:18111/api/notify/test -H 'content-type: application/json' -d '{}')" = 401 ] || fail "alertes : essai accepté avec un mauvais mot de passe : $(cat "$W/aud/t.json")"
[ "$(curl -s -o "$W/aud/t.json" -w '%{http_code}' "${ST_AUTH[@]}" -X POST 127.0.0.1:18111/api/notify/test -H 'content-type: application/json' -d '{}')" = 202 ] || fail "alertes : essai : $(cat "$W/aud/t.json")"
for _ in $(seq 1 20); do sleep 0.5; grep -q "essai demandé depuis la page" "$W/aud/recus.jsonl" && break; done
grep -q "essai demandé depuis la page" "$W/aud/recus.jsonl" || fail "alertes : essai non reçu"
curl -fsS 127.0.0.1:18111/api/settings | json 'd["notify"]["sent"] >= 2 and d["notify"]["channels"]["ntfy"] == "http://127.0.0.1:18112/sujet" and d["notify"]["last_error"] is None' | has True || fail "alertes : état : $(curl -s 127.0.0.1:18111/api/settings | json 'd["notify"]')"
curl -fsS 127.0.0.1:18111/api/devices | json 'isinstance(d["devices"], list) and d["missing"] == [] and bool(d["by_id_dir"])' | has True || fail "périphériques USB : $(curl -s 127.0.0.1:18111/api/devices | head -c 300)"
curl -fsS 127.0.0.1:18111/api/settings | json '"missing" in d["devices"]' | has True || fail "périphériques USB absents de la vue des réglages"
# Chien de garde systemd : prêt, battements, état en une ligne.
grep -qx "READY=1" "$W/aud/notify.log" && grep -qx "WATCHDOG=1" "$W/aud/notify.log" && grep -q "^STATUS=1 chaîne(s)" "$W/aud/notify.log" || fail "chien de garde : $(sort "$W/aud/notify.log" | uniq -c | head)"
# Connexion (mot de passe unique, #136) : changement du mot de passe sans redémarrage (l'ancien ne
# vaut plus), lecture réservée aux connectés (ancien [api] user) : toute l'API gardée sauf /health,
# verrou après 10 échecs ; une fois connecté, aucun code redemandé geste par geste.
aud() { curl -s -o "$W/aud/r.json" -w '%{http_code}' -X POST 127.0.0.1:18111/api/settings/apply -H 'content-type: application/json' "${@:2}" -d "$1"; }
AUD_PW=(-u 'admin:un mot de passe sûr')
[ "$(aud '{"change":{"op":"ui_password_set","password":"un mot de passe sûr"}}')" = 401 ] || fail "connexion : mot de passe changé sans connexion : $(cat "$W/aud/r.json")"
# Ancien mot de passe exigé (#154) : sans lui, refus ; avec lui, accepté.
[ "$(aud '{"change":{"op":"ui_password_set","password":"un mot de passe sûr"}}' "${ST_AUTH[@]}")" = 403 ] || fail "connexion : changement accepté sans l'ancien mot de passe : $(cat "$W/aud/r.json")"
[ "$(aud '{"change":{"op":"ui_password_set","password":"un mot de passe sûr","current":"mot de passe e2e"}}' "${ST_AUTH[@]}")" = 200 ] || fail "connexion : changement du mot de passe : $(cat "$W/aud/r.json")"
grep -q "un mot de passe sûr" "$W/aud/station.toml" "$W/aud/station.log" "$W/aud/reglages.jsonl" "$W/aud/secrets/ui-password" 2>/dev/null && fail "connexion : mot de passe en clair"
head -c 14 "$W/aud/secrets/ui-password" | has -F 'pbkdf2-sha256$' || fail "connexion : nouveau mot de passe non haché"
[ "$(curl -s -o /dev/null -w '%{http_code}' "${ST_AUTH[@]}" -X POST 127.0.0.1:18111/api/notify/test -H 'content-type: application/json' -d '{}')" = 401 ] || fail "connexion : ancien mot de passe encore accepté"
[ "$(aud '{"change":{"op":"ui_read_protect","enabled":true}}' "${AUD_PW[@]}")" = 202 ] || fail "connexion : lecture réservée : $(cat "$W/aud/r.json")"
for _ in $(seq 1 60); do sleep 0.5; [ "$(curl -s -o /dev/null -w '%{http_code}' 127.0.0.1:18111/api/status)" = 401 ] && break; done
[ "$(curl -s -o "$W/aud/r.json" -w '%{http_code}' 127.0.0.1:18111/api/status)" = 401 ] && json 'd["code"]' < "$W/aud/r.json" | has -x login_required || fail "connexion : lecture sans mot de passe acceptée"
# /health reste ouvert (200, ou 503 tant que le caster refuse : jamais 401).
case "$(curl -s -o /dev/null -w '%{http_code}' 127.0.0.1:18111/health)" in 200|503) ;; *) fail "connexion : /health gardé (le lanceur A/B en a besoin)";; esac
[ "$(curl -s -o /dev/null -w '%{http_code}' "${AUD_PW[@]}" 127.0.0.1:18111/api/status)" = 200 ] || fail "connexion : bon mot de passe refusé"
[ "$(curl -s -o /dev/null -w '%{http_code}' "${AUD_PW[@]}" 127.0.0.1:18111/)" = 200 ] || fail "connexion : page refusée"
for _ in $(seq 1 10); do curl -s -o /dev/null 127.0.0.1:18111/api/login -X POST -H 'content-type: application/json' -d '{"password":"faux"}'; done
[ "$(curl -s -o /dev/null -w '%{http_code}' -X POST 127.0.0.1:18111/api/login -H 'content-type: application/json' -d '{"password":"autre-faux"}')" = 429 ] || fail "connexion : pas de verrou après 10 échecs"
[ "$(curl -s -o /dev/null -w '%{http_code}' "${AUD_PW[@]}" 127.0.0.1:18111/api/status)" = 200 ] || fail "connexion : identifiant déjà admis bloqué par le verrou"
# Une fois connecté, les changements passent sans code ; sans connexion 401 ; mise à jour du
# système : service système absent ici, refus propre (409).
[ "$(curl -s -o "$W/aud/t.json" -w '%{http_code}' "${AUD_PW[@]}" -X POST 127.0.0.1:18111/api/notify/test -H 'content-type: application/json' -d '{}')" = 202 ] || fail "connexion : essai refusé : $(cat "$W/aud/t.json")"
[ "$(curl -s -o /dev/null -w '%{http_code}' -X POST 127.0.0.1:18111/api/notify/test -H 'content-type: application/json' -d '{}')" = 401 ] || fail "connexion : action sans connexion acceptée"
curl -s "${AUD_PW[@]}" 127.0.0.1:18111/api/system/os | json 'd["available"] is False and d["progress"]["phase"] == "idle"' | has True || fail "système : état : $(curl -s "${AUD_PW[@]}" 127.0.0.1:18111/api/system/os | head -c 300)"
[ "$(curl -s -o "$W/aud/t.json" -w '%{http_code}' "${AUD_PW[@]}" -X POST 127.0.0.1:18111/api/system/os -H 'content-type: application/json' -d '{"action":"upgrade"}')" = 409 ] && grep -q "service système" "$W/aud/t.json" || fail "système : demande sans service : $(cat "$W/aud/t.json")"
ok "connexion : mot de passe haché, changé sans redémarrage (l'ancien refusé), lecture réservée (401 sauf /health), verrou après 10 échecs, action sans code une fois connecté, sans connexion 401 ; mise à jour du système refusée proprement sans service système"
# Copies : la copie d'avant la lecture réservée (la plus récente) est remise (configuration du
# moment copiée à son tour) ; le changement de mot de passe, lui, ne touche pas station.toml.
curl -fsS "${AUD_PW[@]}" 127.0.0.1:18111/api/settings > "$W/aud/s.json" || fail "copies : réglages illisibles"
AUD_COPY=$(json '[c["name"] for c in d["copies"]][0]' < "$W/aud/s.json")
case "$AUD_COPY" in station.toml.avant-reglage-*) ;; *) fail "copies : liste : $(json 'd["copies"]' < "$W/aud/s.json")";; esac
[ "$(aud '{"change":{"op":"config_restore","name":"../station.toml"}}' "${AUD_PW[@]}")" = 422 ] || fail "copies : chemin accepté : $(cat "$W/aud/r.json")"
[ "$(aud "{\"change\":{\"op\":\"config_restore\",\"name\":\"$AUD_COPY\"}}" "${AUD_PW[@]}")" = 202 ] || fail "copies : retour : $(cat "$W/aud/r.json")"
for _ in $(seq 1 60); do sleep 0.5; [ "$(curl -s -o /dev/null -w '%{http_code}' 127.0.0.1:18111/api/status)" = 200 ] && break; done
[ "$(curl -s -o /dev/null -w '%{http_code}' 127.0.0.1:18111/api/status)" = 200 ] || fail "copies : connexion toujours exigée pour lire après le retour à la copie"
[ "$(curl -s -o /dev/null -w '%{http_code}' -X POST 127.0.0.1:18111/api/notify/test -H 'content-type: application/json' -d '{}')" = 401 ] || fail "copies : changement accepté sans connexion après le retour à la copie"
grep -q '^user = "admin"' "$W/aud/station.toml" && fail "copies : station.toml non remis"
[ "$(ls "$W/aud"/station.toml.avant-reglage-* | wc -l)" -ge 2 ] || fail "copies : la configuration du moment n'a pas été copiée"
curl -fsS 127.0.0.1:18111/ | has 'id="agents"' && curl -fsS 127.0.0.1:18111/ui/agents.js | has "api/agents" || fail "agents : section ou script absents de la page"
curl -fsS 127.0.0.1:18111/ | has 'data-tab="reglages"' && curl -fsS 127.0.0.1:18111/ui/tabs.js | has 'role", "tablist"' || fail "onglets absents de la page"
pkill -P "$AUD_PID" 2>/dev/null || true; kill "$AUD_PID" "$AUD_DB" 2>/dev/null || true; wait "$AUD_PID" 2>/dev/null || true
ok "audit et agents : caster qui refuse diagnostiqué par les agents (critique, confiance > 0,9, geste conseillé), alerte envoyée à ntfy (priorité haute) et au webhook sans doublon des agents, information sous le seuil gardée, essai gardé par la connexion ; chien de garde systemd (READY, WATCHDOG, STATUS) ; connexion hachée exigée partout sauf /health, verrou après 10 échecs ; retour à une copie de station.toml ; envoi RINEX avec identifiants refusé ; page en onglets"

echo "== plusieurs récepteurs (6/11) : complément de constellations, secours par une autre chaîne, page unique, onglet Flux"
mkdir -p "$W/multi"
if [ -z "${STATION_C:-}" ]; then
  if [ "${E2E_SKIP_BUILD:-0}" = 1 ]; then
    STATION_C="$ROOT/target/station-c23/rtkc-station"
  else
    STATION_C="$("$ROOT/scripts/station-c23.sh")" || fail "construction de la Station C"
  fi
fi
python3 -I "$ROOT/scripts/essai-station-unique.py" "$STATION_C" || fail "contrats de la Station C"
# Récepteur A : GPS seul (Galileo retiré, sa 1077 clôt l'époque) ; récepteur B : le flux complet.
python3 - "$W/post/sim.rtcm" "$W/multi/a.rtcm" <<'PY' || fail "préparation du récepteur A"
import sys
def crc24q(b):
    crc = 0
    for x in b:
        crc ^= x << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000: crc ^= 0x1864CFB
    return crc & 0xFFFFFF
data = open(sys.argv[1], "rb").read(); out = bytearray(); i = 0
while i + 3 <= len(data):
    if data[i] != 0xD3: i += 1; continue
    n = ((data[i+1] & 3) << 8) | data[i+2]; f = data[i:i+6+n]; i += 6 + n
    t = (f[3] << 4) | (f[4] >> 4)
    if t in (1097, 1046): continue
    if t == 1077:
        body = bytearray(f[:-3]); body[9] &= ~0x02; c = crc24q(body)
        f = bytes(body) + bytes([(c >> 16) & 255, (c >> 8) & 255, c & 255])
    out += f
open(sys.argv[2], "wb").write(out)
PY
cat > "$W/multi/station.toml" <<EOF
[station]
name = "multi"
auto_receivers = false
[api]
listen = "127.0.0.1:18141"
[[pipeline]]
id = "a"
[pipeline.station]
station_id = 7
antenna_group = "toit"
[[pipeline.input]]
kind = "file"
path = "$W/multi/a.rtcm"
[pipeline.complete]
from = ["b"]
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:18142"
[[pipeline]]
id = "b"
[pipeline.station]
station_id = 9
antenna_group = "toit"
[[pipeline.input]]
kind = "file"
path = "$W/post/sim.rtcm"
[[pipeline]]
id = "s"
[pipeline.station]
station_id = 20
antenna_group = "toit"
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:18144"
[[pipeline.input]]
kind = "chain"
id = "b"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:18143"
EOF
STATION_BASE_DIR="$W/multi" "$STATION_C" --config "$W/multi/station.toml" > "$W/multi/station.log" 2>&1 & MU_PID=$!; PIDS+=($MU_PID)
sleep 14
python3 - <<'PY' > "$W/multi/flux.json" || fail "flux des récepteurs : $(cat "$W/multi/flux.json")"
import socket, time, json
def grab(port, secs=10):
    s = socket.create_connection(("127.0.0.1", port)); s.settimeout(1); b = b""; t = time.time()
    while time.time() - t < secs:
        try:
            d = s.recv(65536)
            if not d: break
            b += d
        except socket.timeout: pass
    return b
def msm(b):
    out = []; i = 0
    while i + 3 <= len(b):
        if b[i] != 0xD3: i += 1; continue
        n = ((b[i+1] & 3) << 8) | b[i+2]; p = b[i+3:i+3+n]; i += 6 + n
        if len(p) < 7: continue
        t = (p[0] << 4) | (p[1] >> 4)
        if 1071 <= t <= 1137: out.append((t, ((p[1] & 15) << 8) | p[2], (p[6] >> 1) & 1))
    return out
def epochs_ok(m):
    ep = []
    for x in m:
        ep.append(x)
        if x[2] == 0:
            if any(y[2] == 0 for y in ep[:-1]): return False
            ep = []
    return True
a, s = msm(grab(18142)), msm(grab(18143))
r = {"a_types": sorted({x[0] for x in a}), "a_ids": sorted({x[1] for x in a}), "a_ok": epochs_ok(a),
     "a_gal_mmb": sorted({x[2] for x in a if x[0] == 1097}),
     "s_types": sorted({x[0] for x in s}), "s_ids": sorted({x[1] for x in s}), "s_ok": epochs_ok(s)}
print(json.dumps(r))
assert r["a_types"] == [1077, 1097] and r["a_ids"] == [7] and r["a_ok"] and r["a_gal_mmb"] == [1], r
assert r["s_types"] == [1077, 1097] and r["s_ids"] == [21] and r["s_ok"], r
PY
curl -fsS 127.0.0.1:18141/api/status > "$W/multi/status.json" || fail "état"
python3 - "$W/multi/status.json" <<'PY' || fail "état des chaînes : $(head -c 600 "$W/multi/status.json")"
import json, sys
s = json.load(open(sys.argv[1])); p = {x["id"]: x for x in s["pipelines"]}
c = p["a"]["complete"]
assert c["from"] == ["b"] and c["missing"] == ["E"] and c["added"] > 5, c
assert p["s"]["active_input"] == 1 and p["s"]["inputs"][1]["state"] == "receiving", p["s"]["inputs"]
PY
# La racine, le titre, la page Flux, le chargement de son historique et l'état
# de mise à jour du programme unique sont contrôlés par verifier_pages dans
# essai-station-unique.py. Les données des trois chaînes restent vérifiées ici.
curl -fsS "127.0.0.1:18141/api/flux/history?minutes=10&points=50" | json "len(d['chains'])" | has -x 3 || fail "historique des flux"
curl -fsS 127.0.0.1:18141/api/settings | json "[p['complete'] for p in d['pipelines']] + [d['pipelines'][2]['secours']]" | has -F "[['b'], [], [], ['b']]" || fail "réglages : complément et secours"
curl -fsS 127.0.0.1:18141/api/update | json "d['edition'], d['pending']" | has -x "station None" || fail "état de mise à jour"
# Un petit corps atteint le contrôle de connexion. Pour le fichier entier, la
# Station C refuse la taille avant de lire les données et peut fermer pendant l'envoi.
head -c 1024 "$W/multi/a.rtcm" > "$W/multi/1k.rtcm" || fail "extrait RTCM"
[ "$(wc -c < "$W/multi/1k.rtcm")" -eq 1024 ] || fail "extrait RTCM incomplet"
verifier_refus_station() {
  local fichier=$1 attendu=$2 code retour=0
  code=$(curl -s -o "$W/multi/up.json" -w '%{http_code}' -X POST -H 'content-type: application/octet-stream' \
    "${ST_BAD[@]}" --data-binary @"$fichier" 127.0.0.1:18141/api/update/upload) || retour=$?
  [ "$retour" = 0 ] || [ "$retour" = 55 ] || fail "envoi du fichier interrompu (curl $retour)"
  [ "$code" = "$attendu" ] || fail "mise à jour sans connexion ($fichier) : HTTP $code, attendu $attendu"
  ok "mise à jour sans connexion, $(wc -c < "$fichier") octets, HTTP $code"
}
verifier_refus_station "$W/multi/1k.rtcm" 401
verifier_refus_station "$W/multi/a.rtcm" 413
kill "$MU_PID" 2>/dev/null; wait "$MU_PID" 2>/dev/null || true
# Le troisième récepteur complète la chaîne A au même titre que B.
sed -i 's/^from = \["b"\]$/from = ["b", "s"]/' "$W/multi/station.toml"
has -Fx 'from = ["b", "s"]' "$W/multi/station.toml" || fail "configuration à trois récepteurs absente"
"$STATION_C" --check --config "$W/multi/station.toml" > "$W/multi/check.txt" 2>&1 || fail "complément à trois : $(cat "$W/multi/check.txt")"
ok "Galileo pris chez B pour A (identifiant 7, MMB à 1, clôture de A en dernier), secours de S par B (identifiant 21), complément à trois, Flux, historique et mise à jour"

echo "== contrôle de position par la station (ligne de base RTK chaque seconde depuis une autre chaîne, sans hub)"
mkdir -p "$W/pil"
"$HB/gnss-sim" f9p 127.0.0.1:15153 t0=$T0 eph_every=10 lat=47.5 lon=1.5 h=110 rcv_seed=4 "truth=$W/pil/a.json" > "$W/pil/a.log" 2>&1 & PIDS+=($!)
# Référence b : un Septentrio (SBF) face au u-blox (UBX) de a : ligne de base mixte.
"$HB/gnss-sim" mosaic 127.0.0.1:15154 t0=$T0 eph_every=10 lat=47.52 lon=1.5 h=120 rcv_seed=5 "truth=$W/pil/b.json" > "$W/pil/b.log" 2>&1 & PIDS+=($!)
for _ in $(seq 1 20); do [ -s "$W/pil/a.json" ] && [ -s "$W/pil/b.json" ] && break; sleep 0.5; done
python3 - "$W/pil" <<'PY' || fail "configuration du contrôle de position"
import json, math, sys
d = sys.argv[1]
a = json.load(open(f"{d}/a.json"))["ecef"]; b = json.load(open(f"{d}/b.json"))["ecef"]
lon = math.atan2(a[1], a[0])
a2 = [a[0] - 0.03 * math.sin(lon), a[1] + 0.03 * math.cos(lon), a[2]]  # 3 cm à l'est
f = lambda p: ", ".join("%.4f" % x for x in p)
open(f"{d}/station.toml", "w").write(f"""[station]
name = "pilier"
auto_receivers = false
[api]
listen = "127.0.0.1:18147"
[[pipeline]]
id = "a"
[pipeline.station]
station_id = 3
ecef = [{f(a)}]
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:15153"
[pipeline.monitor]
reference = "b"
[[pipeline]]
id = "b"
[pipeline.station]
station_id = 4
ecef = [{f(b)}]
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:15154"
[[pipeline]]
id = "a2"
[pipeline.station]
station_id = 5
ecef = [{f(a2)}]
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:15153"
[pipeline.monitor]
reference = "b"
""")
PY
# Fenêtre de 90 s : la médiane de solutions cinématiques (σ hauteur de quelques cm par époque)
# reste sous 2,5 cm quelle que soit la géométrie ; jusqu'à 6 min pour converger et fixer.
STATION_PILIER_WINDOW_S=90 STATION_BASE_DIR="$W/pil" "$B/rtkc-station" --config "$W/pil/station.toml" > "$W/pil/station.log" 2>&1 & PI_PID=$!; PIDS+=($PI_PID)
for _ in $(seq 1 90); do
  sleep 4
  curl -fsS 127.0.0.1:18147/api/pilier > "$W/pil/pilier.json" 2>/dev/null || continue
  python3 -c "
import json,sys
c={x['id']:x for x in json.load(open('$W/pil/pilier.json'))['chains']}
a, a2 = c['a'], c['a2']; m = a['median_enu_m'] or [1, 1, 1]
ok = a['state'] == 'ok' and a['fixed_pct'] > 80 and abs(m[0]) < 0.01 and abs(m[1]) < 0.01 and abs(m[2]) < 0.025 and a2['state'] == 'drift'
sys.exit(0 if ok else 1)" && break
done
python3 - "$W/pil/pilier.json" <<'PY' || fail "contrôle de position : $(head -c 800 "$W/pil/pilier.json")"
import json, sys
c = {x["id"]: x for x in json.load(open(sys.argv[1]))["chains"]}
a, a2 = c["a"], c["a2"]
assert a["state"] == "ok" and a["fixed_pct"] > 80, a
m = a["median_enu_m"]; assert abs(m[0]) < 0.01 and abs(m[1]) < 0.01 and abs(m[2]) < 0.025, a
assert a2["state"] == "drift" and abs(a2["median_enu_m"][0] + 0.03) < 0.01, a2
PY
for _ in $(seq 1 10); do curl -fsS 127.0.0.1:18147/api/monitor | has -F '"pilier:a2"' && break; sleep 5; done
curl -fsS 127.0.0.1:18147/api/monitor | has -F '"pilier:a2"' || fail "alerte d'écart durable absente de la surveillance"
curl -fsS 127.0.0.1:18147/api/monitor | has -F '"pilier:a"' && fail "alerte sur la chaîne a, pourtant à sa place"
# État matériel publié par les récepteurs (UBX-MON-RF du u-blox, ReceiverStatus du Septentrio).
curl -fsS 127.0.0.1:18147/api/status > "$W/pil/status.json" || fail "état de la station du contrôle de position"
python3 - "$W/pil/status.json" <<'PY' || fail "état matériel des récepteurs : $(head -c 600 "$W/pil/status.json")"
import json, sys
p = {x["id"]: x for x in json.load(open(sys.argv[1]))["pipelines"]}
a = p["a"]["inputs"][p["a"]["active_input"]]["rx_health"]
b = p["b"]["inputs"][p["b"]["active_input"]]["rx_health"]
assert a["antenna"] == "ok" and a["jamming"] == 1 and a["temperature_c"] is None, a
assert b["antenna"] == "ok" and b["temperature_c"] == 42.0 and b["cpu_load_pct"] == 25 and not b["cpu_overload"], b
PY
curl -fsS 127.0.0.1:18147/api/monitor | has -F '"rx:' && fail "alerte matérielle sur des récepteurs en bon état"
kill "$PI_PID" 2>/dev/null; wait "$PI_PID" 2>/dev/null || true
ok "contrôle de position par la station : ligne de base mixte u-blox (UBX) / Septentrio (SBF) de 2,2 km fixée, a à sa place (moins de 1 cm en plan), a2 déclarée 3 cm trop à l'est : écart durable mesuré (−3 cm à l'est) et alerte de la surveillance ; état matériel publié par les deux récepteurs (antenne, température, charge), sans alerte"

echo "== firmware du récepteur sur ordre du hub (contrat 18) : dépôt, ordre signé, exécution hors chaîne, rapport"
up() { curl -s -o "$W/fw/up.json" -w '%{http_code}' -X POST "localhost:$PORT_H/api/v1/receivers/firmwares/upload" -H "authorization: Bearer $TOKEN" "$@"; }
code=$(up -H "X-Brand: septentrio" -H "X-Product: mosaic-X5" -H "X-Version: 9.9.9" -H "X-File-Name: mosaic-x5-9.9.9.suf" --data-binary "@$W/fw/mosaic-x5-9.9.9.suf")
[ "$code" = 200 ] || fail "dépôt Septentrio : $code $(cat "$W/fw/up.json")"
FW_S=$(json 'd["id"]' < "$W/fw/up.json")
json 'd["manifest"]["kind"] == "receiver_firmware" and len(d["sha256"]) == 64 and d["signature"].startswith("ed25519:")' < "$W/fw/up.json" | has True || fail "manifeste du dépôt"
code=$(up -H "X-Brand: unicore" -H "X-Product: UM982" -H "X-Version: R4.10Build20739" -H "X-File-Name: UM980_R4.10Build20739.pkg" --data-binary "@$W/fw/UM980_R4.10Build20739.pkg")
[ "$code" = 400 ] || fail "paquet UM980 déclaré UM982 accepté ($code)"
code=$(up -H "X-Brand: ublox" -H "X-Product: ZED-F9P" -H "X-Version: 1.32" -H "X-File-Name: f9p.bin" --data-binary "@$W/fw/UM980_R4.10Build20739.pkg")
[ "$code" = 400 ] || fail "firmware u-blox accepté ($code)"
code=$(up -H "X-Brand: unicore" -H "X-Version: R4.10Build20739" -H "X-File-Name: UM980_R4.10Build20739.pkg" --data-binary "@$W/fw/UM980_R4.10Build20739.pkg")
[ "$code" = 200 ] || fail "dépôt Unicore : $code $(cat "$W/fw/up.json")"
FW_U=$(json 'd["id"]' < "$W/fw/up.json"); json 'd["product"]' < "$W/fw/up.json" | has '^UM980$' || fail "produit lu dans l'en-tête du paquet"
api /receivers/firmwares | json 'len(d["firmwares"])' | has '^2$' || fail "liste des firmwares"
# Station Master sur SIM2, mises à jour du récepteur permises, récepteur = doublure Septentrio en TCP.
"$B/rtkc-station-master" --config "$W/fw/station.toml" --simulate-septentrio 127.0.0.1:18077 "$W/fw/mosaic-x5-9.9.9.suf" 4.14.10.1 9.9.9 > "$W/fw/rsim.log" 2>&1 & RCV_SIM=$!
mkdir -p "$W/rcv"
RT=$(api /bases/SIM2/station-tokens -H 'content-type: application/json' -d '{"scopes":["status:read","telemetry:write","receiver:update"],"expires_days":1}' | json 'd["token"]')
printf '%s' "$RT" > "$W/rcv/jeton"; chmod 600 "$W/rcv/jeton"; cp "$W/ca-recue.pem" "$W/rcv/hub-ca.pem"
# Clé de publication épinglée hors bande (exigée par la station pour un ordre firmware du hub).
RSK=$(curl -fsS "localhost:$PORT_H/api/v1/meta" | json 'd["update_signing_key"]')
cat > "$W/rcv/station.toml" <<EOF2
[station]
name = "Essai firmware"
[api]
listen = "127.0.0.1:18095"
[hub]
url = "https://127.0.0.1:$PORT_T"
ca_file = "hub-ca.pem"
token_file = "jeton"
update = false
receiver_updates = true
receiver_target = "tcp:127.0.0.1:18077"
update_signing_key = "$RSK"
[[pipeline]]
id = "base"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM2"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15095"
EOF2
( set +e; n=0; while true; do STATION_BASE_DIR="$W/rcv" "$ROOT/deploy/station/station-launcher.sh" "$B/rtkc-station-master" --config "$W/rcv/station.toml" >> "$W/rcv/station.log" 2>&1; rc=$?; echo "sortie $rc" >> "$W/rcv/exits.log"; n=$((n+1)); { [ "$rc" -eq 75 ] || [ "$rc" -eq 76 ] || [ "$rc" -eq 77 ]; } && [ "$n" -lt 6 ] || break; sleep 1; done ) & RCV_PID=$!
for _ in $(seq 1 30); do
  sleep 2
  curl -fsS 127.0.0.1:18095/api/status 2>/dev/null | json 'd["hub"]["state"] == "ok" and d["hub"]["receiver_update"]["state"] == "idle"' 2>/dev/null | has True && break
done
curl -fsS 127.0.0.1:18095/api/status | json 'd["hub"]["receiver_update"]["state"]' | has idle || fail "station d'essai : $(curl -s 127.0.0.1:18095/api/status | json 'd["hub"]["receiver_update"], d["hub"]["state"], d["hub"]["last_error"]' 2>/dev/null)"
R=$(api /receivers/updates -H 'content-type: application/json' -d "{\"firmware_id\":$FW_S,\"mountpoints\":[\"SIM2\"],\"window_min\":30}") || fail "ordre Septentrio"
RU1=$(echo "$R" | json 'd["ids"][0]')
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/receivers/updates" -H "authorization: Bearer $TOKEN" -H 'content-type: application/json' -d "{\"firmware_id\":$FW_U,\"mountpoints\":[\"SIM2\"]}")
[ "$code" = 409 ] || fail "second ordre simultané accepté ($code)"
code=$(curl -s -o /dev/null -w '%{http_code}' -X DELETE "localhost:$PORT_H/api/v1/receivers/firmwares/$FW_S" -H "authorization: Bearer $TOKEN")
[ "$code" = 409 ] || fail "firmware visé par un ordre en cours supprimé ($code)"
for _ in $(seq 1 60); do
  api "/receivers/updates?mountpoint=SIM2" | json 'd["updates"][0]["state"] in ("installed", "failed", "refused")' | has True && break
  sleep 3
done
api "/receivers/updates?mountpoint=SIM2" > "$W/rcv/orders.json"
python3 - "$W/rcv/orders.json" "$RU1" <<'EOF2' || fail "ordre Septentrio : $(cut -c1-400 "$W/rcv/orders.json") ; sorties $(cat "$W/rcv/exits.log" 2>/dev/null | tr '\n' ' ')"
import json, sys
u = json.load(open(sys.argv[1]))["updates"][0]
assert u["id"] == int(sys.argv[2]) and u["state"] == "installed", u
assert u["before_version"] == "4.14.10.1" and u["after_version"] == "9.9.9", u
assert u["stalled"] is False and u["served_at"], u
EOF2
grep -q "sortie 77" "$W/rcv/exits.log" || fail "la station ne s'est pas arrêtée avec le code 77"
for _ in $(seq 1 10); do curl -fsS 127.0.0.1:18095/api/status 2>/dev/null | json 'd["hub"]["receiver_update"]["state"]' 2>/dev/null | has installed && break; sleep 2; done
curl -fsS 127.0.0.1:18095/api/status | json 'd["hub"]["receiver_update"]["after_version"]' | has '^9.9.9$' || fail "état local après mise à jour"
grep -q '"order":"hub"' "$W/rcv/firmware.jsonl" 2>/dev/null || grep -q '"order": "hub"' "$W/rcv/firmware.jsonl" || fail "journal firmware.jsonl de la station"
grep -q "$RT" "$W/rcv/station.log" && fail "jeton de la station dans son journal"
# Paquet Unicore vers ce récepteur Septentrio : la station le refuse sans rien envoyer ; alerte au hub.
R=$(api /receivers/updates -H 'content-type: application/json' -d "{\"firmware_id\":$FW_U,\"mountpoints\":[\"SIM2\"],\"window_min\":30}") || fail "ordre Unicore"
for _ in $(seq 1 60); do
  api "/receivers/updates?mountpoint=SIM2" | json 'd["updates"][0]["state"] in ("installed", "failed", "refused")' | has True && break
  sleep 3
done
api "/receivers/updates?mountpoint=SIM2" | json 'd["updates"][0]["state"]' | has '^refused$' || fail "ordre Unicore sur Septentrio : $(api "/receivers/updates?mountpoint=SIM2" | json 'd["updates"][0]')"
api "/alerts?mountpoint=SIM2&limit=200" | json '[a["key"] for a in d]' | has "receiver:update:SIM2" || fail "alerte d'échec de mise à jour du récepteur absente"
# Ordre futur annulé avant exécution.
LATER=$(date -u -d '+2 hours' +%Y-%m-%dT%H:%M:%SZ)
R=$(api /receivers/updates -H 'content-type: application/json' -d "{\"firmware_id\":$FW_S,\"mountpoints\":[\"SIM2\"],\"not_before_utc\":\"$LATER\",\"window_min\":60}") || fail "ordre futur"
RU3=$(echo "$R" | json 'd["ids"][0]')
api "/receivers/updates/$RU3/cancel" -X POST | json 'd["cancelled"]' | has True || fail "annulation d'un ordre"
kill "$RCV_PID" 2>/dev/null || true
RCV_ST=$(ps -eo pid,args | grep -F -- "--config $W/rcv/station.toml" | grep -v grep | awk '{print $1}')
[ -n "$RCV_ST" ] && kill $RCV_ST 2>/dev/null || true
kill "$RCV_SIM" 2>/dev/null || true; wait "$RCV_SIM" 2>/dev/null || true
# Ordre « sans suite » (station arrêtée) : lu il y a 31 min, jamais commencé → stalled, alerte
# levée par le poller (minute), puis résolue à l'annulation.
R=$(api /receivers/updates -H 'content-type: application/json' -d "{\"firmware_id\":$FW_S,\"mountpoints\":[\"SIM2\"],\"window_min\":120}") || fail "ordre sans suite"
RU4=$(echo "$R" | json 'd["ids"][0]')
psql "$DATABASE_URL" -qtAc "UPDATE receiver_updates SET state = 'served', served_at = now() - interval '31 minutes', not_before = now() - interval '35 minutes' WHERE id = $RU4" >/dev/null
api "/receivers/updates?mountpoint=SIM2" | json 'd["updates"][0]["id"] == '"$RU4"' and d["updates"][0]["stalled"] is True' | has True || fail "ordre sans suite non signalé"
for _ in $(seq 1 45); do psql "$DATABASE_URL" -tAc "SELECT count(*) FROM alerts WHERE key = 'receiver:update-stalled:SIM2' AND resolved_at IS NULL" | has '^1$' && break; sleep 2; done
psql "$DATABASE_URL" -tAc "SELECT count(*) FROM alerts WHERE key = 'receiver:update-stalled:SIM2' AND resolved_at IS NULL" | has '^1$' || fail "alerte d'ordre sans suite absente"
api "/receivers/updates/$RU4/cancel" -X POST | json 'd["cancelled"]' | has True || fail "annulation de l'ordre sans suite"
for _ in $(seq 1 45); do psql "$DATABASE_URL" -tAc "SELECT count(*) FROM alerts WHERE key = 'receiver:update-stalled:SIM2' AND resolved_at IS NULL" | has '^0$' && break; sleep 2; done
psql "$DATABASE_URL" -tAc "SELECT count(*) FROM alerts WHERE key = 'receiver:update-stalled:SIM2' AND resolved_at IS NULL" | has '^0$' || fail "alerte d'ordre sans suite non résolue après annulation"
ok "firmware du récepteur sur ordre du hub : dépôts vérifiés (produit lu dans l'en-tête, u-blox refusé), ordre signé lu par la station, téléchargé, chaîne arrêtée (code 77), Septentrio 4.14.10.1 → 9.9.9 au redémarrage, rapporté « installed » ; paquet Unicore sur Septentrio refusé sans envoi (alerte) ; second ordre simultané et suppression refusés (409) ; ordre futur annulé ; ordre « sans suite » signalé (alerte levée puis résolue)"

# Base au flux sans 1230 (constat glonass_bias_missing avec réglage proposé) pour l'essai du
# bouton « Appliquer » des conseils plus bas : lancée tôt, le temps que le module ciel l'analyse.
PW_ADV=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"ADV1","lat":48.5,"lon":6.5,"identifier":"flux sans 1230 (conseils)"}' | json 'd["source_credentials"]["password"]')
for _ in $(seq 1 20); do grep -q '^STR;ADV1;' "$W/gen/sourcetable.dat" && break; sleep 1; done
for _ in 1 2 3; do
  sleep 3
  SIM_NO_1230=1 "$HB/gnss-sim" source 127.0.0.1 $PORT_C ADV1 "$PW_ADV" 48.5 6.5 300 >> "$W/adv1.log" 2>&1 & ADV_SIM=$!
  sleep 2; kill -0 "$ADV_SIM" 2>/dev/null && { PIDS+=($ADV_SIM); break; }
done
kill -0 "$ADV_SIM" 2>/dev/null || fail "source ADV1 : $(tail -n 3 "$W/adv1.log")"

# F9P en sortie brute (UBX), lu par une Station Master qui le convertit en
# RTCM 3 pour le caster (base UBX0) : lancé tôt, vérifié plus bas quand le hub l'a analysé.
PW_UBX=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"UBX0","lat":47.5,"lon":1.5,"identifier":"F9P en sortie brute (doublure)"}' | json 'd["source_credentials"]["password"]')
mkdir -p "$W/ubx"; printf '%s' "$PW_UBX" > "$W/ubx/caster"; chmod 600 "$W/ubx/caster"
"$HB/gnss-sim" f9p 127.0.0.1:15120 t0=$T0 eph_every=10 "truth=$W/ubx/truth.json" > "$W/ubx/f9p.log" 2>&1 & PIDS+=($!)
for _ in $(seq 1 20); do [ -s "$W/ubx/truth.json" ] && break; sleep 0.5; done
python3 - "$W/ubx/truth.json" "$W/ubx/station.toml" "$PORT_C" <<'EOF2' || fail "configuration de la station UBX0"
import json, sys
e = json.load(open(sys.argv[1]))["ecef"]
open(sys.argv[2], "w").write(f"""[station]
name = "Essai F9P en UBX"
[api]
listen = "127.0.0.1:18103"
[[pipeline]]
id = "base"
[pipeline.station]
station_id = 21
ecef = [{e[0]:.4f}, {e[1]:.4f}, {e[2]:.4f}]
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:15120"
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {sys.argv[3]}
mountpoint = "UBX0"
user = "UBX0"
password_file = "caster"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15122"
[[pipeline.output]]
kind = "rinex"
dir = "rinex"
version = "4.02"
marker = "UBX000FRA"
[[pipeline.output]]
kind = "ntrip_caster"
listen = "127.0.0.1:15125"
mountpoint = "LOCAL"
[[pipeline.output]]
kind = "rinex"
dir = "rinex-crx"
version = "3.05"
marker = "UBX000FRA"
hatanaka = true
""")
EOF2
for _ in $(seq 1 20); do grep -q '^STR;UBX0;' "$W/gen/sourcetable.dat" && break; sleep 1; done
"$B/rtkc-station-master" --config "$W/ubx/station.toml" > "$W/ubx/station.log" 2>&1 & PIDS+=($!)

# Septentrio mosaic en sortie SBF, lu par une Station qui le convertit en
# RTCM 3 (base SBF0) : lancé tôt, vérifié avec UBX0.
PW_SBF=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SBF0","lat":47.5,"lon":1.5,"identifier":"mosaic en sortie SBF (doublure)"}' | json 'd["source_credentials"]["password"]')
mkdir -p "$W/sbf"; printf '%s' "$PW_SBF" > "$W/sbf/caster"; chmod 600 "$W/sbf/caster"
"$HB/gnss-sim" mosaic 127.0.0.1:15123 t0=$T0 eph_every=10 rcv_seed=9 "truth=$W/sbf/truth.json" > "$W/sbf/mosaic.log" 2>&1 & PIDS+=($!)
for _ in $(seq 1 20); do [ -s "$W/sbf/truth.json" ] && break; sleep 0.5; done
python3 - "$W/sbf/truth.json" "$W/sbf/station.toml" "$PORT_C" <<'EOF2' || fail "configuration de la station SBF0"
import json, sys
e = json.load(open(sys.argv[1]))["ecef"]
open(sys.argv[2], "w").write(f"""[station]
name = "Essai mosaic en SBF"
[api]
listen = "127.0.0.1:18104"
[[pipeline]]
id = "base"
[pipeline.station]
station_id = 22
ecef = [{e[0]:.4f}, {e[1]:.4f}, {e[2]:.4f}]
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:15123"
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {sys.argv[3]}
mountpoint = "SBF0"
user = "SBF0"
password_file = "caster"
""")
EOF2
for _ in $(seq 1 20); do grep -q '^STR;SBF0;' "$W/gen/sourcetable.dat" && break; sleep 1; done
"$B/rtkc-station" --config "$W/sbf/station.toml" > "$W/sbf/station.log" 2>&1 & PIDS+=($!)

echo "== double authentification des comptes (jalon 9) : activation, connexion, actions sensibles, codes de secours"
# Second administrateur (l'administrateur de l'essai reste sans double authentification).
A2PW="e2e-admin2-$(date +%s)"
api /users -H 'content-type: application/json' -d "{\"username\":\"admin2\",\"role\":\"admin\",\"password\":\"$A2PW\"}" >/dev/null || fail "création d'admin2"
login2() { curl -s -o "$W/login2.json" -w '%{http_code}' "localhost:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' -d "$1"; }
[ "$(login2 "{\"username\":\"admin2\",\"password\":\"$A2PW\"}")" = 200 ] || fail "connexion d'admin2"
T2=$(json 'd["token"]' < "$W/login2.json")
api2() { curl -s -o "$W/api2.json" -w '%{http_code}' "localhost:$PORT_H/api/v1$1" -H "authorization: Bearer $T2" "${@:2}"; }
totp() { python3 - "$1" "$2" <<'EOF2'
import base64, hmac, hashlib, struct, sys, time
s = base64.b32decode(sys.argv[1] + "=" * (-len(sys.argv[1]) % 8)); t = int(time.time()) // 30 + int(sys.argv[2])
h = hmac.new(s, struct.pack(">Q", t), hashlib.sha1).digest(); o = h[-1] & 15
print("%06d" % ((struct.unpack(">I", h[o:o + 4])[0] & 0x7fffffff) % 1000000))
EOF2
}
[ "$(api2 /auth/totp/setup -H 'content-type: application/json' -d '{"password":"faux"}')" = 400 ] || fail "activation sans le bon mot de passe acceptée"
[ "$(api2 /auth/totp/setup -H 'content-type: application/json' -d "{\"password\":\"$A2PW\"}")" = 200 ] || fail "activation : $(cat "$W/api2.json")"
SEC=$(json 'd["secret"]' < "$W/api2.json")
json 'd["otpauth_uri"].startswith("otpauth://totp/Hub%20de%20RTK%20Community:admin2") and "<svg" in d["qr_svg"]' < "$W/api2.json" | has True || fail "adresse otpauth ou QR code"
psql "$DATABASE_URL" -tAc "SELECT totp_pending LIKE 'v1:%' AND totp_pending NOT LIKE '%$SEC%' FROM users WHERE username = 'admin2'" | has '^t$' || fail "secret TOTP non chiffré en base"
[ "$(api2 /auth/totp/enable -H 'content-type: application/json' -d '{"code":"000000"}')" = 400 ] || fail "activation avec un code faux"
C0=$(totp "$SEC" 0)
[ "$(api2 /auth/totp/enable -H 'content-type: application/json' -d "{\"code\":\"$C0\"}")" = 200 ] || fail "activation : $(cat "$W/api2.json")"
RC1=$(json 'd["recovery_codes"][0]' < "$W/api2.json"); json 'len(d["recovery_codes"])' < "$W/api2.json" | has '^10$' || fail "codes de secours"
# Connexion : le mot de passe seul ne suffit plus ; le code déjà utilisé non plus (rejeu).
[ "$(login2 "{\"username\":\"admin2\",\"password\":\"$A2PW\"}")" = 401 ] && json 'd["code"]' < "$W/login2.json" | has '^totp_required$' || fail "connexion sans code acceptée"
[ "$(login2 "{\"username\":\"admin2\",\"password\":\"$A2PW\",\"totp\":\"$C0\"}")" = 401 ] || fail "code rejoué accepté à la connexion"
C1=$(totp "$SEC" 1)
[ "$(login2 "{\"username\":\"admin2\",\"password\":\"$A2PW\",\"totp\":\"$C1\"}")" = 200 ] || fail "connexion avec code : $(cat "$W/login2.json")"
T2=$(json 'd["token"]' < "$W/login2.json")
# Action sensible : plus de code redemandé geste par geste ; la session suffit,
# même longtemps après la connexion.
[ "$(api2 /bases/SIM2/station-tokens -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":1}')" = 200 ] || fail "jeton de station juste après connexion : $(cat "$W/api2.json")"
psql "$DATABASE_URL" -qtAc "UPDATE users SET mfa_until = now() - interval '1 second' WHERE username = 'admin2'" >/dev/null
[ "$(api2 /bases/SIM2/station-tokens -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":1}')" = 200 ] || fail "code redemandé pour une action sensible : $(cat "$W/api2.json")"
# Code de secours : accepté à la connexion (téléphone perdu), une seule fois. Il était essayé en
# confirmation d'action sensible avant #136 ; le journal de la double authentification le compte.
[ "$(login2 "{\"username\":\"admin2\",\"password\":\"$A2PW\",\"totp\":\"$RC1\"}")" = 200 ] || fail "connexion par code de secours : $(cat "$W/login2.json")"
[ "$(login2 "{\"username\":\"admin2\",\"password\":\"$A2PW\",\"totp\":\"$RC1\"}")" = 401 ] || fail "code de secours réutilisé"
[ "$(api2 /auth/totp)" = 200 ] && json 'd["enabled"] and d["recovery_left"] == 9' < "$W/api2.json" | has True || fail "état de la double authentification : $(cat "$W/api2.json")"
# Lecture ordinaire jamais concernée ; l'administrateur sans double authentification non plus (règle facultative).
[ "$(api2 /bases)" = 200 ] || fail "lecture bloquée par la double authentification"
api /bases/SIM2/station-tokens -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":1}' >/dev/null || fail "administrateur sans 2FA bloqué en règle facultative"
# Retrait par un administrateur, puis dernier recours sur la machine (hubctl).
A2ID=$(psql "$DATABASE_URL" -tAc "SELECT id FROM users WHERE username = 'admin2'")
api "/users/$A2ID/totp/reset" -X POST | json 'd["enabled"]' | has False || fail "retrait de la double authentification par un administrateur"
[ "$(login2 "{\"username\":\"admin2\",\"password\":\"$A2PW\"}")" = 200 ] || fail "connexion après retrait"
psql "$DATABASE_URL" -tAc "SELECT count(*) FROM moderation_log WHERE action IN ('totp_enabled', 'totp_recovery_used', 'totp_reset_by_admin')" | has '^3$' || fail "journal de la double authentification"
"$HB/hubctl" user totp-off admin2 > "$W/hubctl-totp.log" 2>&1 || fail "hubctl user totp-off : $(cat "$W/hubctl-totp.log")"
ok "double authentification : secret chiffré en base, QR code, activation par un premier code, connexion refusée sans code et sur rejeu, actions sensibles sans code redemandé (#136), code de secours accepté une fois à la connexion, lectures libres, retrait par un administrateur et par hubctl, journal"

echo "== connexion de la Station Master (#136, remplace le code d'action et la double authentification du jalon 9) : anciens réglages sans effet, session gardée au redémarrage, mot de passe oublié"
# Station sans hub : le garde passe → 409 no_hub ; sans connexion → 401. Une station mise à jour
# garde ses anciens fichiers (secrets/action-code, secrets/action-totp) et ses anciennes clés
# ([api] local_without_code, admin_without_code) : rien de tout cela n'ouvre plus les écritures.
mkdir -p "$W/stotp/secrets"; chmod 700 "$W/stotp/secrets"
cat > "$W/stotp/station.toml" <<EOF2
[station]
name = "Essai connexion"
[api]
listen = "127.0.0.1:18099"
local_without_code = true
admin_without_code = true
[[pipeline]]
id = "base"
[pipeline.station]
station_id = 9
ecef = [4201000.0, 177000.0, 4779000.0]
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM1"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15099"
EOF2
printf 'ABCDE-FGHJK\n' > "$W/stotp/secrets/action-code"; printf 'JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP\n' > "$W/stotp/secrets/action-totp"
chmod 600 "$W/stotp/secrets/action-code" "$W/stotp/secrets/action-totp"
"$B/rtkc-station-master" --config "$W/stotp/station.toml" --enable-action-totp --yes > "$W/stotp/enable.txt" 2>&1 && fail "option retirée --enable-action-totp encore acceptée"
"$B/rtkc-station-master" --config "$W/stotp/station.toml" --check > "$W/stotp/check.txt" 2>&1 || fail "anciennes clés [api] refusées : $(tail -n 3 "$W/stotp/check.txt")"
stotp_start() { "$B/rtkc-station-master" --config "$W/stotp/station.toml" >> "$W/stotp/station.log" 2>&1 & STOTP_PID=$!
  for _ in $(seq 1 20); do sleep 1; curl -fsS 127.0.0.1:18099/api/status > "$W/stotp/status.json" 2>/dev/null && return 0; done
  fail "station d'essai de connexion injoignable : $(tail -n 5 "$W/stotp/station.log")"; }
stotp_stop() { kill "$STOTP_PID" 2>/dev/null; wait "$STOTP_PID" 2>/dev/null || true; }
stotp_start
sapply() { curl -s -o "$W/stotp/r.json" -w '%{http_code}' -X POST 127.0.0.1:18099/api/correction/apply -H 'content-type: application/json' "$@" -d '{"pipeline":"base","delta_enu_m":[0.01,0,0]}'; }
[ "$(sapply)" = 401 ] && json 'd["code"]' < "$W/stotp/r.json" | has -x login_setup_required || fail "écriture sans mot de passe malgré local_without_code : $(cat "$W/stotp/r.json")"
[ "$(sapply -u 'admin:ABCDE-FGHJK')" = 401 ] || fail "ancien code d'action accepté comme mot de passe : $(cat "$W/stotp/r.json")"
grep -q "ABCDE-FGHJK" "$W/stotp/station.log" && fail "ancien code d'action affiché dans le journal"
st_setup 127.0.0.1:18099 "$W/stotp"
[ "$(sapply)" = 401 ] && json 'd["code"]' < "$W/stotp/r.json" | has -x login_required || fail "écriture sans connexion malgré admin_without_code : $(cat "$W/stotp/r.json")"
curl -s -c "$W/stotp/jar" -o "$W/stotp/r.json" -X POST 127.0.0.1:18099/api/login -H 'content-type: application/json' -d "{\"password\":\"$ST_PW\"}"
json 'd["logged_in"]' < "$W/stotp/r.json" | has True || fail "connexion : $(cat "$W/stotp/r.json")"
[ "$(sapply -b "$W/stotp/jar")" = 409 ] && json 'd["code"]' < "$W/stotp/r.json" | has '^no_hub$' || fail "session refusée : $(cat "$W/stotp/r.json")"
# Redémarrage : la session tient (empreinte seule dans secrets/sessions.json).
stotp_stop; stotp_start
[ "$(sapply -b "$W/stotp/jar")" = 409 ] && json 'd["code"]' < "$W/stotp/r.json" | has '^no_hub$' || fail "session perdue au redémarrage : $(cat "$W/stotp/r.json")"
[ "$(stat -c %a "$W/stotp/secrets/sessions.json")" = 600 ] || fail "secrets/sessions.json absent ou lisible"
COOKIE=$(awk -F'\t' 'NF >= 7 {v = $7} END {print v}' "$W/stotp/jar")
[ -n "$COOKIE" ] || fail "cookie de session absent : $(cat "$W/stotp/jar")"
[ -n "$COOKIE" ] && grep -qF "$COOKIE" "$W/stotp/secrets/sessions.json" && fail "jeton de session en clair dans secrets/sessions.json"
grep -qF "$ST_PW" "$W/stotp/station.log" && fail "mot de passe dans le journal de la station"
# Mot de passe oublié : --reset-password retire le mot de passe et les sessions.
stotp_stop
"$B/rtkc-station-master" --config "$W/stotp/station.toml" --reset-password > "$W/stotp/reset.txt" 2>&1 || fail "--reset-password : $(cat "$W/stotp/reset.txt")"
# #154 : le mot de passe est remplacé (généré sans terminal, affiché une fois), pas retiré.
NEW_PW=$(sed -n 's/^nouveau mot de passe de la station : //p' "$W/stotp/reset.txt")
[ -n "$NEW_PW" ] || fail "--reset-password : nouveau mot de passe non affiché : $(cat "$W/stotp/reset.txt")"
head -c 14 "$W/stotp/secrets/ui-password" | has -F 'pbkdf2-sha256$' || fail "--reset-password : nouveau mot de passe non haché"
grep -qF "$NEW_PW" "$W/stotp/secrets/ui-password" && fail "--reset-password : mot de passe en clair"
stotp_start
[ "$(sapply -b "$W/stotp/jar")" = 401 ] || fail "session encore valable après --reset-password : $(cat "$W/stotp/r.json")"
[ "$(sapply -u "e2e:$ST_PW")" = 401 ] || fail "ancien mot de passe encore accepté après --reset-password : $(cat "$W/stotp/r.json")"
[ "$(sapply -u "e2e:$NEW_PW")" = 409 ] && json 'd["code"]' < "$W/stotp/r.json" | has '^no_hub$' || fail "nouveau mot de passe refusé après --reset-password : $(cat "$W/stotp/r.json")"
stotp_stop
ok "connexion de la Station Master : anciens réglages (code d'action, TOTP, local_without_code, admin_without_code) sans effet, option --enable-action-totp retirée, écriture refusée sans connexion (401), session par cookie gardée au redémarrage (empreinte seule, 0600), --reset-password remplace le mot de passe et retire les sessions"

echo "== sauvegarde chiffrée de la Station (jalon 10) : archive age, copie locale, dépôt rclone, rotation, restauration vérifiée"
# Dépôt distant simulé : un faux rclone qui range « essai:depot » dans un dossier local.
mkdir -p "$W/bk/secrets" "$W/bk/cloud/depot" "$W/bk/bin"
cat > "$W/bk/rclone" <<'EOF2'
#!/bin/sh
d() { echo "$CLOUD/${1#essai:}"; }
case "$1" in
  copyto) cp "$2" "$(d "$3")" ;;
  lsf) ls -1 "$(d "$3")" ;;
  deletefile) rm -f "$(d "$2")" ;;
  *) echo "rclone simulé : $1 ?" >&2; exit 1 ;;
esac
EOF2
chmod +x "$W/bk/rclone"
"$B/rtkc-station-master" --backup-keygen "$W/bk/cle.txt" > "$W/bk/keygen.txt" || fail "création de la paire de clés age"
BK_PUB=$(grep -o 'age1[0-9a-z]*' "$W/bk/keygen.txt" | head -1)
[ -n "$BK_PUB" ] && [ "$(stat -c %a "$W/bk/cle.txt")" = 600 ] || fail "clé age : $(cat "$W/bk/keygen.txt")"
printf 'JETON-E2E-%s' "$(date +%s%N)" > "$W/bk/secrets/jeton"; chmod 600 "$W/bk/secrets/jeton"
BK_TOKEN=$(cat "$W/bk/secrets/jeton")
echo '{"at_utc":"2026-11-04T20:00:00Z"}' > "$W/bk/corrections.jsonl"
dd if=/dev/zero of="$W/bk/bin/station" bs=1k count=8 status=none
cat > "$W/bk/station.toml" <<EOF2
[station]
name = "Essai sauvegarde"
[api]
listen = "127.0.0.1:18101"
[[pipeline]]
id = "base"
[pipeline.station]
station_id = 11
ecef = [4201000.0, 177000.0, 4779000.0]
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM1"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15101"
[backup]
dir = "$W/bk/usb"
remote = "essai:depot"
recipients = ["$BK_PUB"]
keep = 2
EOF2
export STATION_RCLONE="$W/bk/rclone" CLOUD="$W/bk/cloud"
for i in 1 2 3; do
  "$B/rtkc-station-master" --config "$W/bk/station.toml" --backup-now > "$W/bk/now-$i.json" 2>&1 || fail "sauvegarde n° $i : $(tail -n 5 "$W/bk/now-$i.json")"
  sleep 1.1
done
json 'd["ok"] and d["local"] and d["remote"] and d["files"] >= 3' < "$W/bk/now-3.json" | has True || fail "état de la sauvegarde : $(cat "$W/bk/now-3.json")"
[ "$(ls "$W/bk/usb" | grep -c '\.tar\.gz\.age$')" = 2 ] && [ "$(ls "$W/bk/cloud/depot" | grep -c '\.tar\.gz\.age$')" = 2 ] || fail "rotation (keep = 2) : $(ls "$W/bk/usb" "$W/bk/cloud/depot")"
BK_LAST="$W/bk/usb/$(json 'd["file"]' < "$W/bk/now-3.json")"
cmp -s "$BK_LAST" "$W/bk/cloud/depot/$(basename "$BK_LAST")" || fail "copie distante différente de la copie locale"
head -c 21 "$BK_LAST" | has 'age-encryption.org/v1' || fail "archive non chiffrée par age"
grep -qa "$BK_TOKEN" "$W/bk/usb/"* && fail "jeton lisible dans une archive"
"$B/rtkc-station-master" --list-backup "$BK_LAST" --identity "$W/bk/cle.txt" > "$W/bk/list.txt" || fail "lecture de l'archive : $(cat "$W/bk/list.txt")"
for f in MANIFEST.json station.toml secrets/jeton corrections.jsonl; do grep -q " $f$" "$W/bk/list.txt" || fail "$f absent de l'archive : $(cat "$W/bk/list.txt")"; done
grep -q "bin/station" "$W/bk/list.txt" && fail "binaire de la station dans l'archive"
"$B/rtkc-station-master" --backup-keygen "$W/bk/autre.txt" > /dev/null
"$B/rtkc-station-master" --list-backup "$BK_LAST" --identity "$W/bk/autre.txt" > /dev/null 2>&1 && fail "archive ouverte avec une autre clé"
"$B/rtkc-station-master" --restore-backup "$BK_LAST" --identity "$W/bk/cle.txt" --to "$W/bk/rest" > "$W/bk/restore.txt" || fail "restauration : $(cat "$W/bk/restore.txt")"
cmp -s "$W/bk/rest/secrets/jeton" "$W/bk/secrets/jeton" && cmp -s "$W/bk/rest/station.toml" "$W/bk/station.toml" || fail "fichiers restaurés différents"
[ "$(stat -c %a "$W/bk/rest/secrets/jeton")" = 600 ] || fail "droits du jeton restauré : $(stat -c %a "$W/bk/rest/secrets/jeton")"
"$B/rtkc-station-master" --restore-backup "$BK_LAST" --identity "$W/bk/cle.txt" --to "$W/bk/rest" > /dev/null 2>&1 && fail "restauration par-dessus un dossier existant"
sed 's/^remote = .*/remote = ":s3,access_key_id=AK:seau"/' "$W/bk/station.toml" > "$W/bk/mauvais.toml"
"$B/rtkc-station-master" --config "$W/bk/mauvais.toml" --check > "$W/bk/mauvais.txt" 2>&1 && fail "dépôt rclone avec identifiants accepté dans station.toml"
grep -q "rclone.conf" "$W/bk/mauvais.txt" || fail "refus du dépôt : $(tail -n 2 "$W/bk/mauvais.txt")"
# Le service : première sauvegarde après STATION_BACKUP_DELAY_S, état dans /api/status, rotation tenue.
STATION_BACKUP_DELAY_S=2 "$B/rtkc-station-master" --config "$W/bk/station.toml" > "$W/bk/station.log" 2>&1 & BK_PID=$!
for _ in $(seq 1 30); do
  sleep 1
  curl -fsS 127.0.0.1:18101/api/status > "$W/bk/status.json" 2>/dev/null || continue
  json '(d["backup"] or {}).get("ok") is True' < "$W/bk/status.json" | has True && break
done
json 'd["backup"]["ok"] and d["backup"]["remote"] and d["backup"]["next_utc"] > d["backup"]["at_utc"]' < "$W/bk/status.json" | has True || fail "sauvegarde du service : $(cut -c1-400 "$W/bk/status.json")"
kill "$BK_PID" 2>/dev/null; wait "$BK_PID" 2>/dev/null || true
unset STATION_RCLONE CLOUD
[ "$(ls "$W/bk/usb" | grep -c '\.tar\.gz\.age$')" = 2 ] || fail "rotation après la sauvegarde du service"
grep -q "$BK_TOKEN" "$W/bk/station.log" "$W/bk/backups.jsonl" && fail "jeton dans un journal"
[ "$(wc -l < "$W/bk/backups.jsonl")" -ge 4 ] || fail "journal des sauvegardes"
ok "sauvegarde chiffrée : archive age (jeton illisible sans la clé), copie locale et dépôt rclone identiques, 2 archives gardées de chaque côté, autre clé refusée, restauration vérifiée (SHA-256, droits 0600) sans écraser, dépôt avec identifiants refusé, sauvegarde du service visible dans l'état"
if command -v age >/dev/null 2>&1; then
  # Archive de la station lisible sans la station (outil age standard, puis tar).
  age -d -i "$W/bk/cle.txt" "$BK_LAST" | tar tz | has -x secrets/jeton || fail "archive de la station illisible avec age et tar"
  # Côté hub : deploy/host/rtkc-hub-backup.sh sur un dossier de hub factice (pas de Docker :
  # la copie de la base vient de HUB_PG_DUMP). HBK, pas HB : HB désigne les programmes du hub essayé,
  # dont la suite se sert encore (rtkc-mcp, gnss-ppp…).
  HBK="$W/hubbk"; mkdir -p "$HBK/data/tls" "$HBK/data/updates/releases" "$HBK/data/backup" "$HBK/data/decipede/firmware" "$HBK/cloud/depot" "$HBK/backups"
  echo "DB_PASSWORD=mot-de-passe-e2e-$$" > "$HBK/.env"; echo "AC" > "$HBK/data/tls/ca.pem"; echo "CLE" > "$HBK/data/updates/signing.key"
  head -c 5000000 /dev/zero > "$HBK/data/updates/releases/station.bin"; head -c 1000 /dev/zero > "$HBK/data/decipede/firmware/fw.bin"
  HUB_DIR="$HBK" bash "$ROOT/deploy/host/rtkc-hub-backup.sh" > "$HBK/sans.txt" 2>&1 || fail "sauvegarde du hub sans clé : $(cat "$HBK/sans.txt")"
  json 'd["configured"] is False' < "$HBK/data/host/backup.json" | has True || fail "état « non configurée »"
  grep -o 'age1[0-9a-z]*' "$W/bk/keygen.txt" | head -1 > "$HBK/data/backup/recipients.txt"
  printf 'BACKUP_DIR=%s\nBACKUP_REMOTE=essai:depot\nBACKUP_KEEP=2\n' "$HBK/usb" > "$HBK/data/backup/backup.conf"
  for i in 1 2 3; do
    HUB_DIR="$HBK" HUB_PG_DUMP="echo SELECT $i;" HUB_RCLONE="$W/bk/rclone" CLOUD="$HBK/cloud" bash "$ROOT/deploy/host/rtkc-hub-backup.sh" > "$HBK/run-$i.txt" 2>&1 || fail "sauvegarde du hub n° $i : $(cat "$HBK/run-$i.txt")"
    sleep 1.1
  done
  json 'd["ok"] and d["remote"] and d["configured"]' < "$HBK/data/host/backup.json" | has True || fail "état de la sauvegarde du hub : $(cat "$HBK/data/host/backup.json")"
  [ "$(ls "$HBK/usb" | wc -l)" = 2 ] && [ "$(ls "$HBK/cloud/depot" | wc -l)" = 2 ] || fail "rotation de la sauvegarde du hub"
  HBF="$HBK/usb/$(ls "$HBK/usb" | tail -1)"
  grep -qa "mot-de-passe-e2e-$$" "$HBF" && fail ".env lisible dans l'archive du hub"
  age -d -i "$W/bk/cle.txt" "$HBF" | tar tz > "$HBK/list.txt" || fail "archive du hub illisible avec la clé du propriétaire"
  for f in .env data/tls/ca.pem data/updates/signing.key data/backup/recipients.txt; do grep -qx "$f" "$HBK/list.txt" || fail "$f absent de l'archive du hub"; done
  grep -q "station.bin\|firmware/fw.bin" "$HBK/list.txt" && fail "binaires dans l'archive du hub"
  grep -q '^backups/hub-.*\.sql\.gz$' "$HBK/list.txt" || fail "copie de la base absente de l'archive du hub"
  printf 'BACKUP_REMOTE=:s3,access_key_id=AK:seau\n' > "$HBK/data/backup/backup.conf"
  HUB_DIR="$HBK" bash "$ROOT/deploy/host/rtkc-hub-backup.sh" > /dev/null 2>&1 && fail "dépôt avec identifiants accepté (hub)"
  json 'd["ok"] is False and "nom:chemin" in d["error"]' < "$HBK/data/host/backup.json" | has True || fail "échec non remonté"
  ok "sauvegarde chiffrée du hub : non configurée sans clé, archive age (base, .env, AC, clé de signature ; pas de binaire), 2 gardées de chaque côté, relue avec la clé du propriétaire, dépôt avec identifiants refusé"
else
  echo "  (age absent : sauvegarde chiffrée du hub non essayée)"
fi
if [ -n "${STATION_CLIENT_DIR:-}" ] && [ -f "$STATION_CLIENT_DIR/hub_client.py" ]; then
  ST2=$(api /bases/SIM1/station-tokens -H 'content-type: application/json' -d '{"expires_days":1}' | json 'd["token"]')
  STATION_TOKEN="$ST2" python3 "$ROOT/scripts/station-interop.py" "$STATION_CLIENT_DIR" "http://127.0.0.1:$PORT_H" SIM1 > "$W/interop.log" 2>&1 \
    || fail "interopérabilité avec le client de station : $(tail -n 5 "$W/interop.log")"
  sed 's/^/  /' "$W/interop.log"
  STATION_TOKEN="$ST2" STATION_CAFILE="$W/ca-recue.pem" python3 "$ROOT/scripts/station-interop.py" "$STATION_CLIENT_DIR" "https://127.0.0.1:$PORT_T" SIM1 > "$W/interop-tls.log" 2>&1 \
    || fail "interopérabilité HTTPS avec le client de station : $(tail -n 5 "$W/interop-tls.log")"
  echo "  —   client de station en HTTPS (AC du hub) :"; sed 's/^/  /' "$W/interop-tls.log"
fi

echo "== conseil du hub appliqué par Station de RTK Community (document 10, station_patch) : connexion, relecture, station.toml réécrit, relance"
# ADV1 émet du GLONASS sans 1230 : le hub propose glonass_biases = "aligned". La station ne
# l'applique qu'après le code ; elle relit le conseil (même réglage), réécrit station.toml (copie)
# et redémarre ; la 1230 apparaît alors dans sa sortie.
mkdir -p "$W/adv"
ADV_TOKEN=$(api /bases/ADV1/station-tokens -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":1}' | json 'd["token"]')
printf '%s' "$ADV_TOKEN" > "$W/adv/jeton"; chmod 600 "$W/adv/jeton"
for _ in $(seq 1 48); do
  curl -fsS "localhost:$PORT_H/api/v1/station/stream-advice" -H "authorization: Bearer $ADV_TOKEN" > "$W/adv/advice.json" 2>/dev/null \
    && json '[f for f in d["findings"] if f["code"] == "glonass_bias_missing" and f.get("station_patch") == {"op": "glonass_biases", "value": "aligned"}] != []' < "$W/adv/advice.json" | has True && break
  sleep 5
done
json '[f["code"] for f in d["findings"] if f.get("station_patch")]' < "$W/adv/advice.json" | has glonass_bias_missing || fail "conseil glonass_bias_missing avec réglage absent pour ADV1 : $(cut -c1-400 "$W/adv/advice.json")"
cat > "$W/adv/station.toml" <<EOF2
# Station d'essai des conseils du hub
[station]
name = "Essai conseils"
[api]
listen = "127.0.0.1:18102"
[hub]
url = "http://127.0.0.1:$PORT_H"
token_file = "jeton"
telemetry = false
[[pipeline]]
id = "base"
[pipeline.station]
station_id = 12 # identifiant RTCM
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "ADV1"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15102"
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = 1
mountpoint = "ADV1"
user = "ADV1"
password_env = "ADV_PW"
EOF2
( set +e; n=0; while true; do ADV_PW=x STATION_BASE_DIR="$W/adv" "$ROOT/deploy/station/station-launcher.sh" "$B/rtkc-station-master" --config "$W/adv/station.toml" >> "$W/adv/station.log" 2>&1; rc=$?; echo "sortie $rc" >> "$W/adv/exits.log"; n=$((n+1)); { [ "$rc" -eq 75 ] || [ "$rc" -eq 76 ]; } && [ "$n" -lt 5 ] || break; sleep 1; done ) & ADV_PID=$!
for _ in $(seq 1 30); do
  sleep 2
  curl -fsS 127.0.0.1:18102/api/status > "$W/adv/status.json" 2>/dev/null || continue
  json '[f for f in (d["hub"]["resources"].get("stream_advice", {}).get("body", {}).get("findings") or []) if f.get("station_patch")] != []' < "$W/adv/status.json" | has True && break
done
json 'd["hub"]["state"]' < "$W/adv/status.json" | has '^ok$' || fail "station d'essai des conseils : $(json 'd["hub"]' < "$W/adv/status.json" | cut -c1-300)"
# Nombre de 1230 dans la sortie TCP de la station pendant N secondes.
count1230() { python3 - "$1" <<'EOF2'
import socket, sys, time
s = socket.create_connection(("127.0.0.1", 15102), timeout=3); end = time.time() + float(sys.argv[1]); buf = b""; n = 0
s.settimeout(1)
while time.time() < end:
    try:
        b = s.recv(65536)
    except socket.timeout:
        continue
    if not b:
        break
    buf += b
    while True:
        i = buf.find(b"\xd3")
        if i < 0 or len(buf) < i + 6:
            break
        ln = ((buf[i + 1] & 3) << 8) | buf[i + 2]
        if len(buf) < i + 6 + ln:
            break
        if ln >= 2 and ((buf[i + 3] << 4) | (buf[i + 4] >> 4)) == 1230:
            n += 1
        buf = buf[i + 6 + ln:]
print(n)
EOF2
}
[ "$(count1230 12)" = 0 ] || fail "1230 déjà dans la sortie avant l'application"
adv_apply() { curl -s -o "$W/adv/r.json" -w '%{http_code}' -X POST 127.0.0.1:18102/api/advice/apply -H 'content-type: application/json' "${@:2}" -d "$1"; }
GL='{"op":"glonass_biases","value":"aligned"}'
[ "$(adv_apply "{\"finding\":\"glonass_bias_missing\",\"patch\":$GL}")" = 401 ] || fail "conseil appliqué sans mot de passe choisi : $(cat "$W/adv/r.json")"
st_setup 127.0.0.1:18102 "$W/adv"
[ "$(adv_apply "{\"finding\":\"glonass_bias_missing\",\"patch\":$GL}" "${ST_BAD[@]}")" = 401 ] || fail "conseil appliqué avec un mauvais mot de passe : $(cat "$W/adv/r.json")"
[ "$(adv_apply '{"finding":"legacy_obs_duplicate","patch":{"op":"drop_types","types":[1004]}}' "${ST_AUTH[@]}")" = 409 ] && json 'd["code"]' < "$W/adv/r.json" | has '^advice_gone$' || fail "conseil absent appliqué : $(cat "$W/adv/r.json")"
[ "$(adv_apply '{"finding":"glonass_bias_missing","patch":{"op":"drop_types","types":[1004]}}' "${ST_AUTH[@]}")" = 409 ] && json 'd["code"]' < "$W/adv/r.json" | has '^patch_mismatch$' || fail "autre réglage que celui du hub appliqué : $(cat "$W/adv/r.json")"
[ "$(adv_apply '{"finding":"glonass_bias_missing","patch":{"op":"rm","path":"/"}}' "${ST_AUTH[@]}")" -ge 400 ] || fail "réglage inconnu accepté"
grep -q glonass_biases "$W/adv/station.toml" && fail "station.toml modifié par un essai refusé"
[ "$(adv_apply "{\"pipeline\":\"base\",\"finding\":\"glonass_bias_missing\",\"patch\":$GL}" "${ST_AUTH[@]}")" = 202 ] || fail "conseil refusé : $(cat "$W/adv/r.json")"
json 'd["applied"] and d["backup"].startswith("station.toml.avant-conseil-")' < "$W/adv/r.json" | has True || fail "réponse : $(cat "$W/adv/r.json")"
grep -q '^glonass_biases = "aligned"' "$W/adv/station.toml" && grep -q "# identifiant RTCM" "$W/adv/station.toml" || fail "station.toml réécrit : $(cat "$W/adv/station.toml")"
cmp -s "$W/adv/$(json 'd["backup"]' < "$W/adv/r.json")" <(sed '/^glonass_biases/d' "$W/adv/station.toml") || fail "copie de station.toml différente de l'original"
for _ in $(seq 1 15); do sleep 2; grep -q "sortie 76" "$W/adv/exits.log" 2>/dev/null && break; done
grep -q "sortie 76" "$W/adv/exits.log" || fail "la station ne s'est pas relancée (code 76) : $(cat "$W/adv/exits.log" 2>/dev/null)"
for _ in $(seq 1 20); do
  sleep 2
  curl -fsS 127.0.0.1:18102/api/status > "$W/adv/status2.json" 2>/dev/null || continue
  json 'd["advice_applied"] and d["advice_applied"][-1]["code"] == "glonass_bias_missing"' < "$W/adv/status2.json" | has True && break
done
json 'd["advice_applied"][-1]["code"] == "glonass_bias_missing" and d["uptime_s"] < 60' < "$W/adv/status2.json" | has True || fail "journal des conseils après relance : $(cut -c1-300 "$W/adv/status2.json")"
N1230=$(count1230 12)
[ "$N1230" -ge 1 ] || fail "pas de 1230 dans la sortie après l'application"
kill "$ADV_PID" 2>/dev/null || true; pkill -f "config $W/adv/station.toml" 2>/dev/null || true
ok "conseil du hub appliqué : réglage proposé glonass_biases (ADV1 sans 1230), connexion exigée (401 sans mot de passe ou avec un mauvais), conseil absent ou autre réglage 409, station.toml réécrit (commentaires et copie), relance 76, $N1230 × 1230 dans la sortie en 12 s"

echo "== F9P en sortie brute (UBX RAWX, SFRBX) lu par la Station : RTCM 3 (MSM7 et éphémérides) vers le hub"
curl -fsS 127.0.0.1:18103/api/status > "$W/ubx/status.json" || fail "station UBX0 injoignable : $(tail -n 3 "$W/ubx/station.log")"
python3 - "$W/ubx/status.json" <<'EOF2' || fail "station UBX0 : $(cut -c1-500 "$W/ubx/status.json")"
import json, sys
d = json.load(open(sys.argv[1])); p = d["pipelines"][0]; i = p["inputs"][0]
assert i["ubx"] is True and i["state"] == "receiving", i
assert p["obs"]["position_source"] in ("declared", "injected"), p["obs"]
o = [x for x in p["outputs"] if x.get("state")]
assert any(x["state"] == "connected" for x in o), o
EOF2
for _ in $(seq 1 36); do
  api "/bases/UBX0/sky" > "$W/ubx/sky.json" 2>/dev/null && python3 - "$W/ubx/sky.json" <<'EOF2' && break
import json, sys
d = json.load(open(sys.argv[1])); t = set(d["suite"].get("types", {}))
# Première minute de suivi : la position de la base n'est pas encore prise dans le flux, donc aucune élévation.
vus = all(s["el"] is not None for s in d.get("sats", []))
sys.exit(0 if vus and {"1077", "1087", "1097", "1127", "1019", "1020", "1042", "1046", "1005"} <= t else 1)
EOF2
  sleep 5
done
python3 - "$W/ubx/sky.json" <<'EOF2' || fail "flux UBX0 vu par le hub : $(python3 -c "import json; d=json.load(open('$W/ubx/sky.json')); print(sorted(d.get('suite', {}).get('types', {})), len(d.get('sats', [])))" 2>/dev/null)"
import json, sys
d = json.load(open(sys.argv[1])); su = d["suite"]; t = set(su["types"])
assert {"1077", "1087", "1097", "1127"} <= t, sorted(t)
assert {"1019", "1020", "1042", "1046"} <= t, sorted(t)
sats = d["sats"]; systems = {s["sys"] for s in sats}
assert {"G", "R", "E", "C"} <= systems and len(sats) >= 20, (systems, len(sats))
# Éphémérides tirées des SFRBX : azimut et élévation pour tous les satellites.
missing = [s["sat"] for s in sats if s["el"] is None]
assert not missing, missing
assert su["phases"] > 100 and su["half_cycles"] == 0, su
EOF2
ok "F9P en UBX brut converti par la station : $(python3 -c "
import json; d=json.load(open('$W/ubx/sky.json')); su=d['suite']
print('%d satellites (%s), messages %s' % (len(d['sats']), ''.join(sorted({s['sys'] for s in d['sats']})), ' '.join(sorted(su['types'], key=int))))")"

echo "== RINEX 4.02 natif écrit par la Station (UBX0) : fichier de l'heure en cours, relu par georinex"
for _ in $(seq 1 90); do ls "$W/ubx/rinex"/*/UBX000FRA_R_*_01H_01S_MO.rnx.gz >/dev/null 2>&1 && break; sleep 1; done
# Le plus récent. Juste après un changement d'heure, le fichier de l'heure close peut ne compter
# que quelques époques (station lancée peu avant) : on attend la réécriture suivante (60 s).
for _ in 1 2 3; do
  RNX=$(ls -t "$W/ubx/rinex"/*/UBX000FRA_R_*_01H_01S_MO.rnx.gz 2>/dev/null | head -n1)
  [ -n "$RNX" ] && [ "$(zcat "$RNX" 2>/dev/null | grep -c '^>')" -ge 20 ] && break
  sleep 35
done
[ -n "$RNX" ] || fail "RINEX : aucun fichier d'observations après 90 s : $(ls -R "$W/ubx/rinex" 2>/dev/null; grep -i rinex "$W/ubx/station.log" | tail -n 3)"
NAV=$(ls -t "$W/ubx/rinex"/*/UBX000FRA_R_*_01H_MN.rnx.gz 2>/dev/null | head -n1)
[ -n "$NAV" ] || fail "RINEX : pas de fichier de navigation"
python3 - "$RNX" "$NAV" <<'EOF2' || fail "RINEX relu : $(zcat "$RNX" | head -n 12)"
import sys, gzip, warnings
warnings.simplefilter("ignore")
import georinex as gr
obs_path, nav_path = sys.argv[1], sys.argv[2]
head = gzip.open(obs_path, "rt").read(4000)
assert head.startswith("     4.02"), head[:80]
assert "UBX000FRA" in head and "SYS / # / OBS TYPES" in head, head
# georinex 1.16 ne lit pas encore le 4.x : les observations 4.02 ont le format du 3.05, on lui
# présente le même fichier étiqueté 3.05 (contrôle du corps, pas de l'étiquette).
import io
text = gzip.open(obs_path, "rt").read().replace("     4.02", "     3.05", 1)
tmp = obs_path[:-3] + ".as305.rnx"
open(tmp, "w").write(text)
obs = gr.load(tmp)
n_t = obs.sizes["time"]; svs = list(obs.sv.values)
assert n_t >= 20, n_t
assert any(s.startswith("G") for s in svs) and any(s.startswith("E") for s in svs) and any(s.startswith("C") for s in svs), svs
assert "C1C" in obs.data_vars and "L1C" in obs.data_vars, list(obs.data_vars)
import numpy as np
c1 = obs["C1C"].values
assert np.nanmin(c1) > 1.9e7 and np.nanmax(c1) < 4.5e7, (np.nanmin(c1), np.nanmax(c1))
nav_head = gzip.open(nav_path, "rt").read(3000)
assert nav_head.startswith("     4.02") and "> EPH G" in nav_head, nav_head[:200]
print("%d époques, %d satellites, %d types" % (n_t, len(svs), len(obs.data_vars)))
EOF2
ok "RINEX 4.02 natif : observations ($(basename "$RNX")) relues par georinex, navigation 4.02 avec enregistrements EPH, fichier de l'heure en cours réécrit toutes les 60 s"

echo "== archive des enregistrements (UBX0) : liste, téléchargement identique, chemins hors dossier refusés, suppression gardée par la connexion"
curl -fsS 127.0.0.1:18103/api/records > "$W/ubx/records.json" || fail "enregistrements illisibles"
# Juste après minuit UTC, le jour qui commence est listé sans fichier : jour le plus récent qui en a un.
RC_FILE=$(json '[f["name"] for day in [r for r in d["recordings"] if r["kind"] == "rinex"][0]["days"] for f in day["files"] if f["name"].endswith("_MO.rnx.gz")][0]' < "$W/ubx/records.json") || fail "archive : fichier RINEX absent de la liste : $(cut -c1-500 "$W/ubx/records.json")"
RC_DAY=$(json '[day["day"] for day in [r for r in d["recordings"] if r["kind"] == "rinex"][0]["days"] if any(f["name"].endswith("_MO.rnx.gz") for f in day["files"])][0]' < "$W/ubx/records.json")
curl -fsS -o "$W/ubx/dl.rnx.gz" "127.0.0.1:18103/api/records/file?pipeline=base&index=2&path=$RC_DAY/$RC_FILE" || fail "archive : téléchargement"
python3 -c "import gzip,sys; sys.exit(0 if gzip.open(sys.argv[1],'rt').readline().startswith('     4.02') else 1)" "$W/ubx/dl.rnx.gz" || fail "archive : fichier téléchargé illisible"
# Conformité au format RINEX 4.02 et rapport par satellite (contrôle de la station).
curl -fsS "127.0.0.1:18103/api/records/check?pipeline=base&index=2&path=$RC_DAY/$RC_FILE" > "$W/ubx/rnxqc.json" || fail "archive : contrôle RINEX"
python3 - "$W/ubx/rnxqc.json" <<'EOF2' || fail "archive : RINEX non conforme $(head -c 900 "$W/ubx/rnxqc.json")"
import json, sys
q = json.load(open(sys.argv[1]))
assert q["conform"] and q["errors"] == 0 and q["version"] == "4.02", q["findings"]
assert q["epochs"] > 0 and len(q["sats"]) >= 8 and all(s["epochs"] > 0 for s in q["sats"]), q["sats"][:3]
EOF2
[ "$(curl -s -o /dev/null -w '%{http_code}' "127.0.0.1:18103/api/records/check?pipeline=base&index=2&path=$RC_DAY/${RC_FILE/_MO./_MN.}")" = 400 ] || fail "archive : contrôle d'un fichier de navigation accepté"
for bad in "../station.toml" "$RC_DAY/../../station.toml" "$RC_DAY/..%2F..%2Fstation.toml" "../secrets/caster"; do
  code=$(curl -s -o /dev/null -w '%{http_code}' "127.0.0.1:18103/api/records/file?pipeline=base&index=2&path=$bad")
  [ "$code" = 404 ] || [ "$code" = 400 ] || fail "archive : chemin $bad servi ($code)"
done
[ "$(curl -s -o /dev/null -w '%{http_code}' "127.0.0.1:18103/api/records/file?pipeline=base&index=0&path=$RC_DAY/$RC_FILE")" = 404 ] || fail "archive : caster servi comme enregistrement"
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST 127.0.0.1:18103/api/records/delete -H 'content-type: application/json' -d "{\"pipeline\":\"base\",\"index\":2,\"path\":\"$RC_DAY\"}")
[ "$code" = 401 ] || fail "archive : suppression sans mot de passe choisi ($code)"
st_setup 127.0.0.1:18103 "$W/ubx"
code=$(curl -s -o /dev/null -w '%{http_code}' "${ST_BAD[@]}" -X POST 127.0.0.1:18103/api/records/delete -H 'content-type: application/json' -d "{\"pipeline\":\"base\",\"index\":2,\"path\":\"$RC_DAY\"}")
[ "$code" = 401 ] || fail "archive : suppression avec un mauvais mot de passe ($code)"
curl -fsS "${ST_AUTH[@]}" -X POST 127.0.0.1:18103/api/records/delete -H 'content-type: application/json' -d "{\"pipeline\":\"base\",\"index\":2,\"path\":\"$RC_DAY/$RC_FILE\"}" | json 'd["bytes"] > 0' | has True || fail "archive : suppression"
[ ! -e "$W/ubx/rinex/$RC_DAY/$RC_FILE" ] || fail "archive : fichier encore présent"
ok "archive des enregistrements : liste par jour, téléchargement relu (RINEX 4.02), conforme au format (contrôle de la station, rapport par satellite), quatre chemins hors dossier refusés, sortie caster refusée, suppression sans connexion refusée (401) puis faite une fois connecté"

echo "== RINEX en Hatanaka (UBX0, 3.05, .crx.gz) : contrôle de la station, relu par CRX2RNX s'il est installé"
for _ in $(seq 1 30); do
  curl -fsS 127.0.0.1:18103/api/records > "$W/ubx/records.json" 2>/dev/null && has '_MO.crx.gz' < "$W/ubx/records.json" && break
  sleep 3
done
HX_FILE=$(json '[f["name"] for r in d["recordings"] if r["kind"] == "rinex" for day in r["days"] for f in day["files"] if f["name"].endswith("_MO.crx.gz")][0]' < "$W/ubx/records.json") || fail "Hatanaka : fichier .crx.gz absent : $(cut -c1-600 "$W/ubx/records.json")"
HX_DAY=$(json '[day["day"] for r in d["recordings"] if r["kind"] == "rinex" for day in r["days"] if any(f["name"].endswith("_MO.crx.gz") for f in day["files"])][0]' < "$W/ubx/records.json")
curl -fsS -o "$W/ubx/hx.crx.gz" "127.0.0.1:18103/api/records/file?pipeline=base&index=4&path=$HX_DAY/$HX_FILE" || fail "Hatanaka : téléchargement"
zcat "$W/ubx/hx.crx.gz" | has "CRINEX VERS" || fail "Hatanaka : en-tête CRINEX absent"
curl -fsS "127.0.0.1:18103/api/records/check?pipeline=base&index=4&path=$HX_DAY/$HX_FILE" > "$W/ubx/hxqc.json" || fail "Hatanaka : contrôle"
json 'd["conform"] and d["errors"] == 0 and d["version"] == "3.05" and d["epochs"] > 0' < "$W/ubx/hxqc.json" | has True || fail "Hatanaka : non conforme $(head -c 600 "$W/ubx/hxqc.json")"
HX_REF="contrôle de la station"
if command -v crx2rnx >/dev/null 2>&1; then
  zcat "$W/ubx/hx.crx.gz" | crx2rnx - > "$W/ubx/hx.rnx" || fail "Hatanaka : CRX2RNX refuse le fichier"
  python3 - "$W/ubx/hx.rnx" "$(json 'd["epochs"]' < "$W/ubx/hxqc.json")" <<'EOF2' || fail "Hatanaka : relu par CRX2RNX $(head -c 400 "$W/ubx/hx.rnx")"
import sys
t = open(sys.argv[1]).read()
assert t.startswith("     3.05") and "END OF HEADER" in t, t[:200]
n = sum(1 for l in t.splitlines() if l.startswith(">"))
assert n == int(sys.argv[2]), (n, sys.argv[2])
EOF2
  HX_REF="contrôle de la station et CRX2RNX (GSI)"
fi
ok "RINEX Hatanaka : $HX_FILE ($(stat -c%s "$W/ubx/hx.crx.gz") o) conforme, $(json 'd["epochs"]' < "$W/ubx/hxqc.json") époques ($HX_REF)"

echo "== caster NTRIP local de la Station (UBX0) : table des sources, NTRIP v1 et v2, RTCM reçu"
python3 - <<'EOF2' || fail "caster local de la station"
import socket, time
def get(req, n=4096, t=6.0):
    s = socket.create_connection(("127.0.0.1", 15125), timeout=t)
    s.sendall(req.encode()); buf = b""; end = time.time() + t
    while len(buf) < n and time.time() < end:
        try:
            d = s.recv(4096)
        except socket.timeout:
            break
        if not d: break
        buf += d
    s.close(); return buf
t = get("GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
assert t.startswith(b"SOURCETABLE 200 OK") and b"STR;LOCAL;" in t and b"ENDSOURCETABLE" in t, t[:200]
v1 = get("GET /LOCAL HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n", 3000)
assert v1.startswith(b"ICY 200 OK\r\n\r\n") and b"\xd3" in v1[14:200], v1[:60]
v2 = get("GET /LOCAL HTTP/1.1\r\nHost: x\r\nNtrip-Version: Ntrip/2.0\r\n\r\n", 3000)
head, _, body = v2.partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.1 200 OK") and b"Transfer-Encoding: chunked" in head, head
size = int(body.split(b"\r\n", 1)[0], 16)
assert size > 0 and body.split(b"\r\n", 1)[1][:1] == b"\xd3", body[:40]
nf = get("GET /AUTRE HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
assert nf.startswith(b"HTTP/1.1 404"), nf[:40]
print("table, v1 %d octets, v2 morceau de %d octets" % (len(v1), size))
EOF2
ok "caster NTRIP local de la station : table des sources, flux NTRIP v1 (ICY, RTCM brut) et v2 (HTTP/1.1 découpé), point inconnu 404"

echo "== surveillance de la Station (UBX0) : machine, flux, historique, alertes"
# Une alerte de sortie passagère (publication RINEX encore occupée par la précédente sur un
# runner chargé : « reprise périodique ») doit se refermer seule : on relit jusqu'à 90 s.
for _try in 1 2 3 4 5 6 7 8 9 10; do
  curl -fsS 127.0.0.1:18103/api/monitor > "$W/ubx/monitor.json" || fail "surveillance illisible"
  python3 -c "import json,sys; m=json.load(open(sys.argv[1])); sys.exit(1 if [a for a in m['alerts'] if a['key'].startswith(('input:','output:'))] else 0)" "$W/ubx/monitor.json" && break
  sleep 9
done
curl -fsS "127.0.0.1:18103/api/monitor/history?minutes=60&points=60" > "$W/ubx/monitor-h.json" || fail "historique illisible"
python3 - "$W/ubx/monitor.json" "$W/ubx/monitor-h.json" <<'EOF2' || fail "surveillance : $(cut -c1-700 "$W/ubx/monitor.json")"
import json, sys
m = json.load(open(sys.argv[1])); h = json.load(open(sys.argv[2]))
host = m["host"]
assert host["cpus"] >= 1 and host["mem_used_pct"] is not None and host["uptime_s"] > 0, host
assert host["disk_used_pct"] is not None and host["station_rss_mb"] > 0, host
p = m["pipelines"][0]
assert p["id"] == "base" and p["in_bps"] > 100 and p["satellites"] >= 20 and p["last_frame_age_s"] < 5, p
kinds = [o["kind"] for o in p["outputs"]]
assert kinds == ["ntrip", "tcp_server", "rinex", "ntrip_caster", "rinex"], kinds
assert p["outputs"][0]["state"] == "connected" and p["outputs"][0]["bps"] > 0, p["outputs"][0]
assert not [a for a in m["alerts"] if a["key"].startswith(("input:", "output:"))], m["alerts"]
assert m["history_points"] >= 3 and len(h["t"]) >= 3, (m["history_points"], len(h["t"]))
hp = h["pipelines"][0]
assert hp["id"] == "base" and max(v for v in hp["in_bps"] if v is not None) > 100, hp["in_bps"]
assert hp["outputs"][0]["ok"][-1] is True, hp["outputs"][0]
print("%d points, %d satellites, %.1f ko/s" % (len(h["t"]), p["satellites"], p["in_bps"] / 1000))
EOF2
curl -fsS 127.0.0.1:18103/ui/monitor.js | has "api/monitor/history" || fail "script de surveillance absent"
ok "surveillance : machine (processeur, mémoire, disque, mémoire de la station), flux (entrée, satellites, sorties par nature), historique en colonnes, aucune alerte de flux sur une base saine"

echo "== mosaic en sortie SBF (MeasEpoch, navigation brute) lu par la Station : RTCM 3 vers le hub"
curl -fsS 127.0.0.1:18104/api/status > "$W/sbf/status.json" || fail "station SBF0 injoignable : $(tail -n 3 "$W/sbf/station.log")"
python3 - "$W/sbf/status.json" <<'EOF2' || fail "station SBF0 : $(cut -c1-500 "$W/sbf/status.json")"
import json, sys
d = json.load(open(sys.argv[1])); p = d["pipelines"][0]; i = p["inputs"][0]
assert i["sbf"] is True and i["state"] == "receiving", i
o = [x for x in p["outputs"] if x.get("state")]
assert any(x["state"] == "connected" for x in o), o
EOF2
for _ in $(seq 1 36); do
  api "/bases/SBF0/sky" > "$W/sbf/sky.json" 2>/dev/null && python3 - "$W/sbf/sky.json" <<'EOF2' && break
import json, sys
d = json.load(open(sys.argv[1])); t = set(d["suite"].get("types", {}))
# Première minute de suivi : la position de la base n'est pas encore prise dans le flux, donc aucune élévation.
vus = all(s["el"] is not None for s in d.get("sats", []))
sys.exit(0 if vus and {"1077", "1087", "1097", "1127", "1019", "1020", "1042", "1046", "1005"} <= t else 1)
EOF2
  sleep 5
done
python3 - "$W/sbf/sky.json" <<'EOF2' || fail "flux SBF0 vu par le hub : $(python3 -c "import json; d=json.load(open('$W/sbf/sky.json')); print(sorted(d.get('suite', {}).get('types', {})), len(d.get('sats', [])))" 2>/dev/null)"
import json, sys
d = json.load(open(sys.argv[1])); su = d["suite"]; t = set(su["types"])
assert {"1077", "1087", "1097", "1127"} <= t, sorted(t)
assert {"1019", "1020", "1042", "1046"} <= t, sorted(t)
sats = d["sats"]; systems = {s["sys"] for s in sats}
assert {"G", "R", "E", "C"} <= systems and len(sats) >= 20, (systems, len(sats))
missing = [s["sat"] for s in sats if s["el"] is None]
assert not missing, missing
assert su["phases"] > 100 and su["half_cycles"] == 0, su
EOF2
ok "mosaic en SBF brut converti par la station : $(python3 -c "
import json; d=json.load(open('$W/sbf/sky.json')); su=d['suite']
print('%d satellites (%s), messages %s' % (len(d['sats']), ''.join(sorted({s['sys'] for s in d['sats']})), ' '.join(sorted(su['types'], key=int))))")"

echo "== API des rovers, niveau public (contrat R3, R4)"
curl -fsS "localhost:$PORT_H/api/v1/rover/bases?bbox=2,44,4,46" > "$W/rover-bases.json" || fail "carte des bases (rover)"
python3 - "$W/rover-bases.json" <<'EOF2' || fail "carte des bases (rover) : $(cut -c1-400 "$W/rover-bases.json")"
import json, sys
d = json.load(open(sys.argv[1]))
b = {x["mountpoint"]: x for x in d["bases"]}
s = b["SIM0"]
assert s["fresh"] and s["kind"] == "real" and s["systems"], s
assert b["SSRA00SIM0"]["kind"] == "corrections" and not b["SSRA00SIM0"]["served_by_near"], b["SSRA00SIM0"]
t = open(sys.argv[1]).read()
assert "password" not in t and "owner" not in t and "ref_x" not in t
for x in d["bases"]:
    assert round(x["approx"]["lat"], 2) == x["approx"]["lat"]
EOF2
ok "rover : carte publique des bases (fraîcheur, signaux, flux SSR distingués, position arrondie)"
# L'antenne de SIM0 a bougé plus haut, puis sa référence a été adoptée : le hub C la garde hors de NEAR
# tant que sa position n'est pas stable depuis une heure (docs/hub-c/near-bases.md), sauf si un
# opérateur la rend. Le Rust ne connaît pas cette règle : NEAR l'y sert toujours.
sert_near() { curl -fsS "localhost:$PORT_H/api/v1/rover/bases?bbox=2,44,4,46" | json '[b["served_by_near"] for b in d["bases"] if b["mountpoint"] == "'"$1"'"]'; }
if [ "$E2E_HUB" = c ]; then
  sert_near SIM0 | has -x '\[False\]' || fail "SIM0, antenne déplacée depuis moins d'une heure : annoncée servie par NEAR"
  api /bases/SIM0 | json 'd["near"]["moved_at"] is not None and d["near"]["moved_state"] != "moved"' | has -x True || fail "SIM0 : fiche NEAR après l'adoption"
  api /bases/SIM0 -X PATCH -H 'content-type: application/json' -d '{"near_excluded":false}' | json 'd.get("near")' > "$W/near-sim0.txt" || fail "SIM0 : remise dans NEAR"
fi
sert_near SIM0 | has -x '\[True\]' || fail "SIM0 : pas servie par NEAR ($(cat "$W/near-sim0.txt" 2>/dev/null))"
ok "rover : base servie par NEAR ; déplacée puis réadoptée, un opérateur la rend sans attendre une heure"
curl -fsS "localhost:$PORT_H/api/v1/rover/advice?lat=45.0137&lon=3.0219" > "$W/rover-advice.json" || fail "base conseillée (rover)"
python3 - "$W/rover-advice.json" <<'EOF2' || fail "base conseillée (rover) : $(cut -c1-400 "$W/rover-advice.json")"
import json, sys
d = json.load(open(sys.argv[1]))
r = d["recommended"]
assert r and r["resolves_to"] not in ("SSRA00SIM0", "SSRA01SIM0"), r
assert r["baseline_km"] < 20, r
EOF2
ok "rover : base conseillée pour un point ($(json 'd["recommended"]["mountpoint"] + " → " + d["recommended"]["resolves_to"]' < "$W/rover-advice.json"))"
! grep -q "45.0137" "$W"/*.log || fail "rover : une position demandée apparaît dans un journal"
ok "rover : position demandée absente des journaux"
R=$(python3 "$ROOT/scripts/rover-ws-check.py" "http://127.0.0.1:$PORT_H" SIM0) || fail "passerelle WebSocket (SIM0) : $R"
ok "rover : passerelle WebSocket, base nommée : $R"
R=$(python3 "$ROOT/scripts/rover-ws-check.py" "http://127.0.0.1:$PORT_H" NEAR 45.0137 3.0219) || fail "passerelle WebSocket (NEAR) : $R"
ok "rover : passerelle WebSocket, NEAR avec GGA : $R"
R=$(ADMIN_JWT="$TOKEN" python3 "$ROOT/scripts/rover-ws-check.py" "http://127.0.0.1:$PORT_H" SIM2 --device) || fail "passerelle WebSocket (événements d'appareil) : $R"
ok "rover : passerelle WebSocket, session d'appareil : $R"
# Frontal public (R12) devant le vrai caster et le vrai back-office : API des rovers, NTRIP 2 en
# TLS et passerelle WebSocket par 443 et par nom (SNI) ; administration fermée. Demande nginx avec
# le module stream (paquets nginx-light, libnginx-mod-stream, gettext-base).
if command -v nginx >/dev/null && command -v envsubst >/dev/null && { nginx -V 2>&1 | grep -q 'with-stream' || [ -f /usr/lib/nginx/modules/ngx_stream_module.so ]; }; then
  R=$(python3 "$ROOT/deploy/frontal/banc-frontal.py" --reel $PORT_CPROXY $PORT_H SIM0 2>"$W/frontal.log") || fail "frontal public : $(tail -5 "$W/frontal.log")"
  ok "frontal public (R12) : $R"
else
  echo "  --  frontal public : nginx avec le module stream absent, essai sauté"
fi
# Application web des rovers (jalon 4) : page, script, manifeste et service worker servis avec
# leur type ; fonctions pures (NMEA, distances, reprise) essayées hors navigateur si node est là.
if [ "$E2E_HUB" = c ]; then
  # Hub C : /rover est la page publique Vigie, éteinte par défaut (404 « fonction éteinte », écart
  # voulu, banc/ecarts_c.json « application des rovers ») : l'administrateur l'allume, comme en service.
  CODE=$(curl -s -o "$W/rover-eteinte.html" -w '%{http_code}' "localhost:$PORT_H/rover")
  [ "$CODE" = 404 ] && has -F 'Cette fonction est éteinte sur ce hub.' "$W/rover-eteinte.html" || fail "/rover du hub C : pas éteinte par défaut ($CODE)"
  api /public-pages/settings -X PUT -H 'content-type: application/json' -d '{"pages_publiques.rover":true}' \
    | json '[s["value"] for s in d["settings"] if s["key"] == "pages_publiques.rover"] == [1]' | has True || fail "/rover du hub C : allumage par l'administrateur"
fi
for f in "rover:text/html" "rover-app.js:text/javascript" "rover-links.js:text/javascript" "rover.webmanifest:application/manifest+json" "rover-sw.js:text/javascript" "rover-icon.svg:image/svg+xml"; do
  CT=$(curl -s -o /dev/null -w '%{content_type}' "localhost:$PORT_H/${f%%:*}")
  case "$CT" in "${f#*:}"*) ;; *) fail "application web des rovers : /${f%%:*} servi en « $CT »";; esac
done
if [ "$E2E_HUB" = rust ]; then
  curl -s "localhost:$PORT_H/rover" | has "rover-links.js" || fail "page de l'application web des rovers"
else
  # Page Vigie : liaisons USB et Bluetooth dans /vigie/rover-liaisons.js (copie de rover-links.js,
  # relue par rover-pwa-check.mjs --vigie ci-dessous), script de la page /vigie/rover.js.
  curl -fsS "localhost:$PORT_H/rover" > "$W/rover.html" || fail "page de l'application web des rovers"
  has -F '/vigie/rover-liaisons.js' "$W/rover.html" && has -F '/vigie/rover.js' "$W/rover.html" || fail "page de l'application web des rovers (Vigie) : scripts absents"
  for f in "vigie/rover-liaisons.js:text/javascript" "vigie/rover.js:text/javascript" "rover-vigie.webmanifest:application/manifest+json" "rover-vigie-sw.js:text/javascript" "rover-vigie-icone.svg:image/svg+xml"; do
    CT=$(curl -s -o /dev/null -w '%{content_type}' "localhost:$PORT_H/${f%%:*}")
    case "$CT" in "${f#*:}"*) ;; *) fail "application web des rovers (Vigie) : /${f%%:*} servi en « $CT »";; esac
  done
fi
if command -v node >/dev/null; then node "$ROOT/scripts/rover-pwa-check.mjs" >/dev/null || fail "application web des rovers : fonctions pures"; fi
if command -v node >/dev/null; then node "$ROOT/scripts/rover-pwa-check.mjs" --vigie >/dev/null || fail "page /rover du hub C : fonctions pures et liaisons"; fi
ok "rover : application web servie (/rover, liaisons USB et Bluetooth, manifeste, service worker)"
R=$(ADMIN_JWT="$TOKEN" python3 "$ROOT/scripts/rover-device-check.py" "http://127.0.0.1:$PORT_H" 127.0.0.1 $PORT_C 45.0137 3.0219 "${ST:-}") \
  || fail "appareils de rover : $R"
ok "rover : appareil, ma session, quota et révocation : $R"
# Portail RINEX du back-office : reçu (couverture, conformité au format), puis les deux fichiers.
NOW=$(date -u +%s)
PQ="from_utc=$(date -u -d @$((NOW - 180)) +%Y-%m-%dT%H:%M:%SZ)&to_utc=$(date -u -d @$((NOW - 10)) +%Y-%m-%dT%H:%M:%SZ)&interval_s=1&systems=GPS,GAL"
api "/bases/SIM0/rinex?$PQ&kind=receipt" > "$W/portal.json" || fail "portail RINEX : reçu"
python3 - "$W/portal.json" <<'EOF2' || fail "portail RINEX : $(head -c 900 "$W/portal.json")"
import json, sys
r = json.load(open(sys.argv[1]))
c = r["conformity"]
assert c["conform"] and c["version"] == "3.04" and c["errors"] == 0, c
assert r["epochs"] >= 60 and r["coverage_pct"] > 50, (r["epochs"], r["coverage_pct"])
assert r["files"]["obs"]["name"].startswith("SIM000XXX_R_") and r["files"]["obs"]["name"].endswith("_01S_MO.rnx.gz"), r["files"]
EOF2
curl -fsS "localhost:$PORT_H/api/v1/bases/SIM0/rinex?$PQ&kind=obs" -H "authorization: Bearer $TOKEN" -o "$W/portal-obs.rnx.gz" || fail "portail RINEX : observations"
python3 -c "import gzip,sys; t=gzip.open(sys.argv[1],'rt').read(); sys.exit(0 if t.startswith('     3.04') and 'SYS / PHASE SHIFT' in t and not any(l[:1] in 'RC' and l[1:3].isdigit() for l in t.splitlines()) else 1)" "$W/portal-obs.rnx.gz" || fail "portail RINEX : fichier d'observations"
curl -fsS "localhost:$PORT_H/api/v1/bases/SIM0/rinex?$PQ&kind=nav" -H "authorization: Bearer $TOKEN" -o "$W/portal-nav.rnx.gz" || fail "portail RINEX : navigation"
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/bases/SIM0/rinex?from_utc=2026-01-01T00:00:00Z&to_utc=2026-01-03T00:00:00Z" -H "authorization: Bearer $TOKEN")
[ "$code" = 400 ] || fail "portail RINEX : période de 48 h acceptée ($code)"
# Hatanaka : même période, observations en .crx.gz, plus petites ; relues par CRX2RNX s'il est là.
api "/bases/SIM0/rinex?$PQ&format=crx&kind=receipt" | json 'd["files"]["obs"]["name"]' | has '_01S_MO.crx.gz$' || fail "portail RINEX : nom Hatanaka"
curl -fsS "localhost:$PORT_H/api/v1/bases/SIM0/rinex?$PQ&format=crx&kind=obs" -H "authorization: Bearer $TOKEN" -o "$W/portal-obs.crx.gz" || fail "portail RINEX : observations Hatanaka"
zcat "$W/portal-obs.crx.gz" | has "CRINEX VERS" || fail "portail RINEX : en-tête CRINEX absent"
[ "$(stat -c%s "$W/portal-obs.crx.gz")" -lt "$(stat -c%s "$W/portal-obs.rnx.gz")" ] || fail "portail RINEX : Hatanaka pas plus petit"
if command -v crx2rnx >/dev/null 2>&1; then
  # CRX2RNX écrit « .123 » pour 0,123 : remis sous la forme habituelle avant comparaison.
  diff <(zcat "$W/portal-obs.crx.gz" | crx2rnx - | sed -e 's/ \./0./g; s/ -\./-0./g' | grep -v 'PGM / RUN BY / DATE') <(zcat "$W/portal-obs.rnx.gz" | grep -v 'PGM / RUN BY / DATE') > /dev/null \
    || fail "portail RINEX : le Hatanaka relu par CRX2RNX diffère du RINEX"
fi
[ "$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/bases/SIM0/rinex?$PQ&format=zip" -H "authorization: Bearer $TOKEN")" = 400 ] || fail "portail RINEX : format inconnu accepté"
ok "portail RINEX du back-office : reçu de SIM0 ($(python3 -c "import json; r=json.load(open('$W/portal.json')); print('%d époques, %.1f %%, %s' % (r['epochs'], r['coverage_pct'], 'conforme' if r['conformity']['conform'] else 'non conforme'))")), observations GPS+Galileo et navigation téléchargées, aussi en Hatanaka (.crx.gz, $(stat -c%s "$W/portal-obs.crx.gz") o au lieu de $(stat -c%s "$W/portal-obs.rnx.gz")), période de 48 h refusée"
R=$(ADMIN_JWT="$TOKEN" python3 "$ROOT/scripts/rover-app-check.py" "http://127.0.0.1:$PORT_H") \
  || fail "applications de flotte : $R"
ok "rover : $R"
if command -v psql >/dev/null; then
  # R10 : même contrôle que celui du hub après chaque purge (aucune GGA au-delà de 24 h + 2 h,
  # aucune session de rover terminée plus fine que 0,1°), et effacements enregistrés sans donnée.
  V=$(psql "$DATABASE_URL" -tAc "SELECT (SELECT count(*) FROM gga_points WHERE at < now() - interval '26 hours')
        + (SELECT count(*) FROM sessions WHERE kind = 'client' AND ended_at IS NOT NULL AND lat IS NOT NULL
             AND (lat <> round(lat::numeric, 1)::float8 OR lon <> round(lon::numeric, 1)::float8))")
  [ "$V" = 0 ] || fail "vie privée des rovers : $V écarts"
  E=$(psql "$DATABASE_URL" -tAc "SELECT count(*) FROM rover_erasures")
  [ "$E" -ge 2 ] || fail "effacements non enregistrés ($E)"
  ok "rover : vie privée vérifiée en base (aucune GGA ni position fine au-delà des règles), $E appareils effacés"
fi
R=$(ADMIN_JWT="$TOKEN" python3 "$ROOT/scripts/rapports-check.py" "http://127.0.0.1:$PORT_H") \
  || fail "rapports d'erreur : $R"
ok "rapports d'erreur : $R"
R=$(ADMIN_JWT="$TOKEN" python3 "$ROOT/scripts/agent-check.py" "http://127.0.0.1:$PORT_H" SIM2) \
  || fail "comptes IA : $R"
ok "$R"
# Moteur de recherche du back-office : bases, flux RTCM, caster, moteur, sources SSR.
api "/search?q=SIM0" > "$W/search1.json" || fail "recherche"
api "/search?q=1077" > "$W/search2.json" || fail "recherche par type de message"
api "/search?q=tls" > "$W/search3.json" || fail "recherche de source"
python3 - "$W" <<'EOF2' || fail "recherche : $(head -c 600 "$W/search1.json")"
import json, sys
w = sys.argv[1]
g = lambda f: {x["key"]: x["items"] for x in json.load(open(f"{w}/{f}"))["groups"]}
a, b, c = g("search1.json"), g("search2.json"), g("search3.json")
assert any(i["title"] == "SIM0" for i in a["bases"]) and a["bases"][0]["href"] == "#/bases/SIM0", a.get("bases")
assert any(i["title"] == "SIM0" for i in a["caster"]), a.keys()
assert "engine" in a and "ssr" in a, a.keys()
assert any(i["title"] == "SIM0" and "1077" in i["subtitle"] for i in b["rtcm"]), b.get("rtcm")
assert any(i["title"] == "sim1-tls" for i in c["ssr"]), c
EOF2
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/search?q=S" -H "authorization: Bearer $TOKEN")
[ "$code" = 400 ] || fail "recherche d'un seul caractère acceptée ($code)"
ok "recherche : $(python3 -c "import json; d=json.load(open('$W/search1.json')); print('« SIM0 » →', ', '.join('%s %d' % (g['label'], len(g['items'])) for g in d['groups']))")"
if [ "$E2E_HUB" = rust ]; then
  curl -fsS "localhost:$PORT_H/vie-privee" > "$W/vie-privee.html" || fail "page Vie privée"
  has "Responsable du traitement" "$W/vie-privee.html" && has "/erase" "$W/vie-privee.html" || fail "page Vie privée incomplète"
else
  # Hub C : /vie-privee est la page publique Vigie, éteinte par défaut (404 « fonction éteinte »,
  # écart voulu, banc/ecarts_c.json « vie privée ») ; responsable et contact viennent des mentions
  # légales écrites par l'administrateur, les droits (voir, corriger, effacer) renvoient à ce contact
  # (c/rtkc-hub/vigie/audit/publiques-vie-privee.md). L'administrateur l'allume, comme en service.
  CODE=$(curl -s -o "$W/vie-privee.html" -w '%{http_code}' "localhost:$PORT_H/vie-privee")
  [ "$CODE" = 404 ] && has -F 'Cette page est éteinte sur ce hub.' "$W/vie-privee.html" || fail "page Vie privée du hub C : pas éteinte par défaut ($CODE)"
  api /legal/fields -X PUT -H 'content-type: application/json' -d '{"organisation":"Réseau essai e2e","contact":"bureau@e2e.test"}' >/dev/null || fail "mentions légales : responsable et contact"
  api /public-pages/settings -X PUT -H 'content-type: application/json' -d '{"pages_publiques.vie_privee":true}' \
    | json '[s["value"] for s in d["settings"] if s["key"] == "pages_publiques.vie_privee"] == [1]' | has True || fail "page Vie privée du hub C : allumage par l'administrateur"
  curl -fsS "localhost:$PORT_H/vie-privee" > "$W/vie-privee.html" || fail "page Vie privée"
  has -F "Responsable du traitement :</strong> Réseau essai e2e, bureau@e2e.test." "$W/vie-privee.html" \
    && has -F "effacer vos données en écrivant à l’adresse ci-dessus" "$W/vie-privee.html" || fail "page Vie privée incomplète"
fi
ok "page publique Vie privée (R10)"
curl -sS "localhost:$PORT_H/api/v1/route-inexistante" | has '"code":"not_found"' || fail "404 hors route non JSON"
curl -sS -X DELETE "localhost:$PORT_H/api/v1/meta" | has '"code":"method_not_allowed"' || fail "405 non JSON"
curl -sS "localhost:$PORT_H/api/v1/bases" | has '"code":"unauthorized"' || fail "erreur du back-office sans code (document 5)"
ok "erreurs JSON du document 5 partout : 404 et 405 hors route, back-office (code, request_id)"

echo "== ciel et signaux (skyplot, C/N0, suite des messages)"
# gnss-qc écrit une ligne stream_sky par minute : SIM0 émet 4 constellations avec C/N0 ; CT01 (flux
# rejoué) a au moins une suite de messages.
api "/bases/SIM0/sky" > "$W/sky.json" || fail "lecture du ciel de SIM0"
python3 - "$W/sky.json" <<'EOF2' || fail "ciel de SIM0 : $(cat "$W/sky.json" | cut -c1-400)"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["at"], "aucun instantané"
sats = d["sats"]
assert len(sats) >= 16, len(sats)
systems = {s["sys"] for s in sats}
assert {"G", "E", "C"} <= systems, systems
# GLONASS : le monde simulé ne diffuse la 1020 qu'autour de son toe ; les autres constellations
# ont toutes leurs éphémérides dans le flux, donc azimut et élévation.
with_el = [s for s in sats if s["el"] is not None]
missing = [s["sat"] for s in sats if s["el"] is None and s["sys"] != "R"]
assert not missing, missing
assert all(-5 <= s["el"] <= 90 and 0 <= s["az"] < 360 for s in with_el)
cnr = [v for s in sats for v in s["cnr"].values()]
assert cnr and all(20 <= v <= 60 for v in cnr), cnr[:5]
su = d["suite"]
assert su["bursts"] >= 20 and 0.8 <= su["cadence_s"] <= 1.2, su
assert "1077" in su["pattern"] or "1097" in su["pattern"], su["pattern"]
assert len(d["series"]) >= 1
# Document 10 : datation des époques (simulateur à la seconde ronde), phases, signaux.
assert su["epoch_grid_s"] == 1.0 and abs(su["epoch_off_grid_s"]) <= 0.0005, su
assert su["phases"] > 100 and su["half_cycles"] == 0, su
assert su["signals"] and all(len(c) == 3 for c in su["signals"]), su["signals"]
# Qualité par signal (seuils IGS) : multitrajet par bande, sauts, complétude.
q = su.get("sigqc")
assert q and q["epochs"] >= 20, q
# Le simulateur bruite le code à 0,3 m × k(élévation), k ≈ 4 à 10° : multitrajet RMS attendu entre
# 0,3 et 2 m selon les satellites bas de la minute. GLONASS : canal FDMA lu dans l'information
# étendue des MSM7 (depuis le 8/11), sans attendre la 1020 ; même plage attendue.
mp = {k: v for k, v in q["mp_rms_m"].items() if v is not None}
assert {"G1", "G2", "E1", "E5", "R1"} <= set(mp) and all(0.2 < v < 2.0 for v in mp.values()), q["mp_rms_m"]
assert q["slips_per_1000"] is not None and q["slips_per_1000"] < 5, q
assert q["completeness"] is not None and q["completeness"] > 0.9, q
EOF2
ok "ciel de SIM0 : $(python3 -c "import json; d=json.load(open('$W/sky.json')); print('%d satellites, élévations %d, suite « %s » à %.2f s, époques à %+.3f s de la seconde, %d signaux' % (len(d['sats']), sum(1 for s in d['sats'] if s['el'] is not None), d['suite']['pattern'], d['suite']['cadence_s'], d['suite']['epoch_off_grid_s'], len(d['suite']['signals'])))") ; $(python3 -c "import json; q=json.load(open('$W/sky.json'))['suite']['sigqc']; print('QC par signal : multitrajet G1 %.2f m, E1 %.2f m, %d sauts, complétude %.0f %%' % (q['mp_rms_m']['G1'], q['mp_rms_m']['E1'], q['slips'], 100*q['completeness']))")"

echo "== stations Decipede (contrat 16) : jeton de réseau, station vue, appairage, configuration, télémétrie"
R=$(api /decipede/network -X POST -H 'content-type: application/json' -d '{}') || fail "jeton de réseau Decipede"
DCP_URL=$(echo "$R" | json 'd["config_url"]')
DCP_TOKEN=$(echo "$DCP_URL" | sed -E 's#.*/decipede/([A-Za-z0-9]+)/config\.json#\1#')
[ ${#DCP_TOKEN} -eq 32 ] || fail "CONFIG_URL inattendue : $DCP_URL"
api /decipede/network | json 'd["configured"]' | has True || fail "état du réseau Decipede"
# Station inconnue, bon jeton : vue, pas associée (404 not_paired) ; mauvais jeton : 404 muet.
C=$(curl -s -o "$W/dcp.json" -w '%{http_code}' "localhost:$PORT_H/api/v1/decipede/$DCP_TOKEN/config.json?b=E66138528B3C6F2A")
[ "$C" = 404 ] && grep -q not_paired "$W/dcp.json" || fail "station inconnue : $C $(cat "$W/dcp.json")"
C=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/decipede/MauvaisJeton0000000000000000000/config.json?b=e66138528b3c6f2a")
[ "$C" = 404 ] || fail "mauvais jeton : $C"
api /decipede/seen | json 'd[0]["hardware_id"]' | has e66138528b3c6f2a || fail "station vue absente"
ok "Decipede : jeton de réseau émis une fois, station inconnue vue (404 not_paired), mauvais jeton muet"
api /bases -H 'content-type: application/json' -d '{"mountpoint":"DCP0","lat":45.02,"lon":3.01,"identifier":"station Decipede simulee"}' | json 'd["mountpoint"]' | has DCP0 || fail "base DCP0"
api /bases/DCP0 -X PATCH -H 'content-type: application/json' -d '{"decipede_id":"e66138528b3c6f2a","decipede":{"signal_group":3,"tilt_alarm_deg":0.5}}' | json 'd["decipede_id"]' | has e66138528b3c6f2a || fail "appairage DCP0"
api /decipede/seen | json 'len([s for s in d if s["hardware_id"] == "e66138528b3c6f2a"])' | has '^0$' || fail "station encore listée comme non associée"
C=$(curl -s -D "$W/dcp.h" -o "$W/dcp.json" -w '%{http_code}' "localhost:$PORT_H/api/v1/decipede/$DCP_TOKEN/config.json?b=e66138528b3c6f2a")
[ "$C" = 200 ] || fail "configuration Decipede : $C $(cat "$W/dcp.json")"
python3 - "$W/dcp.json" "$DCP_TOKEN" <<'EOF2' || fail "contenu de la configuration : $(cut -c1-400 "$W/dcp.json")"
import json, os, sys
c = json.load(open(sys.argv[1]))
assert os.path.getsize(sys.argv[1]) < 4096
assert c["ntrip_mountpoint"] == "DCP0" and c["ntrip_user"] == "DCP0" and len(c["ntrip_password"]) >= 12, c
assert c["ntrip_server"] == "127.0.0.1" and c["ntrip_port"] == int(os.environ["CASTER_PORT"]), c
assert c["base_mode"] == "time" and c["base_duration"] == 300, c
assert c["signal_group"] == 3 and c["rtcm_interval"] == 1, c
assert sys.argv[2] in c["telemetry_url"] and c["telemetry_url"].endswith("?b=e66138528b3c6f2a"), c
assert "firmware_url" not in c, c
EOF2
ETAG=$(grep -i '^etag:' "$W/dcp.h" | tr -d '\r' | cut -d' ' -f2)
C=$(curl -s -o /dev/null -w '%{http_code}' -H "If-None-Match: $ETAG" "localhost:$PORT_H/api/v1/decipede/$DCP_TOKEN/config.json?b=e66138528b3c6f2a")
[ "$C" = 304 ] || fail "ETag : $C"
# Le firmware joint le hub en HTTPS (écouteur TLS, AC du hub) ; le HTTP n'est servi qu'à la boucle
# locale (le refus hors boucle locale est couvert par les tests unitaires de api::decipede).
curl -fsS --cacert "$W/ca-recue.pem" "https://127.0.0.1:$PORT_T/api/v1/decipede/$DCP_TOKEN/config.json?b=e66138528b3c6f2a" \
  | json 'd["ntrip_mountpoint"]' | has DCP0 || fail "configuration Decipede en HTTPS"
# Référence connue → mode fixed avec la coordonnée du hub.
api /bases/DCP0 -X PATCH -H 'content-type: application/json' -d '{"ref_x":4510419.0,"ref_y":236980.0,"ref_z":4489260.0}' > /dev/null || fail "référence DCP0"
curl -fsS "localhost:$PORT_H/api/v1/decipede/$DCP_TOKEN/config.json?b=e66138528b3c6f2a" | json 'd["base_mode"] == "fixed" and abs(d["base_lat"] - 45.02) < 0.01 and abs(d["base_lon"] - 3.01) < 0.01' | has True || fail "configuration avec référence"
api /bases/DCP0 | json 'd["decipede_served"]["base_mode"]' | has fixed || fail "configuration servie absente de la fiche"
ok "Decipede : configuration servie (< 4 Kio, identifiants de source, ETag/304, en HTTPS avec l'AC du hub), puis en mode fixed avec la référence du hub"
TS=$(date -u +%s)
C=$(curl -s -o "$W/dcp-t.json" -w '%{http_code}' -X POST -H 'content-type: application/json' "localhost:$PORT_H/api/v1/decipede/$DCP_TOKEN/telemetry?b=e66138528b3c6f2a" \
  -d "{\"hw\":\"w5500-evb-pico2\",\"fw\":\"1.2.0\",\"um980_fw\":\"R4.10Build11833\",\"ts\":$TS,\"temperature\":41.5,\"humidity\":38,\"agc_l1\":61,\"agc_l2\":58,\"agc_l5\":57,\"rms_max_delta\":0.02,\"pitch_delta\":0.9,\"roll_delta\":-0.1,\"pps\":false,\"rtk_stat\":\"base\",\"gnss_resets\":0}")
[ "$C" = 202 ] || fail "télémétrie Decipede : $C $(cat "$W/dcp-t.json")"
python3 -c "import json,sys; d=json.load(open('$W/dcp-t.json')); c=[f['code'] for f in d['findings']]; assert d['accepted'] and not d['replayed'] and c==['antenna_tilt_changed','pps_lost'], d" || fail "constats Decipede : $(cat "$W/dcp-t.json")"
curl -s -X POST -H 'content-type: application/json' "localhost:$PORT_H/api/v1/decipede/$DCP_TOKEN/telemetry?b=e66138528b3c6f2a" -d "{\"ts\":$TS,\"pps\":true}" | json 'd["replayed"]' | has True || fail "rejeu de télémétrie"
ok "Decipede : télémétrie rangée comme celle d'une station, constats antenna_tilt_changed et pps_lost, rejeu marqué"
api /bases/DCP0 -X DELETE > /dev/null || true

echo "== « Demander à l’assistant IA » et serveur MCP"
# Sans clé d'API : budget lisible, demande refusée proprement et journalisée (jamais d'appel).
api /ai/budget | json 'd["configured"] is False and d["budget"]["monthly_eur"] > 0' | has True || fail "budget IA"
code=$(curl -s -o "$W/ai-ask.json" -w '%{http_code}' -X POST "localhost:$PORT_H/api/v1/ai/ask" -H "authorization: Bearer $TOKEN" -H 'content-type: application/json' -d '{"question":"Pourquoi CT01 perd-elle son fix ?","mountpoint":"CT01"}')
[ "$code" = 409 ] && grep -q "ANTHROPIC_API_KEY" "$W/ai-ask.json" || fail "demande sans clé : HTTP $code $(cut -c1-200 "$W/ai-ask.json")"
api /ai/requests | json 'd["requests"][0]["status"]' | has refused || fail "journal des demandes IA"
# Serveur MCP : initialisation, liste des outils, appel de `brief` avec un jeton d'agent.
AGENT=$(api /agents -X POST -H 'content-type: application/json' -d '{"name":"mcp e2e","missions":"essai","expires_days":1}' | json 'd["token"]')
printf '%s\n%s\n%s\n' '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}' '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"brief","arguments":{}}}' \
  | HUB_URL="http://127.0.0.1:$PORT_H" RTKC_TOKEN="$AGENT" "$HB/rtkc-mcp" > "$W/mcp.out" 2> "$W/mcp.err" || fail "rtkc-mcp : $(cat "$W/mcp.err")"
python3 - "$W/mcp.out" <<'EOF2' || fail "serveur MCP : $(cut -c1-300 "$W/mcp.out")"
import json, sys
lines = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
assert lines[0]["result"]["serverInfo"]["name"] == "rtkc", lines[0]
names = {t["name"] for t in lines[1]["result"]["tools"]}
assert {"brief", "sky", "propose"} <= names, names
call = lines[2]["result"]
assert not call.get("isError"), call
brief = json.loads(call["content"][0]["text"])
assert any(b["mountpoint"] == "CT01" for b in brief["bases"]), brief["bases"]
EOF2
ok "« Demander à l’assistant IA » refusée sans clé et journalisée ; serveur MCP : brief lu avec un jeton d'agent"

echo "== PPK : journal d'un rover en vol et base archivée"
# Un « rover » simulé (monde cohérent avec SIM0 : mêmes satellites) tourne sur un cercle de 20 m
# à 120 m de SIM0, publie son flux sur le caster sous RVR0 ; on l'enregistre 90 s, puis on dépose
# le journal au service PPK pour la base SIM0 : positions par ligne de base, sur le cercle.
PW_RVR=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"RVR0","lat":45.001,"lon":3.0,"identifier":"rover simule (PPK)"}' | json 'd["source_credentials"]["password"]')
"$HB/gnss-sim" world 127.0.0.1 $PORT_C RVR0 "$PW_RVR" lat=45.001 lon=3.0 h=505 systems=GERC t0=$T0 rcv_seed=9 clk_us=12 motion=circle:20:60 > "$W/rvr0.log" 2>&1 & PIDS+=($!)
sleep 8
"$HB/gnss-ppp" record 127.0.0.1 $PORT_C RVR0 1.5 "$W/rover-log.rtcm3" > "$W/record.log" 2>&1 || fail "enregistrement du rover : $(tail -2 "$W/record.log")"
[ "$(stat -c %s "$W/rover-log.rtcm3")" -gt 20000 ] || fail "journal du rover trop court"
sleep 5  # l'archive horaire de SIM0 rattrape la fin de l'enregistrement
R=$(ADMIN_JWT="$TOKEN" python3 "$ROOT/scripts/rover-ppk-check.py" "http://127.0.0.1:$PORT_H" SIM0 "$W/rover-log.rtcm3" 45.001 3.0 20) || fail "service PPK : $R"
ok "PPK : $R"

echo "== flux d'éphémérides du réseau (EPH)"
# gnss-qc publie sur le caster les éphémérides des bases suivies : celles de SIM0, SIM1 et SIM2
# (bases simulées, éphémérides vraies), dédoublonnées.
EPH_N=$(python3 - <<PY
import socket, time
s = socket.create_connection(("127.0.0.1", $PORT_C), timeout=5)
s.sendall(b"GET /EPH HTTP/1.1\r\nHost: x\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP e2e\r\nAuthorization: Basic ZTJlOmUyZQ==\r\n\r\n")
buf = b""; end = time.time() + 40
while time.time() < end:
    try: d = s.recv(65536)
    except socket.timeout: continue
    if not d: break
    buf += d
    if buf.count(b"\xd3") > 8 and time.time() > end - 30: break
# en-tête puis blocs ; on compte les trames RTCM d'éphémérides par leur numéro de message
i = buf.find(b"\r\n\r\n"); body = buf[i+4:] if i >= 0 else b""
types = set()
j = 0
while True:
    j = body.find(b"\xd3", j)
    if j < 0 or j + 5 > len(body): break
    ln = ((body[j+1] & 3) << 8) | body[j+2]
    if j + 6 + ln <= len(body):
        t = (body[j+3] << 4) | (body[j+4] >> 4)
        if 1019 <= t <= 1046: types.add(t)
        j += 6 + ln
    else: j += 1
print(len(types), ",".join(str(t) for t in sorted(types)))
PY
)
set -- $EPH_N
[ "${1:-0}" -ge 1 ] || fail "flux EPH : aucune éphéméride reçue ($EPH_N)"
ok "flux EPH servi par le caster : $1 types d'éphémérides ($2)"

if command -v psql >/dev/null; then
  # Document 11 : constats du flux suivis chaque minute, advice_changed pour chaque constat présent.
  for _ in $(seq 1 12); do
    N=$(psql "$DATABASE_URL" -tAc "SELECT count(*) FROM station_advice_state")
    [ "${N:-0}" -ge 1 ] && break
    sleep 5
  done
  [ "${N:-0}" -ge 1 ] || fail "constats du flux non suivis (station_advice_state vide)"
  M=$(psql "$DATABASE_URL" -tAc "SELECT count(*) FROM station_advice_state a WHERE a.codes <> '{}'::jsonb
        AND NOT EXISTS (SELECT 1 FROM station_events e WHERE e.mountpoint = a.mountpoint AND e.type = 'advice_changed')")
  [ "$M" = 0 ] || fail "constats sans événement advice_changed ($M bases)"
  ok "constats du flux suivis : $N bases, $(psql "$DATABASE_URL" -tAc "SELECT count(*) FROM station_events WHERE type = 'advice_changed'") événements advice_changed"
fi
# Position absolue : antenne réelle, repère, levé (enregistrement court), adoption refusée sans résultat.
api /bases/SIM1 -X PATCH -H 'content-type: application/json' -d '{"antenna_real":"trm59800.00","arp_height_m":1.25,"ref_frame":"RGF93 v2b"}' \
  | json 'd["antenna_real"], d["arp_height_m"], d["ref_frame"]' > "$W/ant.txt" || fail "antenne réelle"
has -q 'trm59800.00 1.25 ETRF2000' "$W/ant.txt" || fail "antenne réelle : $(cat "$W/ant.txt")"
code=$(curl -s -o /dev/null -w '%{http_code}' -X PATCH "localhost:$PORT_H/api/v1/bases/SIM1" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"ref_frame":"NAD83"}')
[ "$code" = 400 ] || fail "repère inconnu accepté ($code)"
SV=$(api /bases/SIM0/surveys -H 'content-type: application/json' -d '{"hours":0.02}' | json 'd["id"]') || fail "levé absolu"
code=$(curl -s -o /dev/null -w '%{http_code}' "localhost:$PORT_H/api/v1/bases/SIM0/surveys" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"hours":1}')
[ "$code" = 409 ] || fail "second levé simultané accepté ($code)"
for _ in $(seq 1 30); do
  S=$(api /bases/SIM0/surveys | json '[s for s in d["surveys"] if s["id"]=='"$SV"'][0]["status"]')
  [ "$S" = waiting_products ] && break; sleep 5
done
[ "$S" = waiting_products ] || fail "levé : enregistrement non terminé ($S)"
api /bases/SIM0/surveys | json '[s for s in d["surveys"] if s["id"]=='"$SV"'][0]' > "$W/sv.json"
python3 -c "import json,ast; s=ast.literal_eval(open('$W/sv.json').read()); assert s['bytes'] > 1000, s" || fail "levé : rien d'enregistré $(cat "$W/sv.json")"
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST "localhost:$PORT_H/api/v1/surveys/$SV/adopt" -H "authorization: Bearer $TOKEN" \
  -H 'content-type: application/json' -d '{"point":"arp"}')
[ "$code" = 400 ] || fail "adoption d'un levé sans résultat ($code)"
api "/surveys/$SV/cancel" -X POST >/dev/null || fail "annulation du levé"
ok "position absolue : antenne réelle et repère, levé enregistré ($(python3 -c "import ast; print(ast.literal_eval(open('$W/sv.json').read())['bytes'])") octets) puis annulé"
api /monitoring > "$W/mon.json" || fail "monitoring"
python3 - "$W/mon.json" <<'EOF2' || fail "monitoring : $(head -c 400 "$W/mon.json")"
import json, sys
d = {b["mountpoint"]: b for b in json.load(open(sys.argv[1]))}
b = d["SIM0"]
assert b["followed"] and b["n_sats"] > 0 and b["n_geo"] > 0 and b["by_sys"], b
assert b["pattern"] and b["cadence_s"], b
EOF2
ok "monitoring : $(python3 -c "import json; l=json.load(open('$W/mon.json')); print('%d bases, %d suivies, %d avec ciel' % (len(l), sum(1 for b in l if b['followed']), sum(1 for b in l if (b['n_geo'] or 0) > 0)))")"
api /stats/rtcm > "$W/rtcm.json" || fail "statistiques RTCM"
python3 -c "import json,sys; d=json.load(open('$W/rtcm.json')); assert d['bases'] >= 2, d['bases']; assert 'G' in d['cnr_by_elevation'], d; assert d['patterns'], d" || fail "statistiques RTCM : $(cut -c1-300 "$W/rtcm.json")"
ok "analyse globale RTCM : $(python3 -c "import json; d=json.load(open('$W/rtcm.json')); print('%d bases, suites %s' % (d['bases'], [p['pattern'] for p in d['patterns']][:3]))")"

# ZWD de la base fixée dans le champ régional, une fois convergé (vrai : 0,12 ± 0,02 m). Le PPP de
# SIM0 a pu repartir quand sa référence a changé (réseau) : jusqu'à 6 min d'attente.
for _ in $(seq 1 72); do
  api /ssr | json 'd["state"]["atmo"] is not None and d["state"]["atmo"].get("zwd_m") is not None' | has True && break
  sleep 5
done
api /ssr > "$W/ssr-zwd.json"
python3 - "$W/ssr-zwd.json" <<'EOF2' || fail "ZWD du champ régional : $(python3 -c "import json; print(json.load(open('$W/ssr-zwd.json'))['state'].get('atmo'))" | cut -c1-500)"
import json, sys
a = json.load(open(sys.argv[1]))["state"]["atmo"]
assert a and a.get("zwd_m") is not None, a
assert 0.08 < a["zwd_m"] < 0.16 and a["zwd_sigma_m"] <= 0.03, a
EOF2
ok "ZWD du champ régional : $(python3 -c "import json; a=json.load(open('$W/ssr-zwd.json'))['state']['atmo']; print('%.3f m (σ %.3f, %d base)' % (a['zwd_m'], a['zwd_sigma_m'], a['zwd_stations']))")"

api /ssr -X PATCH -H 'content-type: application/json' -d '{"enabled":false}' >/dev/null
for _ in $(seq 1 12); do
  api /ssr | json 'd["state"]["status"]' | has disabled && break
  sleep 5
done
api /ssr | json 'd["state"]["status"]' | has disabled || fail "arrêt de la combinaison : $(api /ssr | json 'd["state"]["status"]')"
ok "combinaison arrêtée proprement"

echo "== mouvement rapide (hub) : SIM3 glisse de 5 cm, vue seconde par seconde depuis ses voisines"
# La première liaison qui voit le saut ouvre un avertissement (« coupable : l'une ou l'autre ») ;
# la seconde le relève en critique en désignant SIM3. Sur un exécuteur chargé, la seconde liaison
# peut fixer quelques dizaines de secondes plus tard : on attend la confirmation, pas la première
# alerte (échecs du 10/11 sur quatre PR : avertissement lu avant la seconde liaison).
for _ in $(seq 1 120); do
  psql "$DATABASE_URL" -tAc "SELECT count(*) FROM alerts WHERE key = 'rtk:motion:SIM3' AND level = 'critical'" | has -x '[1-9][0-9]*' && break
  sleep 5
done
psql "$DATABASE_URL" -tAc "SELECT level || '|' || message || '|' || data::text FROM alerts WHERE key = 'rtk:motion:SIM3' ORDER BY id DESC LIMIT 1" > "$W/motion.txt"
python3 - "$W/motion.txt" <<'EOF2' || fail "mouvement rapide de SIM3 : $(cat "$W/motion.txt") $(psql "$DATABASE_URL" -tAc "SELECT row_to_json(l) FROM base_rtk_links l WHERE mountpoint = 'SIM3'" | cut -c1-400)"
import json, sys
t = open(sys.argv[1]).read().strip()
level, msg, data = t.split("|", 2)
d = json.loads(data)
assert "SIM3" in msg, msg
# Vue par ses deux voisines (liaisons gardées tant qu'elles fixent : le rover RVR0, arrivé juste
# avant le glissement, ne les remplace plus) : SIM3 désignée, alerte critique.
assert level == "critical" and d["culprit"] == "base", (level, d)
j = d["jump_enu_m"]; assert abs(j[0] - 0.05) < 0.015 and abs(j[1]) < 0.015, j
EOF2
ok "mouvement rapide : alerte $(cut -d'|' -f1 "$W/motion.txt" | tr -d ' ') sur SIM3 ($(cut -d'|' -f2 "$W/motion.txt" | cut -c1-150)…)"

echo "== changement de la clé de publication (contrat 17, § 17.7 bis) : déclaration, re-signature, événement"
OLDK=$(curl -fsS "localhost:$PORT_H/api/v1/meta" | json 'd["update_signing_key"]')
# Sans confirmation explicite : refusé (la Station ne suit pas encore la chaîne).
CODE=$(curl -s -o "$W/rot-refus.json" -w '%{http_code}' -X POST "localhost:$PORT_H/api/v1/updates/signing-key/rotate" -H "authorization: Bearer $TOKEN" -H 'content-type: application/json' -d '{"reason":"essai e2e"}')
[ "$CODE" = 409 ] && [ "$(curl -fsS "localhost:$PORT_H/api/v1/meta" | json 'd["update_signing_key"]')" = "$OLDK" ] || fail "changement de clé sans confirmation : HTTP $CODE"
api /updates/signing-key/rotate -H 'content-type: application/json' -d '{"reason":"essai e2e","force":true}' > "$W/rot.json" || fail "changement de clé : $(cat "$W/rot.json")"
curl -fsS "localhost:$PORT_H/api/v1/meta" > "$W/rot-meta.json"
curl -fsS "localhost:$PORT_H/api/v1/updates/releases/$REL_OK/signed.json" -H "authorization: Bearer $TOKEN" > "$W/rot-rel.json" || fail "manifeste après changement de clé"
psql "$DATABASE_URL" -tAc "SELECT json_agg(json_build_object('m', manifest, 's', signature)) FROM receiver_firmwares" > "$W/rot-fw.json"
psql "$DATABASE_URL" -tAc "SELECT count(*) FROM station_events WHERE type = 'update_key_rotation'" > "$W/rot-ev.txt"
python3 - "$W" "$OLDK" <<'EOF2' || fail "changement de clé : vérification"
import base64, json, os, subprocess, sys, tempfile
w, oldk = sys.argv[1], sys.argv[2]
canon = lambda v: json.dumps(v, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()
def ok(key, msg, sig):
    # Vérification indépendante du hub : openssl, clé Ed25519 brute mise en SPKI.
    raw = base64.b64decode(key.split(":", 1)[1]); der = bytes.fromhex("302a300506032b6570032100") + raw
    with tempfile.TemporaryDirectory() as d:
        open(f"{d}/p.pem", "w").write("-----BEGIN PUBLIC KEY-----\n" + base64.b64encode(der).decode() + "\n-----END PUBLIC KEY-----\n")
        open(f"{d}/m", "wb").write(msg); open(f"{d}/s", "wb").write(base64.b64decode(sig.split(":", 1)[1]))
        return subprocess.run(["openssl", "pkeyutl", "-verify", "-pubin", "-inkey", f"{d}/p.pem", "-rawin",
                               "-in", f"{d}/m", "-sigfile", f"{d}/s"], capture_output=True).returncode == 0
r = json.load(open(f"{w}/rot.json")); meta = json.load(open(f"{w}/rot-meta.json"))
newk = meta["update_signing_key"]
assert newk != oldk and r["old_key"] == oldk and r["new_key"] == newk, (oldk, newk, r)
chain = meta["update_key_rotations"]; last = chain[-1]; s = last["statement"]
assert s["kind"] == "rtkc-update-key-rotation" and s["old_key"] == oldk and s["new_key"] == newk, last
assert s["hub_instance_id"] == meta["hub_instance_id"] and s["seq"] == len(chain), last
assert ok(oldk, canon(s), last["signature_old"]) and ok(newk, canon(s), last["signature_new"]), "signatures de la déclaration"
assert not ok(newk, canon(s), last["signature_old"]), "la signature de l'ancienne clé passe avec la nouvelle"
rel = json.load(open(f"{w}/rot-rel.json"))
assert ok(newk, canon(rel["manifest"]), rel["signature"]) and not ok(oldk, canon(rel["manifest"]), rel["signature"]), "version non re-signée"
fws = json.loads(open(f"{w}/rot-fw.json").read() or "[]") or []
assert fws and all(ok(newk, canon(f["m"]), f["s"]) for f in fws), "firmwares non re-signés"
assert r["releases_resigned"] >= 2 and r["firmwares_resigned"] == len(fws) and r["bases_notified"] >= 10, r
assert int(open(f"{w}/rot-ev.txt").read()) == r["bases_notified"], "événements update_key_rotation"
EOF2
api /updates/releases | json 'd["key_changes"] >= 1 and d["key_changed_at"] is not None and d["signing_key"] != "'"$OLDK"'"' | has True || fail "historique des changements de clé dans la liste des versions"
ok "changement de la clé de publication : déclaration signée par l'ancienne et la nouvelle clé (vérifiée par openssl), chaîne dans /meta, versions et firmwares re-signés, $(json 'd["bases_notified"]' < "$W/rot.json") bases averties"

echo "== liaison Station ↔ Hub : appairage (même code, mauvais code, refus, expiration, rejeu), AC épinglée, garde du tunnel, coupure et retour"
# Vraie Station (station-core) et vrai hub dans un même programme d'essai, sur la boucle locale.
# Les essais d'appairage complet créent puis suppriment une base PostgreSQL à côté de celle de
# l'essai : ils ne sont lancés que si le rôle de DATABASE_URL peut créer une base.
if [ "$E2E_HUB" = c ]; then
  # Essai Rust qui lie le hub Rust comme bibliothèque : rien à essayer avec le hub C. L'appairage et
  # la première diffusion d'une vraie Station avec le hub C : « make -C c/rtkc-hub
  # essai-appairage-station » (chaque semaine, c23-preuves.yml).
  echo "  SAUTÉ liaison Station ↔ Hub (cargo test liaison_station) : hub C essayé ; voir make essai-appairage-station"
elif [ "$(psql "$DATABASE_URL" -tAc "SELECT rolcreatedb OR rolsuper FROM pg_roles WHERE rolname = current_user" 2>/dev/null)" = t ]; then
  (cd "$ROOT" && env -u HUB_ANTEX -u STATION_ANTEX_EXPECTED PAIRING_TEST_DATABASE_URL="$DATABASE_URL" cargo test -q -p rtkc-hub --test liaison_station -- --include-ignored) \
    > "$W/liaison-station.log" 2>&1 || fail "liaison Station ↔ Hub : $(grep -E -A2 'panicked|FAILED' "$W/liaison-station.log" | head -20)"
  ok "liaison Station ↔ Hub : $(grep -Eo '[0-9]+ passed' "$W/liaison-station.log" | tail -n 1 | cut -d' ' -f1) essais, dont l'appairage complet, le refus, l'expiration et les rejeux sur une base jetable"
else
  (cd "$ROOT" && env -u HUB_ANTEX -u STATION_ANTEX_EXPECTED cargo test -q -p rtkc-hub --test liaison_station) \
    > "$W/liaison-station.log" 2>&1 || fail "liaison Station ↔ Hub : $(grep -E -A2 'panicked|FAILED' "$W/liaison-station.log" | head -20)"
  ok "liaison Station ↔ Hub : $(grep -Eo '[0-9]+ passed' "$W/liaison-station.log" | tail -n 1 | cut -d' ' -f1) essais sans base ; appairage complet non lancé (le rôle PostgreSQL ne peut pas créer de base jetable)"
fi

echo "== pages du back-office rendues par un navigateur (Chrome sans écran, s'il est installé)"
# Hub C : « / » mène à Vigie et l'ancien back-office n'est plus servi (écart voulu, banc/ecarts_c.json
# « interface (index.html) ») : mêmes contrôles sur les pages Vigie (--vigie).
PAGES_VIGIE=(); if [ "$E2E_HUB" = c ]; then PAGES_VIGIE=(--vigie); fi
HUB_TOKEN="$TOKEN" python3 "$ROOT/scripts/pages-check.py" "${PAGES_VIGIE[@]}" "http://localhost:$PORT_H" > "$W/pages.txt" 2>&1 || fail "$(cat "$W/pages.txt")"
ok "$(tail -n 1 "$W/pages.txt")"

# Repli de la VRS vers la base la plus proche (scripts/e2e-repli-vrs.sh, à 30 s puis à 1 Hz) : environ 11 minutes,
# donc à la demande seulement (E2E_REPLI=1) et à l'intégration, pas à chaque poussée.
if [ "${E2E_REPLI:-0}" = 1 ]; then
  (cd "$ROOT" && cargo build -q -p gnss-vrs) || fail "construction de gnss-vrs"
  # Réseau simulé : gnss-sim du hub essayé (E2E_HUB=c : mh-gnss-sim, déjà optimisé, -O2).
  E2E_BIN="$B" E2E_SIM="$HB/gnss-sim" bash "$ROOT/scripts/e2e-repli-vrs.sh" || fail "repli de la VRS vers la base la plus proche"
  # À 1 Hz rejoué 60 fois plus vite, le service compilé en mode test prend des minutes de retard
  # (mesuré le 20/11 : 830 s de données) : cet essai-là tourne avec les programmes optimisés.
  (cd "$ROOT" && cargo build -q --release -p gnss-vrs) || fail "construction optimisée de gnss-vrs"
  SIM_OPT="$HB/gnss-sim"
  if [ "$E2E_HUB" = rust ]; then
    (cd "$ROOT" && cargo build -q --release -p rtkc-hub --bin gnss-sim) || fail "construction optimisée de gnss-sim"
    SIM_OPT="$ROOT/target/release/gnss-sim"
  fi
  E2E_BIN="$ROOT/target/release" E2E_SIM="$SIM_OPT" E2E_REPLI_PAS=1 bash "$ROOT/scripts/e2e-repli-vrs.sh" || fail "repli de la VRS à 1 Hz"
fi

echo "== essai de bout en bout réussi"
