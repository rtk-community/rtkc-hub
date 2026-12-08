#!/usr/bin/env bash
# Jeu 2 : une station IGS réelle, un jour complet, produits CODE finaux, référence IGS (SINEX).
# À lancer sur une machine qui a accès à Internet (PC, .8) : ce bac à sable-ci ne l'a pas.
#
#   bench/mrtklib/jeux/igs.sh STATION AAAA JJJ [heures]
#   ex. : bench/mrtklib/jeux/igs.sh ZIM200CHE 2026 021 24
#
# Téléchargements (URL surchargeables, à vérifier au premier essai) :
#   - observations RINEX 3 journalières 30 s (BKG), en Hatanaka compressé ;
#   - éphémérides radiodiffusées combinées (BKG) ;
#   - orbites, horloges et biais OSB finaux de CODE (AIUB), comme le levé du hub (crates/hub/src/survey.rs) ;
#   - ANTEX igs20 ;
#   - SINEX de référence (STAX/STAY/STAZ). Le combiné IGS (IGS0OPSSNX) n'est pas dans le
#     dossier semaine de BKG : on prend alors le SINEX final de CODE, même centre que les orbites.
# Dépendances : curl, gzip, python3 et le module « hatanaka » (pip install hatanaka) pour CRX2RNX.
#
# Le point comparé : les deux moteurs partent du même fichier RINEX (même hauteur d'antenne). La
# référence SINEX est celle du repère ; si les moteurs sortent l'ARP, l'écart vertical à la référence
# vaut la hauteur d'antenne de l'en-tête RINEX. L'écart ENTRE moteurs n'en dépend pas.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
sta="${1:?STATION (9 caractères, ex. ZIM200CHE)}" y="${2:?AAAA}" d="${3:?JJJ}" hours="${4:-24}"
d="$(printf %03d "$((10#$d))")"
work="${WORK:-$PWD/resultats/igs-$sta-$y$d}"
data="$work/donnees"
mkdir -p "$data"
week="$(python3 -c 'import datetime as t,sys; y,d=int(sys.argv[1]),int(sys.argv[2]); print(((t.date(y,1,1)+t.timedelta(d-1))-t.date(1980,1,6)).days//7)' "$y" "$d")"

BKG="${BKG:-https://igs.bkg.bund.de/root_ftp/IGS}"
# L'ancienne adresse www.aiub.unibe.ch/download/CODE redirige ici, puis vers le
# stockage Switch. curl -L suit les deux sauts (vérifié le 9/11/2026, jour 298).
CODE="${CODE:-https://download.aiub.unibe.ch/CODE}"
OBS_URL="${OBS_URL:-$BKG/obs/$y/$d/${sta}_R_${y}${d}0000_01D_30S_MO.crx.gz}"
NAV_URL="${NAV_URL:-$BKG/BRDC/$y/$d/BRDC00WRD_S_${y}${d}0000_01D_MN.rnx.gz}"
SP3_URL="${SP3_URL:-$CODE/$y/COD0OPSFIN_${y}${d}0000_01D_05M_ORB.SP3.gz}"
CLK_URL="${CLK_URL:-$CODE/$y/COD0OPSFIN_${y}${d}0000_01D_30S_CLK.CLK.gz}"
BIA_URL="${BIA_URL:-$CODE/$y/COD0OPSFIN_${y}${d}0000_01D_01D_OSB.BIA.gz}"
ATX_URL="${ATX_URL:-https://files.igs.org/pub/station/general/igs20.atx}"
IGS_SNX="${IGS_SNX:-$BKG/products/$week/IGS0OPSSNX_${y}${d}0000_01D_01D_SOL.SNX.gz}"
CODE_SNX="${CODE_SNX:-$CODE/$y/COD0OPSFIN_${y}${d}0000_01D_01D_SOL.SNX.gz}"

get() { # url destination (décompresse si .gz)
  local url="$1" dest="$2"
  [ -s "$dest" ] && return 0
  echo "téléchargement : $url"
  if [[ "$url" == *.gz ]]; then
    curl -fsSL --retry 3 "$url" | gzip -dc > "$dest.part"
  else
    curl -fsSL --retry 3 "$url" -o "$dest.part"
  fi
  mv "$dest.part" "$dest"
}
get "$OBS_URL" "$data/obs.crx"
get "$NAV_URL" "$data/nav.rnx"
get "$SP3_URL" "$data/orb.sp3"
get "$CLK_URL" "$data/clk.clk"
get "$BIA_URL" "$data/osb.bia"
get "$ATX_URL" "$data/igs20.atx"
# -r 0-0 ne lit qu'un octet : on sait si le fichier existe sans le télécharger deux fois.
if [ -n "${SNX_URL:-}" ]; then
  get "$SNX_URL" "$data/igs.snx"
elif curl -fsSL --retry 2 -o /dev/null -r 0-0 "$IGS_SNX"; then
  echo "référence : SINEX combiné IGS"
  get "$IGS_SNX" "$data/igs.snx"
else
  echo "SINEX combiné IGS absent ($IGS_SNX) : référence = SINEX final CODE" >&2
  get "$CODE_SNX" "$data/igs.snx"
fi

[ -s "$data/obs.rnx" ] || python3 -c 'import hatanaka,sys; open(sys.argv[2],"wb").write(hatanaka.decompress(open(sys.argv[1],"rb").read()))' \
  "$data/obs.crx" "$data/obs.rnx"

# Référence : STAX/STAY/STAZ du code à 4 caractères dans SOLUTION/ESTIMATE.
ref="$(awk -v c="${sta:0:4}" '
  /^\+SOLUTION\/ESTIMATE/ {e=1; next} /^-SOLUTION\/ESTIMATE/ {e=0}
  e && $3==c && $2=="STAX" {x=$9} e && $3==c && $2=="STAY" {y=$9} e && $3==c && $2=="STAZ" {z=$9}
  END { if (x!="" && y!="" && z!="") printf "%.4f,%.4f,%.4f", x, y, z }' "$data/igs.snx")"
[ -n "$ref" ] || { echo "station ${sta:0:4} absente du SINEX IGS du jour" >&2; exit 1; }

date0="$(python3 -c 'import datetime as t,sys; print((t.date(int(sys.argv[1]),1,1)+t.timedelta(int(sys.argv[2])-1)).strftime("%Y/%m/%d"))' "$y" "$d")"
end_h=$((hours < 24 ? hours : 23)); end_m=$((hours < 24 ? 0 : 59))
"$here/ppp.sh" --label "IGS $sta, $y-$d, PPP-AR statique ${SYSTEMS:-G,E}, $hours h" \
  --obs "$data/obs.rnx" --nav "$data/nav.rnx" --sp3 "$data/orb.sp3" --clk "$data/clk.clk" \
  --bia "$data/osb.bia" --atx "$data/igs20.atx" --ref "$ref" \
  --start "$date0 00:00:00" --end "$(printf '%s %02d:%02d:30' "$date0" "$end_h" "$end_m")" --out "$work" \
  --compare-args "--tail 3600 --max-ref-h ${MAX_REF_H:-0.02} --max-ref-v ${MAX_REF_V:-0.04} --max-engine-diff ${MAX_ENGINE_DIFF:-0.01}"
