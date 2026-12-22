#!/bin/bash
# Sauvegarde chiffrée du Hub de RTK Community (jalon 10), côté hôte, chaque nuit (systemd
# rtkc-hub-backup.timer (ancien nom rtkc-hub-backup.timer), root, 03:15 : après la copie de la base faite à 02:30 par le
# conteneur « backup »).
#
# Contenu : dernière copie de la base (backups/hub-*.sql.gz), .env, data/tls, clé de signature
# des versions (data/updates/signing.key*), data/wireguard, data/caster-conf (ports du caster
# choisis dans Vigie), data/decipede (hors firmwares), docker-compose.override.yml s'il existe.
# Avec cette archive, un hub remis à neuf reprend ses Stations appairées sans rien changer chez
# elles (tools/essai_sauvegarde_restauration.py). Elle contient des secrets (.env, clés) : seul le
# chiffrement age la protège, la clé privée du propriétaire se garde comme un secret. Archive tar.gz chiffrée par age vers les clés
# publiques du propriétaire (data/backup/recipients.txt) : le hub ne détient jamais la clé qui
# déchiffre, une archive volée ne révèle ni mot de passe ni clé.
#
# Réglages (data/backup/backup.conf, lignes CLÉ=valeur) :
#   BACKUP_DIR=/media/usb/rtkc-hub   copie locale (défaut : backups/chiffrees)
#   BACKUP_REMOTE=nom:chemin              dépôt rclone (configuré par « rclone config »)
#   BACKUP_KEEP=14                        archives gardées de chaque côté
# Sans recipients.txt : rien n'est fait (état « non configurée »).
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
status() { # ok configured file size local remote error
  python3 - "$STATUS" "$@" <<'PY'
import json, sys, datetime
f, ok, configured, name, size, local, remote, error = sys.argv[1:9]
json.dump({
    "at_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    "configured": configured == "1", "ok": ok == "1", "file": name or None,
    "size": int(size or 0), "local": local == "1", "remote": remote == "1", "error": error or None,
}, open(f + ".tmp", "w"))
import os; os.replace(f + ".tmp", f)
PY
}
fail() { echo "ÉCHEC : $*" >&2; status 0 1 "${NAME:-}" 0 0 0 "$*"; exit 1; }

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
# Dépôt « nom:chemin » seulement : les identifiants restent dans rclone.conf.
if [ -n "$REMOTE" ] && ! [[ "$REMOTE" =~ ^[A-Za-z0-9_.\ -]+:[^,]*$ ]] || [[ "$REMOTE" == -* ]]; then
  fail "BACKUP_REMOTE : « nom:chemin » attendu, sans paramètre ni identifiant"
fi
mkdir -p "$DIR" || fail "dossier $DIR (clé USB montée ?)"

# Copie de la base : la plus récente du conteneur « backup » (moins de 26 h), sinon une copie
# faite ici.
# Une copie reprise est d'abord relue (gzip, fin de pg_dump) : la plus récente peut être une
# copie interrompue (avant une mise à jour ou une restauration), qui partait alors chiffrée à
# la place de la base.
dump_ok() { gzip -t "$1" 2>/dev/null && gunzip -c "$1" | tail -n 5 | grep -q 'PostgreSQL database dump complete'; }
DUMP="$(ls -1t backups/hub-*.sql.gz 2>/dev/null | head -1)"
if [ -z "$DUMP" ] || [ -n "$(find "$DUMP" -mmin +1560 2>/dev/null)" ] || ! dump_ok "$DUMP"; then
  DUMP="backups/hub-$(date +%Y%m%d-%H%M)-chiffree.sql.gz"
  ${HUB_PG_DUMP:-docker compose exec -T db pg_dump -U hub -d hub --no-owner} | gzip -9 > "$DUMP.tmp" \
    && gzip -t "$DUMP.tmp" && mv "$DUMP.tmp" "$DUMP" || { rm -f "$DUMP.tmp"; fail "copie de la base impossible"; }
fi

LIST="$(mktemp)"; trap 'rm -f "$LIST"' EXIT
{
  echo "$DUMP"
  for f in .env docker-compose.override.yml; do [ -f "$f" ] && echo "$f"; done
  # data/caster-conf : ports d'écoute du caster choisis dans Vigie (bloc balisé de caster.yaml).
  # Sans lui, une installation neuve repart sur 2101 et une Station réglée pour pousser sur 443 ne
  # trouve plus le caster (essai de sauvegarde et restauration).
  for d in data/tls data/wireguard data/caster-conf; do [ -d "$d" ] && find "$d" -type f -size -4M; done
  # Clé privée WireGuard du serveur (hors de data/, posée par install.sh) : sans elle, une
  # restauration sur un autre serveur décroche toutes les stations du tunnel (audit du 8/11).
  [ -f /etc/wireguard/hub-server.key ] && echo /etc/wireguard/hub-server.key
  # Calibrations d'antennes individuelles, non retéléchargeables (l'ANTEX de l'IGS l'est).
  [ -d data/antex ] && find data/antex -maxdepth 1 -type f -name '*.atx' -not -name 'igs20.atx' -size -16M
  ls -1 data/updates/signing.key* 2>/dev/null
  [ -d data/decipede ] && find data/decipede -type f -size -4M -not -path 'data/decipede/firmware/*'
  [ -f "$RECIP" ] && echo "$RECIP"
  [ -f "$CONF" ] && echo "$CONF"
} | sort -u > "$LIST"

HOST="$(hostname -s 2>/dev/null | tr -c 'A-Za-z0-9\n' '-' | tr 'A-Z' 'a-z')"
NAME="rtkc-hub-${HOST:-hub}-$(date -u +%Y%m%dT%H%M%SZ).tar.gz.age"
OUT="$DIR/$NAME"
tar -czf - --files-from="$LIST" | age -R "$RECIP" -o "$OUT.part" || { rm -f "$OUT.part"; fail "archive ou chiffrement"; }
mv "$OUT.part" "$OUT"
SIZE=$(stat -c %s "$OUT")
COUNT=$(wc -l < "$LIST")
ours() { grep -E "^rtkc-hub-${HOST:-hub}-[0-9]{8}T[0-9]{6}Z\.tar\.gz\.age$" | sort; }
ls -1 "$DIR" | ours | head -n -"$KEEP" | while read -r old; do rm -f "$DIR/$old"; done

R=0
if [ -n "$REMOTE" ]; then
  RCLONE="${HUB_RCLONE:-rclone}"
  command -v "$RCLONE" >/dev/null || fail "rclone absent : apt install rclone, puis rclone config"
  BASE="${REMOTE%/}"
  timeout 1800 "$RCLONE" copyto "$OUT" "$BASE/$NAME" || fail "envoi vers $BASE"
  R=1
  "$RCLONE" lsf --files-only "$BASE" 2>/dev/null | ours | head -n -"$KEEP" | while read -r old; do
    "$RCLONE" deletefile "$BASE/$old" || true
  done
fi
echo "sauvegarde chiffrée : $OUT ($COUNT fichiers, $SIZE octets)${REMOTE:+, envoyée vers $REMOTE}"
status 1 1 "$NAME" "$SIZE" 1 "$R" ""
