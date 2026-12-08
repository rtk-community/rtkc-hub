#!/usr/bin/env bash
# Essai autonome sur le serveur installé (le serveur d’essai) : joue le scénario complet contre la pile Docker en
# marche et écrit un rapport. À lancer sur le Pi, depuis le dossier du dépôt :
#
#   ./scripts/essai-pi.sh                 # ≈ 8 min ; rapport dans essais/essai-<date>.txt
#   HUB_ADMIN_PASSWORD=… ./scripts/essai-pi.sh   # si le mot de passe admin a été changé
#
# Déroulé : bases simulées (SIM0 « monde » physiquement cohérent + deux flux SSR), sept rovers
# simulés (un par profil), combinaison SSR, PPP temps réel jusqu'au fixe, écart de 1005 signalé,
# adoption de la référence, VBS si activé, charge CPU/mémoire ; puis arrêt des simulateurs et
# archivage des bases d'essai. Rien n'est modifié hors des bases SIM0/SSRA0xSIM0 et des réglages SSR/PPP
# (remis à zéro à la fin). Aucun secret n'est écrit dans le rapport.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
mkdir -p essais
R="essais/essai-$(date +%Y%m%d-%H%M).txt"
exec > >(tee "$R") 2>&1
echo "== essai sur $(hostname) le $(date -Is) — $(git rev-parse --short HEAD 2>/dev/null)"
OKN=0; KON=0
ok() { echo "  ok   $*"; OKN=$((OKN+1)); }
ko() { echo "  ÉCHEC $*"; KON=$((KON+1)); }
note() { echo "  —    $*"; }

command -v python3 >/dev/null || { echo "python3 manquant : sudo apt-get install -y python3"; exit 2; }
PORT=$(grep -E '^HUB_HTTP_PORT=' .env | cut -d= -f2); PORT=${PORT:-80}
PW=${HUB_ADMIN_PASSWORD:-$(grep -E '^ADMIN_PASSWORD=' .env | cut -d= -f2-)}
H="http://127.0.0.1:$PORT"
json() { python3 -c "import sys,json; d=json.load(sys.stdin); print($1)" 2>/dev/null; }
login() { curl -fsS "$H/api/v1/auth/login" -H 'content-type: application/json' \
  -d "$(python3 -c "import json,sys; print(json.dumps({'username':'admin','password':sys.argv[1]}))" "$1")" 2>/dev/null | json 'd["token"]'; }
# Mode développement (HUB_AUTH=off) : pas de connexion.
AUTH=$(curl -fsS "$H/health" 2>/dev/null | json 'd.get("auth","on")')
if [ "$AUTH" = off ]; then TOKEN=dev; else TOKEN=$(login "$PW"); fi
if [ -z "$TOKEN" ] && [ -t 0 ]; then
  # Mot de passe changé dans l'interface : demandé au clavier (non affiché, non enregistré).
  read -r -s -p "Mot de passe admin du back-office : " PW; echo
  TOKEN=$(login "$PW")
fi
[ -n "$TOKEN" ] || { echo "connexion admin impossible (HUB_ADMIN_PASSWORD=… ou saisie au clavier)"; exit 2; }
unset PW
api() { if [ "$TOKEN" = dev ]; then curl -fsS "$H/api/v1$1" "${@:2}"; else curl -fsS "$H/api/v1$1" -H "authorization: Bearer $TOKEN" "${@:2}"; fi; }
sim() { docker compose exec -d backoffice gnss-sim "$@"; }
stats() { docker stats --no-stream --format '{{.Name}} cpu {{.CPUPerc}} mem {{.MemUsage}}' | sed 's/rtkc-hub-//' | tr '\n' ';'; }
cleanup() {
  echo "== nettoyage"
  killsim
  api /ssr -X PATCH -H 'content-type: application/json' -d '{"enabled":false}' >/dev/null 2>&1 || true
  for m in SIM0 SIM1 SIM2 SSRA00SIM0 SSRA01SIM0; do
    api "/bases/$m" -X PATCH -H 'content-type: application/json' -d '{"ppp_enabled":false,"rtk_enabled":false}' >/dev/null 2>&1 || true
    api "/bases/$m" -X DELETE >/dev/null 2>&1 || true
  done
  for id in $(api /ssr | json '" ".join(str(s["id"]) for s in d["sources"] if s["name"] in ("sim0","sim1","eph-sim0"))'); do
    api "/ssr/sources/$id" -X DELETE >/dev/null 2>&1 || true
  done
  echo "== bilan : $OKN ok, $KON échec(s) — rapport : $R"
}
trap cleanup EXIT

