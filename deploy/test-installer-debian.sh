#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai de deploy/installer-debian.sh sans root, sans réseau et sans toucher à la machine.
#
# Le script joué est une copie : ses chemins et l'adresse du dépôt mènent à un dossier jetable, sa clé
# publique est une clé jetable. Vrais : git, openssl, curl (file://), tar, python3, et les outils du
# dépôt qui fabriquent et signent l'archive. Doublures : apt-get, dpkg, df, ss, docker, uname, id, systemctl.
# Le PATH ne contient que ces outils : rien d'autre de la machine ne peut être appelé.
# Le passage dans une vraie Debian 13 est dans deploy/test-installer-debian13.sh.
# shellcheck disable=SC2016,SC2034 # conditions données à verifier (eval) et doublures
set -euo pipefail
racine=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d)
trap 'rm -rf -- "${t:?}"' EXIT
# Pas d'entretien de git en arrière-plan : il écrirait encore pendant le ménage final.
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=maintenance.auto GIT_CONFIG_VALUE_0=false
n=0 echecs=0
verifier() {
  n=$((n + 1))
  if eval "$1"; then echo "ok    $2"; else echecs=$((echecs + 1)); echo "ÉCHEC $2"; sed 's/^/      | /' "$t/sortie"; fi
}
dit() { grep -qF -- "$1" "$t/sortie"; }
intact() { ! grep -Eq '^(apt-get (update|install|full-upgrade)|dpkg .*--configure|systemctl)' "$t/appels" && [ ! -e "$m/opt/rtkc-hub" ] && [ ! -e "$t/install" ]; }

# --- outils ---
mkdir "$t/bin"
for o in bash sh awk base64 basename cat chmod cp curl cut date dirname env flock git grep gzip head ls mkdir mktemp mv openssl seq \
  python3 rm script sed sha256sum sleep sort stat tail tar tee touch tr wc; do
  ln -s "$(type -P "$o")" "$t/bin/$o"
done
doublure() { { echo '#!/bin/sh'; cat; } > "$t/bin/$1"; chmod +x "$t/bin/$1"; }
doublure apt-get <<'FIN'
echo "apt-get $*" >> "$T/appels"
case " $* " in
  *" -s "*) cat "$T/m/simulation" ;;
  *" update "*) [ ! -e "$T/m/apt-hors-ligne" ] ;;
  *" full-upgrade "*) [ ! -e "$T/m/apt-echec" ] || exit 100; : > "$T/m/simulation" ;;
esac
FIN
doublure dpkg <<'FIN'
echo "dpkg $*" >> "$T/appels"
if [ "$1" = --print-architecture ]; then cat "$T/m/arch"; fi
FIN
doublure docker <<'FIN'
case "$1" in
  compose) [ ! -e "$T/m/sans-compose" ] ;;
  ps) cat "$T/m/conteneurs" ;;
esac
FIN
doublure df <<'FIN'
echo "Filesystem 1048576-blocks Used Available Capacity Mounted"
echo "/dev/x 9 9 $(cat "$T/m/place") 9% /"
FIN
echo 'cat "$T/m/ecoutes"' | doublure ss
echo 'cat "$T/m/noyau"' | doublure uname
echo 'echo 0' | doublure id
echo 'echo "systemctl $*" >> "$T/appels"' | doublure systemctl
export T="$t" GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1 GIT_AUTHOR_NAME=essai GIT_AUTHOR_EMAIL=essai@example.invalid \
  GIT_COMMITTER_NAME=essai GIT_COMMITTER_EMAIL=essai@example.invalid

