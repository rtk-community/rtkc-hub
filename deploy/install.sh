#!/usr/bin/env bash
# Installation complète du Hub de RTK Community sur une image neuve Debian 13 (trixie) minimale,
# sur un petit serveur ARM64 (Raspberry Pi 5 par exemple). Aucun essai automatique ne rejoue le script
# entier (README.md, « Installation »). Idempotent : peut être relancé sans risque.
#
#   git clone https://github.com/rtk-community/rtkc-hub && cd rtkc-hub && sudo ./deploy/install.sh
#
# Serveur loué (VPS x86, Debian 13, docs/deploiement-vps.md) :
#
#   sudo ./deploy/install.sh --vps [--ginan] [--ssh-cles-seules]
#
#   --vps    serveur loué : SSH de partout, caster ouvert à internet, pas de chien de garde
#            matériel, adresse publique pour WireGuard ;
#   --sans-pare-feu  ne pose pas le pare-feu de la machine (deploy/pare-feu, posé par défaut :
#            tout ce qui entre est refusé sauf le nécessaire, ports Docker compris ; gardé
#            seulement si une NOUVELLE session SSH est confirmée, sinon retiré au bout de 2 min) ;
#   --ssh-cles-seules  avec --vps : connexion SSH par clé seule (si une clé est déjà en place) ;
#   --ginan  avec --vps : démarre aussi Ginan en mode réseau (profil compose « ginan », tiers/ginan/LISEZMOI.md) ;
#   --nom-ntrip=NOM --nom-api=NOM --courriel-acme=ADRESSE  avec --vps : frontal public (contrat
#            des rovers R12, profil compose « public ») : NTRIP en TLS et API des rovers sur 443,
#            certificat Let's Encrypt (l'adresse sert de contact ; la donner vaut acceptation des
#            conditions de Let's Encrypt). Les deux noms DNS doivent déjà pointer sur le serveur.
#
#   HUB_METEO=off devant la commande (« sudo HUB_METEO=off ./deploy/install.sh ») : ne télécharge pas le
#   serveur météo inclus ; noté dans .env (docs/exploitation/meteo-serveur-local.md).
#   HUB_VBS=off de même : n'installe pas le moteur du VBS (docs/guides/installer-vbs.md).
#
#   En --vps, l'administration du hub n'est plus publiée en clair sur internet : HUB_HTTP_BIND
#   devient 127.0.0.1:8080 (tunnel SSH ou WireGuard), l'API des stations reste en HTTPS (8443).
#
# Ce que fait le script :
#   1. paquets de base, synchronisation horaire (indispensable pour mesurer la latence des flux),
#      mises à jour de sécurité automatiques ;
#   2. Docker Engine + Compose (dépôt officiel Docker, repli sur les paquets de la distribution) ;
#   3. swap si la mémoire est faible (compilation des images) ;
#   4. fichier .env avec des secrets générés ;
#   5. construction des images sur place et démarrage de la pile ;
#   6. tâche de maintenance hebdomadaire (nettoyage des images Docker) ;
#   7. en dernier, serveur météo inclus (facultatif, météo éteinte).
set -euo pipefail

say()  { printf '\033[1;36m==> %s\033[0m\n' "$*"; }
warn() { printf '\033[1;33m!!  %s\033[0m\n' "$*" >&2; }
die()  { printf '\033[1;31mxx  %s\033[0m\n' "$*" >&2; exit 1; }

VPS=0; GINAN=0; NO_FW=0; SSH_KEYS_ONLY=0; PUB_NTRIP=""; PUB_API=""; ACME_MAIL=""
for a in "$@"; do
  case "$a" in
    --vps) VPS=1 ;;
    --ginan) GINAN=1 ;;
    --ssh-cles-seules) SSH_KEYS_ONLY=1 ;;
    --sans-pare-feu) NO_FW=1 ;;
    --nom-ntrip=*) PUB_NTRIP="${a#*=}" ;;
    --nom-api=*) PUB_API="${a#*=}" ;;
    --courriel-acme=*) ACME_MAIL="${a#*=}" ;;
    -h|--help) sed -n '2,/^set -euo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) die "option inconnue : $a (--vps, --ginan, --ssh-cles-seules, --sans-pare-feu, --nom-ntrip=, --nom-api=, --courriel-acme=, --help)" ;;
  esac
done
if [ "$VPS" = 0 ] && [ "$GINAN" = 1 ]; then
  warn "--ginan n'agit qu'avec --vps : Ginan ne sera ni installé ni démarré. Sur cette machine, ajoutez ginan à la ligne COMPOSE_PROFILES de .env après l'installation, puis lancez : docker compose up -d ginan (tiers/ginan/LISEZMOI.md)"
fi
if [ -n "$PUB_NTRIP$PUB_API$ACME_MAIL" ]; then
  [ "$VPS" = 1 ] || die "--nom-ntrip, --nom-api et --courriel-acme vont avec --vps"
  [ -n "$PUB_NTRIP" ] && [ -n "$PUB_API" ] && [ -n "$ACME_MAIL" ] || die "frontal public : --nom-ntrip, --nom-api et --courriel-acme ensemble"
  for n in "$PUB_NTRIP" "$PUB_API"; do
    printf '%s' "$n" | grep -Eq '^[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?(\.[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?)+$' || die "nom DNS invalide : $n"
  done
  [ "$PUB_NTRIP" != "$PUB_API" ] || die "--nom-ntrip et --nom-api doivent différer (aiguillage par le nom)"
  printf '%s' "$ACME_MAIL" | grep -Eq '^[^@[:space:]|]+@[^@[:space:]|]+\.[^@[:space:]|]+$' || die "adresse invalide : $ACME_MAIL"
