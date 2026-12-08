#!/usr/bin/env bash
# Jeu 4 : lignes de base réelles (chantier C-4, étape 1). Paires de stations de référence
# publiques (RGP, EPN) à 10, 30, 60 et 100 km, RTK post-traité par gnss-engine et par MRTKLIB,
# GPS seul, Galileo seul, puis les deux ; chaque position est comparée aux coordonnées publiées.
# À lancer sur une machine qui a accès à Internet (PC, .8).
#
#   bench/mrtklib/jeux/lignes-de-base.sh [étape] [options de lignes_de_base.py]
#   ex. : jeux/lignes-de-base.sh                         tout le catalogue, tous les jours
#         jeux/lignes-de-base.sh preparer                télécharger et vérifier, sans calculer
#         jeux/lignes-de-base.sh --jour 2026-299 --paire TLSE-TLSG --sessions-max 3   essai rapide
#         jeux/lignes-de-base.sh distances FICHIER.snx --centre 43.95,4.81 --rayon 300
#
# Étapes : tout (défaut), preparer, calculer, resumer, distances.
# Paires, jours et adresses de téléchargement : jeux/lignes-de-base.json.
# Variables : WORK (dossier de l'essai), GNSS_PPP, MRTK, MRTKLIB_SRC, MOTEUR_COMMIT.
# Sortie : WORK/preparation.md (stations vérifiées), WORK/resultat.md et resultat.json.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
case "${1:-}" in
  tout|preparer|calculer|resumer|distances) etape="$1"; shift ;;
  *) etape="tout" ;;
esac
exec python3 "$here/lignes_de_base.py" "$etape" "$@"
