#!/bin/sh
# Premier démarrage : le back-office n'a pas encore généré sourcetable.dat, source.auth et blocklist.
# On pose une version minimale (en-tête + compte admin) pour que le caster démarre ; le
# back-office la remplace ensuite et recharge le caster par son API.
# Un fichier de generated/ n'est remplacé que par un fichier entièrement écrit et relu. Si l'écriture
# échoue (disque plein), le caster démarre avec le dernier fichier complet et le journal le dit.
set -eu
GEN=/etc/rtkc/generated

# $1 : fichier de generated/ ; $2 : raison. Garde le fichier en place ; sans lui, démarrage refusé.
garder() {
  if [ ! -f "$GEN/$1" ]; then
    echo "caster : démarrage refusé, $1 n'existe pas encore et n'a pas pu être créé ($2). Vérifier la place libre et les droits de $GEN" >&2
    exit 1
  fi
  echo "caster : $1 non mis à jour ($2), démarrage avec le dernier fichier complet. Vérifier la place libre, puis redémarrer le caster" >&2
  if [ "$1" = source.auth ]; then
    echo "caster : un compte de base retiré ou un mot de passe changé que le hub n'a pas encore pu écrire dans source.auth garde son ancien accès" >&2
  fi
}
# $1 : fichier de generated/ ; $2 : contenu, sans la dernière fin de ligne ; $3, facultatif : numéro
# d'inode du fichier dont vient ce contenu. Droits et propriétaire de l'ancien fichier gardés.
# Rend 1 si l'ancien fichier est gardé.
remplacer() {
  rm -f "$GEN/$1.tmp" || :
  if [ -f "$GEN/$1" ] && printf '%s\n' "$2" | cmp -s - "$GEN/$1"; then
    return 0
  fi
  # Entre parenthèses : une écriture arrêtée par le système n'arrête pas ce script.
  if ! (printf '%s\n' "$2" > "$GEN/$1.tmp") || ! sync "$GEN/$1.tmp" \
    || ! printf '%s\n' "$2" | cmp -s - "$GEN/$1.tmp"; then
    rm -f "$GEN/$1.tmp" || :
    garder "$1" "écriture incomplète"
    return 1
  fi
  if [ -f "$GEN/$1" ]; then
    chown --reference="$GEN/$1" "$GEN/$1.tmp" 2> /dev/null || : # sans effet hors de root
    chmod --reference="$GEN/$1" "$GEN/$1.tmp" || :
  fi
  # Le hub vient de publier ce fichier : sa liste est la bonne, l'ancienne ne doit pas la recouvrir.
  if [ -n "${3:-}" ] && [ "$(stat -c %i "$GEN/$1")" != "$3" ]; then
    rm -f "$GEN/$1.tmp" || :
    echo "caster : $1 publié par le hub pendant le démarrage, gardé tel quel" >&2
    return 0
  fi
  if ! mv -f "$GEN/$1.tmp" "$GEN/$1"; then
    rm -f "$GEN/$1.tmp" || :
    garder "$1" "remplacement refusé"
    return 1
  fi
}

