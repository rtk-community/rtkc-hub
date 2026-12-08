#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai (découplage) : le Hub se construit sur le caster C23 de la copie épinglée caster/.
#   1. deploy/docker/caster.Dockerfile construit le caster C23 depuis caster/ ;
#   2. deploy/caster/caster.yaml et caster-vbs.yaml : clés metrics, virtual_api, hub_addresses,
#      plus aucun commentaire « patch … », lus sans erreur par le caster C23 (--check) ;
#   3. docker-compose.yml, avec le .env.example du dépôt : image et configuration du caster C23 ;
#   4. CI : tâches caster et e2e, c23-preuves, c23-projets.txt et images.yml sur le caster C23.
# Dans le dépôt privé, un second essai vérifie en plus l'ancien caster du serveur d'essai (retiré
# de l'export public, où le défaut est le caster C23).
# Lancement : scripts/essai-construction-caster.sh (code 0 : vert ; 1 : rouge, raisons sur la
# sortie d'erreur). Demande docker compose (sans démon) et les dépendances du caster C23.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1
rouge=0
echec() { echo "ÉCHEC : $*" >&2; rouge=1; }
W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT

# 1. Image du caster C23
D=deploy/docker/caster.Dockerfile
grep -q '^COPY caster/src ' "$D" || echec "$D ne construit pas depuis la copie épinglée caster/"
grep -nE 'c_port/caster|libcyaml|libjson-c' "$D" >&2 && echec "$D vise encore l'ancien caster ou ses bibliothèques"

# 2. Configuration du caster C23
for f in deploy/caster/caster.yaml deploy/caster/caster-vbs.yaml; do
  grep -niE '\bpatch' "$f" >&2 && echec "$f : commentaire « patch » de l'ancien caster"
done
for k in 'metrics: *true' 'virtual_api: *true' 'hub_addresses:'; do
  grep -qE "^$k" deploy/caster/caster.yaml || echec "deploy/caster/caster.yaml : clé « ${k%%:*} » absente"
done
if CASTER="$(scripts/caster-c23.sh 2> "$W/construction.log")"; then
  mkdir -p "$W/etc/generated"
  printf '# essai\n' > "$W/etc/host.auth"
  printf 'admin:admin:essai-factice\n' > "$W/etc/generated/source.auth"
  printf '# essai\n' > "$W/etc/generated/sourcetable.dat"
  printf '# essai\n' > "$W/etc/generated/blocklist"
  # rover.auth : posé par deploy/caster/entrypoint.sh au premier démarrage (« public:* »).
  printf 'public:*\n' > "$W/etc/generated/rover.auth"
  for avec_vbs in 0 1; do
    {
      sed "s#/etc/rtkc/#$W/etc/#g; s#/dev/stdout#$W/access.log#; s#/dev/stderr#$W/caster.log#" deploy/caster/caster.yaml
      [ "$avec_vbs" = 1 ] && { echo; cat deploy/caster/caster-vbs.yaml; }
    } > "$W/caster-$avec_vbs.yaml"
    "$CASTER" -c "$W/caster-$avec_vbs.yaml" --check > "$W/check-$avec_vbs.log" 2>&1 \
      || { cat "$W/check-$avec_vbs.log" >&2; echec "caster C23 : configuration du hub refusée (VBS : $avec_vbs)"; }
    grep -i 'avertissement' "$W/check-$avec_vbs.log" >&2 && echec "caster C23 : avertissement sur la configuration du hub (VBS : $avec_vbs)"
  done
else
  tail -n 20 "$W/construction.log" >&2; echec "construction du caster C23"
fi

# 3. docker-compose.yml avec le .env.example du dépôt : caster C23
compose() { # $1 : fichier .env ; sortie : configuration du service caster
  docker compose --project-directory "$ROOT" -f docker-compose.yml --env-file "$1" config caster 2> "$W/compose.err"
}
cp .env.example "$W/exemple.env"
printf 'MAPI_PASSWORD=x\nDB_PASSWORD=x\nJWT_SECRET=0123456789012345678901234567890123\n' >> "$W/exemple.env"
if command -v docker > /dev/null && docker compose version > /dev/null 2>&1; then
  exemple=$(compose "$W/exemple.env") || { cat "$W/compose.err" >&2; echec "docker compose config (.env.example)"; }
  grep -q 'dockerfile: deploy/docker/caster.Dockerfile' <<< "${exemple:-}" || echec ".env.example : pas l'image du caster C23"
  grep -q 'source: .*/deploy/caster/caster.yaml$' <<< "${exemple:-}" || echec ".env.example : pas la configuration du caster C23"
else
  echec "docker compose absent : essai impossible"
fi

# 4. CI
grep -nE 'c_port/caster/caster|libcyaml|libjson-c' .github/workflows/ci.yml >&2 \
  && echec "ci.yml : tâches caster ou e2e sur l'ancien caster"
grep -q 'scripts/essai-caster-c23.sh' .github/workflows/ci.yml || echec "ci.yml : essai du caster C23 absent"
grep -nE 'c_port/caster/caster' .github/workflows/c23-preuves.yml >&2 && echec "c23-preuves.yml : ancien caster"
grep -qE '^caster ' .github/c23-projets.txt || echec "c23-projets.txt : caster C23 absent"
grep -q 'file: deploy/docker/caster.Dockerfile' .github/workflows/images.yml || echec "images.yml : image du caster C23 absente"

# La copie épinglée n'a pas bougé.

if [ "$rouge" = 0 ]; then echo "essai construction du hub sur le caster C23 : vert"; else echo "essai construction du hub sur le caster C23 : ROUGE" >&2; fi
exit "$rouge"
