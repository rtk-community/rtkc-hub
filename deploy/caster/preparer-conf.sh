#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Prépare data/caster-conf/, le dossier des réglages du caster que le hub écrit (Réseau › Réglages
# du caster, ports d'écoute ; docs/hub-c/caster-reglages.md). Appelé par deploy/install.sh et
# deploy/update.sh, depuis la racine de l'installation, sous root. Idempotent.
#
#   - dossier data/caster-conf à l'utilisateur 10001 du conteneur du hub (mode 755) : le hub y
#     remplace la copie par un renommage et y garde « .precedent » ; le caster le lit (lecture seule) ;
#   - pour chaque configuration du caster du dépôt (deploy/caster/caster*.yaml, sauf le fragment
#     caster-vbs.yaml) : copie posée si elle n'existe pas encore. Une copie déjà là n'est jamais
#     écrasée : elle porte les choix du hub. Seul son bloc balisé compte (l'entrypoint du caster
#     prend tout le reste dans le fichier du dépôt) ;
#   - droits remis à 10001 (fichiers 644) : une copie posée à la main par root reste modifiable.
#
# PREPARER_CONF_PROPRIETAIRE : propriétaire (défaut 10001 ; les essais passent l'utilisateur courant).
set -euo pipefail
proprio=${PREPARER_CONF_PROPRIETAIRE:-10001}
dossier=data/caster-conf
mkdir -p "$dossier"
chown "$proprio" "$dossier"
chmod 755 "$dossier"
for source in deploy/caster/caster*.yaml; do
  [ -f "$source" ] || continue
  nom=$(basename "$source")
  [ "$nom" = caster-vbs.yaml ] && continue
  copie="$dossier/$nom"
  if [ ! -e "$copie" ]; then
    cp "$source" "$copie.tmp"
    mv "$copie.tmp" "$copie"
    echo "réglages du caster : $copie posé (copie de $source)"
  fi
  chown "$proprio" "$copie"
  chmod 644 "$copie"
done
