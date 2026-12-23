#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai (découplage) : les chaînes locales du hub prennent le caster C23 de la copie
# épinglée caster/, jamais l'ancien caster.
#   1. aucun des fichiers des chaînes ne vise encore un chemin de l'ancien caster (c_port/caster,
#      ni un programme « …/caster/caster ») ;
#   2. scripts/caster-c23.sh construit le caster depuis caster/, hors de la copie, et donne son
#      chemin ; le programme lit une configuration minimale (--check) ;
#   3. scripts/caster-recharge-check.py passe sur ce caster, avec son jeu d'essai fabriqué ;
#   4. la copie caster/ est restée identique au commit nommé (contrôle d'empreintes vert).
# Lancement : scripts/essai-caster-c23.sh (code 0 : vert ; 1 : rouge, raisons sur la sortie d'erreur).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1
rouge=0
echec() { echo "ÉCHEC : $*" >&2; rouge=1; }

FICHIERS=(c/rtkc-hub/Makefile c/rtkc-hub/tools/verif_*.py scripts/e2e.sh scripts/demo.sh
          scripts/charge-*.sh scripts/station-essai.sh scripts/e2e-repli-vrs.sh tests/local/*
          scripts/caster-recharge-check.py)
for f in "${FICHIERS[@]}"; do
  [ -d "$f" ] && continue  # __pycache__ et autres dossiers produits
  [ -f "$f" ] || { echec "$f absent"; continue; }
  # Programme de l'ancien caster : « …/caster/caster » suivi d'un guillemet, d'une parenthèse,
  # d'une espace ou de la fin de ligne (deploy/caster/caster.yaml n'est pas un programme).
  if grep -nE "c_port/caster|caster/caster([\"'\`) ]|\$)" "$f" >&2; then
    echec "$f vise encore l'ancien caster"
  fi
done

if [ ! -x scripts/caster-c23.sh ]; then
  echec "scripts/caster-c23.sh absent"
else
  W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
  if CASTER="$(scripts/caster-c23.sh 2> "$W/construction.log")"; then
    case "$CASTER" in
      "$ROOT"/caster/*) echec "programme construit dans la copie épinglée : $CASTER" ;;
    esac
    [ -x "$CASTER" ] || echec "programme absent : $CASTER"
    printf 'admin:admin:essai-factice\n' > "$W/source.auth"
    : > "$W/sourcetable.dat"
    cat > "$W/caster.yaml" <<EOF
listen:
  - port: 24990
    ip: 127.0.0.1
source_auth_file: $W/source.auth
sourcetable_file: $W/sourcetable.dat
log: $W/caster.log
access_log: $W/access.log
metrics: true
virtual_api: true
hub_addresses: [127.0.0.1]
EOF
    "$CASTER" -c "$W/caster.yaml" --check > "$W/check.log" 2>&1 \
      || { cat "$W/check.log" >&2; echec "le caster C23 refuse une configuration minimale"; }
    "$CASTER" -c "$W/caster.yaml" --check-migration > "$W/migration.log" 2>&1 \
      || { cat "$W/migration.log" >&2; echec "contrôle de migration sur la configuration minimale"; }
    sh tools/migration-caster/essai.sh || echec "essais de la migration et de la reprise du Hub"
    # Rechargement des écoutes (no_adm, proxy_protocol) sur le caster C23, avec le jeu d'essai
    # fabriqué de scripts/caster-recharge-check.py (aucune donnée de l'ancien caster).
    mkdir -p "$W/recharge"
    python3 -I scripts/caster-recharge-check.py "$CASTER" "$W/recharge" > "$W/recharge.log" 2>&1 \
      || { cat "$W/recharge.log" >&2; echec "caster-recharge-check.py sur le caster C23"; }
  else
    tail -n 20 "$W/construction.log" >&2
    echec "construction du caster C23 depuis caster/"
  fi
fi


if [ "$rouge" = 0 ]; then echo "essai caster C23 des chaînes locales : vert"; else echo "essai caster C23 des chaînes locales : ROUGE" >&2; fi
exit "$rouge"
