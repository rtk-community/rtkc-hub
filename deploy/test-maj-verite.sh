#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Mise à jour demandée depuis Vigie : compte rendu vrai, dépôt cloné par un compte ordinaire, version
# non vérifiable, scripts montés rechargés, recherche et installation d'une version publiée précise. Le vrai deploy/host/rtkc-hub-host.sh et le vrai
# deploy/update.sh tournent dans un dossier jetable ; apt-get, docker, systemctl… sont des doublures.
# Aucun réseau, aucun conteneur, aucun réglage git global.
#
#   deploy/test-maj-verite.sh [DOSSIER]   DOSSIER : dépôt essayé (défaut : celui de ce script)
#
# Propriétaire du dépôt : joué deux fois. Toujours avec une doublure de setpriv, git étant mis en
# refus par sa propre variable d'essai GIT_TEST_ASSUME_DIFFERENT_OWNER ; en plus, sous root, avec un
# vrai changement de compte et un dépôt d'un autre numéro.
set -euo pipefail
racine=$(cd "${1:-$(dirname "$0")/..}" && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
chmod 755 "$t"
vrai_id=$(id -u)
if [ "$vrai_id" = 0 ] && ! setpriv --reuid=54321 --regid=54321 --clear-groups test -x "$t"; then
  echo "Essai impossible : ${TMPDIR:-/tmp} n'est pas accessible aux autres comptes ; choisir un autre TMPDIR." >&2
  exit 2
fi
n=0 echecs=0
verifier() {
  n=$((n + 1))
  if eval "$1"; then echo "ok    $2"; else echecs=$((echecs + 1)); echo "ÉCHEC $2"; fi
}

# ---- doublures
mkdir -p "$t/bin" "$t/etat"
cat > "$t/bin/docker" <<'EOS'
#!/usr/bin/env bash
echo "docker $*" >> "$ESSAI/appels"
if [ -e "$ESSAI/recherche" ]; then
  printf '%q ' "$@" >> "$ESSAI/recherche"
  printf '\n' >> "$ESSAI/recherche"
fi
case "$*" in
  *pg_dump*)
    [ -e "$ESSAI/etat/base-tronquee" ] && { echo "-- base factice"; exit 0; }
    printf -- '-- base factice\n-- PostgreSQL database dump complete\n' ;;
  "compose config --format json") echo '{"services":{"backoffice":{"image":"rtkc-hub/hub:local"}}}' ;;
  "compose build") if [ -e "$ESSAI/etat/construction-ratee" ]; then echo "construction ratée"; exit 1; fi ;;
  "image prune"*) if [ -e "$ESSAI/etat/nettoyage-refuse" ]; then echo "démon Docker injoignable"; exit 1; fi ;;
  "compose ps -q backoffice"|"compose ps -q caster") echo "id-$4" ;;
  *State.Health*id-backoffice|*State.Health*id-caster) echo healthy ;;
  "compose ps -q "*) if [ -e "$ESSAI/etat/demarre-$4" ]; then echo "id-$4"; else echo "no such service: $4" >&2; exit 1; fi ;;
  "inspect --format {{.State.StartedAt}} id-"*) cat "$ESSAI/etat/demarre-${4#id-}" ;;
esac
exit 0
EOS
cat > "$t/bin/apt-get" <<'EOS'
#!/bin/sh
case "$*" in
  "-y -q upgrade")
    if [ -e "$ESSAI/etat/apt-echoue" ]; then echo "E: dépôt injoignable"; exit 100; fi
    echo "0 mis à jour" ;;
  update*)  # comme le vrai : sans Error-Mode=any, un dépôt injoignable n'est qu'un avertissement
    [ ! -e "$ESSAI/etat/apt-hors-ligne" ] || case "$*" in *Error-Mode=any*) exit 100 ;; esac ;;
  "-s upgrade")
    [ ! -e "$ESSAI/etat/apt-casse" ] || exit 100
    [ ! -e "$ESSAI/etat/apt-beaucoup" ] || seq -f 'Inst paquet-au-nom-bien-long-numero-%g [3.0-1] (3.0-2 Debian:13 [amd64])' 3000
    [ ! -e "$ESSAI/etat/apt-attente" ] || echo "Inst openssl [3.0-1] (3.0-2 Debian:13 [amd64])" ;;