echo "== état initial"
curl -fsS "$H/health" | json 'd' || ko "health"
note "charge : $(stats)"
docker compose ps --format '{{.Service}} {{.Status}}' | tr '\n' ';'; echo

echo "== bases simulées"
mkbase() {  # nom lat lon identifiant → mot de passe (base réactivée avec un nouveau mot de passe si elle existe)
  local pw
  pw=$(api /bases -H 'content-type: application/json' \
    -d "{\"mountpoint\":\"$1\",\"lat\":$2,\"lon\":$3,\"identifier\":\"$4\"}" 2>/dev/null | json 'd["source_credentials"]["password"]')
  if [ -z "$pw" ]; then
    api "/bases/$1/state" -H 'content-type: application/json' -d '{"state":"active"}' >/dev/null 2>&1 || true
    pw=$(api "/bases/$1/credentials" -X POST | json 'd["password"]')
  fi
  echo "$pw"
}
killsim() { docker compose exec backoffice sh -c 'for p in /proc/[0-9]*; do grep -qa gnss-sim "$p/cmdline" 2>/dev/null && kill "${p#/proc/}" 2>/dev/null; done; true'; }
P0=$(mkbase SIM0 45.0 3.0 "essai : monde simule");       [ -n "$P0" ] && ok "base SIM0 créée" || ko "création SIM0"
P1=$(mkbase SSRA00SIM0 45.0 3.0 "essai : SSR vrai");     [ -n "$P1" ] || ko "création SSRA00SIM0"
P2=$(mkbase SSRA01SIM0 45.0 3.0 "essai : SSR bruite");   [ -n "$P2" ] || ko "création SSRA01SIM0"
P3=$(mkbase SIM1 45.09 3.0 "essai : voisine simulee"); [ -n "$P3" ] || ko "création SIM1"
P4=$(mkbase SIM2 45.0 3.13 "essai : seconde voisine"); [ -n "$P4" ] || ko "création SIM2"
# Essai rejouable : les bases d'un essai précédent reviennent à leur position 1005 (SIM0 : la 1005
# volontairement décalée), sinon la position adoptée par PPP masquerait l'écart à détecter.
for m in SIM0 SIM1 SIM2; do
  api "/bases/$m" -X PATCH -H 'content-type: application/json' -d '{"reset_reference":true,"ppp_enabled":false,"rtk_enabled":false}' >/dev/null 2>&1 || true
done
sleep 3
sim world caster 2101 SIM0 "$P0" "ssr=SSRA00SIM0:$P1" "ssr=SSRA01SIM0:$P2:0.01:0.01:0.5" \
  lat=45.0 lon=3.0 h=500 offset_enu=0.10,-0.05,0.20
# Voisine à 10 km : mêmes satellites (même seed), récepteur différent, position déclarée exacte.
sim world caster 2101 SIM1 "$P3" lat=45.09 lon=3.0 h=480 rcv_seed=2 clk_us=-37
sim world caster 2101 SIM2 "$P4" lat=45.0 lon=3.13 h=450 rcv_seed=3 clk_us=80
i=0
for p in statique pieton agricole vehicule drone fige saut; do
  sim rover caster 2101 NEAR "44.9$i" 3.0 150 "$p"; i=$((i+1))
done
T0=$(date +%s)
note "simulateurs lancés (1 base « monde », 2 flux SSR, 7 rovers)"

echo "== combinaison SSR et PPP"
api /ssr -X PATCH -H 'content-type: application/json' \
  -d '{"enabled":true,"output_mountpoint":"SSRA00RTK0","update_interval_s":5,"min_providers":1,"phase_bias_from":"sim0"}' >/dev/null && ok "combinaison activée" || ko "PATCH /ssr"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"sim0","mountpoint":"SSRA00SIM0"}' >/dev/null || ko "source sim0"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"sim1","mountpoint":"SSRA01SIM0"}' >/dev/null || ko "source sim1"
