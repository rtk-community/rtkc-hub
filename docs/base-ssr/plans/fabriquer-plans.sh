#!/usr/bin/env bash
# Plans des supports d'antenne et de la plaque du boîtier : STL (impression), DXF et SVG (découpe
# laser), rendus PNG, puis un PDF qui réunit les dessins.
set -u
# Usage : docs/base-ssr/plans/fabriquer-plans.sh [dossier de sortie]  (OpenSCAD, rsvg-convert, pdfunite)
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/.."
OUT="$(mkdir -p "${1:-plans-sortie}" && cd "${1:-plans-sortie}" && pwd)"
mkdir -p "$OUT"/{mural,sol,boitier}
cd "$SRC"
for p in platine collier plateau embase bras; do
  openscad -q -D "piece=\"$p\"" -o "$OUT/mural/$p.stl" support-mural.scad 2>>"$OUT/log.txt" || echo "ECHEC mural $p" >>"$OUT/log.txt"
done
for p in platine plateau gousset planche; do
  openscad -q -D 'sortie="laser"' -D "piece=\"$p\"" -o "$OUT/mural/laser-$p.dxf" support-mural.scad 2>>"$OUT/log.txt" || echo "ECHEC mural laser $p" >>"$OUT/log.txt"
  openscad -q -D 'sortie="laser"' -D "piece=\"$p\"" -o "$OUT/mural/laser-$p.svg" support-mural.scad 2>>"$OUT/log.txt"
done
for p in semelle gousset collerette manchon plateau; do
  openscad -q -D "piece=\"$p\"" -o "$OUT/sol/$p.stl" support-sol.scad 2>>"$OUT/log.txt" || echo "ECHEC sol $p" >>"$OUT/log.txt"
done
for f in lestee chevillee; do
  for p in semelle planche; do
    openscad -q -D 'sortie="laser"' -D "fixation=\"$f\"" -D "piece=\"$p\"" -o "$OUT/sol/laser-$p-$f.dxf" support-sol.scad 2>>"$OUT/log.txt" || echo "ECHEC sol laser $p $f" >>"$OUT/log.txt"
    openscad -q -D 'sortie="laser"' -D "fixation=\"$f\"" -D "piece=\"$p\"" -o "$OUT/sol/laser-$p-$f.svg" support-sol.scad 2>>"$OUT/log.txt"
  done
done
for p in gousset collerette plateau; do
  openscad -q -D 'sortie="laser"' -D "piece=\"$p\"" -o "$OUT/sol/laser-$p.dxf" support-sol.scad 2>>"$OUT/log.txt"
  openscad -q -D 'sortie="laser"' -D "piece=\"$p\"" -o "$OUT/sol/laser-$p.svg" support-sol.scad 2>>"$OUT/log.txt"
done
mkdir -p "$OUT/pignon"
for p in manchon plateau niveau_mat bouchon patte; do
  openscad -q -D "piece=\"$p\"" -o "$OUT/pignon/$p.stl" support-pignon.scad 2>>"$OUT/log.txt" || echo "ECHEC pignon $p" >>"$OUT/log.txt"
done
for p in patte_platine patte_flasque patte_plaque patte_gousset plateau embase planche; do
  openscad -q -D 'sortie="laser"' -D "piece=\"$p\"" -o "$OUT/pignon/laser-$p.dxf" support-pignon.scad 2>>"$OUT/log.txt" || echo "ECHEC pignon laser $p" >>"$OUT/log.txt"
  openscad -q -D 'sortie="laser"' -D "piece=\"$p\"" -o "$OUT/pignon/laser-$p.svg" support-pignon.scad 2>>"$OUT/log.txt"
done
X=""; command -v xvfb-run >/dev/null && X="xvfb-run -a"
$X openscad -o "$OUT/pignon/assemblage.png" --imgsize=1000,1400 --viewall --autocenter --camera=0,0,0,70,0,40,0 --projection=p support-pignon.scad 2>>"$OUT/log.txt"
$X openscad -D 'piece="tete"' -o "$OUT/pignon/tete.png" --imgsize=900,900 --viewall --autocenter --camera=0,0,0,60,0,30,0 --projection=p support-pignon.scad 2>>"$OUT/log.txt"
$X openscad -D 'piece="patte"' -o "$OUT/pignon/patte.png" --imgsize=900,700 --viewall --autocenter --camera=0,0,0,55,0,35,0 --projection=p support-pignon.scad 2>>"$OUT/log.txt"
cp support-pignon.scad support-pignon.md "$OUT/pignon/"
cp support-mural.png "$OUT/mural/assemblage.png"; cp support-sol.png "$OUT/sol/assemblage.png"
cp support-mural.scad support-mural.md "$OUT/mural/"; cp support-sol.scad support-sol.md "$OUT/sol/"
cp boitier-plaque.svg boitier-plaque.png boitier-plaque.py boitier.md "$OUT/boitier/"
python3 "$HERE/dossier-pdf.py" "$OUT"
echo FINI >>"$OUT/log.txt"
