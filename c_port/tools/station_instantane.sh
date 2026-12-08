#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Instantané de la parité de la Station C contre la Station Rust (sortie du Rust, étape 1 :
# c_port/docs/station-sortie-du-rust.md). Lance, module par module, la cible de parité
# (test-station-<module> : oracle Rust -> corpus -> programme d'essai C, puis les bancs Rust contre C
# sur 127.0.0.1), garde le journal de chacune, l'empreinte et la taille du corpus, puis efface le
# corpus avant le module suivant (place disque : environ 2,8 Go en tout).
#
#   c_port/tools/station_instantane.sh <dossier des journaux>
#
# Écrit <dossier>/<module>.log et <dossier>/resume.tsv (module, code de sortie, lignes du corpus,
# SHA-256 du corpus, ligne « parité : … » du programme d'essai, lignes « banc … » des bancs).
# Le résumé sert à c_port/docs/station-parite-instantane.md. Demande la Station Rust (crates/station*)
# et la version de Rust de rust-toolchain.toml : sans elles, chaque module échoue en le disant.
set -uo pipefail
OUT="${1:?dossier des journaux}"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
C="$(cd "$(dirname "$0")/.." && pwd)"
B="${ST16BUILD:-build-station17}"
printf 'module\tcode\tlignes_corpus\tsha256_corpus\tparite\tbancs\n' > "$OUT/resume.tsv"
# module : cible make ; corpus (chemin sous c_port, vide si le corpus passe par un tube).
while read -r m cible corpus; do
  [ -n "$m" ] || continue
  echo "== $m ($cible)"
  debut=$(date +%s)
  make -s -C "$C" "$cible" > "$OUT/$m.log" 2>&1
  code=$?
  echo "   code $code en $(( $(date +%s) - debut )) s"
  n=-; h=-
  if [ -n "$corpus" ] && [ -f "$C/$corpus" ]; then
    n=$(wc -l < "$C/$corpus"); h=$(sha256sum "$C/$corpus" | cut -d' ' -f1)
    rm -f "$C/$corpus"
  fi
  parite=$(grep -a '^parité : ' "$OUT/$m.log" | tr '\n' ' ' | sed 's/\t/ /g')
  bancs=$(grep -a '^banc .*comparaisons' "$OUT/$m.log" | tr '\n' ' ' | sed 's/\t/ /g')
  printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$m" "$code" "$n" "$h" "${parite:--}" "${bancs:--}" >> "$OUT/resume.tsv"
done <<EOF
socle test-station-socle $B/station/corpus-station.txt
reseau test-station-reseau $B/reseau/corpus-station-reseau.txt
rinex test-station-rinex $B/rinex/corpus-station-rinex.txt
chaines test-station-chaines $B/chaines/corpus-station-chaines.txt
diag test-station-diag $B/diag/corpus-station-diag.txt
miseenroute test-station-miseenroute $B/miseenroute/corpus-station-miseenroute.txt
appairage test-station-appairage $B/appairage/corpus-station-appairage.txt
cli test-station-cli $B/cli/corpus-station-cli.txt
majour test-station-majour
antennes test-station-antennes
EOF
cat "$OUT/resume.tsv"
