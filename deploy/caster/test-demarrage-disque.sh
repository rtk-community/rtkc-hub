#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai du démarrage du caster (deploy/caster/entrypoint.sh) quand generated/ n'a plus de place :
#   - il démarre avec les derniers fichiers complets, et le journal le dit ;
#   - un fichier n'est remplacé que par un fichier complet, droits et propriétaire gardés ;
#   - un premier démarrage sans place est refusé, jamais fait avec des comptes partiels.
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
    ${limite:+prlimit --fsize="$limite"} $sh "$etc/entree.sh" echo DÉMARRÉ > "$t/journal" 2>&1 || code=$?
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

  nom="$sh, fichier vide voulu"
  installer
  demarrer
  : > "$G/blocklist"
  : > "$G/rover.auth"
  verifier 'demarre && [ -e "$G/blocklist" ] && [ ! -s "$G/blocklist" ] && [ -e "$G/rover.auth" ] && [ ! -s "$G/rover.auth" ]' 'blocklist et rover.auth vides restent vides'
  : > "$G/source.auth"
  verifier 'demarre && [ "$(cat "$G/source.auth")" = admin:admin:essai ]' 'source.auth vide : compte admin seul'
  : > "$G/source.auth"
  remplir 0
  verifier 'demarre && [ ! -s "$G/source.auth" ]' 'source.auth vide, 0 bloc libre : démarre, reste vide'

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
done

echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
