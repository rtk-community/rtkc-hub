#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Recette de echarts : quels fichiers des archives garder, et sous quel nom. Le téléchargement et la
# vérification sont communs (tiers/bibliotheques.sh, qui appelle ce fichier). La version est dans ORIGINE.
#
#   recette.sh             télécharge, vérifie et pose la version épinglée
#   recette.sh selection   « fichier gardé<TAB>archive/chemin », un par ligne
set -eu
case "${1:-}" in
"") exec "$(dirname "$0")/../bibliotheques.sh" echarts ;;
selection)
		printf '%s\t%s\n' echarts.min.js echarts/package/dist/echarts.min.js
		printf '%s\t%s\n' LICENSE echarts/package/LICENSE
		printf '%s\t%s\n' NOTICE echarts/package/NOTICE
		printf '%s\t%s\n' LICENSE-d3 echarts/package/licenses/LICENSE-d3
		printf '%s\t%s\n' LICENSE-zrender zrender/package/LICENSE
		;;
*) sed -n '5,10p' "$0" >&2; exit 2 ;;
esac
