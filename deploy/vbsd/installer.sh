# SPDX-License-Identifier: AGPL-3.0-or-later
# shellcheck shell=bash
# Moteur du VBS (service vbsd, profil « vbs-moteur ») : construit et lancé À PART par deploy/install.sh et
# deploy/update.sh, une fois le hub démarré (fichier inclus, jamais lancé seul). Même modèle que
# deploy/serveur-meteo.sh.
#
# Le profil n'est jamais activé dans .env : « docker compose build » et « up -d » ne regardent donc pas ce
# service, et une panne des dépôts d'où vient son code n'empêche jamais le hub de démarrer.
#
# Installé ne veut pas dire allumé : le moteur est au repos tant qu'un administrateur n'allume pas le VBS dans
# Vigie (Réseau › NEAR et VBS › VBS).
#
# HUB_VBS, dans .env : « off » ne l'installe pas et le retire ; « on » l'installe sur toute machine ; vide, il est
# installé là où il peut l'être (x86-64 ou ARM 64 bits, 1,8 Go de mémoire et 4 Go libres au moins). Une
# installation qui s'en sert déjà (conteneur présent, ancien COMPOSE_PROFILES=vbs, VBS_ENABLE=1) le garde.
VBS_ATTENTE=60m
VBS_ABSENT="Le moteur du VBS n'a pas pu être installé, il sera réessayé à la prochaine mise à jour (HUB_VBS=off dans .env pour ne plus l'essayer). Le hub marche sans lui."
VBS_ESSAYER="Pour l'essayer quand même : HUB_VBS=on dans .env, puis relancer deploy/update.sh (docs/guides/installer-vbs.md)."

vbs_compose() { docker compose --profile vbs-moteur "$@"; }

vbs_env() { # nom : sa valeur dans .env, sans guillemets, commentaire ni espace
  { grep -E "^$1=" .env 2>/dev/null || true; } | tail -1 | cut -d= -f2- | sed 's/[[:space:]]#.*//' | tr -d "\"' \t\r"
}

# HUB_VBS donné à la commande (« sudo HUB_VBS=off ./deploy/install.sh »), en minuscules ; rend 1 et le dit s'il
# n'est pas compris.
vbs_choix() {
  local choix
  choix=$(printf '%s' "${HUB_VBS:-}" | tr '[:upper:]' '[:lower:]')
  case "$choix" in
    ""|on|off|auto|0|1) echo "$choix" ;;
    *) echo "HUB_VBS=$choix n'est pas compris (on, off ou vide)." >&2; return 1 ;;
  esac
}

# Note ce choix dans .env, sur lequel il l'emporte.
vbs_choisir() {
  local choix
  choix=$(vbs_choix) || return 1
  [ -n "$choix" ] || return 0
  if grep -q '^HUB_VBS=' .env; then
    sed -i "s/^HUB_VBS=.*/HUB_VBS=$choix/" .env
  else
    [ -z "$(tail -c 1 .env)" ] || echo >> .env
    echo "HUB_VBS=$choix" >> .env
  fi
}

# Ancien choix fait dans .env, avant HUB_VBS.
vbs_profil_ancien() { case ",$(vbs_env COMPOSE_PROFILES)," in *,vbs,*) ;; *) return 1 ;; esac; }

# Une installation d'avant HUB_VBS s'en sert-elle déjà ? Elle le garde.
vbs_deja_voulu() {
  vbs_profil_ancien || [ "$(vbs_env VBS_ENABLE)" = 1 ] || [ -n "$(vbs_compose ps -aq vbsd 2>/dev/null)" ]
}

# Cette machine peut-elle construire et porter le moteur ? Sinon, le dit et rend 1. Les 4 Go libres sont une
# marge de prudence pour les outils de construction, pas une mesure.
vbs_machine_ok() {
  local machine memoire libre
  machine=$(uname -m)
  case "$machine" in
    x86_64|amd64|aarch64|arm64) ;;
    *) echo "Moteur du VBS non installé : il n'a pas été essayé sur cette sorte de machine ($machine). $VBS_ESSAYER"
       return 1 ;;
  esac
  memoire=$(awk '/^MemTotal:/ {print $2}' "${VBS_MEMINFO:-/proc/meminfo}")
  if [ "${memoire:-0}" -lt 1800000 ]; then
    echo "Moteur du VBS non installé : moins de 1,8 Go de mémoire sur cette machine. $VBS_ESSAYER"
    return 1
  fi
  libre=$(docker info --format '{{.DockerRootDir}}' 2>/dev/null) || libre=
  [ -d "$libre" ] || libre=.
  libre=$(df -Pk "$libre" 2>/dev/null | awk 'NR==2 {print $4}') || libre=
  if [ "${libre:-0}" -lt 4000000 ]; then
    echo "Moteur du VBS non installé : moins de 4 Go libres sur le disque pour le construire. $VBS_ESSAYER"
    return 1
  fi
}

# Empreinte de la recette et du lanceur : l'image en porte une copie, et n'est reconstruite que si elle change.
vbs_recette() {
  cat deploy/vbsd/Dockerfile deploy/vbsd/entrypoint.sh deploy/vbsd/journal.sh deploy/vbsd/supervision.sh \
    deploy/reserve-disque.sh c/rtkc-hub/src/disque_reserve.h | sha256sum | cut -d' ' -f1
}

