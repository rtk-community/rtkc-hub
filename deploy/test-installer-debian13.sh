#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai de deploy/installer-debian.sh sous Debian 13 ou Ubuntu 24.04 : un conteneur jetable, effacé à la fin.
#
#   deploy/test-installer-debian13.sh [--sans-miroirs | --ubuntu]
#
# Vrais : la machine (root, /opt, /etc, /var), apt et dpkg, l'archive de ce dépôt (commit HEAD) fabriquée
# par tools/archive_publication.sh, son clone git. Joué jusqu'à l'appel de deploy/install.sh, remplacé par
# un témoin : ni Docker, ni pare-feu. Changés dans le script essayé : l'adresse du dépôt (dossier local),
# la clé publique (jetable) et la place demandée (contrôle essayé dans test-installer-debian.sh).
# Un paquet d'essai, servi par un dépôt apt local, a une nouvelle version, un fichier de réglage modifié
# par l'exploitant, et une installation lente pendant laquelle la connexion est coupée.
#
# Par défaut : image minimale, outils et mise à niveau pris sur les vrais dépôts Debian.
# --sans-miroirs : sans réseau, image qui a déjà curl, git, openssl et python3 ; « ss » est une doublure.
set -euo pipefail
racine=$(cd "$(dirname "$0")/.." && pwd)
image=debian:trixie-slim reseau=bridge miroirs=1
case "${1:-}" in
  "") ;;
  --ubuntu) image=ubuntu:24.04 ;;
  --sans-miroirs) image=buildpack-deps:trixie-scm reseau=none miroirs=0 ;;
  *) echo "option inconnue : $1" >&2; exit 2 ;;
esac
t=$(mktemp -d)
nom=rtkc-essai-installer-$$
trap 'docker rm -f "$nom" >/dev/null 2>&1 || true; rm -rf -- "${t:?}"' EXIT
export GIT_AUTHOR_NAME=essai GIT_AUTHOR_EMAIL=essai@example.invalid GIT_COMMITTER_NAME=essai GIT_COMMITTER_EMAIL=essai@example.invalid

# Version d'essai : HEAD de ce dépôt, avec install.sh remplacé par un témoin.
v=9.9.9-rc.1
git clone -q --no-hardlinks "$racine" "$t/source"
cat > "$t/source/deploy/install.sh" <<'FIN'
#!/usr/bin/env bash
{ pwd; printf '%s\n' "$@"; } > /root/appel-install
FIN
git -C "$t/source" checkout -q -B main
git -C "$t/source" -c commit.gpgsign=false commit -qm "témoin" deploy/install.sh
git -C "$t/source" tag "v$v"
d="$t/partage/site/releases/download/v$v"
mkdir -p "$t/partage"
git clone -q --bare --no-hardlinks "$t/source" "$t/partage/site"
mkdir -p "$d" "$t/partage/site/raw/main/deploy"
(cd "$t/source" && tools/archive_publication.sh "$v" "$d" > "$d/SHA256SUMS")
(umask 077; openssl genpkey -algorithm ed25519 -out "$t/cle.pem" 2>/dev/null)
python3 -I "$racine/tools/signature_publication.py" signer --cle-privee "$t/cle.pem" --fichier "$d/SHA256SUMS" --sortie "$d/SHA256SUMS.sig"
printf '{"format": 1, "versions": [{"etiquette": "v%s", "suspendue": false}]}\n' "$v" > "$t/partage/site/raw/main/deploy/versions-publiees.json"
cle=$(python3 -I "$racine/tools/signature_publication.py" cle-publique --cle-privee "$t/cle.pem")
sed -e 's#^DEPOT=.*#DEPOT=file:///partage/site#' -e "s#^CLE_PUBLICATION=.*#CLE_PUBLICATION=\"$cle\"#" -e 's#^PLACE_MO=.*#PLACE_MO=500#' \
  "$racine/deploy/installer-debian.sh" > "$t/partage/installer-debian.sh"
