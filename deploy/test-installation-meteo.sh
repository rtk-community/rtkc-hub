#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Serveur météo à la première installation (deploy/install.sh, deploy/serveur-meteo.sh), avec un faux docker :
#   1. il passe en dernier : pare-feu, minuteurs et compte administrateur sont faits et affichés avant lui, et un
#      arrêt (Ctrl-C) pendant son téléchargement laisse une installation finie, code 0 ;
#   2. HUB_METEO donné à la commande est noté dans .env dès cette installation ; « off » : rien n'est téléchargé.
# install.sh n'est pas joué en entier : il installe des paquets et des unités. Son ordre est lu, et son dernier
# bloc est joué tel quel. install.ps1 (Windows) n'est que lu : pas de PowerShell ici.
set -uo pipefail
racine=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
n=0 echecs=0
verifier() { n=$((n + 1)); if eval "$1"; then echo "ok    $2"; else echecs=$((echecs + 1)); echo "ÉCHEC $2"; fi; }
ligne() { grep -nF -- "$1" "$racine/deploy/$2" | head -1 | cut -d: -f1; }

mkdir -p "$t/bin" "$t/hub/deploy" "$t/hub/tiers/vbsd"
cp "$racine/deploy/serveur-meteo.sh" "$racine/deploy/serveur-ginan.sh" "$t/hub/deploy/"
cp "$racine/tiers/vbsd/installer.sh" "$t/hub/tiers/vbsd/"
cat > "$t/bin/docker" <<'EOF'
#!/usr/bin/env bash
echo "docker $*" >> "$ESSAI_APPELS"
case "$*" in
  *"config --services") echo open-meteo ;;
  *"config --images open-meteo") echo image-meteo ;;
  "image inspect"*) exit 1 ;;
  *"pull -q open-meteo") kill -INT 0; sleep 5 ;; # Ctrl-C au clavier : reçu par tout le groupe
esac
EOF
chmod +x "$t/bin/docker"
export PATH="$t/bin:$PATH" ESSAI_APPELS="$t/appels" METEO_CPUINFO="$t/cpuinfo" METEO_MEMINFO="$t/meminfo" METEO_PAUSE=0
echo 'flags : avx2' > "$METEO_CPUINFO"; echo 'MemTotal: 4000000 kB' > "$METEO_MEMINFO"

# 1. Ordre, puis arrêt pendant le téléchargement.
meteo=$(ligne 'meteo_installer timeout' install.sh)
for x in 'rtkc-pare-feu --hub "$HUB_DIR" installer' 'systemctl enable --now rtkc-hub-maintenance.timer' 'Compte : admin / $NEW_ADMIN' \
         'docker compose --profile meteo-inclus --profile ginan --profile vbs-moteur down'; do
  verifier '[ "$(ligne "$x" install.sh)" -lt "$meteo" ]' "1. install.sh : le serveur météo passe après « $x »"
done
verifier '[ "$(ligne "Mot de passe admin :" install.ps1)" -lt "$(ligne "Write-Host (Install-Meteo)" install.ps1)" ] && [ "$(ligne "Hub de RTK Community prêt" install.ps1)" -lt "$(ligne "Write-Host (Install-Meteo)" install.ps1)" ]' \
  "1. install.ps1 : le serveur météo passe après le compte et l'adresse du hub"
{ echo 'set -euo pipefail; say() { echo "$*"; }; HUB_UP=1'
  sed -n "$((meteo - 3)),\$p" "$racine/deploy/install.sh"; } > "$t/hub/fin.sh"
verifier 'grep -q "HUB_UP" <(sed -n 2p "$t/hub/fin.sh")' "1. dernier bloc d'install.sh retrouvé"
echo HUB_METEO=on > "$t/hub/.env"
(cd "$t/hub" && setsid -w bash fin.sh) > "$t/sortie" 2>&1; code=$?
verifier '[ "$code" = 0 ] && grep -q "pull -q open-meteo" "$t/appels" && ! grep -q "up -d" "$t/appels"' "1. arrêt pendant le téléchargement : l'installation reste finie (code $code)"
verifier 'grep -q "mise à jour" "$t/sortie"' "1. ... et la sortie dit quand il sera réessayé"

# 2. Choix donné à la commande.
choisir() { # .env de départ, valeur : code dans $code
  printf '%s' "$1" > "$t/hub/.env"
  (cd "$t/hub" && HUB_METEO=$2 bash -c 'set -euo pipefail; . deploy/serveur-meteo.sh; meteo_choisir') > "$t/sortie" 2>&1; code=$?
}
choisir $'A=1\nHUB_METEO=\nB=2\n' off
verifier '[ "$code" = 0 ] && [ "$(cat "$t/hub/.env")" = $'"'A=1\nHUB_METEO=off\nB=2'"' ]' "2. HUB_METEO=off à la commande : noté dans .env, le reste inchangé"
: > "$t/appels"
(cd "$t/hub" && setsid -w bash -c 'set -euo pipefail; . deploy/serveur-meteo.sh; meteo_installer timeout --foreground') > "$t/sortie" 2>&1
verifier 'grep -q "rm -sf open-meteo" "$t/appels" && ! grep -q "pull\|up -d" "$t/appels"' "2. ... rien n'est téléchargé ni lancé"
choisir 'A=1' ON
verifier '[ "$code" = 0 ] && [ "$(cat "$t/hub/.env")" = $'"'A=1\nHUB_METEO=on'"' ]' "2. .env sans cette ligne ni fin de ligne : ajoutée"
choisir $'HUB_METEO=off\n' ''
verifier '[ "$code" = 0 ] && grep -qx HUB_METEO=off "$t/hub/.env"' "2. rien à la commande : .env garde son choix"
choisir $'HUB_METEO=\n' peut-être
verifier '[ "$code" != 0 ] && grep -qx HUB_METEO= "$t/hub/.env" && grep -q "pas compris" "$t/sortie"' "2. valeur illisible : refusée, .env inchangé"
verifier '[ "$(ligne "meteo_choix " install.sh)" -lt "$(ligne "# --- 1. Paquets de base" install.sh)" ]' "2. install.sh refuse une valeur illisible avant Docker et .env"
(cd "$t/hub" && HUB_METEO=non bash -c 'set -euo pipefail; die() { echo "$*"; exit 1; }; '"$(grep -F 'meteo_choix ' "$racine/deploy/install.sh")") > "$t/sortie" 2>&1; code=$?
verifier '[ "$code" = 1 ] && grep -q "pas compris" "$t/sortie"' "2. ... et le dit"
verifier '[ "$(ligne meteo_choisir install.sh)" -lt "$(ligne "DOCKER_BUILDKIT=1 docker compose build" install.sh)" ]' "2. install.sh lit ce choix avant de construire"
verifier '[ "$(grep -c "env:HUB_METEO" "$racine/deploy/install.ps1")" -ge 2 ]' "2. install.ps1 lit \$env:HUB_METEO"

[ "$echecs" -eq 0 ] || { echo "--- dernière sortie ---"; cat "$t/sortie"; }
echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
