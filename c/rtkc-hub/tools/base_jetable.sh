#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Lance une commande avec une base PostgreSQL jetable : grappe neuve dans un dossier temporaire,
# écoute sur 127.0.0.1 seulement (port libre tiré au hasard), effacée à la fin quoi qu'il arrive.
# La commande reçoit l'adresse de la base dans MH_PUB_DB_URL. Aucun mot de passe : la grappe
# n'accepte que la boucle locale et disparaît avec le dossier.
#
#   tools/base_jetable.sh commande [arguments…]
#
# PG_BIN : dossier d'initdb et pg_ctl (par défaut, la plus récente version installée).
set -euo pipefail
[ $# -ge 1 ] || { echo "usage : $0 commande [arguments…]" >&2; exit 2; }
if [ -z "${PG_BIN:-}" ]; then
	PG_BIN=$(ls -d /usr/lib/postgresql/*/bin 2>/dev/null | sort -V | tail -1)
fi
[ -x "$PG_BIN/initdb" ] && [ -x "$PG_BIN/pg_ctl" ] || { echo "base_jetable : initdb ou pg_ctl absent (PG_BIN=$PG_BIN)" >&2; exit 1; }

dossier=$(mktemp -d "${TMPDIR:-/tmp}/base-jetable.XXXXXX")
# initdb refuse root : sous root, la grappe appartient à l'utilisateur postgres.
lancer() {
	if [ "$(id -u)" -eq 0 ]; then
		runuser -u postgres -- "$@"
	else
		"$@"
	fi
}
if [ "$(id -u)" -eq 0 ]; then
	chown postgres:postgres "$dossier"
fi
arreter() {
	lancer "$PG_BIN/pg_ctl" -D "$dossier/donnees" -m immediate stop >/dev/null 2>&1 || true
	rm -rf "$dossier"
}
trap arreter EXIT

lancer "$PG_BIN/initdb" -D "$dossier/donnees" -U postgres --auth=trust --no-locale -E UTF8 >/dev/null
# Le port tiré peut déjà être pris (autre base jetable lancée en parallèle, service d'essai) :
# jusqu'à 5 essais, chacun sur un nouveau port. Après le dernier échec, le journal du serveur
# est montré, pour que la cause se lise dans la sortie au lieu du seul « could not start server ».
essai=1
while :; do
	port=$(( 20000 + RANDOM % 20000 ))
	if lancer "$PG_BIN/pg_ctl" -D "$dossier/donnees" -l "$dossier/journal.log" -w -t 120 \
		-o "-h 127.0.0.1 -p $port -k $dossier -c fsync=off" start >/dev/null; then
		break
	fi
	if [ "$essai" -ge 5 ]; then
		echo "base_jetable : PostgreSQL n'a pas démarré après $essai essais ; fin du journal :" >&2
		tail -n 40 "$dossier/journal.log" >&2 || true
		exit 1
	fi
	echo "base_jetable : démarrage refusé sur le port $port (essai $essai), nouvel essai" >&2
	lancer "$PG_BIN/pg_ctl" -D "$dossier/donnees" -m immediate stop >/dev/null 2>&1 || true
	essai=$(( essai + 1 ))
done
# gssencmode=disable : pas de tentative de chiffrement Kerberos (GSSAPI) sur cette base locale ;
# sinon libpq charge libkrb5, qui garde un cache jusqu'à la fin du programme (150 octets que
# valgrind compte, dans une bibliothèque qui n'est pas la nôtre).
export MH_PUB_DB_URL="postgres://postgres@127.0.0.1:$port/postgres?gssencmode=disable"
export MH_PUB_DB_DOSSIER="$dossier" # sa prise Unix, pour un essai qui a son propre réseau
"$@"