fi
[ "$(id -u)" -eq 0 ] || die "à lancer avec sudo"
HUB_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[ -f "$HUB_DIR/docker-compose.yml" ] || die "docker-compose.yml introuvable dans $HUB_DIR"
cd "$HUB_DIR"
# Choix du serveur météo et du moteur du VBS contrôlés avant toute installation ; notés dans .env plus bas.
. deploy/serveur-meteo.sh; meteo_choix > /dev/null || die "HUB_METEO : on, off ou vide"
. tiers/vbsd/installer.sh; vbs_choix > /dev/null || die "HUB_VBS : on, off ou vide"

. /etc/os-release
ARCH="$(dpkg --print-architecture)"
say "Système : ${PRETTY_NAME:-inconnu}, architecture $ARCH, dossier $HUB_DIR"
[ "${VERSION_CODENAME:-}" = "trixie" ] || warn "prévu pour Debian 13 « trixie » (détecté : ${VERSION_CODENAME:-?})"
if [ "$VPS" = 1 ]; then
  say "Mode serveur loué (VPS)$([ "$GINAN" = 1 ] && echo ", avec Ginan")"
else
  [ "$ARCH" = "arm64" ] || warn "prévu pour ARM64 (détecté : $ARCH) — l'installation continue"
fi

# --- 1. Paquets de base ---------------------------------------------------------------------
say "Paquets de base"
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -y -q --no-install-recommends \
  ca-certificates curl gnupg git openssl iproute2 unattended-upgrades apt-listchanges tzdata
if ! systemctl is-active --quiet chrony 2>/dev/null; then
  apt-get install -y -q --no-install-recommends systemd-timesyncd
  systemctl enable --now systemd-timesyncd
fi
dpkg-reconfigure -f noninteractive unattended-upgrades >/dev/null 2>&1 || true

# Chien de garde matériel : le Pi redémarre seul s'il se fige (le noyau ne répond plus). Une
# machine virtuelle est surveillée par l'hébergeur.
if [ "$VPS" = 0 ]; then
  install -d /etc/systemd/system.conf.d
  cat > /etc/systemd/system.conf.d/rtkc-hub-watchdog.conf <<'WDEOF'
[Manager]
RuntimeWatchdogSec=15
RebootWatchdogSec=2min
WDEOF
  systemctl daemon-reexec || true
fi

# --- 2. Docker ------------------------------------------------------------------------------
if ! command -v docker >/dev/null || ! docker compose version >/dev/null 2>&1; then
  say "Docker Engine + Compose"
  install -m 0755 -d /etc/apt/keyrings
  depot=debian
  compose=docker-compose
  if [ "$ID" = ubuntu ]; then
    depot=ubuntu
    compose=docker-compose-v2
  fi
  # Une installation interrompue peut déjà avoir installé docker.io.
  # Garder alors le moteur de la distribution et compléter ses outils.
  if [ "$(dpkg-query -W -f='${Status}' docker.io 2>/dev/null || true)" = 'install ok installed' ]; then
    apt-get install -y -q docker.io "$compose" docker-buildx
  elif curl -fsSL "https://download.docker.com/linux/$depot/gpg" -o /etc/apt/keyrings/docker.asc \
     && echo "deb [arch=$ARCH signed-by=/etc/apt/keyrings/docker.asc] https://download.docker.com/linux/$depot ${VERSION_CODENAME} stable" \
        > /etc/apt/sources.list.d/docker.list \
     && apt-get update -q \
     && apt-get install -y -q docker-ce docker-ce-cli containerd.io docker-buildx-plugin docker-compose-plugin; then
    say "Docker installé depuis le dépôt officiel"
  else
    warn "dépôt Docker indisponible pour ${VERSION_CODENAME} : repli sur les paquets de la distribution"
    rm -f /etc/apt/sources.list.d/docker.list
    apt-get update -q
    apt-get install -y -q docker.io "$compose" docker-buildx
  fi
fi
systemctl enable --now docker
docker compose version >/dev/null || die "docker compose indisponible"
SUDO_USER_NAME="${SUDO_USER:-}"
if [ -n "$SUDO_USER_NAME" ] && [ "$SUDO_USER_NAME" != root ]; then
  usermod -aG docker "$SUDO_USER_NAME" || true
fi

# --- 3. Swap pour la compilation ------------------------------------------------------------
MEM_MB=$(awk '/MemTotal/ {print int($2/1024)}' /proc/meminfo)
if [ "$VPS" = 1 ] && [ "$GINAN" = 1 ] && [ "$MEM_MB" -lt 12000 ]; then
  warn "mémoire ${MEM_MB} Mo : Ginan en mode réseau demande 16 Go au palier de départ (docs/deploiement-vps.md §3)"
fi
if [ "$MEM_MB" -lt 3500 ] && ! swapon --show | grep -q .; then
  say "Mémoire ${MEM_MB} Mo : création d'un swap de 2 Go pour la compilation"
  fallocate -l 2G /swapfile && chmod 600 /swapfile && mkswap /swapfile >/dev/null && swapon /swapfile
  grep -q '^/swapfile' /etc/fstab || echo '/swapfile none swap sw 0 0' >> /etc/fstab
