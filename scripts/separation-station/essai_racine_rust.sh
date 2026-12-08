#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Variante « oracle/ » du dépôt Station, essai 1 : la Station C trouve la Station Rust par le réglage ST16RUST.
# Copie du commit donné, Station Rust déplacée dans oracle/, puis :
#  a) interface web engendrée avec ST16RUST=../oracle ;
#  b) commandes cargo des 5 cibles « station-rust-* » lancées dans ../oracle ;
#  c) appels de gen_ui.py des cibles de fuzz avec la racine ../oracle ;
#  d) banc API : fichier RINEX trouvé sous la racine donnée.
#   usage : essai_racine_rust.sh <dépôt> <commit>
set -uo pipefail
depot=$1 commit=$2 t=$(mktemp -d)
git -C "$depot" archive "$commit" | tar -x -C "$t"
mkdir "$t/oracle"; mv "$t/crates" "$t/Cargo.toml" "$t/Cargo.lock" "$t/oracle/"
e=0
make -s -C "$t/c_port" ST16RUST=../oracle BUILD=b b/gen/st_ui_data.c >"$t/a.log" 2>&1 \
  && echo "ok   a interface engendrée" || { echo "FAUX a : $(tail -1 "$t/a.log")"; e=$((e+1)); }
for c in station-rust-cli station-rust-diag station-rust-majour station-rust-miseenroute station-rust-reseau; do
  if make -n -C "$t/c_port" ST16RUST=../oracle "$c" 2>/dev/null | grep -q '^cd \.\./oracle && '; then echo "ok   b $c"; else echo "FAUX b $c : cargo pas lancé dans ../oracle"; e=$((e+1)); fi
done
n2=$(cd "$t/c_port" && grep -h "gen_ui.py \$(abspath" station-*/*.mk | grep -c 'ST16RUST')
[ "$n2" = 5 ] && echo "ok   c 5 appels de gen_ui.py par ST16RUST" || { echo "FAUX c : $n2 appels sur 5 par ST16RUST"; e=$((e+1)); }
r=$(cd "$t/c_port/station-reseau/banc" && ST_RUST_RACINE="$t/oracle" python3 -I -c "
import os
src=open('api.py').read(); src=src[:src.index('RUST, CBIN')]
g={'__file__': os.path.abspath('api.py')}; exec(src, g); print(os.path.exists(g['RINEX']))" 2>&1 | tail -1)
[ "$r" = True ] && echo "ok   d banc API : RINEX trouvé" || { echo "FAUX d banc API : RINEX introuvable ($r)"; e=$((e+1)); }
rm -rf "$t"
echo "essai ST16RUST : $e écarts"; [ "$e" = 0 ]
