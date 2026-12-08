#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# AFL++ sur les lecteurs les plus exposés (make afl ; docs/analyse-statique.md) : requête HTTP,
# chunked, comptes des rovers. Mêmes cibles que libFuzzer (fuzz/fuzz_*.c, ASan + UBSan) ; graines :
# le corpus de libFuzzer (build/corpus, rempli par make fuzz), tests/donnees et fuzz/graines.
# Le compilateur d'AFL++ (clang 17) n'a pas <stdckdint.h> : outils/afl/stdckdint.h le remplace.
# Variables : AFL_SECONDES (par cible, 1500 par défaut), CIBLES.
set -u
SECONDES=${AFL_SECONDES:-1500}
CIBLES=${CIBLES:-fuzz_requete fuzz_chunked fuzz_comptes}
# make -pq : base de make affichée sans rien construire (-q : rien n'est lancé).
MODULES=$(make -s -pq 2> /dev/null | sed -n 's/^MODULES := //p')
if [ -z "$MODULES" ]; then
	echo "afl : liste MODULES introuvable dans le Makefile"
	exit 1
fi
command -v afl-fuzz > /dev/null || { echo "afl : afl-fuzz absent"; exit 1; }
D=build/afl
mkdir -p "$D"
export AFL_SKIP_CPUFREQ=1 AFL_I_DONT_CARE_ABOUT_MISSING_CRASHES=1 AFL_NO_UI=1 AFL_NO_AFFINITY=1
echec=0
for c in $CIBLES; do
	# shellcheck disable=SC2086 # MODULES : liste de fichiers, découpée exprès
	AFL_USE_ASAN=1 AFL_USE_UBSAN=1 AFL_QUIET=1 afl-clang-fast -std=c2x -O1 -g -fsanitize=fuzzer -Isrc \
		-Ioutils/afl "fuzz/$c.c" $MODULES -lcrypto -lcrypt -ljansson -levent_core -o "$D/$c" || exit 1
	graines=$D/graines-$c
	rm -rf "$graines" "$D/sortie-$c"
	mkdir -p "$graines"
	for g in "build/corpus/$c" tests/donnees fuzz/graines; do
		[ -d "$g" ] && find "$g" -maxdepth 1 -type f -size -16k -exec cp {} "$graines/" \;
	done
	dico=fuzz/$(echo "$c" | sed 's/^fuzz_//').dict
	[ -f "$dico" ] || dico=fuzz/yaml.dict
	# Fin normale au bout de -V secondes : code 0. Tout autre code (afl-fuzz arrêté par une erreur :
	# graines refusées, cible qui ne démarre pas…) est un échec, de même qu'une campagne sans
	# fuzzer_stats ou sans aucune exécution.
	afl-fuzz -i "$graines" -o "$D/sortie-$c" -x "$dico" -m none -t 2000 -V "$SECONDES" -- "$D/$c" \
		> "$D/$c.log" 2>&1
	code=$?
	stats=$D/sortie-$c/default/fuzzer_stats
	execs=$(sed -n 's/^execs_done *: *\([0-9]*\)$/\1/p' "$stats" 2> /dev/null)
	if [ $code -ne 0 ] || [ -z "$execs" ] || [ "$execs" -eq 0 ]; then
		echo "afl : $c : ÉCHEC d'afl-fuzz (code $code, exécutions : ${execs:-aucune}) ; fin de $D/$c.log :"
		tail -n 15 "$D/$c.log"
		echec=1
		continue
	fi
	plantages=$(find "$D/sortie-$c/default/crashes" -type f ! -name README.txt 2> /dev/null | wc -l)
	attentes=$(find "$D/sortie-$c/default/hangs" -type f 2> /dev/null | wc -l)
	echo "afl : $c : $plantages plantage(s), $attentes attente(s) ; $(grep -E '^(execs_done|edges_found)' \
		"$stats" | tr -s ' ' | tr '\n' ' ')"
	[ "$plantages" -eq 0 ] && [ "$attentes" -eq 0 ] || echec=1
done
[ $echec -eq 0 ] || echo "afl : ÉCHEC"
exit $echec
