# À sourcer par deploy/update.sh, verrou tenu (descripteur 9). L'affichage, le suivi lu par Vigie et
# le blocage de l'arrêt tournent à côté de la mise à jour, jamais au milieu : les tuer n'y change rien.
SUIVI_ETAT=echec # « reussie » n'est écrit qu'à la dernière ligne d'update.sh
RTKC_MAJ_RUN=${RTKC_MAJ_RUN:-/run/rtkc-hub-maj}
trap 'exit 130' INT
trap 'exit 143' TERM

# Durée maximale d'une construction : variable d'environnement, puis .env, sinon 3 h.
CONSTRUCTION_MAX=${RTKC_MAJ_CONSTRUCTION_MAX:-$(sed -n 's/^RTKC_MAJ_CONSTRUCTION_MAX=//p' .env 2>/dev/null | tail -1 || true)}
if ! [[ "${CONSTRUCTION_MAX:=3h}" =~ ^[1-9][0-9]{0,4}[smh]$ ]]; then
  echo "RTKC_MAJ_CONSTRUCTION_MAX : valeur inattendue (exemples : 90m, 3h) ; 3 h retenues." >&2
  CONSTRUCTION_MAX=3h
fi

suivi() {
  [ -n "${RTKC_MAJ_SUIVI:-}" ] || return 0
  timeout 20 python3 -I deploy/suivi-maj.py noter "$PWD/data/host" "$@" 9>&- || true
}
suivi_debut() {
  # Suite relancée par une version qui a déjà commencé son suivi : même processus, tout tourne déjà.
  [ "${RTKC_MAJ_SUIVI:-}" != "$$" ] || return 0
  unset RTKC_MAJ_SUIVI
  local journal=$RTKC_MAJ_RUN/journal action="" retenu=""
  echo "==> Mise à jour du hub : n'éteignez pas et ne redémarrez pas cette machine."
  # Arrêt et redémarrage refusés par le système tant que ce processus vit, quand il le permet.
  systemd-inhibit --what=shutdown --mode=block --who="RTKC Hub" --why="Mise à jour du hub en cours" \
    tail --pid=$$ -f /dev/null </dev/null >/dev/null 2>&1 9>&- &
  for _ in 1 2 3 4 5 6; do
    sleep 0.5
    if systemd-inhibit --list 2>/dev/null 9>&- | grep "RTKC Hub" >/dev/null; then retenu=1; break; fi
    kill -0 $! 2>/dev/null || break
  done
  if [ -n "$retenu" ]; then
    echo "    Un redémarrage demandé par erreur devrait être refusé, sans garantie. S'il le faut vraiment : sudo systemctl reboot -i"
  else
    echo "    Attention : cette machine ne retient PAS un redémarrage pendant la mise à jour."
  fi
  if ! (umask 077; mkdir -p "$RTKC_MAJ_RUN" && : > "$journal") 2>/dev/null; then
    echo "    Suivi dans Vigie indisponible ($RTKC_MAJ_RUN non inscriptible) ; la mise à jour continue."
    return 0
  fi
  export RTKC_MAJ_RUN RTKC_MAJ_SUIVI=$$
  # La sortie va dans un journal, recopié à l'écran : un terminal fermé n'arrête rien.
  tail -n +1 -f --pid=$$ "$journal" 2>/dev/null 9>&- &
  exec >> "$journal" 2>&1
  # Ce que Vigie peut redemander telle quelle (« Reprendre ») ; rien pour une branche donnée à la main.
  if [ -n "$VERSION" ]; then action=hub-update@$VERSION
  elif [ "$BRANCH" = "$(depot_branche .)" ]; then action=hub-update; fi
  timeout 20 python3 -I deploy/suivi-maj.py debut "$PWD/data/host" "action=$action" "limite=$CONSTRUCTION_MAX" 9>&- || true
  python3 -I deploy/suivi-maj.py veiller "$PWD/data/host" $$ </dev/null >/dev/null 2>&1 9>&- &
}
suivi_fin() {
  [ "$1" -eq 0 ] || SUIVI_ETAT=echec
  suivi "etat=$SUIVI_ETAT"
  [ -z "${RTKC_MAJ_SUIVI:-}" ] || sleep 0.3 # les dernières lignes arrivent à l'écran avant l'invite
}

# borne DURÉE commande : arrêtée avec tout son groupe au bout de DURÉE, ou par Ctrl-C et l'arrêt du service.
borne() {
  local duree=$1 code=0 p="" arret=""
  shift
  # Posé avant le lancement : un arrêt reçu avant que « p » soit connu est repris juste après.
  trap 'arret=1; [ -z "$p" ] || kill "$p" 2>/dev/null' INT TERM
  timeout -k 60 "$duree" "$@" &
  p=$!
  [ -z "$arret" ] || kill "$p" 2>/dev/null || true
  wait "$p" || { code=$?; wait "$p" 2>/dev/null || true; }
  trap 'exit 130' INT
  trap 'exit 143' TERM
  [ -z "$arret" ] || code=130
  [ "$code" -ne 124 ] || echo "Arrêtée : plus de $duree sans finir ($*)." >&2
  return "$code"
}

# Le conteneur du caster sera-t-il remplacé, rovers coupés ? Même image et mêmes réglages : non.
caster_touche() {
  local id image reglages voulue voulus
  id=$(docker compose ps -q caster 2>/dev/null) || id=
  image=$(docker inspect --format '{{.Image}}' "$id" 2>/dev/null) || image=
  reglages=$(docker inspect --format '{{index .Config.Labels "com.docker.compose.config-hash"}}' "$id" 2>/dev/null) || reglages=
  voulue=$(docker image inspect --format '{{.Id}}' "$(docker inspect --format '{{.Config.Image}}' "$id" 2>/dev/null)" 2>/dev/null) || voulue=
  voulus=$(docker compose config --hash caster 2>/dev/null | awk '{print $2}') || voulus=
  if [ -z "$image" ] || [ -z "$reglages" ] || [ -z "$voulue" ] || [ -z "$voulus" ]; then echo inconnu
  elif [ "$image $reglages" = "$voulue $voulus" ]; then echo reste
  else echo remplace; fi
}

# Le caster et Vigie répondent-ils ? 3 min au plus ; sinon échec APRÈS remplacement : l'ancienne version ne tourne plus.
attendre_hub() {
  local id etat service muets
  for _ in $(seq 36); do
    muets=
    for service in caster backoffice; do
      id=$(docker compose ps -q "$service" 2>/dev/null) || id=
      etat=$(docker inspect --format '{{if .State.Health}}{{.State.Health.Status}}{{else}}{{.State.Status}}{{end}}' "$id" 2>/dev/null) || etat=
      case "$etat" in healthy|running) ;; *) muets="$muets $service" ;; esac
    done
    [ -n "$muets" ] || return 0
    sleep 5
  done
  echo "La nouvelle version est en place, mais ne répond pas :$muets. À lire : docker compose logs --tail 50$muets" >&2
  return 1
}
