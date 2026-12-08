#!/usr/bin/env bash
# Un palier de la mesure de capacité du hub (protocole : docs/exploitation/capacite.md).
#
#   scripts/capacite/palier.sh <N Stations> <serveur|pi4>
#
# Monte la pile du dépôt dans un groupe de contrôle limité (la « machine simulée »), crée N bases,
# lance N Stations simulées (flux RTCM et API des Stations), N rovers et les utilisateurs du
# back-office, laisse la mise en route, mesure, écrit le résultat et détruit tout.
#
# HUB=c (défaut) : le hub de l'image livrée (deploy/docker/hub.Dockerfile, hub C).
# HUB=rust : le back-office et le contrôle qualité du hub Rust, pris dans une image d'essai
# (scripts/capacite/hub-rust.Dockerfile, tant que crates/hub existe) ; le reste de la pile ne change pas.
# Réglages : CONSTRUIRE=1 (0 : images déjà construites), MISE_EN_ROUTE=120, MESURE=300,
# PORT_H, PORT_C, PORT_T, RESULTATS=<dossier>, GARDER=1 (ne rien détruire, pour regarder).
# Il faut être root (groupes de contrôle, Docker). Tout reste sur 127.0.0.1.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ICI="$ROOT/scripts/capacite"
N=${1:?nombre de Stations}; MACHINE=${2:?serveur ou pi4}
case "$MACHINE" in
  serveur) QUOTA_US=200000; MEMOIRE=$((4 * 1024 * 1024 * 1024)); DB_CPUS=2 ;;   # 2 cœurs, 4 Go
  # L'équivalent d'un cœur, 4 Go. La pile livrée donne à PostgreSQL 2 processeurs, soit la moitié
  # d'un Raspberry Pi 4 : ici la moitié de la machine simulée (une limite d'enfant ne peut pas
  # dépasser celle du groupe).
  pi4) QUOTA_US=100000; MEMOIRE=$((4 * 1024 * 1024 * 1024)); DB_CPUS=0.5 ;;
  *) echo "machine : serveur ou pi4" >&2; exit 2 ;;
esac
HUB=${HUB:-c}; case "$HUB" in rust|c) ;; *) echo "HUB : rust ou c" >&2; exit 2 ;; esac
CONSTRUIRE=${CONSTRUIRE:-1}; MISE_EN_ROUTE=${MISE_EN_ROUTE:-120}; MESURE=${MESURE:-300}
PORT_H=${PORT_H:-18080}; PORT_C=${PORT_C:-12101}; PORT_T=${PORT_T:-18443}
for o in docker git python3 curl openssl; do command -v "$o" >/dev/null || { echo "outil manquant : $o" >&2; exit 2; }; done
[ -d /sys/fs/cgroup/cpu ] && [ -d /sys/fs/cgroup/memory ] || { echo "groupes de contrôle v1 attendus (/sys/fs/cgroup/cpu, …/memory)" >&2; exit 2; }
W="$(mktemp -d /var/tmp/capacite.XXXXXX)"; chmod 700 "$W"
R="${RESULTATS:-$W/resultats}"; mkdir -p "$R"
P="cap$$"; M="$W/hub"; SEC="$W/secrets"; mkdir -p "$SEC"; chmod 700 "$SEC"
IMG=rtkc-hub/hub:local; G="cap$$"
USAGERS=$(( N / 100 > 5 ? N / 100 : 5 ))
TRANCHES=$(( N >= 5000 ? 4 : (N >= 1000 ? 2 : 1) ))
PIDS=()

demonter() {
  local rc=$?; trap - EXIT
  local p; for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done
  if [ -n "${GARDER:-}" ]; then echo "GARDER=1 : rien n'est détruit (projet $P, dossier $W)"; exit "$rc"; fi
  docker ps -aq --filter "name=^$P-" | xargs -r docker rm -f -v >/dev/null 2>&1 || true
  [ -f "$M/docker-compose.yml" ] && (cd "$M" && docker compose down -v --remove-orphans >/dev/null 2>&1) || true
  docker volume ls -q --filter "name=^$P-" | xargs -r docker volume rm >/dev/null 2>&1 || true
  rmdir "/sys/fs/cgroup/cpu/$G" "/sys/fs/cgroup/memory/$G" 2>/dev/null || true
  rm -rf "$W"
  exit "$rc"
}
trap demonter EXIT

