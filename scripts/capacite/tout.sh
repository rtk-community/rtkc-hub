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
if [[ ${1:-} == --help || ${1:-} == -h ]]; then
  echo "Usage : $0 serveur|pi4 [effectif ...]"
  echo "Sorties : 0 tenu, 1 manqué, 2 erreur d'usage ou de lancement, 3 limité par le banc, 4 non concluant."
  exit 0
fi
[[ $# -ge 1 ]] || exit 2
MACHINE=$1; shift
[[ "$MACHINE" == serveur || "$MACHINE" == pi4 ]] || exit 2
if [ "$#" -gt 0 ]; then PALIERS=("$@"); else PALIERS=(100 500 1000 5000 10000); fi
BASE="${RESULTATS:-$(mktemp -d /var/tmp/capacite-resultats.XXXXXX)}"
LIMITE=$(ulimit -Hn); [ "$LIMITE" = unlimited ] && LIMITE=1000000
rc=0
for n in "${PALIERS[@]}"; do
  [[ "$n" =~ ^(0|[1-9][0-9]*)$ ]] || exit 2
  echo; echo "######## $MACHINE, $n Stations"
  # Le caster tient un fichier ouvert par Station, un par flux suivi par le contrôle qualité et un
  # par rover : au-delà de la limite de la machine d'essai, le palier ne peut pas être produit.
  if [ $((3 * n + 200)) -gt "$LIMITE" ]; then
    echo "palier $n non joué : limite de la machine d'essai ($LIMITE fichiers ouverts par processus, il en faut environ $((3 * n)))"
    rc=3; break
  fi
  if [[ -e "$BASE/$MACHINE-$n" ]]; then echo "Relevés déjà présents, choisir un autre dossier"; rc=2; break; fi
  mkdir -p "$BASE/$MACHINE-$n" || exit 2
  RESULTATS="$BASE/$MACHINE-$n" "$ICI/palier.sh" "$n" "$MACHINE" 2>&1 | tee "$BASE/$MACHINE-$n/palier.log"
  codes=("${PIPESTATUS[@]}"); r=${codes[0]}
  if (( r == 0 && codes[1] != 0 )); then rc=4; break; fi
  export CONSTRUIRE=0
  if [ "$r" = 4 ]; then echo "palier $n non concluant (code 4)"; rc=4; break; fi
  if [ "$r" != 0 ]; then rc=$r; echo "palier $n non tenu (code $r) : on s'arrête là pour « $MACHINE »"; break; fi
  # Préserver le code historique du palier. Une divergence suspend la série.
  if ! python3 -c 'import json,sys
b=json.load(sys.stdin)
sys.exit(0 if b["stations"] == 0 or b["coupures"]["moins_de_un_pct"] is True else 1)' < "$BASE/$MACHINE-$n/bilan.json"; then
    echo "Série non concluante : critère écrit refusé ou indisponible"; rc=4; break
  fi
done
echo; echo "relevés : $BASE"
exit "$rc"
