#!/usr/bin/env bash
# Seuils de la surveillance des bases à 1 Hz, sur des journées entières de NOS bases.
#
# PRÉPARÉ LE 19/11/2026, PAS ENCORE LANCÉ : à faire après la fin de l'endurance (18/12), avec
# l'accord du propriétaire pour sortir les fichiers du hub. Voir docs/vrs/bases-deplacees.md,
# « Mesure à 1 Hz sur des journées entières ».
#
# Pourquoi : les seuils à 1 Hz (marche confirmée jugée à 6 cm) ont été réglés sur deux heures de
# fichiers publics de l'IGN. Ce script refait la mesure sur autant de tranches qu'on lui donne.
#
#   bench/vrs/repetition/bases-1hz-journees.sh SORTIE TRANCHE [TRANCHE…]
#
# Chaque TRANCHE est un dossier de deux heures (24 h à 1 Hz ne tiennent pas en mémoire d'un
# seul bloc), au format lu par `gnss-vrs repetition … --simule` :
#   <BASE>.obs        RINEX 3 d'observations à 1 Hz, un par base (export RINEX du hub :
#                     page RINEX d'une base, ou GET /bases/<base>/rinex) ;
#   brdc.nav          RINEX de navigation de la même période (même export) ;
#   coordonnees.csv   « station,x,y,z » puis une ligne par base : sa position déclarée au hub
#                     (ECEF, mètres).
# Il faut au moins cinq bases, dont une (BASE_DEPLACEE) garde trois voisines quand la cible est
# retirée : c'est la condition de la surveillance (trois liaisons d'accord).
#
# Réglages (variables) :
#   CIBLES          bases retirées tour à tour du réseau (défaut : toutes) ;
#   BASE_DEPLACEE   base dont l'antenne est déplacée dans les essais avec panne (défaut : aucune,
#                   seuls les passages sans panne tournent) ;
#   ATX             catalogue d'antennes de l'IGS (igs20.atx), à donner : sans lui, aucune antenne
#                   n'est calibrée (les antennes doivent être nommées dans l'en-tête des RINEX) ;
#   BIN             binaire gnss-vrs construit pour Linux (défaut : target/release/gnss-vrs) ;
#   MEMOIRE (5g), PROCESSEURS (2) : limites de chaque conteneur.
#
# Docker : `docker ps` avant chaque passage ; si un conteneur tourne déjà (celui d'un autre
# agent compris), le script attend. Un seul conteneur à la fois.
#
# Ce qu'il écrit dans SORTIE : par passage, un .txt (bilan du jumeau) et un .err (alertes) ; et
# bilan.csv : tranche, cible, essai, mises de côté, seconde du jour de la première.
# Ce qu'on attend : sans panne, 0 mise de côté partout ; 12 cm (hauteur, est, diagonale) vus
# 2,5 minutes après ; 9,9 cm non vus.
set -euo pipefail
[ $# -ge 2 ] || { sed -n "2,/^set -euo/p" "$0" | sed "$ d"; exit 2; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
SORTIE=$1; shift
BIN="${BIN:-$ROOT/target/release/gnss-vrs}"
[ -x "$BIN" ] || { echo "binaire absent : $BIN (cargo build --release -p gnss-vrs, sous Linux)" >&2; exit 2; }
mkdir -p "$SORTIE"
echo "tranche,cible,essai,mises_de_cote,premiere_alerte" > "$SORTIE/bilan.csv"

# Chemin lisible par Docker (Windows : Git Bash traduit mal les chemins sans cela).
chemin() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else (cd "$1" && pwd); fi; }

# passage TRANCHE CIBLE ESSAI [options du jumeau…]
passage() {
  local tranche=$1 cible=$2 essai=$3; shift 3
  local nom; nom="$(basename "$tranche")-$cible-$essai"
  while [ "$(docker ps -q | wc -l)" -gt 0 ]; do sleep 20; done
  local atx=()
  [ -n "${ATX:-}" ] && atx=(-v "$(chemin "$(dirname "$ATX")")":/atx:ro)
  MSYS_NO_PATHCONV=1 docker run --rm --name "bases-1hz-$nom" "${atx[@]}" \
    --memory "${MEMOIRE:-5g}" --cpus "${PROCESSEURS:-2}" --network none \
    -v "$(chemin "$(dirname "$BIN")")":/bin-vrs:ro -v "$(chemin "$tranche")":/tranche:ro \
    -v "$(chemin "$SORTIE")":/sortie rust:1-slim-trixie \
    /bin-vrs/gnss-vrs repetition jumeau --simule /tranche --cible "$cible" \
      ${ATX:+--atx "/atx/$(basename "$ATX")"} --bases-position-auto non "$@" \
    > "$SORTIE/$nom.txt" 2> "$SORTIE/$nom.err" || echo "  échec : $nom (voir $nom.err)" >&2
  local n premiere
  n=$(grep -o 'surveillance des bases : [0-9]*' "$SORTIE/$nom.txt" | grep -o '[0-9]*$' || echo "?")
  # Première mise de côté : seconde du jour, lue dans l'alerte écrite sur la sortie d'erreur.
  premiere=$(grep -m 1 'antenne déplacée' "$SORTIE/$nom.err" 2>/dev/null | grep -o '([0-9]* s du jour)' | grep -o '[0-9]*' || true)
  echo "$(basename "$tranche"),$cible,$essai,$n,${premiere:-}" >> "$SORTIE/bilan.csv"
  echo "  $nom : $n mise(s) de côté"
}

for tranche in "$@"; do
  [ -f "$tranche/coordonnees.csv" ] && [ -f "$tranche/brdc.nav" ] \
    || { echo "$tranche : coordonnees.csv ou brdc.nav absent" >&2; exit 2; }
  mapfile -t bases < <(tail -n +2 "$tranche/coordonnees.csv" | cut -d, -f1)
  [ "${#bases[@]}" -ge 5 ] || { echo "$tranche : ${#bases[@]} bases, il en faut au moins cinq" >&2; exit 2; }
  for b in "${bases[@]}"; do
    [ -f "$tranche/$b.obs" ] || { echo "$tranche : $b.obs absent" >&2; exit 2; }
  done
  read -r -a cibles <<< "${CIBLES:-${bases[*]}}"
  echo "== $(basename "$tranche") : ${#bases[@]} bases, cibles ${cibles[*]}"
  for cible in "${cibles[@]}"; do
    # Sans panne : aucune mise de côté attendue.
    passage "$tranche" "$cible" sans-panne
    d=${BASE_DEPLACEE:-}
    if [ -n "$d" ] && [ "$d" != "$cible" ]; then
      # Antenne déplacée 30 minutes après le début, remise une heure après.
      passage "$tranche" "$cible" haut-12cm --deplacer "$d:1800:0.12,$d:5400:-0.12"
      passage "$tranche" "$cible" est-12cm --deplacer-plan "$d:1800:0.12:0,$d:5400:-0.12:0"
      passage "$tranche" "$cible" diagonale-12cm --deplacer-plan "$d:1800:0.085:0.085,$d:5400:-0.085:-0.085"
      passage "$tranche" "$cible" diagonale-9cm9 --deplacer-plan "$d:1800:0.07:0.07,$d:5400:-0.07:-0.07"
    fi
  done
done

echo "== bilan : $SORTIE/bilan.csv"
fausses=$(awk -F, 'NR > 1 && $3 == "sans-panne" && $4 != "0"' "$SORTIE/bilan.csv" | wc -l)
echo "passages sans panne avec une mise de côté (attendu : 0) : $fausses"
