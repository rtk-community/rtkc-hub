#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai du démarrage du caster (deploy/caster/entrypoint.sh) quand generated/ n'a plus de place :
#   - il démarre avec les derniers fichiers complets, et le journal le dit ;
#   - un fichier n'est remplacé que par un fichier complet, droits et propriétaire gardés ;
#   - un premier démarrage sans place est refusé, jamais fait avec des comptes partiels ;
#   - un fichier vide est un reste : refait et annoncé, sans jamais ouvrir l'accès des rovers ;
#   - un fichier publié par le hub pendant le démarrage n'est jamais recouvert ;
#   - une configuration du dépôt incomplète ou refusée par le caster ne remplace pas la dernière.
# Chaque cas est joué avec dash et avec bash --posix, sous l'utilisateur 10001 de l'image, sur un petit
# tmpfs démonté à la fin. Demande root (sudo -n sinon) pour monter ce tmpfs. Aucun réseau, aucun caster lancé.
# ENTREE : script essayé (défaut : celui du dépôt).
# shellcheck disable=SC2016,SC2034 # verifier évalue ses conditions plus tard, dans ce script
set -euo pipefail
racine=$(cd "$(dirname "$0")/../.." && pwd)
entree=${ENTREE:-$racine/deploy/caster/entrypoint.sh}
if [ "$(id -u)" -ne 0 ]; then
  exec sudo -n env ENTREE="$entree" "$0" "$@"
