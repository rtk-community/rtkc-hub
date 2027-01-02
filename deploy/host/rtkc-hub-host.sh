#!/bin/bash
# Côté hôte, toutes les 5 min (systemd timer rtkc-hub-host.timer, ancien nom rtkc-hub-host.timer, root) :
#  - écrit data/host/updates.json : paquets à mettre à jour, redémarrage requis, bridage (vcgencmd),
#    versions Docker et du dépôt du hub, programmes extérieurs (programmes.py : version, en marche ou non) ;
#  - exécute la demande déposée par l'agent hub-host dans data/host/request.json (datée, annulable :
#    l'agent la retire dès qu'elle est annulée dans Vigie) ou, ancien format, data/host/request :
#    upgrade (apt-get upgrade), prune (nettoyage Docker), reboot, hub-update (dernier code de la
#    branche suivie), hub-update@vX.Y.Z (cette version publiée) ; résultat dans action-result.json.
#    hub-check (« Rechercher » de Vigie) n'exécute rien : le relevé qui suit y répond ;
#    Refusée (et notée au journal, avec l'auteur) si expirée, déjà exécutée, ou antérieure au premier
#    passage de ce script (data/host/agent-installed) : une demande restée d'avant l'installation
#    n'est jamais exécutée sans être redemandée.
#  - un « apt update » tapé à la main ne déclenche rien : seul un fichier de demande fait agir.
# L'agent conteneurisé ne fait que lire /proc, /sys et la socket Docker ; seul ce script agit.
set -u
HUB_DIR="${HUB_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
D="$HUB_DIR/data/host"
mkdir -p "$D" || exit 1
[ ! -L "$HUB_DIR/data" ] && [ ! -L "$D" ] || exit 1
export DEBIAN_FRONTEND=noninteractive
# Git sous l'identité du propriétaire du dépôt ; personne n'est là pour répondre à une question.
. "$HUB_DIR/deploy/git-depot.sh"
export GIT_TERMINAL_PROMPT=0

write_host_file() {
  python3 "$HUB_DIR/deploy/host/write-host-report.py" "$D" "$1"
}

