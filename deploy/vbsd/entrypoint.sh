#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Lanceur du conteneur vbsd (deploy/vbsd/Dockerfile). Il suit la consigne du Hub avec
# supervision.sh et journal.sh : il démarre le moteur quand le Hub le demande et que la paire de
# fichiers de référence correspond à son manifeste, le fait recharger (SIGHUP) quand la génération
# change, l'arrête au repos, et purge le journal à chaque passage, même au repos. Il relance un moteur
# tombé ou qui ne répond plus, et dit au Hub ce qu'il en est dans moteur-etat.json, sans rien des rovers.
#
# Rien du moteur ne va sur la sortie du conteneur : ses lignes peuvent contenir la position des
# rovers. Elles sont rangées dans un fichier par jour UTC tant qu'une durée est réglée, écartées
# sinon. La sortie du conteneur ne porte que les messages du lanceur.
set -eu

BIBLIO=${VBS_LIB_DIR:-/usr/local/lib/vbsd}
. "$BIBLIO/journal.sh"
. "$BIBLIO/supervision.sh"
if [ -r "$BIBLIO/reserve-disque.sh" ]; then
  RTKC_RESERVE_H="$BIBLIO/disque_reserve.h"
  . "$BIBLIO/reserve-disque.sh"
else
  rtkc_place_ok() { return 0; }
fi

CONF=${VBS_CONFIG_DIR:-/etc/vbs}
BIN_DIR=${VBS_BIN_DIR:-/var/lib/vbs/bin}
JOURNAL=${VBS_JOURNAL_DIR:-/var/log/vbsd}
MOTEUR=${VBS_MOTEUR:-/usr/local/bin/vbsd}
CASTER=${VBS_CASTER:-caster:2101}
LISTEN=${VBS_LISTEN:-2102}
ALLOW=${VBS_ALLOW:-10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,127.0.0.1}
TILES=${VBS_TILES:-hex}
EXTRA=${VBS_EXTRA_ARGS:-}
# Secondes entre deux passages (30 au plus) et entre deux démarrages du moteur.
PERIODE=${VBS_PERIODE:-5}
REPRISE=${VBS_REPRISE:-30}
for l_v in "$PERIODE" "$REPRISE"; do
  case "$l_v" in
    '' | *[!0-9]* | 0* | ???*) echo "vbsd : VBS_PERIODE et VBS_REPRISE : entiers de 1 à 99" >&2; exit 2 ;;
  esac
done
# 0 : ne vérifie pas que le moteur répond.
SONDE=${VBS_SONDE:-1}
[ "$PERIODE" -le 30 ] || { echo "vbsd : VBS_PERIODE : 30 secondes au plus" >&2; exit 2; }

# La sortie du conteneur, gardée pour les messages du lanceur : la bibliothèque écarte les deux
# sorties de vbs_appliquer.
exec 4>&1
dire() { printf 'vbsd : %s\n' "$*" >&4; }

l_tmp=$(mktemp -d "${TMPDIR:-/tmp}/vbsd-lanceur.XXXXXX")
l_tube="$l_tmp/journal"
l_etat="$l_tmp/etat"
mkfifo -m 600 "$l_tube"
# Ouvert en lecture et en écriture par le lanceur : le moteur ne voit jamais le tube fermé, même
# pendant le remplacement de l'écrivain.
exec 3<>"$l_tube"

l_pid=       # processus du moteur, vide s'il n'y en a pas
l_gen=       # génération des références prise en compte par le moteur
l_depart=0   # date Unix du dernier démarrage
l_ecrivain=  # processus qui lit le tube
l_mode=      # ecrire ou ecarter
l_dit=       # dernier message répété, pour ne le dire qu'une fois
l_fin=
l_plein=     # « reprise » tant que le journal attend de la place
l_lance=$(date +%s)  # date Unix du départ du lanceur
l_adresse=$(hostname -i 2>/dev/null | tr -cd '0-9a-f.: ' | cut -c1-100) || l_adresse=
l_vu=          # le moteur a répondu depuis son démarrage
l_muet=0       # sondes de suite sans réponse
l_chutes=0     # arrêts non demandés depuis que le Hub demande le moteur
l_code=null    # code de sortie du dernier
l_cause=       # sa cause, un mot de la liste de l_tombe
l_publie=      # dernier état écrit, et sa date
l_publie_le=0

