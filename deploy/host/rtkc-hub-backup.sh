#!/bin/bash
# Sauvegarde chiffrée du Hub de RTK Community (jalon 10), côté hôte, chaque nuit (systemd
# rtkc-hub-backup.timer (ancien nom rtkc-hub-backup.timer), root, 03:15 : après la copie de la base faite à 02:30 par le
# conteneur « backup »).
#
# Contenu : copie de la base en service (backups/hub-*.sql.gz), .env, .env.ssr (identifiants des
# fournisseurs SSR, s'il existe), data/tls, clé de signature
# des versions (data/updates/signing.key*), data/wireguard, data/caster-conf (ports du caster
# choisis dans Vigie), data/decipede (hors firmwares), docker-compose.override.yml s'il existe.
# Avec cette archive, un hub remis à neuf reprend ses Stations appairées sans rien changer chez
# elles (tools/essai_sauvegarde_restauration.py). Elle contient des secrets (.env, clés) : seul le
# chiffrement age la protège, la clé privée du propriétaire se garde comme un secret. Archive tar.gz chiffrée par age vers les clés
# publiques du propriétaire (data/backup/recipients.txt) : le hub ne détient jamais la clé qui
# déchiffre, une archive volée ne révèle ni mot de passe ni clé.
#
# Réglages (data/backup/backup.conf, lignes CLÉ=valeur ; un commentaire se met sur sa propre ligne) :
#   BACKUP_DIR=/media/usb/rtkc-hub   copie locale (défaut : backups/chiffrees)
#   BACKUP_REMOTE=nom:chemin              dépôt rclone (configuré par « rclone config »)
#   BACKUP_KEEP=14                        archives gardées de chaque côté
#   BACKUP_DIR_OFFSITE=1                  BACKUP_DIR est sur une autre machine (partage réseau
#                                         monté) : la copie locale compte comme copie hors machine,
#                                         si ce dossier n'est pas sur le disque de ce serveur
#   BACKUP_OFFSITE_MAX_HOURS=72           âge maximal de la dernière copie hors machine avant
#                                         l'alerte du hub (1 à 8760 heures)
# Sans recipients.txt : rien n'est fait (état « non configurée »).
# État (data/host/backup.json, lu par l'agent du serveur) : en plus du résultat, offsite_configured
# (une copie hors machine est réglée), offsite_at_utc (dernière copie hors machine réussie, gardée
# d'une nuit à l'autre) et offsite_max_hours. Le hub en tire l'alerte « sauvegardes seulement sur
# ce serveur » (host:backup:offsite) ; une clé USB branchée sur le serveur ne compte pas.
# Partage réseau ou clé USB non montés, en lecture seule ou pleins : l'archive est rangée dans backups/chiffrees (et envoyée au
# dépôt rclone s'il est réglé), et la passe est dite en échec ; elle n'est jamais annoncée comme
# copie hors machine.
# Relecture : age -d -i clé.txt rtkc-hub-….tar.gz.age | tar xz
set -uo pipefail
HUB_DIR="${HUB_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
cd "$HUB_DIR" || exit 1
CONF=data/backup/backup.conf
RECIP=data/backup/recipients.txt
STATUS=data/host/backup.json
mkdir -p data/host data/backup
umask 077

conf() { [ -f "$CONF" ] && grep -E "^$1=" "$CONF" | tail -1 | cut -d= -f2- | sed -e 's/^"//' -e 's/"$//' || true; }
now() { date -u +%Y-%m-%dT%H:%M:%SZ; }
# Copie hors machine : réglée (dépôt rclone, ou BACKUP_DIR déclaré sur une autre machine) ;
# OFFSITE_OK=1 quand cette passe l'a faite. Seuil de l'alerte du hub : BACKUP_OFFSITE_MAX_HOURS.
OFFSITE_CONF=0; OFFSITE_OK=0
if [ -n "$(conf BACKUP_REMOTE)" ] || [ "$(conf BACKUP_DIR_OFFSITE)" = 1 ]; then OFFSITE_CONF=1; fi
OFFSITE_MAX="$(conf BACKUP_OFFSITE_MAX_HOURS)"; OFFSITE_MAX="${OFFSITE_MAX:-72}"
status() { # ok configured file size local remote error
  python3 - "$STATUS" "$OFFSITE_CONF" "$OFFSITE_OK" "$OFFSITE_MAX" "$@" <<'PY'
import json, os, secrets, sys, datetime
f, off_conf, off_ok, off_max, ok, configured, name, size, local, remote, error = sys.argv[1:12]
now = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
# Dernière copie hors machine réussie : celle de cette passe, sinon celle gardée par la précédente.
# Le dossier appartient à l'agent du serveur (sans privilèges) et ce script tourne en root :
# rien n'est lu ni écrit à travers un lien symbolique posé là.
try:
    with os.fdopen(os.open(f, os.O_RDONLY | os.O_NOFOLLOW)) as ancien:
        before = json.load(ancien).get("offsite_at_utc")
except (OSError, ValueError, AttributeError):
    before = None
try:
    off_max = int(off_max) if 1 <= int(off_max) <= 8760 else 72
except ValueError:
    off_max = 72
etat = {
    "at_utc": now,
    "configured": configured == "1", "ok": ok == "1", "file": name or None,
    "size": int(size or 0), "local": local == "1", "remote": remote == "1", "error": error or None,
    "offsite_configured": off_conf == "1",
    "offsite_at_utc": now if off_ok == "1" else (before if isinstance(before, str) else None),
    "offsite_max_hours": off_max,
}
tmp = f + "." + secrets.token_hex(8) + ".tmp"
with os.fdopen(os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600), "w") as sortie:
    json.dump(etat, sortie)