report() {
  local upg upg_su=true reboot thr thr_hex rev branch behind target target_tag upcoming debut recupere=false versions programmes
  # Liste des paquets à mettre à jour (sans toucher au système). Par défaut, « apt-get update » réussit
  # même quand aucun dépôt ne répond ; Error-Mode=any le fait échouer. Une liste vide après un échec
  # donne un nombre « null » (non vérifiable), jamais 0 ; des paquets déjà connus restent comptés.
  apt-get update -q -o APT::Update::Error-Mode=any >/dev/null 2>&1 || upg_su=false
  upg=$(set -o pipefail; apt-get -s upgrade 2>/dev/null | awk '/^Inst /{print $2" "$3" -> "$4}' | sed 's/[()]//g') || upg_su=false
  reboot=false; [ -f /var/run/reboot-required ] && reboot=true
  thr=null; thr_hex=null
  if command -v vcgencmd >/dev/null 2>&1; then
    thr_hex=$(vcgencmd get_throttled 2>/dev/null | cut -d= -f2)
    # bit 0 : sous-tension actuelle, bit 1 : fréquence bridée, bit 2 : limitation thermique, bit 3 : température limite douce
    if [ -n "$thr_hex" ]; then
      v=$((thr_hex & 0xF)); [ "$v" -ne 0 ] && thr=true || thr=false
      thr_hex="\"$thr_hex\""
    fi
  fi
  # Version illisible (hub_rev vide) ou dépôt distant injoignable : le retard est « null » (non
  # vérifiable), jamais 0, qui voudrait dire « à jour ». Un retard déjà connu reste vrai.
  # Les refus de git restent dans le journal du service.
  rev=$(git_depot "$HUB_DIR" rev-parse --short HEAD || echo "")
  branch=$(depot_branche "$HUB_DIR" 2>/dev/null || echo "")
  behind=null
  debut=$(date -u +%FT%TZ)
  if [ -n "$rev" ]; then
    # --prune : une branche supprimée du dépôt distant ne garde pas sa dernière version connue ici, qui
    # ferait dire « à jour » pour toujours alors que la mise à jour échoue.
    if depot_recuperer "$HUB_DIR"; then
      recupere=true
      behind=$(git_depot "$HUB_DIR" rev-list --count "HEAD..origin/$branch" || echo null)
    else
      behind=$(git_depot "$HUB_DIR" rev-list --count "HEAD..origin/$branch" 2>/dev/null || echo null)
      [ "$behind" != 0 ] || behind=null
    fi
  fi
  # Version disponible et ses notes (hub C) : lues dans le dépôt local, après le fetch ci-dessus ;
  # aucune autre requête réseau.
  target=$(git_depot "$HUB_DIR" rev-parse --short "origin/$branch" 2>/dev/null || echo "")
  target_tag=$(git_depot "$HUB_DIR" describe --tags --abbrev=0 "origin/$branch" 2>/dev/null || echo "")
  upcoming=$(git_depot "$HUB_DIR" log --format='%h%x09%s' -n 20 "HEAD..origin/$branch" 2>/dev/null || echo "")
  # Versions publiées (deploy/versions-publiees.json de la branche main), lues au même endroit.
  versions=$(python3 -I "$HUB_DIR/deploy/host/versions_publiees.py" releve "$HUB_DIR" "$debut" "$recupere" || echo null)
  # Programmes extérieurs (PostgreSQL, Ginan…) : lecture seule, sans réseau.
  programmes=$(timeout 90 python3 -I "$HUB_DIR/deploy/host/programmes.py" "$HUB_DIR" || echo null)
  # Les textes de longueur libre passent par des descripteurs : un argument de commande est limité à
  # 128 Kio, et une liste trop longue empêchait d'écrire tout le relevé.
  local pare_feu
  pare_feu=$(sed -n 's/^HUB_FIREWALL_EXPECTED=//p' "$HUB_DIR/.env" 2>/dev/null | tail -n 1)
  python3 - updates.json "$reboot" "$thr" "$thr_hex" "$rev" "$branch" "$behind" "$target" "$target_tag" "$HUB_DIR/deploy/host/write-host-report.py" "$upg_su" "$pare_feu" <<'PY' 3<<<"$upg" 4<<<"$upcoming" 5<<<"$versions" 6<<<"$programmes" | write_host_file updates.json
import json, runpy, sys, datetime
f, reboot, thr, thr_hex, rev, branch, behind, target, target_tag, helper, upg_su = sys.argv[1:12]
upg, upcoming, versions, programmes = (open(d, encoding="utf-8", errors="replace").read() for d in (3, 4, 5, 6))
def partie(cle, texte, nom):
    # Lecture ratée, illisible ou démesurée : la clé manque, le reste du relevé est écrit.
    try:
        lu = json.loads(texte) if len(texte.encode()) <= 256 * 1024 else None
    except (ValueError, RecursionError):
        lu = None
    if isinstance(lu, dict):
        return {cle: lu}
    print("rtkc-hub-host : " + nom + " : relevé absent ou illisible", file=sys.stderr)
    return {}
outils = runpy.run_path(helper)
hub_notes = outils["hub_notes"]
pk = [l for l in upg.splitlines() if l.strip()]
json.dump({
  "at": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z"),
  "apt_upgradable": pk, "apt_count": len(pk) if pk or upg_su == "true" else None, "reboot_required": reboot == "true",
  "throttled": None if thr == "null" else thr == "true", "throttled_hex": None if thr_hex == "null" else thr_hex.strip('"'),
  "hub_rev": rev, "hub_branch": branch, "hub_behind": None if behind == "null" else int(behind),
  "hub_target_rev": target[:12] or None, "hub_target_tag": target_tag[:64] or None,
  "hub_upcoming": hub_notes(upcoming),
  "firewall": outils["pare_feu"](sys.argv[12]),
  **partie("hub_releases", versions, "versions publiées"), **partie("programs", programmes, "programmes utilisés"),
}, sys.stdout)
PY
}

# Verrou de deploy/update.sh, gardé par ce script seul (« 9>&- » sur les programmes lancés).
# Sans attente, sauf « prendre_verrou -w SECONDES ».
prendre_verrou() {
  mkdir -p "$HUB_DIR/backups"
  # « <> » : un tube nommé posé là par un conteneur ne bloque pas, rien n'est vidé.
  exec 9<> "$HUB_DIR/backups/.maj.verrou" || return 1
  flock "${@:--n}" 9 || { exec 9>&-; return 1; }
}
REFUS_MAJ="Refusé : le hub se met à jour (ou une restauration est en cours). Rien n'a été fait ; à redemander ensuite."
REPRISE="$HUB_DIR/data/backup/.vigie/reprise.json" # restauration à terminer

