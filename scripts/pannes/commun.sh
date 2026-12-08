# shellcheck shell=bash
# Outillage commun des scénarios de panne (scripts/pannes/pNN-*.sh). Protocole et attendus :
# docs/exploitation/pannes.md. À inclure par « . commun.sh », pas à lancer.
#
# Chaque scénario : monter → chauffe → debut_panne → (la panne) → fin_panne → attendre_retour →
# conclure. Tout est créé dans un dossier de travail et sous un nom de projet propres au
# scénario, et détruit à la fin (GARDER=1 pour regarder après coup).
#
# Réglages : CONSTRUIRE=1 (construire les images ; 0 : déjà là), PORT_H, PORT_C, PORT_T,
# PREFIXE_FRONTAL (deux bancs en même temps : un préfixe de réseau chacun),
# RESULTATS=<dossier> (une ligne par scénario dans resultats.tsv, journaux à côté).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PANNES="$ROOT/scripts/pannes"
CONSTRUIRE=${CONSTRUIRE:-1}
PORT_H=${PORT_H:-18080}; PORT_C=${PORT_C:-12101}; PORT_T=${PORT_T:-18443}
for o in docker git python3 curl openssl; do
  command -v "$o" >/dev/null || { echo "outil manquant : $o" >&2; exit 2; }
done
W="$(mktemp -d /var/tmp/pannes.XXXXXX)"; chmod 700 "$W"
R="${RESULTATS:-$W/resultats}"; mkdir -p "$R"
P="pannes$$"; M="$W/hub"; SEC="$W/secrets"; mkdir -p "$SEC"; chmod 700 "$SEC"
IMG=rtkc-hub/hub:local
SONDE_PID=""; T0=""; T1=""; DEFAUTS=0; CONSTATS=()
# Posés par un scénario avant « monter » : réglages de plus pour le .env de la copie de travail
# (CLÉ=valeur), et groupes de processus lancés par le scénario, à arrêter à la fin (par leur PID).
ENV_SUPPL=(); GROUPES_SUPPL=()

demonter() {
  local rc=$?
  trap - EXIT
  [ -z "$SONDE_PID" ] || kill "$SONDE_PID" 2>/dev/null || true
  local g; for g in "${GROUPES_SUPPL[@]}"; do kill -- "-$g" 2>/dev/null || true; done
  if [ -n "${GARDER:-}" ]; then echo "GARDER=1 : rien n'est détruit (projet $P, dossier $W)"; exit "$rc"; fi
  docker ps -aq --filter "name=^$P-" | xargs -r docker rm -f -v >/dev/null 2>&1 || true
  [ -f "$M/docker-compose.yml" ] && (cd "$M" && docker compose down -v --remove-orphans >/dev/null 2>&1) || true
  docker volume ls -q --filter "name=^$P-" | xargs -r docker volume rm >/dev/null 2>&1 || true
  rm -rf "$W"
  exit "$rc"
}
trap demonter EXIT

maintenant() { date +%s.%N; }
titre() { echo; echo "== $*"; }
ok() { echo "  ok       $*"; }
note() { echo "  note     $*"; }
gen() { openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
dc() { (cd "$M" && docker compose "$@"); }
sql() { dc exec -T db psql -U hub -d hub -v ON_ERROR_STOP=1 -q -tA "$@"; }
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)"; }
envset() { if grep -qE "^$1=" "$M/.env"; then sed -i "s|^$1=.*|$1=$2|" "$M/.env"; else printf '%s=%s\n' "$1" "$2" >> "$M/.env"; fi; }
envget() { grep -E "^$1=" "$M/.env" | tail -1 | cut -d= -f2-; }
api() { curl -fsS "http://127.0.0.1:$PORT_H/api/v1$1" -H "authorization: Bearer $(cat "$SEC/admin.jeton")" "${@:2}"; }
# PID, sur la machine, du processus principal d'un service : pour le tuer comme le ferait une
# panne (kill -9), sans passer par Docker qui y verrait un arrêt demandé.
pid_de() { docker inspect -f '{{.State.Pid}}' "$(dc ps -q "$1")"; }
attendre_sante() {
  local i
  for i in $(seq 1 $(( $1 * 2 ))); do
    curl -fsS "http://127.0.0.1:$PORT_H/health" 2>/dev/null | grep -q '"db":true' && return 0; sleep 0.5
  done
  return 1
}