esac
exit 0
EOS
# Compte root ou non, même déroulé : le changement de compte est noté, puis fait « pour de faux ».
printf '#!/bin/sh\nif [ "$1" = -u ]; then cat "$ESSAI/etat/uid"; else exec /usr/bin/id "$@"; fi\n' > "$t/bin/id"
cat > "$t/bin/setpriv" <<'EOS'
#!/usr/bin/env bash
echo "setpriv HOME=$HOME $*" >> "$ESSAI/appels"
while [[ "$1" == --* ]]; do shift; done
unset GIT_TEST_ASSUME_DIFFERENT_OWNER
exec "$@"
EOS
cat > "$t/bin/stat" <<'EOS'
#!/usr/bin/env bash
if [ -e "$ESSAI/etat/proprietaire" ] && [ "$1 $2" = "-c %u" ]; then cat "$ESSAI/etat/proprietaire"; else exec /usr/bin/stat "$@"; fi
EOS
for f in chown ip systemctl journalctl vcgencmd smartctl; do printf '#!/bin/sh\nexit 0\n' > "$t/bin/$f"; done
# Place toujours suffisante : l'essai ne dépend pas du disque de cette machine (le refus : test_reserve_disque.py).
printf '#!/bin/sh\necho x\necho "/dev/x 1000000000 0 500000000 0%% /"\n' > "$t/bin/df"
printf '#!/bin/sh\nexit 1\n' > "$t/bin/systemd-inhibit" # l'essai ne retient pas l'arrêt de cette machine
printf '#!/bin/sh\necho 127.0.0.1\n' > "$t/bin/hostname"
chmod 755 "$t/bin/"*
export PATH="$t/bin:$PATH" ESSAI="$t" RTKC_MAINTENANCE_DIR="$t/maintenance" RTKC_MAJ_RUN="$t/run" HOME="$t/maison"
export GIT_CONFIG_NOSYSTEM=1
# Pas d'entretien de git en arrière-plan : il écrirait encore pendant le ménage final.
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=maintenance.auto GIT_CONFIG_VALUE_0=false
export GIT_AUTHOR_NAME=essai GIT_AUTHOR_EMAIL=essai@example.invalid GIT_COMMITTER_NAME=essai GIT_COMMITTER_EMAIL=essai@example.invalid
unset SUDO_USER SUDO_UID SUDO_GID
mkdir -p "$HOME"
echo 1000 > "$t/etat/uid"

# ---- un dépôt d'origine, une installation
git init -q -b main "$t/a"
cp -R "$racine/deploy" "$t/a/"
mkdir -p "$t/a/tiers"; cp -R "$racine/tiers/vbsd" "$racine/tiers/ginan" "$t/a/tiers/"
# Étapes d'update.sh qui écrivent hors du dossier (unités systemd, outil WireGuard) : factices, pour
# ne jamais toucher à la machine qui lance l'essai.
echo 'rtkc_poser_unite() { cat > /dev/null; }
rtkc_unites_sauvegarde() {
  test -s "$1/deploy/host/rtkc-hub-sauvegarde.path" && test -s "$1/deploy/host/rtkc-hub-sauvegarde.service"
}' > "$t/a/deploy/host/unites.sh"
echo 'poser_wg_apply() { :; }' > "$t/a/deploy/host/wg-apply.sh"
printf 'data/\nbackups/\n.env\n' > "$t/a/.gitignore"
git -C "$t/a" add -A && git -C "$t/a" commit -qm A
git clone -q --bare "$t/a" "$t/origine.git"
git -C "$t/origine.git" config receive.autogc false # le dépôt qui reçoit ne lit pas GIT_CONFIG_*
git clone -q "$t/origine.git" "$t/inst"
git clone -q "$t/origine.git" "$t/b"
I=$t/inst
printf 'HUB_LAN_ADDR=127.0.0.1\nHUB_TLS_SANS=127.0.0.1\n' > "$I/.env"
mkdir -p "$I/data/antex" "$I/data/host" && echo factice > "$I/data/antex/igs20.atx"
echo 2020-01-01T00:00:00Z > "$I/data/host/agent-installed"