api /ssr/sources -H 'content-type: application/json' -d '{"name":"eph-sim0","kind":"eph","mountpoint":"SIM0"}' >/dev/null || ko "source eph"
# Les bases simulées sont en ITRF2020 (vérité du simulateur), le réseau réel en ETRF2000.
for m in SIM0 SIM1 SIM2; do api "/bases/$m" -X PATCH -H 'content-type: application/json' -d '{"ref_frame":"ITRF2020"}' >/dev/null 2>&1 || true; done
api /bases/SIM0 -X PATCH -H 'content-type: application/json' -d '{"ppp_enabled":true}' >/dev/null && ok "suivi PPP de SIM0 activé" || ko "ppp_enabled"
for m in SIM0 SIM1 SIM2; do for _ in $(seq 1 20); do api /bases/$m | json 'd["ref_x"] is not None' | grep -q True && break; sleep 3; done; done
api /bases/bulk -H 'content-type: application/json' -d '{"mountpoints":["SIM0","SIM1","SIM2"],"set":{"rtk_enabled":true}}' >/dev/null && ok "contrôle RTK de SIM0, SIM1, SIM2 activé (2 voisines chacune)" || ko "rtk_enabled"
api /ppp -X PATCH -H 'content-type: application/json' -d '{"ppp_interval_s":1,"ppp_log_interval_s":5,"ppp_offset_warn_m":0.05}' >/dev/null || ko "réglages PPP"

echo "== QC de SIM0 (45 s)"
sleep 45
SCORE=$(api /bases/SIM0 | json 'd["health_score"]')
[ "${SCORE:-0}" -ge 90 ] 2>/dev/null && ok "score QC SIM0 = $SCORE" || ko "score QC SIM0 = ${SCORE:-?}"
api /bases/SIM0 | json 'd["ref_source"]' | grep -q rtcm1005 && ok "référence prise dans la 1005" || ko "référence 1005"
note "charge : $(stats)"

echo "== flux SSR combiné"
for _ in $(seq 1 20); do
  api /ssr | json 'd["state"]["status"] == "publishing" and d["state"]["n_sats"] >= 8' | grep -q True && break; sleep 3
done
api /ssr > essais/ssr.json
python3 - essais/ssr.json <<'EOF' && ok "combiné publié : $(python3 -c "import json; d=json.load(open('essais/ssr.json'))['state']; print('%d satellites, %d fournisseurs' % (d['n_sats'], d['n_providers']))")" || ko "combinaison SSR : $(cut -c1-300 essais/ssr.json)"
import json, sys
d = json.load(open(sys.argv[1])); st = d["state"]
assert st["status"] == "publishing" and st["n_sats"] >= 8 and st["n_providers"] == 2
src = {s["name"]: s for s in d["sources"]}
o0 = {o["sys"]: o["m"] for o in src["sim0"]["state"]["clock_offset"]}
o1 = {o["sys"]: o["m"] for o in src["sim1"]["state"]["clock_offset"]}
assert all(abs((o1[k] - o0[k]) - 0.5) < 0.1 for k in o0), (o0, o1)
EOF
note "décalage d'horloge de sim1 retrouvé : $(python3 -c "import json; d=json.load(open('essais/ssr.json')); s={x['name']:x for x in d['sources']}; print(['%s %+.3f m' % (o['sys'], o['m']) for o in s['sim1']['state']['clock_offset']])" 2>/dev/null)"

echo "== rovers (après 90 s de GGA)"
while [ $(( $(date +%s) - T0 )) -lt 95 ]; do sleep 2; done
api /rovers > essais/rovers.json
python3 - essais/rovers.json <<'EOF' && ok "rovers classés : $(python3 -c "import json; print(' '.join(sorted(str(r.get('class')) for r in json.load(open('essais/rovers.json')) if (r.get('user_agent') or '').startswith('NTRIP RtkcHub/'))))")" || ko "rovers : $(cut -c1-300 essais/rovers.json)"
import json, sys
rs = [r for r in json.load(open(sys.argv[1])) if (r.get("user_agent") or "").startswith("NTRIP RtkcHub/")]
assert len(rs) >= 7, len(rs)
classes = sorted(r["class"] for r in rs)
for c in ["statique", "pieton", "agricole", "vehicule", "drone", "position_fixe"]:
    assert c in classes, (c, classes)
