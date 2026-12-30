#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Recette de leaflet : quels fichiers des archives garder, et sous quel nom. Le téléchargement et la
# vérification sont communs (tiers/bibliotheques.sh, qui appelle ce fichier). La version est dans ORIGINE.
#
#   recette.sh             télécharge, vérifie et pose la version épinglée
#   recette.sh selection   « fichier gardé<TAB>archive/chemin », un par ligne
set -eu
case "${1:-}" in
"") exec "$(dirname "$0")/../bibliotheques.sh" leaflet ;;
selection)
		printf '%s\t%s\n' LICENSE leaflet/package/LICENSE
		printf '%s\t%s\n' leaflet.js leaflet/package/dist/leaflet.js
		printf '%s\t%s\n' leaflet.css leaflet/package/dist/leaflet.css
		printf '%s\t%s\n' images/layers.png leaflet/package/dist/images/layers.png
		printf '%s\t%s\n' images/layers-2x.png leaflet/package/dist/images/layers-2x.png
		printf '%s\t%s\n' images/marker-icon.png leaflet/package/dist/images/marker-icon.png
		printf '%s\t%s\n' images/marker-icon-2x.png leaflet/package/dist/images/marker-icon-2x.png
		printf '%s\t%s\n' images/marker-shadow.png leaflet/package/dist/images/marker-shadow.png
		;;
*) sed -n '5,10p' "$0" >&2; exit 2 ;;
esac
