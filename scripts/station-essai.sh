#!/usr/bin/env bash
# Essai de Station de RTK Community sans matériel, en boucle locale :
#   simulateur → caster (fork) → station (relais NTRIP) → caster → lecture du point de montage.
# Vérifie : position et identifiant déclarés réécrits, règles de reconnexion du document 7
# (409 point occupé, mot de passe refusé, point inconnu, coupure du caster), entrée de secours et
# serveur TCP et bascule entre deux sources sur la Station C.
# Aucun accès réseau extérieur, aucun récepteur, aucune coordonnée réelle (positions fictives).
#
#   ./scripts/station-essai.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
W="$(mktemp -d /tmp/station-essai.XXXX)"
B="$ROOT/target/debug"
PORT_C=13101
PIDS=()
CASTER_PID=
cleanup() { for p in "${PIDS[@]}" $CASTER_PID; do kill "$p" 2>/dev/null || true; done; }
trap cleanup EXIT
N_OK=0; N_KO=0
ok() { echo "  ok   $*"; N_OK=$((N_OK + 1)); }
ko() { echo "  ÉCHEC $*"; N_KO=$((N_KO + 1)); }

echo "== construction"
CASTER_BIN="$("$ROOT/scripts/caster-c23.sh")"  # caster C23 de la copie épinglée caster/
(cd "$ROOT" && cargo build -q -p rtkc-station --bin rtkc-station)
if [ -z "${STATION_C:-}" ]; then STATION_C="$("$ROOT/scripts/station-c23.sh")"; fi
unshare -rn python3 -I "$ROOT/scripts/essai-station-unique.py" "$STATION_C" || exit 1
# Bases simulées (world, source) : simulateur du hub C, mh-gnss-sim (sortie du Rust du hub, étape 6) ;
# STATION_ESSAI_SIM : un autre gnss-sim.
SIM="${STATION_ESSAI_SIM:-$ROOT/c/rtkc-hub/build/mh-gnss-sim}"
[ -n "${STATION_ESSAI_SIM:-}" ] || make -s -C "$ROOT/c/rtkc-hub" -j"$(nproc)" build/mh-gnss-sim > "$W/sim-construction.log" 2>&1 \
  || { tail -n 5 "$W/sim-construction.log"; exit 1; }

mkdir -p "$W/gen" "$W/secrets"
cp "$ROOT/deploy/caster/sourcetable.header" "$W/gen/sourcetable.dat"
# Le caster n'accepte une source que pour un point de montage de sa sourcetable.
for m in SIM SIM2 STA STAC NEUF NEUF2; do
  echo "STR;$m;$m;RTCM 3.3;1005(10),1077(1);2;GPS+GLO+GAL;ESSAI;XXX;10.00;20.00;0;0;essai;none;B;N;0;" >> "$W/gen/sourcetable.dat"
done
cat > "$W/gen/source.auth" <<EOF
admin:admin:essai-mapi
SIM:SIM:essai-sim
SIM2:SIM2:essai-sim2
STA:STA:essai-sta
STAC:STAC:essai-stac
NEUF:NEUF:essai-neuf
NEUF2:NEUF2:essai-neuf2
EOF
printf '127.0.0.1 -1\n' > "$W/gen/blocklist"; echo "# vide" > "$W/host.auth"
cat > "$W/caster.yaml" <<EOF
listen:
  - port: $PORT_C
    ip: 127.0.0.1
host_auth_file: $W/host.auth
blocklist_file: $W/gen/blocklist
source_auth_file: $W/gen/source.auth
sourcetable_file: $W/gen/sourcetable.dat
access_log: $W/access.log
log: $W/caster.log
log_level: INFO
admin_user: admin
EOF
printf 'essai-sta' > "$W/secrets/sta"; printf 'essai-stac' > "$W/secrets/stac"; printf 'mauvais' > "$W/secrets/faux"
chmod 600 "$W/secrets/"*

start_caster() {
  "$CASTER_BIN" -c "$W/caster.yaml" >> "$W/caster.out.log" 2>&1 &
  CASTER_PID=$!
  sleep 1
}

