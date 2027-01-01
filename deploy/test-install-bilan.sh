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
