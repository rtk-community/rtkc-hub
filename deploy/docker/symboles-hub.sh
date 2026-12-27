#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Les exécutables sont déjà liés. L'archive est exportée hors de l'image de service.
set -eu
export LC_ALL=C
test "$#" = 3
bin=$(realpath "$1")
mkdir -p "$2"
dest=$(realpath "$2")
version=$3
arch=${DEB_HOST_ARCH:-$(dpkg --print-architecture)}
case "$arch" in ""|*[!a-z0-9-]*) exit 2 ;; esac
case "$version" in ""|*[!0-9.]*) exit 2 ;; esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin/.debug"
id() {
    readelf -n "$1" | awk '/Build ID:/{print $3}'
}
for exe in "$bin"/*; do
    test -f "$exe"
    test -x "$exe"
    name=$(basename "$exe")
    debug="$work/bin/.debug/$name.debug"
    ref=$(id "$exe")
    test -n "$ref"
    objcopy --only-keep-debug "$exe" "$debug"
    # strip-debug conserve la table des symboles utilisée par les diagnostics minimaux.
    objcopy --strip-debug --add-gnu-debuglink="$debug" "$exe" "$work/bin/$name"
    # Le fichier DWARF n'a plus d'interpréteur ELF. Exiger tout de même son identifiant.
    test "$ref" = "$(id "$debug" 2>/dev/null)"
    test "$ref" = "$(id "$work/bin/$name")"
    readelf -SW "$debug" 2>/dev/null | grep -q ' \.debug_info '
    readelf -SW "$work/bin/$name" | grep -q ' \.gnu_debuglink '
    if readelf -SW "$work/bin/$name" | grep -q ' \.debug_info '; then exit 1; fi
    printf '%s  %s\n' "$ref" "$name" >> "$work/BUILD_IDS"
done
cd "$work"
printf '%s\n' "$version" > VERSION
printf '%s\n' "$arch" > ARCH
sha256sum ARCH VERSION BUILD_IDS bin/* bin/.debug/* > SHA256SUMS
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
    -czf "$dest/hub-$version-$arch-debug.tar.gz" ARCH VERSION BUILD_IDS SHA256SUMS bin
for exe in "$bin"/*; do
    install -m 755 "$work/bin/$(basename "$exe")" "$exe"
done