fi

# --- 4. Secrets -----------------------------------------------------------------------------
gen() { openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | head -c "$1"; }
NEW_ADMIN=""
if [ ! -f .env ]; then
  say "Création de .env (secrets générés)"
  # Créé fermé : les secrets n'y sont jamais lisibles par les autres comptes de la machine. Il ne prend
  # son nom qu'une fois complet : coupé à la question du mot de passe, un .env sans secrets resterait.
  rm -f .env.neuf
  ( umask 077; cp .env.example .env.neuf )
  # Mot de passe administrateur : demandé (saisie masquée) ou généré ; jamais de mot de passe
  # connu d'avance. Il ne reste dans .env que jusqu'au premier démarrage (retiré plus bas) et
  # n'est affiché qu'une fois, à la fin. Oublié : docker compose exec backoffice hubctl reset-password admin.
  NEW_ADMIN=""; ADMIN_SHOWN=1
  if [ -t 0 ]; then
    read -r -s -p "Mot de passe du compte « admin » (10 caractères au moins ; vide = généré) : " NEW_ADMIN || NEW_ADMIN=""
    echo
    if [ -n "$NEW_ADMIN" ]; then
      read -r -s -p "Encore une fois : " ADMIN_AGAIN || ADMIN_AGAIN=""
      echo
      if [ "$NEW_ADMIN" != "$ADMIN_AGAIN" ] || [ "${#NEW_ADMIN}" -lt 10 ] || printf '%s' "$NEW_ADMIN" | grep -q '[|&/\\[:space:]]'; then
        warn "saisies différentes, trop courtes ou avec un caractère refusé (espace, | & / \\) : mot de passe généré à la place"
        NEW_ADMIN=""
      else
        ADMIN_SHOWN=0
      fi
    fi
  fi
  [ -n "$NEW_ADMIN" ] || NEW_ADMIN="$(gen 20)"
  sed -i \
    -e "s/^DB_PASSWORD=.*/DB_PASSWORD=$(gen 32)/" \
    -e "s/^MAPI_PASSWORD=.*/MAPI_PASSWORD=$(gen 32)/" \
    -e "s/^NTRIP_SERVICE_PASSWORD=.*/NTRIP_SERVICE_PASSWORD=$(gen 32)/" \
    -e "s/^JWT_SECRET=.*/JWT_SECRET=$(gen 64)/" \
    -e "s/^ADMIN_PASSWORD=.*/ADMIN_PASSWORD=$NEW_ADMIN/" \
    -e "s/^HOST_AGENT_TOKEN=.*/HOST_AGENT_TOKEN=$(gen 40)/" .env.neuf
  chmod 600 .env.neuf
  [ -n "$SUDO_USER_NAME" ] && chown "$SUDO_USER_NAME" .env.neuf || true
  mv -f .env.neuf .env
else
  say ".env existant conservé"
  chmod 600 .env
  if ! grep -q '^HOST_AGENT_TOKEN=.' .env; then
    sed -i '/^HOST_AGENT_TOKEN=/d' .env; echo "HOST_AGENT_TOKEN=$(gen 40)" >> .env
  fi
  if ! grep -q '^NTRIP_SERVICE_PASSWORD=.' .env; then
    sed -i '/^NTRIP_SERVICE_PASSWORD=/d' .env; echo "NTRIP_SERVICE_PASSWORD=$(gen 32)" >> .env
  fi
fi
mkdir -p backups data/wireguard data/host
if grep -Eq '^COMPOSE_FILE=.*docker-compose\.storage-controller\.yml' .env; then
  backup_user=$(docker compose config --environment | sed -n 's/^RTKC_STORAGE_EXTERNAL_USER=//p')
  if ! [[ "$backup_user" =~ ^[0-9]+:[0-9]+$ ]]; then
    echo "RTKC_STORAGE_EXTERNAL_USER doit être un UID:GID numérique." >&2
    exit 1
  fi
  chown "$backup_user" backups
  chmod 0750 backups
fi
chown 10001 data/host
mkdir -p data/tls && chown 10001 data/tls && chmod 755 data/tls
mkdir -p data/surveys && chown 10001 data/surveys
# Archive RTCM et versions de la Station avec leur clé de publication (back-office, utilisateur
# 10001, contrat 17) : sans ces dossiers, Docker les créait à root et la clé ne pouvait pas être
# créée avant la première mise à jour (mêmes lignes que update.sh).
mkdir -p data/archive && chown 10001 data/archive
mkdir -p data/updates && chown 10001 data/updates && chmod 700 data/updates
# Réglages du caster écrits par le hub (ports d'écoute, Réseau › Réglages du caster) : dossier
# data/caster-conf à l'utilisateur 10001, copie de caster.yaml posée si absente, jamais écrasée.
deploy/caster/preparer-conf.sh
# ANTEX de l'IGS (antennes satellites et récepteurs) : indispensable au PPP et au levé absolu.
# Les calibrations individuelles (NGS…) se déposent à côté, en *.atx.
mkdir -p data/antex
if [ ! -s data/antex/igs20.atx ]; then
  curl -fsSL --retry 3 -o data/antex/igs20.atx.part https://files.igs.org/pub/station/general/igs20.atx \
    && mv data/antex/igs20.atx.part data/antex/igs20.atx \
    || echo "igs20.atx non téléchargé : le déposer à la main dans data/antex/"
