#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Interpréteur des recettes qui comparent le hub C à un oracle Rust, quand le hub Rust est absent
# (sortie du Rust, docs/hub-c/sortie-du-rust.md ; posé par le Makefile, jamais lancé à la main).
set -eu
echo "$1 : impossible, hub Rust absent (crates/hub) : comparaison au Rust seulement, voir docs/hub-c/instantane-parite.md" >&2
exit 1
