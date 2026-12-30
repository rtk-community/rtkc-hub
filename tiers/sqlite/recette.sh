#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Recette de sqlite : quels fichiers des archives garder, et sous quel nom. Le téléchargement et la
# vérification sont communs (tiers/bibliotheques.sh, qui appelle ce fichier). La version est dans ORIGINE.
#
#   recette.sh             télécharge, vérifie et pose la version épinglée
#   recette.sh selection   « fichier gardé<TAB>archive/chemin », un par ligne
set -eu
case "${1:-}" in
"") exec "$(dirname "$0")/../bibliotheques.sh" sqlite ;;
selection)
		printf '%s\t%s\n' sqlite3.c crate/libsqlite3-sys-0.39.1/sqlite3/sqlite3.c
		printf '%s\t%s\n' sqlite3.h crate/libsqlite3-sys-0.39.1/sqlite3/sqlite3.h
		;;
*) sed -n '5,10p' "$0" >&2; exit 2 ;;
esac
