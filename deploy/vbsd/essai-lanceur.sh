#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai du lanceur du conteneur (entrypoint.sh) avec un faux moteur, dans un dossier temporaire.
# Aucun vrai moteur, aucun accès au réseau, aucun Docker. Les manifestes sont des valeurs fixes,
# calculées à part pour les fichiers « abc » et « abd ».
set -eu
dossier=$(CDPATH='' cd -P -- "$(dirname "$0")" && pwd -P)
tmp=$(mktemp -d)
racine=$(CDPATH='' cd -P -- "$tmp" && pwd -P)
conf="$racine/configuration"
journal="$racine/journal"
bin="$racine/programme"
faux="$racine/faux"
sortie="$racine/sortie"
lanceur=
fin() {
  [ -z "$lanceur" ] || kill "$lanceur" 2>/dev/null || :
  if [ -f "$faux/pid" ]; then kill -KILL "$(cat "$faux/pid")" 2>/dev/null || :; fi
  rm -rf -- "$tmp"
}
trap fin EXIT
mkdir "$conf" "$journal" "$bin" "$faux" "$racine/tmp"

M_ABC='{"schema_version":1,"generation":"ef0b92fb2a4b58805e0538769342076c79f68fe9dae077fe6bc5c418a4bab706","cache_sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","coordinates_sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}'
M_ABD='{"schema_version":1,"generation":"94455438242dd430656e0c16fb751ad196f58d12f4abbb910f24dc58e3e0a637","cache_sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","coordinates_sha256":"a52d159f262b2c6ddb724a61840befc36eb30c88877a4030b65cbe86298449c9"}'

# Faux moteur : note ses arguments, écrit une position sur ses deux sorties, obéit à HUP et TERM.
cat > "$faux/vbsd" <<'EOF'
#!/bin/sh
ici=$(dirname "$0")
case " $* " in
  *" --decide "*)
    case "$(cat "$ici/zones" 2>/dev/null)" in
      accepte) exit 0 ;;
      refuse) echo "vbsd: --zones fichier: line 1: forme inconnue" >&2; exit 1 ;;
      *) echo "usage: vbsd --cache FILE" >&2; exit 1 ;;
    esac ;;
esac
echo "$$" > "$ici/pid"
printf '%s\n' "$*" >> "$ici/departs"
echo "vbsd client 10.0.0.2: 47.1234 -1.5123 -> tile" >&2
echo "2026-01-01 00:00:00 vbsd client ::ffff:127.0.0.1#5: closed (sourcetable), 1 bytes, 0 dropped, 0 s" >&2
if [ -e "$ici/port-pris" ]; then
  echo "2026-01-01 00:00:00 vbsd cannot listen on port 2102: Address already in use" >&2
  exit 1
fi
if [ -e "$ici/port" ]; then exec python3 -I "$ici/repond.py" "$(cat "$ici/port")"; fi
echo "sortie standard privée 47.1234"
trap 'echo hup >> "$ici/hup"; echo "rechargé 47.1234"' HUP
trap 'exit 0' TERM
while :; do sleep 0.2; done
EOF
chmod 700 "$faux/vbsd"
# Moteur qui répond sur son port : une ligne par connexion, comme vbsd.
cat > "$faux/repond.py" <<'EOF'
import socket, sys
s = socket.create_server(("127.0.0.1", int(sys.argv[1])))
while True:
    c, _ = s.accept()
    c.recv(100)
    c.sendall(b"SOURCETABLE 200 OK\r\n\r\n")
    c.close()
EOF
# Faux mv, pour le lanceur seulement : refuse de poser zones-en-service.txt tant que le fichier
# « mv-en-panne » existe, et passe tout le reste au vrai mv.
vrai_mv=$(command -v mv)
mkdir "$faux/outils"
cat > "$faux/outils/mv" <<EOF
#!/bin/sh
for a in "\$@"; do
  case "\$a" in */zones-en-service.txt) [ ! -e "$faux/mv-en-panne" ] || exit 1 ;; esac
done
exec "$vrai_mv" "\$@"
EOF
chmod 700 "$faux/outils/mv"

