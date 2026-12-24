#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Lance tests/test_journal_reprise.c en lui donnant de quoi arrêter et redémarrer la grappe jetable
# créée par tools/base_jetable.sh (même port, mêmes réglages). À lancer sous ce script :
#   tools/base_jetable.sh tools/essai_journal_reprise.sh programme
set -euo pipefail
[ $# -eq 1 ] && [ -n "${MH_PUB_DB_URL:-}" ] || { echo "usage : tools/base_jetable.sh $0 programme" >&2; exit 2; }
if [ -z "${PG_BIN:-}" ]; then
	PG_BIN=$(ls -d /usr/lib/postgresql/*/bin 2>/dev/null | sort -V | tail -1)
fi
lire() { "$PG_BIN/psql" "$MH_PUB_DB_URL" -XAtc "SHOW $1"; }
donnees=$(lire data_directory)
port=$(lire port)
prises=$(lire unix_socket_directories)
# Seulement la grappe jetable : jamais une autre base de la machine.
case "$donnees" in
*/base-jetable.*/donnees) ;;
*) echo "essai_journal_reprise : $donnees n'est pas une grappe jetable" >&2; exit 2 ;;
esac
qui=
[ "$(id -u)" -ne 0 ] || qui='runuser -u postgres --'
export PG_ARRET="$qui $PG_BIN/pg_ctl -D '$donnees' -m fast -w stop >/dev/null"
export PG_DEPART="$qui $PG_BIN/pg_ctl -D '$donnees' -l '$donnees/../journal.log' -w -t 120 -o '-h 127.0.0.1 -p $port -k $prises -c fsync=off' start >/dev/null"
"$1"