fi
# Agent serveur : groupe docker pour lire la socket, et dossier d'échange avec le script hôte.
DOCKER_GID="$(getent group docker | cut -d: -f3)"
if [ -n "$DOCKER_GID" ]; then
  grep -q '^DOCKER_GID=' .env && sed -i "s/^DOCKER_GID=.*/DOCKER_GID=$DOCKER_GID/" .env || echo "DOCKER_GID=$DOCKER_GID" >> .env
fi
envget() { grep -E "^$1=" .env | tail -1 | cut -d= -f2-; }
# Le calendrier des seules tâches du hub suit le même fuseau que les services.
fuseau="$(envget HUB_TIMEZONE || true)"
fuseau="${fuseau:-Europe/Paris}"
if [[ ! "$fuseau" =~ ^[A-Za-z0-9_+-]+(/[A-Za-z0-9_+-]+)*$ || ! -f "/usr/share/zoneinfo/$fuseau" ]]; then
  die "HUB_TIMEZONE invalide dans .env (exemple : Europe/Paris)"
fi
envset() { if grep -qE "^$1=" .env; then sed -i "s|^$1=.*|$1=$2|" .env; else printf '%s=%s\n' "$1" "$2" >> .env; fi; }
# Le relevé de la machine distingue un refus explicite d'une activation encore à faire.
# Cette indication ne charge ni ne désactive de règle.
envset HUB_FIREWALL_EXPECTED "$((1 - NO_FW))"
# Serveur météo refusé ou demandé à la commande (HUB_METEO=off ou on) : noté dans .env dès maintenant.
. deploy/serveur-meteo.sh; meteo_choisir || die "HUB_METEO : on, off ou vide"
# De même pour le moteur du VBS (HUB_VBS=off ou on).
. tiers/vbsd/installer.sh; vbs_choisir || die "HUB_VBS : on, off ou vide"
# Adresses où Docker publie l'administration et l'HTTPS des stations (audit F-03) : l'adresse
# locale de la machine (HUB_LAN_ADDR), jamais toutes les interfaces ni l'IPv6. Une valeur déjà
# présente est gardée. L'adresse doit rester stable (réservation DHCP sur la box).
LAN_ADDR_DETECTED="$(ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src") print $(i+1)}' | head -1)"
if [ -z "$(envget HUB_LAN_ADDR)" ]; then
  if [ "$VPS" = 1 ]; then
    # Serveur loué : pas de réseau local ; administration par la boucle locale seulement, 8443
    # sur l'adresse publique pour les stations (comptes refusés hors tunnel, HUB_TLS_ADMIN=vpn).
    envset HUB_LAN_ADDR 127.0.0.2
    [ -n "$LAN_ADDR_DETECTED" ] && [ -z "$(envget HUB_TLS_PUBLISH_LAN)" ] && envset HUB_TLS_PUBLISH_LAN "$LAN_ADDR_DETECTED"
  elif [ -n "$LAN_ADDR_DETECTED" ]; then
    envset HUB_LAN_ADDR "$LAN_ADDR_DETECTED"
    say "administration publiée sur l'adresse locale $LAN_ADDR_DETECTED seulement (HUB_LAN_ADDR)"
  else
    warn "adresse locale introuvable : administration joignable depuis la machine seule (HUB_LAN_ADDR à régler dans .env)"
  fi
fi
# shellcheck source=frontal-confiance.sh
source "$(dirname "${BASH_SOURCE[0]}")/frontal-confiance.sh"
# Trois octets 0-255, sans zéro en tête, dans une plage RFC 1918
# (10/8, 172.16/12, 192.168/16). Vide : le défaut historique 172.31.254 s'applique.
# 8.8.8 est refusé : ce serait un /29 public.
frontal_prefix_ok() {
  local p=$1 n
  [ -n "$p" ] || return 0
  printf '%s\n' "$p" | grep -Eq '^([0-9]{1,3}\.){2}[0-9]{1,3}$' || return 1
  local oldifs=$IFS
  IFS=.
  # shellcheck disable=SC2086
  set -- $p
  IFS=$oldifs
  [ "$#" -eq 3 ] || return 1
  for n in "$1" "$2" "$3"; do
    case $n in 0[0-9]*) return 1 ;; esac
    [ "$n" -le 255 ] || return 1
  done
  if [ "$1" -eq 10 ]; then
    return 0
  fi
  if [ "$1" -eq 192 ] && [ "$2" -eq 168 ]; then
    return 0
  fi
  [ "$1" -eq 172 ] && [ "$2" -ge 16 ] && [ "$2" -le 31 ]
}
# Ligne absente : vide, sans faire échouer le script (pipefail + grep).
frontal_prefix_from_env() {
  if grep -qE '^FRONTAL_SUBNET_PREFIX=' .env; then
    envget FRONTAL_SUBNET_PREFIX
  fi
}
add_profile() {
  local cur; cur="$(envget COMPOSE_PROFILES)"
  case ",$cur," in *",$1,"*) return 0 ;; esac
  envset COMPOSE_PROFILES "${cur:+$cur,}$1"
}