[ "$(diff "$racine/deploy/installer-debian.sh" "$t/partage/installer-debian.sh" | grep -c '^>')" = 3 ]
chmod -R a+rX "$t/partage"

# Un terminal qu'on peut couper, comme une connexion SSH : répond « o », puis se ferme à « Setting up essai-rtkc ».
cat > "$t/partage/coupure.py" <<'FIN'
import os, pty, signal, sys
pid, fd = pty.fork()
if pid == 0:
    # Comme une session SSH : certains Docker lancent leurs processus avec SIGHUP déjà ignoré.
    signal.signal(signal.SIGHUP, signal.SIG_DFL)
    os.execvp("bash", ["bash", "/partage/installer-debian.sh"])
vu = b""
while True:
    try:
        vu += os.read(fd, 4096)
    except OSError:
        sys.exit("fini avant la coupure :\n" + vu.decode(errors="replace"))
    if b"[o/N]" in vu:
        os.write(fd, b"o\n")
        vu = b""
    if b"Setting up essai-rtkc" in vu:
        break
os.close(fd)
os.waitpid(pid, 0)
print("connexion coupée pendant l'installation du paquet")
FIN

docker run -d --name "$nom" --network "$reseau" -e MIROIRS=$miroirs -e V=$v -v "$t/partage:/partage:ro" "$image" sleep 3600 >/dev/null
docker exec -i "$nom" bash -s <<'FIN' | tee "$t/essai"
# Le script arrive sur l'entrée standard de bash. Certains paquets peuvent consommer la suite
# des commandes. Lire le bloc entier avant de commencer et ne donner aucune entrée aux paquets.
{
set -euo pipefail
umask 022
echecs=0
verifier() { if eval "$1"; then echo "ok    $2"; else echecs=$((echecs + 1)); echo "ÉCHEC $2"; fi; }
. /etc/os-release; echo "== $PRETTY_NAME, $(dpkg --print-architecture)"
if [ "$MIROIRS" = 1 ]; then # ce que dit le README, et les outils d'une Debian 13 installée que l'image n'a pas
  apt-get update -q && apt-get install -y -q --no-install-recommends curl ca-certificates iproute2
else
  printf '#!/bin/sh\n' > /usr/local/bin/ss; chmod +x /usr/local/bin/ss
  rm -f /etc/apt/sources.list.d/*
fi >/dev/null
git config --global --add safe.directory /partage/site 2>/dev/null || printf '[safe]\n\tdirectory = /partage/site\n' > /root/.gitconfig

paquet() { # version, durée de l'installation
  mkdir -p "/fab/$1/DEBIAN" "/fab/$1/etc" /depot-essai
  printf 'Package: essai-rtkc\nVersion: %s\nArchitecture: all\nMaintainer: essai <essai@example.invalid>\nDescription: essai\n' "$1" > "/fab/$1/DEBIAN/control"
  echo /etc/essai-rtkc.conf > "/fab/$1/DEBIAN/conffiles"
  echo "origine $1" > "/fab/$1/etc/essai-rtkc.conf"
  printf '#!/bin/sh\nsleep %s\necho "fin du réglage"\ntouch /root/configure-%s\n' "$2" "$1" > "/fab/$1/DEBIAN/postinst"
  chmod 755 "/fab/$1/DEBIAN/postinst"
  dpkg-deb --root-owner-group -b "/fab/$1" "/depot-essai/essai-rtkc_$1.deb" >/dev/null
}
paquet 1.0 0; dpkg -i /depot-essai/essai-rtkc_1.0.deb >/dev/null
echo "réglage de l'exploitant" > /etc/essai-rtkc.conf
rm /depot-essai/essai-rtkc_1.0.deb; paquet 2.0 8
cd /depot-essai
{ dpkg-deb -f essai-rtkc_2.0.deb; echo "Filename: ./essai-rtkc_2.0.deb"; echo "Size: $(stat -c %s essai-rtkc_2.0.deb)"; echo "SHA256: $(sha256sum essai-rtkc_2.0.deb | cut -d' ' -f1)"; echo; } > Packages
printf 'Suite: ./\nSHA256:\n %s %s Packages\n' "$(sha256sum Packages | cut -d' ' -f1)" "$(stat -c %s Packages)" > Release
echo 'deb [trusted=yes] file:/depot-essai ./' > /etc/apt/sources.list.d/essai.list
cd /root

echo "== Connexion coupée pendant la mise à niveau"
if [ "$MIROIRS" = 1 ]; then apt-get install -y -q --no-install-recommends python3 >/dev/null; fi
python3 -I /partage/coupure.py
verifier '[ ! -e /root/configure-2.0 ]' "le paquet était en cours d'installation à la coupure"
code=0; bash /partage/installer-debian.sh --sans-question > /root/sortie 2>&1 || code=$?
verifier '[ $code = 1 ] && grep -q "tourne déjà" /root/sortie' "relancé aussitôt : dit que la mise à niveau finit"
for _ in $(seq 60); do flock -n /run/rtkc-hub-installer.verrou true && break; sleep 1; done
verifier '[ -e /root/configure-2.0 ] && [ "$(dpkg-query -W -f "\${Version} \${db:Status-Status}" essai-rtkc)" = "2.0 installed" ] && [ -z "$(dpkg --audit)" ]' "la mise à niveau est allée au bout sans la connexion"
verifier 'grep -A9 "Setting up essai-rtkc (2.0)" /var/log/rtkc-hub-installer.log | grep -q "fin du réglage"' "le journal continue après la coupure"
verifier '[ "$(cat /etc/essai-rtkc.conf)" = "réglage de l'"'"'exploitant" ] && [ "$(cat /etc/essai-rtkc.conf.dpkg-dist)" = "origine 2.0" ]' "le fichier modifié par l'exploitant est gardé"
verifier '[ ! -e /root/appel-install ] && [ ! -e /opt/rtkc-hub ]' "rien d'autre n'a été fait"

echo "== Relance de la même commande"
code=0; bash /partage/installer-debian.sh --sans-question --vps > /root/sortie 2>&1 || code=$?
cat /root/sortie
verifier '[ $code = 0 ] && [ "$(cat /root/appel-install)" = "$(printf "/opt/rtkc-hub\n--vps")" ]' "deploy/install.sh appelé dans /opt/rtkc-hub, avec ses options"
mkdir /root/archive; tar -xzf "/partage/site/releases/download/v$V/rtkc-hub-$V.tar.gz" -C /root/archive
verifier 'diff -r --no-dereference --exclude=.git "/root/archive/rtkc-hub-$V" /opt/rtkc-hub' "fichiers installés : ceux de l'archive signée"
verifier '[ -d /opt/rtkc-hub/.git ] && [ "$(git -C /opt/rtkc-hub rev-parse HEAD)" = "$(git -C /opt/rtkc-hub rev-parse "v$V^{commit}")" ] && [ -z "$(git -C /opt/rtkc-hub status --porcelain)" ]' "dossier git propre, sur l'étiquette v$V"
verifier '[ -d /opt/rtkc-hub ] && [ -z "$(find /opt/rtkc-hub ! -user root -print -quit)" ] && [ -z "$(find /opt/rtkc-hub ! -type l -perm /022 -print -quit)" ]' "à root, modifiable par lui seul"
code=0; bash /partage/installer-debian.sh --sans-question > /root/sortie 2>&1 || code=$?
verifier '[ $code = 1 ] && grep -q "déjà installé" /root/sortie' "encore relancé : renvoie vers update.sh"
echo "$echecs échec(s)"
[ "$echecs" = 0 ]
} </dev/null
FIN
grep -qx "0 échec(s)" "$t/essai"
