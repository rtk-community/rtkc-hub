#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai des réglages du caster écrits par le hub (docs/hub-c/caster-reglages.md, « Montage ») :
#   1. deploy/caster/entrypoint.sh reprend le seul bloc balisé de la copie du hub (CASTER_CONF_YAML)
#      et garde le reste du caster.yaml du dépôt ; copie absente ou balises fautives : dépôt tel quel ;
#      le port de la sonde de santé (deploy/docker/caster.Dockerfile) reste ouvert même sans le port 2101 ;
#   2. deploy/caster/preparer-conf.sh pose les copies, n'en écrase jamais une, remet les droits ;
#   3. docker-compose.yml : le hub (HUB_CASTER_YAML, écriture) et le caster (CASTER_CONF_YAML,
#      lecture seule) visent le même fichier du même dossier data/caster-conf (si docker compose est là).
# Sans Docker ni root : lancer depuis la racine du dépôt, deploy/caster/test-conf-hub.sh.
# shellcheck disable=SC2016 # verifier évalue ses conditions plus tard, dans ce script
set -euo pipefail
racine=$(cd "$(dirname "$0")/../.." && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
n=0
echecs=0
ok() { n=$((n + 1)); echo "ok    $1"; }
ko() { n=$((n + 1)); echecs=$((echecs + 1)); echo "ÉCHEC $1"; }
verifier() { if eval "$1"; then ok "$2"; else ko "$2"; fi; }

# 1. Fusion : on prend les fonctions de l'entrypoint (de DEBUT_HUB= à la fin de caster_yaml_effectif).
awk '/^DEBUT_HUB=/ { p = 1 } p { print } p && /^}$/ && f { exit } /^caster_yaml_effectif\(\) \{/ { f = 1 }' \
  "$racine/deploy/caster/entrypoint.sh" > "$t/fonctions.sh"
awk '/^(garder|remplacer)\(\) \{/ { p = 1 } p { print } /^}$/ { p = 0 }' "$racine/deploy/caster/entrypoint.sh" >> "$t/fonctions.sh"
verifier 'grep -q "^caster_yaml_effectif()" "$t/fonctions.sh"' 'entrypoint : fonctions de fusion trouvées'
# shellcheck disable=SC1091
. "$t/fonctions.sh"
depot="$racine/deploy/caster/caster.yaml"
export CASTER_YAML_DEPOT="$depot"
# Rejouer uniquement le rendu du fichier de démarrage, dans un répertoire privé.
GEN="$t/generation"
mkdir "$GEN"
export CASTER_CONF_YAML="$t/absent.yaml" VBS_ENABLE=0
awk '/^# Configuration effective :/ {p=1} /^proxy=/ {exit} p && !/^#/ {print}' \
  "$racine/deploy/caster/entrypoint.sh" > "$t/demarrage.sh"
echo 'remplacer caster.yaml "$yaml"' >> "$t/demarrage.sh"
for ancien in 2000 0 10000001 faux 500.0; do
  for valeur in 500.0 2000.0 750.0; do
    sed "s/^hysteresis_m:.*/hysteresis_m: $ancien/" "$depot" > "$GEN/caster.yaml"
    sed "s/^hysteresis_m:.*/hysteresis_m: $valeur/" "$depot" > "$t/depot.yaml"
    export CASTER_YAML_DEPOT="$t/depot.yaml"
    # shellcheck disable=SC1090,SC1091
    ( . "$t/demarrage.sh" )
    verifier '[ "$(awk "/^hysteresis_m:/ {print \$2}" "$GEN/caster.yaml")" = "$valeur" ]' "avance du dépôt $valeur après $ancien"
    verifier '[ "$(grep -c "^hysteresis_m:" "$GEN/caster.yaml")" = 1 ]' 'clé unique'
  done
done
export CASTER_YAML_DEPOT="$depot"
verifier 'balises_ok "$depot"' 'caster.yaml du dépôt : balises « géré par le hub » une fois chacune'

export CASTER_CONF_YAML="$t/absent.yaml"
caster_yaml_effectif > "$t/sortie" 2> /dev/null
verifier 'cmp -s "$t/sortie" "$depot"' 'copie du hub absente : caster.yaml du dépôt tel quel'

# Adresses du hub : l'entrypoint entier, ses chemins ramenés dans un répertoire privé. Table de routage
# fabriquée : « frontal » 10.9.8.0/29, réseau interne 172.18.0.0/16, route par défaut, autre réseau joint
# par une passerelle.
mkdir "$t/etc" "$t/etc/generated"
cp "$racine"/deploy/caster/{sourcetable.header,blocklist} "$depot" "$t/etc/"
sed "s|/etc/rtkc|$t/etc|g" "$racine/deploy/caster/entrypoint.sh" > "$t/entrypoint.sh"
{
  echo 'Iface Destination Gateway Flags RefCnt Use Metric Mask MTU Window IRTT'
  echo 'eth0 00000000 010012AC 0003 0 0 0 00000000 0 0 0'
  echo 'eth0 000012AC 00000000 0001 0 0 0 0000FFFF 0 0 0'
  echo 'eth1 0008090A 00000000 0001 0 0 0 F8FFFFFF 0 0 0'
  echo 'eth0 0000A8C0 010012AC 0003 0 0 0 00FFFFFF 0 0 0'
} > "$t/route"
demarrer_entrypoint() { # arguments : VARIABLE=valeur
  env -u CASTER_CONF_YAML -u CASTER_YAML_DEPOT MAPI_PASSWORD=factice FRONTAL_SUBNET_PREFIX=10.9.8 \
    FRONTAL_ROUTE_FILE="$t/route" "$@" sh "$t/entrypoint.sh" true > /dev/null 2>&1
}
demarrer_entrypoint
if python3 -I - "$t/etc/generated/caster.yaml" << 'FIN'
import ipaddress, re, sys
texte = open(sys.argv[1]).read()
bloc = re.search(r'^hub_addresses:\n((?:  - .*\n)+)', texte, re.M).group(1)
reseaux = [ipaddress.ip_network(l.split()[-1]) for l in bloc.splitlines()]
def hub(ip): return any(ipaddress.ip_address(ip) in r for r in reseaux)
assert all(map(hub, ('10.9.8.3', '172.18.0.2', '172.18.0.200', '172.18.37.1', '172.18.255.254'))), reseaux
assert not any(map(hub, ('172.18.0.1', '10.9.8.1', '10.9.8.2', '172.31.254.3', '172.19.0.2', '192.168.0.5',
                         '8.8.8.8'))), reseaux
assert re.search(r'^max_clients_per_address: 1000$', texte, re.M)
FIN
then ok 'adresses du hub : back-office et réseau interne, sans la passerelle'; else ko 'adresses du hub'; fi
demarrer_entrypoint HUB_CASTER_MAX_PER_ADDRESS=250
verifier 'grep -qx "max_clients_per_address: 250" "$t/etc/generated/caster.yaml"' 'limite par adresse réglée dans .env'
demarrer_entrypoint HUB_CASTER_MAX_PER_ADDRESS=beaucoup
verifier 'grep -qx "max_clients_per_address: 1000" "$t/etc/generated/caster.yaml"' 'limite par adresse illisible : valeur du dépôt'

# Vie privée : journal réduit, et rien ne reste d'un journal détaillé après un arrêt brutal.
echo 'position exacte' > "$t/etc/generated/journal-detaille.log"
demarrer_entrypoint
verifier '[ ! -e "$t/etc/generated/journal-detaille.log" ]' 'journal détaillé laissé par un arrêt brutal : effacé au démarrage'
verifier 'grep -qx "log_private: true" "$t/etc/generated/caster.yaml" && ! grep -q "^log_detail_file" "$t/etc/generated/caster.yaml"' 'journal du caster réduit, journal détaillé éteint d'"'"'origine'
verifier 'grep -A1 "^# début : bloc du journal détaillé géré par le hub\$" "$t/etc/generated/caster.yaml" | grep -qx "# fin : bloc du journal détaillé géré par le hub"' 'place du journal détaillé présente et vide'
# « En permanence », tel que le Hub l'écrit (c/rtkc-hub/src/castercfg.h) : bloc et fichiers gardés d'un
# démarrage à l'autre. Tout autre bloc (24 h, valeur inconnue, balises abîmées) : vidé, et rien ne reste.
gen="$t/etc/generated"
cp "$gen/caster.yaml" "$t/reduit.yaml"
cle() { sed -n "s/^#define $1 \"\(log_[^\"]*\)\".*/\1/p" "$racine/c/rtkc-hub/src/castercfg.h"; }
fichier="$(cle MH_JOURNAL_CLE)journal-detaille.log"
garder=$(cle MH_JOURNAL_GARDER)
poser() { # $@ : lignes du bloc
  local l=
  for ligne; do l="$l$ligne"$'\n'; done
  L="$l" awk '{ print } /^# début : bloc du journal détaillé/ { printf "%s", ENVIRON["L"] }' "$t/reduit.yaml" > "$gen/caster.yaml"
  echo 'position exacte' | tee "$gen/journal-detaille.log" "$gen/journal-detaille.log.20261220T101500Z" > "$gen/journal-detaille.log.20261221T101500Z"
}
restes() { find "$gen" -name 'journal-detaille.log*' -printf '%f\n' | sort | tr '\n' ' '; }
poser "$fichier" "$garder"
cp "$gen/caster.yaml" "$t/permanent.yaml"
demarrer_entrypoint
verifier 'cmp -s "$gen/caster.yaml" "$t/permanent.yaml" && ! cmp -s "$gen/caster.yaml" "$t/reduit.yaml"' 'journal gardé en permanence : le bloc du Hub reste après un redémarrage'
verifier '[ "$(restes)" = "journal-detaille.log.20261220T101500Z journal-detaille.log.20261221T101500Z " ]' 'journal gardé en permanence : ses fichiers restent, celui des 24 h est effacé'
demarrer_entrypoint
verifier 'cmp -s "$gen/caster.yaml" "$t/permanent.yaml" && [ -n "$(restes)" ]' 'journal gardé en permanence : de même au redémarrage suivant'
for cas in 24h inconnue ajout vide; do
  case $cas in
    24h) poser "$fichier" ;;
    inconnue) poser "$fichier" 'log_detail_keep:  forever' ;;
    ajout) poser "$fichier" "$garder" 'log_level: DEBUG' ;;
    vide) poser ;;
  esac
  demarrer_entrypoint
  verifier 'cmp -s "$gen/caster.yaml" "$t/reduit.yaml" && [ -z "$(restes)" ]' "journal détaillé, bloc « $cas » : vidé, et tout est effacé au démarrage"
