#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Essai de banc/wasm/sources.sh lancé deux fois en même temps sur le même dossier, comme le fait
# « make -j » quand deux variantes de la bibliothèque WAMR (outils/wamr.sh) sont construites
# ensemble sur un dossier neuf : avant le verrou, les deux récupérations écrivaient dans le même
# dossier et l'une échouait (git : code 128). Attendu : les deux finissent par 0, la source est
# là et vérifiée, rien ne traîne (ni dossier .part, ni verrou).
#
#   tests/sources_paralleles.sh
#
# Récupère la source de WAMR par le réseau (dépôt d'origine, comme la construction elle-même),
# dans un dossier temporaire effacé à la fin.

set -eu

racine=$(dirname "$0")/..
d=$(mktemp -d "${TMPDIR:-/tmp}/caster-sources-XXXXXX")
trap 'rm -rf "$d"' EXIT INT TERM

sh "$racine/banc/wasm/sources.sh" wamr "$d/s" > "$d/un.txt" 2>&1 &
un=$!
sh "$racine/banc/wasm/sources.sh" wamr "$d/s" > "$d/deux.txt" 2>&1 &
deux=$!
code_un=0
code_deux=0
wait "$un" || code_un=$?
wait "$deux" || code_deux=$?

echecs=0
verifie() { # verifie TEXTE COMMANDE…
	texte=$1
	shift
	if ! "$@"; then
		echo "ÉCHEC : $texte"
		echecs=$((echecs + 1))
	fi
}
verifie "première récupération : code $code_un (0 attendu)" [ "$code_un" -eq 0 ]
verifie "seconde récupération : code $code_deux (0 attendu)" [ "$code_deux" -eq 0 ]
verifie "source présente (wasm_export.h)" [ -f "$d/s/wamr-src/core/iwasm/include/wasm_export.h" ]
verifie "témoin de vérification présent" [ -f "$d/s/wamr-src.verifie" ]
verifie "pas de dossier .part restant" [ ! -e "$d/s/wamr-src.part" ]
verifie "pas de verrou restant" [ ! -e "$d/s/wamr-src.verrou" ]
# Une troisième fois, seule : la source déjà là est gardée (rien n'est récupéré de nouveau).
trois=$(sh "$racine/banc/wasm/sources.sh" wamr "$d/s" 2>&1) || verifie "troisième passage : échec" false
verifie "troisième passage : source gardée sans nouvelle récupération ($trois)" [ -z "$trois" ]

if [ "$echecs" -ne 0 ]; then
	echo "---- première récupération ----"
	cat "$d/un.txt"
	echo "---- seconde récupération ----"
	cat "$d/deux.txt"
	echo "sources parallèles : $echecs échec(s)"
	exit 1
fi
echo "sources parallèles : réussi"
