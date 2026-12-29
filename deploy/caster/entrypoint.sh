#!/bin/sh
# Premier démarrage : le back-office n'a pas encore généré sourcetable.dat, source.auth et blocklist.
# On pose une version minimale (en-tête + compte admin) pour que le caster démarre ; le
# back-office la remplace ensuite et recharge le caster par son API.
# Un fichier de generated/ n'est remplacé que par un fichier entièrement écrit et relu. Si l'écriture
# échoue (disque plein), le caster démarre avec le dernier fichier complet et le journal le dit.
# Un fichier vide n'est jamais un choix : le hub écrit toujours un en-tête. C'est un reste, à refaire.
set -eu
GEN=/etc/rtkc/generated
# Programme qui peut vérifier caster.yaml avant sa mise en place (commande de l'image : caster -c …).
controle=''
if [ "${2:-}" = -c ]; then controle=$1; fi

# $1 : fichier de generated/ ; $2 : raison ; $3, facultatif : conseil. Garde le fichier en place ;
# sans lui, ou s'il est vide, démarrage refusé.
garder() {
  conseil=${3:-"Vérifier la place libre et les droits de $GEN"}
  if [ ! -e "$GEN/$1" ]; then
    echo "caster : démarrage refusé, $1 n'existe pas encore et n'a pas pu être créé ($2). $conseil" >&2
    exit 1
  elif [ ! -s "$GEN/$1" ]; then
    echo "caster : démarrage refusé, $1 est vide et n'a pas pu être refait ($2). $conseil" >&2
    exit 1
  fi
  echo "caster : $1 non mis à jour ($2), démarrage avec le dernier fichier complet. $conseil, puis redémarrer le caster" >&2
  if [ "$1" = source.auth ]; then
    echo "caster : un compte de base retiré ou un mot de passe changé que le hub n'a pas encore pu écrire dans source.auth garde son ancien accès" >&2
  fi
}
# État d'un fichier (inode, taille, date), vide s'il est absent : change à chaque publication du hub.
etat() { if [ -e "$1" ]; then stat -c '%i %s %y' "$1" || echo illisible; fi; }
garder_hub() {
  rm -f "$GEN/$1.tmp" "$GEN/$1.ancien" || :
  echo "caster : $1 publié par le hub pendant le démarrage, gardé tel quel" >&2
}
# $1 : fichier de generated/ ; $2 : contenu, sans la dernière fin de ligne ; $3, facultatif : état du
# fichier vu au départ (vide : absent). Avec $3, un fichier publié entre-temps par le hub n'est jamais
# recouvert. Droits et propriétaire de l'ancien fichier gardés. Rend 1 si l'ancien fichier est gardé.
remplacer() {
  # Jamais réécrit sur place : après un arrêt brutal, ce nom peut être un lien vers le fichier en service.
  rm -f "$GEN/$1.tmp" || :
  if [ -e "$GEN/$1.tmp" ]; then
    garder "$1" "ancien fichier provisoire impossible à retirer"
    return 1
  fi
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
  if [ "$1" = caster.yaml ] && [ -n "${controle:-}" ] \
    && ! "$controle" -c "$GEN/$1.tmp" --check --yaml-seul > /dev/null; then
    rm -f "$GEN/$1.tmp" || :
    garder "$1" "configuration refusée par le caster" "Vérifier deploy/caster/caster.yaml"
    return 1
  fi
  if [ -f "$GEN/$1" ]; then
    chown --reference="$GEN/$1" "$GEN/$1.tmp" 2> /dev/null || : # sans effet hors de root
    chmod --reference="$GEN/$1" "$GEN/$1.tmp" || :
  fi
  if [ -z "${3+x}" ]; then
    if ! mv -f "$GEN/$1.tmp" "$GEN/$1"; then
      rm -f "$GEN/$1.tmp" || :
      garder "$1" "remplacement refusé"
      return 1
    fi
    return 0
  fi
  if [ "$(etat "$GEN/$1")" != "$3" ]; then
    garder_hub "$1"
    return 0
  fi
  # L'ancien fichier est écarté, puis contrôlé : s'il a changé, c'est celui du hub et il est remis.
  # « ln » ne remplace jamais un nom déjà pris : ce que le hub publie entre-temps reste en place.
  if [ -n "$3" ]; then
    if ! mv -f "$GEN/$1" "$GEN/$1.ancien"; then
      rm -f "$GEN/$1.tmp" || :
      garder "$1" "remplacement refusé"
      return 1
    fi
    if [ "$(etat "$GEN/$1.ancien")" != "$3" ]; then
      remettre "$1"
      garder_hub "$1"
      return 0
    fi
  fi
  if ln "$GEN/$1.tmp" "$GEN/$1"; then
    rm -f "$GEN/$1.tmp" "$GEN/$1.ancien" || :
  elif [ -s "$GEN/$1" ]; then
    garder_hub "$1"
  else
    remettre "$1"
    rm -f "$GEN/$1.tmp" || :
    garder "$1" "remplacement refusé"
    return 1
  fi
}
# Remet un fichier écarté par « remplacer », sauf si le hub en a publié un autre.
remettre() {
  if [ -e "$GEN/$1.ancien" ]; then
    if [ ! -e "$GEN/$1" ] && ! ln "$GEN/$1.ancien" "$GEN/$1" && [ ! -e "$GEN/$1" ]; then
      echo "caster : démarrage refusé, $1 n'a pas pu être remis depuis $1.ancien. Vérifier la place libre et les droits de $GEN" >&2
      exit 1
    fi
    rm -f "$GEN/$1.ancien" || :
  fi
}
# $1 : fichier. Vrai s'il est absent ou vide, donc à créer. Note son état dans « vu ». Après un arrêt
# brutal pendant un remplacement, l'ancien fichier est remis d'abord.
a_creer() {
  remettre "$1"
  vu=$(etat "$GEN/$1")
  [ ! -s "$GEN/$1" ] || return 1
  if [ -n "$vu" ]; then
    echo "caster : $1 vide, reste d'une écriture interrompue : refait en attendant le hub" >&2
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
# Adresses du hub et de ses services (hub_addresses), un préfixe par ligne : <préfixe>.3 (argument 1)
# et les autres réseaux de ce conteneur, où tournent le back-office, le contrôle qualité, le PPP, le
# VBS… Sans la passerelle du réseau (sa première adresse) : des clients de l'hôte arrivent par elle.
adresses_du_hub() {
  printf '%s\n' "$1.3/32"
  route=${FRONTAL_ROUTE_FILE:-/proc/net/route}
  [ -r "$route" ] || return 0
  while read -r _iface dest gw _flags _ref _use _metric mask _; do
    case "$dest$gw$mask" in
      *[!0-9a-fA-F]*) continue ;;
    esac
    # Réseau joint directement, ni route par défaut, ni lien local. Octets écrits à l'envers.
    if [ "${#dest}${#gw}${#mask}" != 888 ] || [ "$gw" != 00000000 ] || [ "$dest" = 00000000 ]; then
      continue
    fi
    reseau=$((0x$(printf '%s' "$dest" | sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/')))
    masque=$((0x$(printf '%s' "$mask" | sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/')))
    [ "$(ecrire_ip "$reseau")" != "$1.0" ] || continue # le réseau « frontal »
    n=0
    while [ "$n" -lt 32 ] && [ $((masque >> (31 - n) & 1)) -eq 1 ]; do n=$((n + 1)); done
    if [ "$n" -lt 16 ] || [ "$n" -gt 30 ]; then continue; fi
    # Tout le réseau moins sa première adresse : un préfixe par bit restant.
    while [ "$n" -lt 32 ]; do
      n=$((n + 1))
      bit=$((1 << (32 - n)))
      printf '%s/%s\n' "$(ecrire_ip $((((reseau + 1) ^ bit) / bit * bit)))" "$n"
    done
  done < "$route"
}
ecrire_ip() {
  printf '%s.%s.%s.%s' $(($1 >> 24 & 255)) $(($1 >> 16 & 255)) $(($1 >> 8 & 255)) $(($1 & 255))
}
# Un seul démarrage à la fois touche à ces fichiers : verrou sur le dossier, rendu avant de lancer le caster.
exec 9< "$GEN"
pris=0
flock -w 30 -E 75 9 || pris=$?
if [ "$pris" = 75 ]; then
  echo "caster : démarrage refusé, un autre démarrage du caster prépare encore ses fichiers" >&2
  exit 1
elif [ "$pris" != 0 ]; then
  echo "caster : verrou du dossier $GEN indisponible (code $pris), démarrage sans lui" >&2
fi
if a_creer sourcetable.dat; then
  echo "caster : sourcetable initiale (en attente du back-office)"
  contenu=$(cat /etc/rtkc/sourcetable.header)
  remplacer sourcetable.dat "$contenu" "$vu" || :
fi
# Compte d'administration : toujours celui de l'environnement (.env), même si source.auth existe
# déjà. Sans cela, un changement de MAPI_PASSWORD laissait l'ancien mot de passe au caster, et le
# back-office (qui a le nouveau) recevait 401 jusqu'au redémarrage suivant du caster.
: "${MAPI_PASSWORD:?MAPI_PASSWORD manquant}"
umask 027
U="${MAPI_USER:-admin}"
comptes='' lu=0
if ! a_creer source.auth; then
  # Code 1 de grep : aucun autre compte, liste vide voulue. Au-delà : lecture en échec.
  comptes=$(grep -a -v "^$U:$U:" "$GEN/source.auth") || lu=$?
fi
if [ "$lu" -le 1 ]; then
  remplacer source.auth "$(printf '%s\n' "$U:$U:$MAPI_PASSWORD" ${comptes:+"$comptes"})" "$vu" || :
else
  garder source.auth "lecture impossible, code $lu"
fi
if a_creer blocklist; then
  contenu=$(cat /etc/rtkc/blocklist)
  remplacer blocklist "$contenu" "$vu" || :
fi
# Comptes des rovers (caster C23 seulement, rover_auth_file de caster.yaml) : tant que le hub
# n'a pas écrit rover.auth, accès ouvert à tous comme avant (« public:* », comme Centipède). Le hub
# le remplace dès son premier passage (Rovers > Comptes NTRIP) ; un fichier déjà écrit est gardé.
# Un fichier vide a pu porter des comptes : l'accès reste alors fermé jusqu'au passage du hub.
ferme='# Accès fermé en attendant le Hub de RTK Community : fichier trouvé vide (deploy/caster/entrypoint.sh).'
if grep -qs '^rover_auth_file:' /etc/rtkc/caster.yaml "$GEN/caster.yaml"; then
  if a_creer rover.auth; then
    if [ -z "$vu" ]; then
      echo "caster : rover.auth initial, accès ouvert (en attente du back-office)"
      contenu='# Accès ouvert en attendant le Hub de RTK Community (deploy/caster/entrypoint.sh).
public:*'
    else
      contenu=$ferme
    fi
    remplacer rover.auth "$contenu" "$vu" || :
  fi
  if grep -qxF "$ferme" "$GEN/rover.auth"; then
    echo "caster : accès des rovers fermé, comptes perdus (rover.auth trouvé vide). Le hub les réécrit à son prochain passage ; sinon, vérifier qu'il fonctionne" >&2
  fi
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
# Journal détaillé (adresses et positions exactes des rovers) : le bloc « en permanence » écrit par le Hub
# (c/rtkc-hub/src/castercfg.h, mh_caster_bloc_journal) est repris plus bas, et ses fichiers restent. Tout
# autre reste est effacé ; si « 24 h » est encore demandé dans Vigie, le Hub le rallume dans la minute.
DEBUT_JOURNAL='# début : bloc du journal détaillé géré par le hub'
FIN_JOURNAL='# fin : bloc du journal détaillé géré par le hub'
JOURNAL_GARDE='log_detail_file:  journal-detaille.log
log_detail_keep:  true'
bloc_journal() { # $1 : fichier ; contenu du bloc
  awk -v d="$DEBUT_JOURNAL" -v f="$FIN_JOURNAL" '$0 == f { dans = 0 } dans { print } $0 == d { dans = 1 }' "$1"
}
journal=''
if [ -r "$GEN/caster.yaml" ] && [ "$(bloc_journal "$GEN/caster.yaml")" = "$JOURNAL_GARDE" ]; then journal=$JOURNAL_GARDE; fi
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
manque=''
for cle in listen source_auth_file blocklist_file sourcetable_file; do
  printf '%s\n' "$yaml" | grep "^$cle:" > /dev/null || manque="$manque $cle"
done
# Facultatives, mais leur perte changerait les droits : exigées si le dernier fichier les porte.
for cle in rover_auth_file admin_user near_respect_rights; do
  if grep -qs "^$cle:" "$GEN/caster.yaml"; then
    printf '%s\n' "$yaml" | grep "^$cle:" > /dev/null || manque="$manque $cle"
  fi
done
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
# Bloc du journal détaillé permanent, relu plus haut dans le dernier fichier.
if [ -n "$journal" ]; then
  yaml=$(printf '%s\n' "$yaml" | JOURNAL="$journal" awk -v d="$DEBUT_JOURNAL" '{ print } $0 == d { print ENVIRON["JOURNAL"] }')
fi
# Même règle pour l'adresse du hub : seule la ligne d'origine est remplacée.
if printf '%s\n' "$yaml" | grep '^  - 172\.31\.254\.3/32$' > /dev/null; then
  hub=$(adresses_du_hub "${proxy%.*}" | sed 's/^/  - /')
  yaml=$(printf '%s\n' "$yaml" | HUB="$hub" awk '$0 == "  - 172.31.254.3/32" { print ENVIRON["HUB"]; next } { print }')
fi
# Mémoire des connexions : la moitié de celle du conteneur (HUB_CASTER_MEMORY), au moins 64 Mio. Sans
# limite, ou illisible : valeur du dépôt.
memoire=''
for f in "${CASTER_CGROUP:-/sys/fs/cgroup}/memory.max" "${CASTER_CGROUP:-/sys/fs/cgroup}/memory/memory.limit_in_bytes"; do
  if [ -r "$f" ]; then memoire=$(cat "$f"); break; fi
done
case "$memoire" in
  ''|*[!0-9]*|?????????????*) ;; # « max », ou plus de 931 Gio : sans limite
  *)
    memoire=$((memoire / 2097152))
    [ "$memoire" -ge 64 ] || memoire=64
    yaml=$(printf '%s\n' "$yaml" | sed "s|^connections_memory_max: 256\$|connections_memory_max: ${memoire}|")
    ;;
esac
# Limite de connexions par adresse, réglée dans .env.
case "${HUB_CASTER_MAX_PER_ADDRESS:-}" in
  '') ;;
  *[!0-9]*|????????*) echo "caster : HUB_CASTER_MAX_PER_ADDRESS illisible, valeur du dépôt gardée" >&2 ;;
  *) yaml=$(printf '%s\n' "$yaml" | sed "s/^max_clients_per_address:.*/max_clients_per_address: $HUB_CASTER_MAX_PER_ADDRESS/") ;;
esac
if [ -z "$yaml" ]; then
  garder caster.yaml "configuration du dépôt illisible" "Vérifier deploy/caster/caster.yaml"
elif [ -n "$manque" ]; then
  garder caster.yaml "configuration du dépôt incomplète, il manque :$manque" \
    "Vérifier deploy/caster/caster.yaml ; pour retirer une clé exprès, effacer $GEN/caster.yaml"
elif remplacer caster.yaml "$yaml"; then
  echo "caster : proxy de confiance ${proxy}/32"
fi
# Selon le fichier en service, nouveau ou gardé : sans journal détaillé permanent, rien n'en reste.
rm -f "$GEN/journal-detaille.log" || :
if [ "$(bloc_journal "$GEN/caster.yaml")" != "$JOURNAL_GARDE" ]; then rm -f "$GEN"/journal-detaille.log.* || :; fi
exec 9<&-
exec "$@"