fi
t=$(mktemp -d)
fin() { umount "$t"/*/generated 2> /dev/null || :; rm -rf "$t"; }
trap fin EXIT
chmod 755 "$t"
n=0
echecs=0
ok() { n=$((n + 1)); echo "ok    $1"; }
ko() { n=$((n + 1)); echecs=$((echecs + 1)); echo "ÉCHEC $1"; }
verifier() { if eval "$1"; then ok "$nom : $2"; else ko "$nom : $2"; fi; }

# Nouvelle installation, sur un tmpfs de 16 blocs de 4 Kio.
installer() {
  if [ -n "${etc:-}" ]; then umount "$etc/generated"; rm -rf "$etc"; fi
  etc=$(mktemp -d "$t/etc.XXXX")
  chmod 755 "$etc"
  mkdir "$etc/generated"
  mount -t tmpfs -o size=64k,mode=755,uid=10001,gid=10001 essai-caster "$etc/generated"
  cp "$racine"/deploy/caster/{caster.yaml,caster-vbs.yaml,sourcetable.header,host.auth,blocklist} "$etc/"
  chmod 644 "$etc"/*.*
  sed "s|/etc/rtkc|$etc|g" "$entree" > "$etc/entree.sh"
  G=$etc/generated
}
demarrer() { # rend le code du démarrage ; « DÉMARRÉ » remplace le programme du caster
  local code=0
  # shellcheck disable=SC2086 # nom du shell et ses options
  setpriv --reuid 10001 --regid 10001 --clear-groups env -i PATH="${chemin:+$chemin:}/usr/bin:/bin" \
    MAPI_PASSWORD="${mdp:-essai}" FRONTAL_SUBNET_PREFIX="${prefixe:-172.31.254}" VBS_ENABLE="${vbs:-0}" \
    ${limite:+prlimit --fsize="$limite"} $sh "$etc/entree.sh" ${commande:-echo DÉMARRÉ} > "$t/journal" 2>&1 || code=$?
  return "$code"
} 2> /dev/null
demarre() { demarrer && grep -qx DÉMARRÉ "$t/journal"; }
refuse() { ! demarrer && ! grep -qx DÉMARRÉ "$t/journal"; }
publier() { # source.auth de 100 comptes, posé comme le fait le hub (renommage)
  { echo '# Fichier du hub'; echo 'admin:admin:essai'
    for i in $(seq 100); do echo "BASE$i:BASE$i:mot-de-passe-de-la-base-numero-$i"; done; } > "$t/hub"
  install -o 10001 -g 10001 -m "${1:-640}" "$t/hub" "$G/.tmp-1-1"
  mv "$G/.tmp-1-1" "$G/source.auth"
}
remplir() { # $1 : blocs à laisser libres
  rm -f "$G/lest"
  dd if=/dev/zero of="$G/lest" bs=4096 count=$(($(stat -f -c %a "$G") - $1)) status=none
  [ "$(stat -f -c %a "$G")" -eq "$1" ]
}
comptes() { grep -c '^BASE' "$G/source.auth"; }
photo() { (cd "$G" && for f in sourcetable.dat source.auth blocklist rover.auth caster.yaml; do stat -c '%n %a %u %g' "$f"; sha256sum "$f"; done); }

for sh in dash 'bash --posix'; do
  nom="$sh, place suffisante"
  installer
  verifier demarre 'premier démarrage'
  verifier '[ "$(cat "$G/source.auth")" = admin:admin:essai ]' 'compte admin seul'
  verifier '[ "$(cat "$G/blocklist")" = "$(cat "$etc/blocklist")" ] && [ "$(cat "$G/sourcetable.dat")" = "$(cat "$etc/sourcetable.header")" ]' 'fichiers de départ complets'
  verifier 'demarre && [ "$(cat "$G/source.auth")" = admin:admin:essai ]' 'aucun autre compte que admin : accepté'
  publier 600
  verifier 'mdp=neuf demarre && [ "$(comptes)" = 100 ] && [ "$(head -n 1 "$G/source.auth")" = admin:admin:neuf ] && [ "$(grep -c "^admin:" "$G/source.auth")" = 1 ]' 'mot de passe admin changé, 100 comptes gardés'
  verifier '[ "$(stat -c "%a %u %g" "$G/source.auth")" = "600 10001 10001" ]' 'droits et propriétaire gardés'
  verifier 'prefixe=10.9.8 demarre && grep -qx "  - 10.9.8.2/32" "$G/caster.yaml" && ! grep -q "^  - 172.31.254.2/32" "$G/caster.yaml"' 'proxy de confiance adapté'
  verifier '! ls "$G"/*.tmp > /dev/null 2>&1' 'aucun fichier provisoire laissé'

  for libres in 0 1; do
    nom="$sh, $libres bloc libre"
    installer
    demarrer
    publier
    remplir "$libres"
    avant=$(photo)
    verifier demarre 'le caster démarre'
    verifier '[ "$(comptes)" = 100 ]' '100 comptes sur 100'
    verifier '[ "$(photo)" = "$avant" ]' 'fichiers, droits et propriétaires inchangés'
    verifier 'grep -q "source.auth non mis à jour" "$t/journal" && grep -q "compte de base retiré" "$t/journal"' 'le journal le dit, comptes retirés compris'
    # caster.yaml à changer aussi : gardé entier, jamais à moitié adapté.
    verifier 'vbs=1 prefixe=10.9.8 demarre && [ "$(photo)" = "$avant" ] && grep -q "caster.yaml non mis à jour" "$t/journal"' 'caster.yaml : ancien gardé entier'
    verifier '! grep -q "proxy de confiance 10.9.8.2" "$t/journal"' 'caster.yaml : proxy non appliqué, non annoncé'
    # Compte retiré et publié par le hub avant que la place manque : il ne revient pas, même si un
    # provisoire d'un ancien démarrage le porte encore.
    rm -f "$G/lest"
    cp "$G/source.auth" "$G/source.auth.tmp"
    chown 10001:10001 "$G/source.auth.tmp"
    sed -i '/^BASE50:/d' "$G/source.auth"
    chown 10001:10001 "$G/source.auth"
    remplir "$libres"
    verifier 'demarre && [ "$(comptes)" = 99 ] && ! grep -q "^BASE50:" "$G/source.auth"' 'un compte retiré ne revient pas'
    rm -f "$G/lest"
    verifier 'mdp=neuf vbs=1 demarre && [ "$(comptes)" = 99 ] && grep -qx admin:admin:neuf "$G/source.auth" && grep -q "^    vbs_mountpoint:" "$G/caster.yaml"' 'place rendue : fichiers remis à jour'

    nom="$sh, premier démarrage, $libres bloc libre"
    installer
    remplir "$libres"
    verifier refuse 'refusé'
    verifier 'grep -q "démarrage refusé, .* n.existe pas encore" "$t/journal"' 'message clair'
    verifier '[ ! -e "$G/source.auth" ]' 'aucun compte partiel'
    rm -f "$G/lest"
    verifier 'demarre && [ "$(cat "$G/source.auth")" = admin:admin:essai ] && [ "$(cat "$G/blocklist")" = "$(cat "$etc/blocklist")" ]' 'place rendue : démarre, fichiers complets'

    nom="$sh, source.auth absent, $libres bloc libre"
    rm "$G/source.auth"
    remplir "$libres"
    # Un bloc suffit au seul compte admin : complet, donc accepté.
    if [ "$libres" = 0 ]; then
      verifier 'refuse && [ ! -e "$G/source.auth" ] && grep -q "source.auth n.existe pas encore" "$t/journal"' 'refusé, message clair'
    else
      verifier 'demarre && [ "$(cat "$G/source.auth")" = admin:admin:essai ]' 'compte admin complet, démarre'
    fi
  done

  nom="$sh, fichier vide"
  installer
  demarrer
  publier
  vider() { : > "$G/$1"; chown 10001:10001 "$G/$1"; chmod 640 "$G/$1"; }
  vider blocklist
  verifier 'demarre && [ "$(cat "$G/blocklist")" = "$(cat "$etc/blocklist")" ] && grep -q "blocklist vide" "$t/journal"' 'blocklist refaite, journal'
  vider sourcetable.dat
  verifier 'demarre && [ "$(cat "$G/sourcetable.dat")" = "$(cat "$etc/sourcetable.header")" ] && grep -q "sourcetable.dat vide" "$t/journal"' 'sourcetable refaite, journal'
  vider rover.auth
  verifier 'demarre && [ -s "$G/rover.auth" ] && ! grep -qv "^#" "$G/rover.auth" && grep -q "accès des rovers fermé" "$t/journal"' 'rover.auth : accès fermé, jamais ouvert, journal'
  verifier 'demarre && ! grep -qv "^#" "$G/rover.auth" && grep -q "accès des rovers fermé" "$t/journal"' 'rover.auth : rappelé au démarrage suivant'
  printf '# Fichier du hub\npublic:*\n' > "$G/rover.auth"
  verifier 'demarre && grep -qx "public:\*" "$G/rover.auth" && ! grep -q "accès des rovers fermé" "$t/journal"' 'rover.auth réécrit par le hub : gardé, plus de rappel'
  vider source.auth
  verifier 'demarre && [ "$(cat "$G/source.auth")" = admin:admin:essai ] && grep -q "source.auth vide" "$t/journal"' 'source.auth : compte admin seul, journal'
  for f in source.auth sourcetable.dat blocklist rover.auth caster.yaml; do
    publier
    vider "$f"
    remplir 0
    verifier 'refuse && [ ! -s "$G/$f" ] && grep -q "démarrage refusé, $f est vide" "$t/journal" && ! grep -q "$f non mis à jour" "$t/journal"' "$f, 0 bloc libre : refusé, jamais annoncé complet"
    rm -f "$G/lest"
    verifier 'demarre && [ -s "$G/$f" ]' "$f, place rendue : démarre"
  done

  nom="$sh, écriture coupée"
  installer
  demarrer
  publier
  avant=$(photo)
  verifier 'limite=2048 demarre && [ "$(photo)" = "$avant" ] && grep -q "source.auth non mis à jour" "$t/journal"' 'arrêtée au milieu par le système : ancien gardé'
  # Machine coupée pendant l'écriture : le provisoire reste à moitié écrit, le script est tué.
  mkdir -p "$etc/faux"
  printf '#!/bin/sh\ntruncate -s 2000 "$1"\nkill -9 "$PPID"\n' > "$etc/faux/sync"
  chmod 755 "$etc/faux" "$etc/faux/sync"
  verifier 'chemin=$etc/faux refuse && [ "$(photo)" = "$avant" ] && [ "$(stat -c %s "$G/source.auth.tmp")" = 2000 ]' 'coupure : ancien fichier intact'
  verifier 'demarre && [ "$(comptes)" = 100 ] && [ ! -e "$G/source.auth.tmp" ]' 'relance : 100 comptes, reste retiré'

  nom="$sh, lecture en échec"
  printf '#!/bin/sh\ncase "$*" in *source.auth*) head -n 60 "$G"; exit 2 ;; esac\nexec /usr/bin/grep "$@"\n' > "$etc/faux/grep"
  sed -i "s|\"\$G\"|$G/source.auth|" "$etc/faux/grep"
  rm "$etc/faux/sync"
  chmod 755 "$etc/faux/grep"
  avant=$(photo)
  verifier 'chemin=$etc/faux mdp=neuf demarre && [ "$(photo)" = "$avant" ] && grep -q "lecture impossible, code 2" "$t/journal"' 'ancien fichier gardé, code au journal'

  nom="$sh, hub qui publie pendant le démarrage"
  sed '/^BASE50:/d' "$G/source.auth" > "$G/neuf"
  chown 10001:10001 "$G/neuf"
  printf '#!/bin/sh\n[ ! -e %s/neuf ] || mv -f %s/neuf %s/source.auth\n' "$G" "$G" "$G" > "$etc/faux/sync"
  chmod 755 "$etc/faux/sync"
  rm "$etc/faux/grep"
  verifier 'chemin=$etc/faux mdp=neuf demarre && [ "$(comptes)" = 99 ] && ! grep -q "^BASE50:" "$G/source.auth"' 'le compte qu'"'"'il retire ne revient pas'

  # Le hub publie juste avant l'appel de $1 (mv, ln ou sync) qui porte sur le fichier $2.
  publie_avant() {
    rm -f "$etc"/faux/*
    { echo '#!/bin/sh'
      echo "case \"\$*\" in *$2*) [ ! -e $G/neuf ] || /bin/mv -f $G/neuf $G/$2 ;; esac"
      echo "exec /usr/bin/$1 \"\$@\""; } > "$etc/faux/$1"
    chmod 755 "$etc/faux/$1"
    chown 10001:10001 "$G/neuf"
  }
  for appel in mv ln; do
    nom="$sh, hub qui publie au moment du remplacement ($appel)"
    publier
    sed '/^BASE50:/d' "$G/source.auth" > "$G/neuf"
    publie_avant "$appel" source.auth
    verifier 'chemin=$etc/faux mdp=autre$appel demarre && [ ! -e "$G/neuf" ] && [ "$(comptes)" = 99 ] && ! grep -q "^BASE50:" "$G/source.auth"' 'sa liste est gardée'
    verifier '! ls "$G"/*.tmp "$G"/*.ancien > /dev/null 2>&1' 'aucun reste'
  done
  nom="$sh, premier démarrage, hub qui publie en même temps"
  for appel in sync ln; do
    for f in source.auth sourcetable.dat blocklist rover.auth; do
      installer
      mkdir -p "$etc/faux"
      chmod 755 "$etc/faux"
      printf '# Fichier du hub\nliste-du-hub\n' > "$G/neuf"
      publie_avant "$appel" "$f"
      verifier 'chemin=$etc/faux demarre && [ ! -e "$G/neuf" ] && grep -qx liste-du-hub "$G/$f" && grep -q "$f publié par le hub" "$t/journal"' "$f gardé ($appel)"
    done
  done

  nom="$sh, arrêt brutal pendant le remplacement"
  installer
  mkdir -p "$etc/faux"
  chmod 755 "$etc/faux"
  demarrer
  publier
  printf '#!/bin/sh\nkill -9 "$PPID"\n' > "$etc/faux/ln"
  chmod 755 "$etc/faux/ln"
  verifier 'chemin=$etc/faux mdp=neuf refuse && [ ! -e "$G/source.auth" ] && [ -s "$G/source.auth.ancien" ]' 'ancien fichier encore là, sous un autre nom'
  remplir 0
  verifier 'demarre && [ "$(comptes)" = 100 ] && [ ! -e "$G/source.auth.ancien" ]' 'relance, 0 bloc libre : 100 comptes'
  rm -f "$G/lest" "$etc/faux/ln"
  # Un ancien démarrage encore en cours entre les deux étapes : le suivant l'attend.
  printf '#!/bin/sh\ncase "$*" in *source.auth) : > %s/ecarte; sleep 1 ;; esac\nexec /usr/bin/ln "$@"\n' "$G" > "$etc/faux/ln"
  chmod 755 "$etc/faux/ln"
  (chemin=$etc/faux mdp=premier demarrer) &
  premier=$!
  for _ in $(seq 100); do [ ! -e "$G/ecarte" ] || break; sleep 0.1; done
  verifier '[ -e "$G/ecarte" ] && mdp=second demarre && wait "$premier" && [ "$(comptes)" = 100 ] && grep -qx admin:admin:second "$G/source.auth"' 'deux démarrages en même temps : 100 comptes'
  rm -f "$etc/faux/ln" "$G/ecarte"
  : > "$G/tenu"
  flock "$G" sh -c "sleep 1; rm '$G/tenu'" &
  for _ in $(seq 100); do flock -n "$G" true || break; sleep 0.1; done
  verifier 'demarre && [ ! -e "$G/tenu" ]' 'dossier tenu par un autre démarrage : attendu'
  wait
  verifier 'commande="flock -n $G echo DÉMARRÉ" demarre' 'verrou rendu avant de lancer le caster'

  nom="$sh, configuration du dépôt abîmée"
  cp "$etc/caster.yaml" "$t/entier.yaml"
  taille=$(stat -c %s "$t/entier.yaml")
  demarrer
  perdue=$(grep -b '^admin_user:' "$t/entier.yaml" | cut -d: -f1)
  avant=$(photo)
  for octets in 0 500 1500 "$perdue"; do
    head -c "$octets" "$t/entier.yaml" > "$etc/caster.yaml"
    verifier 'demarre && [ "$(photo)" = "$avant" ] && grep -q "caster.yaml non mis à jour (configuration du dépôt" "$t/journal"' "coupée à $octets octets sur $taille : dernière gardée, journal"
  done
  cp "$t/entier.yaml" "$etc/caster.yaml"
  # Faux caster : refuse toute configuration qui porte « cle_inconnue ».
  printf '#!/bin/sh\n! grep -q "^cle_inconnue" "$2" || { echo "clé inconnue" >&2; exit 1; }\n[ "${3:-}" = --check ] || echo DÉMARRÉ\n' > "$etc/faux/caster"
  chmod 755 "$etc/faux/caster"
  echo 'cle_inconnue: 1' >> "$etc/caster.yaml"
  verifier 'commande="$etc/faux/caster -c $G/caster.yaml" demarre && [ "$(photo)" = "$avant" ] && grep -q "refusée par le caster" "$t/journal"' 'refusée par le caster : dernière gardée, journal'
  sed 's/^hysteresis_m:.*/hysteresis_m: 750.0/' "$t/entier.yaml" > "$etc/caster.yaml"
  verifier 'commande="$etc/faux/caster -c $G/caster.yaml" demarre && grep -qx "hysteresis_m: 750.0" "$G/caster.yaml"' 'acceptée par le caster : mise en place'
done

echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