titre() { echo; echo "== $*"; }
gen() { openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
dc() { (cd "$M" && docker compose "$@"); }
sql() { dc exec -T db psql -U hub -d hub -v ON_ERROR_STOP=1 -q -tA "$@"; }
envset() { if grep -qE "^$1=" "$M/.env"; then sed -i "s|^$1=.*|$1=$2|" "$M/.env"; else printf '%s=%s\n' "$1" "$2" >> "$M/.env"; fi; }
id_de() { dc ps -q "$1"; }
# Temps processeur (ns) et mémoire d'un conteneur, lus dans son groupe de contrôle.
cpu_ns() { cat "/sys/fs/cgroup/cpuacct/$2/$1/cpuacct.usage" 2>/dev/null || echo 0; }
# Temps processeur (centièmes de seconde) de chaque processus du générateur : un par ligne.
ticks() { local p; for p in "${PIDS[@]}"; do awk '{ print $14 + $15 }' "/proc/$p/stat" 2>/dev/null || echo 0; done; }
# Machine d'essai entière : « occupé total » en centièmes de seconde (ligne cpu de /proc/stat).
machine_occupee() { awk '/^cpu / { print $2 + $3 + $4 + $7 + $8, $2 + $3 + $4 + $5 + $6 + $7 + $8 }' /proc/stat; }
rss() { awk '$1 == "rss" { print $2 }' "/sys/fs/cgroup/memory/$2/$1/memory.stat" 2>/dev/null || echo 0; }
mem() { cat "/sys/fs/cgroup/memory/$2/$1/memory.$3" 2>/dev/null || echo 0; }

titre "Montage : pile du dépôt, machine simulée « $MACHINE » (processeur : $((QUOTA_US / 1000)) % d'un cœur, mémoire : $((MEMOIRE >> 20)) Mo)"
mkdir -p "$M"; git -C "$ROOT" archive HEAD | tar -x -C "$M"
cp "$M/.env.example" "$M/.env"; chmod 600 "$M/.env"
# Aucun caster extérieur (même geste que scripts/ci-installation.sh) ; arrêt si le nom subsiste.
python3 - "$M/deploy/caster/caster.yaml" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1]); t = p.read_text(encoding="utf-8")
ancien = "    host:                crtk.net\n    port:                2101\n"
if ancien not in t:
    if any(l.startswith("proxy:") for l in t.splitlines()):
        raise SystemExit("bloc proxy du caster introuvable : arrêt, pour ne joindre aucun caster extérieur")
    raise SystemExit(0)  # export : aucun proxy actif, rien à remplacer
p.write_text(t.replace(ancien, "    host:                127.0.0.1\n    port:                9\n", 1), encoding="utf-8")
PY
envset UPSTREAM_HOST 127.0.0.1; envset UPSTREAM_PORT 9
envset BENCH_NAME ""; envset BENCH_MOUNTS_DECLARED ""; envset BENCH_MOUNTS_HIDDEN ""
if grep -v '^[[:space:]]*#' "$M/deploy/caster/caster.yaml" "$M/.env" | grep -q 'crtk\.net'; then echo "la copie de travail cite encore crtk.net : arrêt" >&2; exit 2; fi
gen 20 > "$SEC/admin"; chmod 600 "$SEC/admin"
sed -i -e "s/^DB_PASSWORD=.*/DB_PASSWORD=$(gen 32)/" -e "s/^MAPI_PASSWORD=.*/MAPI_PASSWORD=$(gen 32)/" \
  -e "s/^JWT_SECRET=.*/JWT_SECRET=$(gen 64)/" -e "s/^ADMIN_PASSWORD=.*/ADMIN_PASSWORD=$(cat "$SEC/admin")/" \
  -e "s/^HOST_AGENT_TOKEN=.*/HOST_AGENT_TOKEN=$(gen 40)/" "$M/.env"
