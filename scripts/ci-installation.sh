#!/usr/bin/env bash
# Vérifie qu'une installation neuve peut démarrer.
#
#   scripts/ci-installation.sh --verifier-env
#     prépare un .env comme deploy/install.sh et contrôle les variables exigées
#     par docker-compose.yml. N'écrit pas le .env du dépôt et ne démarre rien.
#
#   scripts/ci-installation.sh
#     réservé à GitHub Actions : même .env, puis docker compose up dans un projet
#     à part, attente de /health, puis contrôle qu'aucun conteneur ne redémarre
#     pendant 2 minutes. Pas de WireGuard. Le caster amont du .env est mis à
#     une adresse locale (127.0.0.1, port 9). deploy/caster/caster.yaml n'a pas
#     de bloc proxy actif dans ce dépôt ; si une copie en porte un vers un hôte
#     réel, il est remplacé le temps de l'essai, puis le fichier est remis.
#     Rien n'est envoyé vers un flux réel.
set -euo pipefail

ROOT=$(git rev-parse --show-toplevel 2>/dev/null) || {
  echo "à lancer depuis le dépôt rtkc-hub" >&2
  exit 1
}
cd "$ROOT"

# Syntaxe, puis une vraie exécution arrêtée avant apt, Docker et WireGuard.
# Le script complet n'est pas lancé : WG_ENABLE vaut 1 dans l'exemple, il
# construirait les images et pourrait ouvrir le tunnel.
bash -n deploy/install.sh || {
  echo "deploy/install.sh : erreur de syntaxe" >&2
  exit 1
}
bash deploy/test-install-docker.sh
bash deploy/test-frontal-confiance.sh
sh -n deploy/caster/entrypoint.sh || {
  echo "deploy/caster/entrypoint.sh : erreur de syntaxe" >&2
  exit 1
}
bash deploy/install.sh --help >/dev/null
bash deploy/test-install-bilan.sh
if bash deploy/install.sh --option-inconnue >/dev/null 2>&1; then
  echo "install.sh aurait dû refuser une option inconnue" >&2
  exit 1
fi
# apt-get est une fonction : le script s'exécute (options, droit root, système)
# puis s'arrête avant tout paquet. exit 42 est le signal convenu.
code=0
# set -- : ne pas laisser le chemin du dépôt devenir une option du script sourcé.
if [ "$(id -u)" -eq 0 ]; then
  bash -c 'cd "$1" || exit 1; set --; apt-get() { exit 42; }; source deploy/install.sh' bash "$ROOT" >/dev/null || code=$?
elif command -v sudo >/dev/null 2>&1 && sudo -n true >/dev/null 2>&1; then
  sudo bash -c 'cd "$1" || exit 1; set --; apt-get() { exit 42; }; source deploy/install.sh' bash "$ROOT" >/dev/null || code=$?
else
  bash deploy/install.sh >/dev/null 2>&1 || code=$?
  if [ "$code" -eq 0 ]; then
    echo "install.sh sans sudo aurait dû s'arrêter" >&2
    exit 1
  fi
  echo "install.sh exécuté jusqu'au refus sans sudo (pas root, pas de sudo sans mot de passe)"
  code=42
fi
# --ginan n'agit qu'avec --vps : seul, l'installateur le dit, puis continue comme sans lui (arrêté
# ici avant les paquets, comme plus haut) ; avec --vps, ou sans --ginan, rien n'est dit.
ginan_seul() {
  bash -c 'cd "$1" || exit 1; shift; id() { echo 0; }; apt-get() { exit 42; }; source deploy/install.sh' bash "$ROOT" "$@" 2>&1 || true
}
if ! ginan_seul --ginan | grep -q "ginan n'agit qu'avec --vps" || ! ginan_seul --ginan | grep -q "Paquets de base"; then
  echo "install.sh --ginan sans --vps : avertissement absent, ou installation arrêtée" >&2
  exit 1
fi
if ginan_seul --ginan --vps | grep -q "n'agit qu'avec" || ginan_seul | grep -q "n'agit qu'avec"; then
  echo "install.sh : avertissement --ginan de trop" >&2
  exit 1
fi
if [ "$code" -ne 42 ]; then
  echo "install.sh ne s'est pas arrêté avant les paquets (code $code)" >&2
  exit 1
fi

MODE="${1:-complet}"
if [ "$MODE" != "complet" ] && [ "$MODE" != "--verifier-env" ]; then
  echo "usage : scripts/ci-installation.sh [--verifier-env]" >&2
  exit 2
