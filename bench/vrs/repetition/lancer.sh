#!/usr/bin/env bash
# Lance une répétition du temps réel et attend sa fin.
#
#   REP_BIN=/chemin/gnss-vrs REP_DONNEES=/chemin/donnees REP_RACINE=/chemin/sorties \
#     bench/vrs/repetition/lancer.sh NOM CIBLE DEBUT_H HEURES [COUPURES]
#
#   NOM       nom de la répétition (dossier de sortie, projet Docker « rep-NOM »)
#   CIBLE     station retirée, là où se tient le rover (SET1, AXPV, MARS…)
#   DEBUT_H   heure GPS du début dans le jour rejoué ; HEURES : durée
#   COUPURES  facultatif, « BASE:début_s:durée_s » (plusieurs séparées par des virgules)
#
# Variables facultatives : REP_JOUR (2026-285), REP_RESEAU (rgp), REP_ATTENTE_S, REP_AMORCE,
# REP_TROU_MAX_S (silence toléré d'une base avant d'oublier ses entiers ; défaut du cœur : 120),
# REP_VITESSE (essais : 30 fait passer 2 h en 4 min ; les délais mesurés ne valent plus rien).
# REP_TEMOIN=SET1 : station témoin (voir README) ; REP_DEPLACER=AGDE:3600:0.20 : essai, l'antenne
# d'AGDE monte de 20 cm une heure après le début sans que sa position déclarée change.
#
# Coupure de la machine (Docker, Windows, courant) : les conteneurs reviennent seuls au
# redémarrage de Docker et le passage reprend à son point de reprise. Ce script, lui, attend
# que Docker réponde à nouveau. S'il a été tué avec la machine, relance-le avec les mêmes
# arguments et REP_REPRENDRE=1 : il ne redémarre rien, attend la fin et range les sorties.
# REP_RATTRAPAGE (20) : vitesse du rattrapage ; REP_MARGE_REPRISE_S (60) : délai laissé aux
# conteneurs pour revenir. Sorties en plus : point-*.txt, reprises.csv, rejoue.csv.
# Sorties dans REP_RACINE/NOM : pilote.json, reseau.csv, mobile.csv, bilan.json, charge.csv
# (processeur et mémoire de chaque conteneur toutes les 30 s), journaux.log.
set -euo pipefail

if [ "$#" -lt 4 ]; then
  sed -n '2,22p' "$0"
  exit 2
fi
NOM=$1
export REP_CIBLE=$2 REP_DEBUT_H=$3 REP_HEURES=$4 REP_COUPURES=${5:-}
: "${REP_BIN:?REP_BIN manquant}" "${REP_DONNEES:?REP_DONNEES manquant}" "${REP_RACINE:?REP_RACINE manquant}"

ICI=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
mkdir -p "$REP_RACINE/$NOM"
# Docker Desktop sous Windows veut des chemins Windows pour les volumes.
chemin() { if command -v cygpath >/dev/null 2>&1; then cygpath -w "$1"; else printf '%s' "$1"; fi; }
REP_SORTIE=$(chemin "$REP_RACINE/$NOM")
REP_BIN=$(chemin "$REP_BIN")
REP_DONNEES=$(chemin "$REP_DONNEES")
export REP_SORTIE REP_BIN REP_DONNEES REP_NOM="rep-$NOM"
export MSYS_NO_PATHCONV=1

cd "$ICI"
compose() { docker compose -p "$REP_NOM" "$@"; }
SORTIE="$REP_RACINE/$NOM"
if [ "${REP_REPRENDRE:-}" = 1 ]; then
  echo "répétition $NOM : reprise du suivi, rien n'est redémarré"
else
  compose down -v >/dev/null 2>&1 || true
  rm -f "$SORTIE"/point-*.txt "$SORTIE"/point-*.tmp "$SORTIE/reprises.csv" "$SORTIE/rejoue.csv"
  compose up -d
  echo "heure_utc,conteneur,processeur_pct,memoire" > "$SORTIE/charge.csv"
fi
# « exited 0 » : le rover a fini. Un autre code : Docker va le relancer (coupure, reprise).
etat_mobile() { docker inspect -f '{{.State.Status}} {{.State.ExitCode}}' "$REP_NOM-mobile-1" 2>/dev/null || echo absent; }
arrets=0
while true; do
  sleep 30
  heure=$(date -u +%Y-%m-%dT%H:%M:%SZ)
  # Docker ne répond pas : coupure en cours. On attend son retour, sans rien conclure.
  if ! docker info >/dev/null 2>&1; then
    echo "$heure : Docker ne répond pas, attente de son retour"
    continue
  fi
  # Les conteneurs de ce projet seulement (un autre projet peut porter un nom plus long).
  ids=$(compose ps -q 2>/dev/null || true)
  if [ -n "$ids" ]; then
    # shellcheck disable=SC2086
    docker stats --no-stream --format '{{.Name}},{{.CPUPerc}},{{.MemUsage}}' $ids 2>/dev/null |
      sed "s/^/$heure,/" >> "$SORTIE/charge.csv" || true
  fi
  case "$(etat_mobile)" in
    "exited 0"|absent) break ;;
    exited*|dead*)
      # Arrêté sur une erreur : Docker le relance. S'il ne revient pas en 5 min, on abandonne.
      arrets=$((arrets + 1))
      if [ "$arrets" -ge 10 ]; then
        echo "répétition $NOM : le rover est arrêté sur une erreur et ne revient pas"
        break
      fi ;;
    *) arrets=0 ;;
  esac
done

compose logs --no-color > "$SORTIE/journaux.log" 2>&1 || true
compose ps -a > "$SORTIE/conteneurs.txt" 2>&1 || true
compose down -v >/dev/null 2>&1 || true
echo "répétition $NOM terminée : $SORTIE"