# --- 4 bis. WireGuard (tunnel bases → caster) -----------------------------------------------
if [ "$(envget WG_ENABLE)" = "1" ]; then
  say "WireGuard : tunnel chiffré pour les bases"
  apt-get install -y -q --no-install-recommends wireguard-tools
  WG_SUBNET="$(envget WG_SUBNET)"; WG_SUBNET="${WG_SUBNET:-10.88.0}"
  WG_PORT="$(envget WG_PORT)"; WG_PORT="${WG_PORT:-51820}"
  install -d -m 0700 /etc/wireguard
  if [ ! -f /etc/wireguard/hub-server.key ]; then
    (umask 077 && wg genkey > /etc/wireguard/hub-server.key)
  fi
  wg pubkey < /etc/wireguard/hub-server.key > data/wireguard/server.pub
  cat > /etc/wireguard/wghub.base <<EOF
[Interface]
Address = ${WG_SUBNET}.1/24
ListenPort = ${WG_PORT}
PrivateKey = $(cat /etc/wireguard/hub-server.key)
EOF
  chmod 600 /etc/wireguard/wghub.base
  [ -f data/wireguard/peers.conf ] || echo "# aucun pair" > data/wireguard/peers.conf
  # Le back-office (uid 10001 dans le conteneur) écrit peers.conf.
  chown -R 10001 data/wireguard
  # Noms rtkc (renommage, deploy/host/unites.sh) : outil rtkc-hub-wg-apply (ancien nom en lien,
  # dépôt seulement), unités rtkc-hub-wg.{service,path} ; les anciennes unités du même rôle sont
  # retirées (copie publiée comprise), l'Alias= de l'ancien nom n'est posé que par le dépôt.
  . deploy/host/unites.sh
  # L'outil ne recopie que des lignes de pairs (deploy/host/wg-apply.sh).
  . deploy/host/wg-apply.sh
  poser_wg_apply "$HUB_DIR"
  # Ancien nom en lien ; sauté quand les deux noms sont égaux (copie publiée : la marque renomme
  # l'ancien nom, et le lien remplacerait le programme par un lien vers lui-même).
  ancien_wg=rtkc-hub-wg-apply
  [ "$ancien_wg" = rtkc-hub-wg-apply ] || ln -sfn rtkc-hub-wg-apply "/usr/local/sbin/$ancien_wg"
  rtkc_poser_unite rtkc-hub-wg.service <<EOF
[Unit]
Description=RTKC Hub - application des pairs WireGuard
[Service]
Type=oneshot
ExecStart=/usr/local/sbin/rtkc-hub-wg-apply
[Install]
Alias=rtkc-hub-wg.service
EOF
  rtkc_poser_unite rtkc-hub-wg.path <<EOF
[Unit]
Description=RTKC Hub - surveillance des pairs WireGuard
[Path]
PathChanged=$HUB_DIR/data/wireguard/peers.conf
[Install]
WantedBy=multi-user.target
Alias=rtkc-hub-wg.path
EOF
  /usr/local/sbin/rtkc-hub-wg-apply || true
  systemctl daemon-reload
  systemctl enable rtkc-hub-wg.service >/dev/null
  systemctl enable --now wg-quick@wghub rtkc-hub-wg.path >/dev/null
  # 8443 aussi sur l'adresse du tunnel (stations distantes) ; Docker doit démarrer après
  # l'interface, sinon il ne peut pas lier cette adresse.
  [ -n "$(envget HUB_TLS_PUBLISH_TUNNEL)" ] || envset HUB_TLS_PUBLISH_TUNNEL "${WG_SUBNET}.1"
  install -d /etc/systemd/system/docker.service.d
  printf '[Unit]\n# Hub de RTK Community : 8443 est publié sur l adresse du tunnel WireGuard.\nAfter=wg-quick@wghub.service\nWants=wg-quick@wghub.service\n' \
    > /etc/systemd/system/docker.service.d/rtkc-wireguard.conf
  systemctl daemon-reload
  if [ -z "$(envget WG_ENDPOINT)" ]; then
    LAN_IP="$(ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src") print $(i+1)}' | head -1)"
    sed -i "s|^WG_ENDPOINT=.*|WG_ENDPOINT=${LAN_IP}:${WG_PORT}|" .env
    if [ "$VPS" = 1 ]; then
      say "WG_ENDPOINT=${LAN_IP}:${WG_PORT} (adresse publique du serveur ; un nom DNS se règle dans .env)"
    else
      warn "WG_ENDPOINT=${LAN_IP}:${WG_PORT} (réseau local). Pour des bases distantes : nom DNS public + redirection UDP ${WG_PORT} sur la box."
    fi
  fi
fi

