#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Installation du moteur du VBS (tiers/vbsd/installer.sh), avec un faux docker :
#   1. choix : HUB_VBS vide, on, off, illisible, donné à la commande ;
#   2. machines où il n'est pas installé d'office ; installation d'avant HUB_VBS : elle garde le moteur ;
#   3. image reconstruite seulement si la recette ou le lanceur change ; construction en panne ;
#   4. lanceur qui s'arrête dès son départ ; Ctrl-C ;
#   5. le service est à part dans docker-compose.yml, et tout le moteur est dans ce dossier ;
#   6. appelé par install.sh, update.sh et install.ps1, une fois le hub démarré.
# Rien n'est téléchargé. install.ps1 (Windows) n'est que lu.
# shellcheck disable=SC2016,SC2034
set -uo pipefail
racine=$(cd "$(dirname "$0")/../../.." && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
n=0 echecs=0
verifier() { n=$((n + 1)); if eval "$1"; then echo "ok    $2"; else echecs=$((echecs + 1)); echo "ÉCHEC $2"; fi; }

mkdir -p "$t/bin" "$t/hub/deploy" "$t/hub/tiers/vbsd"
cp "$racine"/tiers/vbsd/{Dockerfile,lanceur.sh,journal.sh,supervision.sh,installer.sh} "$t/hub/tiers/vbsd/"
mkdir -p "$t/hub/c/rtkc-hub/src"; cp "$racine/deploy/reserve-disque.sh" "$t/hub/deploy/"; cp "$racine/c/rtkc-hub/src/disque_reserve.h" "$t/hub/c/rtkc-hub/src/"
cat > "$t/bin/docker" <<'EOF'
#!/usr/bin/env bash
echo "docker $*" >> "$ESSAI/appels"
case "$*" in
  "info "*) echo "$ESSAI" ;;
  *"config --services") echo vbsd ;;
  "image inspect"*rtkc-hub/vbsd:local) cat "$ESSAI/image" 2>/dev/null || exit 1 ;;
  *"build -q vbsd")
    [ ! -e "$ESSAI/ctrl-c" ] || { kill -INT 0; sleep 5; }
    [ ! -e "$ESSAI/panne" ] || exit 1
    echo "$VBS_RECETTE" > "$ESSAI/image" ;;
  *"up -d --no-deps vbsd") touch "$ESSAI/conteneur" ;;
  *"run --rm --no-deps -T vbsd-programme") [ ! -e "$ESSAI/panne-pose" ] || exit 1 ;;
  *"rm -sf vbsd") rm -f "$ESSAI/conteneur" ;;
  *"ps -aq vbsd") [ ! -e "$ESSAI/conteneur" ] || echo id-vbsd ;;
  *RestartCount*id-vbsd) r=$(cat "$ESSAI/relances"); echo "$r"; [ ! -e "$ESSAI/boucle" ] || echo $((r + 1)) > "$ESSAI/relances" ;;
esac
exit 0
EOF
printf '#!/bin/sh\ncat "$ESSAI/machine"\n' > "$t/bin/uname"
printf '#!/bin/sh\necho t; echo "x 9 9 $(cat "$ESSAI/libre") 9 /"\n' > "$t/bin/df"
chmod +x "$t/bin/"*
export PATH="$t/bin:$PATH" ESSAI="$t" VBS_MEMINFO="$t/meminfo" VBS_PAUSE=0

