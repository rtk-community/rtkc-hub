#!/bin/sh
# Sauvegarde quotidienne de PostgreSQL (lancée dans le conteneur « backup »).
# Heure : BACKUP_AT (HH:MM, défaut 02:30) ; conservation : BACKUP_KEEP_DAYS (défaut 14).
# « hub-backup sante » : sonde du conteneur (docker-compose.yml). En erreur si la dernière copie a
# échoué, si /backups ne s'écrit plus, ou si la dernière copie de la nuit a plus de 26 h. L'agent de
# la machine le voit et le hub lève l'alerte « host:container:backup ».
# « hub-backup maintenant » : une copie tout de suite, sans attendre la nuit ; réussie, elle referme
# l'alerte (docker compose exec backup sh /usr/local/bin/hub-backup maintenant).
set -eu
umask 077
DEPART=/tmp/rtkc-backup-depart # 26 h laissées à la copie qui suit un démarrage normal
ECHEC=/backups/.copie-en-echec # gardé avec les copies : une mise à jour recrée le conteneur et vide /tmp
# Copies de la nuit seulement : ni hub-avant-… (mise à jour, restauration), ni hub-…-chiffree.sql.gz.
NUIT='hub-[0-9]???????-????.sql.gz'
if [ "${1:-}" = sante ]; then
  [ -w /backups ] || { echo "/backups non inscriptible"; exit 1; }
  [ ! -e "$ECHEC" ] || { echo "dernière copie en échec"; exit 1; }
  recente=$(find /backups "$DEPART" -maxdepth 1 \( -name "$NUIT" -o -path "$DEPART" \) -mmin -1560 2>/dev/null) || true
  [ -n "$recente" ] || { echo "aucune copie depuis plus de 26 h"; exit 1; }
  exit 0
fi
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
copie() {
  f="/backups/hub-$(date +%Y%m%d-%H%M).sql.gz"
  compressed=$(mktemp /backups/.hub-compressed.XXXXXX)
  # pg_dump compresse lui-même au fil de l'eau (-Z) et écrit le fichier d'un seul jet, en priorité
  # basse. Avant, la copie entière était écrite non compressée (plusieurs Go) puis relue par
  # gzip -9 : deux passages qui saturaient le disque de la base, et les Stations n'avaient plus
  # de réponse du hub à temps (docs/exploitation/coupure-nuit-0230.md).
  # Pas de tube : l'échec de pg_dump n'est pas masqué (sh sans pipefail : une copie vide ou
  # tronquée passait pour valide, puis partait chiffrée). Une copie complète se termine par la
  # ligne « PostgreSQL database dump complete ».
  # 6 h au plus : une copie bloquée (verrou, réseau) ne retient pas les suivantes.
  if $DOUX timeout 6h pg_dump -h db -U hub -d hub --no-owner -Z 6 -f "$compressed" \
     && gzip -t "$compressed" \
     && gunzip -c "$compressed" | tail -n 5 | grep -q 'PostgreSQL database dump complete' \
     && mv -fT "$compressed" "$f"; then
    rm -f "$ECHEC"
    echo "sauvegarde OK : $f ($(du -h "$f" | cut -f1))"
    if ! find /backups -name 'hub-*.sql.gz' -mtime +"$KEEP" -delete; then
      touch "$ECHEC"
      echo "ALERTE : purge des sauvegardes impossible" >&2
      return 1
    fi
  else
    rm -f "$compressed"
    touch "$ECHEC"
    echo "ALERTE : échec de la sauvegarde" >&2
    return 1
  fi
}
if [ "${1:-}" = maintenant ]; then
  copie
  exit
fi
echo "sauvegarde quotidienne à $AT, conservation $KEEP jours"
case "$AT" in
  [01][0-9]:[0-5][0-9]|2[0-3]:[0-5][0-9]) ;;
  *) echo "BACKUP_AT incorrect (HH:MM)" >&2; exit 1 ;;
esac
derniere=$(find /backups -maxdepth 1 -name "$NUIT" | sort | tail -n 1)
if [ -z "$derniere" ]; then
  [ -e "$DEPART" ] || touch "$DEPART"
  echo "aucune copie de la nuit pour l'instant"
elif [ -n "$(find "$derniere" -mmin -1560)" ]; then
  touch "$DEPART" # BACKUP_AT retardé : la prochaine copie peut venir plus de 26 h après celle-ci
  echo "dernière copie de la nuit : $derniere"
else
  # Sans le mot « ALERTE », gardé aux copies en échec (scripts/exercice-restauration.sh l'attend).
  echo "Aucune copie de la nuit depuis plus de 26 h (dernière : $derniere) ; machine ou service" \
    "arrêtés à l'heure de la copie, ou copies en échec ; prochaine copie à $AT" >&2
fi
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
  copie || true
done