# --- 4 ter. Serveur loué : pare-feu de l'hôte, SSH par clé, Ginan -----------------------------
if [ "$VPS" = 1 ]; then
  # Pare-feu : celui de toutes les installations (deploy/pare-feu, plus bas, étape 5 bis) ;
  # sur un serveur loué, SSH reste ouvert de partout, le caster et l'HTTPS des Stations à internet.
  envset PARE_FEU_SSH_PARTOUT 1
  [ -n "$(envget PARE_FEU_CASTER_INTERNET)" ] || envset PARE_FEU_CASTER_INTERNET 1
  [ -n "$(envget PARE_FEU_TLS_INTERNET)" ] || envset PARE_FEU_TLS_INTERNET 1

  # SSH par clé seule : seulement sur demande (--ssh-cles-seules) et si une clé est déjà en place
  # (sinon on s'enfermerait dehors).
  KEYS=0
  for h in /root "$( [ -n "$SUDO_USER_NAME" ] && getent passwd "$SUDO_USER_NAME" | cut -d: -f6 )"; do
    [ -n "$h" ] && [ -s "$h/.ssh/authorized_keys" ] && KEYS=1
  done
  if [ "$SSH_KEYS_ONLY" = 0 ]; then
    say "SSH : mots de passe laissés tels quels (--ssh-cles-seules pour n'accepter que les clés)"
  elif [ "$KEYS" = 1 ]; then
    install -d /etc/ssh/sshd_config.d
    printf '# Hub de RTK Community (install.sh --vps) : connexion par clé seulement.\nPasswordAuthentication no\nKbdInteractiveAuthentication no\nPermitRootLogin prohibit-password\n' \
      > /etc/ssh/sshd_config.d/50-rtkc-hub.conf
    if sshd -t; then
      systemctl reload ssh 2>/dev/null || systemctl reload sshd 2>/dev/null || true
      say "SSH : connexion par clé seulement"
    else
      rm -f /etc/ssh/sshd_config.d/50-rtkc-hub.conf
      warn "SSH : configuration refusée par sshd -t, laissée telle quelle"
    fi
  else
    warn "SSH : aucune clé dans authorized_keys ; les mots de passe restent permis (déposer une clé puis relancer --vps)"
  fi

  # Administration jamais publiée en clair sur internet (Docker contourne le pare-feu de l'hôte).
  envset HUB_HTTP_BIND 127.0.0.1:8080
  envset HUB_HTTP_PORT 8080
  # 8443 reste publié pour les stations : les comptes n'y sont acceptés que par le tunnel.
  envset HUB_TLS_ADMIN vpn
  say "administration : http://127.0.0.1:8080/ par un tunnel SSH (ssh -L 8080:127.0.0.1:8080 …) ou WireGuard"
  if [ -n "$PUB_API" ]; then
    envset PUBLIC_NTRIP_NAME "$PUB_NTRIP"
    envset PUBLIC_API_NAME "$PUB_API"
    envset ACME_EMAIL "$ACME_MAIL"
    # Seul le frontal (<préfixe>.2) fait foi pour X-Forwarded-For. Même préfixe que le réseau Compose.
    if [ -n "${FRONTAL_SUBNET_PREFIX:-}" ]; then
      FRONTAL_PREFIX="$FRONTAL_SUBNET_PREFIX"
    else
      FRONTAL_PREFIX="$(frontal_prefix_from_env)"
    fi
    frontal_prefix_ok "$FRONTAL_PREFIX" || die "FRONTAL_SUBNET_PREFIX invalide (trois octets privés RFC 1918, ex. 172.31.254)"
    FRONTAL_PREFIX="${FRONTAL_PREFIX:-172.31.254}"
    # Même règle hors --vps : une valeur personnelle de HUB_TRUSTED_PROXIES est gardée.
    poser_confiance_frontale "$FRONTAL_PREFIX"
    add_profile public
    say "frontal public : NTRIP TLS $PUB_NTRIP:443, API des rovers https://$PUB_API/ (certificat Let's Encrypt)"
  fi
  if [ "$GINAN" = 1 ]; then
    CUR="$(envget COMPOSE_PROFILES)"
    case ",$CUR," in
      *,ginan,*) ;;
      *) NEWP="${CUR:+$CUR,}ginan"
         if grep -q '^COMPOSE_PROFILES=' .env; then sed -i "s/^COMPOSE_PROFILES=.*/COMPOSE_PROFILES=$NEWP/" .env; else echo "COMPOSE_PROFILES=$NEWP" >> .env; fi ;;
    esac
    say "Ginan : profil compose activé ; à activer aussi dans le hub (Réseau › SSR et PPP › Ginan), puis donner les bases"
  fi
fi

python3 -I deploy/adresse-stations.py

# --- 5. Construction et démarrage -----------------------------------------------------------
# Préfixe du réseau « frontal » (défaut historique 172.31.254 si absent ou vide).
# Hors --vps aussi : le caster et le hub doivent viser la même adresse .2.
if [ -n "${FRONTAL_SUBNET_PREFIX:-}" ]; then
  frontal_prefix_ok "$FRONTAL_SUBNET_PREFIX" \
    || die "FRONTAL_SUBNET_PREFIX invalide (trois octets privés RFC 1918, ex. 172.31.254)"
  poser_confiance_frontale "$FRONTAL_SUBNET_PREFIX"
fi
frontal_prefix_ok "$(frontal_prefix_from_env)" \
  || die "FRONTAL_SUBNET_PREFIX invalide (trois octets privés RFC 1918, ex. 172.31.254)"
say "Construction des images (15 à 30 min la première fois sur Raspberry Pi)"
# Même verrou que deploy/update.sh ; « <> » : jamais bloqué par un tube nommé, rien de vidé.
mkdir -p backups
exec 9<> backups/.maj.verrou
flock -w 5 9 || die "une mise à jour ou une autre opération est en cours : attendre sa fin"
DOCKER_BUILDKIT=1 docker compose build
say "Démarrage de la pile"
docker compose up -d
# Code en service, pour que deploy/update.sh puisse dire « déjà à jour » (rien à noter sans dépôt git).
(. deploy/git-depot.sh; git_depot . update-ref refs/rtkc/maj-faite HEAD) 2>/dev/null || true
exec 9>&-