# Adresse du frontal de confiance (<préfixe>.2). On la déduit du seul réseau /29 où ce
# conteneur a l'adresse <préfixe>.4 (docker-compose : FRONTAL_SUBNET_PREFIX, défaut
# 172.31.254). Aucun /29 de ce genre : on garde 172.31.254.2, le comportement historique.
# Deux réseaux candidats : on refuse de démarrer plutôt que de choisir le mauvais proxy.
# FRONTAL_ROUTE_FILE et FRONTAL_TRIE_FILE ne servent qu'aux essais ; en service, /proc.
# Trois octets, sans zéro en tête, dans une plage RFC 1918. 8.8.8 et 999.1.1 sont refusés.
frontal_prefix_prive() {
  pfx=$1
  case "$pfx" in
    *.*.*) ;;
    *) return 1 ;;
  esac
  case "$pfx" in
    *[!0-9.]*|*.*.*.*) return 1 ;;
  esac
  p1=${pfx%%.*}
  rest=${pfx#*.}
  p2=${rest%%.*}
  p3=${rest#*.}
  case "$p3" in
    *.*) return 1 ;;
  esac
  for n in "$p1" "$p2" "$p3"; do
    case "$n" in
      ''|*[!0-9]*|0[0-9]*) return 1 ;;
    esac
    if [ "$n" -gt 255 ]; then
      return 1
    fi
  done
  if [ "$p1" -eq 10 ]; then
    return 0
  fi
  if [ "$p1" -eq 192 ] && [ "$p2" -eq 168 ]; then
    return 0
  fi
  if [ "$p1" -eq 172 ] && [ "$p2" -ge 16 ] && [ "$p2" -le 31 ]; then
    return 0
  fi
  return 1
}
detect_frontal_proxy() {
  # Compose passe le préfixe : c'est la même valeur que l'adresse .4 du conteneur.
  # On ne devine plus 172.31.254.2 quand cette variable est posée.
  prefix=${FRONTAL_SUBNET_PREFIX:-}
  if [ -n "$prefix" ]; then
    if ! frontal_prefix_prive "$prefix"; then
      echo "caster : FRONTAL_SUBNET_PREFIX hors plage privée ou illisible" >&2
      return 1
    fi
    printf '%s\n' "${prefix}.2"
    return 0
  fi
  route=${FRONTAL_ROUTE_FILE:-/proc/net/route}
  trie=${FRONTAL_TRIE_FILE:-/proc/net/fib_trie}
  if [ ! -r "$route" ] || [ ! -r "$trie" ]; then
    echo "caster : tables de routage illisibles, proxy historique 172.31.254.2" >&2
    echo "172.31.254.2"
    return 0
  fi
  locals=""
  ip=""
  while IFS= read -r line; do
    case "$line" in
      *"|-- "*)
        ip=${line##*|-- }
        ip=${ip%%[[:space:]]*}
        ;;
      *"/32 host LOCAL"*)
        [ -n "$ip" ] && locals="$locals $ip"
        ip=""
        ;;
    esac
  done < "$trie"
  found=""
  while read -r _iface dest _gw _flags _ref _use _metric mask _; do
    case "$mask" in
      [Ff]8[Ff][Ff][Ff][Ff][Ff][Ff]) ;;
      *) continue ;;
    esac
    case "$dest" in
      [0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]) ;;
      *) continue ;;
    esac
    o1=$((0x$(printf '%s' "$dest" | cut -c7-8)))
    o2=$((0x$(printf '%s' "$dest" | cut -c5-6)))
    o3=$((0x$(printf '%s' "$dest" | cut -c3-4)))
    o4=$((0x$(printf '%s' "$dest" | cut -c1-2)))
    # Le schéma du hub est <préfixe>.0/29. Un autre alignement n'est pas le nôtre.
    [ "$o4" -eq 0 ] || continue
    mine="${o1}.${o2}.${o3}.4"
    match=0
    for x in $locals; do
      [ "$x" = "$mine" ] && match=1
    done
    [ "$match" -eq 1 ] || continue
    cand="${o1}.${o2}.${o3}.2"
    if [ -n "$found" ] && [ "$found" != "$cand" ]; then
      echo "caster : plusieurs réseaux /29 en .4, proxy de confiance indéterminé" >&2
      return 1
    fi
    found=$cand
  done < "$route"
  if [ -n "$found" ]; then
    printf '%s\n' "$found"
  else
    echo "caster : aucun réseau /29 en .4, proxy historique 172.31.254.2" >&2
    printf '%s\n' "172.31.254.2"
  fi
}
if [ ! -s "$GEN/sourcetable.dat" ]; then
  echo "caster : sourcetable initiale (en attente du back-office)"
  contenu=$(cat /etc/rtkc/sourcetable.header)
  remplacer sourcetable.dat "$contenu" || :
fi
# Compte d'administration : toujours celui de l'environnement (.env), même si source.auth existe
# déjà. Sans cela, un changement de MAPI_PASSWORD laissait l'ancien mot de passe au caster, et le
# back-office (qui a le nouveau) recevait 401 jusqu'au redémarrage suivant du caster.
: "${MAPI_PASSWORD:?MAPI_PASSWORD manquant}"
umask 027
U="${MAPI_USER:-admin}"
comptes='' inode='' lu=0
if [ -e "$GEN/source.auth" ]; then
  inode=$(stat -c %i "$GEN/source.auth")
  # Code 1 de grep : aucun autre compte, liste vide voulue. Au-delà : lecture en échec.
  comptes=$(grep -a -v "^$U:$U:" "$GEN/source.auth") || lu=$?
fi
if [ "$lu" -le 1 ]; then
  remplacer source.auth "$(printf '%s\n' "$U:$U:$MAPI_PASSWORD" ${comptes:+"$comptes"})" "$inode" || :
else
  garder source.auth "lecture impossible, code $lu"
fi
# Un fichier vide est un choix (aucune règle) : seul un fichier absent est créé.
if [ ! -e "$GEN/blocklist" ]; then
  contenu=$(cat /etc/rtkc/blocklist)
  remplacer blocklist "$contenu" || :
fi
# Comptes des rovers (caster C23 seulement, rover_auth_file de caster.yaml) : tant que le hub
# n'a pas écrit rover.auth, accès ouvert à tous comme avant (« public:* », comme Centipède). Le hub
# le remplace dès son premier passage (Rovers > Comptes NTRIP) ; un fichier déjà écrit est gardé.
if grep -q '^rover_auth_file:' /etc/rtkc/caster.yaml && [ ! -e "$GEN/rover.auth" ]; then
  echo "caster : rover.auth initial, accès ouvert (en attente du back-office)"
  remplacer rover.auth '# Accès ouvert en attendant le Hub de RTK Community (deploy/caster/entrypoint.sh).
