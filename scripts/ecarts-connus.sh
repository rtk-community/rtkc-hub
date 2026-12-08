# SPDX-License-Identifier: AGPL-3.0-or-later
# Écarts connus de l'essai de bout en bout (lu par scripts/e2e.sh ; essai :
# scripts/essai-ecarts-connus.sh). Liste : scripts/ecarts-connus.txt (identifiant, tabulation,
# raison), ou ECARTS_CONNUS.
# Un écart connu n'est jamais sauté : son contrôle tourne toujours.
#   - il échoue : l'écart est signalé comme connu (et en annotation de la CI), l'essai continue ;
#   - il passe : l'essai échoue, la déclaration est à retirer de la liste ;
#   - l'identifiant n'est pas dans la liste : l'essai échoue.
# Demande une fonction fail (message, puis arrêt), comme celle de scripts/e2e.sh.

# connu IDENTIFIANT DESCRIPTION COMMANDE… : lance la commande, contrôle déclaré comme écart connu.
connu() {
  local id=$1 quoi=$2 liste=${ECARTS_CONNUS:-${ROOT:?}/scripts/ecarts-connus.txt} raison
  shift 2
  raison=$(awk -F'\t' -v i="$id" '$1 == i { print $2 }' "$liste" 2>/dev/null)
  [ -n "$raison" ] || fail "$quoi : écart « $id » absent de $liste (un écart se déclare avec sa raison)"
  if "$@"; then
    fail "$quoi : l'écart connu « $id » a disparu (le contrôle passe) : retirer sa déclaration de $liste"
  fi
  echo "  ÉCART CONNU  $quoi ($id) : $raison"
  if [ -n "${GITHUB_ACTIONS:-}" ]; then echo "::warning title=Écart connu ($id)::$quoi : $raison"; fi
  return 0
}
