#!/usr/bin/env bash
# Essai de poser_confiance_frontale, sans installation, sans Docker, sans réseau.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
say() { printf '%s\n' "$*"; }
envget() { grep -E "^$1=" .env | tail -1 | cut -d= -f2-; }
envset() {
  if grep -qE "^$1=" .env; then
    sed -i "s|^$1=.*|$1=$2|" .env
  else
    printf '%s=%s\n' "$1" "$2" >> .env
  fi
}
# shellcheck source=frontal-confiance.sh
source "$ROOT/deploy/frontal-confiance.sh"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"

echec() { printf 'echec: %s\n' "$*" >&2; exit 1; }
lire() { grep -E "^$1=" .env | tail -1 | cut -d= -f2-; }

printf '%s\n' 'FRONTAL_SUBNET_PREFIX=172.31.254' 'HUB_TRUSTED_PROXIES=172.31.254.2' 'HUB_FRONTAL_CHECK=172.31.254.2:443' > .env
poser_confiance_frontale 10.8.0
[ "$(lire HUB_TRUSTED_PROXIES)" = "10.8.0.2" ] || echec "le defaut historique doit suivre le nouveau prefixe"
[ "$(lire HUB_FRONTAL_CHECK)" = "10.8.0.2:443" ] || echec "HUB_FRONTAL_CHECK"
[ "$(lire FRONTAL_SUBNET_PREFIX)" = "10.8.0" ] || echec "prefixe"

printf '%s\n' 'FRONTAL_SUBNET_PREFIX=172.31.254' 'HUB_TRUSTED_PROXIES=127.0.0.1' 'HUB_FRONTAL_CHECK=172.31.254.2:443' > .env
msg=$(poser_confiance_frontale 10.8.0)
printf '%s\n' "$msg" | grep -q "valeur personnelle" || echec "127.0.0.1 doit etre signale"
[ "$(lire HUB_TRUSTED_PROXIES)" = "127.0.0.1" ] || echec "127.0.0.1 ecrase"
[ "$(lire HUB_FRONTAL_CHECK)" = "10.8.0.2:443" ] || echec "le controle doit suivre le prefixe"

printf '%s\n' 'FRONTAL_SUBNET_PREFIX=172.31.254' 'HUB_TRUSTED_PROXIES=127.0.0.1,172.31.254.2' > .env
msg=$(poser_confiance_frontale 10.8.0)
printf '%s\n' "$msg" | grep -q "127.0.0.1,172.31.254.2" || echec "liste personnelle non dite"
[ "$(lire HUB_TRUSTED_PROXIES)" = "127.0.0.1,172.31.254.2" ] || echec "liste personnelle ecrasee"

printf '%s\n' 'FRONTAL_SUBNET_PREFIX=172.31.254' > .env
poser_confiance_frontale 10.8.0
[ "$(lire HUB_TRUSTED_PROXIES)" = "10.8.0.2" ] || echec "valeur vide non ecrite"
[ "$(lire HUB_FRONTAL_CHECK)" = "10.8.0.2:443" ] || echec "controle absent"

printf '%s\n' 'FRONTAL_SUBNET_PREFIX=10.8.0' 'HUB_TRUSTED_PROXIES=10.8.0.2' > .env
msg=$(poser_confiance_frontale 10.8.0)
[ -z "$msg" ] || echec "rien a dire quand la valeur est deja la bonne"
[ "$(lire HUB_TRUSTED_PROXIES)" = "10.8.0.2" ] || echec "valeur deja bonne"

printf '%s\n' 'HUB_TRUSTED_PROXIES=172.31.254.2' > .env
poser_confiance_frontale 10.8.0
[ "$(lire FRONTAL_SUBNET_PREFIX)" = "10.8.0" ] || echec "prefixe absent"
[ "$(lire HUB_TRUSTED_PROXIES)" = "10.8.0.2" ] || echec "defaut sans ligne de prefixe"

echo "confiance frontale : ok"