demander() {  # une demande de Vigie, puis un passage du minuteur de l'hôte
  : > "$t/appels"
  rm -f "$I/data/host/action-result.json" "$I/data/host/updates.json"
  [ -z "$1" ] || python3 - "$1" "$I/data/host/request.json" <<'EOS'
import datetime, json, sys, uuid
t = datetime.datetime.now(datetime.timezone.utc)
f = lambda d: d.strftime('%Y-%m-%dT%H:%M:%SZ')
json.dump({'action': sys.argv[1], 'id': t.strftime('%Y-%m-%dT%H:%M:%S.%fZ'), 'requested_at': f(t),
           'not_after': f(t + datetime.timedelta(minutes=10)), 'requested_by': 'essai'}, open(sys.argv[2], 'w'))
EOS
  HUB_DIR="$I" bash "$I/deploy/host/rtkc-hub-host.sh" > "$t/sortie" 2>&1 || true
}
lire() { python3 -c 'import json,sys; print(json.dumps(json.load(open(sys.argv[1])).get(sys.argv[2])))' "$I/data/host/$1" "$2"; }
publier() { git -C "$t/b" add -A && git -C "$t/b" commit -qm "$1" && git -C "$t/b" push -q origin main; }
tete() { git --git-dir="$1" rev-parse HEAD; }

echo "== compte rendu : le vrai résultat du programme"
demander upgrade
verifier '[ "$(lire action-result.json ok)" = true ]' "paquets : une réussite est dite réussie"
touch "$t/etat/apt-echoue"; demander upgrade; rm "$t/etat/apt-echoue"
verifier '[ "$(lire action-result.json ok)" = false ]' "paquets : un échec d'apt-get est dit en échec"
verifier 'lire action-result.json output | grep -q "E: d"' "paquets : la sortie est gardée"
demander prune
verifier '[ "$(lire action-result.json ok)" = true ]' "nettoyage : une réussite est dite réussie"
touch "$t/etat/nettoyage-refuse"; demander prune; rm "$t/etat/nettoyage-refuse"
verifier '[ "$(lire action-result.json ok)" = false ]' "nettoyage : l'échec de la première étape est dit en échec"
touch "$t/etat/base-tronquee"; demander hub-update; rm "$t/etat/base-tronquee"
verifier '[ "$(lire action-result.json ok)" = false ]' "hub : une mise à jour refusée est dite en échec"
verifier '! grep -q "compose build" "$t/appels"' "hub : rien n'a été construit"

echo "== scripts montés"
echo 2099-01-01T00:00:00.123456789Z > "$t/etat/demarre-backup"
echo 1 > "$t/b/NOTES"; publier "autre fichier"
demander hub-update
verifier '[ "$(lire action-result.json ok)" = true ] && grep -q "compose up" "$t/appels" && ! grep -q force-recreate "$t/appels"' "script plus ancien que le conteneur : rien n'est recréé"
date -u -d '1 hour ago' +%FT%T.123456789Z > "$t/etat/demarre-backup"
touch -d '2 hours ago' "$I/deploy/backup.sh" "$I/deploy/frontal/certbot.sh" "$I/tiers/ginan/lanceur.sh"
echo "# correction" >> "$t/b/deploy/backup.sh"; publier "sauvegarde corrigée"
demander hub-update
verifier '[ "$(lire action-result.json ok)" = true ]' "hub : une mise à jour faite est dite réussie"
verifier 'grep -q "# correction" "$I/deploy/backup.sh"' "la correction de backup.sh est récupérée"
verifier 'grep -qx "docker compose up -d --no-deps --force-recreate backup" "$t/appels"' "backup.sh changé : le conteneur backup est recréé"
verifier '[ "$(grep -n "up -d --remove-orphans" "$t/appels" | cut -d: -f1)" -lt "$(grep -n force-recreate "$t/appels" | cut -d: -f1 | head -1)" ]' "recréé après le redémarrage général"
verifier '! grep -q "force-recreate certbot" "$t/appels"' "certbot absent : jamais lancé"
cp "$t/etat/demarre-backup" "$t/etat/demarre-certbot"
date -u -d 'now + 1 hour' +%FT%TZ > "$t/etat/demarre-backup"
echo "# correction" >> "$t/b/deploy/frontal/certbot.sh"; publier "certbot corrigé"
demander hub-update
verifier '[ "$(grep -c force-recreate "$t/appels")" = 1 ] && grep -q "force-recreate certbot" "$t/appels"' "certbot.sh changé : lui seul est recréé"
date -u -d 'now + 1 hour' +%FT%TZ | tee "$t/etat/demarre-certbot" > "$t/etat/demarre-ginan"
echo 2 > "$t/b/NOTES"; publier "autre fichier"
demander hub-update
verifier 'grep -q "compose up" "$t/appels" && ! grep -q force-recreate "$t/appels"' "ginan : script plus ancien que le conteneur, rien n'est recréé"
date -u -d '1 hour ago' +%FT%TZ > "$t/etat/demarre-ginan"
echo "# correction" >> "$t/b/tiers/ginan/lanceur.sh"; publier "ginan corrigé"
demander hub-update
verifier '[ "$(grep -c force-recreate "$t/appels")" = 1 ] && grep -q "force-recreate ginan$" "$t/appels"' "ginan/lanceur.sh changé : lui seul est recréé"
rm "$t/etat/demarre-ginan"

