#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Installe le hub sur une machine neuve sous Debian 13 ou Ubuntu 24.04, à partir de la dernière version PUBLIÉE et signée.
#
#   sudo bash installer-debian.sh [--sans-question] [options de deploy/install.sh]
#
#   --sans-question  usage automatique : accepte la mise à niveau du système, mais s'arrête s'il
#                    faudrait retirer un paquet ou si la machine sert déjà à autre chose. Ne redémarre
#                    jamais : code 3 quand il faut redémarrer puis relancer la même commande.
#   Le reste (--vps, --sans-pare-feu…) est transmis tel quel à deploy/install.sh, décrit dans son en-tête.
#
# Dans l'ordre :
#   1. contrôles, sans rien changer : Debian 13 ou Ubuntu 24.04, arm64 ou amd64, mémoire, place, réseau, version publiée,
#      hub déjà installé, autres services de la machine ;
#   2. mise à niveau du système, après accord (les paquets qui seraient retirés sont montrés) ;
#   3. version publiée : signature et empreinte vérifiées avant d'utiliser quoi que ce soit qui en vient ;
#   4. deploy/install.sh de cette version, dans /opt/rtkc-hub (dossier git, que deploy/update.sh met à jour).
#
# Coupé en route (SSH, courant, Ctrl-C) : relancez la même commande, elle reprend où il faut.
set -euo pipefail

DEPOT=https://github.com/rtk-community/rtkc-hub
# La ligne de deploy/cle-publication.pub : jamais téléchargée avec la version qu'elle sert à vérifier.
CLE_PUBLICATION="ed25519:TLGx94ZQeCJB8BQjmCJmFZVITLA/xBTSfpEp6g6Sc8U="
DOSSIER=/opt/rtkc-hub
JOURNAL=/var/log/rtkc-hub-installer.log
REDEMARRAGE=/var/lib/rtkc-hub-installer.redemarrage # démarrage de la machine où un redémarrage a été demandé
VERROU=/run/rtkc-hub-installer.verrou
OS_RELEASE=/etc/os-release
UNITES=/etc/systemd/system
NOYAUX=/boot
MEMOIRE=/proc/meminfo
A_REDEMARRER=/run/reboot-required
ETAT_PAQUETS=/var/lib
ATTENTE_APT=900 # secondes
MEMOIRE_MO=1800 # 2 Go annoncés
PLACE_MO=10240

say()  { printf '\033[1;36m==> %s\033[0m\n' "$*"; }
warn() { printf '\033[1;33m!!  %s\033[0m\n' "$*" >&2; }
die()  { printf '\033[1;31mxx  %s\033[0m\n' "$*" >&2; exit 1; }
oui() {
  local r=
  [ "$SANS_QUESTION" = 0 ] || return 0
  read -r -p "$1 [o/N] " r || true
  [[ "$r" =~ ^[oOyY] ]]
}
# Va au bout même si la connexion SSH tombe ; tout est aussi écrit dans le journal.
au_bout() { (trap '' HUP; "$@" 2>&1 | tee -a "$JOURNAL"); }

deja_installe() {
  die "un hub est déjà installé ici ($1) : rien n'a été changé. Pour le mettre à jour : cd $1 && sudo ./deploy/update.sh"
}

