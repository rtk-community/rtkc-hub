#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Construit la bibliothèque nats.c (Apache-2.0) pour caster-nats, à une version figée, depuis
# son dépôt d'origine (github.com/nats-io/nats.c) : étiquette clonée par git, commit vérifié,
# puis empreinte SHA-256 du contenu (fichiers triés) vérifiée avant tout usage. Le paquet
# libnats-dev d'Ubuntu 24.04 (3.7.0) n'est pas employé : construit avec libsodium et l'ancienne
# API « streaming », que la note des modules n'admet pas (docs/extensions/modules-externes.md
# § 2), et sa poignée TLS bloque sans délai. Options : TLS seulement, sans libsodium, sans
# streaming, sans exemples, bibliothèque statique, options de durcissement du caster.
# Voir THIRD_PARTY.md.
#
#   outils/nats.sh DOSSIER        (le Makefile passe build/tiers)
#
# NATS_SOURCE=DOSSIER : source déjà récupérée (machine sans réseau) ; l'empreinte du contenu
# est vérifiée de même.

set -eu

VERSION=3.15.0
DEPOT=https://github.com/nats-io/nats.c
# Commit de l'étiquette v3.15.0 (16/11/2026).
COMMIT=23f51ca6ee7daeec2536cdb38aeb702967baa17a
# Empreinte du contenu : SHA-256 de la liste « sha256sum » des fichiers ordinaires hors .git,
# triés par nom (LC_ALL=C). Tout autre type (lien symbolique, tube, périphérique…) est refusé.
SHA256=a822807b19b5962b958ff1d1b8adf104694e562d4ef600381abd30c48740f5ec

empreinte() {
	(
		cd "$1"
		autres=$(find . -path ./.git -prune -o ! -type f ! -type d -print)
		if [ -n "$autres" ]; then
			echo "nats.c : élément qui n'est ni un fichier ni un dossier dans la source, refusée" >&2
			exit 1
		fi
		find . -path ./.git -prune -o -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum |
			sha256sum | cut -d' ' -f1
	)
}

if [ $# -ne 1 ]; then
	echo "utilisation : $0 DOSSIER" >&2
	exit 2
fi
dossier=$1
prefixe=$dossier/nats
source=$dossier/nats.c-$VERSION
# Déjà construite : gardée seulement si la source qui l'a produite est là et a toujours la bonne
# empreinte (un fichier « version » seul ne prouve rien).
if [ -f "$prefixe/lib/libnats_static.a" ] && [ -f "$prefixe/include/nats/nats.h" ] &&
	[ "$(cat "$prefixe/version" 2>/dev/null)" = "$VERSION $SHA256" ] && [ -d "$source" ] &&
	[ "$(empreinte "$source")" = "$SHA256" ]; then
	exit 0
fi

mkdir -p "$dossier"
rm -rf "$source" "$source.part" "$dossier/nats-build" "$prefixe"
if [ -n "${NATS_SOURCE:-}" ]; then
	# Jamais un lien : la copie se ferait vers le dossier de l'exploitant (suppression de son .git,
	# construction depuis un dossier qui peut changer après la vérification).
	if [ -L "$NATS_SOURCE" ] || [ ! -d "$NATS_SOURCE" ]; then
		echo "nats.c : NATS_SOURCE doit être un dossier, pas un lien" >&2
		exit 1
	fi
	mkdir "$source.part"
	cp -R "$NATS_SOURCE/." "$source.part"
else
	git -c advice.detachedHead=false clone -q --depth 1 --branch "v$VERSION" "$DEPOT" "$source.part"
	lu=$(git -C "$source.part" rev-parse HEAD)
	if [ "$lu" != "$COMMIT" ]; then
		echo "nats.c : l'étiquette v$VERSION désigne $lu au lieu de $COMMIT, source refusée" >&2
		rm -rf "$source.part"
		exit 1
	fi
fi
rm -rf "$source.part/.git"
lu=$(empreinte "$source.part")
if [ "$lu" != "$SHA256" ]; then
	echo "nats.c : empreinte du contenu inattendue ($lu), source refusée" >&2
	rm -rf "$source.part"
	exit 1
fi
mv "$source.part" "$source"

durci="-O2 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE"
cmake -S "$source" -B "$dossier/nats-build" -DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_C_COMPILER="${CC_GCC:-gcc-14}" -DCMAKE_C_FLAGS="$durci" \
	-DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_PREFIX="$prefixe" \
	-DCMAKE_INSTALL_LIBDIR=lib \
	-DNATS_BUILD_WITH_TLS=ON -DNATS_BUILD_TLS_FORCE_HOST_VERIFY=ON \
	-DNATS_BUILD_USE_SODIUM=OFF -DNATS_BUILD_STREAMING=OFF \
	-DNATS_BUILD_EXAMPLES=OFF -DNATS_BUILD_LIB_SHARED=OFF -DNATS_BUILD_LIB_STATIC=ON \
	-DNATS_COMPILER_HARDENING=ON -DBUILD_TESTING=OFF >"$dossier/nats-cmake.txt" 2>&1 ||
	{ cat "$dossier/nats-cmake.txt" >&2; exit 1; }
cmake --build "$dossier/nats-build" --target install -j 2 >"$dossier/nats-build.txt" 2>&1 ||
	{ tail -40 "$dossier/nats-build.txt" >&2; exit 1; }
echo "$VERSION $SHA256" >"$prefixe/version"
echo "nats.c $VERSION construit dans $prefixe (TLS seulement, statique)"