neuf() { # .env : machine ordinaire, rien d'installé
  rm -f "$t/image" "$t/conteneur" "$t/panne" "$t/panne-pose" "$t/boucle" "$t/ctrl-c"
  echo x86_64 > "$t/machine"; echo 9000000 > "$t/libre"; echo 0 > "$t/relances"
  echo 'MemTotal: 4000000 kB' > "$VBS_MEMINFO"
  printf '%s\n' "$@" > "$t/hub/.env"
}
jouer() {
  : > "$t/appels"
  (cd "$t/hub" && setsid -w bash -c 'set -euo pipefail; . tiers/vbsd/installer.sh; vbs_installer timeout --foreground') > "$t/sortie" 2>&1
  code=$?
}
construit() { grep -q "build -q vbsd" "$t/appels"; }
lance() { grep -qx "docker compose --profile vbs-moteur up -d --no-deps vbsd" "$t/appels"; }
retire() { grep -qx "docker compose --profile vbs-moteur rm -sf vbsd" "$t/appels"; }
rang() { grep -nF -- "$1" "$t/appels" | head -1 | cut -d: -f1; }
dit() { grep -q -- "$1" "$t/sortie"; }

neuf 'HUB_VBS='; jouer
verifier '[ "$code" = 0 ] && construit && lance && dit "ne tourne que si un administrateur" && ! dit "à jour"' "1. machine ordinaire : construit, lancé, et dit à allumer dans Vigie"
verifier '[ "$(rang "run --rm --no-deps -T vbsd-programme")" -gt "$(rang "build -q vbsd")" ] && [ "$(rang "run --rm --no-deps -T vbsd-programme")" -lt "$(rang "up -d --no-deps vbsd")" ]' "1. ... programme posé pour le hub entre la construction et le lancement"
verifier '! grep -q "COMPOSE_PROFILES" "$t/hub/.env"' "1. ... le profil n'est pas activé dans .env"
for v in off 0; do
  neuf "HUB_VBS=$v   # non"; jouer
  verifier '[ "$code" = 0 ] && ! construit && ! lance && retire && dit "HUB_VBS=off"' "1. HUB_VBS=$v : rien n'est construit, le conteneur est retiré"
  verifier '! grep -q " run " "$t/appels"' "1. ... rien à effacer sans image"
done
neuf 'HUB_VBS='; jouer; sed -i 's/^HUB_VBS=.*/HUB_VBS=off/' "$t/hub/.env"; jouer
verifier 'grep -q "run --rm --no-deps -T --entrypoint sh vbsd -c rm -f /var/lib/vbs/bin/moteur-etat.json" "$t/appels" && grep -q -- "--entrypoint rm vbsd-programme -f /programme/vbsd" "$t/appels"' "1. refusé après coup : le programme est retiré du volume, le hub le dira non installé"
neuf 'HUB_VBS=peut-être'; jouer
verifier '[ "$code" = 0 ] && ! construit && ! lance && ! retire && dit "pas compris"' "1. valeur illisible : rien n'est touché, et c'est dit"
choisir() { printf '%s' "$1" > "$t/hub/.env"; (cd "$t/hub" && HUB_VBS=$2 bash -c 'set -euo pipefail; . tiers/vbsd/installer.sh; vbs_choisir') > "$t/sortie" 2>&1; code=$?; }
choisir $'A=1\nHUB_VBS=\nB=2\n' OFF
verifier '[ "$code" = 0 ] && [ "$(cat "$t/hub/.env")" = $'"'A=1\nHUB_VBS=off\nB=2'"' ]' "1. donné à la commande : noté dans .env, le reste inchangé"
choisir 'A=1' on
verifier '[ "$(cat "$t/hub/.env")" = $'"'A=1\nHUB_VBS=on'"' ]' "1. .env sans cette ligne ni fin de ligne : ajoutée"
choisir $'HUB_VBS=\n' non
verifier '[ "$code" != 0 ] && grep -qx HUB_VBS= "$t/hub/.env" && dit "pas compris"' "1. commande illisible : refusée, .env inchangé"

