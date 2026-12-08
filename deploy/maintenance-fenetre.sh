#!/usr/bin/env bash
# Déclare une fenêtre de maintenance (mise à jour du routeur UniFi…) pour le banc d'endurance :
# les incidents du serveur d’essai et/ou du poste d’essai qui tombent dans la fenêtre sont mis de côté, sans rien deviner.
# Utilisable tout de suite, sans le hub C (qui offre le même réglage dans un onglet).
#
#   sudo ./deploy/maintenance-fenetre.sh [--debut maintenant|AAAA-MM-JJTHH:MMZ] [--duree MIN | --fin AAAA-MM-JJTHH:MMZ]
#                                        [--type routeur_unifi|box_internet|electricite|autre]
#                                        [--portee deux|hub|station] [--motif "texte"]
#   sudo ./deploy/maintenance-fenetre.sh --annuler ID
#   ./deploy/maintenance-fenetre.sh --liste
#
# Choix par défaut (les recommandés) :
#   --duree 30   recommandé : une mise à jour UniFi dure 5 à 15 min, plus la reprise des flux
#   --portee deux recommandé, à confirmer par les mesures (le 03/12 15:03 et le 05/12 11:20,
#                seul le poste d’essai a vu la coupure) ; .8 seul et poste d’essai seul restent possibles
#   --type routeur_unifi recommandé : seule maintenance planifiée connue sur ce réseau
#
# Règles (revérifiées par les relevés) : début au plus tôt 10 min avant la déclaration (à l'avance,
# c'est permis), durée de 1 min à 12 h. Le motif : 200 caractères au plus, sans guillemet droit,
# barre oblique inverse ni caractère de contrôle (même règle que le hub C).
# Fichier : $RTKC_MAINTENANCE_DIR/fenetres.jsonl
# (défaut /var/lib/rtkc/maintenance ; anciens noms acceptés, voir rtkc_dossier_maintenance), une
# ligne par déclaration ou annulation, jamais réécrit.
set -euo pipefail
# Sous sudo, la langue peut manquer : un motif accentué serait refusé par [[:alnum:]].
export LC_ALL=C.UTF-8

# Renommage rtkc (docs/renommage-rtkc.md) : RTKC_MAINTENANCE_DIR d'abord, puis l'ancien nom
# RTKC_MAINTENANCE_DIR (avertissement) ; sans variable, /var/lib/rtkc/maintenance s'il existe,
# sinon l'ancien dossier /var/lib/rtkc/maintenance s'il existe, sinon le nouveau. Rien n'est
# déplacé. Arguments (essais) : nouveau et ancien dossier par défaut.
rtkc_dossier_maintenance() {
  local nouveau=${1:-/var/lib/rtkc/maintenance} ancien=${2:-/var/lib/rtkc/maintenance}
  if [ -n "${RTKC_MAINTENANCE_DIR+x}" ]; then
    printf '%s\n' "$RTKC_MAINTENANCE_DIR"
  elif [ -n "${RTKC_MAINTENANCE_DIR+x}" ]; then
    echo "avertissement : RTKC_MAINTENANCE_DIR lue sous son ancien nom ; renommez-la RTKC_MAINTENANCE_DIR" >&2
    printf '%s\n' "$RTKC_MAINTENANCE_DIR"
  elif [ -e "$nouveau" ] || [ ! -e "$ancien" ]; then
    printf '%s\n' "$nouveau"
  else
    printf '%s\n' "$ancien"
  fi
}

DIR="$(rtkc_dossier_maintenance)"
FICHIER="$DIR/fenetres.jsonl"
DELAI_DECLARATION_S=600
DUREE_MAX_S=43200

die() { echo "Refusé : $*" >&2; exit 2; }
heure() { date -u -d "@$1" +%Y-%m-%dT%H:%M:%SZ; }
lire_heure() {
  local v=$1
  [[ "$v" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}(:[0-9]{2})?Z$ ]] \
    || die "heure attendue : maintenant ou AAAA-MM-JJTHH:MMZ (UTC), reçu « $v »"
  date -u -d "${v%Z}Z" +%s 2>/dev/null || die "heure invalide : $v"
}

DEBUT=maintenant FIN="" DUREE="" TYPE=routeur_unifi PORTEE=deux MOTIF="" ANNULER="" LISTE=0
while [ $# -gt 0 ]; do
  case "$1" in
    --debut) DEBUT=${2:?--debut demande une heure}; shift 2 ;;
    --fin) FIN=${2:?--fin demande une heure}; shift 2 ;;
    --duree) DUREE=${2:?--duree demande des minutes}; shift 2 ;;
    --type) TYPE=${2:?--type demande une valeur}; shift 2 ;;
    --portee) PORTEE=${2:?--portee demande une valeur}; shift 2 ;;
    --motif) MOTIF=${2-}; shift 2 ;;
    --annuler) ANNULER=${2:?--annuler demande un identifiant}; shift 2 ;;
    --liste) LISTE=1; shift ;;
    -h|--help) sed -n '2,/^[^#]/{/^#/p}' "${BASH_SOURCE[0]}"; exit 0 ;;
    *) die "option inconnue : $1" ;;
  esac
