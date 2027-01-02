#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai de deploy/update.sh quand la version récupérée change update.sh lui-même (20/12/2026 sur un
# serveur d'essai : bash avait fini avec l'ancienne version, data/caster-conf n'avait pas été préparé).
#
# Dans un dossier jetable : un dépôt d'origine nu, une installation à la version A (update.sh de ce
# dépôt), puis une version B poussée sur l'origine qui ajoute une étape à update.sh. On lance
# update.sh de A sans root, avec docker, chown, ip et hostname remplacés par des doublures :
#   1. l'étape ajoutée par B est faite (la suite est celle de la nouvelle version) ;
#   2. la copie de la base et la récupération ne sont faites qu'une fois ;
#   3. une seule maintenance, close (journal d'une ligne, plus de « en-cours.json ») ;
#   5. avec « --version », la relance garde l'option : la version demandée est installée, pas la tête de main ;
#   4. une version C qui ne change pas update.sh ne provoque aucune relance ;
#   6. les mises à jour du système en attente sont signalées, jamais installées ;
#   8. serveur météo inclus : lancé à part, après le hub ; dépôt d'images en panne, refus (HUB_METEO=off) ou machine
#      qui ne convient pas, la mise à jour réussit quand même ;
#   7. sans option : dernière version publiée si le code en place est une version publiée, sinon la branche.
# Aucun réseau, aucun conteneur.
set -euo pipefail
racine=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d)
# Le suivi de la dernière mise à jour vit encore une seconde après elle et recrée son dossier : le ménage
# l'attend, cinq secondes au plus.
menage() {
  for _ in {1..50}; do
    pgrep -f "suivi-maj.py veiller $t/" > /dev/null || break
    sleep 0.1
  done
  rm -rf "$t"
}
trap menage EXIT
# Entretien automatique de git coupé dans ces dépôts jetables : lancé en arrière-plan, il écrivait
# encore pendant le ménage final, qui échouait alors.
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=maintenance.auto GIT_CONFIG_VALUE_0=false
n=0 echecs=0
ok() { n=$((n + 1)); echo "ok    $1"; }
ko() { n=$((n + 1)); echecs=$((echecs + 1)); echo "ÉCHEC $1"; }
verifier() { if eval "$1"; then ok "$2"; else ko "$2"; fi; }

# Doublures : docker (copie de la base et compose), chown et id (pas de root), ip et hostname (pas de réseau).
mkdir -p "$t/bin"
cat > "$t/bin/docker" <<'EOF'
#!/usr/bin/env bash
echo "docker $*" >> "$ESSAI_APPELS"
case "$*" in
  *pg_dump*) printf -- '-- base factice\n-- PostgreSQL database dump complete\n' ;;
  "compose ps -q backoffice"|"compose ps -q caster") echo id-hub ;;
  *State.Health*id-hub) if [ -e "$ESSAI_APPELS.muet" ]; then echo unhealthy; else echo healthy; fi ;;
  "compose config --format json") echo '{"services":{"backoffice":{"image":"rtkc-hub/hub:local"}}}' ;;
  "run --rm --network none --read-only --pull=never --entrypoint /bin/sh rtkc-hub/hub:local "*)
    echo sonde-image >> "$ESSAI_APPELS"
    [ ! -e "$ESSAI_APPELS.vide" ] || exit 1 ;;
  "compose build --no-cache --no-deps backoffice"|"compose build --no-cache backoffice")
    if [ ! -e "$ESSAI_APPELS.irreparable" ]; then rm -f "$ESSAI_APPELS.vide"; fi ;;
  "compose build") [ ! -e "$ESSAI_APPELS.ratee" ] || exit 1 ;;
  "compose --profile meteo-inclus config --services") printf 'db\nopen-meteo\n'; sleep 0.1; printf 'caster\nbackoffice\n' ;; # liste écrite en deux fois
  "compose --profile meteo-inclus config --images open-meteo") echo ghcr.io/open-meteo/open-meteo:1.10.1 ;;
  "image inspect"*open-meteo*) [ ! -e "$ESSAI_APPELS.sans-meteo" ] || exit 1 ;;
  "compose --profile meteo-inclus pull -q open-meteo") [ ! -e "$ESSAI_APPELS.ghcr-panne" ] || exit 1; rm -f "$ESSAI_APPELS.sans-meteo" ;;
  "compose --profile meteo-inclus ps -aq open-meteo") echo id-meteo ;;
  "compose --profile vbs-moteur config --services") [ ! -e "$ESSAI_APPELS.vbs" ] || echo vbsd ;;
  "image inspect"*rtkc-hub/vbsd:local) cat "$ESSAI_APPELS.vbsd" 2>/dev/null || exit 1 ;;
  "compose --profile vbs-moteur build -q vbsd") [ ! -e "$ESSAI_APPELS.vbs-panne" ] || exit 1; echo "$VBS_RECETTE" > "$ESSAI_APPELS.vbsd" ;;
  *RestartCount*id-meteo) if [ -e "$ESSAI_APPELS.boucle" ]; then echo 3; else echo 0; fi ;;
