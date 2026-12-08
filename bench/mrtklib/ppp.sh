#!/usr/bin/env bash
# PPP statique d'un même fichier RINEX par gnss-engine (gnss-ppp post) et par MRTKLIB (mrtk post),
# puis comparaison à une coordonnée de référence externe (compare.py).
#
#   bench/mrtklib/ppp.sh --label NOM --obs F.obs --nav F.rnx --sp3 F.SP3 --clk F.CLK \
#       --bia F.BIA --atx F.atx --ref x,y,z --start "AAAA/MM/JJ hh:mm:ss" --end "AAAA/MM/JJ hh:mm:ss" \
#       --out DOSSIER [--compare-args "--max-ref-h 0.15 ..."]
#
# Variables : GNSS_PPP (défaut : gnss-ppp dans le PATH), MRTK (défaut : mrtk), SYSTEMS (gnss-ppp, défaut G,E),
#             MRTK_CONF (défaut : conf/igs/rnx2rtkp_igspppar.toml de MRTKLIB, chemin donné par MRTKLIB_SRC).
#
# MRTKLIB a besoin de -ts ET -te : sans -te, son choix automatique des signaux porte sur tout le
# fichier et peut l'empêcher de fixer les ambiguïtés (constaté sur le jeu GEONET 3034, voir README).
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
GNSS_PPP="${GNSS_PPP:-gnss-ppp}"
MRTK="${MRTK:-mrtk}"
MRTKLIB_SRC="${MRTKLIB_SRC:-/opt/mrtklib}"
MRTK_CONF="${MRTK_CONF:-$MRTKLIB_SRC/conf/igs/rnx2rtkp_igspppar.toml}"
label="" obs="" nav="" sp3="" clk="" bia="" atx="" ref="" start="" end="" out="" cmp_args=""

while [ $# -gt 0 ]; do
  case "$1" in
    --label) label="$2" ;; --obs) obs="$2" ;; --nav) nav="$2" ;; --sp3) sp3="$2" ;;
    --clk) clk="$2" ;; --bia) bia="$2" ;; --atx) atx="$2" ;; --ref) ref="$2" ;;
    --start) start="$2" ;; --end) end="$2" ;; --out) out="$2" ;; --compare-args) cmp_args="$2" ;;
    *) echo "option inconnue : $1" >&2; exit 2 ;;
  esac
  shift 2
done
for v in label obs nav sp3 clk bia atx ref start end out; do
  [ -n "${!v}" ] || { echo "--$v manquant" >&2; exit 2; }
done
mkdir -p "$out"

# Secondes GPS des bornes, pour gnss-ppp (--start/--end en secondes GPS).
gps_s() { python3 -c 'import datetime as d,sys; print(int((d.datetime.strptime(sys.argv[1],"%Y/%m/%d %H:%M:%S")-d.datetime(1980,1,6)).total_seconds()))' "$1"; }

echo "== $label : gnss-engine"
"$GNSS_PPP" post --obs "$obs" --nav "$nav" --sp3 "$sp3" --clk "$clk" --bia "$bia" --atx "$atx" \
  --mode static --systems "${SYSTEMS:-G,E}" --elev 15 --ref "$ref" \
  --start "$(gps_s "$start")" --end "$(gps_s "$end")" \
  --csv "$out/gnss.csv" --json "$out/gnss.json" --quiet

echo "== $label : MRTKLIB"
# Les chemins de l'ATX et du fichier de biais sont réécrits dans une copie de la configuration.
sed -E -e "s|^(satellite_atx *= *).*|\1\"$atx\"|" -e "s|^(receiver_atx *= *).*|\1\"$atx\"|" \
       -e "s|^(bias_sinex *= *).*|\1\"$bia\"|" "$MRTK_CONF" > "$out/mrtk.toml"
# Les deux moteurs traitent les mêmes constellations. SYSTEMS=G, E ou G,E (défaut G,E).
# Le masque est celui de MRTKLIB : GPS = 1, Galileo = 8.
case "${SYSTEMS:-G,E}" in
  G) liste='["GPS"]'; masque=1 ;;
  E) liste='["Galileo"]'; masque=8 ;;
  G,E|E,G) liste='["GPS", "Galileo"]'; masque=9 ;;
  *) echo "SYSTEMS doit être G, E ou G,E (reçu : ${SYSTEMS})" >&2; exit 2 ;;
esac
python3 "$here/systemes.py" "$out/mrtk.toml" "$liste" "$masque"
# Antenne du récepteur : MRTKLIB ne lit son type dans l'en-tête RINEX que si on le lui demande
# (type « * ») ; sans cela il n'applique aucune calibration, alors que gnss-engine applique celle
# de l'en-tête (ou, à défaut du radôme, celle du même type sans radôme, comme MRTKLIB).
grep -q '^\[antenna\.rover\]' "$out/mrtk.toml" || printf '\n[antenna.rover]\ntype = "*"\n' >> "$out/mrtk.toml"
# shellcheck disable=SC2086
"$MRTK" post -k "$out/mrtk.toml" -ts $start -te $end -e -t -o "$out/mrtk.pos" \
  "$obs" "$nav" "$sp3" "$clk" 2> "$out/mrtk.log" || { tail -5 "$out/mrtk.log" >&2; exit 1; }

echo "== $label : comparaison"
# shellcheck disable=SC2086
python3 "$here/compare.py" --label "$label" --gnss "$out/gnss.csv" --mrtk "$out/mrtk.pos" --ref="$ref" \
  --json "$out/resultat.json" --md "$out/resultat.md" $cmp_args
