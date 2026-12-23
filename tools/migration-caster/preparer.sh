#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Préparer les sources du Hub dans un dossier vide. Garder la copie épinglée intacte.
set -eu
[ "$#" -eq 3 ] || exit 2
case "$3" in production|essais) ;; *) exit 2 ;; esac
adaptation=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
origine=$(CDPATH='' cd -- "$1" && pwd -P)
cible=$(CDPATH='' cd -- "$2" && pwd -P)
case "$cible/" in "$origine/"*) echo "Sortie dans la copie épinglée interdite" >&2; exit 1 ;; esac
[ -z "$(ls -A "$cible")" ] || { echo "Le dossier de préparation doit être vide" >&2; exit 1; }

cd "$cible"
cp -pR "$origine/Makefile" "$origine/src" "$origine/proto" "$origine/outils" .
cp -pR "$origine/banc" .
adapter() {
    # Le correctif sans lignes de contexte est lié à des contenus exacts des deux côtés.
    sha256sum --check --strict --quiet "$adaptation/$1-avant.sha256"
    patch --batch --silent --fuzz=0 -p1 < "$adaptation/$1.patch"
    sha256sum --check --strict --quiet "$adaptation/$1-apres.sha256"
    # Conserver le fonctionnement incrémental de make entre deux copies temporaires.
    while read -r somme nom; do
        reference="$adaptation/$1.patch"
        if [ "$origine/$nom" -nt "$reference" ]; then reference="$origine/$nom"; fi
        touch -r "$reference" "$nom"
    done < "$adaptation/$1-apres.sha256"
}
adapter src
if [ "$3" = essais ]; then
    cp -pR "$origine/tests" "$origine/docs" "$origine/fuzz" "$origine/essais" \
        "$origine/Dockerfile" "$origine/.dockerignore" .
    adapter tests
fi
