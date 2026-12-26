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
if [[ ${1:-} == --help || ${1:-} == -h ]]; then
  echo "Usage : $0 N serveur|pi4"
  echo "Sorties : 0 tenu, 1 manqué, 2 erreur d'usage ou de lancement, 3 limité par le banc, 4 non concluant."
  exit 0
fi
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ICI="$ROOT/scripts/capacite"
[[ $# = 2 ]] || exit 2
N=$1; MACHINE=$2
[[ "$N" =~ ^(0|[1-9][0-9]*)$ ]] || exit 2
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
[[ "$MESURE" =~ ^[1-9][0-9]*$ && "$MISE_EN_ROUTE" =~ ^(0|[1-9][0-9]*)$ ]] || exit 2
PORT_H=${PORT_H:-18080}; PORT_C=${PORT_C:-12101}; PORT_T=${PORT_T:-18443}
for o in docker git python3 curl openssl timeout; do command -v "$o" >/dev/null || { echo "outil manquant : $o" >&2; exit 2; }; done
MESURE_COMMENCEE=0
trap 'exit 2' EXIT
W="$(mktemp -d /var/tmp/capacite.XXXXXX)"; chmod 700 "$W"
R="${RESULTATS:-$(mktemp -d /var/tmp/capacite-resultats.XXXXXX)}"; mkdir -p "$R"
if [[ -e "$R/ressources.jsonl" || -e "$R/bilan.json" ]]; then echo "Dossier de relevés déjà utilisé" >&2; exit 2; fi
echo "Relevés : $R"
P="cap$$"; M="$W/hub"; SEC="$W/secrets"; mkdir -p "$SEC"; chmod 700 "$SEC"
IMG=rtkc-hub/hub:local; G="cap$$"
USAGERS=$(( N / 100 > 5 ? N / 100 : 5 ))
TRANCHES=$(( N >= 5000 ? 4 : (N >= 1000 ? 2 : 1) ))
PIDS=()
GROUPE_CREE=0
PARENT="/$G"
AFFINITE=()
if grep -qi microsoft /proc/sys/kernel/osrelease; then
  AFFINITE=(--cpuset-cpus=0-3)
fi
groupe() { python3 "$ICI/groupe.py" "$1" "$G" "$QUOTA_US" "$MEMOIRE"; }
incomplet() {
  echo "Groupe de contrôle indisponible : démarrage impossible" >&2
  exit 2
}

demonter() {
  local rc=$?; trap - EXIT
  if (( ! MESURE_COMMENCEE && rc != 0 )); then rc=2; fi
  local p; for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done
  if [ -n "${GARDER:-}" ]; then echo "GARDER=1 : rien n'est détruit (projet $P, dossier $W)"; exit "$rc"; fi
  docker ps -aq --filter "name=^$P-" | xargs -r docker rm -f -v >/dev/null 2>&1 || true
  [ -f "$M/docker-compose.yml" ] && (cd "$M" && docker compose down -v --remove-orphans >/dev/null 2>&1) || true
  docker volume ls -q --filter "name=^$P-" | xargs -r docker volume rm >/dev/null 2>&1 || true
  if [ "$GROUPE_CREE" = 1 ]; then groupe retirer || echo "Groupe du banc non retiré" >&2; fi
  if [[ "$G" == *.slice ]]; then echo "Vérifier la libération de la tranche systemd $G après arrêt des services." >&2; fi
  rm -rf "$W"
  exit "$rc"
}
trap demonter EXIT

titre() { echo; echo "== $*"; }
gen() { openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
dc() { (cd "$M" && docker compose "$@"); }
sql() { (cd "$M" && timeout -k 1s 4s docker compose exec -T -e PGOPTIONS="-c statement_timeout=2500" db psql -U hub -d hub -v ON_ERROR_STOP=1 -q -tA "$@"); }
envset() { if grep -qE "^$1=" "$M/.env"; then sed -i "s|^$1=.*|$1=$2|" "$M/.env"; else printf '%s=%s\n' "$1" "$2" >> "$M/.env"; fi; }
id_de() { dc ps -q "$1"; }
titre "Montage : pile du dépôt, machine simulée « $MACHINE » (processeur : $((QUOTA_US / 1000)) % d'un cœur, mémoire : $((MEMOIRE >> 20)) Mo)"
REVISION=$(git -C "$ROOT" rev-parse HEAD)
mkdir -p "$M"; git -C "$ROOT" archive "$REVISION" | tar -x -C "$M"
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
case "$(docker info --format '{{.CgroupDriver}}')" in
  systemd) G="$G.slice"; PARENT="$G"; groupe libre || incomplet ;;
  cgroupfs) groupe libre || incomplet; GROUPE_CREE=1; groupe avant || incomplet ;;
  *) incomplet ;;