dire_une_fois() {
  [ "$1" = "$l_dit" ] || { l_dit=$1; dire "$1"; }
}

# Le Hub ne prend plus de programme dans ce dossier : la copie laissée par une version d'avant est retirée.
rm -f -- "$BIN_DIR/vbsd" "$BIN_DIR/vbsd.tmp" 2>/dev/null || :

# l_publier CONSIGNE : écrit moteur-etat.json, lu par le Hub, à chaque changement et sinon toutes les 20 s.
l_publier() {
  if l_vivant; then
    l_m=starting
    [ -z "$l_vu" ] || l_m=running
  elif [ "$1" != demande ]; then
    l_m=stopped
  elif [ "$l_chutes" -gt 0 ]; then
    l_m=failed
  else
    l_m=waiting
  fi
  l_t=$(date +%s) || return 1
  l_doc=$(printf '"order":"%s","engine":"%s","started_at":%s,"falls":%s,"exit_code":%s,"cause":"%s","version":"%s","mrtklib":"%s","address":"%s","launched_at":%s' \
    "$1" "$l_m" "$l_depart" "$l_chutes" "$l_code" "$l_cause" "${VBSD_COMMIT:-}" "${MRTKLIB_COMMIT:-}" "$l_adresse" "$l_lance")
  if [ "$l_doc" = "$l_publie" ] && [ $((l_t - l_publie_le)) -ge 0 ] && [ $((l_t - l_publie_le)) -lt 20 ]; then
    return 0
  fi
  if printf '{"schema_version":1,"at":%s,%s}\n' "$l_t" "$l_doc" 2>/dev/null > "$BIN_DIR/.etat.tmp" &&
     mv -f -- "$BIN_DIR/.etat.tmp" "$BIN_DIR/moteur-etat.json" 2>/dev/null; then
    l_publie=$l_doc
    l_publie_le=$l_t
  fi
}

# Range chaque ligne lue dans le fichier du jour. La durée et le jour UTC sont relus dans un petit
# fichier d'état, sans lancer de processus par ligne. Le fichier est rouvert à chaque ligne : rien
# ne reste ouvert quand le journal est désactivé. Les refus de démarrer connus sont notés d'un mot
# pour l_tombe ; les connexions de l_sonder, faites depuis ce conteneur, ne sont pas rangées.
# Entre accolades : « & » donne déjà un processus à part ; un second survivrait à l_ecrivain_arreter.
l_ecrire() {
  umask 027
  while IFS= read -r l_ligne || [ -n "$l_ligne" ]; do
    case "$l_ligne" in
      *' vbsd client ::ffff:127.0.0.1#'*': closed ('*) continue ;;
      *' vbsd cannot listen on port '*': Address already in use') echo port_busy > "$l_tmp/cause" ;;
      *' vbsd cannot listen on port '*': Address family not supported'*) echo no_ipv6 > "$l_tmp/cause" ;;
      *' vbsd cannot listen on port '*) echo cannot_listen > "$l_tmp/cause" ;;
      'vbsd: --coords '*' could not be applied') echo coordinates_refused > "$l_tmp/cause" ;;
      'basecache: '*) echo cache_refused > "$l_tmp/cause" ;;
    esac
    l_j=0
    l_jour=
    read -r l_j l_jour < "$l_etat" || :
    case "$l_j:$l_jour" in
      [1-9]*:[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9])
        printf '%s\n' "$l_ligne" >> "$JOURNAL/vbsd-$l_jour.log" || : ;;
    esac
  done
}