# --- dépôt et versions publiées d'essai ---
mkdir -p "$t/source/deploy" "$t/source/tools" "$t/cles"
cp "$racine/tools/archive_publication.sh" "$t/source/tools/"
# Le passage d’attente lit .env avec le code de la veille.
mkdir "$t/source/deploy/host"
cp "$racine/deploy/host/veille-hub.py" "$t/source/deploy/host/"
cat > "$t/source/deploy/install.sh" <<'FIN'
#!/bin/sh
# Témoin : ce que deploy/install.sh reçoit.
if [ -t 0 ]; then e=terminal; else e=rien; fi
{ pwd; echo "entrée=$e"; for a in "$@"; do echo "option=$a"; done; } > "$T/install"
if [ -e "$T/m/reponses" ]; then
  set -euo pipefail
  if [ ! -f .env ]; then
    printf 'ADMIN_PASSWORD=temoin\nHUB_HTTP_PORT=9080\n' > .env
    if [ -e "$T/m/adresse" ]; then cat "$T/m/adresse" >> .env; fi
  fi
  curl() {
    [[ $* == *"http://$(cat "$T/m/sonde" 2>/dev/null || echo 127.0.0.1:9080)/health" ]] || exit 33
    echo sonde >> "$T/sondes"
    case "$(cat "$T/m/reponses")" in
      muet) return 7 ;;
      renvoi) printf '{"db":true}\n302' ;;
      base) printf '{"db":false}\n200' ;;
      page) printf '<html></html>\n200' ;;
      tardif) [ "$(wc -l < "$T/sondes")" = 60 ] || return 7; printf '{"db":true}\n200' ;;
    esac
  }
  sleep() { :; }
  say() { echo "$*"; }
  warn() { echo "$*" >&2; }
  die() { warn "$*"; exit 1; }
  . "$T/attente"
  exit 0
fi
echo secret > .env
[ ! -e "$T/m/install-echec" ]
FIN
# Le véritable contrôle de disponibilité, inséré dans la chaîne signée de l'essai.
sed -n '/^envget() /p; /^envset() /p; /^say "Attente du back-office"/,/^# --- 5 bis\./p; /^# Bilan de disponibilité/,/^# --- 6\./p' \
  "$racine/deploy/install.sh" > "$t/attente"
grep -q '^# --- 5 bis' "$t/attente"
printf '.env\n' > "$t/source/.gitignore"
touch "$t/source/deploy/update.sh"
chmod +x "$t/source/deploy/install.sh"
g() { git -C "$t/source" -c commit.gpgsign=false "$@"; }
g init -q -b main
g add deploy tools .gitignore
g commit -qm "essai"
for cle in bonne autre; do (umask 077; openssl genpkey -algorithm ed25519 -out "$t/cles/$cle.pem" 2>/dev/null); done
signature() { python3 -I "$racine/tools/signature_publication.py" "$@"; }
site="$t/site"
signer() { # clé, dossier
  signature signer --cle-privee "$t/cles/$1.pem" --fichier "$2/SHA256SUMS" --sortie "$t/nouvelle.sig" >/dev/null
  mv -f "$t/nouvelle.sig" "$2/SHA256SUMS.sig"
}
publier() { # version
  local d="$site/releases/download/v$1"
  g tag "v$1"
  mkdir -p "$d"
  (cd "$t/source" && tools/archive_publication.sh "$1" "$d" > "$d/SHA256SUMS")
  signer bonne "$d"
}
liste() { # étiquette:suspendue…
  local e s=""
  for e in "$@"; do s="$s${s:+,}{\"etiquette\":\"${e%:*}\",\"suspendue\":${e##*:}}"; done
  printf '{"format": 1, "versions": [%s]}\n' "$s" > "$site/raw/main/deploy/versions-publiees.json"
}
git init -q --bare -b main "$site"
git -C "$site" config receive.autogc false # le dépôt qui reçoit ne lit pas GIT_CONFIG_*
mkdir -p "$site/raw/main/deploy"
publier 1.0.0-rc.9
echo suite > "$t/source/suite"; g add suite; g commit -qm "suite"
publier 1.0.0-rc.10
pousser() { g push -q --force "$site" main 'refs/tags/*:refs/tags/*'; }
pousser

# --- copie du script : chemins, dépôt et clé jetables ---
m="$t/m" # la machine simulée
copie="$t/installer-debian.sh"
cp "$racine/deploy/installer-debian.sh" "$copie"
regler() {
  grep -q "^$1=" "$copie" || { echo "ÉCHEC : ligne $1= absente du script"; exit 1; }
  sed -i "s#^$1=[^ ]*#$1=$2#" "$copie"
}
regler DEPOT "file://$site"
regler CLE_PUBLICATION "$(signature cle-publique --cle-privee "$t/cles/bonne.pem")"
regler DOSSIER "$m/opt/rtkc-hub"
regler JOURNAL "$m/journal"
regler REDEMARRAGE "$m/redemarrage"
regler VERROU "$t/verrou"
regler OS_RELEASE "$m/os-release"
regler UNITES "$m/unites"
regler NOYAUX "$m/boot"
regler MEMOIRE "$m/meminfo"
regler A_REDEMARRER "$m/reboot-required"
regler ETAT_PAQUETS "$m/lib"