pas_ici() { # fichier, contenu, motif, nom
  neuf 'HUB_VBS='; echo "$2" > "$t/$1"; jouer
  verifier '[ "$code" = 0 ] && ! construit && ! lance && dit "'"$3"'" && dit "HUB_VBS=on"' "2. $4 : pas installé d'office, et c'est dit"
  echo HUB_VBS=on > "$t/hub/.env"; jouer
  verifier 'construit && lance' "2. $4, HUB_VBS=on : essayé quand même"
}
pas_ici machine armv7l "sorte de machine" "processeur ARM 32 bits"
pas_ici meminfo 'MemTotal: 1000000 kB' "mémoire" "1 Go de mémoire"
pas_ici libre 3000000 "disque" "3 Go libres"
neuf 'HUB_VBS='; echo aarch64 > "$t/machine"; jouer
verifier 'construit && lance' "2. ARM 64 bits : installé d'office"
for ancien in 'COMPOSE_PROFILES=public,vbs' 'VBS_ENABLE=1'; do
  neuf "$ancien"; echo 'MemTotal: 1000000 kB' > "$VBS_MEMINFO"; jouer
  verifier '[ "$code" = 0 ] && construit && lance && dit "garde le réglage de Vigie" && ! dit "ne tourne que"' "2. installation d'avant ($ancien) : garde le moteur, même sur une petite machine"
done
neuf 'VBS_ENABLE=0'; touch "$t/conteneur"; echo 1000 > "$t/libre"; jouer
verifier 'lance && ! retire' "2. conteneur déjà là : gardé"
neuf 'COMPOSE_PROFILES=vbs,ginan'; jouer
verifier 'dit "« vbs » dans COMPOSE_PROFILES n.a plus d.effet"' "2. ancien profil dans .env : dit sans effet"
neuf 'COMPOSE_PROFILES=vbs-moteur-2'; jouer
verifier '! dit "plus d.effet"' "2. ... un autre nom de profil n'est pas pris pour lui"

neuf 'HUB_VBS='; jouer; jouer
verifier '! construit && lance && dit "à jour. Il garde le réglage"' "3. recette inchangée : l'image n'est pas reconstruite, message de mise à jour"
echo '# modifié' >> "$t/hub/tiers/vbsd/supervision.sh"; jouer
verifier 'construit && lance' "3. lanceur changé : l'image est reconstruite"
echo '# encore' >> "$t/hub/tiers/vbsd/Dockerfile"; touch "$t/panne"; jouer
verifier '[ "$code" = 0 ] && construit && lance && dit "la version en place est gardée" && ! dit "Moteur du VBS à jour" && ! dit "Moteur du VBS installé"' "3. construction en panne : la version en place reste, c'est dit, et rien ne dit le contraire ensuite"
neuf 'HUB_VBS='; touch "$t/panne"; jouer
verifier '[ "$code" = 0 ] && ! lance && dit "Le hub marche sans lui"' "3. construction en panne, rien en place : dit, code 0"

neuf 'HUB_VBS='; touch "$t/panne-pose"; jouer
verifier '[ "$code" = 0 ] && lance && dit "pas pu être posé pour le hub"' "4. programme non posé pour le hub : dit, moteur lancé, code 0"
neuf 'HUB_VBS='; touch "$t/boucle"; jouer
verifier '[ "$code" = 0 ] && lance && retire && dit "il est retiré"' "4. lanceur qui s'arrête dès son départ : retiré"
neuf 'HUB_VBS='; echo 3 > "$t/relances"; jouer
verifier '! retire' "4. conteneur qui porte d'anciennes relances : gardé"
neuf 'HUB_VBS='; touch "$t/ctrl-c"; jouer
verifier '[ "$code" != 0 ] && ! lance' "4. Ctrl-C pendant la construction : rien n'est lancé (code $code)"

