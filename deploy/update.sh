#!/usr/bin/env bash
# Mise à jour du Hub de RTK Community : récupère la dernière version, reconstruit et redémarre.
# Les données (base, configuration générée du caster, sauvegardes) sont conservées.
#
#   deploy/update.sh                      une version publiée est installée : la dernière version publiée ;
#                                         sinon : dernier code de la branche suivie, publié ou non
#   deploy/update.sh BRANCHE              dernier code de cette branche (main…), publié ou non
#                                         (rien à récupérer : « déjà à jour », ni construction ni coupure)
#   deploy/update.sh --reconstruire [...] construit et redémarre même sans nouveau code
#   deploy/update.sh --version vX.Y.Z     exactement cette version publiée (deploy/versions-publiees.json) ;
#                                         refusée si elle est suspendue ; jamais de retour en arrière
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
# Maintenance déclarée au banc d'endurance (deploy/maintenance.sh) : l'arrêt des services pendant
# la mise à jour n'est pas un défaut logiciel.
. deploy/maintenance.sh
# Git sous l'identité de celui qui a cloné le dépôt, lancement par le minuteur de l'hôte compris.
. deploy/git-depot.sh
# Terminal fermé pendant la mise à jour : elle va au bout.
trap '' HUP
RECONSTRUIRE=
if [ "${1:-}" = --reconstruire ]; then RECONSTRUIRE=1; shift; fi
VERSION='' EN_PLACE='' SANS_OPTION=''
[ $# -ne 0 ] || SANS_OPTION=1
if [ "${1:-}" = --version ]; then
  VERSION=${2:-}
  if ! [[ "$VERSION" =~ ^v(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}(-rc\.[1-9][0-9]{0,4})?$ ]] || [ $# -ne 2 ]; then
    echo "Mise à jour refusée : version attendue sous la forme vX.Y.Z ou vX.Y.Z-rc.N. Rien n'a été changé." >&2
    exit 2
  fi
  BRANCH=
else
  BRANCH="${1:-HEAD}"
  # « HEAD » : aussi ce que transmet un update.sh d'avant, relancé sur un dépôt détaché.
  [ "$BRANCH" != HEAD ] || BRANCH=$(depot_branche .)
fi
# Commit d'avant, gardé tant que la mise à jour n'est pas allée au bout : après une construction ratée,
# le code récupéré est nouveau mais l'ancien hub tourne toujours, et Vigie ne doit pas le dire à jour.
# Référence git (et pas un fichier de backups/, où un conteneur peut écrire) ; une valeur déjà là reste.
MAJ_AVANT=refs/rtkc/maj-avant
maj_commencee() {
  git_depot . rev-parse --verify -q "$MAJ_AVANT" >/dev/null || git_depot . update-ref "$MAJ_AVANT" "$1"
}
# Commit construit et mis en service par la dernière mise à jour allée au bout. Un « git pull » fait à
# la main change le code, pas cette référence : la mise à jour suivante construit bien.
MAJ_FAITE=refs/rtkc/maj-faite
maj_finie() { git_depot . update-ref "$MAJ_FAITE" HEAD; git_depot . update-ref -d "$MAJ_AVANT"; }
en_service() { [ "$(git_depot . rev-parse -q --verify "$MAJ_FAITE")" = "$(git_depot . rev-parse HEAD)" ]; }
# Le code en place est celui d'avant (échec avant de le changer, ou code remis à la main) : rien d'inachevé.
maj_annulee() {
  [ "$(git_depot . rev-parse -q --verify "$MAJ_AVANT")" != "$(git_depot . rev-parse HEAD)" ] || git_depot . update-ref -d "$MAJ_AVANT"
}
# Pendant que git met en place les nouveaux fichiers, la cible est notée ici. Une coupure à ce moment laisse
# des fichiers à moitié remplacés, que git refuserait ensuite d'écraser, à chaque reprise.
MAJ_CIBLE=refs/rtkc/maj-cible
# Aucun fichier suivi n'est modifié, et rien n'occupe la place de ceux que la version $1 ajoute.
place_nette() {
  local f
  [ -z "$(git_depot . status --porcelain --untracked-files=no 2>&1)" ] || return 1
  git_depot . diff -z --name-only --no-renames --diff-filter=A HEAD "$1" |
    while IFS= read -r -d '' f; do [ ! -e "$f" ] && [ ! -L "$f" ] || exit 1; done
}
avancer() {
  local code=0
  # Notée seulement si tout est en l'état : ce qui différera après une coupure viendra d'elle.
  if place_nette "$1"; then git_depot . update-ref "$MAJ_CIBLE" "$1"; fi
  git_depot . merge --ff-only "$1" || code=$?
  sync -f . # fichiers écrits pour de bon avant d'oublier la cible
  if [ "$code" = 0 ] || place_nette "$1"; then git_depot . update-ref -d "$MAJ_CIBLE"; fi
  return "$code"
}
# Coupure pendant avancer : seuls les fichiers que la nouvelle version change sont remis comme avant.
remettre_fichiers() {
  local cible depuis=HEAD
  cible=$(git_depot . rev-parse -q --verify "$MAJ_CIBLE") || return 0
  echo "==> Mise à jour coupée pendant la mise en place des fichiers : ils sont remis en état"
  # Coupée juste après : le code est déjà la cible, seuls ses fichiers sont à revérifier.
  [ "$(git_depot . rev-parse HEAD)" != "$cible" ] || depuis=$MAJ_AVANT
  git_depot . reset -q
  git_depot . diff -z --name-only --no-renames --diff-filter=A HEAD "$cible" | xargs -0 -r rm -f --
  git_depot . diff -z --name-only --no-renames "$depuis" "$cible" | git_depot . checkout-index -q -f -u -z --stdin || true
  sync -f .
  git_depot . update-ref -d "$MAJ_CIBLE"
}
# Système de la machine : seulement signalé, jamais mis à jour ici (Docker mis à jour coupe le hub). Compte
# d'après la dernière lecture des dépôts, que l'agent de l'hôte refait.
systeme_en_attente() {
  local n
  n=$(apt-get -s -o Debug::NoLocking=true full-upgrade 2>/dev/null | grep -c '^Inst ') || true
  if [ "${n:-0}" -gt 0 ]; then
    echo "Système : $n mise(s) à jour en attente, non installée(s). Quand une courte coupure du hub est possible : sudo apt update && sudo apt full-upgrade"
  fi
  if [ -e "${RTKC_REDEMARRAGE:-/run/reboot-required}" ]; then
    echo "Système : un redémarrage de la machine est nécessaire (sudo reboot, une fois cette commande finie)."
  fi
}
verify_storage_overrides() {
  local effective active override
  effective=$(docker compose config --environment)
  active=$(docker compose ps -aq | xargs -r docker inspect --format '{{index .Config.Labels "com.docker.compose.project.config_files"}}')
  for override in docker-compose.postgres-storage.yml docker-compose.storage-controller.yml; do
    if grep -Fq "$override" <<< "$active" || {
      if [[ "$override" == *postgres* ]]; then
        [[ -e .postgres-copy-selected || -L .postgres-copy-selected ]] || grep -Eq '^RTKC_PG_SELECTION_DIR=.+$' <<< "$effective"
      else
        grep -Eq '^RTKC_STORAGE_LEASE_DIR=.+$' <<< "$effective"
      fi
    }; then
      if ! grep '^COMPOSE_FILE=' <<< "$effective" | cut -d= -f2- | tr ':' '\n' | grep -Eq "(^|/)${override//./\\.}$"; then
        echo "Mise à jour refusée : $override manque dans COMPOSE_FILE." >&2
        return 1
      fi
    fi
  done
}
verify_storage_overrides
mkdir -p backups
# Une seule mise à jour à la fois : le bouton du back-office (minuteur hôte, root) et un lancement
# à la main pouvaient se croiser (deux « git merge » et deux constructions en même temps).
# Suite relancée (RTKC_MAJ_SUITE, plus bas) : le verrou est déjà tenu par le descripteur 9 hérité.
SUITE=${RTKC_MAJ_SUITE:-}
if [ -z "$SUITE" ] && command -v flock >/dev/null 2>&1; then
  exec 9<> backups/.maj.verrou
  flock -w 5 9 || { # 5 s : l'agent de l'hôte le prend un instant à chaque passage
    echo "Mise à jour refusée : une autre mise à jour ou une autre opération est en cours." >&2; exit 75; }
fi
# Restauration coupée : l'installation est à moitié restaurée tant que sa reprise n'est pas finie.
if [ -z "$SUITE" ] && [ -e data/backup/.vigie/reprise.json ]; then
  echo "Mise à jour refusée : une restauration précédente est en cours de reprise. Rien n'a été changé. Réessayez dans 5 minutes." >&2
  exit 75
fi
# Place : 10 Go, comme l'installation, pour le code et les images, et la copie de la base (la dernière en donne
# la taille). Refusé avant de rien changer.
if [ -z "$SUITE" ] && [ -r deploy/reserve-disque.sh ]; then
  . deploy/reserve-disque.sh
  derniere=$(ls -1t backups/hub-*.sql.gz 2>/dev/null | head -n 1 || true)
  besoin=$((10 * 1024 * 1024 * 1024 + $(stat -c %s "$derniere" 2>/dev/null || echo 0)))
  for d in . "$(docker info -f '{{.DockerRootDir}}' 2>/dev/null || true)"; do
    if [ -d "$d" ] && ! rtkc_libre_ok "$d" "$besoin"; then
      echo "Mise à jour refusée : place insuffisante, $RTKC_PLACE. Rien n'a été changé. Faire de la place : docs/exploitation/incidents/disque-plein.md" >&2
      exit 1
    fi
  done
fi
# Un « git » coupé net (panne de courant) laisse son verrou, qui ferait échouer toutes les suivantes : celui des
# fichiers (index.lock) ou des références (packed-refs.lock, refs/…). Plus récent que le démarrage : gardé, un
# git travaille peut-être.
if [ -d .git ]; then
  demarrage=$(($(date +%s) - $(cut -d. -f1 /proc/uptime)))
  { find .git -maxdepth 1 -type f -name '*.lock' -print0; find .git/refs -type f -name '*.lock' -print0; } |
    while IFS= read -r -d '' verrou; do
      quand=$(stat -c %Y "$verrou" 2>/dev/null) || continue
      [ "$quand" -lt "$demarrage" ] || continue
      echo "==> $verrou d'avant le démarrage de la machine : retiré"; rm -f "$verrou"
    done
fi
# Code pris sur une branche, même s'il a été publié depuis : dernier mouvement noté par git (avancer, « git
# pull », clone d'une branche). Dans le doute (rien de noté, autre commande), non : main n'est pas prise en silence.
suit_branche() {
  case "$(git_depot . reflog -1 --format=%gs HEAD)" in
    "merge origin/"*) ;;
    clone:*|pull*) git_depot . symbolic-ref -q HEAD >/dev/null ;;
    *) return 1 ;;
  esac
}
# Sans option, sur un commit qui porte une étiquette de version : si c'est une version publiée, la suite est
# celle de « --version » avec la dernière. Ailleurs, rien de ceci ne s'exécute : la branche est suivie.
if [ -n "$SANS_OPTION" ] && [ -n "$(git_depot . for-each-ref --points-at=HEAD 'refs/tags/v[0-9]*' 'refs/rtkc/etiquettes/v[0-9]*')" ] \
  && ! suit_branche; then
  depot_recuperer . || {
    echo "Mise à jour refusée : dépôt distant injoignable, dernière version publiée inconnue. Rien n'a été changé." >&2; exit 1; }
  CHOIX=$(python3 -I deploy/host/versions_publiees.py derniere "$PWD")
  read -r EN_PLACE VERSION <<< "$CHOIX"
  if [ -n "$VERSION" ] && [ "$VERSION" = "$EN_PLACE" ]; then
    echo "Version $EN_PLACE en place : aucune version plus récente n'est publiée pour ce hub."
    if [ -z "$RECONSTRUIRE" ] && en_service; then
      remettre_fichiers
      maj_annulee
      echo "Rien n'a été changé. Pour le dernier code, pas encore publié : sudo ./deploy/update.sh main"
      . deploy/serveur-meteo.sh; meteo_installer timeout
      . tiers/vbsd/installer.sh; vbs_installer timeout
      . deploy/serveur-ginan.sh; ginan_installer timeout
      systeme_en_attente
      exit 0
    fi
  elif [ -n "$VERSION" ]; then
    echo "Version $EN_PLACE en place ; dernière version publiée : $VERSION"
  fi