fi
if [ "$MODE" = "complet" ] && [ "${GITHUB_ACTIONS:-}" != "true" ]; then
  echo "le démarrage Docker de cet essai est réservé à GitHub Actions" >&2
  echo "sur cette machine : scripts/ci-installation.sh --verifier-env" >&2
  exit 2
fi

# Même alphabet que deploy/install.sh, sans fermer le tube trop tôt (pipefail).
gen() {
  local out
  out=$(openssl rand -base64 96 | tr -dc 'A-Za-z0-9')
  printf '%s' "${out:0:$1}"
}

exigences() {
  grep -oE '\$\{[A-Z0-9_]+:\?' docker-compose.yml | sed 's/.*{\([A-Z0-9_]*\).*/\1/' | sort -u
}

pour_chaque_exigence() {
  local k src=$1
  while IFS= read -r k; do
    [ -n "$k" ] || continue
    grep -q "s/^${k}=" "$src" || {
      echo "$src n'écrit pas la variable exigée $k" >&2
      return 1
    }
  done < <(exigences)
}

ecrire_env() {
  local dest=$1
  cp .env.example "$dest"
  # Même remplacement que le bloc « secrets » de deploy/install.sh.
  sed -i \
    -e "s/^DB_PASSWORD=.*/DB_PASSWORD=$(gen 32)/" \
    -e "s/^MAPI_PASSWORD=.*/MAPI_PASSWORD=$(gen 32)/" \
    -e "s/^JWT_SECRET=.*/JWT_SECRET=$(gen 64)/" \
    -e "s/^ADMIN_PASSWORD=.*/ADMIN_PASSWORD=$(gen 20)/" \
    -e "s/^HOST_AGENT_TOKEN=.*/HOST_AGENT_TOKEN=$(gen 40)/" \
    "$dest"
  # L'essai ne doit ni installer WireGuard, ni joindre un caster amont (vide dans .env.example).
  sed -i \
    -e 's/^WG_ENABLE=.*/WG_ENABLE=0/' \
    -e 's/^UPSTREAM_HOST=.*/UPSTREAM_HOST=127.0.0.1/' \
    -e 's/^UPSTREAM_PORT=.*/UPSTREAM_PORT=9/' \
    -e 's/^HUB_HTTP_PORT=.*/HUB_HTTP_PORT=8080/' \
    -e 's/^COMPOSE_PROFILES=.*/COMPOSE_PROFILES=/' \
    -e 's/^VBS_ENABLE=.*/VBS_ENABLE=0/' \
    "$dest"
  if [ -n "${DOCKER_GID:-}" ]; then
    if grep -q '^DOCKER_GID=' "$dest"; then
      sed -i "s/^DOCKER_GID=.*/DOCKER_GID=${DOCKER_GID}/" "$dest"
    else
      printf 'DOCKER_GID=%s\n' "$DOCKER_GID" >>"$dest"
    fi
  fi
}

lire() {
  grep -E "^$1=" "$2" | tail -1 | cut -d= -f2- | tr -d '\r'
}

controler_env() {
  local dest=$1 k v
  pour_chaque_exigence deploy/install.sh
  grep -q 's/^HOST_AGENT_TOKEN=' deploy/install.sh || {
    echo "install.sh n'écrit pas HOST_AGENT_TOKEN" >&2
    return 1
  }
  while IFS= read -r k; do
    [ -n "$k" ] || continue
    v=$(lire "$k" "$dest")
    [ -n "$v" ] || { echo "variable vide après génération : $k" >&2; return 1; }
  done < <(exigences)
  v=$(lire HOST_AGENT_TOKEN "$dest")
  [ -n "$v" ] || { echo "HOST_AGENT_TOKEN vide" >&2; return 1; }
  [ "$(lire WG_ENABLE "$dest")" = "0" ] || { echo "WG_ENABLE n'est pas 0" >&2; return 1; }
  [ "$(lire UPSTREAM_HOST "$dest")" = "127.0.0.1" ] || { echo "UPSTREAM_HOST n'est pas local" >&2; return 1; }
  # Le fichier généré ne doit pas contenir de CR (lu tel quel par les conteneurs).
  if grep -q $'\r' "$dest"; then
    echo "le .env généré contient des fins de ligne Windows" >&2
    return 1
  fi
}

WORKDIR=$(mktemp -d)
ENVF="$WORKDIR/env"
PROJECT=rtkc-ci-install
CASTER_BAK=""
nettoyer() {
  if [ "$MODE" = "complet" ]; then
    docker compose -p "$PROJECT" --env-file "$ENVF" down -v --remove-orphans >/dev/null 2>&1 || true
  fi
  if [ -n "$CASTER_BAK" ] && [ -f "$CASTER_BAK" ]; then
    cp "$CASTER_BAK" deploy/caster/caster.yaml
  fi
  rm -rf "$WORKDIR"
}
trap nettoyer EXIT