echo "== restauration à reprendre : mise à jour lancée à la main"
echo 3 > "$t/b/NOTES"; publier "pendant une restauration"
lancer() { : > "$t/appels"; code=0; "$I/deploy/update.sh" > "$t/sortie" 2>&1 < /dev/null || code=$?; }
mkdir -p "$I/data/backup/.vigie"; : > "$I/data/backup/.vigie/reprise.json"; avant=$(tete "$I/.git")
lancer
verifier '[ "$code" = 75 ] && grep -q "restauration.*en cours de reprise" "$t/sortie"' "refusée, avec sa raison"
verifier '[ "$(tete "$I/.git")" = "$avant" ] && ! grep -q "compose build\|pg_dump\|compose up" "$t/appels" && [ -e "$I/data/backup/.vigie/reprise.json" ]' "rien n'est récupéré, copié ni construit ; la reprise reste à faire"
rm "$I/data/backup/.vigie/reprise.json"; lancer
verifier '[ "$code" = 0 ] && [ "$(tete "$I/.git")" = "$(tete "$t/origine.git")" ]' "restauration reprise : la mise à jour passe"

echo "== version non vérifiable"
demander ""
verifier '[ "$(lire updates.json hub_behind)" = 0 ] && [ "$(lire updates.json hub_rev)" != "\"\"" ]' "dépôt lu, rien de nouveau : retard 0"
mv "$t/origine.git" "$t/origine.partie"; demander ""; mv "$t/origine.partie" "$t/origine.git"
verifier '[ "$(lire updates.json hub_behind)" = null ] && [ "$(lire updates.json hub_rev)" != "\"\"" ]' "dépôt distant injoignable : révision connue, retard non vérifiable"
git -C "$I" checkout -q -b essai && git -C "$I" push -q origin essai; demander ""
verifier '[ "$(lire updates.json hub_behind)" = 0 ]' "autre branche suivie, présente sur le dépôt distant : retard 0"
git --git-dir="$t/origine.git" branch -q -D essai; demander ""
verifier '[ "$(lire updates.json hub_behind)" = null ] && [ "$(lire updates.json hub_rev)" != "\"\"" ]' "branche suivie supprimée du dépôt distant : retard non vérifiable"
git -C "$I" checkout -q main && git -C "$I" branch -q -D essai
mv "$I/.git" "$t/git-parti"; demander ""; mv "$t/git-parti" "$I/.git"
verifier '[ "$(lire updates.json hub_rev)" = "\"\"" ] && [ "$(lire updates.json hub_behind)" = null ]' "pas de dépôt : version et retard non vérifiables, jamais 0"