fi
. deploy/suivi-maj.sh
suivi_debut
# Écrite sous un nom provisoire, puis vérifiée (fin de pg_dump présente) : une copie tronquée ne
# garde pas un nom de copie valide, que la sauvegarde chiffrée de la nuit (la plus récente des
# backups/hub-*.sql.gz) aurait emportée à la place de la base.
AVANT="${RTKC_MAJ_AVANT:-backups/hub-avant-maj-$(date +%Y%m%d-%H%M%S).sql.gz}"
AVANT_REV="${RTKC_MAJ_AVANT_REV:-$(git_depot . rev-parse HEAD)}"
# En cas d'échec après ce point, dire d'où l'on vient : la version et la copie de la base d'avant.
fin() {
  local code=$?
  rm -f "$AVANT.tmp"
  [ "$code" -eq 0 ] || maj_annulee || true
  if [ "$code" -ne 0 ] && [ -s "$AVANT" ]; then
    echo "ÉCHEC de la mise à jour (code $code). Version d'avant : $AVANT_REV ; base d'avant : $AVANT." >&2
    echo "Les conteneurs déjà en service ne sont remplacés qu'à l'étape « Construction et redémarrage »." >&2
  fi
  maintenance_fin "$code"
  suivi_fin "$code"
}
trap fin EXIT
if [ -n "$SUITE" ]; then
  # Même maintenance que la première partie (même processus après exec) : elle sera close une fois.
  MAINTENANCE_DEBUT=${RTKC_MAJ_MAINT_DEBUT:-}
  MAINTENANCE_MOTIF=${RTKC_MAJ_MAINT_MOTIF:-}
