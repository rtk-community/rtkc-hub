#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Entretien autonome d'un volume dédié, y compris sans moteur ni lanceur.
set -eu
if [ "$#" -ne 3 ] || { [ "$1" != --une-fois ] && [ "$1" != --veiller ]; }; then
  printf 'Usage : sh purge.sh --une-fois|--veiller DOSSIER_CONFIG DOSSIER_JOURNAL\n' >&2
  exit 2
fi
dossier=$(dirname "$0")
. "$dossier/journal.sh"
. "$dossier/supervision.sh"
case "$1" in
  --une-fois) vbs_passage "$2" "$3" ;;
  --veiller)
    trap 'exit 0' INT TERM
    vbs_veiller "$2" "$3"
    ;;
esac
