#!/usr/bin/env bash
# Mesure de charge du hub pour dimensionner son serveur (VPS) : N bases simulées à 1 Hz (GPS,
# Galileo, GLONASS, BeiDou), chacune suivie comme en exploitation pleine (QC, archive RTCM, PPP
# avec la combinaison SSR, contrôle RTK depuis deux voisines, ajustement réseau, atmosphère
# régionale). Après une mise en route, relève pendant MESURE_S secondes le temps processeur, la
# mémoire (PSS) de chaque service, PostgreSQL compris, et la croissance du disque (base de
# données, archive). Les doublures de bases tournent sur la même machine : leur coût est relevé à
# part et retiré.
#
#   DATABASE_URL=postgres://hub:hubtest@127.0.0.1/hub_charge N=10 B=target/release scripts/charge-hub.sh
#
# Base PostgreSQL vide exigée. Résultat : tableau sur la sortie, détail JSON dans $W/charge.json.
# HUB=c (défaut) : programmes du hub C, construits par scripts/hub-c-programmes.sh (B ignoré) ;
# HUB=rust : programmes Rust de B (cargo build --release --bins).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
W="$(mktemp -d)"
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done; }
trap cleanup EXIT
fail() { echo "ÉCHEC : $*"; echo "--- journaux dans $W"; exit 1; }

