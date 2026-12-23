#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# À charger après journal.sh. Le lanceur fournit la fonction vbs_appliquer.
# Aucune commande ne provient des réglages. Le programme désigné n'est jamais exécuté ici.

# Dossiers de confiance, distincts, montés à des chemins absolus sans lien ni « .. ».
vbs_dossier() (
  CDPATH='' cd -P -- "$1" 2>/dev/null &&
    [ "$PWD" = "$1" ] && [ "$PWD" != / ] && [ -r . ] && [ -x . ]
)

# Seul le marqueur exact du Hub autorise une demande. La présence des fichiers
# ne valide ni leur contenu ni l'application de la génération par le moteur.
vbs_consigne() (
  if [ ! -f "$1/actif.conf" ] || [ -L "$1/actif.conf" ] ||
     ! printf 'actif=1\n' | cmp -s - "$1/actif.conf"; then
    printf 'repos\n'
    return
  fi
  if [ ! -f "$2" ] || [ -L "$2" ] || [ ! -x "$2" ]; then
    printf 'indisponible\n'
    return
  fi
  for f in base_cache.json coordinates.json reference-manifest.json; do
    if [ ! -f "$1/$f" ] || [ -L "$1/$f" ] || [ ! -r "$1/$f" ] || [ ! -s "$1/$f" ]; then
      printf 'attente\n'
      return
    fi
  done
  printf 'demande\n'
)

# Deux arguments pour l'entretien seul, trois pour le lanceur. Garder la fonction
# du lanceur dans le même shell afin qu'elle puisse suivre son propre processus.
vbs_passage() {
  [ "$#" -eq 2 ] || [ "$#" -eq 3 ] || return 2
  if [ "$1" = "$2" ] || ! vbs_dossier "$1" || ! vbs_dossier "$2"; then
    if [ "$#" -eq 3 ] && ! vbs_appliquer repos 0 >/dev/null 2>&1; then
      printf 'VBS : arrêt non confirmé\n' >&2
    fi
    printf 'VBS : dossiers invalides, purge impossible\n' >&2
    return 1
  fi
  vbs_rc=0
  vbs_mode=entretien
  vbs_jours=$(journal_jours "$1/journal.conf") || { vbs_jours=0; vbs_rc=1; }
  if [ "$#" -eq 3 ]; then
    vbs_mode=$(vbs_consigne "$1" "$3") || { vbs_mode=repos; vbs_rc=1; }
    # Fermer le journal avant la purge à zéro. Un incident du lanceur ne doit
    # jamais laisser les anciens fichiers échapper à la tentative de purge.
    if ! vbs_appliquer "$vbs_mode" "$vbs_jours" >/dev/null 2>&1; then
      printf 'VBS : application de la consigne non confirmée\n' >&2
      vbs_rc=1
    fi
  fi
  if ! vbs_nombre=$(journal_purger "$2" "$vbs_jours" 2>/dev/null); then
    printf 'VBS : échec de la purge\n' >&2
    vbs_rc=1
  fi
  printf 'consigne=%s jours=%s supprimes=%s\n' "$vbs_mode" "$vbs_jours" "${vbs_nombre:-0}"
  return "$vbs_rc"
}

# Démarrage immédiat, y compris au repos. Une erreur de passage est réessayée.
vbs_veiller() {
  [ "$#" -eq 2 ] || [ "$#" -eq 3 ] || return 2
  while :; do
    vbs_passage "$@" || printf 'VBS : nouvel essai au prochain passage\n' >&2
    sleep 5 || return 1
  done
}
