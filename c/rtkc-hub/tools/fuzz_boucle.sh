#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# sh tools/fuzz_boucle.sh BUILD SECONDES CIBLE... (depuis c/rtkc-hub) : joue chaque cible libFuzzer à
# partir de ses graines (fuzz/seeds/CIBLE). S'arrête à la première qui échoue, avec son journal.
# Une cible sans graine est dite avant de commencer, avec toutes les autres dans ce cas.
set -eu
build=$1 secondes=$2
shift 2
manque=0
for t; do
	if ! ls "fuzz/seeds/$t/"* > /dev/null 2>&1; then
		echo "$t : aucune graine dans fuzz/seeds/$t" >&2
		manque=1
	fi
done
[ "$manque" = 0 ] || exit 1
for t; do
	mkdir -p "fuzz/corpus/$t"
	echo "== $t ($secondes s)"
	journal=$build/$t.log
	code=0
	"$build/$t" "-max_total_time=$secondes" -max_len=8192 -timeout=10 -rss_limit_mb=2048 -print_final_stats=1 \
		"fuzz/corpus/$t" "fuzz/seeds/$t" > "$journal" 2>&1 || code=$?
	if [ "$code" != 0 ]; then
		tail -n 60 "$journal"
		echo "$t : arrêt avec le code $code ; journal entier : $journal" >&2
		exit 1
	fi
	grep -E 'stat::number_of_executed_units|Done' "$journal" || true
done