: "${DATABASE_URL:?DATABASE_URL requis (base vide)}"
N=${N:-10}
CHAUFFE_S=${CHAUFFE_S:-300}
MESURE_S=${MESURE_S:-300}
B=${B:-$ROOT/target/release}
case "$B" in /*) ;; *) B="$ROOT/$B" ;; esac
PORT_C=${PORT_C:-13101}; PORT_H=${PORT_H:-19080}

CASTER_BIN="$("$ROOT/scripts/caster-c23.sh")" || fail "caster C23 (scripts/caster-c23.sh)"
HUB=${HUB:-c}
case "$HUB" in
  c) . "$ROOT/scripts/hub-c-programmes.sh"; B="$W/hub-c"
     export MH_LOG=${MH_LOG:-warn}; hub_c_programmes "$B" "$W/hub-c-construction.log" || fail "construction du hub C" ;;
  rust) ;;
  *) fail "HUB : c ou rust" ;;
esac
for x in backoffice gnss-qc gnss-ppp gnss-ssr gnss-sim; do [ -x "$B/$x" ] || fail "$B/$x absent (cargo build --release --bins)"; done

mkdir -p "$W/gen" "$W/wg" "$W/archive"
cp "$ROOT/deploy/caster/sourcetable.header" "$W/sourcetable.header"
cp "$W/sourcetable.header" "$W/gen/sourcetable.dat"
echo "admin:admin:charge-mapi-password" > "$W/gen/source.auth"
printf '127.0.0.1 -1\n' > "$W/blocklist"; cp "$W/blocklist" "$W/gen/blocklist"; echo "# vide" > "$W/host.auth"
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
log_level: WARNING
admin_user: admin
EOF
export CASTER_HOST=127.0.0.1 CASTER_PORT=$PORT_C MAPI_USER=admin MAPI_PASSWORD=charge-mapi-password
export CASTER_CONFIG_DIR="$W/gen" SOURCETABLE_HEADER="$W/sourcetable.header" BLOCKLIST_BASE="$W/blocklist"
export JWT_SECRET=charge-jwt-secret-0123456789abcdef0123456789 ADMIN_PASSWORD=charge-admin-password
export HUB_BIND=127.0.0.1:$PORT_H UPSTREAM_HOST=127.0.0.1 UPSTREAM_PORT=$PORT_C RUST_LOG=warn
export WG_ENABLE=1 WG_DIR="$W/wg" WG_ENDPOINT=192.0.2.8:51820 REF_FRAME=ITRF2020
export HUB_ARCHIVE_DIR="$W/archive" HUB_ARCHIVE_DAYS=2 SURVEY_DOWNLOAD=0 SURVEY_DIR="$W/surveys"
echo "aGVsbG9oZWxsb2hlbGxvaGVsbG9oZWxsb2hlbGxvaGU=" > "$W/wg/server.pub"

"$CASTER_BIN" -c "$W/caster.yaml" > "$W/caster.out.log" 2>&1 & PIDS+=($!); CASTER=$!
sleep 1
"$B/backoffice" > "$W/backoffice.log" 2>&1 & PIDS+=($!); BO=$!
for _ in $(seq 1 60); do curl -fsS "localhost:$PORT_H/health" >/dev/null 2>&1 && break; sleep 1; done
curl -fsS "localhost:$PORT_H/health" >/dev/null || fail "back-office injoignable"
TOKEN=$(curl -fsS "localhost:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' \
  -d '{"username":"admin","password":"charge-admin-password"}' | python3 -c 'import sys,json; print(json.load(sys.stdin)["token"])')
api() { curl -fsS "localhost:$PORT_H/api/v1$1" -H "authorization: Bearer $TOKEN" "${@:2}"; }
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)"; }
"$B/gnss-qc" > "$W/qc.log" 2>&1 & PIDS+=($!); QC=$!

# Bases sur une grille de 10 km autour de (45 N, 3 E), mêmes satellites (même t0, même graine),
# récepteurs différents ; la première publie aussi le flux SSR de vérité dont le PPP se sert.
T0=$(( $(date +%s) / 3600 * 3600 ))
SIMS=()
MPS=()
COLS=$(python3 -c "import math; print(max(1, math.ceil(math.sqrt($N))))")
for i in $(seq 0 $((N - 1))); do
  mp=$(printf "CH%02d" "$i")
  lat=$(python3 -c "print(round(45.0 + 0.09 * ($i // $COLS), 4))")
  lon=$(python3 -c "print(round(3.0 + 0.127 * ($i % $COLS), 4))")
  pw=$(api /bases -H 'content-type: application/json' -d "{\"mountpoint\":\"$mp\",\"lat\":$lat,\"lon\":$lon,\"identifier\":\"charge\"}" | json 'd["source_credentials"]["password"]') || fail "base $mp"
  extra=()
  if [ "$i" = 0 ]; then
    pws=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"SSRCH0","lat":45.0,"lon":3.0,"identifier":"SSR de vérité"}' | json 'd["source_credentials"]["password"]')
    extra=("ssr=SSRCH0:$pws")
  fi
  "$B/gnss-sim" world 127.0.0.1 $PORT_C "$mp" "$pw" "${extra[@]}" lat="$lat" lon="$lon" h=$((300 + 10 * i)) \
    systems=GERC t0=$T0 rcv_seed=$((i + 1)) clk_us=$((i * 7 - 30)) > "$W/world-$mp.log" 2>&1 &
  PIDS+=($!); SIMS+=($!); MPS+=("$mp")
done
api /ssr -X PATCH -H 'content-type: application/json' -d '{"enabled":true,"output_mountpoint":"SSRA00HUBC","update_interval_s":5,"min_providers":1,"phase_bias_from":"sim"}' >/dev/null || fail "SSR"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"sim","mountpoint":"SSRCH0"}' >/dev/null || fail "source SSR"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"eph","kind":"eph","mountpoint":"CH00"}' >/dev/null || fail "source eph"
for mp in "${MPS[@]}"; do
  for _ in $(seq 1 40); do api "/bases/$mp" | json 'd["ref_x"] is not None' | grep -q True && break; sleep 3; done
done
LIST=$(python3 -c "import json,sys; print(json.dumps(sys.argv[1:]))" "${MPS[@]}")
api /bases/bulk -H 'content-type: application/json' -d "{\"mountpoints\":$LIST,\"set\":{\"ppp_enabled\":true,\"rtk_enabled\":true}}" >/dev/null || fail "PPP et RTK"
api /ppp -X PATCH -H 'content-type: application/json' -d '{"rtk_neighbours":2,"ppp_interval_s":1,"atmo_enabled":true}' >/dev/null || fail "réglages PPP"
"$B/gnss-ssr" > "$W/ssr.log" 2>&1 & PIDS+=($!); SSR=$!
PPP_SYSTEMS=G,E,C "$B/gnss-ppp" live > "$W/ppp.log" 2>&1 & PIDS+=($!); PPP=$!

echo "== $N bases, mise en route $CHAUFFE_S s"
sleep "$CHAUFFE_S"

# Relevés : temps processeur (utime + stime, en tops), mémoire (PSS), PostgreSQL entier.
ticks() { awk '{print $14 + $15}' "/proc/$1/stat" 2>/dev/null || echo 0; }
# Mémoire proportionnelle (PSS) : la mémoire partagée de PostgreSQL n'est comptée qu'une fois.
rss_kb() { awk '/^Pss:/ {print $2}' "/proc/$1/smaps_rollup" 2>/dev/null || echo 0; }
pg_pids() { pgrep -u postgres -d ' ' postgres 2>/dev/null || true; }
snapshot() {
  local out=$1
  {
    for name in caster:$CASTER backoffice:$BO gnss-qc:$QC gnss-ssr:$SSR gnss-ppp:$PPP; do
      echo "${name%%:*} $(ticks "${name##*:}") $(rss_kb "${name##*:}")"
    done
    local t=0 r=0
    for p in $(pg_pids); do t=$((t + $(ticks "$p"))); r=$((r + $(rss_kb "$p"))); done
    echo "postgresql $t $r"
    t=0; r=0
    for p in "${SIMS[@]}"; do t=$((t + $(ticks "$p"))); r=$((r + $(rss_kb "$p"))); done
    echo "doublures $t $r"
    echo "db_bytes $(psql "$DATABASE_URL" -tAc 'SELECT pg_database_size(current_database())') 0"
    echo "archive_bytes $(du -sb "$W/archive" | cut -f1) 0"
  } > "$out"
}
snapshot "$W/avant.txt"; T_A=$(date +%s.%N)
sleep "$MESURE_S"
snapshot "$W/apres.txt"; T_B=$(date +%s.%N)
# État du suivi à la fin (combien de bases fixées en PPP, de liaisons RTK fixées).
api /ppp > "$W/ppp.json" 2>/dev/null || true
psql "$DATABASE_URL" -tAc "SELECT count(*) FILTER (WHERE status = 'fixed'), count(*) FROM base_rtk_links" > "$W/rtk.txt" 2>/dev/null || true
python3 - "$W" "$N" "$T_A" "$T_B" "$(getconf CLK_TCK)" "$(nproc)" <<'PY'
import json, sys
w, n, ta, tb, hz, ncpu = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), float(sys.argv[4]), int(sys.argv[5]), int(sys.argv[6])
def load(f):
    return {l.split()[0]: (int(l.split()[1]), int(l.split()[2])) for l in open(f) if l.strip()}
a, b = load(f"{w}/avant.txt"), load(f"{w}/apres.txt")
dt = tb - ta
rows, hub_cpu, hub_rss = [], 0.0, 0
for k in ["caster", "backoffice", "gnss-qc", "gnss-ssr", "gnss-ppp", "postgresql", "doublures"]:
    cpu = (b[k][0] - a[k][0]) / hz / dt   # cœurs occupés en moyenne
    rss = b[k][1] / 1024
    rows.append((k, cpu, rss))
    if k != "doublures":
        hub_cpu += cpu; hub_rss += rss
db_rate = (b["db_bytes"][0] - a["db_bytes"][0]) / dt * 86400 / 1e9
ar_rate = (b["archive_bytes"][0] - a["archive_bytes"][0]) / dt * 86400 / 1e9
rtk = open(f"{w}/rtk.txt").read().strip() if True else ""
try:
    ppp = json.load(open(f"{w}/ppp.json"))
    fixed = sum(1 for x in ppp.get("bases", []) if (x.get("state") or {}).get("status") in ("fixed", "converged"))
except Exception:
    fixed = None
print(f"{n} bases, mesure sur {dt:.0f} s, machine à {ncpu} cœurs")
print(f"{'service':<12} {'cœurs':>7} {'Mo (PSS)':>13}")
for k, cpu, rss in rows:
    print(f"{k:<12} {cpu:7.3f} {rss:13.0f}")
print(f"{'hub (total)':<12} {hub_cpu:7.3f} {hub_rss:13.0f}")
print(f"par base : {hub_cpu / n:.4f} cœur, {hub_rss / n:.0f} Mo (hub entier divisé par {n})")
print(f"disque : base de données +{db_rate:.2f} Go/jour, archive RTCM +{ar_rate:.2f} Go/jour")
print(f"suivi à la fin : liaisons RTK fixées / total = {rtk.replace('|', ' / ')} ; PPP fixés ou convergés : {fixed}")
json.dump({"n": n, "seconds": dt, "ncpu": ncpu, "services": {k: {"cores": c, "rss_mb": r} for k, c, r in rows},
           "hub_cores": hub_cpu, "hub_rss_mb": hub_rss, "db_gb_per_day": db_rate, "archive_gb_per_day": ar_rate,
           "rtk": rtk, "ppp_fixed": fixed}, open(f"{w}/charge.json", "w"), indent=1)
PY
cp "$W/charge.json" "/tmp/charge-$N.json" 2>/dev/null || true
echo "--- journaux dans $W"