else
maintenance_debut "mise à jour du hub (update.sh)"
suivi etape=copie
echo "==> Sauvegarde préalable de la base"
(
  umask 077
  docker compose exec -T db pg_dump -U hub -d hub --no-owner | gzip -9 > "$AVANT.tmp"
  gunzip -c "$AVANT.tmp" | tail -n 5 | grep -q 'PostgreSQL database dump complete' \
    || { echo "Mise à jour refusée : copie préalable de la base incomplète, rien n'a été changé." >&2; exit 1; }
  mv "$AVANT.tmp" "$AVANT"
)
suivi etape=recuperation
remettre_fichiers
if [ -n "$VERSION" ]; then
  echo "==> Récupération de la version $VERSION"
  depot_recuperer .
  # La liste des versions est relue à cet instant : une version suspendue depuis l'annonce est refusée.
  CIBLE=$(python3 -I deploy/host/versions_publiees.py installable "$PWD" "$VERSION")
  # Sans option et rien de plus récent : construction demandée, ou jamais finie, du code en place.
  if [ "$CIBLE" = deja ] && [ "$VERSION" = "$EN_PLACE" ]; then CIBLE=HEAD; fi
  if [ "$CIBLE" = deja ]; then
    if git_depot . rev-parse -q --verify "$MAJ_FAITE" >/dev/null && ! en_service; then
      echo "Le code de la version $VERSION, ou un code plus récent, a été récupéré à la main mais jamais construit : l'ancien hub tourne toujours." >&2
      echo "Pour construire le hub : sudo ./deploy/update.sh" >&2
      rm -f "$AVANT" # copie faite pour rien
      exit 1
    fi
    echo "La version $VERSION est déjà installée, ou ce hub est plus récent : rien n'a été changé."
    maj_annulee
    rm -f "$AVANT" # copie faite pour rien
    . deploy/serveur-meteo.sh; meteo_installer borne
    . tiers/vbsd/installer.sh; vbs_installer borne
    . deploy/serveur-ginan.sh; ginan_installer borne
    systeme_en_attente
    SUIVI_ETAT=deja_a_jour
    exit 0
  fi
  maj_commencee "$AVANT_REV"
  avancer "$CIBLE"