esac
exit 0
EOF
printf '#!/bin/sh\nexit 0\n' > "$t/bin/chown"
printf '#!/bin/sh\nexit 0\n' > "$t/bin/ip"
printf '#!/bin/sh\nexit 1\n' > "$t/bin/systemd-inhibit" # l'essai ne retient pas l'arrêt de cette machine
printf '#!/bin/sh\necho 127.0.0.1\n' > "$t/bin/hostname"
# Deux paquets du système en attente, et un redémarrage demandé : signalés, rien d'installé.
printf '#!/bin/sh\necho "apt-get $*" >> "$ESSAI_APPELS"\nprintf "Inst a (2 x)\\nInst b (2 x)\\n"\n' > "$t/bin/apt-get"
# Machine d'essai : x86-64 avec AVX2 et 4 Go, quelle que soit la vraie.
printf '#!/bin/sh\nif [ "$1" = -m ]; then cat "$METEO_MACHINE"; else exec /usr/bin/uname "$@"; fi\n' > "$t/bin/uname"
export METEO_MACHINE="$t/machine" METEO_CPUINFO="$t/cpuinfo" METEO_MEMINFO="$t/meminfo" METEO_PAUSE=0
echo x86_64 > "$METEO_MACHINE"; echo 'flags : sse avx avx2 bmi1' > "$METEO_CPUINFO"; echo 'MemTotal: 4000000 kB' > "$METEO_MEMINFO"
export RTKC_REDEMARRAGE="$t/reboot-required"; touch "$RTKC_REDEMARRAGE"
# Lancé sous root (CI, conteneur), update.sh poserait des unités systemd : l'essai se dit non-root.
printf '#!/bin/sh\nif [ "$1" = -u ]; then echo 1000; else exec /usr/bin/id "$@"; fi\n' > "$t/bin/id"
# Place libre factice : l'essai ne dépend pas du disque de la machine qui le lance.
printf '#!/bin/sh\necho x\necho "/dev/x 1000000000 0 500000000 0%% /"\n' > "$t/bin/df"
cat > "$t/bin/sleep" <<'EOF'
#!/usr/bin/env bash
if [ "$1" = 5 ] && [ -e "$ESSAI_APPELS.muet" ]; then exit 0; fi
exec /usr/bin/sleep "$@"
EOF
chmod +x "$t/bin/"*
export PATH="$t/bin:$PATH" ESSAI_APPELS="$t/appels" RTKC_MAINTENANCE_DIR="$t/maintenance" RTKC_MAJ_RUN="$t/run"
export GIT_AUTHOR_NAME=essai GIT_AUTHOR_EMAIL=essai@example.invalid GIT_COMMITTER_NAME=essai GIT_COMMITTER_EMAIL=essai@example.invalid

