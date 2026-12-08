#!/usr/bin/env bash
# Joue les scénarios de panne à la suite et dresse le tableau (docs/exploitation/pannes.md).
#
#   scripts/pannes/tout.sh                 # tous, sauf la coupure de 2 heures
#   scripts/pannes/tout.sh p03 p06a        # seulement ceux-là
#   LONG=1 scripts/pannes/tout.sh p06c     # la coupure de 2 heures (à la demande)
#
# p07 demande libfaketime, p11 demande nsenter et iptables (root), p09a et p09b demandent le
# programme de Station construit (STATION_BIN=…) : sans eux, le scénario dit
# « non joué » et compte comme un échec du lanceur, jamais comme « conforme ».
# RESULTATS=<dossier> pour garder les relevés ; CONSTRUIRE=0 si les images sont déjà construites
# (sinon elles le sont une fois, au premier scénario). Sortie 1 si un scénario a un défaut.
set -uo pipefail
ICI="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$ICI/../.." && pwd)"
export RESULTATS="${RESULTATS:-$(mktemp -d /var/tmp/pannes-resultats.XXXXXX)}"
mkdir -p "$RESULTATS"
ARCHIVE="$RESULTATS/depot.tar"; git -C "$ROOT" archive HEAD -o "$ARCHIVE"; export ARCHIVE
declare -A LANCE=(
  [p01]="p01-postgresql-30s.sh" [p02]="p02-postgresql-10min.sh" [p03]="p03-caster-tue.sh"
  [p04]="p04-hub-tue-pendant-ecriture.sh" [p06a]="DUREE=10 p06-reseau-station-coupe.sh"
  [p06b]="DUREE=300 p06-reseau-station-coupe.sh" [p06c]="DUREE=7200 p06-reseau-station-coupe.sh"
  [p08]="p08-station-en-boucle.sh" [p03b]="p03b-caster-arrete-60s.sh" [p05]="p05-disque-plein.sh"
  [p07]="p07-horloge-station.sh" [p10a]="VARIANTE=a p10-certificat-expire.sh"
  [p10b]="VARIANTE=b p10-certificat-expire.sh" [p11]="p11-dns-muet.sh"
  [p09a]="VARIANTE=a p09-mise-a-jour-coupee.sh" [p09b]="VARIANTE=b p09-mise-a-jour-coupee.sh"
)
if [ "$#" -gt 0 ]; then CHOIX=("$@"); else CHOIX=(p01 p02 p03 p03b p04 p05 p06a p06b p07 p08 p09a p09b p10a p10b p11); fi
rc=0
for c in "${CHOIX[@]}"; do
  l=${LANCE[$c]:-}; [ -n "$l" ] || { echo "scénario inconnu : $c" >&2; exit 2; }
  if [ "$c" = p06c ] && [ -z "${LONG:-}" ]; then echo "p06c dure 2 heures : LONG=1 pour le jouer" >&2; continue; fi
  echo; echo "######## $c"
  if [ "${l%% *}" != "$l" ]; then env "${l%% *}" "$ICI/${l#* }"; else "$ICI/$l"; fi 2>&1 | tee "$RESULTATS/$c.log"
  [ "${PIPESTATUS[0]}" = 0 ] || rc=1
  export CONSTRUIRE=0
done
echo; echo "######## Tableau (commit $(git -C "$ROOT" rev-parse --short HEAD))"
echo "| # | Panne | Rover de la base touchée : plus longue coupure (s) | Rover témoin (s) | API des Stations (s) | /health anormal (s) | Retour seul après la fin (s) | Alertes ouvertes | Verdict |"
echo "| --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- |"
awk -F'\t' '{ printf "| %s | %s | %s | %s | %s | %s | %s | %s | %s |\n", $1, $2, $3, $4, $5, $6, $7, ($8 == "" ? "aucune" : $8), $9 }' "$RESULTATS/resultats.tsv" 2>/dev/null
echo "relevés : $RESULTATS"
rm -f "$ARCHIVE"
exit "$rc"
