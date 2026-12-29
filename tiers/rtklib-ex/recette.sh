#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Recette de RTKLIB-EX : ce qui lui est propre. Le téléchargement et la vérification sont communs à
# tous les logiciels (tiers/tiers.sh, qui appelle ce fichier). La version est dans ORIGINE.
#
#   recette.sh                             télécharge, vérifie et compile la version épinglée
#   recette.sh selection SOURCE            fichiers gardés de la source, un par ligne
#   recette.sh construire SOURCE SORTIE    compile une source déjà vérifiée
#   recette.sh positionner SORTIE …        calcul de position (rnx2rtkp)
#   recette.sh convertir SORTIE …          conversion vers RINEX (convbin)
set -euo pipefail

case "${1:-}" in
"") exec "$(dirname "$0")/../tiers.sh" compiler rtklib-ex ;;
selection)
	cd "$2"
	for c in src app/consapp test/data/rinex test/data/rcvraw license.txt readme.txt; do
		[ ! -e "$c" ] || find "$c" -type f
	done
	;;
construire)
	src="$2" out="$3"
	# Mêmes définitions que le CMakeLists.txt de RTKLIB-EX ; objets hors des sources.
	defs=(-DENAGLO -DENAQZS -DENACMP -DENAGAL -DENAIRN -DNFREQ=3 -DNEXOBS=3 -DTRACE -DSVR_REUSEADDR -DDLL)
	objs=()
	mkdir -p "$out/obj"
	# Fichiers de src/CMakeLists.txt de RTKLIB-EX (rcv/comnav.c et rcv/tersus.c n'y sont pas :
	# elle ne les compile pas). Standard C99 (-std=gnu99, ce que CMake donne pour son C_STANDARD 99).
	mapfile -t rcv < <(sed -n "s|^ *rcv/\([a-z0-9_]*\.c\)$|$src/src/rcv/\1|p" "$src/src/CMakeLists.txt")
	[ "${#rcv[@]}" -gt 0 ] || { echo "liste rcv/ introuvable dans $src/src/CMakeLists.txt" >&2; exit 1; }
	for f in "$src"/src/*.c "${rcv[@]}"; do
		o="$out/obj/$(basename "$(dirname "$f")")-$(basename "$f" .c).o"
		objs+=("$o")
		[ "$o" -nt "$f" ] || cc -std=gnu99 -O2 -fPIC -w "${defs[@]}" -I"$src/src" -c "$f" -o "$o" &
	done
	wait
	# Bibliothèque partagée, comme son CMake : les programmes redéfinissent showmsg, settime…
	cc -shared "${objs[@]}" -lm -lpthread -o "$out/librtklib.so"
	for p in rnx2rtkp convbin; do
		cc -std=gnu99 -O2 -w "${defs[@]}" -I"$src/src" "$src/app/consapp/$p/$p.c" -L"$out" -lrtklib \
			-Wl,-rpath,"$out" -lm -lpthread -o "$out/$p"
	done
	;;
positionner) exec "$2/rnx2rtkp" "${@:3}" ;;
convertir) exec "$2/convbin" "${@:3}" ;;
*) sed -n '5,12p' "$0" >&2; exit 2 ;;
esac
