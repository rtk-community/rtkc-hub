#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Séparer après liaison. Ne remplacer les programmes qu'une fois l'archive produite.
set -eu
export LC_ALL=C
erreur() {
    printf '%s — %s\n' "$name" "$1" >&2
    exit 1
}
name=symboles-hub
[ "$#" = 3 ] || erreur 'arguments attendus : dossier des programmes, dossier privé, version'
bin=$(realpath "$1") || erreur 'dossier de programmes inaccessible'
[ -d "$bin" ] || erreur 'dossier des programmes absent'
mkdir -p "$2" || erreur 'création du dossier de diagnostic impossible'
dest=$(realpath "$2") || erreur 'dossier de diagnostic inaccessible'
version=$3
arch=${DEB_HOST_ARCH:-$(dpkg --print-architecture)}
case "$arch" in ""|*[!a-z0-9-]*) erreur 'architecture incorrecte' ;; esac
case "$version" in ""|[!0-9]*|*[!0-9A-Za-z.-]*) erreur 'version incorrecte' ;; esac
work=$(mktemp -d) || erreur 'création du dossier de travail impossible'
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin/.debug" || erreur 'création de bin/.debug impossible'
identifiant() {
    readelf -n "$1" 2>/dev/null | awk '/Build ID:/{print $3}'
}
for exe in "$bin"/* "$bin"/.[!.]* "$bin"/..?*; do
    [ -e "$exe" ] || [ -L "$exe" ] || continue
    name=${exe##*/}
    case "$name" in [!a-zA-Z0-9]*|*[!a-zA-Z0-9_.-]*) erreur 'nom de programme incorrect' ;; esac
    [ -f "$exe" ] && [ ! -L "$exe" ] && [ -x "$exe" ] || erreur 'fichier ordinaire exécutable attendu'
    debug="$work/bin/.debug/$name.debug"
    out="$work/bin/$name"
    ref=$(identifiant "$exe")
    [ -n "$ref" ] || erreur 'identifiant de construction ELF absent'
    objcopy --only-keep-debug "$exe" "$debug" || erreur 'extraction des symboles impossible'
    objcopy --strip-debug --add-gnu-debuglink="$debug" "$exe" "$out" || erreur 'séparation des symboles impossible'
    [ "$ref" = "$(identifiant "$debug")" ] || erreur 'identifiant des symboles différent'
    [ "$ref" = "$(identifiant "$out")" ] || erreur 'identifiant du programme modifié'
    readelf -SW "$debug" 2>/dev/null | grep -q ' \.debug_info ' || erreur 'informations DWARF absentes'
    readelf -SW "$out" | grep -q ' \.gnu_debuglink ' || erreur 'lien GNU absent'
    if readelf -SW "$out" | grep -q ' \.debug_info '; then erreur 'informations DWARF encore présentes'; fi
    printf '%s  %s\n' "$ref" "$name" >> "$work/BUILD_IDS" || erreur 'écriture de BUILD_IDS impossible'
done
name=symboles-hub
cd "$work"
[ -s BUILD_IDS ] || erreur 'aucun programme à traiter'
printf '%s\n' "$version" > VERSION || erreur 'écriture de VERSION impossible'
printf '%s\n' "$arch" > ARCH || erreur 'écriture de ARCH impossible'
sha256sum ARCH VERSION BUILD_IDS bin/* bin/.debug/* > SHA256SUMS || erreur 'calcul des empreintes impossible'
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
    -czf "$dest/hub-$version-$arch-debug.tar.gz" ARCH VERSION BUILD_IDS SHA256SUMS bin ||
    erreur 'création de l’archive impossible'
for exe in "$work"/bin/*; do
    name=${exe##*/}
    install -m 755 "$exe" "$bin/$name" || erreur 'installation du programme allégé impossible'
done
