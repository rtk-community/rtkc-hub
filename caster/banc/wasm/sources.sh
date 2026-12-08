#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Récupère la source d'un moteur WebAssembly candidat pour le banc de choix (banc/wasm/), à une
# version figée, depuis son dépôt d'origine : étiquette clonée par git, commit vérifié, puis
# empreinte SHA-256 du contenu vérifiée avant tout usage (même méthode que outils/nats.sh).
# Banc (docs/extensions/wasm-moteur.md) ; la source de WAMR, moteur retenu, sert aussi au caster
# (outils/wamr.sh, qui appelle ce script : une seule liste de versions et d'empreintes).
#
#   banc/wasm/sources.sh wamr|wasm3 DOSSIER
#
# Empreinte du contenu : SHA-256 de la liste triée (LC_ALL=C) des lignes « sha256sum » des
# fichiers ordinaires hors .git, suivie des lignes « lien CHEMIN -> CIBLE » des liens
# symboliques. Les liens (exemples pour cartes embarquées) sont ensuite supprimés : aucune
# construction ne peut les suivre. Tout autre type (tube, périphérique…) est refusé.

set -eu

if [ $# -ne 2 ]; then
	echo "utilisation : $0 wamr|wasm3 DOSSIER" >&2
	exit 2
fi
case $1 in
wamr)
	# WAMR 2.4.6 (17/11/2026), Apache-2.0 WITH LLVM-exception.
	VERSION=WAMR-2.4.6
	DEPOT=https://github.com/bytecodealliance/wasm-micro-runtime
	COMMIT=0fa421193212b3fb45c7f59ec53662cc2851fcc7
	SHA256=5f621161ad3c02beb47004c71085556814ccf83d511f8e81f1d057ae0881d129
	;;
wasm3)
	# wasm3 0.9.0 (24/08/2026), MIT.
	VERSION=v0.9.0
	DEPOT=https://github.com/wasm3/wasm3
	COMMIT=0cd38327f0c721e75172f4f1eeb55854dc0517af
	SHA256=8120a5f1978e87ee11be7bf1255bbcbfebd5a00db912c0184cf9bdd6ec2e24ce
	;;
*)
	echo "moteur inconnu : $1" >&2
	exit 2
	;;
esac
nom=$1
source=$2/$nom-src

empreinte() {
	(
		cd "$1"
		autres=$(find . -path ./.git -prune -o ! -type f ! -type d ! -type l -print)
		if [ -n "$autres" ]; then
			echo "$nom : élément qui n'est ni un fichier, ni un dossier, ni un lien : source refusée" >&2
			exit 1
		fi
		{
			find . -path ./.git -prune -o -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum
			find . -path ./.git -prune -o -type l -print | LC_ALL=C sort |
				while IFS= read -r l; do echo "lien $l -> $(readlink "$l")"; done
		} | sha256sum | cut -d' ' -f1
	)
}

# Un seul passage à la fois par dossier : « make -j » lance outils/wamr.sh pour plusieurs variantes
# ensemble, et deux récupérations dans le même dossier se détruisaient l'une l'autre (git : code
# 128). Verrou par mkdir (atomique, POSIX), rendu à la sortie ; le second passage attend, puis
# trouve la source déjà vérifiée. Verrou resté après un arrêt brutal : le message dit quoi faire.
mkdir -p "$2"
verrou=$source.verrou
attente=0
until mkdir "$verrou" 2> /dev/null; do
	if [ "$attente" -ge 900 ]; then
		echo "$nom : verrou $verrou tenu depuis 15 min ; si aucune construction ne tourne, supprimez ce dossier" >&2
		exit 1
	fi
	sleep 1
	attente=$((attente + 1))
done
trap 'rmdir "$verrou" 2> /dev/null || true' EXIT
trap 'exit 1' HUP INT TERM

# Déjà là : gardée seulement si l'empreinte, recalculée à chaque fois, est toujours la bonne (le
# témoin .verifie seul ne prouve rien : la source a pu changer depuis). Les liens ayant été
# supprimés après la première vérification, on compare à l'empreinte du contenu sans liens,
# notée dans le témoin.
if [ -d "$source" ] && [ -f "$source.verifie" ]; then
	note=$(cat "$source.verifie")
	sans_liens=${note##* }
	if [ "$note" = "$VERSION $SHA256 $sans_liens" ] && [ "$(empreinte "$source")" = "$sans_liens" ]; then
		exit 0
	fi
	echo "$nom : source déjà présente mais modifiée ou témoin ancien : nouvelle récupération" >&2
fi

rm -rf "$source" "$source.part" "$source.verifie"
git -c advice.detachedHead=false clone -q --depth 1 --branch "$VERSION" "$DEPOT" "$source.part"
lu=$(git -C "$source.part" rev-parse HEAD)
if [ "$lu" != "$COMMIT" ]; then
	echo "$nom : l'étiquette $VERSION désigne $lu au lieu de $COMMIT, source refusée" >&2
	rm -rf "$source.part"
	exit 1
fi
rm -rf "$source.part/.git"
lu=$(empreinte "$source.part")
if [ "$lu" != "$SHA256" ]; then
	echo "$nom : empreinte du contenu inattendue ($lu), source refusée" >&2
	rm -rf "$source.part"
	exit 1
fi
find "$source.part" -type l -exec rm -f {} +
sans_liens=$(empreinte "$source.part")
mv "$source.part" "$source"
echo "$VERSION $SHA256 $sans_liens" >"$source.verifie"
echo "$nom $VERSION vérifié dans $source"
