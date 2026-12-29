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
echo "sauvegarde quotidienne à $AT, conservation $KEEP jours"
case "$AT" in
  [01][0-9]:[0-5][0-9]|2[0-3]:[0-5][0-9]) ;;
  *) echo "BACKUP_AT incorrect (HH:MM)" >&2; exit 1 ;;
esac
dernier=
while true; do
  now=$(date +%s)
  # Démarrage le jour du saut de printemps. Si l'heure demandée
  # n'existe pas, avancer au créneau de l'heure suivante.
  if ! next=$(date -d "today $AT" +%s 2>/dev/null); then
    h=${AT%:*}
    next=$(date -d "today $((${h#0} + 1)):${AT#*:}" +%s 2>/dev/null) || next=0
  fi
  # En automne, la deuxième occurrence d'une heure appartient au même jour.
  if [ "$dernier" = "$(date +%F)" ] || [ "$next" -le "$now" ]; then
    next=$(date -d "tomorrow $AT" +%s 2>/dev/null) || next=$((now + 86400))
  fi
  sleep $((next - now))
  jour=$(date +%F)
  if [ "$jour" = "$dernier" ]; then continue; fi
  dernier=$jour
  f="/backups/hub-$(date +%Y%m%d-%H%M).sql.gz"
  # Après un redémarrage pendant l'heure répétée, garder la première copie complète.
  if [ ! -L "$f" ] && [ -f "$f" ] && gzip -t "$f" 2>/dev/null \
     && gunzip -c "$f" | tail -n 5 | grep -q 'PostgreSQL database dump complete'; then
    echo "sauvegarde déjà réalisée : $f"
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
  if $DOUX pg_dump -h db -U hub -d hub --no-owner -Z 6 -f "$compressed" \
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