l_ecrivain_arreter() {
  [ -n "$l_ecrivain" ] || return 0
  kill "$l_ecrivain" 2>/dev/null || :
  wait "$l_ecrivain" 2>/dev/null || :
  l_ecrivain=
}

# l_journal JOURS : à zéro, ou sans dossier inscriptible, l'écrivain est arrêté avant de rendre
# la main et les lignes du moteur sont écartées. Jamais de repli vers la sortie du conteneur.
l_journal() {
  l_voulu=ecarter
  l_jours=0
  if [ "$1" != 0 ] && [ -d "$JOURNAL" ] && [ ! -L "$JOURNAL" ] && [ -w "$JOURNAL" ]; then
    # Réserve du disque : le journal attend, le moteur continue.
    if rtkc_place_ok "$JOURNAL" 0 "$l_plein"; then
      l_voulu=ecrire
      l_jours=$1
      [ -z "$l_plein" ] || dire "journal : la place est revenue"
      l_plein=
    else
      [ -n "$l_plein" ] || dire "journal suspendu, $RTKC_PLACE"
      l_plein=reprise
    fi
  fi
  l_auj=$(date -u +%Y-%m-%d) || return 1
  printf '%s %s\n' "$l_jours" "$l_auj" > "$l_etat.tmp" && mv -f "$l_etat.tmp" "$l_etat" || return 1
  if [ "$l_voulu" = "$l_mode" ] && [ -n "$l_ecrivain" ] && kill -0 "$l_ecrivain" 2>/dev/null; then
    return 0
  fi
  l_ecrivain_arreter
  # Zéro jour dans l_etat : les lignes sont lues et écartées.
  l_ecrire <&3 >/dev/null 2>&1 3<&- 4>&- &
  l_ecrivain=$!
  l_mode=$l_voulu
}

# Génération publiée par le Hub, seulement si le manifeste décrit exactement les deux fichiers
# présents (empreintes SHA-256 du cache puis des coordonnées, et empreinte des deux empreintes).
l_generation() (
  l_a=$(sha256sum < "$CONF/base_cache.json") || exit 1
  l_b=$(sha256sum < "$CONF/coordinates.json") || exit 1
  l_a=${l_a%% *}
  l_b=${l_b%% *}
  l_g=$(printf '%s%s' "$l_a" "$l_b" | sha256sum) || exit 1
  l_g=${l_g%% *}
  printf '{"schema_version":1,"generation":"%s","cache_sha256":"%s","coordinates_sha256":"%s"}\n' \
    "$l_g" "$l_a" "$l_b" | cmp -s - "$CONF/reference-manifest.json" || exit 1
  printf '%s\n' "$l_g"
)

l_vivant() { [ -n "$l_pid" ] && kill -0 "$l_pid" 2>/dev/null; }

# Arrêt borné : TERM, cinq secondes au plus, puis KILL.
l_arreter() {
  [ -n "$l_pid" ] || return 0
  if l_vivant; then
    kill -TERM "$l_pid" 2>/dev/null || :
    l_n=0
    while kill -0 "$l_pid" 2>/dev/null && [ "$l_n" -lt 50 ]; do
      sleep 0.1
      l_n=$((l_n + 1))
    done
    if kill -0 "$l_pid" 2>/dev/null; then
      kill -KILL "$l_pid" 2>/dev/null || :
    fi
  fi
  wait "$l_pid" 2>/dev/null || :
  l_pid=
  l_gen=
  l_vu=
  l_muet=0
  dire "moteur arrêté"
}

# l_tombe [CAUSE] : le moteur s'est arrêté sans qu'on le lui demande, ou vient d'être tué parce qu'il ne
# répondait plus. Note son code de sortie et une cause parmi : port_busy, no_ipv6, cannot_listen,
# coordinates_refused, cache_refused, frozen, killed (KILL reçu, souvent la mémoire), crashed (autre signal), exited.
l_tombe() {
  l_code=0
  wait "$l_pid" 2>/dev/null || l_code=$?
  l_pid=
  l_gen=
  l_vu=
  l_muet=0
  l_chutes=$((l_chutes + 1))
  l_cause=${1:-}
  if [ -z "$l_cause" ]; then
    sleep 0.3 # le temps que ses dernières lignes soient lues
    read -r l_cause 2>/dev/null < "$l_tmp/cause" || l_cause=
  fi
  if [ -z "$l_cause" ]; then
    if [ "$l_code" = 137 ]; then l_cause=killed; elif [ "$l_code" -gt 128 ]; then l_cause=crashed; else l_cause=exited; fi
  fi
}