# Version A : update.sh et ce qu'il appelle, tels que dans ce dépôt.
git init -q -b main "$t/a"
mkdir -p "$t/a/deploy/caster" "$t/a/deploy/host" "$t/a/tiers/vbsd"
cp "$racine"/tiers/vbsd/{Dockerfile,lanceur.sh,journal.sh,supervision.sh,installer.sh} "$t/a/tiers/vbsd/"
mkdir -p "$t/a/c/rtkc-hub/src"; cp "$racine/deploy/reserve-disque.sh" "$t/a/deploy/"; cp "$racine/c/rtkc-hub/src/disque_reserve.h" "$t/a/c/rtkc-hub/src/"
cp "$racine/deploy/update.sh" "$racine/deploy/maintenance.sh" "$racine/deploy/git-depot.sh" "$racine/deploy/adresse-stations.py" "$racine/deploy/serveur-meteo.sh" "$racine/deploy/serveur-ginan.sh" "$racine"/deploy/suivi-maj.* "$t/a/deploy/"
cp "$racine/deploy/host/write-host-report.py" "$racine/deploy/host/unites.sh" "$t/a/deploy/host/"
cp "$racine/deploy/caster/preparer-conf.sh" "$racine"/deploy/caster/caster*.yaml "$t/a/deploy/caster/"
printf 'data/\nbackups/\n.env\n' > "$t/a/.gitignore"
git -C "$t/a" add -A && git -C "$t/a" commit -qm A
git clone -q --bare "$t/a" "$t/origine.git"
git -C "$t/origine.git" config receive.autogc false # le dépôt qui reçoit ne lit pas GIT_CONFIG_*
git clone -q "$t/origine.git" "$t/inst"
printf 'HUB_LAN_ADDR=127.0.0.1\nHUB_TLS_SANS=127.0.0.1\n' > "$t/inst/.env"
mkdir -p "$t/inst/data/antex" "$t/inst/data/host" && echo factice > "$t/inst/data/antex/igs20.atx"

# Version B : update.sh gagne une étape (une trace écrite juste après les nouveautés d'installation).
git clone -q "$t/origine.git" "$t/b"
python3 - "$t/b/deploy/update.sh" <<'EOF'
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8").read()
ancre = "# Nouveautés d'installation appliquées à chaud"
assert s.count(ancre) == 1
s = s.replace(ancre, 'echo "étape de la version B" >> "$ESSAI_APPELS"\n' + ancre)
open(p, "w", encoding="utf-8").write(s)
EOF
git -C "$t/b" commit -qam B && git -C "$t/b" push -q origin main
B=$(git -C "$t/b" rev-parse HEAD)