controler_machine() {
  local id version mem place chemin unite
  id=$(sed -n 's/^ID=//p' "$OS_RELEASE" | tr -d '"') version=$(sed -n 's/^VERSION_ID=//p' "$OS_RELEASE" | tr -d '"')
  case "$id $version" in
    "debian 13"|"ubuntu 24.04") ;;
    *) die "ce script est fait pour Debian 13 ou Ubuntu 24.04 (ici : ${id:-?} ${version:-?})" ;;
  esac
  case "$(dpkg --print-architecture)" in
    arm64|amd64) ;;
    *) die "processeur non pris en charge : $(dpkg --print-architecture) (il faut arm64 ou amd64, système 64 bits)" ;;
  esac
  # Installation commencée par ce script et pas finie : le dossier porte la marque refs/rtkc/installation.
  if [ -e "$DOSSIER" ] || [ -L "$DOSSIER" ]; then
    [ -e "$DOSSIER/deploy/update.sh" ] || die "$DOSSIER existe déjà et n'est pas un hub : déplacez-le, puis relancez. Rien n'a été changé."
    git -C "$DOSSIER" rev-parse -q --verify refs/rtkc/installation >/dev/null 2>&1 || deja_installe "$DOSSIER"
    REPRISE=1
    say "Installation commencée dans $DOSSIER : elle reprend"
    return 0
  fi
  for unite in "$UNITES"/*-hub-host.service; do
    [ ! -f "$unite" ] || deja_installe "$(sed -n 's/^Environment=HUB_DIR=//p' "$unite")"
  done
  mem=$(awk '/^MemTotal:/ {print int($2 / 1024)}' "$MEMOIRE")
  [ "$mem" -ge "$MEMOIRE_MO" ] || die "mémoire insuffisante : $mem Mo, il faut 2 Go au moins"
  for chemin in "$(dirname "$DOSSIER")" /var/lib; do
    place=$(df -Pm "$chemin" | awk 'NR == 2 {print $4}')
    [ "$place" -ge "$PLACE_MO" ] || die "place insuffisante dans $chemin : $place Mo libres, il en faut $PLACE_MO"
  done
  controler_voisins "$@"
}

# Machine qui sert déjà à autre chose : ne rien casser sans le dire.
controler_voisins() {
  local ecoutes port ports="80 8443 2101" autres conteneurs=""
  case " $* " in *" --vps "*) ports="8080 8443 2101" ;; esac
  case " $* " in *" --nom-api="*) ports="$ports 80 443" ;; esac
  ecoutes=$(ss -Hltnp) || die "commande ss absente ou en erreur : apt-get install -y iproute2, puis relancez"
  for port in $ports; do
    ! awk '{print $4}' <<< "$ecoutes" | grep -q ":$port\$" \
      || die "le port $port, dont le hub a besoin, est déjà pris sur cette machine (sudo ss -ltnp). Rien n'a été changé."
  done
  if command -v docker >/dev/null; then
    docker compose version >/dev/null 2>&1 \
      || die "Docker est là sans « docker compose », et l'ajouter d'office pourrait remplacer votre Docker : installez Compose (paquet docker-compose de Debian, ou docker-compose-plugin du dépôt Docker), puis relancez"
    conteneurs=$(docker ps --format '    conteneur {{.Names}}' 2>/dev/null || true)
  fi
  autres=$(awk '$4 != "" && $4 !~ /^(127\.|\[::1\])/ && !/"(sshd|systemd|systemd-resolve)"/ {print "    écoute sur " $4 " " $6}' <<< "$ecoutes")
  [ -n "$autres$conteneurs" ] || return 0
  warn "cette machine sert déjà à autre chose :"
  printf '%s\n' "$conteneurs" "$autres" | grep . >&2
  case " $* " in
    *" --sans-pare-feu "*) ;;
    *) warn "le pare-feu du hub fermera ces services au réseau (l'option --sans-pare-feu ne le pose pas)"
       [ "$SANS_QUESTION" = 0 ] || die "arrêt : ajoutez --sans-pare-feu, ou relancez sans --sans-question" ;;
  esac
  oui "Installer le hub quand même ?" || die "arrêt demandé : rien n'a été changé"
}

# Lue avant de toucher au système : c'est aussi l'essai du réseau.
lire_versions() {
  command -v curl >/dev/null || die "curl manque : apt-get install -y curl ca-certificates"
  curl -fsSL --retry 2 --connect-timeout 20 -o "$TRAVAIL/versions.json" "$DEPOT/raw/main/deploy/versions-publiees.json" \
    || die "$DEPOT ne répond pas : vérifiez la connexion à internet et l'heure de la machine ($(date)). Rien n'a été changé."
  grep -q '"etiquette"' "$TRAVAIL/versions.json" \
    || die "aucune version du hub n'est encore publiée : rien à installer, rien n'a été changé. Voir $DEPOT/releases"
}

# Debian se met à jour seule, souvent juste après le démarrage (unattended-upgrades) : la laisser finir.
attendre_apt() {
  local verrous debut=$SECONDS dit=
  verrous=$(stat -c %i "$ETAT_PAQUETS"/{dpkg/lock-frontend,dpkg/lock,apt/lists/lock} 2>/dev/null) || true
  while awk 'NR == FNR {v[$1]; next} {split($6, a, ":"); if (a[3] in v) pris = 1} END {exit !pris}' <(echo "$verrous") /proc/locks; do
    [ $((SECONDS - debut)) -lt "$ATTENTE_APT" ] || die "un autre programme utilise toujours apt : relancez la même commande quand il a fini"
    [ -n "$dit" ] || say "Un autre programme utilise apt (souvent les mises à jour automatiques) : attente, $((ATTENTE_APT / 60)) min au plus"
    dit=1
    sleep 5
  done
}

mettre_a_niveau() {
  local simulation retires options=(--no-remove)
  export DEBIAN_FRONTEND=noninteractive
  say "Mises à jour du système (journal : $JOURNAL)"
  attendre_apt
  # Reste d'une installation de paquets coupée ; un fichier modifié par l'exploitant est gardé.
  au_bout dpkg --force-confdef --force-confold --configure -a \
    || die "des paquets sont à moitié installés : apt-get --fix-broken install, puis relancez"
  au_bout apt-get update -q -o APT::Update::Error-Mode=any \
    || die "liste des paquets illisible (détail ci-dessus). Si un autre programme utilise apt, relancez dans quelques minutes"
  simulation=$(apt-get -s full-upgrade) || die "mise à niveau impossible : apt-get --fix-broken install, puis relancez"
  if ! grep -q '^Inst \|^Remv ' <<< "$simulation"; then
    say "Le système est à jour"
    return 0
  fi
  retires=$(awk '/^Remv / {print "    " $2}' <<< "$simulation")
  if [ -n "$retires" ]; then
    warn "la mise à niveau RETIRERAIT ces paquets :"
    printf '%s\n' "$retires" >&2
    [ "$SANS_QUESTION" = 0 ] || die "arrêt : aucun paquet n'est retiré sans accord. Relancez sans --sans-question"
    oui "Accepter de les retirer ?" || die "arrêt demandé : aucun paquet n'a été changé"
    options=()
  fi
  if command -v docker >/dev/null && grep -Eq '^Inst (docker|containerd)' <<< "$simulation"; then
    warn "Docker en fait partie : vos conteneurs seront coupés un moment"
  fi
  oui "Paquets à mettre à jour ou à ajouter : $(grep -c '^Inst ' <<< "$simulation"). Continuer ?" || die "arrêt demandé : aucun paquet n'a été changé"
  au_bout apt-get full-upgrade -y -q "${options[@]}" -o DPkg::Lock::Timeout=300 \
    -o Dpkg::Options::=--force-confdef -o Dpkg::Options::=--force-confold \
    || die "la mise à niveau n'est pas allée au bout (détail ci-dessus et dans $JOURNAL) ; relancez la même commande"
}

# Vrai si le système le demande, ou si un noyau plus récent, de la même sorte, attend.
redemarrage_utile() {
  local actuel sorte noyau
  [ ! -e "$A_REDEMARRER" ] || return 0
  actuel=$(uname -r) sorte=${actuel#*-}
  noyau=$(for noyau in "$NOYAUX"/vmlinuz-*; do
    noyau=${noyau#"$NOYAUX"/vmlinuz-}
    [ "${noyau#*-}" != "$sorte" ] || echo "$noyau"
  done | sort -V | tail -n 1)
  [ -n "$noyau" ] && [ "$noyau" != "$actuel" ] && [ "$(printf '%s\n' "$actuel" "$noyau" | sort -V | tail -n 1)" = "$noyau" ]
}

redemarrer() {
  local demarrage
  redemarrage_utile || return 0
  demarrage=$(cat /proc/sys/kernel/random/boot_id)
  if [ -s "$REDEMARRAGE" ] && [ "$(cat "$REDEMARRAGE")" != "$demarrage" ]; then
    warn "la machine a déjà redémarré et le système le demande encore : l'installation continue sans attendre"
    return 0
  fi
  echo "$demarrage" > "$REDEMARRAGE"
  warn "un redémarrage est nécessaire avant la suite. Après lui, reconnectez-vous et relancez la même commande :"
  printf '    %s\n' "$RELANCE" >&2
  if [ "$SANS_QUESTION" = 0 ] && oui "Redémarrer maintenant ?"; then
    systemctl reboot
  fi
  exit 3
}

# La plus haute version définitive de la liste ; à défaut, la plus haute candidate. Jamais une suspendue.
choisir_version() {
  python3 -I - "$TRAVAIL/versions.json" <<'PY'
import json, re, sys
doc = json.load(open(sys.argv[1], encoding="utf-8"))
if doc["format"] != 1:
    sys.exit("format inconnu")
liste = [e for e in doc["versions"] if isinstance(e, dict)]
bonnes = []
for e in liste:
    m = re.fullmatch(r"v(\d+)\.(\d+)\.(\d+)(?:-rc\.(\d+))?", str(e.get("etiquette")), re.ASCII)
    if m and e.get("suspendue") is False and sum(x.get("etiquette") == m[0] for x in liste) == 1:
        bonnes.append((m[4] is None, *(int(n or 0) for n in m.groups()), m[0]))
if not bonnes:
    sys.exit("aucune version installable")
print(max(bonnes)[-1])
PY
}

# Même contrôle que « à la main » dans docs/publication.md, § 5 : signature de SHA256SUMS, puis empreinte.
verifier_archive() (
  cd "$1"
  { printf '\060\052\060\005\006\003\053\145\160\003\041\000'; base64 -d <<< "${CLE_PUBLICATION#ed25519:}"; } > cle.der
  sed 's/^ed25519://' SHA256SUMS.sig | base64 -d > signature.bin || return 1
  openssl pkeyutl -verify -pubin -inkey cle.der -keyform DER -rawin -in SHA256SUMS -sigfile signature.bin >/dev/null 2>&1 \
    || { warn "signature fausse"; return 1; }
  # Aucune ligne pour ce nom : sha256sum refuse aussi.
  awk -v nom="$2" '$2 == nom || $2 == "*" nom' SHA256SUMS > empreinte
  sha256sum -c --strict empreinte
)

telecharger() {
  local version nom f commit ecarts prepare="$DOSSIER.en-cours"
  au_bout apt-get install -y -q --no-install-recommends --no-remove -o DPkg::Lock::Timeout=300 \
    ca-certificates curl git openssl python3 || die "outils non installés (détail ci-dessus) ; relancez la même commande"
  version=$(choisir_version) || die "aucune version installable dans la liste publiée. Voir $DEPOT/releases"
  nom=rtkc-hub-${version#v}
  say "Version publiée $version"
  case "$version" in *-rc.*) warn "c'est une version candidate, pour essais : aucune version définitive n'est publiée" ;; esac
  for f in "$nom.tar.gz" SHA256SUMS SHA256SUMS.sig; do
    curl -fsSL --retry 3 --connect-timeout 20 -o "$TRAVAIL/$f" "$DEPOT/releases/download/$version/$f" \
      || die "$f : téléchargement impossible ; relancez la même commande"
  done
  verifier_archive "$TRAVAIL" "$nom.tar.gz" \
    || die "REFUS : $nom.tar.gz n'est pas la version signée par le projet. Rien n'en a été utilisé. Signalez-le (SECURITY.md)"
  say "Signature de publication et empreinte vérifiées"
  # Les fichiers viennent de l'archive vérifiée ; git, dont update.sh a besoin, doit les trouver identiques à l'étiquette.
  rm -rf -- "$prepare"
  git clone --no-checkout "$DEPOT" "$prepare" || die "dépôt non récupéré ; relancez la même commande"
  tar -xzf "$TRAVAIL/$nom.tar.gz" --no-same-owner --strip-components=1 -C "$prepare"
  commit=$(git -C "$prepare" rev-parse -q --verify "refs/tags/$version^{commit}") || die "REFUS : l'étiquette $version n'est pas dans le dépôt"
  git -C "$prepare" merge-base --is-ancestor "$commit" origin/main || die "REFUS : l'étiquette $version n'est pas dans la branche main"
  git -C "$prepare" update-ref --no-deref HEAD "$commit"
  git -C "$prepare" reset -q
  ecarts=$(git -C "$prepare" status --porcelain --ignored) || die "dépôt illisible ; relancez la même commande"
  [ -z "$ecarts" ] || die "REFUS : l'étiquette $version du dépôt n'est pas l'archive signée"
  git -C "$prepare" update-ref refs/rtkc/installation HEAD
  mv -T -- "$prepare" "$DOSSIER"
}

installer() {
  local code=0
  cd "$DOSSIER"
  [ ! -f .env ] || say "Mot de passe « admin » déjà créé au passage précédent ; perdu : docker compose exec backoffice hubctl reset-password admin"
  say "Installation du hub (gardez cette session ouverte ; coupée, relancez : $RELANCE)"
  bash deploy/install.sh "$@" || code=$?
  [ "$code" = 0 ] || die "deploy/install.sh s'est arrêté (code $code). Corrigez, puis relancez : $RELANCE"
  git update-ref -d refs/rtkc/installation
  rm -f -- "$REDEMARRAGE"
  say "Hub installé dans $DOSSIER ; mise à jour : cd $DOSSIER && sudo ./deploy/update.sh (dernière version publiée ; « update.sh main » : dernier code, pas encore publié)"
}

# Tout est dans une fonction, et son appel dans un bloc : un script téléchargé à moitié ne fait rien.
principal() {
  local a options=()
  SANS_QUESTION=0 REPRISE=0
  RELANCE="${SUDO_USER:+sudo }$(printf '%q ' bash "$0" "$@")"
  for a in "$@"; do
    case "$a" in
      -h|--help) sed -n '3,/^set -euo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
      --sans-question) SANS_QUESTION=1 ;;
      *) options+=("$a") ;;
    esac
  done
  [ "$(id -u)" = 0 ] || die "à lancer avec sudo, ou en root (su -)"
  if [ "$SANS_QUESTION" = 1 ]; then
    exec < /dev/null # deploy/install.sh ne pose alors aucune question non plus
  elif [ ! -t 0 ]; then
    die "pas de terminal pour répondre aux questions : ajoutez --sans-question"
  fi
  umask 022
  exec 8<> "$VERROU"
  flock -n 8 || die "ce script tourne déjà, ou finit la mise à niveau d'une connexion coupée (suivre : tail -f $JOURNAL). Relancez quand il a fini"
  TRAVAIL=$(mktemp -d)
  trap 'rm -rf -- "$TRAVAIL"' EXIT
  controler_machine "${options[@]}"
  [ "$REPRISE" = 1 ] || lire_versions
  mettre_a_niveau
  redemarrer
  [ "$REPRISE" = 1 ] || telecharger
  installer "${options[@]}"
}
{ principal "$@"; exit; }
