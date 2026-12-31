#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Lanceur simulé en mémoire. Aucun processus moteur, aucun accès au réseau.
set -eu
dossier=$(dirname "$0")/..
. "$dossier/journal.sh"
. "$dossier/supervision.sh"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
racine=$(CDPATH='' cd -P -- "$tmp" && pwd -P)
conf="$racine/configuration"
journal="$racine/journal de test"
programme="$racine/programme"
ancien="$journal/vbsd-2000-01-01.log"
recent="$journal/vbsd-9999-12-31.log"
mkdir "$conf" "$journal"

marquer() { printf 'actif=%s\n' "$1" > "$conf/actif.conf"; }
conserver() { printf 'jours=%s\n' "$1" > "$conf/journal.conf"; }

# Fonction du lanceur externe. Les deux sorties doivent rester confidentielles.
sim_actif=0
sim_departs=0
sim_arrets=0
sim_jours=0
sim_ferme=0
sim_echec=0
vbs_appliquer() {
  printf 'ligne privée\n'
  printf 'détail privé\n' >&2
  sim_mode=$1
  if [ "$sim_jours" != 0 ] && [ "$2" = 0 ] && [ -f "$recent" ]; then
    sim_ferme=1
  fi
  sim_jours=$2
  if [ "$1" = demande ]; then
    sim_departs=$((sim_departs + 1 - sim_actif))
    sim_actif=1
  else
    sim_arrets=$((sim_arrets + sim_actif))
    sim_actif=0
  fi
  return "$sim_echec"
}

verifier() {
  vbs_passage "$conf" "$journal" "$programme" > "$tmp/sortie" 2> "$tmp/erreur"
  [ "$sim_mode" = "$1" ] && [ "$sim_jours" = "$2" ] || exit 1
  [ "$(cat "$tmp/sortie")" = "consigne=$1 jours=$2 supprimes=$3" ] || exit 1
  [ ! -s "$tmp/erreur" ] && [ ! -e "$programme.execute" ] || exit 1
}

touch "$ancien" "$recent" "$journal/autre.log"
verifier repos 0 2
[ ! -e "$ancien" ] && [ ! -e "$recent" ] && [ -f "$journal/autre.log" ] || exit 1
conserver 7
marquer 1
touch "$ancien" "$recent"
verifier indisponible 7 1
[ ! -e "$ancien" ] && [ -f "$recent" ] || exit 1
printf '#!/bin/sh\n: > "$0.execute"\nexit 1\n' > "$programme"
verifier indisponible 7 0
chmod 700 "$programme"
verifier attente 7 0
printf '{}\n' > "$conf/base_cache.json"
printf '{}\n' > "$conf/coordinates.json"
ln -s coordinates.json "$conf/reference-manifest.json"
verifier attente 7 0
rm "$conf/reference-manifest.json"
printf '{}\n' > "$conf/reference-manifest.json"
verifier demande 7 0
verifier demande 7 0
[ "$sim_departs" = 1 ] && [ "$sim_arrets" = 0 ] || exit 1
conserver 0
verifier demande 0 1
[ "$sim_ferme" = 1 ] && [ ! -e "$recent" ] && [ "$sim_actif" = 1 ] || exit 1
marquer 0
verifier repos 0 0
touch "$ancien"
verifier repos 0 1
[ "$sim_arrets" = 1 ] && [ ! -e "$ancien" ] || exit 1
marquer 1
verifier demande 0 0
[ "$sim_departs" = 2 ]
chmod 600 "$programme"
verifier indisponible 0 0
[ "$sim_arrets" = 2 ]
chmod 700 "$programme"
verifier demande 0 0
[ "$sim_departs" = 3 ]
printf 'actif=1\nactif=0\n' > "$conf/actif.conf"
verifier repos 0 0
printf 'actif=1\000\n' > "$conf/actif.conf"
verifier repos 0 0
rm "$conf/actif.conf"
printf 'actif=1\n' > "$tmp/cible"
ln -s "$tmp/cible" "$conf/actif.conf"
verifier repos 0 0
rm "$conf/actif.conf"
[ "$sim_actif" = 0 ] && [ "$sim_arrets" = 3 ] || exit 1
echo 'ok    indisponibilité, arrêt, reprise et fermeture du journal avant purge'

sim_echec=1
touch "$ancien"
if vbs_passage "$conf" "$journal" "$programme" > "$tmp/sortie" 2> "$tmp/erreur"; then exit 1; fi
[ ! -e "$ancien" ] && [ "$(cat "$tmp/erreur")" = 'VBS : application de la consigne non confirmée' ] || exit 1
sim_echec=0

# Simuler les intervalles sans attendre. Première suppression refusée, nouvel
# essai au repos, reprise puis désactivation du journal pendant la marche simulée.
touch "$ancien" "$recent"
conserver 2
(
  tour=0
  rm() {
    [ "$tour" != 0 ] || return 1
    command rm "$@"
  }
  sleep() {
    [ "$1" = 5 ] || exit 1
    tour=$((tour + 1))
    case "$tour" in
      1) [ -f "$ancien" ] && [ "$sim_mode" = repos ] || exit 1 ;;
      2) [ ! -e "$ancien" ] && [ -f "$recent" ] || exit 1
         marquer 1 ;;
      3) [ "$sim_mode" = demande ] && [ "$sim_jours" = 2 ] || exit 1
         conserver 0 ;;
      4) [ ! -e "$recent" ] && [ "$sim_jours" = 0 ] || exit 1
         exit 0 ;;
      *) exit 1 ;;
    esac
  }
  vbs_veiller "$conf" "$journal" "$programme"
) > "$tmp/sortie" 2> "$tmp/erreur"
grep -q 'échec de la purge' "$tmp/erreur"
grep -q 'nouvel essai' "$tmp/erreur"
[ ! -e "$programme.execute" ]
echo 'ok    purge malgré un incident du lanceur, échec de suppression et nouvel essai'

touch "$ancien"
ln -s "$journal" "$tmp/lien"
for cible in "$tmp/lien" "$tmp/lien/." "$conf" "$tmp/absent"; do
  if sh "$dossier/purge.sh" --une-fois "$conf" "$cible" 2>/dev/null; then exit 1; fi
done
if sh "$dossier/purge.sh" --une-fois "$tmp/absent" "$journal" 2>/dev/null; then exit 1; fi
[ -f "$ancien" ]
sortie=$(sh "$dossier/purge.sh" --une-fois "$conf" "$journal")
[ "$sortie" = 'consigne=entretien jours=0 supprimes=1' ]
[ ! -e "$ancien" ] && [ -f "$journal/autre.log" ] || exit 1
echo 'ok    entretien autonome sans lanceur, refus des chemins ambigus'
