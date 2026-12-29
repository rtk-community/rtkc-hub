#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Recette de MRTKLIB seule (outil d'essai) : ce qui lui est propre. Le téléchargement et la
# vérification sont communs à tous les logiciels (tiers/tiers.sh, qui appelle ce fichier). La version
# est dans ORIGINE. La bibliothèque liée à vbsd est construite par deploy/vbsd/Dockerfile.
#
#   recette.sh                             télécharge, vérifie et compile la version épinglée
#   recette.sh selection SOURCE            fichiers gardés de la source, un par ligne
#   recette.sh construire SOURCE SORTIE    compile une source déjà vérifiée
#   recette.sh positionner SORTIE …        calcul de position (mrtk post)
#   recette.sh convertir SORTIE …          conversion vers RINEX (mrtk convert)
set -euo pipefail

case "${1:-}" in
"") exec "$(dirname "$0")/../tiers.sh" compiler mrtklib ;;
selection)
	cd "$2"
	for c in src include apps cmake conf tests/utest tests/fuzz tests/cmake tests/consumer packaging/wasm \
		docs/getting-started/browser.md \
		CMakeLists.txt CMakePresets.json LICENSE README.md CHANGELOG.md; do
		[ ! -e "$c" ] || find "$c" -type f
	done
	[ ! -d tests/data ] || find tests/data -type f \( -name '*.in' -o -name '*.cmake' -o -name '*.toml' \
		-o -name '*.conf' -o -name '*.md' \)
	;;
construire)
	src="$2" out="$3"
	mkdir -p "$out"
	# Son propre CMakeLists.txt (C11), construit hors des sources.
	cmake -S "$src" -B "$out/cmake" -DCMAKE_BUILD_TYPE=Release >"$out/cmake.log" 2>&1
	cmake --build "$out/cmake" -j"$(nproc)" --target mrtk >"$out/build.log" 2>&1
	cp "$out/cmake/mrtk" "$out/mrtk"
	;;
positionner) exec "$2/mrtk" post "${@:3}" ;;
convertir) exec "$2/mrtk" convert "${@:3}" ;;
*) sed -n '5,13p' "$0" >&2; exit 2 ;;
esac