run_request() {
  local req faire refus=false tardive code=0
  req=$(python3 "$HUB_DIR/deploy/host/write-host-report.py" "$D" --take-request) || return 1
  [ -n "$req" ] || return 0
  # Recherche des versions publiées : rien à exécuter, le relevé qui suit interroge le dépôt distant.
  # Le compte rendu de la dernière action n'est pas touché ; un fichier repère prévient l'agent.
  if [ "$req" = hub-check ]; then RECHERCHE=true; return 0; fi
  local start; start=$(date -u +%FT%TZ)
  local ok=true out
  faire=$req
  case "$req" in
    upgrade|prune|reboot) prendre_verrou || { refus=true; faire=refus; } ;;
    # Reprise ratée : une mise à jour partirait d'une installation à moitié restaurée.
    hub-update*) [ ! -e "$REPRISE" ] || { refus=true; faire=refus; } ;;
  esac

  # Le résultat est celui du programme, pas celui de « tail » : pipefail, dans le seul
  # sous-interpréteur de la commande. Le nettoyage échoue si l'une de ses étapes échoue.
  case "$faire" in
    refus)
      ok=false out=$REFUS_MAJ ;;
    upgrade)
      out=$(exec 9>&-; set -o pipefail; apt-get -y -q upgrade 2>&1 | tail -40) || ok=false ;;
    prune)
      out=$(exec 9>&-; code=0
        docker image prune -f 2>&1 || code=1
        docker builder prune -f --filter until=168h 2>&1 || code=1
        journalctl --vacuum-size=200M 2>&1 || code=1
        exit "$code") || ok=false ;;
    hub-update)
      # HEAD : la branche suivie, même quand une version publiée est en place.
      out=$(set -o pipefail; cd "$HUB_DIR" && ./deploy/update.sh HEAD 2>&1 | tail -60) || code=$? ;;
    hub-update@*)
      out=$(set -o pipefail; cd "$HUB_DIR" && ./deploy/update.sh --version "${req#hub-update@}" 2>&1 | tail -60) || code=$? ;;
    reboot)
      out="redémarrage demandé" ;;
    *)
      out="demande inconnue : $req"; ok=false ;;
  esac
  case "$faire" in
    hub-update*)
      [ "$code" = 0 ] || ok=false
      [ "$code" != 75 ] || refus=true # verrou de mise à jour déjà pris
      # Demande arrivée entre-temps : retirée et notée, jamais exécutée dans la foulée.
      tardive=$(python3 "$HUB_DIR/deploy/host/write-host-report.py" "$D" --refuse-request || true)
      case "$tardive" in
        "") ;;
        hub-check) RECHERCHE=true ;; # le relevé qui suit y répond
        *) out="$out
Demande « $tardive » reçue pendant la mise à jour : refusée, à redemander." ;;
      esac ;;
  esac
  printf '== %s demande : %s\n%s\n' "$start" "$req" "$out" | write_host_file action.log
  python3 - action-result.json "$req" "$start" "$ok" "$out" "$refus" <<'PY' | write_host_file action-result.json
import json, sys, datetime
f, req, start, ok, out, refus = sys.argv[1:7]
json.dump({"action": req, "started_at": start, "finished_at": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z"),
           "ok": ok == "true", "output": out[-4000:], **({"refus": "maj_en_cours"} if refus == "true" else {})}, sys.stdout)
PY
  if [ "$req" = reboot ] && [ "$ok" = true ]; then
    sync; systemctl reboot
    return
  fi
  exec 9>&-
}

python3 "$HUB_DIR/deploy/host/write-host-report.py" "$D" --mark-installed || exit 1
# Le minuteur renouvelle l'inventaire et retire les fichiers expirés, y compris
# sans navigateur. L'unité .path réveille immédiatement le même traitement.
sauvegarde_vigie() (
  cd "$HUB_DIR" || exit 1
  umask 077
  [ -d data/updates ] && [ ! -L data/updates ] && [ ! -L backups ] || exit 1
  prendre_verrou "$@" || exit 75
  exec python3 -I deploy/host/sauvegarde-vigie.py
)
# Demande de Vigie arrivée pendant le court passage du minuteur : attendre un peu, au lieu de la laisser au suivant.
if [ "${1:-}" = --sauvegarde ]; then sauvegarde_vigie -w 20; exit $?; fi
RECHERCHE=false
# Suivi resté « en cours » alors que personne ne tient le verrou : refermé.
if prendre_verrou; then python3 -I "$HUB_DIR/deploy/suivi-maj.py" refermer "$D" 9>&- || true; exec 9>&-; fi
# Une restauration coupée se termine avant toute demande (mise à jour, redémarrage…).
if [ -e "$REPRISE" ]; then sauvegarde_vigie || true; fi
run_request
if [ -f "$HUB_DIR/deploy/host/sauvegarde-vigie.py" ]; then sauvegarde_vigie || true; fi
python3 "$HUB_DIR/deploy/host/storage-smart.py" "$D" || true
report
if [ "$RECHERCHE" = true ]; then date -u +%FT%TZ | write_host_file hub-check-done; fi