done
poser "$fichier" "$garder"
rm "$gen/caster.yaml"
demarrer_entrypoint
verifier 'cmp -s "$gen/caster.yaml" "$t/reduit.yaml" && [ -z "$(restes)" ]' 'configuration en service perdue : journal détaillé effacé'

# Mémoire des connexions : la moitié de celle du conteneur.
mkdir -p "$t/cgroup"
for paire in 1073741824:512 536870912:256 67108864:64 max:256 9223372036854771712:256; do
  echo "${paire%:*}" > "$t/cgroup/memory.max"
  demarrer_entrypoint CASTER_CGROUP="$t/cgroup"
  verifier 'grep -qx "connections_memory_max: ${paire#*:}" "$t/etc/generated/caster.yaml"' "mémoire du conteneur ${paire%:*} : ${paire#*:} Mio pour les connexions"
done

# Copie du hub : bloc changé (port 2102 de plus), et une ligne hors bloc modifiée qui ne doit pas compter.
sed '/^# début : géré par le hub$/a\    - port: 2102 # essai-bloc-du-hub' "$depot" > "$t/conf.yaml"
printf '# ligne hors bloc, ignorée\n' >> "$t/conf.yaml"
export CASTER_CONF_YAML="$t/conf.yaml"
caster_yaml_effectif > "$t/sortie" 2> "$t/journal"
verifier 'grep -q "essai-bloc-du-hub" "$t/sortie"' 'copie du hub : son bloc est repris'
verifier '! grep -q "ligne hors bloc" "$t/sortie"' 'copie du hub : ce qui est hors du bloc est ignoré'
verifier '[ "$(wc -l < "$t/sortie")" -eq $(( $(wc -l < "$depot") + 1 )) ]' 'copie du hub : reste du fichier = dépôt'
verifier 'diff <(grep -v essai-bloc-du-hub "$t/sortie") "$depot" > /dev/null' 'copie du hub : seul le bloc diffère du dépôt'
verifier 'grep -q "réglés depuis le hub" "$t/journal"' 'copie du hub : le journal du caster le dit'

