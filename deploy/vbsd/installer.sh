# SPDX-License-Identifier: AGPL-3.0-or-later
# shellcheck shell=bash
# Relais : le moteur du VBS est rangé dans tiers/vbsd/. Gardé pour qu'un update.sh d'avant ce rangement,
# encore en mémoire pendant qu'il récupère la nouvelle version, trouve toujours ses fonctions.
# shellcheck source=tiers/vbsd/installer.sh
. tiers/vbsd/installer.sh
