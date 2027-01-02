#!/usr/bin/env bash
# shellcheck disable=SC2016,SC2034 # conditions passées en texte à verifier
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Installation de Ginan (deploy/serveur-ginan.sh) avec un faux docker : d'office sur un serveur assez grand, jamais
# allumé, refusable, et sans jamais faire échouer l'installation du hub.
set -uo pipefail
racine=$(cd "$(dirname "$0")/../../.." && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
n=0 echecs=0
verifier() { n=$((n + 1)); if eval "$1"; then echo "ok    $2"; else echecs=$((echecs + 1)); echo "ÉCHEC $2"; fi; }

mkdir -p "$t/bin" "$t/hub/deploy" "$t/hub/tiers/ginan"
cp "$racine/deploy/serveur-ginan.sh" "$t/hub/deploy/"
cp "$racine/tiers/ginan/lanceur.sh" "$t/hub/tiers/ginan/"
cat > "$t/bin/docker" <<'FIN'
#!/usr/bin/env bash
echo "docker $*" >> "$ESSAI/appels"
case "$*" in
  "info "*) echo "$ESSAI" ;;
  *"config --services") printf 'db\nginan\nginan-mongo\n' ;;
  *"config --images ginan ginan-mongo") printf 'image-ginan\nimage-mongo\n' ;;
  "image inspect"*) [ -e "$ESSAI/${*: -1}" ] || exit 1 ;;
  *"pull -q ginan ginan-mongo")
    [ ! -e "$ESSAI/ctrl-c" ] || { kill -INT 0; sleep 5; }
    touch "$ESSAI/image-ginan"; [ ! -e "$ESSAI/panne" ] || exit 1
    touch "$ESSAI/image-mongo" ;;
  *"up -d"*) [ ! -e "$ESSAI/refus" ] || exit 1; touch "$ESSAI/conteneur" ;;
  *"ps -q ginan") [ ! -e "$ESSAI/conteneur" ] || echo id-ginan ;;
  *StartedAt*) cat "$ESSAI/depart" ;;
esac
exit 0
FIN
printf '#!/bin/sh\ncat "$ESSAI/machine"\n' > "$t/bin/uname"
printf '#!/bin/sh\necho t; echo "x 9 9 $(cat "$ESSAI/libre") 9 /"\n' > "$t/bin/df"
chmod +x "$t/bin/"*
export PATH="$t/bin:$PATH" ESSAI="$t" GINAN_MEMINFO="$t/meminfo"

neuf() { # .env : serveur de 16 Go, rien d'installé
  rm -f "$t"/image-* "$t/conteneur" "$t/panne" "$t/refus" "$t/ctrl-c"
  echo x86_64 > "$t/machine"; echo 90000000 > "$t/libre"; echo 2000-01-01T00:00:00Z > "$t/depart"
  echo 'MemTotal: 16000000 kB' > "$GINAN_MEMINFO"
  printf '%s\n' "$@" > "$t/hub/.env"
}
jouer() {
  : > "$t/appels"
  (cd "$t/hub" && setsid -w bash -c 'set -euo pipefail; . deploy/serveur-ginan.sh; ginan_installer timeout --foreground') > "$t/sortie" 2>&1
  code=$?
}
P='docker compose --profile ginan'
pris() { grep -q "pull -q" "$t/appels"; }
lance() { grep -qx "$P up -d --no-deps ginan-mongo ginan" "$t/appels"; }
retire() { grep -qx "$P rm -sf ginan ginan-mongo" "$t/appels"; }
dit() { grep -q -- "$1" "$t/sortie"; }

neuf 'HUB_GINAN='; jouer
verifier '[ "$code" = 0 ] && pris && lance && dit "Il reste éteint"' "serveur de 16 Go : téléchargé, posé, et dit éteint"
verifier '! grep -q COMPOSE_PROFILES "$t/hub/.env"' "... le profil n'est pas activé dans .env"
echo 2099-01-01T00:00:00Z > "$t/depart"; jouer
verifier '[ "$code" = 0 ] && ! pris && lance' "mise à jour : rien à télécharger de nouveau"
echo 2000-01-01T00:00:00Z > "$t/depart"; jouer
verifier 'grep -q "up -d --no-deps --force-recreate ginan-mongo ginan" "$t/appels"' "lanceur changé depuis le démarrage : conteneurs recréés"
for v in off 0; do
  neuf "HUB_GINAN=$v   # non"; jouer
  verifier '[ "$code" = 0 ] && ! pris && ! lance && retire && dit "HUB_GINAN=off"' "HUB_GINAN=$v : rien n'est téléchargé, conteneurs retirés"
