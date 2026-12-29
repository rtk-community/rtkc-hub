# SPDX-License-Identifier: AGPL-3.0-or-later
# shellcheck shell=bash
# Serveur météo inclus (service open-meteo, profil « meteo-inclus ») : téléchargé et lancé À PART par
# deploy/install.sh et deploy/update.sh, une fois le hub démarré (fichier inclus, jamais lancé seul).
#
# Le profil n'est jamais activé dans .env : « docker compose up -d » ne regarde donc pas ce service, et une panne
# de ghcr.io, d'où vient son image, n'empêche jamais le hub de démarrer.
#
# Lancé ne veut pas dire allumé : la météo est éteinte d'origine dans le hub, et ce serveur ne contacte
# l'hébergeur de ses données qu'à la première lecture demandée par le hub.
#
# HUB_METEO, dans .env : « off » ne le télécharge pas et le retire ; « on » le lance sur toute machine ; vide, il
# n'est lancé que là où il peut marcher (x86-64 avec AVX2, 1,8 Go de mémoire au moins), et retiré ailleurs. À
# l'installation, il peut être donné à la commande (meteo_choisir) : .env n'existe pas encore.
METEO_ATTENTE=15m
METEO_ABSENTE="Le serveur météo n'a pas pu être installé, il sera réessayé à la prochaine mise à jour (HUB_METEO=off dans .env pour ne plus l'essayer)."
METEO_ESSAYER="Pour l'essayer quand même : HUB_METEO=on dans .env, puis relancer deploy/update.sh (docs/exploitation/meteo-serveur-local.md)."

meteo_compose() { docker compose --profile meteo-inclus "$@"; }

meteo_env() { # nom : sa valeur dans .env, sans guillemets, commentaire ni espace
  { grep -E "^$1=" .env 2>/dev/null || true; } | tail -1 | cut -d= -f2- | sed 's/[[:space:]]#.*//' | tr -d "\"' \t\r"
}

# HUB_METEO donné à la commande (« sudo HUB_METEO=off ./deploy/install.sh »), en minuscules ; rend 1 et le dit s'il
# n'est pas compris.
meteo_choix() {
  local choix
  choix=$(printf '%s' "${HUB_METEO:-}" | tr '[:upper:]' '[:lower:]')
  case "$choix" in
    ""|on|off|auto|0|1) echo "$choix" ;;
    *) echo "HUB_METEO=$choix n'est pas compris (on, off ou vide)." >&2; return 1 ;;
  esac
}

# Note ce choix dans .env, sur lequel il l'emporte.
meteo_choisir() {
  local choix
  choix=$(meteo_choix) || return 1
  [ -n "$choix" ] || return 0
  if grep -q '^HUB_METEO=' .env; then
    sed -i "s/^HUB_METEO=.*/HUB_METEO=$choix/" .env
  else
    [ -z "$(tail -c 1 .env)" ] || echo >> .env
    echo "HUB_METEO=$choix" >> .env
  fi
}

# Cette machine peut-elle faire tourner l'image publiée ? Sinon, le dit et rend 1.
meteo_machine_ok() {
  local machine memoire
  machine=$(uname -m)
  case "$machine" in
    x86_64|amd64) ;;
    *) echo "Serveur météo non lancé : il n'a pas encore été essayé sur cette sorte de machine ($machine). $METEO_ESSAYER"
       return 1 ;;
  esac
  if ! grep -qw avx2 "${METEO_CPUINFO:-/proc/cpuinfo}"; then
    echo "Serveur météo non lancé : le processeur n'a pas les instructions AVX2 qu'il demande. $METEO_ESSAYER"
    return 1
  fi
  memoire=$(awk '/^MemTotal:/ {print $2}' "${METEO_MEMINFO:-/proc/meminfo}")
  if [ "${memoire:-0}" -lt 1800000 ]; then
    echo "Serveur météo non lancé : moins de 1,8 Go de mémoire sur cette machine. $METEO_ESSAYER"
    return 1
  fi
}

meteo_image_presente() {
  local image
  image=$(meteo_compose config --images open-meteo 2>/dev/null) || return 1
  image=${image%%$'\n'*}
  [ -n "$image" ] || return 1
  docker image inspect --format '{{.Id}}' "$image" >/dev/null 2>&1
}

meteo_retirer() { meteo_compose rm -sf open-meteo >/dev/null 2>&1 || true; }

# meteo_installer LANCEUR… : applique HUB_METEO. LANCEUR borne la durée (« borne » ou « timeout »). Ne fait jamais
# échouer l'installation ni la mise à jour ; seul un arrêt demandé (Ctrl-C) rend 130.
meteo_installer() {
  local code=0 choix id relances services
  # Lue en entier avant d'y chercher : un « grep -q » en bout de tuyau couperait la liste en cours d'écriture, et
  # le serveur météo serait sauté sans rien dire.
  services=$(meteo_compose config --services 2>/dev/null) || return 0
  grep -qx open-meteo <<< "$services" || return 0
  if grep -qE '^(OPEN_METEO_[A-Z_]+=|COMPOSE_PROFILES=(.*[,"'\''])?meteo([,"'\'' ]|$))' .env 2>/dev/null; then
    echo "Dans .env, les lignes OPEN_METEO_… et le profil « meteo » n'ont plus d'effet : voir HUB_METEO dans .env.example."
  fi
  choix=$(meteo_env HUB_METEO | tr '[:upper:]' '[:lower:]')
  case "$choix" in
    on|1) ;;
    ""|auto) meteo_machine_ok || { meteo_retirer; return 0; } ;; # peut tourner encore, d'un « on » d'avant
    off|0) meteo_retirer; echo "Serveur météo refusé (HUB_METEO=off dans .env)."; return 0 ;;
    *) echo "HUB_METEO=$choix n'est pas compris (on, off ou vide) : le serveur météo n'est pas touché."; return 0 ;;
  esac
  if ! meteo_image_presente; then
    echo "==> Serveur météo : téléchargement"
    "$@" "$METEO_ATTENTE" docker compose --profile meteo-inclus pull -q open-meteo || code=$?
    [ "$code" -ne 130 ] || return 130
    meteo_image_presente || { echo "$METEO_ABSENTE"; return 0; }
  fi
  "$@" 10m docker compose --profile meteo-inclus up -d --no-deps open-meteo || code=$?
  [ "$code" -ne 130 ] || return 130
  [ "$code" -eq 0 ] || { echo "$METEO_ABSENTE"; return 0; }
  # Un programme qui s'arrête dès son lancement serait relancé sans fin par Docker : retiré, et dit.
  sleep "${METEO_PAUSE:-5}"
  id=$(meteo_compose ps -aq open-meteo 2>/dev/null) || id=
  relances=$(docker inspect --format '{{.RestartCount}}' "${id:-absent}" 2>/dev/null) || relances=
  if [ "${relances:-0}" -gt 0 ] 2>/dev/null; then
    meteo_retirer
    echo "Le serveur météo s'arrête dès son lancement sur cette machine : il est retiré. HUB_METEO=off dans .env évite de le réessayer."
    return 0
  fi
  echo "Serveur météo lancé. La météo reste éteinte tant qu'un administrateur ne l'allume pas (Réseau › Météo et ionosphère)."
}