envset HUB_HTTP_PORT "$PORT_H"; envset CASTER_PORT_PUBLIC "$PORT_C"; envset CASTER_BIND 127.0.0.1
envset HUB_TLS_PORT "$PORT_T"; envset HUB_TLS_PUBLISH_LAN 127.0.0.1
envset HUB_DB_CPUS "$DB_CPUS"
envset FRONTAL_SUBNET_PREFIX "${PREFIXE_FRONTAL:-172.31.249}"; envset COMPOSE_PROJECT_NAME "$P"
# La machine simulée : un groupe de contrôle commun aux quatre services du hub.
mkdir "/sys/fs/cgroup/cpu/$G" "/sys/fs/cgroup/memory/$G"
echo 100000 > "/sys/fs/cgroup/cpu/$G/cpu.cfs_period_us"; echo "$QUOTA_US" > "/sys/fs/cgroup/cpu/$G/cpu.cfs_quota_us"
echo "$MEMOIRE" > "/sys/fs/cgroup/memory/$G/memory.limit_in_bytes"
LIMITE=$(ulimit -Hn); [ "$LIMITE" = unlimited ] && LIMITE=65536; [ "$LIMITE" -gt 65536 ] && LIMITE=65536
{
  echo "services:"
  for s in db caster backoffice qc; do
    echo "  $s:"; echo "    cgroup_parent: /$G"
    [ "$s" != caster ] || echo "    ulimits: { nofile: { soft: $LIMITE, hard: $LIMITE } }"
    if [ "$HUB" = rust ] && { [ "$s" = backoffice ] || [ "$s" = qc ]; }; then echo "    image: rtkc-hub/hub-rust:local"; fi
  done
} > "$W/machine.yml"
envset COMPOSE_FILE "docker-compose.yml:$W/machine.yml"
[ "$LIMITE" = 65536 ] || echo "  note : machine d'essai, fichiers ouverts du caster plafonnés à $LIMITE (au lieu de 65 536)"
(cd "$M" && mkdir -p backups data/host data/tls data/surveys data/archive data/updates data/records data/wireguard \
  && chown 10001 data/host data/tls data/surveys data/archive data/updates data/records \
  && chown -R 10001 data/wireguard && chmod 755 data/tls && chmod 700 data/updates)
if [ "$CONSTRUIRE" = 1 ]; then
  DOCKER_BUILDKIT=1 dc build caster backoffice > "$R/construction.log" 2>&1 || { tail -n 30 "$R/construction.log" >&2; exit 2; }
  if [ "$HUB" = rust ]; then
    (cd "$M" && DOCKER_BUILDKIT=1 docker build -f scripts/capacite/hub-rust.Dockerfile -t rtkc-hub/hub-rust:local .) >> "$R/construction.log" 2>&1 || { tail -n 30 "$R/construction.log" >&2; exit 2; }
  fi