neuve() { # machine neuve, conforme et à jour
  rm -rf -- "${t:?}/m" "${t:?}/install"
  mkdir -p "$m/opt" "$m/unites" "$m/boot" "$m/lib/dpkg" "$m/lib/apt/lists"
  touch "$m/lib/dpkg/lock-frontend" "$m/lib/dpkg/lock" "$m/lib/apt/lists/lock"
  printf 'ID=debian\nVERSION_ID="13"\n' > "$m/os-release"
  echo 'MemTotal: 3900000 kB' > "$m/meminfo"
  echo arm64 > "$m/arch"; echo 50000 > "$m/place"; echo 6.12.48+deb13-arm64 > "$m/noyau"
  echo 'LISTEN 0 128 0.0.0.0:22 0.0.0.0:* users:(("sshd",pid=1,fd=3))' > "$m/ecoutes"
  : > "$m/conteneurs"; : > "$m/simulation"
  liste v1.0.0-rc.9:false v1.0.0-rc.10:false
}
jouer() { # sans terminal ; résultat dans $code et $t/sortie
  : > "$t/appels"; code=0
  env -u SUDO_USER PATH="$t/bin" bash "$copie" "$@" > "$t/sortie" 2>&1 < /dev/null || code=$?
}
repondre() { # réponses (une lettre par question), options… : avec un vrai terminal
  local r=$1 i; shift
  : > "$t/appels"; code=0
  { for ((i = 0; i < ${#r}; i++)); do sleep 1; echo "${r:i:1}"; done; sleep 2; } \
    | PATH="$t/bin" SHELL="$t/bin/bash" script -qec "bash $copie $*" /dev/null > "$t/sortie" 2>&1 || code=$?
}

echo "== Copie essayée"
: > "$t/sortie"
verifier 'grep -qxF "CLE_PUBLICATION=\"$(cat "$racine/deploy/cle-publication.pub")\"" "$racine/deploy/installer-debian.sh"' \
  "le vrai script porte la clé de deploy/cle-publication.pub"
verifier '! grep -E "^[A-Z_]+=/" "$copie" | grep -v "=$t/"' "la copie ne garde aucun chemin de la machine"

echo "== Refus avant tout changement"
neuve; sed -i 's/13/12/' "$m/os-release"; jouer --sans-question
verifier '[ $code = 1 ] && dit "fait pour Debian 13" && intact' "Debian 12"
neuve; echo armhf > "$m/arch"; jouer --sans-question
verifier '[ $code = 1 ] && dit "armhf" && intact' "architecture 32 bits"
neuve; echo 900 > "$m/place"; jouer --sans-question
verifier '[ $code = 1 ] && dit "place insuffisante" && intact' "disque presque plein"
neuve; echo 'MemTotal: 950000 kB' > "$m/meminfo"; jouer --sans-question
verifier '[ $code = 1 ] && dit "mémoire insuffisante" && intact' "mémoire trop petite"
neuve; mv "$site/raw" "$t/raw-coupe"; jouer --sans-question; mv "$t/raw-coupe" "$site/raw"
verifier '[ $code = 1 ] && dit "ne répond pas" && intact' "hors ligne"
neuve; liste; jouer --sans-question
verifier '[ $code = 1 ] && dit "encore publiée" && intact' "aucune version publiée : pas de repli sur main"
neuve; mkdir "$m/opt/rtkc-hub"; jouer --sans-question
verifier '[ $code = 1 ] && dit "pas un hub" && ! dit "update.sh" && ! grep -q "^apt-get" "$t/appels" && [ ! -e "$t/install" ]' "dossier d'installation déjà pris par autre chose"
mkdir "$m/opt/rtkc-hub/deploy"; touch "$m/opt/rtkc-hub/deploy/update.sh"; jouer --sans-question
verifier '[ $code = 1 ] && dit "déjà installé" && dit "update.sh" && ! grep -q "^apt-get" "$t/appels" && [ ! -e "$t/install" ]' "hub déjà là"
neuve; echo 'Environment=HUB_DIR=/home/a/rtkc-hub' > "$m/unites/rtkc-hub-host.service"; jouer --sans-question
verifier '[ $code = 1 ] && dit "cd /home/a/rtkc-hub" && intact' "hub déjà installé dans un autre dossier"
neuve; jouer
verifier '[ $code = 1 ] && dit "pas de terminal" && intact' "ni terminal ni --sans-question"
neuve; exec 7<> "$t/verrou"; flock 7; jouer --sans-question; exec 7>&-
verifier '[ $code = 1 ] && dit "tourne déjà" && intact' "deux lancements à la fois"
neuve; cp "$copie" "$t/entier.sh"; head -c 9000 "$t/entier.sh" > "$copie"; jouer --sans-question; mv "$t/entier.sh" "$copie"
verifier '[ $code != 0 ] && intact && [ ! -s "$t/appels" ]' "script téléchargé à moitié : ne fait rien"
neuve; cp "$copie" "$t/entier.sh"; taille=$(wc -c < "$copie") agi=0
for ((i = taille - 40; i < taille - 1; i++)); do # la dernière ligne, coupée à chaque octet
  head -c "$i" "$t/entier.sh" > "$copie"; jouer --sans-question
  if [ -s "$t/appels" ] || dit "==>" || dit "xx  "; then agi=$((agi + 1)); fi
done
mv "$t/entier.sh" "$copie"
verifier '[ $agi = 0 ] && intact' "dernière ligne coupée, à chaque octet : ne fait rien"

echo "== Machine qui sert déjà"
neuve; : > "$m/ecoutes"; jouer --sans-question
verifier '[ $code = 0 ] && ! dit "sert déjà"' "aucun service en écoute : rien à signaler"
neuve; echo 'LISTEN 0 9 *:80 *:* users:(("nginx",pid=7,fd=3))' >> "$m/ecoutes"; jouer --sans-question
verifier '[ $code = 1 ] && dit "le port 80" && intact' "port du hub déjà pris"
neuve; echo 'LISTEN 0 9 0.0.0.0:5432 0.0.0.0:* users:(("postgres",pid=7,fd=3))' >> "$m/ecoutes"; jouer --sans-question
verifier '[ $code = 1 ] && dit "postgres" && dit "--sans-pare-feu" && intact' "autre service : le pare-feu n'est pas posé d'office"
jouer --sans-question --sans-pare-feu
verifier '[ $code = 0 ] && grep -qx "option=--sans-pare-feu" "$t/install"' "autre service, --sans-pare-feu : installé, option transmise"
neuve; echo '    conteneur site' > "$m/conteneurs"; repondre n
verifier '[ $code = 1 ] && dit "conteneur site" && dit "arrêt demandé" && intact' "conteneurs présents, réponse non"
neuve; touch "$m/sans-compose"; jouer --sans-question
verifier '[ $code = 1 ] && dit "sans « docker compose »" && intact' "Docker sans Compose : jamais remplacé"

echo "== Mise à niveau du système"
neuve; printf 'Inst bash (2 x)\nRemv exim4 [1]\n' > "$m/simulation"; jouer --sans-question
verifier '[ $code = 1 ] && dit "exim4" && ! grep -q "^apt-get full-upgrade" "$t/appels" && [ ! -e "$t/install" ]' "retrait de paquet, sans question : refusé"
repondre no # le second « o » ne sert que si le refus n'arrête pas le script
verifier '[ $code = 1 ] && dit "exim4" && ! grep -q "^apt-get full-upgrade" "$t/appels"' "retrait de paquet, réponse non"
repondre oo
verifier '[ $code = 0 ] && grep "^apt-get full-upgrade" "$t/appels" | grep -qv -- --no-remove && grep -qx "entrée=terminal" "$t/install"' "retrait accepté ; install.sh garde le terminal"
neuve; echo 'Inst bash (2 x)' > "$m/simulation"; jouer --sans-question
verifier '[ $code = 0 ] && grep "^apt-get full-upgrade" "$t/appels" | grep -- --no-remove | grep -q -- --force-confold && grep -qx "entrée=rien" "$t/install"' \
  "sans retrait : --no-remove, fichiers modifiés gardés, aucune question"
neuve; touch "$m/apt-hors-ligne"; jouer --sans-question
verifier '[ $code = 1 ] && dit "liste des paquets illisible" && [ ! -e "$t/install" ]' "dépôts Debian injoignables"
neuve; echo 'Inst bash (2 x)' > "$m/simulation"; touch "$m/apt-echec"; jouer --sans-question
verifier '[ $code = 1 ] && dit "pas allée au bout" && [ ! -e "$t/install" ]' "mise à niveau en échec : arrêt"
rm "$m/apt-echec"; jouer --sans-question
verifier '[ $code = 0 ] && [ -e "$t/install" ] && sed -n 2p "$t/appels" | grep -q "^dpkg .*--configure -a"' "relance : paquets à moitié installés finis d'abord, puis installation"

tenir() { # secondes, verrou : comme apt, par fcntl
  python3 -I -c 'import fcntl, sys, time; f = open(sys.argv[2], "a"); fcntl.lockf(f, fcntl.LOCK_EX); print(flush=True); time.sleep(float(sys.argv[1]))' "$@"
}
for v in dpkg/lock-frontend apt/lists/lock; do
  neuve; exec 6< <(tenir 7 "$m/lib/$v"); read -r <&6; jouer --sans-question
  verifier '[ $code = 0 ] && dit "autre programme utilise apt" && [ -e "$t/install" ]' "apt pris par les mises à jour automatiques ($v) : attendu, puis installé"
done
neuve; cp "$copie" "$t/entier.sh"; regler ATTENTE_APT 1; exec 6< <(tenir 9 "$m/lib/dpkg/lock-frontend"); read -r <&6
jouer --sans-question; mv "$t/entier.sh" "$copie"; exec 6<&-
verifier '[ $code = 1 ] && dit "utilise toujours apt" && intact' "apt pris trop longtemps : arrêt sans rien changer"

echo "== Redémarrage"
neuve; touch "$m/boot/vmlinuz-6.12.48+deb13-arm64" "$m/boot/vmlinuz-6.12.101+deb13-arm64"; jouer --sans-question --vps
verifier '[ $code = 3 ] && dit "relancez la même commande" && dit "--sans-question --vps" && ! grep -q systemctl "$t/appels" && [ ! -e "$t/install" ]' "noyau plus récent : code 3, pas de redémarrage d'office"
jouer --sans-question
verifier '[ $code = 3 ]' "relancé sans avoir redémarré : le redit"
echo 6.12.101+deb13-arm64 > "$m/noyau"; echo avant > "$m/redemarrage"; jouer --sans-question
verifier '[ $code = 0 ] && [ -e "$t/install" ] && [ ! -e "$m/redemarrage" ]' "relancé après le redémarrage : l'installation se fait"
neuve; touch "$m/boot/vmlinuz-6.12.101+deb13-arm64"; echo avant > "$m/redemarrage"; jouer --sans-question
verifier '[ $code = 0 ] && dit "déjà redémarré"' "noyau jamais pris après redémarrage : pas de boucle"
neuve; echo 6.12.47+rpt-rpi-2712 > "$m/noyau"; touch "$m/boot/vmlinuz-6.12.47+rpt-rpi-2712" "$m/boot/vmlinuz-6.12.99+rpt-rpi-v8"; jouer --sans-question
verifier '[ $code = 0 ]' "Raspberry Pi : le noyau d'une autre sorte ne demande rien"
neuve; touch "$m/reboot-required"; repondre o
verifier '[ $code = 3 ] && grep -qx "systemctl reboot" "$t/appels" && [ ! -e "$t/install" ]' "redémarrage demandé par le système, accepté"

echo "== Version publiée"
d="$m/opt/rtkc-hub"
neuve; jouer --sans-question --vps --nom-api=a.example
verifier '[ $code = 0 ] && [ "$(cat "$t/install")" = "$(printf "%s\nentrée=rien\noption=--vps\noption=--nom-api=a.example" "$d")" ]' "installée ; options transmises telles quelles"
verifier '[ "$(git -C "$d" rev-parse HEAD)" = "$(g rev-parse "v1.0.0-rc.10^{commit}")" ] && dit "version candidate"' "rc.10 choisie avant rc.9, et dite candidate"
verifier 'dit "sudo ./deploy/update.sh (dernière version publiée"' "message de fin : la mise à jour prend la dernière version publiée"
verifier '[ -d "$d/.git" ] && ! git -C "$d" symbolic-ref -q HEAD && [ -z "$(git -C "$d" status --porcelain)" ] && [ "$(git -C "$d" remote get-url origin)" = "file://$site" ]' "dossier git propre, posé sur l'étiquette, relié au dépôt"
# shellcheck source=deploy/git-depot.sh
. "$racine/deploy/git-depot.sh"
verifier 'depot_recuperer "$d" && [ "$(depot_branche "$d")" = main ] && git -C "$d" rev-parse -q --verify refs/rtkc/etiquettes/v1.0.0-rc.10 >/dev/null' "les commandes git de update.sh y fonctionnent"
verifier '[ -d "$d/.git" ] && ! git -C "$d" rev-parse -q --verify refs/rtkc/installation && [ ! -e "$d.en-cours" ]' "plus de marque d'installation en cours"
jouer --sans-question
verifier '[ $code = 1 ] && dit "déjà installé"' "relancé ensuite : renvoie vers update.sh"
neuve; liste v1.0.0-rc.9:false v1.0.0-rc.10:true; jouer --sans-question
verifier '[ $code = 0 ] && [ "$(git -C "$d" rev-parse HEAD)" = "$(g rev-parse "v1.0.0-rc.9^{commit}")" ]' "version suspendue écartée"
neuve; liste v1.0.0-rc.10:true; jouer --sans-question
verifier '[ $code = 1 ] && dit "aucune version installable" && [ ! -e "$d" ]' "toutes suspendues : arrêt"

echo "== Disponibilité et reprise"
neuve; printf 'ID=ubuntu\nVERSION_ID="24.04"\n' > "$m/os-release"; jouer --sans-question
verifier '[ $code = 0 ] && [ -f "$t/install" ] && dit "Hub installé"' "Ubuntu 24.04 accepte la version signée"
neuve; printf 'ID=ubuntu\nVERSION_ID="22.04"\n' > "$m/os-release"; jouer --sans-question
verifier '[ $code = 1 ] && dit "Ubuntu 24.04" && intact' "Ubuntu 22.04 refusé avant tout changement"
for cas in muet renvoi base page; do
  neuve; echo "$cas" > "$m/reponses"; : > "$t/sondes"; jouer --sans-question
  verifier '[ $code = 1 ] && ! dit "Hub installé" && dit "/health" && dit "compose logs" && ! dit "temoin" &&
            [ "$(wc -l < "$t/sondes")" = 60 ] && grep -qx "ADMIN_PASSWORD=temoin" "$d/.env" &&
            git -C "$d" rev-parse -q --verify refs/rtkc/installation >/dev/null' \
    "back-office $cas : échec expliqué, marque et mot de passe conservés"
  echo tardif > "$m/reponses"; : > "$t/sondes"; jouer --sans-question
  verifier '[ $code = 0 ] && dit "elle reprend" && dit "Hub installé" && [ "$(wc -l < "$t/sondes")" = 60 ] &&
            grep -qx "ADMIN_PASSWORD=" "$d/.env" && ! git -C "$d" rev-parse -q --verify refs/rtkc/installation' \
    "après $cas : reprise, succès à la dernière sonde, marque et mot de passe retirés"
done

# L'adresse sondée est celle que Docker publie : HUB_HTTP_BIND passe avant HUB_HTTP_PORT.
for cas in 127.0.0.1:8080=127.0.0.1:8080 0.0.0.0:8088=127.0.0.1:8088 192.0.2.8:80=192.0.2.8:80 \
    '"127.0.0.1:8081"=127.0.0.1:8081' '127.0.0.1:8082 # mon port=127.0.0.1:8082' '[::1]:8083=[::1]:8083'; do
  neuve; echo tardif > "$m/reponses"; : > "$t/sondes"
  echo "HUB_HTTP_BIND=${cas%=*}" > "$m/adresse"; echo "${cas#*=}" > "$m/sonde"; jouer --sans-question
  verifier '[ $code = 0 ] && dit "Hub installé"' "administration publiée sur ${cas%=*} : sondée sur ${cas#*=}"
done

echo "== Reprise"
neuve; touch "$m/install-echec"; jouer --sans-question
verifier '[ $code = 1 ] && dit "est arrêté" && [ -e "$d" ]' "install.sh en échec : dit de relancer"
rm "$t/install" "$m/install-echec"; mv "$site/releases" "$t/releases-coupe"; echo 900 > "$m/place"; jouer --sans-question
mv "$t/releases-coupe" "$site/releases"
verifier '[ $code = 0 ] && [ -e "$t/install" ] && dit "elle reprend" && dit "reset-password admin"' "relance : reprend install.sh sans rien retélécharger"
neuve; mkdir -p "$d.en-cours/reste"; jouer --sans-question
verifier '[ $code = 0 ] && [ ! -e "$d.en-cours" ] && [ ! -e "$d/reste" ]' "reste d'un téléchargement coupé : effacé"

# Le passage de deploy/install.sh qui crée .env, seul : coupé à la question du mot de passe, puis relancé.
{ echo 'set -euo pipefail; say() { :; }; SUDO_USER_NAME='; echo 'if [ "${1:-}" = coupe ]; then read() { exit 129; }; fi'
  sed -n '/^# --- 4\. Secrets/,/^mkdir -p backups/p' "$racine/deploy/install.sh" | sed '$d'; } > "$t/secrets.sh"
mkdir "$t/secrets"; cp "$racine/.env.example" "$t/secrets/"
(cd "$t/secrets" && PATH="$t/bin" SHELL="$t/bin/bash" script -qec "bash $t/secrets.sh coupe" /dev/null) > "$t/sortie" 2>&1 < /dev/null && code=0 || code=$?
verifier '[ $code = 129 ] && [ ! -e "$t/secrets/.env" ]' "install.sh coupé à la question du mot de passe : pas de .env sans secrets"
(cd "$t/secrets" && PATH="$t/bin" bash "$t/secrets.sh") > "$t/sortie" 2>&1 < /dev/null && code=0 || code=$?
verifier '[ $code = 0 ] && [ "$(grep -cE "^(DB_PASSWORD|MAPI_PASSWORD|NTRIP_SERVICE_PASSWORD|JWT_SECRET|ADMIN_PASSWORD|HOST_AGENT_TOKEN)=[A-Za-z0-9]{20,}\$" "$t/secrets/.env")" = 6 ] && [ "$(stat -c %a "$t/secrets/.env")" = 600 ] && [ ! -e "$t/secrets/.env.neuf" ]' "relancé : .env complet, lisible par son seul propriétaire"

echo "== Archive refusée"
f="$site/releases/download/v1.0.0-rc.10" a=rtkc-hub-1.0.0-rc.10.tar.gz
cp -r "$f" "$t/bon"
refusee() {
  neuve; jouer --sans-question
  verifier '[ $code = 1 ] && dit "REFUS" && [ ! -e "$d" ] && [ ! -e "$t/install" ]' "$1"
  cp "$t/bon/"* "$f/"
}
signer autre "$f"; refusee "signée par une autre clé"
: > "$f/SHA256SUMS.sig"; refusee "signature vide"
printf x >> "$f/$a"; refusee "archive abîmée"
printf x >> "$f/$a"; (cd "$f" && sha256sum "$a" > SHA256SUMS); refusee "archive et empreinte remplacées, ancienne signature"
sed -i 's/ rtkc-hub/ autre/' "$f/SHA256SUMS"; signer bonne "$f"; refusee "archive absente de la liste signée"
cp "$site/releases/download/v1.0.0-rc.9/"* "$f/"; cp "$f/rtkc-hub-1.0.0-rc.9.tar.gz" "$f/$a"
refusee "ancienne version bien signée, servie sous le nouveau nom"
g checkout -q -b cote; echo cote > "$t/source/cote"; g add cote; g commit -qm "côté"; publier 1.0.0-rc.11; g checkout -q main; pousser
neuve; liste v1.0.0-rc.11:false; jouer --sans-question
verifier '[ $code = 1 ] && dit "pas dans la branche main" && [ ! -e "$d" ] && [ ! -e "$t/install" ]' "étiquette hors de main"
echo autre > "$t/source/autre"; g add autre; g commit -qm "autre"; g tag -f v1.0.0-rc.10 >/dev/null; pousser
refusee "étiquette déplacée : le dépôt n'est plus l'archive signée"

echo
echo "$n contrôles, $echecs échec(s)"
[ "$echecs" = 0 ]