else
  echo "==> Récupération de $BRANCH"
  # Destination nommée : un clone posé sur une étiquette ne suit aucune branche.
  git_depot . fetch origin "+refs/heads/$BRANCH:refs/remotes/origin/$BRANCH"
  if [ -z "$RECONSTRUIRE" ] && en_service && git_depot . merge-base --is-ancestor "origin/$BRANCH" HEAD; then
    echo "Déjà à jour ($BRANCH) : rien n'a été installé, rien n'a été coupé."
    echo "Pour reconstruire quand même : sudo ./deploy/update.sh --reconstruire"
    maj_finie
    rm -f "$AVANT" # copie faite pour rien
    . deploy/serveur-meteo.sh; meteo_installer borne
    . tiers/vbsd/installer.sh; vbs_installer borne
    . deploy/serveur-ginan.sh; ginan_installer borne
    systeme_en_attente
    SUIVI_ETAT=deja_a_jour
    exit 0
  fi
  maj_commencee "$AVANT_REV"
  avancer "origin/$BRANCH"
fi
# Ce script a pu changer avec la version récupérée. Bash lit le fichier au fur et à mesure et git le
# remplace par un nouveau fichier : sans relance, c'est l'ancienne version qui ferait la suite et
# sauterait les étapes nouvelles (20/12/2026 sur le serveur d’essai : data/caster-conf non préparé). La suite est
# donc relancée depuis la nouvelle version, sans refaire la copie de la base ni la récupération.
if ! git_depot . diff --quiet "$AVANT_REV" HEAD -- deploy/update.sh deploy/maintenance.sh deploy/git-depot.sh deploy/suivi-maj.sh; then
  echo "==> update.sh a changé avec cette version : la suite est faite par la nouvelle version"
  export RTKC_MAJ_SUITE=1 RTKC_MAJ_AVANT="$AVANT" RTKC_MAJ_AVANT_REV="$AVANT_REV" \
    RTKC_MAJ_MAINT_DEBUT="$MAINTENANCE_DEBUT" RTKC_MAJ_MAINT_MOTIF="$MAINTENANCE_MOTIF"
  trap - EXIT
  if [ -n "$VERSION" ]; then exec bash deploy/update.sh --version "$VERSION"; fi
  exec bash deploy/update.sh "$BRANCH"
