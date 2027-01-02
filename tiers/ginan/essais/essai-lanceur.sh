#!/usr/bin/env bash
# shellcheck disable=SC2016,SC2034,SC2154 # conditions passées en texte à verifier
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# tiers/ginan/lanceur.sh avec une fausse commande : au repos tant que Ginan est éteint dans le hub, arrêté avec tous
# ses processus quand on l'éteint, relancé quand on le rallume.
set -uo pipefail
racine=$(cd "$(dirname "$0")/../../.." && pwd)
t=$(mktemp -d)
pid=
trap '[ -z "$pid" ] || kill -KILL "$pid" 2>/dev/null; for f in "$t"/p.*; do [ ! -s "$f" ] || kill -KILL "$(cat "$f")" 2>/dev/null; done; rm -rf "$t"' EXIT
n=0 echecs=0
verifier() { n=$((n + 1)); if eval "$1"; then echo "ok    $2"; else echecs=$((echecs + 1)); echo "ÉCHEC $2"; fi; }
attendre() { for _ in $(seq 1 100); do eval "$1" && return 0; sleep 0.1; done; return 1; }
compte() { if [ -f "$t/departs" ]; then wc -l < "$t/departs"; else echo 0; fi; }
mort() { ! kill -0 "$(cat "$t/p.$1" 2>/dev/null || echo 999999999)" 2>/dev/null; }

# Commande qui lance un enfant, comme moteur.sh. « sourd » ignore TERM ; « casse » s'arrête seule.
cat > "$t/commande.sh" <<'FIN'
#!/bin/bash
echo depart >> "$1/departs"
echo $$ > "$1/p.parent"
[ ! -e "$1/casse" ] || exit 7
[ ! -e "$1/sourd" ] || trap '' TERM
sleep 300 & echo $! > "$1/p.enfant"
while :; do sleep 1; done
FIN
mkdir "$t/hub"
lancer() {
  GINAN_HUB_DIR="$t/hub" GINAN_PAUSE=0.1 GINAN_ARRET_S=2 bash "$racine/tiers/ginan/lanceur.sh" /bin/bash "$t/commande.sh" "$t" > "$t/sortie" 2>&1 &
  pid=$!
}
finir() { wait "$pid"; code=$?; pid=; }

lancer; sleep 1
verifier '[ "$(compte)" = 0 ] && kill -0 "$pid" && [ "$(grep -c "au repos" "$t/sortie")" = 1 ]' "jamais allumé : rien ne tourne, dit une seule fois"
echo a > "$t/hub/stations.yaml"; sleep 0.5
verifier '[ "$(compte)" = 0 ]' "configuration incomplète : rien ne tourne"
echo b > "$t/hub/secret.yaml"
verifier 'attendre "[ -s \"$t/p.enfant\" ]" && [ "$(compte)" = 1 ]' "allumé : la commande part"
sleep 0.5
verifier '[ "$(compte)" = 1 ]' "... une seule fois"
touch "$t/hub/eteint"
verifier 'attendre "mort parent && mort enfant" && kill -0 "$pid"' "éteint : la commande et son enfant sont arrêtés, le conteneur reste"
touch "$t/sourd"; rm "$t/hub/eteint" "$t/p.enfant"
verifier 'attendre "[ -s \"$t/p.enfant\" ]" && [ "$(compte)" = 2 ]' "rallumé : la commande repart"
touch "$t/hub/eteint"
verifier 'attendre "mort parent && mort enfant"' "commande qui ne s'arrête pas d'elle-même : arrêtée de force"
rm "$t/sourd" "$t/hub/eteint" "$t/p.enfant"; attendre '[ -s "$t/p.enfant" ]'
kill -TERM "$pid"; finir
verifier '[ "$code" = 0 ] && mort parent && mort enfant' "conteneur arrêté : tout s'arrête, code 0"
touch "$t/casse"; lancer; finir
verifier '[ "$code" = 7 ] && grep -q "arrêt inattendu (code 7)" "$t/sortie"' "commande qui s'arrête seule : le conteneur rend son code, Docker le relance"

[ "$echecs" -eq 0 ] || cat "$t/sortie"
echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