public:*' || :
fi
# Bloc des ports d'écoute réglé depuis le hub (Réseau › Réglages du caster) : le hub réécrit le bloc
# balisé d'une copie de caster.yaml (CASTER_CONF_YAML, dossier data/caster-conf monté en lecture
# seule ici et en écriture chez le hub, docs/hub-c/caster-reglages.md). Seul ce bloc est repris : le
# reste vient toujours du caster.yaml du dépôt, pour qu'une mise à jour du dépôt s'applique. Copie
# absente (installation pas encore mise à jour), illisible, ou balises absentes ou en double dans
# l'un des deux fichiers : caster.yaml du dépôt tel quel.
DEBUT_HUB='# début : géré par le hub'
FIN_HUB='# fin : géré par le hub'
balises_ok() { # $1 : fichier ; vrai si les deux balises y sont une fois chacune, dans l'ordre
  awk -v d="$DEBUT_HUB" -v f="$FIN_HUB" '
    $0 == d { nd++; if (!ld) ld = NR }
    $0 == f { nf++; if (!lf) lf = NR }
    END { exit !(nd == 1 && nf == 1 && ld < lf) }' "$1"
}
caster_yaml_effectif() {
  conf=${CASTER_CONF_YAML:-/etc/rtkc/caster-conf/caster.yaml}
  depot=${CASTER_YAML_DEPOT:-/etc/rtkc/caster.yaml} # autre chemin : essais seulement
  if [ ! -r "$conf" ]; then
    cat "$depot"
    return
  fi
  if ! balises_ok "$depot" || ! balises_ok "$conf"; then
    echo "caster : balises « géré par le hub » absentes ou en double, ports du dépôt gardés" >&2
    cat "$depot"
    return
  fi
  echo "caster : ports d'écoute réglés depuis le hub (${conf})" >&2
  awk -v d="$DEBUT_HUB" -v f="$FIN_HUB" -v conf="$conf" '
    BEGIN {
      dans = 0
      while ((getline l < conf) > 0) {
        if (l == d) { dans = 1; continue }
        if (l == f) { dans = 0; continue }
        if (dans) bloc = bloc l "\n"
      }
      close(conf)
    }
    $0 == d { print; printf "%s", bloc; saute = 1; next }
    $0 == f { saute = 0 }
    !saute { print }' "$depot"
}
# Configuration effective : caster.yaml, plus le bloc VBS quand le service vbsd est activé.
# Le bloc est entre deux balises : le back-office le réécrit (ou le vide) quand on allume ou éteint
# le VBS dans Vigie (Réseau › VBS), puis recharge le caster, sans le redémarrer
# (c/rtkc-hub/src/castercfg.c, caster_yaml_vbs). VBS_ENABLE ne donne que l'état au démarrage.
# Au démarrage, le dépôt donne l'avance. Le Hub réapplique ensuite son éventuel réglage.
caster_yaml_complet() {
  caster_yaml_effectif || return
  echo
  echo '# début : bloc VBS géré par le hub'
  if [ "${VBS_ENABLE:-0}" = "1" ] && [ -s /etc/rtkc/caster-vbs.yaml ]; then
    sed -e "s/^\(    vbs_mountpoint: *\).*/\1${VBS_MOUNTPOINT:-VBS}/" /etc/rtkc/caster-vbs.yaml || return
  fi
  echo '# fin : bloc VBS géré par le hub'
}
yaml=$(caster_yaml_complet) || yaml=''
# Le fichier monté porte l'adresse historique. On ne réécrit que cette ligne, et seulement
# si le réseau vu n'est pas celui d'origine : un trusted_http_proxy modifié à la main est laissé.
proxy=$(detect_frontal_proxy)
case "$proxy" in
  *.*.*.*) ;;
  *) echo "caster : proxy de confiance illisible" >&2; exit 1 ;;
esac
if [ "$proxy" != "172.31.254.2" ]; then
  if printf '%s\n' "$yaml" | grep '^  - 172\.31\.254\.2/32$' > /dev/null; then
    yaml=$(printf '%s\n' "$yaml" | sed "s|^  - 172\\.31\\.254\\.2/32\$|  - ${proxy}/32|")
  else
    echo "caster : frontal détecté en ${proxy}, trusted_http_proxy historique absent : ligne laissée" >&2
  fi
fi
if [ -z "$yaml" ]; then
  garder caster.yaml "configuration du dépôt illisible"
elif remplacer caster.yaml "$yaml"; then
  echo "caster : proxy de confiance ${proxy}/32"
fi
exec "$@"