fi
fi
maj_commencee "$AVANT_REV"
suivi etape=preparation
# Nouveautés d'installation appliquées à chaud (idempotent) : agent serveur et minuteur hôte.
gen() { openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
# Les secrets de .env ne sont lisibles que par leur propriétaire, même si le fichier a été copié
# ou créé à la main avec des droits plus larges.
chmod 600 .env
if ! grep -q '^HOST_AGENT_TOKEN=.' .env; then sed -i '/^HOST_AGENT_TOKEN=/d' .env; echo "HOST_AGENT_TOKEN=$(gen 40)" >> .env; fi
# Compte de service des services internes sur le caster C23 (rover.auth) : tiré une fois.
if ! grep -q '^NTRIP_SERVICE_PASSWORD=.' .env; then sed -i '/^NTRIP_SERVICE_PASSWORD=/d' .env; echo "NTRIP_SERVICE_PASSWORD=$(gen 32)" >> .env; fi
DOCKER_GID="$(getent group docker | cut -d: -f3 || true)"
if [ -n "$DOCKER_GID" ]; then
  grep -q '^DOCKER_GID=' .env && sed -i "s/^DOCKER_GID=.*/DOCKER_GID=$DOCKER_GID/" .env || echo "DOCKER_GID=$DOCKER_GID" >> .env
fi
mkdir -p data/host && chown 10001 data/host
# Pairs WireGuard écrits par le back-office (utilisateur 10001), appliqués par l'hôte.
mkdir -p data/wireguard && chown -R 10001 data/wireguard
# L'outil qui applique ces pairs est reposé : il ne recopie que des lignes de pairs.
if [ -f /usr/local/sbin/rtkc-hub-wg-apply ] && [ ! -L /usr/local/sbin/rtkc-hub-wg-apply ]; then
  . deploy/host/wg-apply.sh
  poser_wg_apply "$PWD"
fi
# Archive RTCM des bases (gnss-qc) et RINEX produits (back-office), utilisateur 10001.
mkdir -p data/archive && chown 10001 data/archive
# AC et certificat HTTPS de l'API des stations (écrits par le back-office, utilisateur 10001).
mkdir -p data/tls && chown 10001 data/tls && chmod 755 data/tls
# Levés absolus : enregistrements et produits IGS (service ppp, utilisateur 10001).
mkdir -p data/surveys && chown 10001 data/surveys
# Versions de la Station et clé de signature (back-office, utilisateur 10001, contrat 17).
mkdir -p data/updates && chown 10001 data/updates && chmod 700 data/updates
# Réglages du caster écrits par le hub (ports d'écoute, Réseau › Réglages du caster) : dossier
# data/caster-conf à l'utilisateur 10001, copie de caster.yaml posée si absente, jamais écrasée.
deploy/caster/preparer-conf.sh
# Firmwares Decipede déposés par l'opérateur (lecture seule pour le back-office, contrat 16).
mkdir -p data/decipede/firmware
# ANTEX de l'IGS (antennes satellites et récepteurs) : indispensable au PPP et au levé absolu.
# Les calibrations individuelles (NGS…) se déposent à côté, en *.atx.
mkdir -p data/antex
if [ ! -s data/antex/igs20.atx ]; then
  curl -fsSL --max-time 300 --retry 3 -o data/antex/igs20.atx.part https://files.igs.org/pub/station/general/igs20.atx \
    && mv data/antex/igs20.atx.part data/antex/igs20.atx \
    || echo "igs20.atx non téléchargé : le déposer à la main dans data/antex/"
fi
# Sécurité par défaut (audit extérieur F-03) : l'administration et 8443 ne sont plus publiés sur
# toutes les interfaces, mais sur l'adresse locale de la machine. Une installation qui n'avait
# pas encore cette variable la reçoit ici, pour rester joignable du réseau local après la mise
# à jour (docs/exploitation/securite-par-defaut.md).
if ! grep -q '^HUB_LAN_ADDR=.' .env; then
  LAN_ADDR="$(ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src") print $(i+1)}' | head -1)"
  if [ -n "$LAN_ADDR" ]; then
    sed -i '/^HUB_LAN_ADDR=/d' .env; echo "HUB_LAN_ADDR=$LAN_ADDR" >> .env
    echo "==> administration publiée sur $LAN_ADDR seulement (HUB_LAN_ADDR)"
  else
    echo "!! adresse locale introuvable : régler HUB_LAN_ADDR dans .env, sinon l'administration n'est joignable que depuis la machine" >&2
  fi