# Sonde de santé : son port est dans la configuration effective, avec le dépôt seul et avec une copie
# « 443 seulement » (entrée 2101 retirée du bloc, port chiffré 2102 ajouté).
sonde=$(sed -n '/^HEALTHCHECK/,/^ENTRYPOINT/s|.*</dev/tcp/127\.0\.0\.1/\([0-9]*\).*|\1|p' "$racine/deploy/docker/caster.Dockerfile")
awk '/^  - port:/ { saute = ($3 == 2101) } /^#/ { saute = 0 } !saute { print }
  /^listen:/ { print "  - port:   2102\n    ip:     0.0.0.0\n    tls:    true" }' "$depot" > "$t/443.yaml"
export CASTER_CONF_YAML="$t/443.yaml"
caster_yaml_effectif > "$t/sortie" 2> /dev/null
verifier '[ -n "$sonde" ] && grep -Eq "^  - port: +$sonde\$" "$depot"' "sonde de santé : port ${sonde:-illisible} ouvert par caster.yaml du dépôt"
verifier '! grep -Eq "^  - port: +2101\$" "$t/sortie" && grep -Eq "^  - port: +2102\$" "$t/sortie"' 'copie « 443 seulement » : 2101 fermé, 2102 ouvert'
verifier '[ -n "$sonde" ] && grep -Eq "^  - port: +$sonde\$" "$t/sortie"' 'sonde de santé : port toujours ouvert en « 443 seulement »'