echo "== paquets du système non vérifiables"
demander ""
verifier '[ "$(lire updates.json apt_count)" = 0 ]' "dépôts lus, rien en attente : 0"
touch "$t/etat/apt-hors-ligne"; demander ""
verifier '[ "$(lire updates.json apt_count)" = null ]' "dépôts injoignables, liste vide : non vérifiable, jamais 0"
touch "$t/etat/apt-attente"; demander ""; rm "$t/etat/apt-hors-ligne" "$t/etat/apt-attente"
verifier '[ "$(lire updates.json apt_count)" = 1 ]' "dépôts injoignables, un paquet déjà connu : il reste compté"
touch "$t/etat/apt-beaucoup"; demander ""; rm "$t/etat/apt-beaucoup"
verifier '[ "$(lire updates.json apt_count)" = 3000 ]' "très longue liste de paquets : comptée, le relevé est écrit"
touch "$t/etat/apt-casse"; demander ""; rm "$t/etat/apt-casse"
verifier '[ "$(lire updates.json apt_count)" = null ]' "liste d'apt-get illisible : non vérifiable, jamais 0"

echo "== versions publiées : recherche et installation d'une version précise"
versions() {  # versions ETIQUETTE:SUSPENDUE... : liste des versions publiées, poussée sur main
  python3 - "$t/b/deploy/versions-publiees.json" "$@" <<'EOS'
import json, sys
json.dump({"format": 1, "versions": [{"version": e[1:], "etiquette": e, "publiee_le": "2026-01-01T00:00:00Z", "gravite": "normale",
  "resume": {"fr": "Essai.", "en": "Test."}, "etalement": [[0, 100]], "suspendue": s == "true"}
  for e, s in (a.split(":") for a in sys.argv[2:])]}, open(sys.argv[1], "w"))
EOS
  publier "liste des versions"
}
etiqueter() { echo "$1" > "$t/b/NOTES"; publier "$1"; git -C "$t/b" tag "$1"; git -C "$t/b" push -q origin "$1"; }
etat_version() { python3 -c 'import json,sys; r=json.load(open(sys.argv[1]))["hub_releases"]; print(*([e["state"] for e in r["items"] if e["tag"]==sys.argv[2]] or ["absente"]))' "$I/data/host/updates.json" "$1"; }
releves() { python3 -c 'import json,sys; print(json.dumps(json.load(open(sys.argv[1]))["hub_releases"][sys.argv[2]]))' "$I/data/host/updates.json" "$1"; }
demander ""
verifier '[ "$(releves ok)" = true ] && [ "$(releves items)" = "[]" ] && [ ! -e "$I/data/host/hub-check-done" ]' "aucune version publiée : lu, liste vide"
etiqueter v9.0.1; V1=$(tete "$t/b/.git"); versions v9.0.1:false
demander upgrade; cp "$I/data/host/action-result.json" "$t/resultat"; avant=$(tete "$I/.git")
# Recherche : ne passe pas par « demander », qui efface le compte rendu.
python3 - "$I/data/host/request.json" <<'EOS'
import datetime, json, sys
t = datetime.datetime.now(datetime.timezone.utc)
f = lambda d: d.strftime('%Y-%m-%dT%H:%M:%SZ')
json.dump({'action': 'hub-check', 'id': t.strftime('%Y-%m-%dT%H:%M:%S.%fZ'), 'requested_at': f(t),
           'not_after': f(t + datetime.timedelta(minutes=10)), 'requested_by': 'essai'}, open(sys.argv[1], 'w'))