# Le moteur répond-il ? Demande sa table sur son port, trois secondes au plus. Un moteur qui a répondu puis se tait
# trois fois de suite est tué : son port reste ouvert, et le caster attendrait une minute avant de le quitter. Un
# moteur qui n'a jamais répondu est laissé à son démarrage.
l_sonder() {
  [ "$SONDE" != 0 ] || { l_vu=1; return 0; }
  l_src=0
  # shellcheck disable=SC2016
  timeout 3 bash -c 'exec 5<>"/dev/tcp/127.0.0.1/$1" && printf "GET / HTTP/1.0\r\n\r\n" >&5 && read -r l <&5; exit 0' \
    sonde "$LISTEN" >/dev/null 2>&1 3<&- 4>&- </dev/null || l_src=$?
  case "$l_src" in
    1 | 124) ;;
    *) l_vu=1; l_muet=0; return 0 ;;
  esac
  [ -n "$l_vu" ] || return 0
  l_muet=$((l_muet + 1))
  [ "$l_muet" -ge 3 ] || return 0
  dire "moteur sans réponse : il est relancé"
  kill -KILL "$l_pid" 2>/dev/null || :
  l_tombe frozen
}

# Zones (zones.txt, écrit par le Hub) : lues au démarrage du moteur seulement. Le fichier est
# d'abord essayé avec « --zones … --decide ». Refusé, ou moteur sans l'option --zones : le moteur
# démarre sans zones. zones-en-service.txt est la copie que le Hub passe à ses propres décisions,
# zones-etat.txt dit ce qui s'est passé (applied, none, unsupported, unwritable, refused LIGNE).
l_zones() {
  l_zserv="$BIN_DIR/zones-en-service.txt"
  l_zetat="$BIN_DIR/zones-etat.txt"
  l_zok=
  rm -f -- "$l_zserv" "$BIN_DIR/.zones.tmp"
  if [ ! -s "$CONF/zones.txt" ]; then
    echo none > "$l_zetat" 2>/dev/null || :
    return 0
  fi
  if ! cp -f -- "$CONF/zones.txt" "$BIN_DIR/.zones.tmp" 2>/dev/null; then
    echo unwritable > "$l_zetat" 2>/dev/null || :
    dire "zones non appliquées ($BIN_DIR non inscriptible) : grille par défaut partout"
    return 0
  fi
  if l_zerr=$(timeout 20 "$MOTEUR" --cache "$CONF/base_cache.json" --coords "$CONF/coordinates.json" \
    --tiles "$TILES" --zones "$BIN_DIR/.zones.tmp" --decide 45 5 2>&1 >/dev/null 3<&- 4>&- </dev/null); then
    l_zrc=0
  else
    l_zrc=$?
  fi
  if [ "$l_zrc" = 0 ] || [ "$l_zrc" = 2 ]; then
    if mv -f -- "$BIN_DIR/.zones.tmp" "$l_zserv" 2>/dev/null; then
      l_zok=1
      echo applied > "$l_zetat" 2>/dev/null || :
      dire "zones appliquées"
    else
      rm -f -- "$BIN_DIR/.zones.tmp"
      echo unwritable > "$l_zetat" 2>/dev/null || :
      dire "zones non appliquées ($BIN_DIR non inscriptible) : grille par défaut partout"
    fi
    return 0
  fi
  rm -f -- "$BIN_DIR/.zones.tmp"
  l_zl=$(printf '%s\n' "$l_zerr" | grep -- '--zones' | tail -n 1 | cut -c1-300) || l_zl=
  if [ -n "$l_zl" ]; then
    printf 'refused %s\n' "$l_zl" > "$l_zetat" 2>/dev/null || :
    dire "zones refusées par le moteur : grille par défaut partout"
  else
    echo unsupported > "$l_zetat" 2>/dev/null || :
    dire "moteur sans l'option --zones : grille par défaut partout"
  fi
}

