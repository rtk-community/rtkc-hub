#!/bin/bash
# Tables fixes dont Ginan a besoin en temps réel (préréglage « real-time » de
# scripts/auto_download_PPP.py de Ginan 4.1.4, mêmes adresses publiques, sans compte) :
# métadonnées des satellites (IGS), lacets, grille troposphérique GPT2, champ magnétique IGRF,
# marée polaire océanique. L'ANTEX vient du hub (./data/antex) ; les produits IGS (orbites,
# horloges) ne servent pas : orbites et horloges de départ arrivent par les flux du caster.
#
#   produits.sh /ginan/products [jours]
#
# Un fichier présent est gardé ; plus vieux que [jours] (7 par défaut) il est retéléchargé, et
# l'ancien reste en place si le téléchargement échoue. Code de sortie non nul si une table
# manque à la fin.
set -uo pipefail
DIR=${1:-/ginan/products}
DAYS=${2:-7}
S3=https://peanpod.s3.ap-southeast-2.amazonaws.com/aux/products/tables
IGS=https://files.igs.org/pub/station/general
mkdir -p "$DIR/tables"

# fetch <adresse> <destination> : .gz décompressé, écriture par renommage.
fetch() {
  local url=$1 dst=$2 tmp
  if [ -s "$dst" ] && [ -z "$(find "$dst" -mtime +"$DAYS" 2>/dev/null)" ]; then
    return 0
  fi
  tmp=$(mktemp "$dst.XXXXXX") || return 1
  if curl -fsSL --retry 3 --max-time 600 "$url" -o "$tmp.dl"; then
    if [[ $url == *.gz ]]; then gzip -dc "$tmp.dl" > "$tmp" || { rm -f "$tmp" "$tmp.dl"; return 1; }
    else mv "$tmp.dl" "$tmp"; fi
    rm -f "$tmp.dl"
    if [ -s "$tmp" ]; then mv "$tmp" "$dst"; echo "produits : $(basename "$dst") à jour"; return 0; fi
  fi
  rm -f "$tmp" "$tmp.dl"
  echo "produits : échec du téléchargement de $url" >&2
  [ -s "$dst" ]
}

rc=0
fetch "$IGS/igs_satellite_metadata.snx" "$DIR/igs_satellite_metadata.snx" || rc=1
for t in sat_yaw_bias_rate.snx bds_yaw_modes.snx qzss_yaw_modes.snx gpt_25.grd igrf14coeffs.txt opoleloadcoefcmcor.txt; do
  fetch "$S3/$t.gz" "$DIR/tables/$t" || rc=1
done
exit $rc
