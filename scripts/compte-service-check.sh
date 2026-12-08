#!/usr/bin/env bash
# ok() rend toujours 0 (SC2015 sans objet) ; les motifs entre apostrophes sont littéraux (SC2016).
# shellcheck disable=SC2015,SC2016
# Compte de service « hub-services » (NTRIP_SERVICE_PASSWORD) dans deploy/ : essai sans Docker.
#  1. Ginan : la copie privée de stations.yaml reçoit l'identifiant sur les seules adresses de
#     lecture (« …_root »), droits 600, rien d'autre ne change ; l'original reste intact.
#  3. install.sh et update.sh : mot de passe tiré une fois (32 caractères), gardé ensuite.
#  4. docker-compose.yml : la variable arrive au hub, à vbsd et à Ginan.
# Usage : scripts/compte-service-check.sh (depuis la racine du dépôt).
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
ko=0
ok() { echo "ok    $1"; }
non() { echo "ÉCHEC $1"; ko=$((ko + 1)); }

# 1. Ginan : fonction « deriver » de deploy/ginan/entrypoint.sh, telle quelle.
mkdir -p "$T/hub" "$T/prive"
cat >"$T/hub/stations.yaml" <<'EOF'
inputs:
  satellite_data:
    satellite_data_root: "http://caster:2101/"
  gnss_observations:
    gnss_observations_root: "http://caster:2101/"
outputs:
  streams:
    url: "http://<USER>:<PASS>@caster:2101/GINAN0"
EOF
cp "$T/hub/stations.yaml" "$T/original.yaml"
fonction=$(sed -n '/^    deriver() {/,/^    }/p' deploy/ginan/entrypoint.sh)
[ -n "$fonction" ] || non "ginan : fonction deriver introuvable"
HUB="$T/hub" PRIVE="$T/prive" NTRIP_SERVICE_PASSWORD=Abc123xyz bash -c "$fonction"'
deriver'
attendu=$(sed 's#_root: "http://caster#_root: "http://hub-services:Abc123xyz@caster#' "$T/original.yaml")
if [ "$(cat "$T/prive/stations.yaml")" = "$attendu" ]; then ok "ginan : identifiant sur les deux adresses de lecture seulement"; else non "ginan : copie inattendue : $(cat "$T/prive/stations.yaml")"; fi
[ "$(stat -c %a "$T/prive/stations.yaml")" = 600 ] && ok "ginan : copie privée en 600" || non "ginan : droits de la copie"
cmp -s "$T/hub/stations.yaml" "$T/original.yaml" && ok "ginan : original intact" || non "ginan : original modifié"
grep -q 'awk' <<<"$fonction" && ! grep -q 'NTRIP_SERVICE_PASSWORD"[^=]' <<<"$(grep -v '^ *#' <<<"$fonction" | grep -v 'MDP=')" \
  && ok "ginan : mot de passe passé par l'environnement, pas en argument" || non "ginan : mot de passe en argument ?"

# 3. install.sh et update.sh.
grep -q '"s/^NTRIP_SERVICE_PASSWORD=.\*/NTRIP_SERVICE_PASSWORD=$(gen 32)/"' deploy/install.sh \
  && ok "install.sh : tiré à la première installation" || non "install.sh : pas de tirage"
ligne=$(grep "^if ! grep -q '^NTRIP_SERVICE_PASSWORD=.' .env" deploy/update.sh || true)
[ -n "$ligne" ] || non "update.sh : ligne absente"
gen() { openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
( cd "$T" && printf 'MAPI_PASSWORD=x\nNTRIP_SERVICE_PASSWORD=\n' >.env && eval "$ligne" && grep '^NTRIP_SERVICE_PASSWORD=' .env >premier \
  && eval "$ligne" && grep '^NTRIP_SERVICE_PASSWORD=' .env >second )
if grep -Eq '^NTRIP_SERVICE_PASSWORD=[A-Za-z0-9]{32}$' "$T/premier" && cmp -s "$T/premier" "$T/second" \
  && [ "$(grep -c '^NTRIP_SERVICE_PASSWORD=' "$T/.env")" = 1 ]; then
  ok "update.sh : tiré une fois (32 caractères), gardé ensuite, une seule ligne"
else
  non "update.sh : $(cat "$T/.env")"
fi
grep -q '^NTRIP_SERVICE_PASSWORD=$' .env.example && ok ".env.example : ligne vide (aucun secret versionné)" || non ".env.example"

# 4. docker-compose.yml : hub (ancre x-hub-env), vbsd, ginan.
n=$(grep -c 'NTRIP_SERVICE_PASSWORD: \${NTRIP_SERVICE_PASSWORD:-}' docker-compose.yml)
[ "$n" = 3 ] && ok "docker-compose.yml : hub, vbsd et ginan" || non "docker-compose.yml : $n ligne(s) au lieu de 3"

echo "compte-service-check : $ko échec(s)"
[ "$ko" = 0 ]