say "Attente du back-office"
HUB_UP=0
# Adresse que Docker publie pour la machine elle-même (docker-compose.yml), comme la veille.
# .env est lu par le code de la veille (guillemets, commentaires, port seul, IPv6).
hp="$(python3 -I -c 'import runpy
v = runpy.run_path("deploy/host/veille-hub.py")
h, p = v["adresse"](v["lire_env"](".env"))
print("%s:%d" % ("[%s]" % h if ":" in h else h, p))')" || hp=127.0.0.1:80
# /health peut attendre la base et le caster dix secondes chacun. Même règle que la veille :
# une réponse HTTP 200 du hub avec sa base disponible. Un autre site ou un renvoi ne suffit pas.
fin=$((SECONDS + 300))
for ((essai = 1; essai <= 60; essai++)); do
  reste=$((fin - SECONDS))
  ((reste > 0)) || break
  if reponse=$(curl -fsS --noproxy '*' --max-time "$((reste < 25 ? reste : 25))" \
      --max-filesize 65536 -w '\n%{http_code}' "http://$hp/health" 2>/dev/null) &&
     [[ ${reponse##*$'\n'} == 200 ]] &&
     python3 -I -c 'import json,sys; sys.exit(json.load(sys.stdin).get("db") is not True)' \
        <<< "${reponse%$'\n'*}" 2>/dev/null; then
    HUB_UP=1
    break
  fi
  ((essai < 60 && SECONDS + 5 < fin)) || break
  sleep 5
done
# Le compte « admin » est créé : son mot de passe quitte .env (il n'y sert qu'au premier démarrage).
if [ "$HUB_UP" = 1 ] && [ -n "$(envget ADMIN_PASSWORD)" ]; then
  envset ADMIN_PASSWORD ""
fi

# --- 5 bis. Pare-feu de la machine (nftables, deploy/pare-feu) ------------------------------
# Tout ce qui entre est refusé sauf le nécessaire (réseau local déclaré, tunnel, WireGuard) ;
# les ports publiés par Docker sont filtrés aussi. Appliqué avec retour automatique en 2 min
# si la nouvelle session SSH n'est pas confirmée. --sans-pare-feu : ne rien poser.
PARE_FEU_A_CONFIRMER=0
if [ "$NO_FW" = 0 ] && command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then
  say "Pare-feu de la machine"
  # Ancien pare-feu de --vps (SSH et WireGuard seulement) : remplacé par celui-ci. Noms construits
  # avec l'ancien préfixe (deploy/host/unites.sh), que la marque de la copie publiée garde.
  . deploy/host/unites.sh
  systemctl disable --now "$(rtkc_ancien_nom rtkc-hub-pare-feu.service)" >/dev/null 2>&1 || true
  command -v nft >/dev/null 2>&1 && nft delete table inet "${RTKC_ANCIEN_PREFIXE}_hub_host" 2>/dev/null || true
  # L'ancien pare-feu de toutes les installations (<ancien préfixe>-pare-feu*) est repris par
  # « installer » (deploy/pare-feu : PREFIXE_ANCIEN, ANCIENNES_UNITES).
  if [ -t 0 ]; then
    python3 deploy/pare-feu/rtkc-pare-feu --hub "$HUB_DIR" installer \
      || warn "pare-feu non appliqué ; plus tard : sudo python3 $HUB_DIR/deploy/pare-feu/rtkc-pare-feu --hub $HUB_DIR installer"
  else
    if python3 deploy/pare-feu/rtkc-pare-feu --hub "$HUB_DIR" installer --sans-appliquer; then
      PARE_FEU_A_CONFIRMER=1
      warn "installation sans terminal : le pare-feu est installé mais PAS appliqué ; à faire : sudo rtkc-pare-feu appliquer"
    else
      warn "outil du pare-feu non installé"
    fi
  fi
fi

# Bilan de disponibilité après la pose du pare-feu, même si le hub n'a pas répondu.
# Le lanceur conserve sa marque de reprise tant que ce script ne réussit pas.
if [ "$HUB_UP" != 1 ]; then
  docker compose ps --all backoffice >&2 || true
  warn "Le contrôle /health ne confirme pas que le hub et sa base sont disponibles."
  warn "Dans le dossier du hub, consultez le journal avec docker compose logs --tail 30 backoffice"
  die "Installation inachevée. Corrigez la cause, puis relancez la commande d’installation."
fi

# --- 6. Maintenance hebdomadaire ------------------------------------------------------------
# Unités sous leur nom rtkc ; les anciennes unités du même rôle sont retirées au passage, copie
# publiée comprise (deploy/host/unites.sh) ; Alias= de l'ancien nom dans le dépôt seulement.
. deploy/host/unites.sh
rtkc_poser_unite rtkc-hub-maintenance.service <<EOF
[Unit]
Description=RTKC Hub - nettoyage Docker hebdomadaire
After=docker.service
[Service]
Type=oneshot
ExecStart=/usr/bin/docker image prune -f
ExecStart=/usr/bin/docker builder prune -f --filter until=336h
[Install]
Alias=rtkc-hub-maintenance.service
EOF
rtkc_poser_unite rtkc-hub-maintenance.timer <<EOF
[Unit]
Description=RTKC Hub - nettoyage Docker hebdomadaire
[Timer]
OnCalendar=Sun 04:30 $fuseau
Persistent=true
[Install]
WantedBy=timers.target
Alias=rtkc-hub-maintenance.timer
EOF
# Relevé hôte (mises à jour disponibles, bridage, demandes d'action de l'interface Serveur).
# Sauvegarde chiffrée (jalon 10) : inactive tant que data/backup/recipients.txt n'existe pas.
# Veille du hub, chaque minute : ne sonde rien tant qu'aucun canal d'alerte n'est réglé dans .env.
for u in host backup veille; do
  sed -e "s|^Environment=HUB_DIR=.*|Environment=HUB_DIR=$HUB_DIR|" \
      -e "s|^ConditionPathExists=/opt/rtkc-hub/|ConditionPathExists=$HUB_DIR/|" "deploy/host/rtkc-hub-$u.service" \
    | rtkc_poser_unite "rtkc-hub-$u.service"
  sed "s|^OnCalendar=.*|& $fuseau|" "deploy/host/rtkc-hub-$u.timer" | rtkc_poser_unite "rtkc-hub-$u.timer"
done
rtkc_unites_sauvegarde "$HUB_DIR"
mkdir -p data/backup && chmod 700 data/backup
systemctl daemon-reload
systemctl enable rtkc-hub-maintenance.service rtkc-hub-host.service rtkc-hub-backup.service rtkc-hub-veille.service >/dev/null
systemctl enable --now rtkc-hub-maintenance.timer rtkc-hub-host.timer rtkc-hub-backup.timer rtkc-hub-veille.timer rtkc-hub-sauvegarde.path >/dev/null

IP="$(ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src") print $(i+1)}' | head -1)"
HTTP_PORT="$(envget HUB_HTTP_PORT)"
# Cette clé facultative est commentée sur une installation locale.
# Une absence de ligne donne la chaîne vide, une erreur de lecture reste fatale.
HTTP_BIND="$(sed -n 's/^HUB_HTTP_BIND=//p' .env | tail -1)"
NTRIP_PORT="$(grep -E '^CASTER_PORT_PUBLIC=' .env | cut -d= -f2)"
echo
docker compose ps
echo
say "Hub de RTK Community installé"
case "$HTTP_BIND" in
  127.0.0.1:*) echo "  Back-office : tunnel SSH (ssh -L 8080:${HTTP_BIND} <serveur>) puis http://127.0.0.1:8080/ ; ou par WireGuard https://10.88.0.1:8443/ (AC du hub ; 8443 depuis internet : stations seulement)" ;;
  *) echo "  Back-office : http://$(envget HUB_LAN_ADDR | sed 's/^127\..*/127.0.0.1/'):${HTTP_PORT:-80}/ (réseau local seulement)" ;;
