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
#   6. les mises à jour du système en attente sont signalées, jamais installées.
# Aucun réseau, aucun conteneur.
set -euo pipefail
racine=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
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
  *State.Health*id-hub) echo healthy ;;
esac
exit 0
EOF
printf '#!/bin/sh\nexit 0\n' > "$t/bin/chown"
printf '#!/bin/sh\nexit 0\n' > "$t/bin/ip"
printf '#!/bin/sh\nexit 1\n' > "$t/bin/systemd-inhibit" # l'essai ne retient pas l'arrêt de cette machine
printf '#!/bin/sh\necho 127.0.0.1\n' > "$t/bin/hostname"
# Deux paquets du système en attente, et un redémarrage demandé : signalés, rien d'installé.
printf '#!/bin/sh\necho "apt-get $*" >> "$ESSAI_APPELS"\nprintf "Inst a (2 x)\\nInst b (2 x)\\n"\n' > "$t/bin/apt-get"
export RTKC_REDEMARRAGE="$t/reboot-required"; touch "$RTKC_REDEMARRAGE"
# Lancé sous root (CI, conteneur), update.sh poserait des unités systemd : l'essai se dit non-root.
printf '#!/bin/sh\nif [ "$1" = -u ]; then echo 1000; else exec /usr/bin/id "$@"; fi\n' > "$t/bin/id"
chmod +x "$t/bin/"*
export PATH="$t/bin:$PATH" ESSAI_APPELS="$t/appels" RTKC_MAINTENANCE_DIR="$t/maintenance" RTKC_MAJ_RUN="$t/run"
export GIT_AUTHOR_NAME=essai GIT_AUTHOR_EMAIL=essai@example.invalid GIT_COMMITTER_NAME=essai GIT_COMMITTER_EMAIL=essai@example.invalid

# Version A : update.sh et ce qu'il appelle, tels que dans ce dépôt.
git init -q -b main "$t/a"
mkdir -p "$t/a/deploy/caster" "$t/a/deploy/host"
cp "$racine/deploy/update.sh" "$racine/deploy/maintenance.sh" "$racine/deploy/git-depot.sh" "$racine"/deploy/suivi-maj.* "$t/a/deploy/"
cp "$racine/deploy/host/write-host-report.py" "$t/a/deploy/host/"
cp "$racine/deploy/caster/preparer-conf.sh" "$racine"/deploy/caster/caster*.yaml "$t/a/deploy/caster/"
printf 'data/\nbackups/\n.env\n' > "$t/a/.gitignore"
git -C "$t/a" add -A && git -C "$t/a" commit -qm A
git clone -q --bare "$t/a" "$t/origine.git"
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

if [ "$echecs" -ne 0 ]; then
  echo "--- sortie de la dernière mise à jour ---"
  cat "$t/sortie"
fi
echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