fi
# --- Pare-feu attendu ? ---
# Installation d'avant cette variable : « attendu » seulement si l'outil du pare-feu ou son unité est déjà
# posé (ancien nom compris). Sinon rien n'est écrit : état inconnu, sans alerte.
if ! grep -q '^HUB_FIREWALL_EXPECTED=' .env; then
  . deploy/host/unites.sh
  if [ -e /usr/local/sbin/rtkc-pare-feu ] || [ -e /etc/systemd/system/rtkc-pare-feu.service ] ||
     [ -e "/etc/systemd/system/$(rtkc_ancien_nom rtkc-pare-feu.service)" ]; then
    echo HUB_FIREWALL_EXPECTED=1 >> .env
  fi
fi
# --- fin du pare-feu attendu ---
if grep -q '^WG_ENABLE=1' .env && ! grep -q '^HUB_TLS_PUBLISH_TUNNEL=.' .env; then
  WG_NET="$(grep -E '^WG_SUBNET=' .env | tail -1 | cut -d= -f2-)"
  echo "HUB_TLS_PUBLISH_TUNNEL=${WG_NET:-10.88.0}.1" >> .env
  if [ "$(id -u)" = 0 ] && [ -d /etc/systemd/system ]; then
    install -d /etc/systemd/system/docker.service.d
    printf '[Unit]\n# Hub de RTK Community : 8443 est publié sur l adresse du tunnel WireGuard.\nAfter=wg-quick@wghub.service\nWants=wg-quick@wghub.service\n' \
      > /etc/systemd/system/docker.service.d/rtkc-wireguard.conf
    systemctl daemon-reload || true
  fi