# 2e partie de la sonde (deploy/caster/sonde.sh) : table des sockets fabriquée, un port par argument.
# Une connexion établie (état 01) sur un port ne compte pas comme une écoute.
table() { # $1 : état ; ensuite les ports
  local etat=$1 p
  shift
  echo '  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode'
  for p; do printf '   0: 00000000:%04X 00000000:0000 %s 00000000:00000000 00:00000000 00000000 10001 0 1\n' "$p" "$etat"; done
}
sonder() { SONDE_CONF=$1 SONDE_TCP="$t/tcp $t/tcp6-absent" "$racine/deploy/caster/sonde.sh" 2> "$t/journal"; }
awk '/^listen:/ { print; print "  - port:   2102\n    ip:     0.0.0.0\n    tls:    true"; next } { print }' "$depot" > "$t/deux.yaml"
verifier 'grep -q "^HEALTHCHECK" "$racine/deploy/docker/caster.Dockerfile" && grep -Eq "^  CMD bash -c .*2103. && /usr/local/bin/caster-sonde \|\| exit 1\$" "$racine/deploy/docker/caster.Dockerfile" && grep -q "^COPY deploy/caster/sonde.sh /usr/local/bin/caster-sonde\$" "$racine/deploy/docker/caster.Dockerfile"' 'sonde : posée dans l'"'"'image et appelée'
for cas in "2101:$depot:2101 2103 2104" "443:$t/443.yaml:2102 2103 2104" "deux:$t/deux.yaml:2101 2102 2103 2104"; do
  IFS=: read -r mode conf ports <<< "$cas"
  # shellcheck disable=SC2086
  table 0A $ports > "$t/tcp"
  if sonder "$conf"; then ok "sonde, mode $mode : tous les ports réglés ouverts, sain"; else ko "sonde, mode $mode : sain attendu"; fi
  for ferme in $ports; do
    # shellcheck disable=SC2086
    { table 0A ${ports/$ferme/}; table 01 "$ferme"; } > "$t/tcp"
    if ! sonder "$conf" && [ "$(cat "$t/journal")" = "caster : port $ferme réglé mais fermé" ]; then
      ok "sonde, mode $mode : port $ferme fermé, en panne, port nommé"
    else
      ko "sonde, mode $mode : port $ferme fermé non vu"
    fi
  done
