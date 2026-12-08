#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Construit la bibliothèque du moteur WebAssembly WAMR 2.4.6 (Apache-2.0 WITH LLVM-exception)
# pour le caster (docs/extensions/wasm-moteur.md § 5, décision du propriétaire du 04/12/2026).
# La source est récupérée et vérifiée par banc/wasm/sources.sh (dépôt d'origine, étiquette
# WAMR-2.4.6 clonée par git, commit vérifié, puis empreinte SHA-256 du contenu vérifiée : une
# seule liste de versions et d'empreintes, celle du banc) ; ce script la revérifie (empreinte
# recalculée) avant chaque construction. Voir THIRD_PARTY.md.
#
#   outils/wamr.sh SOURCES VARIANTE COMPILATEUR "OPTIONS"
#
# SOURCES : dossier où sources.sh a mis wamr-src (le Makefile passe build/tiers/sources) ;
# la bibliothèque est écrite dans SOURCES/../wamr-VARIANTE/libiwasm.a. Une variante par jeu
# d'options du caster : prod (gcc-14, durci : binaire de production, essais et valgrind), asan
# (clang-18, ASan et UBSan), fuzz (clang-18, libFuzzer). Déjà construite avec la même source et
# les mêmes options : rien n'est refait.
#
# Options de WAMR (wasm-moteur.md § 5) : toutes celles de la liste du § 5 sont données ici
# explicitement, même quand elles valent déjà le défaut de WAMR ; les options de WAMR que la liste
# ne cite pas (journal, tailles internes, plateforme…) gardent le défaut de la version 2.4.6,
# figée par l'empreinte de la source :
#  - interprète « rapide » seulement (ni AOT ni JIT : pas de mémoire exécutable), compteur
#    d'instructions (plafond par appel) ;
#  - rien vers l'extérieur : ni libc intégrée, ni WASI, ni fils, ni mémoire partagée, ni
#    modules multiples : un module ne peut rien importer qui marche (le caster refuse en plus
#    tout module qui a un import) ;
#  - lecteur complet (il valide le module), SIMD et types de référence éteints, mémoire en bloc
#    admise (bulk memory) ;
#  - WAMR_DISABLE_HW_BOUND_CHECK=1 : bornes vérifiées par logiciel (ni 8 Gio d'adresses par
#    instance, ni gestionnaire de SIGSEGV pour tout le processus) ;
#  - WAMR_BUILD_INVOKE_NATIVE_GENERAL=1 : sans lui, le fichier assembleur x86-64 n'a pas de
#    section .note.GNU-stack et tout le caster reçoit une pile exécutable (vérifié par make test) ;
#  - WAMR_DISABLE_WRITE_GS_BASE=1 : sans lui, la construction essaie wrgsbase sur la machine
#    qui construit, et le binaire meurt (SIGILL) ailleurs : construction non reproductible ;
#  - WAMR_DISABLE_WAKEUP_BLOCKING_OP=1 (ajout de l'intégration, hors de la liste du § 5) : sans
#    lui, wasm_runtime_full_init pose un gestionnaire de SIGUSR1 pour tout le processus (réveil
#    des fils bloqués, qui n'existent pas ici). Même raison que le premier réglage : le moteur ne
#    touche pas aux signaux du caster.
#
# Correctif (wasm-moteur.md § 5, décision du propriétaire du 05/12/2026 : opérations en bloc
# gardées, mais comptées) : outils/wamr-compteur.patch, dont l'empreinte est vérifiée ici avant
# d'être appliqué à une copie de la source propre à la variante (supprimée après la
# construction ; la source vérifiée reste intacte, sources.sh la revérifie à chaque fois ; une
# copie par variante : les trois variantes peuvent être construites en même temps). memory.fill, memory.copy et memory.init
# retirent du compteur d'instructions une instruction pour 64 octets, avant l'opération.

set -eu

if [ $# -ne 4 ]; then
	echo "utilisation : $0 SOURCES VARIANTE COMPILATEUR OPTIONS" >&2
	exit 2
fi
sources=$1
variante=$2
cc=$3
options=$4
case $variante in
prod | asan | fuzz) ;;
*)
	echo "wamr : variante inconnue : $variante" >&2
	exit 2
	;;