esac
LIMITE=$(ulimit -Hn); [ "$LIMITE" = unlimited ] && LIMITE=65536; [ "$LIMITE" -gt 65536 ] && LIMITE=65536
{
  echo "services:"
  for s in db caster backoffice qc; do
    echo "  $s:"; echo "    cgroup_parent: $PARENT"
    if [ "${#AFFINITE[@]}" -gt 0 ]; then echo '    cpuset: "0-3"'; fi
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
if [[ "$G" == *.slice ]]; then groupe apres || incomplet; fi
T_DEPART=$(date +%s)
for _ in $(seq 1 240); do curl -fsS "http://127.0.0.1:$PORT_H/health" 2>/dev/null | grep -q '"db":true' && break; sleep 0.5; done
curl -fsS "http://127.0.0.1:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' \
  -d "{\"username\":\"admin\",\"password\":\"$(cat "$SEC/admin")\"}" | python3 -c 'import sys,json; print(json.load(sys.stdin)["token"])' > "$SEC/admin.jeton" || exit 2
chmod 600 "$SEC/admin.jeton"; cp "$M/data/tls/ca.pem" "$SEC/ca.pem"

export CAPACITE_FIN="$W/fin"
if [ "$N" -gt 0 ]; then
titre "Création de $N bases par l'API (contrôle qualité activé, jeton de Station)"
python3 "$ICI/charge.py" bases --hub "http://127.0.0.1:$PORT_H" --jeton-admin "$SEC/admin.jeton" --n "$N" --sortie "$SEC/bases.json" | tee "$R/creation.json" || exit 2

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
docker run -d "${AFFINITE[@]}" --network host --name "$P-sources" -e TOKIO_WORKER_THREADS=1 -v "$W/sim:/sim" --entrypoint sh "$IMG" -c \
  "while read -r mp pw lat lon; do gnss-sim source 127.0.0.1 $PORT_C \"\$mp\" \"\$pw\" \"\$lat\" \"\$lon\" 100 >/dev/null 2>&1 & done < /sim/sources.txt; wait" >/dev/null
for _ in $(seq 1 120); do
  branchees=$(curl -fsS "http://127.0.0.1:$PORT_C/" 2>/dev/null | grep -c '^STR;C' || true)
  [ "$branchees" -ge "$N" ] && break; sleep 2
done
echo "  flux annoncés par le caster : $branchees sur $N"
T_DEPART=$(date +%s)
docker run -d "${AFFINITE[@]}" --network host --name "$P-rovers" -v "$W/sim:/sim" --entrypoint gnss-sim "$IMG" flotte /sim/flotte.toml --detail /sim/detail.jsonl >/dev/null
for i in $(seq 0 $((TRANCHES - 1))); do
  python3 "$ICI/charge.py" stations --station "127.0.0.1:$PORT_T" --ca "$SEC/ca.pem" --bases "$SEC/bases.json" --tranche "$i/$TRANCHES" \
    --mise-en-route "$MISE_EN_ROUTE" --mesure "$MESURE" --sortie "$R/stations-$i.json" 2> "$R/stations-$i.err" & PIDS+=("$!")
done
python3 "$ICI/charge.py" usagers --hub "http://127.0.0.1:$PORT_H" --jeton-admin "$SEC/admin.jeton" --bases "$SEC/bases.json" --n "$USAGERS" \
  --mise-en-route "$MISE_EN_ROUTE" --mesure "$MESURE" --sortie "$R/usagers.json" 2> "$R/usagers.err" & PIDS+=("$!")

else
  USAGERS=0
  echo "Hub vide, sans simulateurs"
fi

titre "Mise en route ($MISE_EN_ROUTE s)"
sleep "$MISE_EN_ROUTE"
titre "Mesure ($MESURE s)"
IDS=()
for s in db caster backoffice qc; do IDS+=("$s=$(id_de "$s" || true)"); done
if [ "$N" -gt 0 ]; then
  IDS+=("sources=$P-sources" "rovers=$P-rovers")
fi
: > "$R/ressources.jsonl"
relever() {
  python3 "$ICI/ressources.py" "$G" "${IDS[@]}" "${PIDS[@]}" >> "$R/ressources.jsonl" ||
    echo '{"services":{},"indisponibles":["échantillon"]}' >> "$R/ressources.jsonl"
}
taille_tables() {
  sql -c "SELECT relname || ' ' || pg_total_relation_size(oid) FROM pg_class WHERE relkind = 'r' AND relnamespace = 'public'::regnamespace" > "$1" ||
    : > "$1"
}
TAILLE0=$(sql -c "SELECT pg_database_size('hub')" || echo indisponible)
taille_tables "$R/tables-0.txt"
T0=$(date +%s)
MESURE_COMMENCEE=1
CONN_MAX=0
# Les échéances sont monotones, les bornes SQL sont en temps civil.
debut=$(python3 -c 'import time; print(time.monotonic())')
suivant=0
while :; do
  if (( suivant >= MESURE )); then T1=$(date +%s); fi
  relever
  if c=$(sql -c "SELECT count(*) FROM pg_stat_activity WHERE datname = 'hub'") && [[ "$c" =~ ^[0-9]+$ ]]; then
    if [[ "$CONN_MAX" != indisponible && "$c" -gt "$CONN_MAX" ]]; then CONN_MAX=$c; fi
  else
    CONN_MAX=indisponible
  fi
  if (( suivant >= MESURE )); then break; fi
  suivant=$((suivant + 5))
  if (( suivant > MESURE )); then suivant=$MESURE; fi
  python3 -c 'import sys,time; time.sleep(max(0, float(sys.argv[1]) + int(sys.argv[2]) - time.monotonic()))' "$debut" "$suivant"
done
touch "$CAPACITE_FIN"
printf '%s %s\n' "$T0" "$T1" > "$R/bornes-sql.txt"
TAILLE1=$(sql -c "SELECT pg_database_size('hub')" || echo indisponible)
taille_tables "$R/tables-1.txt"
QC=$(sql -c "SELECT count(*) FROM stream_qc WHERE at >= to_timestamp($T0) AND at < to_timestamp($T1) AND frames > 0" || echo indisponible)
sql -F ' ' -c "SELECT split_part(key, ':', 1) || ':' || split_part(key, ':', 2), level, count(*) FROM alerts WHERE opened_at >= to_timestamp($T_DEPART) GROUP BY 1, 2 ORDER BY 3 DESC" > "$R/alertes.txt" || echo indisponible > "$R/alertes.txt"
VIVANTES=0
if [ "$N" -gt 0 ]; then
  if liste=$(timeout -k 1s 4s docker top "$P-sources" -eo pid,comm); then
    VIVANTES=$(awk '$1 ~ /^[0-9]+$/ && $2 == "gnss-sim" {n++} END {print n+0}' <<< "$liste")
  else
    VIVANTES=indisponible
  fi
fi
FLUX=$(curl -fsS "http://127.0.0.1:$PORT_C/" | awk '/^STR;C/ {n++} END {print n+0}' || echo indisponible)
{
  for s in db caster backoffice qc; do
    n=$(dc logs --since "${MESURE}s" "$s" 2>&1 | awk 'tolower($0) ~ /error|erreur|panic|fatal/ {n++} END {print n+0}' || echo indisponible)
    echo "$s $n"
  done
} > "$R/journaux.txt"
if [ "$N" -gt 0 ]; then
titre "Fin : attente des simulateurs"
for p in "${PIDS[@]}"; do
  wait "$p" 2>/dev/null || echo "générateur" >> "$R/defauts-banc.txt"
done
PIDS=()
for _ in $(seq 1 90); do [ "$(docker inspect -f '{{.State.Status}}' "$P-rovers")" = exited ] && break; sleep 2; done
# Le détail et les groupes de la flotte ne sortent pas du dossier temporaire.
python3 -c 'import json,sys; print(json.dumps({"global":json.load(sys.stdin)["global"]}))' \
  > "$R/rapport-flotte.json" < "$W/sim/rapport-flotte.json" || : > "$R/rapport-flotte.json"
python3 "$ICI/charge.py" resume "$R"/stations-*.json "$R/usagers.json" > "$R/temps.json" || : > "$R/temps.json"
fi

python3 "$ICI/bilan.py" --revision "$REVISION" --n "$N" --machine "$MACHINE" --mesure "$MESURE" --dossier "$R" --qc "$QC" --connexions "$CONN_MAX" \
  --taille0 "$TAILLE0" --taille1 "$TAILLE1" --detail "$W/sim/detail.jsonl" --flux "$FLUX" --processus-sources "$VIVANTES" \
  --usagers "$USAGERS"
