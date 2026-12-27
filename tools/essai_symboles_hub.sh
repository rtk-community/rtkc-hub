#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Deux arguments, archive de confiance et répertoire des exécutables livrés.
set -eu
export LC_ALL=C
erreur() {
    printf '%s — %s\n' "$name" "$1" >&2
    exit 1
}
name=essai-symboles
[ "$#" = 2 ] || erreur 'archive et dossier des programmes attendus'
bin=$(realpath "$2") || erreur 'dossier des programmes inaccessible'
[ -d "$bin" ] || erreur 'dossier des programmes absent'
work=$(mktemp -d) || erreur 'création du dossier de travail impossible'
trap 'rm -rf "$work"' EXIT
tar -xzf "$1" -C "$work" || erreur 'extraction de l’archive impossible'
cd "$work"
[ -s BUILD_IDS ] || erreur 'BUILD_IDS absent ou vide'
mkdir vus || erreur 'initialisation de la liste de contrôle impossible'
while read -r id name reste || [ -n "$id$name$reste" ]; do
    case "$name" in ""|[!a-zA-Z0-9]*|*[!a-zA-Z0-9_.-]*) erreur 'nom invalide dans BUILD_IDS' ;; esac
    case "$id" in ""|*[!a-f0-9]*) erreur 'identifiant invalide dans BUILD_IDS' ;; esac
    [ -z "$reste" ] || erreur 'champ supplémentaire dans BUILD_IDS'
    mkdir "vus/$name" 2>/dev/null || erreur 'entrée en double dans BUILD_IDS'
    exe="bin/$name"
    dbg="bin/.debug/$name.debug"
    [ -f "$bin/$name" ] && [ -x "$bin/$name" ] && [ ! -L "$bin/$name" ] ||
        erreur 'programme livré absent ou non exécutable'
    [ -f "$exe" ] && [ ! -L "$exe" ] || erreur 'exécutable absent de l’archive'
    [ -f "$dbg" ] && [ ! -L "$dbg" ] || erreur 'symboles absents de l’archive'
    cmp -s "$bin/$name" "$exe" || erreur 'exécutable livré différent de l’archive'
    [ "$id" = "$(readelf -n "$exe" | awk '/Build ID:/{print $3}')" ] ||
        erreur 'identifiant du programme différent de BUILD_IDS'
    [ "$id" = "$(readelf -n "$dbg" 2>/dev/null | awk '/Build ID:/{print $3}')" ] ||
        erreur 'identifiant des symboles différent de BUILD_IDS'
    readelf -p .gnu_debuglink "$exe" | awk '{print $NF}' | grep -Fxq "$name.debug" ||
        erreur 'lien GNU absent ou incorrect'
    readelf -SW "$dbg" 2>/dev/null | grep -q ' \.debug_info ' || erreur 'informations DWARF absentes'
    if readelf -SW "$exe" | grep -q ' \.debug_info '; then erreur 'informations DWARF encore présentes'; fi
    addr=$(nm -n "$exe" | awk '$3=="main"{print $1}')
    [ -n "$addr" ] || erreur 'symbole main introuvable'
    line=$(addr2line -e "$dbg" "0x$addr") || erreur 'lecture de la ligne source impossible'
    printf '%s\n' "$line" | grep -Eq ':[1-9][0-9]*( |$)' || erreur 'ligne de main introuvable'
    printf '%s %s %s\n' "$name" "$id" "$line"
done < BUILD_IDS
for f in "$bin"/* "$bin"/.[!.]* "$bin"/..?* bin/* bin/.debug/*; do
    [ -e "$f" ] || [ -L "$f" ] || continue
    name=${f##*/}
    case "$f" in bin/.debug/*) name=${name%.debug} ;; esac
    [ -d "vus/$name" ] || erreur 'fichier supplémentaire absent de BUILD_IDS'
done
name=SHA256SUMS
sha256sum --strict --check --quiet SHA256SUMS || erreur 'empreinte incorrecte ou manifeste illisible'
sha256sum ARCH VERSION BUILD_IDS bin/* bin/.debug/* > attendues || erreur 'calcul des empreintes impossible'
cmp -s attendues SHA256SUMS || erreur 'manifeste incomplet ou inattendu'
