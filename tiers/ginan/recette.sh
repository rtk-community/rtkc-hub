#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Le Dockerfile de ce dossier récupère la source entière à un commit épinglé, que git vérifie : le
# manifeste ne garde que la licence, que « tiers/tiers.sh recuperer ginan » télécharge et contrôle.
#
#   recette.sh selection SOURCE    fichiers gardés de la source, un par ligne
set -euo pipefail

case "${1:-}" in
selection) cd "$2" && find LICENSE.md -type f ;;
*) echo "ginan se construit avec Docker (voir tiers/ginan/LISEZMOI.md)" >&2; exit 2 ;;
esac