fi
if ! grep -q '^HUB_TLS_SANS=' .env; then
  LAN_IP="$(hostname -I 2>/dev/null | awk '{print $1}')"
  echo "HUB_TLS_SANS=127.0.0.1,10.88.0.1${LAN_IP:+,$LAN_IP}" >> .env
fi
python3 -I deploy/adresse-stations.py --mise-a-jour
if [ "$(id -u)" = 0 ] && [ -d /etc/systemd/system ]; then
  # Unités sous leur nom rtkc (rtkc-hub-*) : les anciennes unités du même rôle sont retirées au
  # passage, copie publiée comprise (deploy/host/unites.sh) ; Alias= de l'ancien nom dans le dépôt.
  # Sauvegarde chiffrée (jalon 10) : inactive tant que data/backup/recipients.txt n'existe pas.
  . deploy/host/unites.sh
  # Même fuseau qu'à l'installation. Mal écrit : la mise à jour continue, à l'heure de la machine.
  fuseau="$(sed -n 's/^HUB_TIMEZONE=//p' .env | tail -n 1)"
  fuseau="${fuseau:-Europe/Paris}"
  if [[ ! "$fuseau" =~ ^[A-Za-z0-9_+-]+(/[A-Za-z0-9_+-]+)*$ || ! -f "/usr/share/zoneinfo/$fuseau" ]]; then
    echo "HUB_TIMEZONE invalide dans .env (exemple : Europe/Paris) : sauvegarde chiffrée à l'heure de la machine" >&2
    fuseau=
  fi
  for u in host backup veille; do
    sed -e "s|^Environment=HUB_DIR=.*|Environment=HUB_DIR=$PWD|" \
        -e "s|^ConditionPathExists=/opt/rtkc-hub/|ConditionPathExists=$PWD/|" "deploy/host/rtkc-hub-$u.service" \
      | rtkc_poser_unite "rtkc-hub-$u.service"
    sed "s|^OnCalendar=.*|&${fuseau:+ $fuseau}|" "deploy/host/rtkc-hub-$u.timer" | rtkc_poser_unite "rtkc-hub-$u.timer"
  done
  rtkc_unites_sauvegarde "$PWD"
  mkdir -p data/backup && chmod 700 data/backup
  systemctl daemon-reload && systemctl enable rtkc-hub-host.service rtkc-hub-backup.service rtkc-hub-veille.service >/dev/null 2>&1 || true
  systemctl enable --now rtkc-hub-host.timer rtkc-hub-backup.timer rtkc-hub-veille.timer rtkc-hub-sauvegarde.path >/dev/null 2>&1 || true
