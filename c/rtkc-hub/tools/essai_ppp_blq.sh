#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai de commande (#174) : `gnss-ppp post` dit toujours, sur la sortie d'erreur, qu'une
# surcharge océanique demandée n'est pas appliquée, avec ou sans --quiet.
#
#   c/rtkc-hub/tools/essai_ppp_blq.sh [chemin de gnss-ppp]     (défaut : build/mh-ppp du hub C)
#
# Venu de crates/hub/tests/gnss_ppp_blq.sh (sortie du Rust, étape 2) : il essaie la commande, quel
# que soit le programme (mh-ppp du hub C, installé sous le nom gnss-ppp dans l'image).
#
# Données : l'extrait RINEX public de TLSG (Galileo, 4 époques) et son extrait de navigation,
# déjà dans le dépôt ; un fichier BLQ d'essai écrit ici, au format d'Onsala (code puis numéro
# DOMES), avec des valeurs factices. Cas essayés :
#   1. nom complet absent (« TLSG 10003M008 », le fichier n'a que M009), sans --quiet ;
#   2. le même avec --quiet ;
#   3. nom complet exact : appliquée, aucun avertissement ;
#   4. pas de --blq-station : le marqueur RINEX « TLSG » trouve la station, aucun avertissement.
# Avant la correction, les cas 1 et 2 prenaient la station M009 sans rien dire.
set -euo pipefail
ici="$(cd "$(dirname "$0")" && pwd)"
racine="$(cd "$ici/../../.." && pwd)"
G="${1:-$racine/c/rtkc-hub/build/mh-ppp}"
D="$racine/crates/gnss-engine/tests/data"
[ -x "$G" ] || { echo "gnss-ppp introuvable : $G" >&2; exit 2; }
W="$(mktemp -d)"
trap 'rm -rf "$W"' EXIT

ligne() { # ligne VALEUR : une ligne de 11 colonnes
  local i
  for i in 1 2 3 4 5 6 7 8 9 10 11; do printf '%s' "$1"; done
  printf '\n'
}
{
  printf '$$ essai : valeurs factices\n  TLSG 10003M009\n'
  ligne ' .00100'; ligne ' .00100'; ligne ' .00100'
  ligne '   10.0'; ligne '   10.0'; ligne '   10.0'
  printf '$$ END TABLE\n'
} > "$W/site.blq"

echecs=0
controle() { # controle LIBELLÉ COMMANDE...
  local libelle="$1"
  shift
  if "$@"; then
    echo "ok : $libelle"
  else
    echo "ÉCHEC : $libelle" >&2
    echecs=$((echecs + 1))
  fi
}
applique() { # applique JSON : vrai si la surcharge océanique est appliquée
  python3 -I -c 'import json, sys; s = json.load(open(sys.argv[1]))["summary"]["ocean_loading"]; sys.exit(0 if s["applied"] else 1)' "$1"
}
non_applique() { ! applique "$1"; }
lance() { # lance NOM [options...] : sortie d'erreur dans $W/NOM.err, résumé dans $W/NOM.json
  local nom="$1"
  shift
  local code=0
  "$G" post --obs "$D/tlsg-galileo-extrait.rnx" --nav "$D/galileo-brdc-extrait.rnx" --systems E \
    --blq "$W/site.blq" --json "$W/$nom.json" "$@" > "$W/$nom.out" 2> "$W/$nom.err" || code=$?
  controle "$nom : code de sortie 0 ($code)" test "$code" -eq 0
}
message='attention : station « TLSG 10003M008 » absente de'

lance absente --blq-station "TLSG 10003M008"
controle "absente : message « station absente » sur la sortie d'erreur" grep -qF "$message" "$W/absente.err"
controle "absente : surcharge non appliquée dans le résumé" non_applique "$W/absente.json"

lance absente-quiet --blq-station "TLSG 10003M008" --quiet
controle "absente --quiet : message « station absente » sur la sortie d'erreur" grep -qF "$message" "$W/absente-quiet.err"
controle "absente --quiet : surcharge non appliquée dans le résumé" non_applique "$W/absente-quiet.json"

lance exacte --blq-station "TLSG 10003M009" --quiet
controle "exacte : aucun avertissement" test ! -s "$W/exacte.err"
controle "exacte : surcharge appliquée" applique "$W/exacte.json"

lance marqueur --quiet
controle "marqueur RINEX : aucun avertissement" test ! -s "$W/marqueur.err"
controle "marqueur RINEX : surcharge appliquée" applique "$W/marqueur.json"

if [ "$echecs" -gt 0 ]; then
  echo "gnss_ppp_blq : $echecs échec(s)" >&2
  for f in "$W"/*.err; do
    echo "--- $(basename "$f")" >&2
    cat "$f" >&2
  done
  exit 1
fi
echo "gnss_ppp_blq : tout est bon"