# Aucun caster extérieur : dans la copie de travail seulement, le proxy du caster vers crtk.net et
# le banc STN du .env.example sont remplacés par une adresse locale fermée (même geste que
# scripts/ci-installation.sh). Si le nom extérieur subsiste, on s'arrête avant de démarrer.
rester_local() {
  python3 - "$M/deploy/caster/caster.yaml" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
t = p.read_text(encoding="utf-8")
ancien = "    host:                crtk.net\n    port:                2101\n"
if ancien not in t:
    if any(l.startswith("proxy:") for l in t.splitlines()):
        raise SystemExit("bloc proxy du caster introuvable : arrêt, pour ne joindre aucun caster extérieur")
    raise SystemExit(0)  # export : aucun proxy actif, rien à remplacer
p.write_text(t.replace(ancien, "    host:                127.0.0.1\n    port:                9\n", 1), encoding="utf-8")
PY
  envset UPSTREAM_HOST 127.0.0.1; envset UPSTREAM_PORT 9
  envset BENCH_NAME ""; envset BENCH_MOUNTS_DECLARED ""; envset BENCH_MOUNTS_HIDDEN ""
  if grep -v '^[[:space:]]*#' "$M/deploy/caster/caster.yaml" "$M/.env" | grep -q 'crtk\.net'; then
    echo "la copie de travail cite encore crtk.net : arrêt" >&2; exit 2
  fi
}