EOS
rm "$I/data/host/updates.json"; : > "$t/appels"; : > "$t/recherche"
HUB_DIR="$I" bash "$I/deploy/host/rtkc-hub-host.sh" > "$t/sortie" 2>&1
verifier '[ -s "$I/data/host/hub-check-done" ] && [ "$(etat_version v9.0.1)" = disponible ]' "recherche : la version est trouvée, l'agent est prévenu"
verifier 'cmp -s "$t/resultat" "$I/data/host/action-result.json"' "recherche : le compte rendu de la dernière action est gardé"
# Sans conteneur ni fichier Compose dans cette copie, le relevé ne peut faire
# qu'une seule lecture. Comparer tous les arguments, dans l'ordre et sans ajout.
printf '%s \n' 'ps -aq --no-trunc --filter label=com.docker.compose.service' > "$t/lecture"
verifier '[ "$(tete "$I/.git")" = "$avant" ] && cmp -s "$t/lecture" "$t/recherche"' "recherche : rien n'est installé"
printf '%s\n' 'compose up -d' >> "$t/recherche"
verifier '! cmp -s "$t/lecture" "$t/recherche"' "recherche : même une commande ajoutée après la lecture est refusée"
rm "$t/recherche"
demander hub-update@v9.0.1
verifier '[ "$(lire action-result.json ok)" = true ] && [ "$(lire action-result.json action)" = "\"hub-update@v9.0.1\"" ]' "version précise : installée"
verifier '[ "$(tete "$I/.git")" = "$V1" ] && [ "$V1" != "$(tete "$t/origine.git")" ] && grep -q "compose build" "$t/appels"' "exactement l'étiquette, alors que main est plus loin"
verifier '[ "$(etat_version v9.0.1)" = installee ] && [ "$(releves installed_tag)" = "\"v9.0.1\"" ] && [ "$(releves unfinished)" = false ]' "relevé d'après : version installée"
verifier '[ "$(git -C "$I" rev-parse --abbrev-ref HEAD)" = main ]' "l'installation reste sur la branche main"
demander hub-update
verifier '[ "$(lire action-result.json ok)" = true ] && [ "$(tete "$I/.git")" = "$(tete "$t/origine.git")" ]' "bouton « Mettre à jour le hub » : marche ensuite, dernier code de main"
demander hub-update@v9.0.1
verifier '[ "$(tete "$I/.git")" = "$(tete "$t/origine.git")" ] && lire action-result.json output | grep -q "rien n.a \|plus r" && ! grep -q "compose build" "$t/appels"' "hub plus récent que la version : ni retour en arrière ni construction"
etiqueter v9.0.15; versions v9.0.1:false v9.0.15:false
git -C "$I" pull -q; demander hub-update@v9.0.15
verifier '[ "$(lire action-result.json ok)" = false ] && lire action-result.json output | grep -q "jamais construit" && ! grep -q "compose build" "$t/appels" && ! grep -q deja_a_jour "$I/data/host/maj-suivi.json"' "version récupérée à la main (git pull), jamais construite : pas dite « déjà installée »"
demander hub-update
verifier '[ "$(lire action-result.json ok)" = true ] && grep -q "compose build" "$t/appels"' "... et la commande donnée la construit"
etiqueter v9.0.2; versions v9.0.1:false v9.0.2:true; avant=$(tete "$I/.git")
demander hub-update@v9.0.2
verifier '[ "$(lire action-result.json ok)" = false ] && lire action-result.json output | grep -q suspendue && [ "$(tete "$I/.git")" = "$avant" ]' "version suspendue au dernier moment : refusée, rien n'est changé"
verifier '! grep -q "compose build" "$t/appels" && [ "$(releves unfinished)" = false ]' "version suspendue : aucune construction, rien d'inachevé"
versions v9.0.1:false v9.0.2:false
mv "$t/origine.git" "$t/origine.partie"; demander hub-update@v9.0.2; mv "$t/origine.partie" "$t/origine.git"
verifier '[ "$(lire action-result.json ok)" = false ] && [ "$(tete "$I/.git")" = "$avant" ] && [ "$(releves ok)" = false ]' "dépôt distant injoignable : rien n'est changé, lecture dite ratée"
touch "$t/etat/construction-ratee"; demander hub-update@v9.0.2; rm "$t/etat/construction-ratee"
verifier '[ "$(lire action-result.json ok)" = false ] && [ "$(tete "$I/.git")" != "$avant" ]' "construction ratée : dite en échec, le code est déjà récupéré"
verifier '[ "$(etat_version v9.0.2)" = disponible ] && [ "$(releves unfinished)" = true ]' "construction ratée : la version n'est pas dite installée"
demander hub-update@v9.0.2
verifier '[ "$(lire action-result.json ok)" = true ] && grep -q "compose build" "$t/appels" && [ "$(etat_version v9.0.2)" = installee ] && [ "$(releves unfinished)" = false ]' "redemandée : la construction est refaite, la version est installée"
etiqueter v9.0.3; versions v9.0.3:false
git -C "$I" commit -q --allow-empty -m "modification locale"; avant=$(tete "$I/.git"); demander hub-update@v9.0.3
verifier '[ "$(lire action-result.json ok)" = false ] && [ "$(tete "$I/.git")" = "$avant" ] && [ "$(etat_version v9.0.3)" = divergente ]' "modifications locales : refusée, dite divergente"
git -C "$I" reset -q --hard HEAD~1
demander "hub-update@v9.0.3 --force"
verifier '[ ! -e "$I/data/host/action-result.json" ]' "forme de version inattendue : jamais exécutée"
inachevee() { git -C "$I" rev-parse -q --verify refs/rtkc/maj-avant > /dev/null; }
demander hub-update@v9.0.3
echo "MODIF LOCALE" >> "$I/deploy/caster/preparer-conf.sh"
etiqueter v9.1.0; versions v9.0.3:false v9.1.0:false; avant=$(tete "$I/.git"); demander hub-update@v9.1.0
verifier '[ "$(lire action-result.json ok)" = false ] && lire action-result.json output | grep -q "deploy/caster/preparer-conf.sh" && [ "$(tete "$I/.git")" = "$avant" ] && ! grep -q "compose build" "$t/appels"' "fichier modifié sur place : refusée, le fichier est nommé, rien n'est construit"
git -C "$I" checkout -q -- deploy/caster/preparer-conf.sh
echo "fichier de l'exploitant" > "$I/AJOUT"; echo "fichier de la version" > "$t/b/AJOUT"
etiqueter v9.1.1; versions v9.0.3:false v9.1.0:false v9.1.1:false; demander hub-update@v9.1.1
verifier '[ "$(lire action-result.json ok)" = false ] && [ "$(tete "$I/.git")" = "$avant" ] && ! inachevee' "code impossible à récupérer : rien n'est changé, rien d'inachevé"
rm "$I/AJOUT"
touch "$t/etat/construction-ratee"; demander hub-update@v9.1.0; demander hub-update@v9.1.1; rm "$t/etat/construction-ratee"
verifier '[ "$(etat_version v9.1.0)" = inconnue ] && [ "$(etat_version v9.1.1)" = disponible ] && [ "$(releves unfinished)" = true ]' "deux constructions ratées de suite : la première version, jamais construite, n'est pas dite installée"
git -C "$I" reset -q --hard "$avant"; demander ""
verifier 'inachevee && [ "$(releves unfinished)" = false ] && [ "$(etat_version v9.1.1)" = disponible ]' "code d'avant remis à la main : plus rien n'est dit inachevé"
demander hub-update@v9.0.3
verifier '[ "$(lire action-result.json ok)" = true ] && ! inachevee' "version en place redemandée : le repère de la mise à jour ratée est retiré"
python3 - "$t/b/deploy/versions-publiees.json" <<'EOS'
import json, sys
json.dump({"format": 1, "versions": [{"version": "9.2.%d" % i, "etiquette": "v9.2.%d" % i, "publiee_le": "2026-01-01T00:00:00Z", "gravite": "normale",
  "resume": {"fr": "\U0001F6F0" * 300, "en": "\U0001F6F0" * 300}, "etalement": [[0, 100]], "suspendue": False} for i in range(20)]}, open(sys.argv[1], "w", encoding="utf-8"), ensure_ascii=False)