fi
dc up -d --no-build db caster backoffice qc > "$R/demarrage.log" 2>&1 || { tail -n 20 "$R/demarrage.log" >&2; exit 2; }
for _ in $(seq 1 240); do curl -fsS "http://127.0.0.1:$PORT_H/health" 2>/dev/null | grep -q '"db":true' && break; sleep 0.5; done
curl -fsS "http://127.0.0.1:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' \
  -d "{\"username\":\"admin\",\"password\":\"$(cat "$SEC/admin")\"}" | python3 -c 'import sys,json; print(json.load(sys.stdin)["token"])' > "$SEC/admin.jeton"
chmod 600 "$SEC/admin.jeton"; cp "$M/data/tls/ca.pem" "$SEC/ca.pem"

titre "Création de $N bases par l'API (contrôle qualité activé, jeton de Station)"
python3 "$ICI/charge.py" bases --hub "http://127.0.0.1:$PORT_H" --jeton-admin "$SEC/admin.jeton" --n "$N" --sortie "$SEC/bases.json" | tee "$R/creation.json"

titre "Lancement : $N Stations (flux et API), $N rovers, $USAGERS utilisateurs du back-office"
mkdir -p "$W/sim"; chmod 755 "$W" "$W/sim"
python3 - "$SEC/bases.json" "$W/sim" "$PORT_C" "$((MISE_EN_ROUTE + MESURE + 60))" <<'PY'
import json, os, sys
bases, d, port, duree = json.load(open(sys.argv[1])), sys.argv[2], sys.argv[3], int(sys.argv[4])
fd = os.open(d + "/sources.txt", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o400)
os.write(fd, "".join(f"{b['mp']} {b['source']} {b['lat']} {b['lon']}\n" for b in bases).encode()); os.close(fd)
t = [f'[caster]\nhote = "127.0.0.1"\nport = {port}\nutilisateur = "rover"\nmot_de_passe = "rover"\n',
     f'[flotte]\ngraine = 1\nechelle_temps = 1\nduree_max_s = {duree}\nconnexions_par_s = 50\nrapport = "/sim/rapport-flotte"\n']
for b in bases:
    t.append(f'[[groupe]]\nscenario = "statique"\nnombre = 1\ncentre = [{b["lat"]}, {b["lon"]}]\nrayon_km = 1\nmontage = "{b["mp"]}"\n')
open(d + "/flotte.toml", "w").write("\n".join(t))
PY
chown -R 10001 "$W/sim"
# Les N flux : un processus gnss-sim par Station, tous dans un conteneur hors de la machine simulée.
docker run -d --network host --name "$P-sources" -e TOKIO_WORKER_THREADS=1 -v "$W/sim:/sim" --entrypoint sh "$IMG" -c \
  "while read -r mp pw lat lon; do gnss-sim source 127.0.0.1 $PORT_C \"\$mp\" \"\$pw\" \"\$lat\" \"\$lon\" 100 >/dev/null 2>&1 & done < /sim/sources.txt; wait" >/dev/null
for _ in $(seq 1 120); do
  branchees=$(curl -fsS "http://127.0.0.1:$PORT_C/" 2>/dev/null | grep -c '^STR;C' || true)
  [ "$branchees" -ge "$N" ] && break; sleep 2
done
echo "  flux annoncés par le caster : $branchees sur $N"
T_DEPART=$(date +%s)
docker run -d --network host --name "$P-rovers" -v "$W/sim:/sim" --entrypoint gnss-sim "$IMG" flotte /sim/flotte.toml >/dev/null
for i in $(seq 0 $((TRANCHES - 1))); do
  python3 "$ICI/charge.py" stations --station "127.0.0.1:$PORT_T" --ca "$SEC/ca.pem" --bases "$SEC/bases.json" --tranche "$i/$TRANCHES" \
    --mise-en-route "$MISE_EN_ROUTE" --mesure "$MESURE" --sortie "$R/stations-$i.json" 2> "$R/stations-$i.err" & PIDS+=("$!")
done
python3 "$ICI/charge.py" usagers --hub "http://127.0.0.1:$PORT_H" --jeton-admin "$SEC/admin.jeton" --bases "$SEC/bases.json" --n "$USAGERS" \
  --mise-en-route "$MISE_EN_ROUTE" --mesure "$MESURE" --sortie "$R/usagers.json" 2> "$R/usagers.err" & PIDS+=("$!")

titre "Mise en route ($MISE_EN_ROUTE s)"
sleep "$MISE_EN_ROUTE"
titre "Mesure ($MESURE s)"
declare -A CPU0 ID
for s in db caster backoffice qc; do ID[$s]=$(id_de "$s"); CPU0[$s]=$(cpu_ns "${ID[$s]}" "$G"); echo 0 > "/sys/fs/cgroup/memory/$G/${ID[$s]}/memory.max_usage_in_bytes" 2>/dev/null || true; done
ID[sources]=$(docker inspect -f '{{.Id}}' "$P-sources"); ID[rovers]=$(docker inspect -f '{{.Id}}' "$P-rovers")
CPU0[sources]=$(cpu_ns "${ID[sources]}" docker); CPU0[rovers]=$(cpu_ns "${ID[rovers]}" docker)
ticks > "$R/generateur-0.txt"; machine_occupee > "$R/machine-0.txt"
ETR0=$(awk '/nr_throttled/ { print $2 }' "/sys/fs/cgroup/cpu/$G/cpu.stat")
T0=$(date +%s); TAILLE0=$(sql -c "SELECT pg_database_size('hub')")
sql -c "SELECT relname || ' ' || pg_total_relation_size(oid) FROM pg_class WHERE relkind = 'r' AND relnamespace = 'public'::regnamespace" > "$R/tables-0.txt"
CONN_MAX=0
while [ $(( $(date +%s) - T0 )) -lt "$MESURE" ]; do
  c=$(sql -c "SELECT count(*) FROM pg_stat_activity WHERE datname = 'hub'" 2>/dev/null || echo 0)
  [ "$c" -gt "$CONN_MAX" ] && CONN_MAX=$c
  sleep 5
done
T1=$(date +%s); TAILLE1=$(sql -c "SELECT pg_database_size('hub')")
sql -c "SELECT relname || ' ' || pg_total_relation_size(oid) FROM pg_class WHERE relkind = 'r' AND relnamespace = 'public'::regnamespace" > "$R/tables-1.txt"
ticks > "$R/generateur-1.txt"; machine_occupee > "$R/machine-1.txt"
{
  for s in db caster backoffice qc; do
    echo "$s $(( ($(cpu_ns "${ID[$s]}" "$G") - CPU0[$s]) / (T1 - T0) / 10000000 )) $(( $(mem "${ID[$s]}" "$G" max_usage_in_bytes) >> 20 )) $(( $(rss "${ID[$s]}" "$G") >> 20 )) $(docker inspect -f '{{.RestartCount}} {{.State.OOMKilled}} {{.State.Status}}' "${ID[$s]}")"
  done
  for s in sources rovers; do echo "$s $(( ($(cpu_ns "${ID[$s]}" docker) - CPU0[$s]) / (T1 - T0) / 10000000 )) $(( $(mem "${ID[$s]}" docker max_usage_in_bytes) >> 20 )) $(( $(rss "${ID[$s]}" docker) >> 20 )) - - $(docker inspect -f '{{.State.Status}}' "${ID[$s]}")"; done
} > "$R/services.txt"   # service, % d'un cœur (moyenne), mémoire max cache compris (Mo), mémoire propre à la fin (Mo), redémarrages, arrêt mémoire, état
ETR1=$(awk '/nr_throttled/ { print $2 }' "/sys/fs/cgroup/cpu/$G/cpu.stat")
QC=$(sql -c "SELECT count(*) FROM stream_qc WHERE at >= to_timestamp($T0) AND at < to_timestamp($T1) AND frames > 0")
sql -F ' ' -c "SELECT split_part(key, ':', 1) || ':' || split_part(key, ':', 2), level, count(*) FROM alerts WHERE opened_at >= to_timestamp($T_DEPART) GROUP BY 1, 2 ORDER BY 3 DESC" > "$R/alertes.txt"
VIVANTES=$(docker exec "$P-sources" sh -c 'ls /proc | grep -c "^[0-9]"' 2>/dev/null || echo 0)
FLUX=$(curl -fsS "http://127.0.0.1:$PORT_C/" 2>/dev/null | grep -c '^STR;C' || true)
for s in db caster backoffice qc; do echo "$s $(dc logs --since "${MESURE}s" "$s" 2>&1 | grep -ciE 'error|erreur|panic|fatal' || true)"; done > "$R/journaux.txt"

titre "Fin : attente des simulateurs"
for p in "${PIDS[@]}"; do wait "$p" 2>/dev/null || true; done; PIDS=()
for _ in $(seq 1 90); do [ "$(docker inspect -f '{{.State.Status}}' "$P-rovers")" = exited ] && break; sleep 2; done
docker logs "$P-rovers" > "$R/rovers.log" 2>&1 || true
cp "$W/sim/rapport-flotte.json" "$W/sim/rapport-flotte.md" "$R/" 2>/dev/null || echo "  note : pas de rapport de la flotte de rovers"
python3 "$ICI/charge.py" resume "$R"/stations-*.json "$R/usagers.json" > "$R/temps.json"

python3 "$ICI/bilan.py" --n "$N" --machine "$MACHINE" --mesure $((T1 - T0)) --dossier "$R" --qc "$QC" --connexions "$CONN_MAX" \
  --taille0 "$TAILLE0" --taille1 "$TAILLE1" --etranglements $((ETR1 - ETR0)) --flux "$FLUX" --processus-sources "$VIVANTES" \
  --usagers "$USAGERS"
