#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Recette de maplibre : quels fichiers des archives garder, et sous quel nom. Le téléchargement et la
# vérification sont communs (tiers/bibliotheques.sh, qui appelle ce fichier). La version est dans ORIGINE.
#
#   recette.sh             télécharge, vérifie et pose la version épinglée
#   recette.sh selection   « fichier gardé<TAB>archive/chemin », un par ligne
set -eu
case "${1:-}" in
"") exec "$(dirname "$0")/../bibliotheques.sh" maplibre ;;
selection)
		printf '%s\t%s\n' LICENSE.txt maplibre/package/LICENSE.txt
		printf '%s\t%s\n' maplibre-gl.mjs maplibre/package/dist/maplibre-gl.mjs
		printf '%s\t%s\n' maplibre-gl-worker.mjs maplibre/package/dist/maplibre-gl-worker.mjs
		printf '%s\t%s\n' maplibre-gl.css maplibre/package/dist/maplibre-gl.css
		;;
*) sed -n '5,10p' "$0" >&2; exit 2 ;;
esac
