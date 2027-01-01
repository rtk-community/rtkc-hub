#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Comme l'installateur, conserver errexit et pipefail. Aucun réseau ni démon Docker.
set -euo pipefail
cd "$(dirname "$0")"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cp ../.env.example "$t/exemple"
{
  cat <<'FIN'
set -euo pipefail
IP=127.0.0.1
NEW_ADMIN=""
say() { echo "$*"; }
docker() { [[ $* == 'compose ps' ]]; }
FIN
  sed -n '/^envget() /p' install.sh
  sed -n '/^HTTP_PORT=/,/^# --- 7\./p' install.sh
} > "$t/bilan"
grep -q '^envget() ' "$t/bilan"
grep -q '^HTTP_BIND=' "$t/bilan"
grep -q '^# --- 7\.' "$t/bilan"
cd "$t"
cp exemple .env
printf '\nHUB_LAN_ADDR=127.0.0.1\n' >> .env
bash ./bilan > maison
grep -q 'Back-office : http://127.0.0.1:80/' maison
grep -q 'Caster NTRIP : 127.0.0.1:2101' maison
echo "Bilan de l’installation locale sans adresse imposée"
printf 'HUB_HTTP_BIND=127.0.0.1:8080\n' >> .env
bash ./bilan > serveur
grep -q 'Back-office : tunnel SSH' serveur
grep -q 'Caster NTRIP : 127.0.0.1:2101' serveur
echo 'Bilan du serveur avec adresse imposée'

# Le bilan reste visible une fois l'installation sans terminal terminée.
PARE_FEU_A_CONFIRMER=1 bash ./bilan > attente
grep -Fq 'sudo rtkc-pare-feu appliquer' attente
grep -Fq 'sudo rtkc-pare-feu confirmer' attente
if grep -Fq 'sudo rtkc-pare-feu appliquer' maison serveur; then exit 1; fi
echo "Bilan de l’installation sans terminal et rappel du pare-feu"

# L'attente interroge l'adresse que Docker publie, écrite comme Docker Compose la lit.
{
  printf 'set -euo pipefail\n'
  printf 'say() { :; }\nsleep() { :; }\n'
  printf 'curl() { printf "%%s\\n" "${@: -1}" >> appels; printf %s "$CORPS"; }\n' "'%s'"
  sed -n '/^envget() /p' "$OLDPWD/install.sh"
  sed -n '/^say "Attente du back-office"/,/^# Le compte « admin »/p' "$OLDPWD/install.sh"
  printf 'echo "$HUB_UP"\n'
} > attente.sh
export CORPS=$'{"db": true}\n200'
mkdir -p deploy/host
cp "$OLDPWD/host/veille-hub.py" deploy/host/
while IFS='|' read -r ligne attendu; do
  cp exemple .env
  printf '\n%s\n' "$ligne" >> .env
  : > appels
  [ "$(bash ./attente.sh)" = 1 ]
  [ "$(cat appels)" = "http://$attendu/health" ] || { echo "$ligne : $(cat appels)" >&2; exit 1; }
done <<'FIN'
HUB_HTTP_PORT=81|127.0.0.1:81
HUB_HTTP_BIND=127.0.0.1:8080|127.0.0.1:8080
HUB_HTTP_BIND="127.0.0.1:8080"|127.0.0.1:8080
HUB_HTTP_BIND=127.0.0.1:8080 # derrière le tunnel|127.0.0.1:8080
HUB_HTTP_BIND=0.0.0.0:8083|127.0.0.1:8083
HUB_HTTP_BIND=8082|127.0.0.1:8082
HUB_HTTP_BIND=[::1]:8084|[::1]:8084
FIN
echo "Attente du back-office à l’adresse publiée"