echec() { echo "ÉCHEC $1" >&2; sed 's/^/  sortie : /' "$sortie" >&2; exit 1; }
# attendre LIBELLÉ COMMANDE… : la condition doit devenir vraie en 30 s au plus.
attendre() {
  libelle=$1
  shift
  n=0
  until "$@" 2>/dev/null; do
    n=$((n + 1))
    [ "$n" -lt 150 ] || echec "$libelle"
    sleep 0.2
  done
}
dit() { grep -q -- "$1" "$sortie"; }
lignes() { [ "$(wc -l < "$1" 2>/dev/null || echo 0)" -eq "$2" ]; }
sans_journal() { [ -z "$(find "$journal" -name 'vbsd-*.log')" ]; }
publier() { # CACHE COORDONNÉES MANIFESTE, dans l'ordre du Hub, chaque fichier par renommage
  printf '%s' "$1" > "$conf/.c" && mv "$conf/.c" "$conf/base_cache.json"
  printf '%s' "$2" > "$conf/.x" && mv "$conf/.x" "$conf/coordinates.json"
  printf '%s\n' "$3" > "$conf/.m" && mv "$conf/.m" "$conf/reference-manifest.json"
}
marquer() { printf 'actif=%s\n' "$1" > "$conf/.a" && mv "$conf/.a" "$conf/actif.conf"; }
conserver() { printf 'jours=%s\n' "$1" > "$conf/.j" && mv "$conf/.j" "$conf/journal.conf"; }
etat() { grep -q -- "$1" "$bin/moteur-etat.json"; }
port_libre() { python3 -I -c 'import socket; s = socket.create_server(("127.0.0.1", 0)); print(s.getsockname()[1])'; }
mort() { ! kill -0 "$(cat "$faux/pid")" 2>/dev/null; }

conserver 7
touch "$journal/vbsd-2000-01-01.log" "$journal/autre.log" "$bin/vbsd"
: > "$racine/joker"
port=$(port_libre)
(
  cd "$racine"
  VBSD_COMMIT=essai-v MRTKLIB_COMMIT=essai-m VBS_LISTEN="$port" VBS_SONDE=1 TMPDIR="$racine/tmp" VBS_LIB_DIR="$dossier" VBS_CONFIG_DIR="$conf" VBS_BIN_DIR="$bin" \
    VBS_JOURNAL_DIR="$journal" VBS_MOTEUR="$faux/vbsd" VBS_PERIODE=1 VBS_REPRISE=1 \
    NTRIP_SERVICE_PASSWORD=secret-essai VBS_EXTRA_ARGS='--option *' PATH="$faux/outils:$PATH" \
    exec sh "$dossier/entrypoint.sh"
) > "$sortie" 2>&1 &
lanceur=$!

attendre "repos et purge au démarrage" dit 'consigne=repos jours=7 supprimes=1'
[ ! -e "$journal/vbsd-2000-01-01.log" ] && [ -f "$journal/autre.log" ] && [ ! -e "$bin/vbsd" ] || echec "purge, ou programme laissé dans le dossier d'état"
[ ! -e "$faux/departs" ] || echec "moteur lancé au repos"
attendre "état dit au repos" etat '"order":"repos","engine":"stopped"'
etat '"schema_version":1,"at":[0-9]*,' && etat '"version":"essai-v","mrtklib":"essai-m"' || echec "état illisible"
echo 'ok    au repos : programme laissé dans le dossier commun retiré, journal purgé, moteur non lancé'

printf 'zone a hex 100 box 44 5 46 8\n' > "$conf/zones.txt"
publier abc abc "$M_ABD"
marquer 1
attendre "manifeste différent signalé" dit 'différentes du manifeste'
sleep 2
[ ! -e "$faux/departs" ] || echec "moteur lancé sur une paire non décrite par le manifeste"
publier abc abc "$M_ABC"
attendre "démarrage" lignes "$faux/departs" 1
attendre "bilan de la demande" dit 'consigne=demande jours=7 supprimes=0'
a=$(cat "$faux/departs")
case " $a " in
  *" --cache $conf/base_cache.json --coords $conf/coordinates.json --caster caster:2101 --listen $port "*) ;;
  *) echec "arguments du moteur : $a" ;;
esac
case " $a " in
  *" --tiles hex --user hub-services --password secret-essai --option * "*) ;;
  *) echec "compte de service ou arguments supplémentaires : $a" ;;
esac
case "$a" in *--zones* | *joker*) echec "zones ou joker passés au moteur : $a" ;; esac
[ "$(cat "$bin/zones-etat.txt")" = unsupported ] && [ ! -e "$bin/zones-en-service.txt" ] || echec "état des zones"
jour="$journal/vbsd-$(date -u +%Y-%m-%d).log"
attendre "lignes du moteur dans le fichier du jour" lignes "$jour" 2
echo 'ok    demande : paire contrôlée par le manifeste, un seul démarrage, journal dans le fichier du jour'

publier abc abd "$M_ABD"
attendre "rechargement" lignes "$faux/hup" 1
attendre "ligne du rechargement rangée" lignes "$jour" 3
sleep 2
lignes "$faux/hup" 1 && lignes "$faux/departs" 1 || echec "rechargement ou démarrage répété"
conserver 0
attendre "journal effacé à zéro" sans_journal
publier abc abc "$M_ABC"
attendre "second rechargement" lignes "$faux/hup" 2
sleep 2
sans_journal || echec "ligne écrite alors que le journal est désactivé"
echo 'ok    rechargement à chaque génération, rien écrit ni gardé à zéro'