fi
# Services qui tournent en boucle sur un script monté depuis ce dossier, avec une image fixe : compose
# ne voit aucun changement et garde le conteneur, dont l'interpréteur continue avec l'ancien script.
# Recréés si le script est plus récent que le démarrage du conteneur (vrai aussi quand le script est
# arrivé par une mise à jour précédente). Un service éteint ou absent n'est pas lancé.
appliquer_scripts_montes() {
  local couple service script id debut
  for couple in backup:deploy/backup.sh certbot:deploy/frontal/certbot.sh ginan:tiers/ginan/lanceur.sh; do
    service=${couple%%:*} script=${couple#*:}
    # Service d'un profil éteint : compose peut refuser son nom, il n'y a alors rien à recréer.
    id=$(docker compose ps -q "$service" 2>/dev/null || true)
    [ -n "$id" ] || continue
    debut=$(docker inspect --format '{{.State.StartedAt}}' "$id")
    debut=$(date -d "$debut" +%s)
    [ "$(stat -c %Y "$script")" -ge "$debut" ] || continue
    echo "==> $script a changé : le service $service est recréé"
    docker compose up -d --no-deps --force-recreate "$service"
  done
}
# Après une coupure, Docker peut encore reconnaître une couche dont les
# fichiers n'ont pas été écrits entièrement. Relire l'image effectivement
# produite dans un conteneur sans volume ni réseau, sans lui passer les réglages.
verifier_image_hub() {
  local image
  image=$(docker compose config --format json | python3 -I -c '
import json, sys
print(json.load(sys.stdin)["services"]["backoffice"]["image"])') || return 1
  [ -n "$image" ] || return 1
  borne 60s docker run --rm --network none --read-only --pull=never --entrypoint /bin/sh "$image" -ec '
    cd /usr/local/bin
    test -s .programmes.sha256
    for fichier in *; do
      test -s "$fichier" && test -x "$fichier" || exit 1
    done
    sha256sum --strict --status -c .programmes.sha256
  '
}

verify_storage_overrides
suivi etape=construction rev="$(git_depot . rev-parse --short=12 HEAD)"
echo "==> Construction et redémarrage"
git_depot . update-ref -d "$MAJ_FAITE" # reposée par maj_finie : une construction coupée se refait
DOCKER_BUILDKIT=1 borne "$CONSTRUCTION_MAX" docker compose build
verifier_image_hub || {
  code_image=$?
  case "$code_image" in 130|143) exit "$code_image" ;; esac
  echo "Image du hub illisible ou incomplète. Nouvelle construction sans le cache." >&2
  DOCKER_BUILDKIT=1 borne "$CONSTRUCTION_MAX" docker compose build --no-cache backoffice
  verifier_image_hub || { echo "Image du hub non vérifiée. Les services ne sont pas remplacés." >&2; exit 1; }
}
suivi etape=redemarrage caster="$(caster_touche)"
borne 1h docker compose up -d --remove-orphans
appliquer_scripts_montes
suivi etape=verification
attendre_hub
maj_finie
. deploy/serveur-meteo.sh; meteo_installer borne || true # un arrêt demandé ici ne défait pas la mise à jour
. tiers/vbsd/installer.sh; vbs_installer borne || true
. deploy/serveur-ginan.sh; ginan_installer borne || true
# La mise à jour est faite : un nettoyage refusé (un autre est en cours) n'en fait pas un échec.
docker image prune -f >/dev/null || true
docker compose ps || true
systeme_en_attente
SUIVI_ETAT=reussie
