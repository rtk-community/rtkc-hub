#!/usr/bin/env bash
# Démonstration locale sans matériel ni Docker : caster patché + back-office + QC + relais, une
# base simulée (CT01) et des rovers simulés qui se reconnectent en boucle (un par profil de
# mouvement). Interface sur http://127.0.0.1:18080 (admin / demo-admin-password). Ctrl-C arrête tout.
#
#   DATABASE_URL=postgres://hub:hubtest@127.0.0.1/hub_demo ./scripts/demo.sh
#
# La base PostgreSQL doit exister ; elle est conservée d'une démonstration à l'autre.
# HUB=c (défaut) : programmes du hub C (scripts/hub-c-programmes.sh) ; HUB=rust : ceux de crates/hub.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
W="$(mktemp -d)"
PIDS=()
# Arrête tout le groupe de processus (boucles de rovers comprises).
cleanup() { trap - EXIT INT TERM; kill 0 2>/dev/null || true; }
trap cleanup EXIT INT TERM

: "${DATABASE_URL:?DATABASE_URL requis}"
PORT_C=${PORT_C:-12101}; PORT_H=${PORT_H:-18080}
B="$ROOT/target/debug"
HUB=${HUB:-c}

CASTER_BIN="$("$ROOT/scripts/caster-c23.sh")"  # caster C23 de la copie épinglée caster/
case "$HUB" in
  c) . "$ROOT/scripts/hub-c-programmes.sh"; B="$W/hub-c"
     hub_c_programmes "$B" "$W/hub-c-construction.log" || exit 1 ;;
  rust) (cd "$ROOT" && cargo build -q --bins) ;;
  *) echo "HUB : c ou rust" >&2; exit 1 ;;
esac

mkdir -p "$W/gen" "$W/wg"
cp "$ROOT/deploy/caster/sourcetable.header" "$W/sourcetable.header"
cp "$W/sourcetable.header" "$W/gen/sourcetable.dat"
echo "admin:admin:demo-mapi-password" > "$W/gen/source.auth"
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
log_level: INFO
admin_user: admin
EOF
export CASTER_HOST=127.0.0.1 CASTER_PORT=$PORT_C MAPI_USER=admin MAPI_PASSWORD=demo-mapi-password
export CASTER_CONFIG_DIR="$W/gen" SOURCETABLE_HEADER="$W/sourcetable.header" BLOCKLIST_BASE="$W/blocklist"
export JWT_SECRET=demo-jwt-secret-0123456789abcdef0123456789 ADMIN_PASSWORD=demo-admin-password
export HUB_BIND=127.0.0.1:$PORT_H UPSTREAM_HOST=127.0.0.1 UPSTREAM_PORT=$PORT_C RUST_LOG=${RUST_LOG:-info}
export WG_ENABLE=1 WG_DIR="$W/wg" WG_ENDPOINT=192.0.2.8:51820 ROVER_MAX_SESSIONS_PER_IP=5
echo "aGVsbG9oZWxsb2hlbGxvaGVsbG9oZWxsb2hlbGxvaGU=" > "$W/wg/server.pub"

"$CASTER_BIN" -c "$W/caster.yaml" > "$W/caster.out.log" 2>&1 & PIDS+=($!)
sleep 1
"$B/backoffice" > "$W/backoffice.log" 2>&1 & PIDS+=($!)
for _ in $(seq 1 30); do curl -fsS "localhost:$PORT_H/health" >/dev/null 2>&1 && break; sleep 1; done
"$B/gnss-qc" > "$W/qc.log" 2>&1 & PIDS+=($!)
"$B/gnss-transform" > "$W/transform.log" 2>&1 & PIDS+=($!)

TOKEN=$(curl -fsS "localhost:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' \
  -d '{"username":"admin","password":"demo-admin-password"}' | python3 -c 'import sys,json; print(json.load(sys.stdin)["token"])')
api() { curl -fsS "localhost:$PORT_H/api/v1$1" -H "authorization: Bearer $TOKEN" "${@:2}"; }

# Base CT01 : créée au premier lancement ; ensuite, nouveaux identifiants de source.
if api /bases/CT01 >/dev/null 2>&1; then
  PW=$(api /bases/CT01/credentials -X POST | python3 -c 'import sys,json; print(json.load(sys.stdin)["password"])')
else
  PW=$(api /bases -H 'content-type: application/json' -d '{"mountpoint":"CT01","lat":43.9493,"lon":4.8055}' \
    | python3 -c 'import sys,json; print(json.load(sys.stdin)["source_credentials"]["password"])')
fi
sleep 2
"$B/gnss-sim" source 127.0.0.1 $PORT_C CT01 "$PW" > "$W/sim.log" 2>&1 & PIDS+=($!)

# Rovers : chacun se reconnecte toutes les 5 min (sessions successives pour les statistiques).
i=0
for p in statique pieton agricole vehicule drone fige saut; do
  ( while true; do "$B/gnss-sim" rover 127.0.0.1 $PORT_C NEAR "43.9$i" 4.80 300 "$p" >> "$W/rover-$p.log" 2>&1 || sleep 5; done ) &
  PIDS+=($!)
  i=$((i + 1))
done

echo "Démonstration prête : http://127.0.0.1:$PORT_H  (admin / demo-admin-password)"
echo "Caster NTRIP : 127.0.0.1:$PORT_C ; journaux : $W"
wait