EOS
verifier 'python3 -I "$racine/deploy/host/versions_publiees.py" strict "$t/b/deploy/versions-publiees.json"' "20 résumés de 300 caractères de 4 octets : liste acceptée"
publier "longue liste"; for i in $(seq 0 19); do git -C "$t/b" tag "v9.2.$i"; done; git -C "$t/b" push -q --tags origin; demander ""
verifier '[ "$(lire updates.json hub_behind)" != null ] && [ "$(releves ok)" = true ] && [ "$(releves items | grep -o "\"tag\"" | wc -l)" = 20 ] && [ "$(etat_version v9.2.0)" = disponible ]' "20 résumés de 300 caractères de 4 octets : relevé écrit, toutes les versions y sont"
echo "print('{\"v\": 1,')" > "$I/deploy/host/versions_publiees.py"; touch "$t/etat/apt-attente"; demander ""; rm "$t/etat/apt-attente"
verifier '[ "$(lire updates.json hub_releases)" = null ] && [ "$(lire updates.json apt_count)" = 1 ] && [ "$(lire updates.json hub_behind)" != null ]' "lecture des versions en panne : le reste du relevé est écrit"
git -C "$I" checkout -q -- deploy/host/versions_publiees.py
versions v9.2.0:false
demander hub-update

essai_proprietaire() {  # $1 : façon ; le dépôt appartient à un autre compte que celui du minuteur
  echo "nouveauté $1" > "$t/b/NOTES"; publier "nouveauté $1"
  demander ""
  verifier '[ "$(lire updates.json hub_behind)" = 1 ]' "$1 : la nouveauté est signalée"
  verifier 'lire updates.json hub_upcoming | grep -q nouveaut' "$1 : ses notes aussi"
  demander hub-update
  verifier '[ "$(lire action-result.json ok)" = true ]' "$1 : la mise à jour est faite"
  verifier '[ "$(releves ok)" = true ] && [ "$(etat_version v9.2.0)" = installee ]' "$1 : les versions publiées sont lues"
  verifier '[ "$(tete "$I/.git")" = "$(tete "$t/origine.git")" ]' "$1 : la nouvelle version est en place"
  verifier '[ ! -e "$HOME/.gitconfig" ] && [ ! -e "$HOME/.config/git/config" ] && ! grep -rqi safe "$I/.git/config"' "$1 : aucune exception safe.directory posée"
}
echo "== dépôt d'un compte ordinaire, minuteur en root (doublure du changement de compte)"
echo 0 > "$t/etat/uid"; echo 54321 > "$t/etat/proprietaire"
export GIT_TEST_ASSUME_DIFFERENT_OWNER=1
# Les dépôts de l'essai lui-même restent lisibles : seule l'installation est refusée.
publier() { (unset GIT_TEST_ASSUME_DIFFERENT_OWNER; git -C "$t/b" add -A && git -C "$t/b" commit -qm "$1" && git -C "$t/b" push -q origin main); }
tete() { (unset GIT_TEST_ASSUME_DIFFERENT_OWNER; git --git-dir="$1" rev-parse HEAD); }
essai_proprietaire "doublure"
verifier 'grep -q "^setpriv HOME=/nonexistent --reuid=54321 .*--clear-groups git merge --ff-only" "$t/appels"' "doublure : git a pris le numéro du propriétaire"
unset GIT_TEST_ASSUME_DIFFERENT_OWNER
rm "$t/etat/proprietaire"

