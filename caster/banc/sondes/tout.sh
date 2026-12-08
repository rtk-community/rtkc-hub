#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Rejoue toutes les sondes contre CASTER_REF et écrit leurs sorties brutes dans
# banc/sondes/transcriptions/ (chemin du dépôt remplacé par <dépôt>). Environ 8 min (p6 : délais
# longs, joués en parallèle sur leurs propres ports). Usage : CASTER_REF=… banc/sondes/tout.sh
set -u
: "${CASTER_REF:?donner le binaire à sonder : CASTER_REF=/chemin/caster}"
ICI=$(cd "$(dirname "$0")" && pwd)
DEPOT=$(cd "$ICI/../.." && pwd)
T="$ICI/transcriptions"
mkdir -p "$T"
propre() { sed -e "s|$DEPOT|<dépôt>|g" -e "s|${DEPOT%/*}/[^ |']*|<dépôt>…|g" > "$1"; }
python3 -I "$ICI/p6.py" p6a 400 'ntripsrv_default_read_timeout: 1000\n' 25200 2>&1 | propre "$T/p6a.txt" &
python3 -I "$ICI/p6.py" p6b 100 'ntripsrv_default_read_timeout: 20\n' 25210 2>&1 | propre "$T/p6b.txt" &
python3 -I "$ICI/p6.py" p6c 100 'idle_max_delay: 7\nsource_read_timeout: 12\n' 25220 2>&1 | propre "$T/p6c.txt" &
python3 -I "$ICI/p6.py" p6d 400 'ntripsrv_default_read_timeout: 1000\nsource_read_timeout: 1000\n' 25230 2>&1 | propre "$T/p6d.txt" &
python3 -I "$ICI/p6.py" p6e 100 'ntripsrv_default_read_timeout: 1000\nsource_read_timeout: 0\nidle_max_delay: 0\n' 25240 2>&1 | propre "$T/p6e.txt" &
for p in p1 p2b p3 p4 p5 p7b p8 p8b p9 p10 p11 p12 p13 p14 p14f p14g p15 p16 p17 p18 p19 p20 p21 p22 p23 p24; do
	echo "== $p"
	python3 -I "$ICI/$p.py" 2>&1 | propre "$T/$p.txt"
done
wait
echo "sondes : transcriptions dans $T"