conserver 3
echo refuse > "$faux/zones"
marquer 0
attendre "arrêt au repos" mort
attendre "arrêt dit" dit 'moteur arrêté'
marquer 1
attendre "reprise" lignes "$faux/departs" 2
case "$(cat "$bin/zones-etat.txt")" in 'refused vbsd: --zones'*) ;; *) echec "zones refusées non dites" ;; esac
echo accepte > "$faux/zones"
kill -KILL "$(cat "$faux/pid")"
attendre "arrêt du moteur constaté" dit 'arrêté de lui-même'
attendre "nouveau démarrage" lignes "$faux/departs" 3
[ "$(cat "$bin/zones-etat.txt")" = applied ] || echec "zones acceptées non dites"
case "$(tail -n 1 "$faux/departs")" in
  *" --zones $bin/zones-en-service.txt "*) ;;
  *) echec "zones non passées au moteur" ;;
esac
cmp -s "$conf/zones.txt" "$bin/zones-en-service.txt" || echec "copie des zones en service"
echo 'ok    arrêt, reprise, moteur tombé relancé, zones refusées puis appliquées'

: > "$faux/mv-en-panne"
kill -KILL "$(cat "$faux/pid")"
attendre "démarrage sans la copie des zones" lignes "$faux/departs" 4
[ "$(cat "$bin/zones-etat.txt")" = unwritable ] || echec "zones dites appliquées sans copie en service"
case "$(tail -n 1 "$faux/departs")" in *--zones*) echec "zones passées au moteur sans copie en service" ;; esac
[ ! -e "$bin/zones-en-service.txt" ] && [ ! -e "$bin/.zones.tmp" ] || echec "copie des zones laissée"
dit 'zones non appliquées' || echec "copie des zones impossible non dite"
rm -f -- "$faux/mv-en-panne"
echo 'ok    copie des zones impossible : état « unwritable », moteur lancé sans zones'

# État dit au Hub, refus de démarrer, puis moteur figé.
rm -f -- "$bin/moteur-etat.json"
marquer 0
attendre "repos dit" etat '"engine":"stopped","started_at":[0-9]*,"falls":0,"exit_code":null,"cause":""'
touch "$faux/port-pris"
marquer 1
attendre "refus de démarrer dit" etat '"order":"demande","engine":"failed","started_at":[0-9]*,"falls":[1-9][0-9]*,"exit_code":1,"cause":"port_busy"'
rm -f -- "$faux/port-pris"
marquer 0
attendre "repos dit" etat '"falls":0'
echo "$port" > "$faux/port"
marquer 1
attendre "moteur qui répond" etat '"engine":"running","started_at":[0-9]*,"falls":0,'
fige=$(cat "$faux/pid")
kill -STOP "$fige"
attendre "moteur figé relancé" etat '"engine":"running","started_at":[0-9]*,"falls":1,"exit_code":137,"cause":"frozen"'
[ "$(cat "$faux/pid")" != "$fige" ] && ! kill -0 "$fige" 2>/dev/null || echec "moteur figé encore là"
dit 'moteur sans réponse' || echec "moteur figé non dit"
! grep -q '127\.0\.0\.1' "$journal"/vbsd-*.log || echec "sondes du lanceur rangées dans le journal"
if grep -q -e '47\.1234' "$bin/moteur-etat.json"; then echec "position dans l'état"; fi
echo 'ok    état dit au Hub : repos, refus de démarrer et sa cause, marche ; moteur figé relancé'

kill -TERM "$lanceur"
rc=0
wait "$lanceur" || rc=$?
lanceur=
[ "$rc" = 0 ] && mort || echec "arrêt du lanceur (code $rc)"
etat '"order":"arret","engine":"stopped"' || echec "arrêt du lanceur non dit"
[ -z "$(ls -A "$racine/tmp")" ] || echec "fichiers de travail laissés"
# Le lecteur du journal est remplacé quand le journal est activé ou coupé : aucun ne doit rester.
sleep 1
! pgrep -f "sh $dossier/entrypoint.sh" >/dev/null || echec "lecteur du journal laissé en marche"
if grep -q -e '47\.1234' -e 'privée' -e 'secret-essai' "$sortie"; then
  echec "ligne du moteur ou mot de passe sur la sortie du conteneur"
fi
grep -q '47\.1234' "$journal"/vbsd-*.log || echec "journal du jour vide après la reprise"
echo 'ok    arrêt propre sur TERM, aucune ligne du moteur sur la sortie du conteneur'