done
printf 'listen:\n- ip: 0.0.0.0\n  port: 2103 # interne\nautre:\n  - port: 9999\n' > "$t/autre.yaml"
table 0A 2103 > "$t/tcp"
verifier 'sonder "$t/autre.yaml"' 'sonde : autre écriture du bloc, et « port: » d'"'"'une autre section ignoré'
printf 'autre: 1\n' > "$t/autre.yaml"
verifier '! sonder "$t/autre.yaml" && ! sonder "$t/absent.yaml"' 'sonde : configuration absente ou sans port, en panne'
# Caster très chargé : après les écoutes, la table n'a pas de fin (une ligne par client). La sonde ne la
# lit pas en entier quand tous les ports sont ouverts.
rm -f "$t/tcp" && mkfifo "$t/tcp"
{ table 0A 2101 2103 2104; yes "$(table 01 2101 | tail -n 1)"; } > "$t/tcp" 2> /dev/null &
if SONDE_CONF=$depot SONDE_TCP="$t/tcp" timeout 10 "$racine/deploy/caster/sonde.sh" 2> "$t/journal"; then
  ok 'sonde : table sans fin de clients, écoutes vues, sain'
else
  ko 'sonde : la table des clients est lue en entier'
fi
wait $! || true
rm -f "$t/tcp"
# Vraie table du noyau : un écouteur réel sur 127.0.0.1, puis fermé.
if python3 -I - "$racine/deploy/caster/sonde.sh" "$t/reel.yaml" << 'FIN'
import os, socket, subprocess, sys
s = socket.socket(); s.bind(('127.0.0.1', 0)); s.listen(1)
open(sys.argv[2], 'w').write(f'listen:\n  - port: {s.getsockname()[1]}\n')
env = {**os.environ, 'SONDE_CONF': sys.argv[2]}
env.pop('SONDE_TCP', None)
def sonde(): return subprocess.run([sys.argv[1]], env=env, capture_output=True).returncode
assert sonde() == 0
s.close()
assert sonde() == 1
FIN
then ok 'sonde : vrai port ouvert, sain ; fermé, en panne'; else ko 'sonde : vrai port'; fi

grep -v '^# fin : géré par le hub$' "$t/conf.yaml" > "$t/sans-fin.yaml"
export CASTER_CONF_YAML="$t/sans-fin.yaml"
caster_yaml_effectif > "$t/sortie" 2> "$t/journal"
verifier 'cmp -s "$t/sortie" "$depot" && grep -q "ports du dépôt gardés" "$t/journal"' 'balise de fin absente : dépôt tel quel, dit dans le journal'

{ cat "$t/conf.yaml"; echo '# début : géré par le hub'; } > "$t/double.yaml"
export CASTER_CONF_YAML="$t/double.yaml"
caster_yaml_effectif > "$t/sortie" 2> /dev/null
verifier 'cmp -s "$t/sortie" "$depot"' 'balise en double : dépôt tel quel'

grep -v 'géré par le hub' "$depot" > "$t/depot-sans.yaml"
export CASTER_YAML_DEPOT="$t/depot-sans.yaml" CASTER_CONF_YAML="$t/conf.yaml"
caster_yaml_effectif > "$t/sortie" 2> /dev/null
verifier 'cmp -s "$t/sortie" "$t/depot-sans.yaml"' 'dépôt sans balises (autre caster) : dépôt tel quel'
unset CASTER_YAML_DEPOT CASTER_CONF_YAML

