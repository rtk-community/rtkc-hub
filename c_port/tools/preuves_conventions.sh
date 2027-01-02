#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Copie c_port dans un dossier à part avec les conventions SSR du Rust, celles des relevés figés (gel/) :
# seuls les écarts voulus sont retirés, par la partie c_port du correctif donné ; tout le reste est le code livré.
#
#   tools/preuves_conventions.sh dossier correctif     (depuis c_port ; la copie est dossier/c_port)
set -euo pipefail
dossier=${1:?dossier}
correctif=$(realpath "${2:?correctif}")
rm -rf -- "${dossier:?}"
mkdir -p "$dossier/c_port"
tar -cf - --exclude=./build --exclude='./build-*' --exclude=target . | tar -xf - -C "$dossier/c_port"
awk '/^diff --git /{garde = ($3 ~ /^a\/c_port\//)} garde' "$correctif" |
    patch -d "$dossier" -p1 --fuzz=0 --no-backup-if-mismatch -s
# Le témoin précède le contrôle de l'ordre des lignes PGM (068580a6).
# Seule cette copie retrouve l'ancien comportement. Le deuxième passage
# de preuves-moteur exige les constats supplémentaires du C livré.
patch -d "$dossier" -p1 --fuzz=0 --no-backup-if-mismatch -s < tools/rinex-historique.patch
