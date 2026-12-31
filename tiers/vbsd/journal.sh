#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Bibliothèque du lanceur externe de vbsd. La charger avec « . » puis appeler
# journal_purger "$dossier" "$(journal_jours "$conf")" au démarrage et au moins
# toutes les 30 s. À zéro, le lanceur doit aussi cesser d'écrire le journal.
# Contrat partagé avec c/rtkc-hub/src/vbs_journal.c. Aucun contenu de journal lu.

# Première ligne jours=N, N en chiffres décimaux. Un réglage absent, illisible
# ou hors bornes ne permet aucune conservation. Ne jamais exécuter le fichier.
journal_jours() (
  export LC_ALL=C
  if [ ! -f "$1" ] || [ -L "$1" ] || [ ! -r "$1" ]; then
    printf '0\n'
    return
  fi
  # Même plafond de lecture que le Hub. Un octet nul invalide la ligne.
  head -c 4096 < "$1" | tr '\000' '?' | awk '
    /^jours=[0-9]+$/ {
      n = substr($0, 7)
      if (length(n) <= 3 && n !~ /^0/ && n + 0 <= 182) jours = n + 0
      exit
    }
    END { print jours + 0 }'
)

# Seuls les fichiers ordinaires de la forme vbsd-AAAA-MM-JJ.log sont visés.
# Le jour UTC courant compte. Afficher le nombre de suppressions réussies.
journal_purger() (
  export LC_ALL=C
  [ "$#" -eq 2 ] && [ -d "$1" ] && [ ! -L "$1" ] || return 1
  case "$2" in
    ''|*[!0-9]*|0?*|????*) return 1 ;;
  esac
  [ "$2" -le 182 ] || return 1
  CDPATH='' cd -P -- "$1" || return 1
  [ "$PWD" != / ] && [ -r . ] || return 1
  if [ "$2" -gt 0 ]; then
    maintenant=$(date -u +%s) || return 1
    limite=$(date -u -d "@$((maintenant - ($2 - 1) * 86400))" +%Y%m%d) || return 1
  fi
  n=0
  rc=0
  set +f
  for f in vbsd-[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9].log; do
    [ -f "$f" ] && [ ! -L "$f" ] || continue
    if [ "$2" -gt 0 ]; then
      jour=${f#vbsd-}
      jour=${jour%.log}
      mois_jour=${jour#*-}
      [ "${jour%%-*}${mois_jour%-*}${mois_jour#*-}" -lt "$limite" ] || continue
    fi
    if rm "$f" </dev/null; then
      n=$((n + 1))
    else
      rc=1
    fi
  done
  printf '%s\n' "$n"
  return "$rc"
)
