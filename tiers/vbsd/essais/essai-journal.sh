#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Contrat de la purge utilisée par le lanceur externe et essai_vbs_journal.py.
set -eu
. "$(dirname "$0")/../journal.sh"

tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
conf=$tmp/journal.conf
verifier_jours() {
  lu=$(journal_jours "$conf")
  [ "$lu" = "$1" ] || { echo "journal.conf : $1 attendu, $lu lu" >&2; exit 1; }
}

verifier_jours 0
for valeur in 0 1 7 30 182; do
  printf 'jours=%s\n' "$valeur" > "$conf"
  verifier_jours "$valeur"
done
for valeur in 07 00 183 1000 -1 ' 3' '3x'; do
  printf 'jours=%s\n' "$valeur" > "$conf"
  verifier_jours 0
done
printf 'jours=07\njours=3\n' > "$conf"
verifier_jours 0
printf '# commentaire\njours=\njours=5\r\njours=9\000\njours=4' > "$conf"
verifier_jours 4
printf '%4096s\njours=7\n' '' > "$conf"
verifier_jours 0
printf 'jours=182\n' > "$tmp/cible"
ln -s cible "$tmp/lien"
[ "$(journal_jours "$tmp/lien")" = 0 ]
echo "ok    lecture de journal.conf, bornes et défaut sans conservation"

d="$tmp/dossier du journal"
mkdir "$d" "$d/vbsd-2000-01-03.log"
ln -s ../cible "$d/vbsd-2000-01-02.log"
mkfifo "$d/vbsd-2000-01-04.log"
touch "$d/vbsd-2000-01-01.log" "$d/vbsd-9999-12-31.log" "$d/vbsd-2000-1-01.log" "$d/autre.log"
for valeur in '' -1 07 183 '2x'; do
  if journal_purger "$d" "$valeur"; then
    echo "Durée de purge invalide acceptée" >&2
    exit 1
  fi
done
n=$(journal_purger "$d" 182)
[ "$n" = 1 ] && [ ! -e "$d/vbsd-2000-01-01.log" ] && [ -f "$d/vbsd-9999-12-31.log" ] || exit 1
n=$(journal_purger "$d" 0)
[ "$n" = 1 ] && [ ! -e "$d/vbsd-9999-12-31.log" ] || exit 1
[ -L "$d/vbsd-2000-01-02.log" ] && [ -f "$tmp/cible" ] || exit 1
[ -d "$d/vbsd-2000-01-03.log" ] && [ -p "$d/vbsd-2000-01-04.log" ] || exit 1
[ -f "$d/vbsd-2000-1-01.log" ] && [ -f "$d/autre.log" ] || exit 1
n=$(journal_purger "$d" 0)
[ "$n" = 0 ]
echo "ok    purge limitée aux fichiers ordinaires nommés vbsd-AAAA-MM-JJ.log"