# station <nom> <port api> <binaire> : écrit $W/<nom>.toml au préalable.
station() {
  "$B/$3" --config "$W/$1.toml" > "$W/$1.log" 2>&1 & PIDS+=($!)
}
status() { curl -fsS "127.0.0.1:$1/api/status"; }
# attend que l'expression Python sur l'état soit vraie (délai en s)
wait_for() {
  local port=$1 expr=$2 delay=$3 t=0
  while [ "$t" -lt "$delay" ]; do
    if status "$port" 2>/dev/null | python3 -c "import json,sys; s=json.load(sys.stdin); p=s['pipelines'][0]; sys.exit(0 if ($expr) else 1)" 2>/dev/null; then
      return 0
    fi
    sleep 1; t=$((t + 1))
  done
  return 1
}

# Point de montage relayé : trame 1005/1006 lue sur le caster.
read_1005() {
  python3 - "$PORT_C" "$1" "${2:-1005}" <<'PY'
import socket, sys, time
port, mp, want = int(sys.argv[1]), sys.argv[2], int(sys.argv[3])
s = socket.create_connection(("127.0.0.1", port), timeout=5)
s.sendall(f"GET /{mp} HTTP/1.1\r\nHost: x\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP essai-station\r\n\r\n".encode())
buf = b""; end = time.time() + 25
def crc24q(d):
    c = 0
    for b in d:
        c ^= b << 16
        for _ in range(8):
            c <<= 1
            if c & 0x1000000: c ^= 0x1864CFB
    return c & 0xFFFFFF
def bits(p, start, n):
    v = 0
    for i in range(start, start + n):
        v = (v << 1) | ((p[i // 8] >> (7 - i % 8)) & 1)
    return v
def sbits(p, start, n):
    v = bits(p, start, n)
    return v - (1 << n) if v >> (n - 1) else v
while time.time() < end:
    try:
        d = s.recv(4096)
    except socket.timeout:
        continue
    if not d: break
    buf += d
    i = buf.find(b"\xd3")
    while 0 <= i < len(buf) - 6:
        ln = ((buf[i + 1] & 3) << 8) | buf[i + 2]
        if len(buf) < i + ln + 6: break
        fr = buf[i:i + ln + 6]
        if crc24q(fr[:-3]) == int.from_bytes(fr[-3:], "big"):
            p = fr[3:-3]
            t = bits(p, 0, 12)
            if want == 1005 and t in (1005, 1006):
                print(t, bits(p, 12, 12), sbits(p, 34, 38) / 1e4, sbits(p, 74, 38) / 1e4, sbits(p, 114, 38) / 1e4)
                sys.exit(0)
            if want == 1033 and t == 1033:
                n = bits(p, 24, 8)
                print(bytes(bits(p, 32 + 8 * k, 8) for k in range(n)).decode("latin1"))
                sys.exit(0)
            buf = buf[i + ln + 6:]
        else:
            buf = buf[i + 1:]
        i = buf.find(b"\xd3")
sys.exit(1)
PY
}

# Sources simulées (elles s'arrêtent si le caster s'arrête : relancées avec lui).
start_sims() {
  # SIM : monde physique (éphémérides et vraies mesures, pour la vue du ciel) ; SIM2 : flux synthétique.
  "$SIM" world 127.0.0.1 $PORT_C SIM essai-sim lat=10.0 lon=20.0 h=100 systems=GEC >> "$W/sim.log" 2>&1 & PIDS+=($!)
  "$SIM" source 127.0.0.1 $PORT_C SIM2 essai-sim2 10.0 20.0 100 >> "$W/sim2.log" 2>&1 & SIM2_PID=$!; PIDS+=($SIM2_PID)
  sleep 3
}

echo "== démarrage"
start_caster
start_sims

# Position déclarée fictive (océan) : 10,5° N, 20,5° E, 50 m.
cat > "$W/conv.toml" <<EOF
[station]
name = "Essai conviviale"
[api]
listen = "127.0.0.1:18091"
[[pipeline]]
id = "base"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM"
[pipeline.station]
station_id = 99
llh = [10.5, 20.5, 50.0]
antenna = "ESSAI-ANT"
antenna_pco_l1_neu_mm = [0.0, 0.0, 60.0]
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "STA"
user = "STA"
password_file = "secrets/sta"
# Second caster, convention Centipède : ADVNULLANTENNA, 1005 au centre de phase L1 (+60 mm).
[[pipeline.output]]
kind = "ntrip"
name = "centipede"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "STAC"
password_file = "secrets/stac"
antenna = "null"
drop_types = [1230]
EOF

echo "== édition conviviale : relais, position et identifiant déclarés"
station conv 18091 rtkc-station
if wait_for 18091 "p['outputs'][0]['state'] == 'connected' and p['outputs'][0]['frames_sent'] > 5" 40; then
  ok "source STA reliée au caster"
else
  ko "source STA non reliée : $(status 18091 | head -c 600)"
fi
if R=$(read_1005 STA); then
  set -- $R
  python3 -c "
import math,sys
a=6378137.0; f=1/298.257223563; e2=f*(2-f)
la,lo=map(math.radians,(10.5,20.5)); h=50.0
N=a/math.sqrt(1-e2*math.sin(la)**2)
x=(N+h)*math.cos(la)*math.cos(lo); y=(N+h)*math.cos(la)*math.sin(lo); z=(N*(1-e2)+h)*math.sin(la)
d=math.dist((x,y,z),($3,$4,$5))
sys.exit(0 if d < 0.001 and int($2)==99 else 1)" \
    && ok "1005 relue sur STA : position déclarée (écart < 1 mm) et identifiant 99" \
    || ko "1005 relue sur STA mais différente : type $1 id $2"
else
  ko "aucune 1005 lue sur STA"
fi
# Multi-casters : STAC (ADVNULLANTENNA) reçoit la 1005 au centre de phase L1 et une 1033 générique.
if wait_for 18091 "len(p['outputs']) == 2 and p['outputs'][1]['state'] == 'connected' and p['outputs'][1]['antenna'] == 'null'" 30; then
  ok "second caster (centipede) relié, antenne ADVNULLANTENNA"
else
  ko "second caster : $(status 18091 | head -c 600)"
fi
if R=$(read_1005 STAC); then
  set -- $R
  python3 -c "
import math,sys
a=6378137.0; f=1/298.257223563; e2=f*(2-f)
la,lo=map(math.radians,(10.5,20.5)); h=50.0
N=a/math.sqrt(1-e2*math.sin(la)**2)
x=(N+h)*math.cos(la)*math.cos(lo); y=(N+h)*math.cos(la)*math.sin(lo); z=(N*(1-e2)+h)*math.sin(la)
up=(math.cos(la)*math.cos(lo), math.cos(la)*math.sin(lo), math.sin(la))
d=($3-x, $4-y, $5-z); du=sum(d[i]*up[i] for i in range(3))
sys.exit(0 if abs(du-0.060) < 0.001 and math.dist((x,y,z),($3,$4,$5)) < 0.0615 else 1)" \
    && ok "1005 sur STAC : centre de phase L1 (ARP + 60 mm)" || ko "1005 sur STAC : $R"
else
  ko "aucune 1005 lue sur STAC"
fi
A1=$(read_1005 STA 1033 || true)
A2=$(read_1005 STAC 1033 || true)
[ "$A1" = "ESSAI-ANT" ] && [ "$A2" = "ADVNULLANTENNA" ] && ok "1033 : antenne réelle vers STA, ADVNULLANTENNA vers STAC" || ko "1033 : STA « $A1 », STAC « $A2 »"
status 18091 | python3 -c "import json,sys; p=json.load(sys.stdin)['pipelines'][0]; sys.exit(0 if p['obs']['position_source']=='declared' and p['rewritten']>0 else 1)" \
  && ok "état : position « declared », trames réécrites" || ko "état de la position inattendu"
curl -fsS 127.0.0.1:18091/api/config | python3 -c "import sys; t=sys.stdin.read(); sys.exit(1 if ('10.5' in t or 'secrets/sta' in t) else 0)" \
  && ok "/api/config sans coordonnée ni chemin de secret" || ko "/api/config expose une coordonnée ou un secret"
curl -fsS 127.0.0.1:18091/ | grep -q "Station de RTK Community" && ok "interface conviviale servie" || ko "interface"
if wait_for 18091 "sum(1 for x in p['sky'] if x['el'] is not None) >= 8" 60; then
  status 18091 | python3 -c "
import json,sys; p=json.load(sys.stdin)['pipelines'][0]; v=[x for x in p['sky'] if x['el'] is not None]
assert all(0 <= x['az'] < 360 and -5 <= x['el'] <= 90 and x['cnr'] for x in v), v[:3]
# Pas de coordonnée de la station dans la vue du ciel (azimut, élévation, C/N0 seulement).
assert p['sky_position'] == 'declared' and not any(k in x for x in p['sky'] for k in ('lat', 'lon', 'llh', 'ecef', 'position'))
print('%d satellites placés (%s)' % (len(v), ', '.join(sorted({x['sys'] for x in v}))))" > "$W/sky.txt" \
    && ok "vue du ciel : $(cat "$W/sky.txt"), d'après les éphémérides du flux et la position déclarée" \
    || ko "vue du ciel incohérente : $(status 18091 | head -c 300)"
else
  ko "vue du ciel : aucun satellite placé : $(status 18091 | python3 -c "import json,sys; p=json.load(sys.stdin)['pipelines'][0]; print(p['sky'][:3], p['sky_position'])")"
fi

echo "== document 7 : point de montage occupé (409)"
sed -e 's/18091/18092/' -e 's/Essai conviviale/Essai doublon/' "$W/conv.toml" > "$W/dup.toml"
station dup 18092 rtkc-station
wait_for 18092 "p['outputs'][0]['state'] == 'conflict'" 30 \
  && ok "seconde source sur STA : état conflict (409), nouvel essai ≥ 15 s" || ko "409 non reconnu : $(status 18092 | head -c 400)"
status 18092 | python3 -c "
import json,sys; s=json.load(sys.stdin); o=s['pipelines'][0]['outputs'][0]
sys.exit(0 if (o['next_retry_ms'] or 0) - s['now_ms'] > 10000 else 1)" && ok "délai avant reprise après 409 ≥ 10 s restants" || ko "délai 409 trop court"
kill "${PIDS[-1]}"; unset 'PIDS[-1]'

echo "== document 7 : mot de passe refusé"
sed -e 's/18091/18093/' -e 's#secrets/sta#secrets/faux#' "$W/conv.toml" > "$W/bad.toml"
station bad 18093 rtkc-station
wait_for 18093 "p['outputs'][0]['state'] == 'auth_refused'" 30 \
  && ok "mot de passe refusé : boucle arrêtée (auth_refused)" || ko "refus non reconnu : $(status 18093 | head -c 400)"
status 18093 | python3 -c "
import json,sys; s=json.load(sys.stdin); o=s['pipelines'][0]['outputs'][0]
sys.exit(0 if (o['next_retry_ms'] or 0) - s['now_ms'] > 550000 else 1)" && ok "nouvel essai dans ~10 min" || ko "délai après refus incorrect"
grep -q "essai-sta\|mauvais" "$W/bad.log" "$W/conv.log" && ko "un mot de passe apparaît dans un journal" || ok "aucun mot de passe dans les journaux"
kill "${PIDS[-1]}"; unset 'PIDS[-1]'

echo "== document 7 : point de montage inconnu"
sed -e 's/18091/18094/' -e 's/mountpoint = "STA"/mountpoint = "INCONNU"/' "$W/conv.toml" > "$W/nf.toml"
station nf 18094 rtkc-station
if wait_for 18094 "p['outputs'][0]['state'] in ('not_found','auth_refused')" 30; then
  S=$(status 18094 | python3 -c "import json,sys; print(json.load(sys.stdin)['pipelines'][0]['outputs'][0]['state'])")
  ok "point inconnu : le caster répond comme à un refus d'accès (état $S, pas de boucle rapide)"
else
  ko "point inconnu : $(status 18094 | head -c 400)"
fi
kill "${PIDS[-1]}"; unset 'PIDS[-1]'

echo "== document 7 : coupure du caster"
kill "$CASTER_PID"; wait "$CASTER_PID" 2>/dev/null || true
wait_for 18091 "p['outputs'][0]['state'] in ('retry','waiting_data','connecting')" 40 \
  && ok "coupure vue : la source attend ou réessaie" || ko "coupure non vue"
start_caster
start_sims
wait_for 18091 "p['outputs'][0]['state'] == 'connected' and p['outputs'][0]['sessions'] >= 2" 90 \
  && ok "reprise après le retour du caster (nouvelle session)" || ko "pas de reprise : $(status 18091 | head -c 500)"

echo "== Station C : entrée de secours et serveur TCP"
cat > "$W/secours.toml" <<EOF
[station]
name = "Essai secours"
auto_receivers = false
[api]
listen = "127.0.0.1:18095"
[[pipeline]]
id = "secours"
failover_after_s = 5
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM2"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "SIM"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:15096"
EOF
if "$STATION_C" --check --config "$W/secours.toml" > "$W/check.log" 2>&1; then
  ok "deux entrées directes acceptées par la Station"
else
  ko "configuration de secours refusée : $(head -c 400 "$W/check.log")"
  exit 1
fi
"$STATION_C" --config "$W/secours.toml" > "$W/secours.log" 2>&1 & PIDS+=($!)
wait_for 18095 "p['active_input'] == 0 and p['outputs'][0]['state'] == 'listening'" 30 \
  && ok "entrée principale SIM2 active, serveur TCP à l'écoute" || ko "secours : $(status 18095 | head -c 400)"
N_TCP=$(python3 - <<'PY'
import socket, time
s = socket.create_connection(("127.0.0.1", 15096), timeout=2)
n, frames, end = 0, 0, time.time() + 6
buf = b""
while time.time() < end:
    try:
        d = s.recv(4096)
    except socket.timeout:
        continue
    if not d:
        break
    n += len(d); buf += d
print(n, buf.count(b"\xd3\x00"))
PY
)
set -- $N_TCP
[ "${1:-0}" -ge 200 ] && ok "serveur TCP : $1 octets reçus en 6 s" || ko "serveur TCP : ${1:-0} octet reçu"
kill "$SIM2_PID"
wait_for 18095 "p['active_input'] == 1 and p['switches'] >= 1" 60 \
  && ok "SIM2 coupée : bascule sur l'entrée de secours SIM" || ko "pas de bascule : $(status 18095 | head -c 400)"
curl -fsS 127.0.0.1:18095/vigie/accueil.html | grep -F '<title>RTKC Station — État</title>' >/dev/null \
  && ok "accueil de la Station C" || ko "accueil de la Station C"

echo "== assistant de mise en route (pas de station.toml)"
# Le récepteur est simulé par le serveur TCP de la Station C (flux SIM : 1005 et observations).
mkdir -p "$W/neuf"
STATION_LISTEN=127.0.0.1:18098 "$B/rtkc-station" --config "$W/neuf/station.toml" > "$W/neuf.log" 2>&1 & NEUF_PID=$!
sleep 2
CODE=$(grep -o "code [A-Z0-9]\{5\}-[A-Z0-9]\{5\}" "$W/neuf.log" | head -1 | cut -d' ' -f2)
[ -n "$CODE" ] && ok "assistant démarré, code de mise en route dans le journal" || ko "pas de code dans le journal"
setup() { curl -s -o "$W/setup.json" -w '%{http_code}' -H "x-setup-code: $1" -H 'content-type: application/json' "127.0.0.1:18098/api/setup/$2" "${@:3}"; }
[ "$(setup 000000 login -X POST)" = 403 ] && [ "$(setup "$CODE" login -X POST)" = 200 ] \
  && ok "code faux refusé (403), bon code accepté" || ko "contrôle du code"
setup "$CODE" detect -X POST -d '{"kind":"tcp","address":"127.0.0.1:15096"}' >/dev/null
python3 -c "import json,sys; d=json.load(open('$W/setup.json')); sys.exit(0 if d['found'] and d['protocol']=='rtcm' and d['has_observations'] and d['position_from']=='1005' else 1)" \
  && ok "récepteur reconnu en écoute seule : RTCM avec observations et 1005" || ko "détection : $(cat "$W/setup.json" | head -c 300)"
setup "$CODE" survey -X POST -d '{"input":{"kind":"tcp","address":"127.0.0.1:15096"},"seconds":30}' >/dev/null
# La 1005 du flux simulé arrive toutes les 10 s : 22 s donnent au moins deux mesures.
sleep 22
setup "$CODE" survey >/dev/null
MEAN=$(python3 -c "import json; d=json.load(open('$W/setup.json')); m=d['mean']; print(m['lat'], m['lon'], m['h'], d['samples'], d['from'])" 2>/dev/null)
setup "$CODE" survey -X DELETE >/dev/null
set -- $MEAN
[ "${4:-0}" -ge 2 ] && [ "${5:-}" = 1005 ] && ok "mesure de position : $4 échantillons (1005) en 22 s, arrêtée à la demande" || ko "mesure : $MEAN"
LAT=$1 LON=$2 HGT=$3
setup "$CODE" test-caster -X POST -d "{\"host\":\"127.0.0.1\",\"port\":$PORT_C,\"mountpoint\":\"NEUF\",\"password\":\"faux\"}" >/dev/null
grep -q '"code":"auth_refused"' "$W/setup.json" && ok "essai du caster : mot de passe faux signalé" || ko "essai du caster (faux) : $(cat "$W/setup.json")"
setup "$CODE" test-caster -X POST -d "{\"host\":\"127.0.0.1\",\"port\":$PORT_C,\"mountpoint\":\"NEUF\",\"password\":\"essai-neuf\"}" >/dev/null
grep -q '"ok":true' "$W/setup.json" && ok "essai du caster : source acceptée" || ko "essai du caster : $(cat "$W/setup.json")"
setup "$CODE" save -X POST -d "{\"name\":\"Base neuve\",\"input\":{\"kind\":\"tcp\",\"address\":\"127.0.0.1:15096\"},\"position\":{\"lat\":$LAT,\"lon\":$LON,\"h\":$HGT},\"station_id\":77,\"caster\":{\"host\":\"127.0.0.1\",\"port\":$PORT_C,\"mountpoint\":\"NEUF\",\"password\":\"essai-neuf\"}}" >/dev/null
sleep 3
if kill -0 "$NEUF_PID" 2>/dev/null; then ko "la station ne s'est pas arrêtée après l'enregistrement"; else ok "configuration enregistrée, station arrêtée pour redémarrer"; fi
grep -q "essai-neuf" "$W/neuf/station.toml" "$W/neuf.log" && ko "mot de passe dans station.toml ou le journal" \
  || ok "mot de passe absent de station.toml et du journal"
[ "$(stat -c %a "$W/neuf/secrets/caster")" = 600 ] && ok "secrets/caster en 0600" || ko "droits de secrets/caster"
"$B/rtkc-station" --config "$W/neuf/station.toml" > "$W/neuf2.log" 2>&1 & PIDS+=($!)
sleep 2
# La station en service écoute sur l'adresse de l'assistant (STATION_LISTEN, reprise dans
# station.toml) : l'assistant n'existe plus
# (port de l'assistant fermé, ou 404 s'il était le même).
R=$(setup "$CODE" login -X POST || true)
[ "$R" = 404 ] || [ "$R" = 000 ] && ok "assistant fermé une fois la station configurée" || ko "assistant encore ouvert ($R)"
if wait_for 18080 "p['outputs'][0]['state'] == 'connected'" 1 2>/dev/null; then :; fi
for _ in $(seq 1 30); do
  curl -fsS 127.0.0.1:18098/api/status 2>/dev/null | python3 -c "import json,sys; p=json.load(sys.stdin)['pipelines'][0]; sys.exit(0 if p['outputs'][0]['state']=='connected' else 1)" 2>/dev/null && break
  sleep 1
done
if R=$(read_1005 NEUF); then
  set -- $R
  python3 -c "
import math,sys
a=6378137.0; f=1/298.257223563; e2=f*(2-f)
la,lo=map(math.radians,($LAT,$LON)); h=$HGT
N=a/math.sqrt(1-e2*math.sin(la)**2)
x=(N+h)*math.cos(la)*math.cos(lo); y=(N+h)*math.cos(la)*math.sin(lo); z=(N*(1-e2)+h)*math.sin(la)
sys.exit(0 if math.dist((x,y,z),($3,$4,$5)) < 0.002 and int($2)==77 else 1)" \
    && ok "en service : NEUF diffuse la position mesurée par l'assistant (écart < 2 mm) et l'identifiant 77" \
    || ko "NEUF : 1005 inattendue (id $2)"
else
  ko "aucune 1005 sur NEUF après l'assistant : $(curl -s 127.0.0.1:18098/api/status | head -c 300)"
fi


echo "== second récepteur (édition conviviale, assistant d'ajout)"
# La station en service est arrêtée le temps de l'ajout (comme le ferait l'utilisateur).
pkill -f -- "--config $W/neuf/station.toml" 2>/dev/null; sleep 1
STATION_LISTEN=127.0.0.1:18099 "$B/rtkc-station" --add-receiver --config "$W/neuf/station.toml" > "$W/ajout.log" 2>&1 & ADD_PID=$!
sleep 2
CODE2=$(grep -o "code [A-Z0-9]\{5\}-[A-Z0-9]\{5\}" "$W/ajout.log" | head -1 | cut -d' ' -f2)
add() { curl -s -o "$W/add.json" -w '%{http_code}' -H "x-setup-code: $CODE2" -H 'content-type: application/json' "127.0.0.1:18099/api/setup/$1" "${@:2}"; }
[ "$(add login -X POST)" = 200 ] && add ports >/dev/null && grep -q '"add":true' "$W/add.json" \
  && ok "assistant d'ajout démarré sur la configuration existante" || ko "assistant d'ajout : $(cat "$W/ajout.log" | tail -3)"
code=$(add save -X POST -d "{\"name\":\"\",\"input\":{\"kind\":\"tcp\",\"address\":\"127.0.0.1:15096\"},\"station_id\":78,\"caster\":{\"host\":\"127.0.0.1\",\"port\":$PORT_C,\"mountpoint\":\"NEUF\",\"password\":\"x\"}}")
[ "$code" = 422 ] && grep -q "déjà utilisé" "$W/add.json" && ok "point de montage déjà pris par un autre récepteur refusé" || ko "doublon de point de montage : $code $(cat "$W/add.json")"
add save -X POST -d "{\"name\":\"\",\"input\":{\"kind\":\"tcp\",\"address\":\"127.0.0.1:15096\"},\"position\":{\"lat\":$LAT,\"lon\":$LON,\"h\":$HGT},\"station_id\":78,\"caster\":{\"host\":\"127.0.0.1\",\"port\":$PORT_C,\"mountpoint\":\"NEUF2\",\"password\":\"essai-neuf2\"}}" >/dev/null
sleep 3
kill -0 "$ADD_PID" 2>/dev/null && ko "assistant d'ajout encore actif après l'enregistrement" || ok "récepteur ajouté, assistant arrêté"
"$B/rtkc-station" --check --config "$W/neuf/station.toml" > "$W/check2.log" 2>&1 \
  && grep -q "chaîne base2" "$W/check2.log" && ok "configuration à deux récepteurs valide pour l'édition conviviale" || ko "configuration après ajout : $(cat "$W/check2.log")"
[ "$(stat -c %a "$W/neuf/secrets/caster-base2")" = 600 ] && ! grep -q "essai-neuf2" "$W/neuf/station.toml" \
  && ok "mot de passe du second récepteur dans secrets/caster-base2 (0600), absent de station.toml" || ko "secret du second récepteur"
"$B/rtkc-station" --config "$W/neuf/station.toml" > "$W/neuf3.log" 2>&1 & PIDS+=($!)
for _ in $(seq 1 30); do
  curl -fsS 127.0.0.1:18098/api/status 2>/dev/null | python3 -c "import json,sys; ps=json.load(sys.stdin)['pipelines']; sys.exit(0 if len(ps)==2 and all(p['outputs'][0]['state']=='connected' for p in ps) else 1)" 2>/dev/null && break
  sleep 1
done
curl -fsS 127.0.0.1:18098/api/status | python3 -c "import json,sys; ps=json.load(sys.stdin)['pipelines']; sys.exit(0 if len(ps)==2 and all(p['outputs'][0]['state']=='connected' for p in ps) else 1)" \
  && ok "deux récepteurs en service, NEUF et NEUF2 reliés au caster" || ko "deux récepteurs : $(curl -s 127.0.0.1:18098/api/status | head -c 400)"
if R=$(read_1005 NEUF2); then set -- $R; [ "$2" = 78 ] && ok "NEUF2 diffuse sa propre identité (78)" || ko "NEUF2 : identifiant $2"; else ko "aucune 1005 sur NEUF2"; fi
echo
echo "== bilan : $N_OK vérifications réussies, $N_KO échecs (journaux : $W)"
[ "$N_KO" -eq 0 ]
