#!/usr/bin/env bash
# Jeu 1 : GEONET 3034 (Fujisawa, Japon), Trimble Alloy, 21/01/2026 00:00-02:00 GPST, 30 s.
# Données et produits CODE MGEX fournis par MRTKLIB (tests/data/igs/igs_testdata.tar.gz) :
# aucun téléchargement. Référence : solution journalière F5 du GSI (Bernese, ITRF2014),
# indépendante des deux moteurs.
#
# Limite de la référence : F5 et une solution PPP de 2 h diffèrent de quelques centimètres en
# hauteur (le test de MRTKLIB lui-même tolère 15 cm). Ce jeu sert surtout à comparer les deux
# moteurs entre eux ; l'écart à F5 n'est qu'un garde-fou grossier.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
MRTKLIB_SRC="${MRTKLIB_SRC:-/opt/mrtklib}"
work="${1:-$PWD/resultats/geonet-3034}"
data="$work/donnees"
mkdir -p "$data"
tar xzf "$MRTKLIB_SRC/tests/data/igs/igs_testdata.tar.gz" -C "$data" --exclude '._*' 2>/dev/null

# Coordonnée F5 du jour (colonnes X Y Z de la ligne « 2026 01 21 12:00:00 »).
ref="$(awk '$1=="2026" && $2=="01" && $3=="21" {printf "%.4f,%.4f,%.4f", $5, $6, $7}' "$data/93034.26.pos")"
[ -n "$ref" ] || { echo "référence F5 introuvable" >&2; exit 1; }

"$here/ppp.sh" --label "GEONET 3034, PPP-AR statique GPS+Galileo, 2 h" \
  --obs "$data/30340210.26o" --nav "$data/BRDC00IGS_2026021_GE.rnx" \
  --sp3 "$data/COD0MGXFIN_2026021_05M_ORB.SP3" --clk "$data/COD0MGXFIN_2026021_30S_CLK.CLK" \
  --bia "$data/COD0MGXFIN_2026021_01D_OSB.BIA" --atx "$data/igs20_trim.atx" \
  --ref "$ref" --start "2026/01/21 00:00:00" --end "2026/01/21 02:00:00" --out "$work" \
  --compare-args "--tail 1800 --max-ref-h 0.15 --max-ref-v 0.15 --max-engine-diff ${MAX_ENGINE_DIFF:-0.03}"
