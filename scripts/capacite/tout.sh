#!/usr/bin/env bash
# Joue les paliers de la mesure de capacité pour une machine simulée, du plus petit au plus grand,
# et s'arrête au premier palier qui n'est pas tenu (protocole : docs/exploitation/capacite.md).
#
#   scripts/capacite/tout.sh serveur                 # 100, 500, 1 000, 5 000, 10 000
#   scripts/capacite/tout.sh pi4 100 500             # seulement ces paliers
#
# RESULTATS=<dossier> pour garder les relevés (un sous-dossier par palier) ; CONSTRUIRE=0 si les
# images sont déjà construites. Sortie : 0 si tous les paliers demandés sont tenus.
set -uo pipefail
ICI="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MACHINE=${1:?serveur ou pi4}; shift
if [ "$MACHINE" = grand-reseau ]; then exec python3 -IB "$ICI/grand_reseau.py" "$@"; fi
if [ "$#" -gt 0 ]; then PALIERS=("$@"); else PALIERS=(100 500 1000 5000 10000); fi
BASE="${RESULTATS:-$(mktemp -d /var/tmp/capacite-resultats.XXXXXX)}"
LIMITE=$(ulimit -Hn); [ "$LIMITE" = unlimited ] && LIMITE=1000000
rc=0
for n in "${PALIERS[@]}"; do
  echo; echo "######## $MACHINE, $n Stations"
  # Le caster tient un fichier ouvert par Station, un par flux suivi par le contrôle qualité et un
  # par rover : au-delà de la limite de la machine d'essai, le palier ne peut pas être produit.
  if [ $((3 * n + 200)) -gt "$LIMITE" ]; then
    echo "palier $n non joué : limite de la machine d'essai ($LIMITE fichiers ouverts par processus, il en faut environ $((3 * n)))"
    rc=3; break
  fi
  mkdir -p "$BASE/$MACHINE-$n"
  RESULTATS="$BASE/$MACHINE-$n" "$ICI/palier.sh" "$n" "$MACHINE" 2>&1 | tee "$BASE/$MACHINE-$n/palier.log"
  r=${PIPESTATUS[0]}
  export CONSTRUIRE=0
  if [ "$r" != 0 ]; then rc=$r; echo "palier $n non tenu (code $r) : on s'arrête là pour « $MACHINE »"; break; fi
done
echo; echo "relevés : $BASE"
exit "$rc"