if [ "$vrai_id" = 0 ]; then
  echo "== dépôt d'un compte ordinaire, vrai changement de compte (root)"
  rm "$t/bin/setpriv" "$t/bin/chown" "$t/bin/stat"
  chown -R 54321:54321 "$I" "$t/origine.git"
  verifier '! git -C "$I" rev-parse HEAD 2>/dev/null' "root : git refuse bien ce dépôt à root"
  publier() {
    setpriv --reuid=54321 --regid=54321 --clear-groups git clone -q "$t/origine.git" "$t/origine.git/essai-tmp"
    cp "$t/b/NOTES" "$t/origine.git/essai-tmp/"; chown 54321 "$t/origine.git/essai-tmp/NOTES"
    (cd "$t/origine.git/essai-tmp" && setpriv --reuid=54321 --regid=54321 --clear-groups sh -c "git add -A && git commit -qm '$1' && git push -q origin main")
    rm -rf "$t/origine.git/essai-tmp"
  }
  # Depuis « t » : ce compte peut ne pas avoir le droit de lire le dossier de départ (cas de la CI).
  tete() { (cd "$t" && setpriv --reuid=54321 --regid=54321 --clear-groups git --git-dir="$1" rev-parse HEAD); }
  essai_proprietaire "root"
  verifier '[ -z "$(find "$I/.git" ! -uid 54321 -print -quit)" ] && [ "$(stat -c %u "$I/NOTES")" = 54321 ]' "root : aucun fichier du dépôt n'est passé à root"
else
  echo "(vrai changement de compte : non joué, il faut être root ; joué par la CI avec sudo)"
fi

if [ "$echecs" -ne 0 ]; then echo "--- dernière sortie ---"; tail -40 "$t/sortie"; fi
echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
