#!/bin/sh
# Sauvegarde quotidienne de PostgreSQL (lancée dans le conteneur « backup »).
# Heure : BACKUP_AT (HH:MM, défaut 02:30) ; conservation : BACKUP_KEEP_DAYS (défaut 14).
set -eu
umask 077
AT="${BACKUP_AT:-02:30}"
KEEP="${BACKUP_KEEP_DAYS:-14}"
mkdir -p /backups
probe=$(mktemp /backups/.write-check.XXXXXX) || {
  echo "ALERTE : /backups non inscriptible" >&2
  exit 1
}
rm -f "$probe"
# La copie passe après tout le reste : processeur en priorité basse, disque en classe « idle »
# quand l'ordonnanceur du disque sait le faire (ionice est sans effet sinon).
DOUX="nice -n 19"
command -v ionice >/dev/null 2>&1 && DOUX="ionice -c 3 $DOUX"
# Réserve du disque : la copie ne remplit jamais le disque de la base (place faite au besoin : faire_place).
RESERVE=${RTKC_RESERVE_SH:-/run/rtkc-reserve.sh}
if [ -r "$RESERVE" ]; then . "$RESERVE"; else rtkc_place_ok() { return 0; }; fi
# pg_dump vers le fichier $1, arrêté si la réserve est entamée en route.
copier() {
  $DOUX pg_dump -h db -U hub -d hub --no-owner -Z 6 -f "$1" &
  copie=$!
  while kill -0 "$copie" 2>/dev/null; do
    if ! rtkc_place_ok /backups; then
      kill "$copie" 2>/dev/null || true
      wait "$copie" 2>/dev/null || true
      echo "ALERTE : sauvegarde arrêtée, $RTKC_PLACE" >&2
      return 1
    fi
    timeout 10 tail -s 0.2 --pid="$copie" -f /dev/null || true
  done
  wait "$copie"
}
entiere() { gzip -t "$1" 2>/dev/null && gunzip -c "$1" | tail -n 5 | grep -q 'PostgreSQL database dump complete'; }
# La place manque : les copies déjà au-delà de la durée réglée partent avant la nouvelle, et elles seules. Les
# deux dernières copies entières restent, même plus vieilles.
faire_place() {
  gardees=0
  ls -1t /backups/hub-*.sql.gz 2>/dev/null | while IFS= read -r vieille; do
    if [ "$gardees" -lt 2 ] && entiere "$vieille"; then
      gardees=$((gardees + 1))
    elif [ "$gardees" -ge 2 ] && [ -n "$(find "$vieille" -mtime +"$KEEP" 2>/dev/null)" ]; then
      rm -f "$vieille" && echo "place : copie de plus de $KEEP jours effacée ($vieille)"
    fi
  done
}
echo "sauvegarde quotidienne à $AT, conservation $KEEP jours"
while true; do
  now=$(date +%s)
  # Le passage à l'heure d'été peut supprimer le prochain créneau.
  if ! next=$(date -d "today $AT" +%s 2>/dev/null) || [ "$next" -le "$now" ]; then
    next=$(date -d "tomorrow $AT" +%s 2>/dev/null) || next=$((now + 86400))
  fi
  sleep $((next - now))
  f="/backups/hub-$(date +%Y%m%d-%H%M).sql.gz"
  # Taille attendue : celle de la dernière copie.
  derniere=$(ls -1t /backups/hub-*.sql.gz 2>/dev/null | head -n 1)
  taille=0
  [ -z "$derniere" ] || taille=$(stat -c %s "$derniere" 2>/dev/null || echo 0)
  rtkc_place_ok /backups "$taille" || faire_place
  if ! rtkc_place_ok /backups "$taille"; then
    touch /tmp/rtkc-backup-failed
    echo "ALERTE : sauvegarde non faite, $RTKC_PLACE" >&2
    continue
  fi
  compressed=$(mktemp /backups/.hub-compressed.XXXXXX)
  # pg_dump compresse lui-même au fil de l'eau (-Z) et écrit le fichier d'un seul jet, en priorité
  # basse. Avant, la copie entière était écrite non compressée (plusieurs Go) puis relue par
  # gzip -9 : deux passages qui saturaient le disque de la base, et les Stations n'avaient plus
  # de réponse du hub à temps (docs/exploitation/coupure-nuit-0230.md).
  # Pas de tube : l'échec de pg_dump n'est pas masqué (sh sans pipefail : une copie vide ou
  # tronquée passait pour valide, puis partait chiffrée). Une copie complète se termine par la
  # ligne « PostgreSQL database dump complete ».
  if copier "$compressed" \
     && gzip -t "$compressed" \
     && gunzip -c "$compressed" | tail -n 5 | grep -q 'PostgreSQL database dump complete' \
     && mv -fT "$compressed" "$f"; then
    rm -f /tmp/rtkc-backup-failed
    echo "sauvegarde OK : $f ($(du -h "$f" | cut -f1))"
    if ! find /backups -name 'hub-*.sql.gz' -mtime +"$KEEP" -delete; then
      touch /tmp/rtkc-backup-failed
      echo "ALERTE : purge des sauvegardes impossible" >&2
    fi
  else
    rm -f "$compressed"
    touch /tmp/rtkc-backup-failed
    echo "ALERTE : échec de la sauvegarde" >&2
  fi
done