done

if [ "$LISTE" = 1 ]; then
  [ -s "$FICHIER" ] && cat "$FICHIER" || echo "Aucune fenêtre déclarée ($FICHIER)."
  exit 0
fi

ecrire() {
  mkdir -p -m 0755 "$DIR" 2>/dev/null || die "dossier $DIR impossible à créer (lancer avec sudo)"
  touch "$FICHIER" 2>/dev/null || die "$FICHIER non inscriptible (lancer avec sudo)"
  chmod 0644 "$FICHIER" 2>/dev/null || true
  # Même verrou que le hub C : une ligne entière à la fois.
  {
    flock -w 10 9 || die "fichier occupé"
    printf '%s\n' "$1" >> "$FICHIER"
  } 9>> "$FICHIER"
}

MAINTENANT=$(date -u +%s)
PAR="script${SUDO_USER:+:$SUDO_USER}"
[[ "$PAR" =~ ^[A-Za-z0-9:._-]+$ ]] || PAR=script

if [ -n "$ANNULER" ]; then
  [[ "$ANNULER" =~ ^f-[0-9]{9,11}-[0-9a-f]{4}$ ]] || die "identifiant inconnu : $ANNULER"
  grep -q "\"id\": \"$ANNULER\", \"declaree_utc\"" "$FICHIER" 2>/dev/null || die "fenêtre $ANNULER introuvable"
  ecrire "{\"id\": \"$ANNULER\", \"annulee_utc\": \"$(heure "$MAINTENANT")\", \"par\": \"$PAR\"}"
  echo "Fenêtre $ANNULER annulée (avant son début : retirée ; pendant : terminée maintenant)."
  exit 0
fi

case "$TYPE" in routeur_unifi|box_internet|electricite|autre) ;; *) die "type inconnu : $TYPE" ;; esac
case "$PORTEE" in deux|hub|station) ;; *) die "portée inconnue : $PORTEE (deux, hub ou station)" ;; esac
[ "${#MOTIF}" -le 200 ] || die "motif trop long (200 caractères au plus)"
# Même règle que le hub C et les relevés : ni caractère de contrôle, ni « " », ni « \ », ni
# séparateur de ligne Unicode.
case "$MOTIF" in
  *[[:cntrl:]]*|*'"'*|*'\'*|*$'\u2028'*|*$'\u2029'*) die "motif : ni guillemet droit, ni barre oblique inverse, ni caractère de contrôle" ;;
esac
MOTIF=$(tr -s '[:space:]' ' ' <<< "$MOTIF" | sed 's/^ //; s/ $//')

if [ "$DEBUT" = maintenant ]; then D=$MAINTENANT; else D=$(lire_heure "$DEBUT"); fi
if [ -n "$FIN" ] && [ -n "$DUREE" ]; then die "--fin ou --duree, pas les deux"; fi
if [ -n "$FIN" ]; then
  F=$(lire_heure "$FIN")
else
  DUREE=${DUREE:-30}
  [[ "$DUREE" =~ ^[0-9]{1,4}$ ]] || die "--duree : un nombre de minutes"
  F=$((D + DUREE * 60))
fi
[ "$D" -ge $((MAINTENANT - DELAI_DECLARATION_S)) ] \
  || die "début plus de 10 min avant maintenant : une fenêtre se déclare avant ou au plus tard 10 min après son début"
[ "$F" -gt "$D" ] || die "la fin doit être après le début"
[ $((F - D)) -le "$DUREE_MAX_S" ] || die "12 h au plus"

ID="f-$D-$(od -An -N2 -tx1 /dev/urandom | tr -d ' \n')"
ecrire "{\"id\": \"$ID\", \"declaree_utc\": \"$(heure "$MAINTENANT")\", \"debut_utc\": \"$(heure "$D")\", \"fin_utc\": \"$(heure "$F")\", \"type\": \"$TYPE\", \"portee\": \"$PORTEE\", \"motif\": \"$MOTIF\", \"par\": \"$PAR\"}"
echo "Fenêtre $ID déclarée : $(heure "$D") → $(heure "$F"), $TYPE, portée $PORTEE."
echo "Pour l'annuler : sudo ./deploy/maintenance-fenetre.sh --annuler $ID"
