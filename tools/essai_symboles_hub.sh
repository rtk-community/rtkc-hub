#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Deux arguments, archive de confiance et répertoire des exécutables livrés.
set -eu
export LC_ALL=C
test "$#" = 2
bin=$(realpath "$2")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tar -xzf "$1" -C "$work"
cd "$work"
sha256sum --check --quiet SHA256SUMS
test "$(wc -l < BUILD_IDS)" -eq 10
for name in backoffice mh-poller gnss-qc gnss-transform gnss-ppp gnss-ssr gnss-sim hubctl hub-host rtkc-mcp; do
    exe="bin/$name"
    dbg="bin/.debug/$name.debug"
    cmp "$bin/$name" "$exe"
    id=$(readelf -n "$exe" | awk '/Build ID:/{print $3}')
    test -n "$id"
    grep -Fxq "$id  $name" BUILD_IDS
    test "$id" = "$(readelf -n "$dbg" 2>/dev/null | awk '/Build ID:/{print $3}')"
    readelf -p .gnu_debuglink "$exe" | grep -Fq "$name.debug"
    readelf -SW "$dbg" 2>/dev/null | grep -q ' \.debug_info '
    if readelf -SW "$exe" | grep -q ' \.debug_info '; then exit 1; fi
    addr=$(nm -n "$exe" | awk '$3=="main"{print $1}')
    test -n "$addr"
    line=$(addr2line -e "$dbg" "0x$addr")
    printf '%s %s %s\n' "$name" "$id" "$line"
    printf '%s\n' "$line" | grep -Eq ':[1-9][0-9]*( |$)'
done
