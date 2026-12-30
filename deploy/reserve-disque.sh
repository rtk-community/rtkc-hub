# SPDX-License-Identifier: AGPL-3.0-or-later
# Réserve du disque pour les scripts (à charger avec « . », sh ou bash) : la même que celle du hub, lue dans
# c/rtkc-hub/src/disque_reserve.h. Sous elle, aucun gros fichier n'est écrit.

# rtkc_libre_ok DOSSIER OCTETS : vrai si OCTETS sont libres, sans parler de réserve. Faux : la raison est dans
# RTKC_PLACE. Place illisible : vrai.
rtkc_libre_ok() {
  RTKC_PLACE=
  rtkc_ko=$(df -Pk -- "$1" 2>/dev/null | awk 'NR == 2 { print $4 }') || rtkc_ko=
  case "$rtkc_ko" in '' | *[!0-9]*) return 0 ;; esac
  [ "$rtkc_ko" -lt $((($2 + 1023) / 1024)) ] || return 0
  RTKC_PLACE="$((rtkc_ko * 1024 / 1000000)) Mo libres sur le disque de $1, $(($2 / 1000000)) Mo nécessaires"
  return 1
}

# rtkc_place_ok DOSSIER [OCTETS] [reprise] : vrai si OCTETS (0 par défaut) tiennent sans entamer la réserve ;
# « reprise » en demande un quart de plus, pour ne pas s'arrêter et repartir sans cesse. Faux : la raison
# est dans RTKC_PLACE. Place ou réserve illisible : vrai, l'écriture dira l'erreur.
rtkc_place_ok() {
  RTKC_PLACE=
  rtkc_regle=
  for rtkc_f in "${RTKC_RESERVE_H:-}" /run/rtkc-reserve.h c/rtkc-hub/src/disque_reserve.h; do
    if [ -n "$rtkc_f" ] && [ -r "$rtkc_f" ]; then
      # « part minimum maximum reprise », les quatre lignes MH_RESERVE_ dans l'ordre du fichier.
      rtkc_regle=$(sed -n 's/^#define MH_RESERVE_\(PCT\|MIN_GO\|MAX_GO\|REPRISE_PCT\) \([0-9][0-9]*\)$/\2/p' "$rtkc_f" | tr '\n' ' ')
      break
    fi
  done
  # Ko du disque : total et libres.
  rtkc_ko=$(df -Pk -- "$1" 2>/dev/null | awk 'NR == 2 { print $2, $4 }') || rtkc_ko=
  case "$rtkc_regle:$rtkc_ko" in
    :* | *: | *[!0-9:\ ]*) return 0 ;;
  esac
  rtkc_total=${rtkc_ko% *}
  rtkc_libre=${rtkc_ko#* }
  [ "$rtkc_total" -gt 0 ] || return 0
  rtkc_octets=${2:-0}
  rtkc_quoi=${3:-}
  rtkc_dossier=$1
  # shellcheck disable=SC2086
  set -- $rtkc_regle
  [ $# -eq 4 ] || return 0
  rtkc_reserve=$((rtkc_total * $1 / 100))
  [ "$rtkc_reserve" -ge $(($2 * 1000000000 / 1024)) ] || rtkc_reserve=$(($2 * 1000000000 / 1024))
  [ "$rtkc_reserve" -le $(($3 * 1000000000 / 1024)) ] || rtkc_reserve=$(($3 * 1000000000 / 1024))
  [ "$rtkc_quoi" != reprise ] || rtkc_reserve=$((rtkc_reserve * $4 / 100))
  [ $((rtkc_libre - (rtkc_octets + 1023) / 1024)) -lt "$rtkc_reserve" ] || return 0
  RTKC_PLACE="disque presque plein : $((rtkc_libre * 1024 / 1000000)) Mo libres sur le disque de $rtkc_dossier, $((rtkc_reserve * 1024 / 1000000)) Mo de réserve"
  return 1
}
