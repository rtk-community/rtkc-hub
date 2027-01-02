# SPDX-License-Identifier: AGPL-3.0-or-later
# shellcheck shell=bash
# Ginan (services ginan et ginan-mongo, profil « ginan ») : téléchargé et lancé À PART par deploy/install.sh et
# deploy/update.sh, une fois le hub démarré (fichier inclus, jamais lancé seul). Comme pour la météo, le profil
# n'est pas ajouté à .env : une panne de Docker Hub n'empêche jamais le hub de démarrer.
#
# Installé ne veut pas dire allumé : éteint d'origine dans le hub, il reste au repos (tiers/ginan/lanceur.sh).
#
# HUB_GINAN, dans .env : « off » ne le télécharge pas et le retire ; « on » l'installe sur toute machine ; vide, il
# n'est installé que là où il peut marcher (x86-64, 16 Go de mémoire, place sur le disque), et retiré ailleurs.
# Une installation qui a déjà « ginan » dans COMPOSE_PROFILES garde ce réglage : compose s'en occupe.
GINAN_ATTENTE=30m
GINAN_PLACE_KO=${GINAN_PLACE_KO:-31457280}
GINAN_ABSENT="Ginan n'a pas pu être installé, il sera réessayé à la prochaine mise à jour (HUB_GINAN=off dans .env pour ne plus l'essayer)."
GINAN_ESSAYER="Pour l'installer quand même : HUB_GINAN=on dans .env, puis relancer deploy/update.sh (tiers/ginan/LISEZMOI.md)."

ginan_compose() { docker compose --profile ginan "$@"; }

ginan_env() { # nom : sa valeur dans .env, sans guillemets, commentaire ni espace
  { grep -E "^$1=" .env 2>/dev/null || true; } | tail -1 | cut -d= -f2- | sed 's/[[:space:]]#.*//' | tr -d "\"' \t\r"
}

ginan_machine_ok() {
  local machine memoire
  machine=$(uname -m)
  case "$machine" in
    x86_64|amd64) ;;
    *) echo "Ginan non installé : son image publiée ne marche pas sur cette sorte de machine ($machine)."; return 1 ;;
  esac
  memoire=$(awk '/^MemTotal:/ {print $2}' "${GINAN_MEMINFO:-/proc/meminfo}")
  if [ "${memoire:-0}" -lt 15000000 ]; then
    echo "Ginan non installé : il demande une machine de 16 Go de mémoire. $GINAN_ESSAYER"
    return 1
  fi
}

ginan_place_ok() {
  local dossier libre
  dossier=$(docker info --format '{{.DockerRootDir}}' 2>/dev/null) || dossier=
  libre=$(df -Pk "${dossier:-/}" 2>/dev/null | awk 'NR==2 {print $4}')
  [ "${libre:-0}" -ge "$GINAN_PLACE_KO" ] && return 0
  echo "Ginan non installé : moins de 30 Go libres sur le disque. Il sera réessayé à la prochaine mise à jour."
  return 1
}

ginan_images_presentes() {
  local images image
  images=$(ginan_compose config --images ginan ginan-mongo 2>/dev/null) || return 1
  [ -n "$images" ] || return 1
  while read -r image; do
    docker image inspect --format '{{.Id}}' "$image" >/dev/null 2>&1 </dev/null || return 1
  done <<< "$images"
}

# Conteneurs seulement : les données restent dans leurs volumes.
ginan_retirer() { ginan_compose rm -sf ginan ginan-mongo >/dev/null 2>&1 || true; }

# ginan_installer LANCEUR… : applique HUB_GINAN. LANCEUR borne la durée (« borne » ou « timeout »). Ne fait jamais
# échouer l'installation ni la mise à jour ; seul un arrêt demandé (Ctrl-C) rend 130.
ginan_installer() {
  local code=0 choix services id debut recreer=()
  services=$(ginan_compose config --services 2>/dev/null) || return 0
  grep -qx ginan <<< "$services" || return 0
  case ",$(ginan_env COMPOSE_PROFILES)," in *,ginan,*) return 0 ;; esac
  choix=$(ginan_env HUB_GINAN | tr '[:upper:]' '[:lower:]')
  case "$choix" in
    on|1) ;;
    ""|auto) ginan_machine_ok || { ginan_retirer; return 0; } ;;
    off|0) ginan_retirer; echo "Ginan refusé (HUB_GINAN=off dans .env)."; return 0 ;;
    *) echo "HUB_GINAN=$choix n'est pas compris (on, off ou vide) : Ginan n'est pas touché."; return 0 ;;
  esac
  if ! ginan_images_presentes; then
    ginan_place_ok || return 0
    echo "==> Ginan : téléchargement"
    "$@" "$GINAN_ATTENTE" docker compose --profile ginan pull -q ginan ginan-mongo || code=$?
    [ "$code" -ne 130 ] || return 130
    ginan_images_presentes || { echo "$GINAN_ABSENT"; return 0; }
    code=0
  fi
  # Le lanceur est monté depuis ce dossier : compose ne voit pas qu'il a changé.
  id=$(ginan_compose ps -q ginan 2>/dev/null) || id=
  if [ -n "$id" ] && debut=$(docker inspect --format '{{.State.StartedAt}}' "$id" 2>/dev/null) && debut=$(date -d "$debut" +%s 2>/dev/null) &&
    [ "$(stat -c %Y tiers/ginan/lanceur.sh)" -ge "$debut" ]; then
    recreer=(--force-recreate)
  fi
  "$@" 10m docker compose --profile ginan up -d --no-deps "${recreer[@]}" ginan-mongo ginan || code=$?
  [ "$code" -ne 130 ] || return 130
  [ "$code" -eq 0 ] || { echo "$GINAN_ABSENT"; return 0; }
  echo "Ginan installé. Il reste éteint tant qu'un administrateur ne l'allume pas (Réseau › SSR et PPP › Ginan)."
}