# Pile du dépôt (copie du dernier commit), 3 bases EX01 à EX03 avec leur Station simulée, sonde.
monter() {
  titre "Montage (pile du dépôt, 3 Stations simulées, sonde)"
  # ARCHIVE (posée par tout.sh) : la même copie du dépôt pour toute une série de scénarios.
  mkdir -p "$M"
  if [ -n "${ARCHIVE:-}" ]; then tar -x -C "$M" -f "$ARCHIVE"; else git -C "$ROOT" archive HEAD | tar -x -C "$M"; fi
  cp "$M/.env.example" "$M/.env"; chmod 600 "$M/.env"
  rester_local
  gen 20 > "$SEC/admin"; chmod 600 "$SEC/admin"
  sed -i -e "s/^DB_PASSWORD=.*/DB_PASSWORD=$(gen 32)/" -e "s/^MAPI_PASSWORD=.*/MAPI_PASSWORD=$(gen 32)/" \
    -e "s/^JWT_SECRET=.*/JWT_SECRET=$(gen 64)/" -e "s/^ADMIN_PASSWORD=.*/ADMIN_PASSWORD=$(cat "$SEC/admin")/" \
    -e "s/^HOST_AGENT_TOKEN=.*/HOST_AGENT_TOKEN=$(gen 40)/" "$M/.env"
  envset HUB_HTTP_PORT "$PORT_H"; envset CASTER_PORT_PUBLIC "$PORT_C"; envset CASTER_BIND 127.0.0.1
  envset HUB_TLS_PORT "$PORT_T"; envset HUB_TLS_PUBLISH_LAN 127.0.0.1
  envset FRONTAL_SUBNET_PREFIX "${PREFIXE_FRONTAL:-172.31.251}"; envset COMPOSE_PROJECT_NAME "$P"
  local limite; limite=$(ulimit -Hn)
  if [ "$limite" != unlimited ] && [ "$limite" -lt 65536 ]; then
    printf 'services:\n  caster:\n    ulimits:\n      nofile: { soft: %s, hard: %s }\n' "$limite" "$limite" > "$W/limites.yml"
    envset COMPOSE_FILE "docker-compose.yml:$W/limites.yml"
    note "machine d'essai : fichiers ouverts du caster plafonnés à $limite (au lieu de 65 536)"
  fi
  local kv; for kv in "${ENV_SUPPL[@]}"; do envset "${kv%%=*}" "${kv#*=}"; done
  [ -z "${COMPOSE_SUPPL:-}" ] || envset COMPOSE_FILE "$(envget COMPOSE_FILE || echo docker-compose.yml):$COMPOSE_SUPPL"
  (cd "$M" && mkdir -p backups data/host data/tls data/surveys data/archive data/updates data/records data/wireguard \
    && chown 10001 data/host data/tls data/surveys data/archive data/updates data/records \
    && chown -R 10001 data/wireguard && chmod 755 data/tls && chmod 700 data/updates)
  if [ "$CONSTRUIRE" = 1 ]; then
    DOCKER_BUILDKIT=1 dc build caster backoffice > "$R/construction.log" 2>&1 \
      || { tail -n 30 "$R/construction.log" >&2; echo "construction des images en échec" >&2; exit 2; }
  fi
  dc up -d --no-build db caster backoffice qc > "$R/demarrage.log" 2>&1 || { tail -n 20 "$R/demarrage.log" >&2; exit 2; }
  attendre_sante 120 || { dc logs --tail 30 backoffice >&2; echo "le hub ne répond pas" >&2; exit 2; }
  curl -fsS "http://127.0.0.1:$PORT_H/api/v1/auth/login" -H 'content-type: application/json' \
    -d "{\"username\":\"admin\",\"password\":\"$(cat "$SEC/admin")\"}" | json 'd["token"]' > "$SEC/admin.jeton"
  chmod 600 "$SEC/admin.jeton"
  local i mp lat lon pw
  for i in 1 2 3; do
    mp="EX0$i"; lat="4$((3 + i)).5000"; lon="$i.2000"
    pw=$(api /bases -H 'content-type: application/json' -d "{\"mountpoint\":\"$mp\",\"lat\":$lat,\"lon\":$lon}" \
      | json 'd["source_credentials"]["password"]')
    printf '%s' "$pw" > "$SEC/station-$i.source"; chmod 600 "$SEC/station-$i.source"
    api "/bases/$mp" -X PATCH -H 'content-type: application/json' -d '{"qc_enabled":true}' >/dev/null
    api "/bases/$mp/station-tokens" -H 'content-type: application/json' -d '{"scopes":["status:read"],"expires_days":30}' \
      | json 'd["token"]' > "$SEC/station-$i.jeton"; chmod 600 "$SEC/station-$i.jeton"
    lancer_station "$i"
  done
  cp "$M/data/tls/ca.pem" "$SEC/ca-epinglee.pem"
  python3 "$PANNES/sonde.py" releve --caster "127.0.0.1:$PORT_C" --bases EX01,EX02 --hub "http://127.0.0.1:$PORT_H" \
    --station "https://127.0.0.1:$PORT_T" --ca "$SEC/ca-epinglee.pem" --jeton-station "$SEC/station-1.jeton" \
    --jeton-admin "$SEC/admin.jeton" --sortie "$R/releve.tsv" 2> "$R/sonde.err" &
  SONDE_PID=$!
  ok "pile en marche, Stations EX01 à EX03 lancées ; la sonde suit EX01 (base touchée) et EX02 (témoin)"
}
# Station simulée n : conteneur sur le réseau de la pile (on peut lui couper le réseau), relancé
# seul comme le service d'une vraie Station. Arguments en plus : passés à gnss-sim. Le tableau
# STATION_DOCKER, s'il est posé, donne des options de plus à « docker run » (P7 : fausse horloge) ;
# STATION_RESEAU remplace le réseau de la pile (P11 : réseau d'un conteneur porteur).
STATION_DOCKER=(); STATION_RESEAU=""
lancer_station() {  # lancer_station <n> [arguments gnss-sim en plus]
  local n=$1; shift
  docker rm -f "$P-station-$n" >/dev/null 2>&1 || true
  docker run -d --restart always --network "${STATION_RESEAU:-${P}_default}" --name "$P-station-$n" "${STATION_DOCKER[@]}" "$IMG" \
    gnss-sim source caster 2101 "EX0$n" "$(cat "$SEC/station-$n.source")" "4$((3 + n)).5" "$n.2" 100 "$@" >/dev/null
}
# Régime normal exigé avant la panne : les trois regards bons pendant <s> secondes de suite.
chauffe() {
  local s=${1:-30} i
  titre "Régime normal avant la panne ($s s)"
  for i in $(seq 1 180); do
    if [ "$(tail -n "$s" "$R/releve.tsv" 2>/dev/null | awk -F'\t' '$2 > 0 && $3 > 0 && $4 == 200 && $5 == 1 && $6 == 1 && $7 == 200 && $8 == 200' | wc -l)" = "$s" ]; then
      ok "rover, propriétaire et administrateur : tout répond depuis $s s"; return 0
    fi
    sleep 1
  done
  tail -n 5 "$R/releve.tsv" >&2; echo "le régime normal n'est pas atteint : scénario abandonné" >&2; exit 2
}
debut_panne() { T0=$(maintenant); titre "PANNE : $* ($(date -d "@${T0%.*}" +%H:%M:%S))"; }
fin_panne() { T1=$(maintenant); titre "Fin de la panne après $(awk -v a="$T0" -v b="$T1" 'BEGIN { printf "%.0f", b - a }') s ; on ne touche plus à rien"; }
# Attend que les regards soient redevenus bons 10 s de suite, au plus <s> secondes après la fin.
attendre_retour() {  # attendre_retour <s> [1 : sans le rover témoin]
  local s=$1 i
  for i in $(seq 1 "$s"); do
    sleep 1
    [ "$(python3 "$PANNES/sonde.py" analyse "$R/releve.tsv" --debut "$T0" --fin "$T1" --rover "${2:-2}" | awk -F'\t' '$1 == "retour_s" { print $2 }')" != jamais ] && break
  done
  sleep 3
  python3 "$PANNES/sonde.py" analyse "$R/releve.tsv" --debut "$T0" --fin "$T1" --rover "${2:-2}" > "$R/analyse.tsv"
}
m() { awk -F'\t' -v k="$1" '$1 == k { print $2 }' "$R/analyse.tsv"; }
# Alertes ouvertes depuis le début de la panne : « clé niveau délai_ouverture_s refermée_après_s ».
alertes() {
  sql -F ' ' -c "SELECT key, level, round(extract(epoch FROM opened_at) - ${T0%.*}),
      COALESCE(round(extract(epoch FROM resolved_at) - ${T1%.*})::text, 'ouverte')
    FROM alerts WHERE opened_at >= to_timestamp(${T0%.*}) - interval '1 second' ORDER BY opened_at" 2>/dev/null || true
}
# Laisse à une alerte ouverte pendant la panne le temps de se refermer seule (au plus <s> s).
attendre_fermeture() {  # attendre_fermeture <clé> <s>
  local i
  for i in $(seq 1 "$2"); do
    [ "$(alertes | awk -v k="$1" '$1 == k { print $4 }' | tail -n 1)" != ouverte ] && return 0; sleep 1
  done
  return 0
}
# Un attendu du protocole : attendu "texte" <commande de test…>
attendu() {
  local texte=$1; shift
  if "$@"; then echo "  CONFORME $texte"; CONSTATS+=("conforme : $texte")
  else echo "  DÉFAUT   $texte"; CONSTATS+=("DÉFAUT : $texte"); DEFAUTS=$((DEFAUTS + 1)); fi
}
le() { [ "$1" != jamais ] && [ "$1" != - ] && [ "$1" -le "$2" ]; }
# Contrôles communs des données après la panne.
controle_donnees() {
  local e
  e=$(dc logs db 2>&1 | grep -cE 'PANIC|corrupt' || true)
  attendu "aucune erreur grave de PostgreSQL (PANIC, corruption) : $e ligne(s)" [ "$e" = 0 ]
  attendu "une sauvegarde pg_dump complète réussit après la panne" \
    sh -c "cd '$M' && docker compose exec -T db pg_dump -U hub -d hub --no-owner 2>/dev/null | tail -n 5 | grep -q 'PostgreSQL database dump complete'"
}
# Fenêtres de contrôle qualité (une par 10 s) écrites pour une base pendant la panne.
fenetres_qc() {  # fenetres_qc <base>
  sql -c "SELECT count(*) FROM stream_qc WHERE mountpoint = '$1' AND at >= to_timestamp(${T0%.*}) AND at < to_timestamp(${T1%.*})"
}
conclure() {  # conclure <P1> "<nom de la panne>"
  titre "Relevés de $1"
  sed 's/^/  /' "$R/analyse.tsv" | grep -E 'coupure_max|premier_signe|retour' | tr '\t' ' '
  echo "  alertes ouvertes depuis le début de la panne (clé, niveau, ouverte après s, refermée après la fin s) :"
  alertes > "$R/alertes.txt"; sed 's/^/    /' "$R/alertes.txt"; [ -s "$R/alertes.txt" ] || echo "    aucune"
  cp "$R/analyse.tsv" "$R/$1-analyse.tsv"; cp "$R/releve.tsv" "$R/$1-releve.tsv"; cp "$R/alertes.txt" "$R/$1-alertes.txt"
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$1" "$2" "$(m rover1_coupure_max_s)" "$(m rover2_coupure_max_s)" \
    "$(m station_coupure_max_s)" "$(m health_coupure_max_s)" "$(m retour_s)" "$(cut -d' ' -f1 "$R/alertes.txt" | sort -u | tr '\n' ' ')" \
    "$([ "$DEFAUTS" = 0 ] && echo conforme || echo "DÉFAUT ($DEFAUTS)")" >> "$R/resultats.tsv"
  printf '%s\n' "${CONSTATS[@]}" > "$R/$1-constats.txt"
  titre "$1 — $2 : $([ "$DEFAUTS" = 0 ] && echo CONFORME || echo "$DEFAUTS DÉFAUT(S)")"
  [ "$DEFAUTS" = 0 ]
}