os.replace(tmp, f)
PY
}
fail() { echo "ÉCHEC : $*" >&2; status 0 1 "${NAME:-}" 0 0 0 "$*"; exit 1; }

# Colonne $1 de findmnt pour le montage qui porte $2. Montages empilés (montage automatique de
# systemd, puis le vrai support) : findmnt donne une ligne par montage, le dernier est celui qui sert.
montage() { findmnt -vno "$1" -T "$2" 2>/dev/null | tail -n 1; }
# Disques (ou source réseau) qui portent un dossier existant, un nom par ligne : partition, LVM ou
# chiffrement sont remontés jusqu'au disque. Rien si le montage est illisible.
disques() {
  local s
  s="$(montage SOURCE "$1")"
  [ -n "$s" ] || return 1
  [ "$(montage FSTYPE "$1")" != zfs ] || s="${s%%/*}"
  case "$s" in
    //*) ;;   # partage Windows : //serveur/partage
    /*)
      lsblk -nsro NAME "$s" 2>/dev/null && return 0
      # La source est un dossier de ce serveur (gocryptfs, bindfs…) : c'est lui qui dit où l'on
      # écrit. Au-delà de quatre étages (ou en boucle) : illisible.
      if [ -d "$s" ]; then
        [ "${2:-0}" -lt 4 ] || return 1
        disques "$s" "$((${2:-0} + 1))"
        return
      fi ;;
  esac
  printf '%s\n' "$s"
}
# Ce qui empêche de se servir du dossier $1, ou rien. Un partage ou une clé absents laissent un
# dossier ordinaire (ou aucun) sur le disque du serveur : écrire là réussirait sans rien protéger.
dossier_refuse() {
  local reel a ici la hub
  reel="$(realpath -m -- "$1")"
  # « /. » : fait monter un partage à montage automatique avant de regarder.
  a="$reel"; while [ ! -d "$a/." ]; do a="$(dirname "$a")"; done
  if [ "$(conf BACKUP_DIR_OFFSITE)" = 1 ]; then
    case "$(montage FSTYPE "$a")" in
      ''|autofs|tmpfs|ramfs|devtmpfs|overlay) ;;
      # Variables, pas de tube vers grep -q : il se ferme au premier nom trouvé, et avec pipefail
      # un même disque passerait alors pour un autre.
      *) ici="$(disques / && disques "$HUB_DIR")" && la="$(disques "$a")" \
           && ! grep -qxF -e "$ici" <<<"$la" && return ;;
    esac
    echo "$1 est sur ce serveur malgré BACKUP_DIR_OFFSITE=1 (partage réseau ou disque non monté ?) : pas de copie hors machine"
    return
  fi
  # Dossier du hub lui-même (réglage par défaut compris) : rien à monter, même si le hub est
  # installé sous /mnt ou /media.
  hub="$(realpath -m -- "$HUB_DIR")"
  case "$reel" in
    "$hub"/*) ;;
    /media/*|/mnt/*|/run/media/*)
      case "$(montage TARGET "$a")" in
        /media|/media/*|/mnt|/mnt/*|/run/media/*) ;;
        *) echo "rien n'est monté sur $1 (clé USB ou partage débranché ?)" ;;
      esac ;;
  esac
}

if ! grep -q '^age1' "$RECIP" 2>/dev/null; then
  echo "sauvegarde chiffrée non configurée : clés publiques age dans $HUB_DIR/$RECIP"
  status 0 0 "" 0 0 0 ""
  exit 0
fi
command -v age >/dev/null || fail "age absent : apt install age"
DIR="$(conf BACKUP_DIR)"; DIR="${DIR:-backups/chiffrees}"
REMOTE="$(conf BACKUP_REMOTE)"
KEEP="$(conf BACKUP_KEEP)"; KEEP="${KEEP:-14}"
case "$KEEP" in ''|*[!0-9]*) fail "BACKUP_KEEP : nombre attendu" ;; esac
[ "$KEEP" -ge 1 ] || fail "BACKUP_KEEP : 1 au moins"
case "$OFFSITE_MAX" in ''|*[!0-9]*) fail "BACKUP_OFFSITE_MAX_HOURS : nombre d'heures attendu (1 à 8760)" ;; esac
if [ "$OFFSITE_MAX" -lt 1 ] || [ "$OFFSITE_MAX" -gt 8760 ]; then fail "BACKUP_OFFSITE_MAX_HOURS : 1 à 8760 heures"; fi
# Dépôt « nom:chemin » seulement : les identifiants restent dans rclone.conf.
if [ -n "$REMOTE" ] && ! [[ "$REMOTE" =~ ^[A-Za-z0-9_.\ -]+:[^,]*$ ]] || [[ "$REMOTE" == -* ]]; then
  fail "BACKUP_REMOTE : « nom:chemin » attendu, sans paramètre ni identifiant"
fi
LOCAL=backups/chiffrees   # repli quand BACKUP_DIR ne peut pas servir
replier() { # raison
  REFUS="$1"; DIR="$LOCAL"
  mkdir -p "$DIR" || fail "$REFUS ; dossier $DIR impossible à créer"
  echo "attention : $REFUS ; archive gardée dans $HUB_DIR/$DIR" >&2
}
REFUS="$(dossier_refuse "$DIR")"
if [ -z "$REFUS" ] && ! mkdir -p "$DIR"; then REFUS="dossier $DIR impossible à créer (clé USB montée ?)"; fi
[ -z "$REFUS" ] || replier "$REFUS"

# Réserve du disque du hub. Une clé ou un partage n'en a pas : il peut être rempli jusqu'au bout.
place_ok() { # dossier octets
  [ -r deploy/reserve-disque.sh ] || return 0
  . deploy/reserve-disque.sh
  [ "$(stat -c %d "$1")" != "$(stat -c %d .)" ] || rtkc_place_ok "$1" "$2"
}

# Copie de la base : la plus récente du conteneur « backup » (moins de 26 h), sinon une copie
# faite ici.
# Une copie reprise est d'abord relue (gzip, fin de pg_dump) : la plus récente peut être une
# copie interrompue (avant une mise à jour ou une restauration), qui partait alors chiffrée à
# la place de la base.
dump_ok() { gzip -t "$1" 2>/dev/null && gunzip -c "$1" | tail -n 5 | grep -q 'PostgreSQL database dump complete'; }
# hub-avant-restauration-* est la base écartée par deploy/restore.sh : jamais reprise. Plus récente
# que la dernière copie (restore.sh la redate après l'échange des bases), elle dit que cette copie
# est aussi celle d'avant : on en refait une.
DUMP="$(ls -1t backups/hub-*.sql.gz 2>/dev/null | grep -v '^backups/hub-avant-restauration-' | head -1)"
ECARTEE="$(ls -1t backups/hub-avant-restauration-*.sql.gz 2>/dev/null | head -1)"
if [ -z "$DUMP" ] || { [ -n "$ECARTEE" ] && ! [ "$DUMP" -nt "$ECARTEE" ]; } || [ -n "$(find "$DUMP" -mmin +1560 2>/dev/null)" ] || ! dump_ok "$DUMP"; then
  # Taille attendue : celle de la dernière copie.
  place_ok backups "$(stat -c %s "$DUMP" 2>/dev/null || echo 0)" || fail "copie de la base non faite : $RTKC_PLACE"
  DUMP="backups/hub-$(date +%Y%m%d-%H%M)-chiffree.sql.gz"
  ${HUB_PG_DUMP:-docker compose exec -T db pg_dump -U hub -d hub --no-owner} | gzip -9 > "$DUMP.tmp" \
    && gzip -t "$DUMP.tmp" && mv "$DUMP.tmp" "$DUMP" || { rm -f "$DUMP.tmp"; fail "copie de la base impossible"; }
fi

LIST="$(mktemp)"; trap 'rm -f "$LIST"' EXIT
{
  echo "$DUMP"
  for f in .env .env.ssr docker-compose.override.yml; do [ -f "$f" ] && echo "$f"; done
  # data/caster-conf : ports d'écoute du caster choisis dans Vigie (bloc balisé de caster.yaml).
  # Sans lui, une installation neuve repart sur 2101 et une Station réglée pour pousser sur 443 ne
  # trouve plus le caster (essai de sauvegarde et restauration).
  for d in data/tls data/wireguard data/caster-conf; do [ -d "$d" ] && find "$d" -type f -size -4M; done
  # Clé privée WireGuard du serveur (hors de data/, posée par install.sh) : sans elle, une
  # restauration sur un autre serveur décroche toutes les stations du tunnel (audit du 8/11).
  [ -f /etc/wireguard/hub-server.key ] && echo /etc/wireguard/hub-server.key
  # Calibrations d'antennes individuelles, non retéléchargeables (l'ANTEX de l'IGS l'est).
  [ -d data/antex ] && find data/antex -maxdepth 1 -type f -name '*.atx' -not -name 'igs20.atx'
  ls -1 data/updates/signing.key* 2>/dev/null
  [ -d data/decipede ] && find data/decipede -type f -size -4M -not -path 'data/decipede/firmware/*'
  [ -f "$RECIP" ] && echo "$RECIP"
  [ -f "$CONF" ] && echo "$CONF"
} | sort -u > "$LIST"
# Fichiers trop gros pour être de la configuration : laissés dehors, mais en le disant.
for d in data/tls data/wireguard data/caster-conf data/decipede; do
  [ -d "$d" ] && find "$d" -type f -not -size -4M -not -path 'data/decipede/firmware/*' \
    -printf 'attention : %p (%s octets) est trop gros, laissé hors de la sauvegarde\n' >&2
done

HOST="$(hostname -s 2>/dev/null | tr -c 'A-Za-z0-9\n' '-' | tr 'A-Z' 'a-z')"
NAME="rtkc-hub-${HOST:-hub}-$(date -u +%Y%m%dT%H%M%SZ).tar.gz.age"
archiver() {
  OUT="$DIR/$NAME"
  place_ok "$DIR" "$(stat -c %s "$DUMP")" || { echo "attention : $RTKC_PLACE" >&2; REFUS="${REFUS:+$REFUS ; }$RTKC_PLACE"; return 1; }
  tar -czf - --files-from="$LIST" | age -R "$RECIP" -o "$OUT.part" && mv "$OUT.part" "$OUT" \
    || { rm -f "$OUT.part"; return 1; }
}
if ! archiver; then
  # Support monté mais en lecture seule ou plein : même repli que s'il manquait.
  [ "$DIR" != "$LOCAL" ] || fail "${REFUS:+$REFUS ; }archive ou chiffrement"
  replier "archive impossible à écrire dans $DIR (support en lecture seule ou plein ?)"
  archiver || fail "$REFUS ; archive ou chiffrement"
fi
# Archive écrite dans un BACKUP_DIR déclaré sur une autre machine : copie hors machine faite.
if [ -z "$REFUS" ] && [ "$(conf BACKUP_DIR_OFFSITE)" = 1 ]; then OFFSITE_OK=1; fi
SIZE=$(stat -c %s "$OUT")
COUNT=$(wc -l < "$LIST")
ours() { grep -E "^rtkc-hub-${HOST:-hub}-[0-9]{8}T[0-9]{6}Z\.tar\.gz\.age$" | sort; }
ls -1 "$DIR" | ours | head -n -"$KEEP" | while read -r old; do rm -f "$DIR/$old"; done

R=0
if [ -n "$REMOTE" ]; then
  RCLONE="${HUB_RCLONE:-rclone}"
  command -v "$RCLONE" >/dev/null || fail "rclone absent : apt install rclone, puis rclone config"
  BASE="${REMOTE%/}"
  timeout 1800 "$RCLONE" copyto "$OUT" "$BASE/$NAME" || fail "envoi vers $BASE${REFUS:+ ; $REFUS}"
  R=1
  OFFSITE_OK=1
  "$RCLONE" lsf --files-only "$BASE" 2>/dev/null | ours | head -n -"$KEEP" | while read -r old; do
    "$RCLONE" deletefile "$BASE/$old" || true
  done
fi
[ "$OFFSITE_CONF" = 1 ] || echo "attention : aucune copie hors de ce serveur (BACKUP_REMOTE ou BACKUP_DIR_OFFSITE=1) ; le hub lève une alerte" >&2
echo "sauvegarde chiffrée : $OUT ($COUNT fichiers, $SIZE octets)${REMOTE:+, envoyée vers $REMOTE}"
if [ -n "$REFUS" ]; then
  echo "ÉCHEC : $REFUS" >&2
  status 0 1 "$NAME" "$SIZE" 1 "$R" "$REFUS"
  exit 1
fi
status 1 1 "$NAME" "$SIZE" 1 "$R" ""