service=$(sed -n '/^  vbsd:$/,/^  [a-z]/p' "$racine/docker-compose.yml")
verifier 'grep -q "profiles: \[vbs-moteur\]" <<< "$service" && grep -q "dockerfile: tiers/vbsd/Dockerfile" <<< "$service"' "5. docker-compose.yml : profil à part, recette de ce dossier"
verifier 'grep -q "<<: \*durci" <<< "$service" && grep -q "mem_limit:" <<< "$service" && ! grep -q "ports:" <<< "$service"' "5. ... conteneur durci, mémoire bornée, aucun port publié"
pose=$(sed -n '/^  vbsd-programme:$/,/^  [a-z#]/p' "$racine/docker-compose.yml")
hub=$(sed -n '/^  backoffice:$/,/^  [a-z#]/p' "$racine/docker-compose.yml")
verifier '! grep -q "vbs-programme" <<< "$service" && grep -q "vbs-programme:/programme$" <<< "$pose" && grep -q "network_mode: none" <<< "$pose" && grep -q "vbs-programme:/var/lib/vbs/programme:ro" <<< "$hub"' "5. ... le programme que lit le hub est posé à part, sans réseau ; le moteur n'a pas ce volume"
verifier '[ "$(sed -n "/^    networks:/,/^    [a-z]*_/p" <<< "$service" | grep -E "^      [a-z]" | tr -d " ")" = vbs: ] && [ "$(grep -cx "      vbs:" "$racine/docker-compose.yml")" = 2 ] && sed -n "/^networks:/,/^volumes:/p" "$racine/docker-compose.yml" | sed -n "/^  vbs:/,/^  [a-z#]/p" | grep -q "internal: true"' "5. ... seul avec le caster sur un réseau interne"
verifier 'grep -q "VBS_SONDE: \${VBS_SONDE:-1}" <<< "$service"' "5. ... VBS_SONDE de .env est transmis"
verifier '! grep -q "^COMPOSE_PROFILES=.*vbs" "$racine/.env.example" && grep -qx "HUB_VBS=" "$racine/.env.example" && grep -q "HUB_VBS=off" "$racine/.env.example"' "5. .env.example : profil non activé, refus expliqué"
verifier '[ -z "$(cd "$racine" && git ls-files tiers/vbsd | grep -vE "^tiers/vbsd/(Dockerfile|ORIGINE|MANIFESTE\.sha256|(LICENCE|LISEZMOI)\.md|(essais/)?[a-z-]+\.sh)$")" ]' "5. ce dossier ne contient que la recette, les scripts et le mode d'emploi, aucune source du moteur"
verifier '[ "$(cat "$racine"/tiers/vbsd/Dockerfile | grep -cE "^ARG (VBS|MRTKLIB)_COMMIT=[0-9a-f]{40}$")" = 2 ]' "5. versions épinglées à un commit entier"

# Un update.sh d'avant le rangement, encore en mémoire, lit l'ancien chemin : il y trouve les mêmes fonctions.
verifier '(cd "$racine" && bash -c ". deploy/vbsd/installer.sh && declare -F vbs_installer vbs_choix vbs_choisir" > /dev/null)' "6. ancien chemin deploy/vbsd/installer.sh : relais vers ce dossier"

ligne() { grep -nF -- "$1" "$racine/deploy/$2" | head -1 | cut -d: -f1; }
verifier '[ "$(ligne "vbs_installer timeout" install.sh)" -gt "$(ligne "Hub de RTK Community installé" install.sh)" ]' "6. install.sh : le moteur passe après le hub"
verifier '[ "$(ligne "vbs_choix " install.sh)" -lt "$(ligne "# --- 1. Paquets de base" install.sh)" ]' "6. install.sh refuse une valeur illisible avant de commencer"
verifier '[ "$(grep -c "vbs_installer" "$racine/deploy/update.sh")" = "$(grep -c "meteo_installer" "$racine/deploy/update.sh")" ]' "6. update.sh : partout où le serveur météo est installé"
verifier '[ "$(ligne "Write-Host (Install-Vbs)" install.ps1)" -gt "$(ligne "Hub de RTK Community prêt" install.ps1)" ]' "6. install.ps1 : après le hub"
verifier 'grep -q "profile vbs-moteur down" "$racine/deploy/install.sh" && grep -q "profile vbs-moteur down" "$racine/deploy/install.ps1"' "6. la commande pour tout arrêter arrête aussi ce moteur"

[ "$echecs" -eq 0 ] || { echo "--- dernière sortie ---"; cat "$t/sortie"; }
echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