done
verifier '! grep -qE "volume|down|rm .*-[a-z]*v" "$t/appels"' "... sans toucher aux données"
neuf 'HUB_GINAN=peut-être'; jouer
verifier '[ "$code" = 0 ] && ! pris && ! lance && ! retire && dit "pas compris"' "valeur illisible : rien n'est touché, et c'est dit"
neuf 'HUB_GINAN='; echo aarch64 > "$t/machine"; jouer
verifier '[ "$code" = 0 ] && ! pris && ! lance && dit "sorte de machine"' "ARM 64 bits : pas installé"
neuf 'HUB_GINAN='; echo 'MemTotal: 8000000 kB' > "$GINAN_MEMINFO"; jouer
verifier '[ "$code" = 0 ] && ! pris && ! lance && dit "16 Go" && dit "HUB_GINAN=on"' "8 Go de mémoire : pas installé, et dit comment l'essayer"
echo HUB_GINAN=on > "$t/hub/.env"; jouer
verifier 'pris && lance' "... HUB_GINAN=on : installé quand même"
neuf 'HUB_GINAN=on'; echo 20000000 > "$t/libre"; jouer
verifier '[ "$code" = 0 ] && ! pris && ! lance && dit "30 Go libres"' "disque presque plein : pas téléchargé, même demandé"
neuf 'COMPOSE_PROFILES=public,ginan' 'HUB_GINAN=off'; jouer
verifier '[ "$code" = 0 ] && ! pris && ! lance && ! retire' "profil « ginan » déjà dans .env : rien n'est changé"
neuf 'HUB_GINAN='; touch "$t/panne"; jouer
verifier '[ "$code" = 0 ] && ! lance && dit "réessayé à la prochaine mise à jour"' "téléchargement en panne à mi-chemin : rien de lancé, dit, code 0"
neuf 'HUB_GINAN='; touch "$t/refus"; jouer
verifier '[ "$code" = 0 ] && dit "réessayé" && ! dit "Ginan installé"' "lancement refusé : dit, code 0"
neuf 'HUB_GINAN='; touch "$t/ctrl-c"; jouer
verifier '[ "$code" != 0 ] && ! lance' "Ctrl-C pendant le téléchargement : rien n'est lancé (code $code)"

compose=$racine/docker-compose.yml
for s in ginan ginan-mongo; do
  service=$(sed -n "/^  $s:\$/,/^  [a-z#]/p" "$compose")
  verifier 'grep -q "profiles: \[ginan\]" <<< "$service" && grep -q "/opt/rtkc/lanceur.sh" <<< "$service" && grep -q "ginan-config:/ginan/hub:ro" <<< "$service" && ! grep -q "ports:" <<< "$service"' "$s : au repos par le lanceur, réglages en lecture seule, aucun port publié"
  verifier 'grep -qE "image: .*@sha256:[0-9a-f]{64}" <<< "$service"' "$s : image épinglée"
done
ligne() { grep -nF -- "$1" "$racine/deploy/install.sh" | head -1 | cut -d: -f1; }
verifier '[ "$(ligne "vbs_installer timeout")" -lt "$(ligne "ginan_installer timeout")" ]' "install.sh : Ginan, le plus long à télécharger, passe en dernier"
verifier '[ "$(grep -c "ginan_installer" "$racine/deploy/update.sh")" = "$(grep -c "vbs_installer" "$racine/deploy/update.sh")" ]' "update.sh : à chaque fin de mise à jour"
verifier 'grep -qx "HUB_GINAN=" "$racine/.env.example" && ! grep -q "^COMPOSE_PROFILES=.*ginan" "$racine/.env.example"' ".env.example : réglage présent, profil non activé"

[ "$echecs" -eq 0 ] || { echo "--- dernière sortie ---"; cat "$t/sortie"; }
echo "$n vérifications, $echecs échec(s)"
[ "$echecs" -eq 0 ]