# 2. preparer-conf.sh, dans une copie de l'installation (utilisateur courant comme propriétaire).
mkdir -p "$t/inst/deploy/caster"
cp "$racine"/deploy/caster/*.yaml "$racine/deploy/caster/preparer-conf.sh" "$t/inst/deploy/caster/"
(cd "$t/inst" && PREPARER_CONF_PROPRIETAIRE=$(id -u) deploy/caster/preparer-conf.sh > /dev/null)
verifier '[ -d "$t/inst/data/caster-conf" ] && [ "$(stat -c %a "$t/inst/data/caster-conf")" = 755 ]' 'preparer-conf : dossier data/caster-conf en 755'
nb=0
for s in "$t"/inst/deploy/caster/caster*.yaml; do
  nom=$(basename "$s")
  [ "$nom" = caster-vbs.yaml ] && continue
  nb=$((nb + 1))
  verifier 'cmp -s "$s" "$t/inst/data/caster-conf/$nom" && [ "$(stat -c %a "$t/inst/data/caster-conf/$nom")" = 644 ]' "preparer-conf : $nom posé, en 644"
done
# Une copie par configuration du dépôt (au moins caster.yaml : le dépôt publié rtkc-hub n'a que
# celle-là), et jamais le fragment VBS.
verifier '[ "$nb" -ge 1 ] && [ -e "$t/inst/data/caster-conf/caster.yaml" ] && [ ! -e "$t/inst/data/caster-conf/caster-vbs.yaml" ]' 'preparer-conf : une copie par caster, pas le fragment VBS'
echo '# choix du hub' >> "$t/inst/data/caster-conf/caster.yaml"
chmod 600 "$t/inst/data/caster-conf/caster.yaml"
(cd "$t/inst" && PREPARER_CONF_PROPRIETAIRE=$(id -u) deploy/caster/preparer-conf.sh > "$t/journal")
verifier 'grep -q "# choix du hub" "$t/inst/data/caster-conf/caster.yaml"' 'preparer-conf : relancé, une copie existante n'"'"'est jamais écrasée'
verifier '[ "$(stat -c %a "$t/inst/data/caster-conf/caster.yaml")" = 644 ] && [ ! -s "$t/journal" ]' 'preparer-conf : relancé, droits remis, rien de posé'

# 3. Compose : même fichier des deux côtés, écriture chez le hub, lecture seule chez le caster.
# Valeurs factices pour les variables obligatoires ; --env-file : un .env local n'est pas lu.
if docker compose version > /dev/null 2>&1; then
  printf 'DB_PASSWORD=factice\nJWT_SECRET=factice\nMAPI_PASSWORD=factice\n' > "$t/env"
  (cd "$racine" && docker compose --env-file "$t/env" -f docker-compose.yml config --format json 2> "$t/compose.err") > "$t/compose.json" || cat "$t/compose.err"
  if [ ! -s "$t/compose.json" ]; then
    ko "compose : docker compose config a échoué"
  elif python3 -I - "$t/compose.json" << 'FIN'
import json, sys
c = json.load(open(sys.argv[1]))['services']
hub, cas = c['backoffice'], c['caster']
y_hub, y_cas = hub['environment'].get('HUB_CASTER_YAML'), cas['environment'].get('CASTER_CONF_YAML')
def montage(s, cible):
    return next((v for v in s.get('volumes', []) if v.get('target') == cible), None)
mh, mc = montage(hub, '/etc/rtkc/caster-conf'), montage(cas, '/etc/rtkc/caster-conf')
assert y_hub and y_hub == y_cas and y_hub.startswith('/etc/rtkc/caster-conf/'), (y_hub, y_cas)
assert mh and mc and mh['source'] == mc['source'] and mh['source'].endswith('/data/caster-conf'), (mh, mc)
assert not mh.get('read_only') and mc.get('read_only'), (mh, mc)
FIN
  then
    ok "compose : hub et caster visent le même fichier, écriture chez le hub, lecture seule chez le caster"
  else
    ko "compose : montages du hub et du caster incohérents"
  fi
else
  echo "(docker compose absent : partie compose sautée)"
fi

echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