vbs_image_recette() { # empreinte portée par l'image en place ; rend 1 sans image
  docker image inspect --format '{{index .Config.Labels "rtkc.vbs.recette"}}' rtkc-hub/vbsd:local 2>/dev/null
}

# Pose le programme de l'image dans le volume que le hub lit (carte de couverture, outil de décision).
vbs_poser() { vbs_compose run --rm --no-deps -T vbsd-programme </dev/null >/dev/null 2>&1; }

# Retire le conteneur, son état et le programme posé pour le hub : il le dirait encore installé. Les
# réglages du VBS et son journal restent.
vbs_retirer() {
  vbs_compose rm -sf vbsd >/dev/null 2>&1 || true
  if vbs_image_recette >/dev/null; then
    # shellcheck disable=SC2016
    vbs_compose run --rm --no-deps -T --entrypoint sh vbsd -c \
      'rm -f /var/lib/vbs/bin/moteur-etat.json' </dev/null >/dev/null 2>&1 || true
    vbs_compose run --rm --no-deps -T --entrypoint rm vbsd-programme -f /programme/vbsd </dev/null >/dev/null 2>&1 || true
  fi
}

# vbs_installer LANCEUR… : applique HUB_VBS. LANCEUR borne la durée (« borne » ou « timeout »). Ne fait jamais
# échouer l'installation ni la mise à jour ; seul un arrêt demandé (Ctrl-C) rend 130.
vbs_installer() {
  local code=0 choix id avant relances services recette place garde=
  # Lue en entier avant d'y chercher, comme dans deploy/serveur-meteo.sh.
  services=$(vbs_compose config --services 2>/dev/null) || return 0
  grep -qx vbsd <<< "$services" || return 0
  if vbs_profil_ancien; then
    echo "Dans .env, « vbs » dans COMPOSE_PROFILES n'a plus d'effet et peut être retiré : voir HUB_VBS dans .env.example."
  fi
  choix=$(vbs_env HUB_VBS | tr '[:upper:]' '[:lower:]')
  case "$choix" in
    on|1) ;;
    ""|auto) vbs_deja_voulu || vbs_machine_ok || return 0 ;;
    off|0)
      vbs_retirer
      echo "Moteur du VBS refusé (HUB_VBS=off dans .env). Si le VBS est allumé dans Vigie, l'y éteindre aussi."
      return 0 ;;
    *) echo "HUB_VBS=$choix n'est pas compris (on, off ou vide) : le moteur du VBS n'est pas touché."; return 0 ;;
  esac
  ! vbs_deja_voulu || garde=1
  recette=$(vbs_recette)
  place=$(vbs_image_recette) || place=absente
  if [ "$place" != "$recette" ]; then
    echo "==> Moteur du VBS : téléchargement et compilation"
    VBS_RECETTE=$recette DOCKER_BUILDKIT=1 "$@" "$VBS_ATTENTE" docker compose --profile vbs-moteur build -q vbsd || code=$?
    [ "$code" -ne 130 ] || return 130
    if [ "$code" -ne 0 ] || [ "$(vbs_image_recette)" != "$recette" ]; then
      [ "$place" != absente ] || { echo "$VBS_ABSENT"; return 0; }
      echo "Le moteur du VBS n'a pas pu être mis à jour : la version en place est gardée, il sera réessayé à la prochaine mise à jour."
      garde=ancienne
    fi
    code=0
  fi
  vbs_poser || echo "Le programme du moteur du VBS n'a pas pu être posé pour le hub : Vigie peut le dire absent. Relancer deploy/update.sh."
  "$@" 10m docker compose --profile vbs-moteur up -d --no-deps vbsd || code=$?
  [ "$code" -ne 130 ] || return 130
  [ "$code" -eq 0 ] || { echo "$VBS_ABSENT"; return 0; }
  # Un lanceur qui s'arrête dès son départ serait relancé sans fin par Docker : retiré, et dit. Seules comptent
  # les relances pendant l'attente : un conteneur gardé peut en porter une ancienne.
  id=$(vbs_compose ps -aq vbsd 2>/dev/null) || id=
  avant=$(docker inspect --format '{{.RestartCount}}' "${id:-absent}" 2>/dev/null) || avant=
  sleep "${VBS_PAUSE:-5}"
  relances=$(docker inspect --format '{{.RestartCount}}' "${id:-absent}" 2>/dev/null) || relances=
  if [ "${relances:-0}" -gt "${avant:-0}" ] 2>/dev/null; then
    vbs_retirer
    echo "Le moteur du VBS s'arrête dès son lancement sur cette machine : il est retiré. HUB_VBS=off dans .env évite de le réessayer."
    return 0
  fi
  case "$garde" in
    ancienne) ;; # déjà dit
    1) echo "Moteur du VBS à jour. Il garde le réglage de Vigie, allumé ou éteint (Réseau › NEAR et VBS › VBS)." ;;
    *) echo "Moteur du VBS installé. Il ne tourne que si un administrateur a allumé le VBS (Réseau › NEAR et VBS › VBS)." ;;
  esac
}
