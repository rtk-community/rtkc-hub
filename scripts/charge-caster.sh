#!/usr/bin/env bash
# Essai de charge du vrai caster C, en local seulement (docs/validation/charge-caster.md) :
# caster sur 127.0.0.1:12201 (NEAR + 9 bases BASE11…BASE33 autour d'Avignon), 9 sources
# simulées (gnss-sim source), puis la flotte par paliers (100 → 10 000 rovers), garde de
# sécurité active et caster surveillé (--cible-nom caster). Relevé du caster et du simulateur
# toutes les 5 s dans releve.csv.
#
#   ./scripts/charge-caster.sh                        # paliers de deploy/demo/flotte-charge-caster.toml
#   FLOTTE=autre.toml ./scripts/charge-caster.sh      # autre fichier de flotte (même port 12201)
#   GRILLE=france FLOTTE=deploy/demo/flotte-tous-metiers.toml ./scripts/charge-caster.sh
#                                                     # 36 bases sur toute la France, tous les métiers
#
# Prérequis : dépendances du caster (voir CI « Caster C »), `cargo build --release --bin gnss-sim`
# (ou GNSS_SIM=chemin), `ulimit -n` ≥ 10 100 pour 10 000 rovers. Sort avec le code de la flotte
# (3 = arrêt de sécurité). Ne jamais viser un autre caster que celui lancé ici.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
W="${CHARGE_DIR:-$(mktemp -d)}"
mkdir -p "$W/gen"
SIM="${GNSS_SIM:-${CARGO_TARGET_DIR:-$ROOT/target}/release/gnss-sim}"
FLOTTE="$(realpath "${FLOTTE:-$ROOT/deploy/demo/flotte-charge-caster.toml}")"
PORT=12201
PIDS=()
# shellcheck disable=SC2329  # appelée par trap
cleanup() { for p in "${PIDS[@]:-}"; do kill "$p" 2>/dev/null || true; done; }
trap cleanup EXIT

[ -x "$SIM" ] || { echo "gnss-sim introuvable ($SIM) : cargo build --release --bin gnss-sim" >&2; exit 1; }
CASTER_BIN="$("$ROOT/scripts/caster-c23.sh")"  # caster C23 de la copie épinglée caster/

cp "$ROOT/deploy/caster/sourcetable.header" "$W/gen/sourcetable.dat"
: > "$W/gen/source.auth"
BASES=()
case "${GRILLE:-avignon}" in
  avignon) LATS=(43.70 43.95 44.20); LONS=(4.45 4.80 5.15) ;;
  france) LATS=(42.90 44.30 45.70 47.10 48.50 49.90); LONS=(-4.00 -1.90 0.20 2.30 4.40 6.50) ;;
  *) echo "GRILLE : avignon ou france" >&2; exit 2 ;;
esac
for i in $(seq 1 ${#LATS[@]}); do
  for j in $(seq 1 ${#LONS[@]}); do
    lat=${LATS[$((i - 1))]}; lon=${LONS[$((j - 1))]}
    m="BASE$i$j"; BASES+=("$m $lat $lon")
    echo "STR;$m;Charge;RTCM3;1005(10),1006(10),1033(10),1077(1),1087(1),1097(1),1127(1),1230(10);2;GPS+GLO+GAL+BDS;RTKC-HUB;FRA;$lat;$lon;0;0;gnss-sim;none;N;N;9600;" >> "$W/gen/sourcetable.dat"
    echo "$m:$m:pw-$m" >> "$W/gen/source.auth"
  done
done
printf '127.0.0.1 -1\n' > "$W/gen/blocklist"; echo "# vide" > "$W/host.auth"
cat > "$W/caster.yaml" <<EOF
listen:
  - port: $PORT
    ip: 127.0.0.1
    queue_size: 4096
host_auth_file: $W/host.auth
blocklist_file: $W/gen/blocklist
source_auth_file: $W/gen/source.auth
sourcetable_file: $W/gen/sourcetable.dat
access_log: $W/access.log
log: $W/caster.log
log_level: INFO
admin_user: admin
EOF

"$CASTER_BIN" -c "$W/caster.yaml" > "$W/caster.out.log" 2>&1 & CP=$!; PIDS+=("$CP")
sleep 1
for b in "${BASES[@]}"; do
  read -r m lat lon <<< "$b"
  "$SIM" source 127.0.0.1 $PORT "$m" "pw-$m" "$lat" "$lon" 100 > "$W/source-$m.log" 2>&1 & PIDS+=($!)
done
sleep 3
n=$(curl -s --max-time 3 "http://127.0.0.1:$PORT/" -H 'Ntrip-Version: Ntrip/2.0' | grep -c '^STR;BASE' || true)
[ "$n" = "${#BASES[@]}" ] || { echo "seulement $n bases en ligne sur le caster" >&2; exit 1; }
python3 -I "$ROOT/scripts/charge-caster-releve.py" "$W/releve.csv" "$CP" "$PORT" 2> "$W/releve.err" & PIDS+=($!)

echo "== flotte ($FLOTTE), dossier $W"
cd "$W"
rc=0
"$SIM" flotte "$FLOTTE" --cible-nom caster --cible-rss-max-mo 1024 --cible-cpu-max 90 || rc=$?
sleep 6
kill -0 "$CP" 2>/dev/null || echo "LE CASTER S'EST ARRÊTÉ : voir $W/caster.out.log et $W/caster.log" >&2
echo "== relevé (caster, simulateur, machine) : $W/releve.csv ; journaux : $W"
exit $rc