# l_demarrer GÉNÉRATION. Le compte de service du Hub (NTRIP_SERVICE_PASSWORD) sert à lire les
# bases réservées aux comptes ; sans mot de passe, lecture sans compte.
l_demarrer() {
  l_g=$1
  l_t=$(date +%s) || return 1
  [ $((l_t - l_depart)) -ge "$REPRISE" ] || return 0
  l_depart=$l_t
  rm -f -- "$l_tmp/cause"
  l_zones
  set --
  if [ -n "${NTRIP_SERVICE_PASSWORD:-}" ]; then
    set -- --user hub-services --password "$NTRIP_SERVICE_PASSWORD"
  fi
  [ -z "$l_zok" ] || set -- "$@" --zones "$l_zserv"
  # VBS_EXTRA_ARGS est découpé en mots, sans développement des jokers.
  set -f
  # shellcheck disable=SC2086
  "$MOTEUR" --cache "$CONF/base_cache.json" --coords "$CONF/coordinates.json" --caster "$CASTER" \
    --listen "$LISTEN" --allow "$ALLOW" --tiles "$TILES" "$@" $EXTRA >&3 2>&1 3>&- 4>&- </dev/null &
  l_pid=$!
  set +f
  l_gen=$l_g
  dire "moteur démarré"
}

# Fonction attendue par supervision.sh. Une consigne répétée reste sans effet.
vbs_appliquer() {
  l_rc=0
  l_journal "$2" || l_rc=1
  if [ "$1" != demande ]; then
    l_arreter || l_rc=1
    l_chutes=0
    l_code=null
    l_cause=
    return "$l_rc"
  fi
  if [ -n "$l_pid" ] && ! l_vivant; then
    l_tombe
    dire "moteur arrêté de lui-même ($l_cause, code $l_code) : nouveau démarrage au plus tôt $REPRISE s après le précédent"
  elif [ -n "$l_pid" ]; then
    l_sonder
  fi
  if ! l_nouvelle=$(l_generation); then
    dire_une_fois "références en cours de publication ou différentes du manifeste : rien n'est pris en compte"
    return "$l_rc"
  fi
  l_dit=
  if [ -z "$l_pid" ]; then
    l_demarrer "$l_nouvelle" || l_rc=1
  elif [ "$l_nouvelle" != "$l_gen" ]; then
    if kill -HUP "$l_pid" 2>/dev/null; then
      l_gen=$l_nouvelle
      dire "références changées : rechargement demandé au moteur"
    else
      l_rc=1
    fi
  fi
  return "$l_rc"
}

trap 'l_fin=1' TERM INT
l_bilan=
l_erreur=
while [ -z "$l_fin" ]; do
  vbs_passage "$CONF" "$JOURNAL" "$MOTEUR" > "$l_tmp/bilan" 2> "$l_tmp/erreur" || :
  l_b=
  l_e=
  read -r l_b < "$l_tmp/bilan" || :
  read -r l_e < "$l_tmp/erreur" || :
  [ "$l_b" = "$l_bilan" ] || { l_bilan=$l_b; [ -z "$l_b" ] || dire "$l_b"; }
  [ "$l_e" = "$l_erreur" ] || { l_erreur=$l_e; [ -z "$l_e" ] || dire "$l_e"; }
  l_publier "${vbs_mode:-repos}" || :
  [ -z "$l_fin" ] || break
  sleep "$PERIODE" 3<&- 4>&- &
  wait "$!" || :
done
l_arreter
l_publier arret || :
l_ecrivain_arreter
rm -rf -- "$l_tmp"
exit 0