EOF
api /rovers/stats | json 'd["sessions"]' >/dev/null && ok "statistiques rovers" || ko "statistiques rovers"

echo "== convergence PPP (jusqu'à 6 min)"
for i in $(seq 1 72); do
  api /ppp/bases/SIM0 | json 'd["status"] == "fixed"' | grep -q True && break; sleep 5
done
api /ppp/bases/SIM0 > essais/ppp.json
python3 - essais/ppp.json <<'EOF' && ok "PPP SIM0 : $(python3 -c "import json; d=json.load(open('essais/ppp.json')); print('%s, écart à la 1005 E %+.3f N %+.3f U %+.3f m (attendu -0.10/+0.05/-0.20), %d sat, %s s après le début' % (d['status'], d['de'], d['dn'], d['du'], d['n_sat'], d['feed']['processed']))")" || ko "PPP : $(cut -c1-400 essais/ppp.json)"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["status"] in ("fixed", "float"), d["status"]
tol = 0.03 if d["status"] == "fixed" else 0.15
assert abs(d["de"] + 0.10) < tol and abs(d["dn"] - 0.05) < tol and abs(d["du"] + 0.20) < 2 * tol
EOF
note "charge : $(stats)"
if python3 -c "import json; d=json.load(open('essais/ppp.json')); exit(0 if d['status']=='fixed' else 1)"; then
  api "/alerts?open=true" | json '[a["key"] for a in d]' | grep -q 'ppp:offset:SIM0' && ok "alerte d'écart ouverte" || ko "alerte d'écart absente"
  # Assez de solutions pour que la hauteur soit convergée (GPS + Galileo : quelques minutes).
  for _ in $(seq 1 36); do api /ppp/bases/SIM0 | json '(d["mean_n"] or 0) >= 30' | grep -q True && break; sleep 5; done
  if api "/ppp/bases/SIM0/adopt?min_n=10" -X POST | json 'd["adopted"]' | grep -q True; then
    D=$(api /bases/SIM0 | python3 -c "
import json,sys; b=json.load(sys.stdin); t=[4511752.746414375,236450.94211373953,4487701.962256513]
print('%.1f' % (1000*((b['ref_x']-t[0])**2+(b['ref_y']-t[1])**2+(b['ref_z']-t[2])**2)**0.5))")
    ok "référence adoptée (source ppp), à $D mm de la vérité"
  else ko "adoption de la référence"; fi
fi

echo "== ajustement réseau"
for _ in $(seq 1 36); do
  api /network | json 'any(x["mountpoint"] == "SIM0" and x["verdict"] == "moved" for x in d["stations"]) or any(x["mountpoint"] == "SIM0" and x["verdict"] == "stable" and abs(x["du"]) < 0.04 for x in d["stations"])' | grep -q True && break; sleep 5
done
api /network > essais/network.json
python3 - essais/network.json <<'EOF' && ok "réseau : $(python3 -c "import json; d=json.load(open('essais/network.json')); print(', '.join('%s %s (E %+.3f N %+.3f U %+.3f)' % (x['mountpoint'], x['verdict'], x['de'], x['dn'], x['du']) for x in d['stations'] if x['mountpoint'].startswith('SIM')))")" || ko "réseau : $(cut -c1-400 essais/network.json)"
import json, sys
st = {x["mountpoint"]: x for x in json.load(open(sys.argv[1]))["stations"]}
for m in ("SIM1", "SIM2"):
    assert st[m]["verdict"] == "stable", st[m]
EOF

echo "== alignement des références sur le réseau, puis ligne de base RTK de SIM1"
# Le PPP adopté peut garder quelques centimètres en hauteur : le réseau le voit (SIM0 « déplacée »)
# et SIM1 se rattache alors en principal à SIM2. On aligne les références sur l'ajustement réseau
# (outil prévu pour cela) : SIM0 redevient stable, la surveillance la rétablit.
R0=$(api /network/adopt -H 'content-type: application/json' -d '{"mountpoints":["SIM0","SIM1","SIM2"]}')
echo "$R0" | json 'd["adopted"] >= 1' | grep -q True && ok "références alignées sur le réseau : $(echo "$R0" | json '", ".join(d["mountpoints"])')" || ko "alignement réseau : $R0"
for _ in $(seq 1 36); do
  api /bases/SIM0 | json 'd["state"] == "active"' | grep -q True && break; sleep 5
done
api /bases/SIM0 | json 'd["state"]' | grep -q active && ok "SIM0 rétablie après alignement" || ko "SIM0 non rétablie : $(api /watch/bases | json '[(w["verdict"], w["summary"][:80], w["last_action"]) for w in d if w["mountpoint"] == "SIM0"]')"
for _ in $(seq 1 24); do
  api /bases/SIM1 | json '(d["rtk"] or {}).get("status") == "fixed" and (d["rtk"].get("n_fixed") or 0) > 30 and abs(d["rtk"]["de"]) < 0.03 and abs(d["rtk"]["dn"]) < 0.03 and abs(d["rtk"]["du"]) < 0.05' | grep -q True && break; sleep 5
done
api /bases/SIM1 > essais/rtk.json
python3 - essais/rtk.json <<'EOF' && ok "RTK SIM1 : $(python3 -c "import json; k=json.load(open('essais/rtk.json'))['rtk']; print('depuis %s à %.1f km, %s, écart E %+.3f N %+.3f U %+.3f m, σ %.1f mm, %d/%d époques fixées' % (k['reference'], k['baseline_km'], k['status'], k['de'], k['dn'], k['du'], 1000*k['sigma_u'], k['n_fixed'], k['n_epochs']))")" || ko "RTK SIM1 : $(python3 -c "import json; print(json.load(open('essais/rtk.json')).get('rtk'))" | cut -c1-400)"
import json, sys
k = json.load(open(sys.argv[1]))["rtk"]
assert k and k["status"] == "fixed" and k["reference"] in ("SIM0", "SIM2"), k
# Références alignées : SIM1 à sa position déclarée, quelle que soit sa référence principale.
assert abs(k["de"]) < 0.03 and abs(k["dn"]) < 0.03 and abs(k["du"]) < 0.05, (k["de"], k["dn"], k["du"])
EOF
note "surveillance : $(api /watch/bases | json '"; ".join("%s %s (%s)" % (w["mountpoint"], w["verdict"], w["summary"][:60]) for w in d)' 2>/dev/null)"
api /bases/SIM0/sky | json 'd["at"] is not None and len(d["sats"]) >= 8' | grep -q True && ok "ciel de SIM0 : $(api /bases/SIM0/sky | json '"%d satellites, suite « %s » à %s s" % (len(d["sats"]), d["suite"]["pattern"], d["suite"]["cadence_s"])')" || ko "ciel de SIM0"
api /host | json 'd["last"] is not None' | grep -q True && ok "serveur : $(api /host | json '"cpu %s %%, %s °C, mémoire %s %%, disque %s %%" % (d["last"]["cpu_pct"], d["last"]["temp_c"], d["last"]["mem_used_pct"], d["last"]["disk_used_pct"])')" || note "serveur : aucun relevé de l'agent hub-host (service host ?)"

echo "== VBS"
if api /vbs | json 'd["enabled"]' | grep -q True; then
  api /vbs | json '"vbsd_feeds=%s decide=%s" % (d["sessions"]["vbsd_feeds"], d["decide_available"])' && ok "VBS actif ($(api /vbs | json 'd["bases"]'))" || ko "état VBS"
else note "VBS désactivé (VBS_ENABLE=0) : non essayé"; fi

echo "== journaux (erreurs des 10 dernières minutes)"
docker compose logs --since 10m 2>/dev/null | grep -E ' (ERROR|WARN) ' | grep -v 'injoignable\|STN' | tail -n 15 || true