ecrire_env "$ENVF"
controler_env "$ENVF"
echo "variables exigées par docker-compose.yml : présentes"

if [ -f .env ]; then
  echo "un .env existe déjà dans le dépôt : docker compose config n'est pas lancé, pour ne pas le mélanger"
else
  rendu="$WORKDIR/config.yml"
  docker compose --env-file "$ENVF" config >"$rendu"
  if grep -q 'crtk.net' "$rendu"; then
    echo "la configuration rendue pointe encore vers crtk.net" >&2
    exit 1
  fi
  grep -q '127.0.0.1' "$rendu" || { echo "l'hôte local n'apparaît pas dans la configuration" >&2; exit 1; }
  echo "docker compose config : cohérent, sans hôte réel"
fi

if [ "$MODE" = "--verifier-env" ]; then
  echo "vérification du .env terminée (aucun conteneur démarré)"
  exit 0
fi

# Si caster.yaml porte un proxy vers un flux réel, on ne le joint pas pendant l'essai
# (le fichier de ce dépôt n'en porte pas : rien n'est alors remplacé).
CASTER_BAK="$WORKDIR/caster.yaml.bak"
cp deploy/caster/caster.yaml "$CASTER_BAK"
ancien=$'    host:                crtk.net\n    port:                2101\n'
nouveau=$'    host:                127.0.0.1\n    port:                9\n'
python3 - "$ancien" "$nouveau" <<'PY'
import pathlib, sys
p = pathlib.Path("deploy/caster/caster.yaml")
t = p.read_text(encoding="utf-8")
old, new = sys.argv[1], sys.argv[2]
if old not in t:
    if any(l.startswith("proxy:") for l in t.splitlines()):
        raise SystemExit("bloc proxy réel introuvable : essai arrêté pour ne pas le joindre")
    raise SystemExit(0)  # export : aucun proxy actif, rien à remplacer
p.write_text(t.replace(old, new, 1), encoding="utf-8")
PY

gid=$(getent group docker | cut -d: -f3 || true)
if [ -n "$gid" ]; then
  DOCKER_GID=$gid ecrire_env "$ENVF"
  controler_env "$ENVF"
fi

mkdir -p backups data/wireguard data/host data/tls data/surveys data/archive data/updates data/records data/decipede data/antex
sudo chown 10001 data/host data/tls data/surveys data/archive data/updates data/wireguard
sudo chmod 700 data/updates
sudo chmod 755 data/tls

echo "construction et démarrage (projet $PROJECT, aucun port 80, pas de WireGuard)"
DOCKER_BUILDKIT=1 docker compose -p "$PROJECT" --env-file "$ENVF" up -d --build

echo "attente de /health"
ok=0
for _ in $(seq 1 90); do
  if curl -fsS "http://127.0.0.1:8080/health" -o "$WORKDIR/health.json"; then
    if grep -q '"db":true' "$WORKDIR/health.json" && grep -q '"caster":true' "$WORKDIR/health.json"; then
      ok=1
      break
    fi
  fi
  sleep 5
done
if [ "$ok" != 1 ]; then
  echo "le back-office n'a pas répondu db et caster vrais" >&2
  docker compose -p "$PROJECT" --env-file "$ENVF" ps || true
  docker compose -p "$PROJECT" --env-file "$ENVF" logs --tail 60 || true
  exit 1
fi
echo "health : base et caster joignables"

echo "attente de 2 minutes pour voir un redémarrage en boucle"
sleep 120
ids="$WORKDIR/conteneurs.txt"
if ! docker compose -p "$PROJECT" --env-file "$ENVF" ps -a -q >"$ids"; then
  echo "docker compose ps a échoué : le contrôle des redémarrages serait vide" >&2
  exit 1
fi
if ! grep -q '[^[:space:]]' "$ids"; then
  echo "aucun conteneur listé : le contrôle des redémarrages serait vide" >&2
  exit 1
fi
fail=0
while IFS= read -r id; do
  [ -n "$id" ] || continue
  line=$(docker inspect -f '{{.Name}} {{.RestartCount}} {{.State.Status}}' "$id")
  echo "$line"
  set -- $line
  if [ "$2" != 0 ] || [ "$3" != running ]; then
    fail=1
  fi
done <"$ids"
if [ "$fail" != 0 ]; then
  echo "un conteneur s'est arrêté ou a redémarré" >&2
  docker compose -p "$PROJECT" --env-file "$ENVF" logs --tail 80 || true
  exit 1
fi
echo "aucun redémarrage après 2 minutes"
