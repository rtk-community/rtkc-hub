#!/usr/bin/env bash
# Profil du back-office pendant un palier de capacité (docs/exploitation/capacite.md).
#
#   scripts/capacite/profil.sh <journal du palier> <fichier de sortie> [durée en s, défaut 40]
#
# À lancer à côté de palier.sh (dont la sortie va dans <journal>) : attend le début de la mesure,
# laisse 30 s, puis relève avec « perf » où le programme « backoffice » passe son temps, et écrit
# le classement des fonctions (temps cumulé) dans <fichier de sortie>.txt.
# Il faut être root, et qu'une seule pile tourne sur la machine. Rien ne sort de la machine.
set -euo pipefail
J=${1:?journal du palier}; O=${2:?fichier de sortie}; D=${3:-40}
# Sous Ubuntu, /usr/bin/perf refuse de tourner si le noyau n'est pas celui du paquet : on prend
# d'abord le programme lui-même.
PERF=$(find /usr/lib/linux-tools -name perf -type f 2>/dev/null | head -n 1)
[ -n "$PERF" ] || PERF=$(command -v perf || true)
[ -n "$PERF" ] || { echo "perf introuvable (paquet linux-tools)" >&2; exit 2; }
until grep -q "^== Mesure" "$J" 2>/dev/null; do sleep 5; done
sleep 30
PID=$(pgrep -x backoffice | head -n 1)
[ -n "$PID" ] || { echo "aucun programme « backoffice » en marche" >&2; exit 2; }
echo "programme profilé : PID $PID, $(readlink "/proc/$PID/exe")"
# Horloge logicielle (pas de compteur matériel dans une machine virtuelle) ; chaînes d'appel par
# les informations de débogage (le hub C est compilé sans pointeur de cadre).
"$PERF" record -F 199 -e cpu-clock --call-graph dwarf,16384 -p "$PID" -o "$O" -- sleep "$D" 2>&1 | tail -n 1
{
  echo "# Répartition par bibliothèque (temps propre)"
  "$PERF" report -i "$O" --stdio --no-children --sort dso -g none 2>/dev/null | grep -v '^#' | grep -v '^$' | head -n 10
  echo; echo "# Fonctions, temps cumulé (appelées comprises) puis temps propre"
  "$PERF" report -i "$O" --stdio --children --sort symbol -g none 2>/dev/null | grep -v '^#' | grep -v '^$' | grep -v ' 0x0000' | head -n 40
} > "$O.txt"
echo "classement : $O.txt"