(cd "$t/inst" && bash deploy/update.sh main > "$t/sortie" 2>&1) && code=0 || code=$?
verifier '[ "$code" = 0 ]' "mise à jour A → B : code 0 ($code)"
verifier '[ "$(git -C "$t/inst" rev-parse HEAD)" = "$B" ]' "mise à jour A → B : installation à la version B"
verifier 'grep -q "étape de la version B" "$t/appels"' "1. l'étape ajoutée par B est faite"
verifier 'grep -q "la suite est faite par la nouvelle version" "$t/sortie"' "1. la relance est annoncée"
verifier '[ "$(grep -c pg_dump "$t/appels")" = 1 ]' "2. une seule copie de la base"
verifier '[ "$(grep -c "==> Récupération" "$t/sortie")" = 1 ]' "2. une seule récupération"
verifier '[ "$(ls "$t/inst/backups"/hub-avant-maj-*.sql.gz | wc -l)" = 1 ]' "2. un seul fichier de copie de la base"
verifier '[ "$(wc -l < "$t/maintenance/journal.jsonl")" = 1 ] && [ ! -e "$t/maintenance/en-cours.json" ]' "3. une seule maintenance, close"
verifier 'grep -q "\"code\": 0" "$t/maintenance/journal.jsonl"' "3. maintenance close avec le code 0"
verifier '[ -f "$t/inst/data/caster-conf/caster.yaml" ]' "préparation du caster faite (data/caster-conf/caster.yaml)"
suivi() { python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$t/inst/data/host/maj-suivi.json" "$1"; }
verifier '[ "$(suivi etat)" = reussie ] && [ "$(grep -c "éteignez pas" "$t/sortie")" = 1 ]' "un seul suivi de part et d'autre de la relance, dit réussi"

# Version C : un autre fichier change, update.sh non : pas de relance.
echo "version C" > "$t/b/NOTES"
git -C "$t/b" add NOTES && git -C "$t/b" commit -qm C && git -C "$t/b" push -q origin main
: > "$t/appels"
(cd "$t/inst" && bash deploy/update.sh main > "$t/sortie" 2>&1) && code=0 || code=$?
verifier '[ "$code" = 0 ] && [ -f "$t/inst/NOTES" ]' "mise à jour B → C : code 0, installation à la version C"
verifier '! grep -q "la suite est faite par la nouvelle version" "$t/sortie"' "4. update.sh inchangé : aucune relance"
verifier '[ "$(grep -c pg_dump "$t/appels")" = 1 ]' "4. une seule copie de la base"
verifier '[ "$(grep -c "Système : 2 mise(s) à jour en attente" "$t/sortie")" = 1 ] && grep -q "redémarrage de la machine est nécessaire" "$t/sortie"' "6. système : mises à jour et redémarrage signalés"
verifier 'grep -q "^apt-get -s " "$t/appels" && ! grep "^apt-get" "$t/appels" | grep -qv "^apt-get -s "' "6. système : apt-get en simulation seulement"
rm "$RTKC_REDEMARRAGE"; printf '#!/bin/sh\nexit 100\n' > "$t/bin/apt-get"
(cd "$t/inst" && bash deploy/update.sh main > "$t/sortie" 2>&1) && code=0 || code=$?
verifier '[ "$code" = 0 ] && grep -q "Déjà à jour" "$t/sortie" && ! grep -q "Système :" "$t/sortie"' "6. rien en attente, ou apt-get en échec : rien n'est dit, code 0"

# Version D, publiée (v9.0.0) : update.sh change encore ; main avance ensuite. « --version » survit à la relance.
mkdir -p "$t/b/deploy/host"; cp "$racine/deploy/host/versions_publiees.py" "$t/b/deploy/host/"
git -C "$t/b" add -A && git -C "$t/b" commit -qm "outil" && git -C "$t/b" push -q origin main
(cd "$t/inst" && bash deploy/update.sh main > "$t/sortie" 2>&1)
sed -i 's/étape de la version B/étape de la version D/' "$t/b/deploy/update.sh"
git -C "$t/b" commit -qam D && git -C "$t/b" tag v9.0.0
D=$(git -C "$t/b" rev-parse HEAD)
echo '{"format": 1, "versions": [{"version": "9.0.0", "etiquette": "v9.0.0", "publiee_le": "2026-01-01T00:00:00Z"}]}' > "$t/b/deploy/versions-publiees.json"
git -C "$t/b" add -A && git -C "$t/b" commit -qm "liste" && git -C "$t/b" push -q origin main v9.0.0
: > "$t/appels"
(cd "$t/inst" && bash deploy/update.sh --version v9.0.0 > "$t/sortie" 2>&1) && code=0 || code=$?
verifier '[ "$code" = 0 ] && [ "$(git -C "$t/inst" rev-parse HEAD)" = "$D" ]' "5. --version : la version demandée, pas la tête de main (code $code)"
verifier 'grep -q "la suite est faite par la nouvelle version" "$t/sortie" && grep -q "étape de la version D" "$t/appels"' "5. --version : suite faite par la nouvelle version"
verifier '[ "$(grep -c pg_dump "$t/appels")" = 1 ] && [ "$(grep -c "docker compose build" "$t/appels")" = 1 ]' "5. --version : une copie de la base, une construction"
verifier '! git -C "$t/inst" rev-parse -q --verify refs/rtkc/maj-avant' "5. --version : rien d'inachevé"

# 7. Sans option. « v » : un hub posé par installer-debian.sh (HEAD détaché sur l'étiquette publiée v9.0.0).
nouveau() { # dossier, commit : un hub installé sur ce commit, HEAD détaché, code en service
  git clone -q "$t/origine.git" "$t/$1"
  git -C "$t/$1" update-ref --no-deref HEAD "$(git -C "$t/$1" rev-parse "$2^{commit}")"; git -C "$t/$1" reset -q --hard
  git -C "$t/$1" update-ref refs/rtkc/maj-faite HEAD
  cp "$t/inst/.env" "$t/$1/"; mkdir -p "$t/$1/data"; cp -r "$t/inst/data/antex" "$t/$1/data/"; mkdir "$t/$1/data/host"
}
maj() { # dossier, options… : code dans $code, sortie dans $t/sortie
  local d=$1; shift; : > "$t/appels"
  (cd "$t/$d" && bash deploy/update.sh "$@" > "$t/sortie" 2>&1) && code=0 || code=$?
}
sur() { [ "$(git -C "$t/$1" rev-parse HEAD)" = "$(git -C "$t/b" rev-parse "$2^{commit}")" ]; }
construit() { grep -q "docker compose build" "$t/appels"; }
etiqueter() { echo "$1" > "$t/b/NOTES"; git -C "$t/b" commit -qam "$1"; git -C "$t/b" tag "$1"; }
liste() { # étiquette:suspendue… ; main est poussée, un commit au-delà de la dernière étiquette
  python3 -c 'import json, sys
print(json.dumps({"format": 1, "versions": [{"version": e[1:], "etiquette": e, "publiee_le": "2026-01-01T00:00:00Z",
    "suspendue": s == "true"} for e, s in (a.split(":") for a in sys.argv[1:])]}))' "$@" > "$t/b/deploy/versions-publiees.json"
  git -C "$t/b" add -A; git -C "$t/b" commit -q --allow-empty -m liste; git -C "$t/b" push -q origin main --tags
}

L=$(git -C "$t/b" rev-parse HEAD) # un commit de main, sans étiquette
nouveau v "$D"
maj v
verifier '[ "$code" = 0 ] && sur v v9.0.0 && ! construit && ! grep -q pg_dump "$t/appels"' "7. version en place, rien de plus récent : rien n'est changé, main n'est pas prise"
verifier 'grep -q "Version v9.0.0 en place : aucune version plus récente" "$t/sortie" && grep -q "update.sh main" "$t/sortie"' "7. ... et c'est dit"
maj inst
verifier '[ "$code" = 0 ] && sur inst v9.0.0 && ! construit' "7. pareil sur un clone de main où « --version » a installé cette version"
maj v --reconstruire
verifier '[ "$code" = 0 ] && sur v v9.0.0 && construit' "7. --reconstruire : la version en place est reconstruite, main n'est pas prise"
etiqueter v9.1.0; etiqueter v9.2.0-rc.1; etiqueter v9.3.0; liste v9.0.0:false v9.1.0:false v9.2.0-rc.1:false v9.3.0:true
nouveau rc v9.2.0-rc.1
mv "$t/origine.git" "$t/origine.partie"; maj v; mv "$t/origine.partie" "$t/origine.git"
verifier '[ "$code" = 1 ] && sur v v9.0.0 && ! construit && grep -q "injoignable" "$t/sortie"' "7. hors ligne : refusée, rien n'est changé"
touch "$t/appels.ratee"; maj v; rm "$t/appels.ratee"
verifier '[ "$code" != 0 ] && sur v v9.1.0' "7. dernière version publiée prise : ni candidate, ni suspendue, ni main"
verifier 'python3 -c "import json, sys; sys.exit(json.load(open(sys.argv[1]))[\"action\"] != \"hub-update@v9.1.0\")" "$t/v/data/host/maj-suivi.json"' "7. suivi : la demande que « Reprendre » refait est cette version"
maj v
verifier '[ "$code" = 0 ] && sur v v9.1.0 && construit && ! git -C "$t/v" rev-parse -q --verify refs/rtkc/maj-avant' "7. construction ratée, relancée sans option : la même version est finie"
maj rc
verifier '[ "$code" = 0 ] && sur rc v9.2.0-rc.1 && ! construit' "7. candidate en place : gardée, ni recul ni version suspendue"
liste v9.0.0:false v9.1.0:true v9.2.0-rc.1:false
# Reste d'une mise à jour coupée pendant la mise en place des fichiers, puis version suivante suspendue.
git -C "$t/v" fetch -q; git -C "$t/v" update-ref refs/rtkc/maj-cible origin/main; git -C "$t/v" update-ref refs/rtkc/maj-avant HEAD
echo "à moitié" > "$t/v/deploy/versions-publiees.json"; touch -d 2000-01-01 "$t/v/.git/index.lock"
maj v
verifier '[ "$code" = 0 ] && sur v v9.1.0 && ! construit && grep -q "v9.1.0, est suspendue" "$t/sortie"' "7. version en place suspendue, sans suite : dit, ni recul ni main"
verifier '[ -z "$(git -C "$t/v" status --porcelain --untracked-files=no)" ] && ! git -C "$t/v" rev-parse -q --verify refs/rtkc/maj-cible && ! git -C "$t/v" rev-parse -q --verify refs/rtkc/maj-avant' "7. ... et les fichiers d'une mise à jour coupée sont remis en état"
etiqueter v9.2.0-rc.2; liste v9.0.0:false v9.1.0:false v9.2.0-rc.1:false v9.2.0-rc.2:false; maj rc
verifier '[ "$code" = 0 ] && sur rc v9.2.0-rc.2 && construit' "7. candidate en place : la candidate suivante est prise"
maj v main
verifier '[ "$code" = 0 ] && sur v main && construit' "7. « update.sh main » sur une version : dernier code de main"
echo suite > "$t/b/NOTES"; git -C "$t/b" commit -qam suite; git -C "$t/b" push -q origin main; maj v
verifier '[ "$code" = 0 ] && sur v main && construit' "7. passé volontairement à main : sans option, main reste suivie"
maj v
verifier '[ "$code" = 0 ] && grep -q "Déjà à jour (main)" "$t/sortie"' "7. hub plus récent que la dernière version : « déjà à jour », comme avant"
nouveau m "$L"; git -C "$t/m" checkout -q -B main; maj m
verifier '[ "$code" = 0 ] && sur m main && construit' "7. hub suivi sur main : sans option, dernier code de main, comme avant"
verifier '[ -z "$(git -C "$t/m" for-each-ref refs/rtkc/etiquettes)" ] && ! grep -q "ersion publiée\|en place" "$t/sortie"' "7. ... sans même chercher les versions publiées"
# Hub qui suit main, arrêté pile sur un commit publié ensuite : main reste suivie, sur une branche ou détaché.
nouveau s "$L"; git -C "$t/s" checkout -q -B main; nouveau sd "$L"
etiqueter v9.4.0; git -C "$t/b" push -q origin main --tags; maj s; maj sd main
git clone -q "$t/origine.git" "$t/c"; cp -r "$t/s/.env" "$t/s/data" "$t/c/"
git clone -q "$t/origine.git" "$t/e" --branch v9.4.0 2>/dev/null; cp -r "$t/s/.env" "$t/s/data" "$t/e/"; git -C "$t/e" update-ref refs/rtkc/maj-faite HEAD
verifier 'sur s v9.4.0 && sur sd v9.4.0 && sur c v9.4.0' "7. trois hubs qui suivent main, sur le futur commit de v9.4.0"
liste v9.0.0:false v9.1.0:false v9.4.0:false
maj e
verifier '[ "$code" = 0 ] && sur e v9.4.0 && ! construit' "7. clone posé à la main sur l'étiquette (docs/publication.md) : main n'est pas prise"
for d in s sd c; do
  maj "$d"
  verifier '[ "$code" = 0 ] && sur "$d" main && construit && ! grep -q "en place" "$t/sortie"' "7. commit publié après coup ($d) : main reste suivie"
done
nouveau x v9.3.0; maj x
verifier '[ "$code" = 0 ] && sur x main' "7. étiquette jamais publiée (absente de la liste) : la branche est suivie, comme avant"

# 8. Serveur météo inclus. « m » suit main. « M » : les appels faits avec le profil du serveur météo.
suivant() { echo "$1" > "$t/b/NOTES"; git -C "$t/b" commit -qam "$1"; git -C "$t/b" push -q origin main; }
rang() { grep -nx "$1" "$t/appels" | head -1 | cut -d: -f1; }
M='docker compose --profile meteo-inclus'
pris() { grep -qx "$M pull -q open-meteo" "$t/appels"; }
lance() { grep -qx "$M up -d --no-deps open-meteo" "$t/appels"; }
suivant meteo-1; touch "$t/appels.sans-meteo"; maj m
verifier '[ "$code" = 0 ] && sur m main && pris && lance && [ "$(rang "docker compose up -d --remove-orphans")" -lt "$(rang "$M pull -q open-meteo")" ]' "8. image météo absente : le hub démarre d'abord, le serveur météo est pris et lancé ensuite"
verifier 'grep -q "La météo reste éteinte tant qu" "$t/sortie"' "8. ... la sortie dit que la météo reste éteinte"
suivant meteo-2; touch "$t/appels.sans-meteo" "$t/appels.ghcr-panne"; maj m
verifier '[ "$code" = 0 ] && sur m main && grep -qx "docker compose up -d --remove-orphans" "$t/appels" && ! lance' "8. dépôt d'images en panne : le hub démarre, le serveur météo n'est pas lancé (code $code)"
verifier 'grep -q "Le serveur météo n.a pas pu être installé, il sera réessayé" "$t/sortie" && ! git -C "$t/m" rev-parse -q --verify refs/rtkc/maj-avant' "8. ... c'est dit, et la mise à jour est finie et réussie"
maj m
verifier '[ "$code" = 0 ] && grep -q "Déjà à jour" "$t/sortie" && grep -q "il sera réessayé" "$t/sortie" && ! grep -q "compose .*up" "$t/appels"' "8. déjà à jour, dépôt toujours en panne : dit, rien n'est coupé"
rm "$t/appels.ghcr-panne"; maj m
verifier '[ "$code" = 0 ] && pris && lance && ! construit && ! grep -q "remove-orphans" "$t/appels"' "8. déjà à jour, dépôt revenu : le serveur météo seul est installé, le hub n'est pas touché"
maj m
verifier '[ "$code" = 0 ] && ! pris' "8. image en place : plus rien n'est téléchargé"
# Refus : ni téléchargement ni lancement, à une mise à jour comme « déjà à jour », image présente ou non.
echo 'HUB_METEO=off   # pas de météo' >> "$t/m/.env"; touch "$t/appels.sans-meteo"
for suite in meteo-3 ""; do
  [ -z "$suite" ] || suivant "$suite"; maj m
  verifier '[ "$code" = 0 ] && sur m main && ! pris && ! lance && grep -qx "$M rm -sf open-meteo" "$t/appels" && grep -q "HUB_METEO=off" "$t/sortie"' "8. HUB_METEO=off (${suite:-déjà à jour}) : jamais téléchargé ni relancé, retiré s'il était là"
done
# Machines où il ne peut pas marcher, ou n'a pas été essayé : pas lancé d'office ; HUB_METEO=on l'essaie.
sed -i '/^HUB_METEO=/d' "$t/m/.env"
essai_machine() { # fichier, contenu, motif attendu, nom
  motif=$3; cp "$1" "$t/garde"; echo "$2" > "$1"; maj m
  verifier '[ "$code" = 0 ] && ! pris && ! lance && grep -q "$motif" "$t/sortie" && grep -q "HUB_METEO=on" "$t/sortie"' "8. $4 : pas lancé d'office, et c'est dit"
  cp "$t/garde" "$1"
}
essai_machine "$METEO_MACHINE" aarch64 "pas encore été essayé" "Raspberry Pi (aarch64)"
verifier 'grep -qx "$M rm -sf open-meteo" "$t/appels"' "8. ... et retiré s'il tournait encore (HUB_METEO=on, puis remis à vide)"
essai_machine "$METEO_CPUINFO" 'flags : sse sse2 avx' "AVX2" "processeur sans AVX2"
essai_machine "$METEO_MEMINFO" 'MemTotal: 1000000 kB' "mémoire" "1 Go de mémoire"
echo HUB_METEO=on >> "$t/m/.env"; echo aarch64 > "$METEO_MACHINE"; maj m
verifier '[ "$code" = 0 ] && pris && lance' "8. HUB_METEO=on : essayé quand même"
echo x86_64 > "$METEO_MACHINE"; touch "$t/appels.boucle"; maj m
verifier '[ "$code" = 0 ] && lance && grep -qx "$M rm -sf open-meteo" "$t/appels" && grep -q "retiré" "$t/sortie"' "8. serveur météo qui s'arrête dès son lancement : retiré, au lieu d'être relancé sans fin"
rm "$t/appels.boucle"; echo 'HUB_METEO=peut-être' >> "$t/m/.env"; maj m
verifier '[ "$code" = 0 ] && ! pris && ! lance && grep -q "pas compris" "$t/sortie"' "8. HUB_METEO illisible : rien n'est lancé, et c'est dit"
sed -i '/^HUB_METEO=/d' "$t/m/.env"; printf 'OPEN_METEO_MEMORY=1g\nCOMPOSE_PROFILES=vbs,meteo\n' >> "$t/m/.env"; maj m
verifier '[ "$code" = 0 ] && grep -q "OPEN_METEO_… et le profil « meteo » n.ont plus d.effet" "$t/sortie"' "8. anciennes lignes OPEN_METEO_… et profil « meteo » : signalés comme sans effet"

# 9. Moteur du VBS : ancien COMPOSE_PROFILES=vbs dans .env (ajouté ci-dessus), construit à part après le hub.
V='docker compose --profile vbs-moteur'
touch "$t/appels.vbs" "$t/appels.vbs-panne"; suivant vbs-1; VBS_PAUSE=0 maj m
verifier '[ "$code" = 0 ] && sur m main && [ "$(rang "docker compose up -d --remove-orphans")" -lt "$(rang "$V build -q vbsd")" ]' "9. moteur du VBS impossible à construire : le hub est à jour d'abord, code 0 ($code)"
verifier 'grep -q "Le moteur du VBS n.a pas pu être installé" "$t/sortie" && grep -q "n.a plus d.effet et peut être retiré" "$t/sortie"' "9. ... c'est dit, et l'ancien profil aussi"
rm "$t/appels.vbs-panne"; VBS_PAUSE=0 maj m
verifier '[ "$code" = 0 ] && ! construit && grep -qx "$V build -q vbsd" "$t/appels" && grep -qx "$V up -d --no-deps vbsd" "$t/appels"' "9. déjà à jour : le moteur seul est réessayé, puis lancé"

# 10. Panne entre la construction et le redémarrage. L'image locale a
# survécu, mais ses programmes sont vides. Ne jamais la mettre en service.
suivant image-vide
touch "$t/appels.vide"; maj m main
verifier '[ "$code" = 0 ] && [ "$(grep -cx sonde-image "$t/appels")" = 2 ] && [ "$(grep -c "^docker compose build --no-cache backoffice$" "$t/appels")" = 1 ] && [ "$(rang "docker compose build --no-cache backoffice")" -lt "$(rang "docker compose up -d --remove-orphans")" ]' "10. une seule reconstruction sans cache, image relue avant de démarrer"

suivant image-incomplete
touch "$t/appels.vide" "$t/appels.irreparable"; maj m main
verifier '[ "$code" != 0 ] && [ "$(grep -cx sonde-image "$t/appels")" = 2 ] && ! grep -q "^docker compose up" "$t/appels" && ! git -C "$t/m" rev-parse --verify -q refs/rtkc/maj-faite' "10. image encore incomplète, aucune bascule ni réussite enregistrée"
rm -f "$t/appels.vide" "$t/appels.irreparable"
maj m main
verifier '[ "$code" = 0 ] && construit && [ "$(grep -cx sonde-image "$t/appels")" = 1 ] && ! grep -q "^docker compose build --no-cache" "$t/appels"' "10. nouvelle tentative, une bonne image ne se reconstruit pas deux fois"

# 11. Les services qui ne répondent pas empêchent de déclarer la mise à jour terminée.
suivant muet
touch "$t/appels.muet"; maj m main
verifier '[ "$code" != 0 ] && grep -q "^docker compose up" "$t/appels" && ! git -C "$t/m" rev-parse --verify -q refs/rtkc/maj-faite' "11. services muets, aucune réussite enregistrée"
rm -f "$t/appels.muet"; maj m main
verifier '[ "$code" = 0 ] && construit && [ "$(git -C "$t/m" rev-parse refs/rtkc/maj-faite)" = "$(git -C "$t/m" rev-parse HEAD)" ]' "11. après le silence, reprise et vérification avant de conclure"

if [ "$echecs" -ne 0 ]; then
  echo "--- sortie de la dernière mise à jour ---"
  cat "$t/sortie"
fi
echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
