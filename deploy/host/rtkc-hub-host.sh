#!/bin/bash
# Côté hôte, toutes les 5 min (systemd timer rtkc-hub-host.timer, root) :
#  - écrit data/host/updates.json : paquets à mettre à jour, redémarrage requis, bridage (vcgencmd),
#    versions Docker et du dépôt du hub ;
#  - exécute la demande déposée par l'agent hub-host dans data/host/request :
#    upgrade (apt-get upgrade), prune (nettoyage Docker), reboot ; résultat dans action-result.json.
# L'agent conteneurisé ne fait que lire /proc, /sys et la socket Docker ; seul ce script agit.
set -u
HUB_DIR="${HUB_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
D="$HUB_DIR/data/host"
mkdir -p "$D" || exit 1
[ ! -L "$HUB_DIR/data" ] && [ ! -L "$D" ] || exit 1
export DEBIAN_FRONTEND=noninteractive

write_host_file() {
  python3 "$HUB_DIR/deploy/host/write-host-report.py" "$D" "$1"
}

report() {
  local upg reboot thr thr_hex rev
  # Liste des paquets à mettre à jour (sans toucher au système).
  apt-get update -q >/dev/null 2>&1 || true
  upg=$(apt-get -s upgrade 2>/dev/null | awk '/^Inst /{print $2" "$3" -> "$4}' | sed 's/[()]//g')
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
  rev=$(git -C "$HUB_DIR" rev-parse --short HEAD 2>/dev/null || echo "")
  branch=$(git -C "$HUB_DIR" rev-parse --abbrev-ref HEAD 2>/dev/null || echo "")
  git -C "$HUB_DIR" fetch -q origin 2>/dev/null || true
  behind=$(git -C "$HUB_DIR" rev-list --count "HEAD..origin/$branch" 2>/dev/null || echo 0)
  python3 - updates.json "$upg" "$reboot" "$thr" "$thr_hex" "$rev" "$branch" "$behind" <<'PY' | write_host_file updates.json
import json, sys, datetime
f, upg, reboot, thr, thr_hex, rev, branch, behind = sys.argv[1:9]
pk = [l for l in upg.splitlines() if l.strip()]
json.dump({
  "at": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z"),
  "apt_upgradable": pk, "apt_count": len(pk), "reboot_required": reboot == "true",
  "throttled": None if thr == "null" else thr == "true", "throttled_hex": None if thr_hex == "null" else thr_hex.strip('"'),
  "hub_rev": rev, "hub_branch": branch, "hub_behind": int(behind or 0),
}, sys.stdout)
PY
}

run_request() {
  local req
  req=$(python3 "$HUB_DIR/deploy/host/write-host-report.py" "$D" --take-request) || return 1
  [ -n "$req" ] || return 0
  local start; start=$(date -u +%FT%TZ)
  local ok=true out

  case "$req" in
    upgrade)
      out=$(apt-get -y -q upgrade 2>&1 | tail -40) || ok=false ;;
    prune)
      out=$(docker image prune -f 2>&1; docker builder prune -f --filter until=168h 2>&1; journalctl --vacuum-size=200M 2>&1) || ok=false ;;
    hub-update)
      out=$(cd "$HUB_DIR" && ./deploy/update.sh 2>&1 | tail -60) || ok=false ;;
    reboot)
      out="redémarrage demandé" ;;
    *)
      out="demande inconnue : $req"; ok=false ;;
  esac
  printf '== %s demande : %s\n%s\n' "$start" "$req" "$out" | write_host_file action.log
  python3 - action-result.json "$req" "$start" "$ok" "$out" <<'PY' | write_host_file action-result.json
import json, sys, datetime
f, req, start, ok, out = sys.argv[1:6]
json.dump({"action": req, "started_at": start, "finished_at": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z"),
           "ok": ok == "true", "output": out[-4000:]}, sys.stdout)
PY
  if [ "$req" = reboot ]; then
    sync; systemctl reboot
  fi
}

run_request
python3 "$HUB_DIR/deploy/host/storage-smart.py" "$D" || true
report