esac
if [ -n "$(envget PUBLIC_API_NAME)" ] && case ",$(envget COMPOSE_PROFILES)," in *,public,*) true ;; *) false ;; esac; then
  echo "  Rovers : https://$(envget PUBLIC_API_NAME)/rover — NTRIP en TLS : $(envget PUBLIC_NTRIP_NAME):443"
fi
echo "  Caster NTRIP : ${IP:-<ip>}:${NTRIP_PORT:-2101} (base virtuelle : NEAR)"
if [ -n "$NEW_ADMIN" ] && [ "${ADMIN_SHOWN:-1}" = 1 ]; then
  echo "  Compte : admin / $NEW_ADMIN"
  echo "           (affiché une seule fois et retiré de .env : notez-le ; oublié : docker compose exec backoffice hubctl reset-password admin)"
elif [ -n "$NEW_ADMIN" ]; then
  echo "  Compte : admin, avec le mot de passe que vous venez de choisir"
else
  echo "  Compte : admin (mot de passe défini lors de la première installation)"
fi
if [ "${PARE_FEU_A_CONFIRMER:-0}" = 1 ]; then
  echo "  Pare-feu à activer avec sudo rtkc-pare-feu appliquer"
  echo "  Vérifiez l’accès dans une deuxième session, puis lancez sudo rtkc-pare-feu confirmer dans les deux minutes."
fi
echo "  Mise à jour : sudo ./deploy/update.sh — Journaux : docker compose logs -f"
echo "  Tout arrêter : docker compose --profile meteo-inclus --profile ginan --profile vbs-moteur down"

# --- 7. Serveur météo inclus et moteur du VBS -------------------------------------------------
# Facultatifs et longs à télécharger : en dernier, quand tout le reste est en place et affiché. Un arrêt ici
# (Ctrl-C) ne défait rien ; ce qui manque est réessayé à la prochaine mise à jour.
if [ "$HUB_UP" = 1 ]; then
  say "Serveur météo (facultatif ; l'installation est déjà finie)"
  trap ':' INT # Ctrl-C arrête le téléchargement, pas ce script : il finit normalement
  . deploy/serveur-meteo.sh; meteo_installer timeout --foreground || echo "$METEO_ABSENTE"
  say "Moteur du VBS (facultatif ; l'installation est déjà finie)"
  . tiers/vbsd/installer.sh; vbs_installer timeout --foreground || echo "$VBS_ABSENT"
  say "Ginan (facultatif ; l'installation est déjà finie)"
  . deploy/serveur-ginan.sh; ginan_installer timeout --foreground || echo "$GINAN_ABSENT"
fi