esac
racine=$(dirname "$0")/..
source=$sources/wamr-src
correctif=$racine/outils/wamr-compteur.patch
CORRECTIF_SHA256=886a8304b39ad3bb2b1c533228f086ad8121c4a3a0e9125bf050cfa394463646
sortie=$sources/../wamr-$variante
# Revérifie la source (empreinte recalculée ; récupérée de nouveau si elle a changé).
sh "$racine/banc/wasm/sources.sh" wamr "$sources" > /dev/null
[ -f "$source/core/iwasm/include/wasm_export.h" ] || {
	echo "wamr : source absente de $source" >&2
	exit 1
}

reglages="-DWAMR_BUILD_INTERP=1 -DWAMR_BUILD_FAST_INTERP=1 -DWAMR_BUILD_INSTRUCTION_METERING=1 \
-DWAMR_BUILD_AOT=0 -DWAMR_BUILD_JIT=0 -DWAMR_BUILD_FAST_JIT=0 \
-DWAMR_BUILD_LIBC_BUILTIN=0 -DWAMR_BUILD_LIBC_WASI=0 -DWAMR_BUILD_THREAD_MGR=0 \
-DWAMR_BUILD_LIB_PTHREAD=0 -DWAMR_BUILD_LIB_WASI_THREADS=0 -DWAMR_BUILD_SHARED_MEMORY=0 \
-DWAMR_BUILD_MULTI_MODULE=0 -DWAMR_BUILD_MINI_LOADER=0 -DWAMR_BUILD_SIMD=0 -DWAMR_BUILD_REF_TYPES=0 \
-DWAMR_BUILD_BULK_MEMORY=1 -DWAMR_DISABLE_HW_BOUND_CHECK=1 -DWAMR_BUILD_INVOKE_NATIVE_GENERAL=1 \
-DWAMR_DISABLE_WRITE_GS_BASE=1 -DWAMR_DISABLE_WAKEUP_BLOCKING_OP=1"
lu=$(sha256sum "$correctif" | cut -d' ' -f1)
if [ "$lu" != "$CORRECTIF_SHA256" ]; then
	echo "wamr : empreinte de $correctif inattendue ($lu)" >&2
	exit 1
fi
temoin="$(cat "$sources/wamr-src.verifie") | correctif $CORRECTIF_SHA256 | $cc | $options | $reglages"
if [ -f "$sortie/libiwasm.a" ] && [ "$(cat "$sortie/temoin" 2>/dev/null)" = "$temoin" ]; then
	exit 0
fi
rm -rf "$sortie"
mkdir -p "$sortie"
# Copie corrigée de la source (27 Mio), pour cette construction seulement.
patchee=$sortie/source
mkdir -p "$patchee"
(cd "$source" && tar --exclude=./.git -cf - .) | (cd "$patchee" && tar -xf -)
patch -d "$patchee" -p1 --forward --batch < "$correctif" > /dev/null || {
	echo "wamr : correctif $correctif non appliqué" >&2
	exit 1
}
# shellcheck disable=SC2086 # reglages : liste d'options, découpée exprès
cmake -S "$patchee/product-mini/platforms/linux" -B "$sortie/cmake" -DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_C_COMPILER="$cc" -DCMAKE_C_FLAGS="$options" -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
	$reglages > "$sortie/cmake.txt" 2>&1 || { cat "$sortie/cmake.txt" >&2; exit 1; }
cmake --build "$sortie/cmake" --target vmlib -j 4 > "$sortie/construction.txt" 2>&1 ||
	{ tail -40 "$sortie/construction.txt" >&2; exit 1; }
mv "$sortie/cmake/libiwasm.a" "$sortie/libiwasm.a"
# Le dossier de construction (objets, environ 10 Mio) n'est plus utile.
rm -rf "$sortie/cmake" "$patchee"
echo "$temoin" > "$sortie/temoin"
echo "WAMR 2.4.6 ($variante) construit dans $sortie"
