#!/usr/bin/env bash
# Qualification des reprises de l'API des stations contre le vrai hub (le hub C : mh-backoffice et
# mh-hubctl depuis la sortie du Rust, étape 4 ; même point d'arrêt HUB_STATION_FAULT) et PostgreSQL :
# scénarios d’un agent (1/11/2026) — trois arrêts brutaux du serveur (avant validation, après
# validation avant réponse, après réponse), un seul effet logique et un seul événement après
# reprise de la même clé ; huit envois simultanés ; acquittement perdu puis changement de
# génération ; purge ; restauration d'une sauvegarde (nouvelle instance, curseur en avance refusé).
#
#   DATABASE_URL=postgres://hub:…@127.0.0.1/hub_qualif ./scripts/station-crash-qualif.sh
#
# Base vide exigée (elle est remplie puis restaurée). Construit le back-office au besoin. Aucun
# caster ni réseau extérieur : le hub tourne sur la boucle locale, en mode développement.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
: "${DATABASE_URL:?DATABASE_URL requis (base vide)}"
command -v psql >/dev/null && command -v pg_dump >/dev/null || { echo "psql et pg_dump requis"; exit 2; }
W="$(mktemp -d)"
PORT=18190
# Programmes du hub C (HUB_BACKOFFICE, HUB_HUBCTL pour en donner d'autres, par exemple ceux
# construits avec les assainisseurs) ; construits au besoin.
HC="$ROOT/c/rtkc-hub"
BACKOFFICE="${HUB_BACKOFFICE:-$HC/build/mh-backoffice}"
HUBCTL="${HUB_HUBCTL:-$HC/build/mh-hubctl}"
[ -x "$BACKOFFICE" ] && [ -x "$HUBCTL" ] || make -C "$HC" build/mh-backoffice build/mh-hubctl >/dev/null || exit 2
# Données du hub lues au démarrage (migrations et fichiers servis : c/rtkc-hub, ou crates/hub
# tant qu'elles y sont).
MIG="$HC/migrations"; [ -d "$MIG" ] || MIG="$ROOT/crates/hub/migrations"
STA="$HC/static"; [ -d "$STA" ] || STA="$ROOT/crates/hub/static"
export DATABASE_URL HUB_BIND=127.0.0.1:$PORT HUB_AUTH=off CASTER_HOST=127.0.0.1 CASTER_PORT=1 \
  MAPI_USER=x MAPI_PASSWORD=x CASTER_CONFIG_DIR="$W/gen" SOURCETABLE_HEADER="$ROOT/deploy/caster/sourcetable.header" \
  JWT_SECRET=qualif-0123456789abcdef0123456789abcdef MH_LOG=warn MH_MIGRATIONS_DIR="$MIG" MH_STATIC_DIR="$STA" \
  MH_CHARTE_CSS="$ROOT/crates/charte/charte.css" MH_MANUEL_DIR="$ROOT/docs/manuel" HUB_TLS_DIR="$W/tls" \
  HUB_ARCHIVE_DIR="$W/archive" HUB_DECIPEDE_DIR="$W/decipede" HUB_UPDATES_DIR="$W/updates"
mkdir -p "$W/gen" "$W/tls" "$W/archive" "$W/decipede" "$W/updates"
PID=""
FAILS=0
ok() { echo "  ok     $*"; }
ko() { echo "  ÉCHEC  $*"; FAILS=$((FAILS + 1)); }
start() {  # start [étape d'arrêt simulé]
  HUB_STATION_FAULT="${1:-}" "$BACKOFFICE" >> "$W/hub.log" 2>&1 &
  PID=$!
  for _ in $(seq 1 40); do curl -fsS "127.0.0.1:$PORT/health" >/dev/null 2>&1 && return 0; sleep 0.25; done
  echo "le hub ne démarre pas"; tail -5 "$W/hub.log"; exit 1
}
crash() { kill -9 "$PID" 2>/dev/null; wait "$PID" 2>/dev/null; PID=""; }
trap 'crash; rm -rf "$W"' EXIT
q() { psql "$DATABASE_URL" -qtAc "$1"; }
H="http://127.0.0.1:$PORT/api/v1"

echo "== qualification des reprises sur $(hostname) le $(date -Is) — $(cd "$ROOT" && git rev-parse --short HEAD 2>/dev/null)"
start
curl -fsS -X POST "$H/bases" -H 'content-type: application/json' -d '{"mountpoint":"QUAL","lat":45.0,"lon":3.0}' >/dev/null || { echo "création de la base"; exit 1; }
# Une fenêtre QC pour ouvrir la génération de source.
q "UPDATE bases SET origin = 'remote' WHERE mountpoint = 'QUAL'" >/dev/null
q "INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, score)
   VALUES ('QUAL',10,1,1,0,1,'{}','{}','{}',true,false,false,false,90)" >/dev/null
export STATION_TOKEN
STATION_TOKEN=$(curl -fsS -X POST "$H/bases/QUAL/station-tokens" -H 'content-type: application/json' \
  -d '{"scopes":["status:read","telemetry:write","reference:declare","metadata:write","operations:read"],"expires_days":1}' | python3 -c "import sys,json; print(json.load(sys.stdin)['token'])")
INSTANCE0=$(q "SELECT instance_id FROM hub_instance")
GEN=$(q "SELECT source_generation FROM station_state WHERE mountpoint = 'QUAL'")
echo "  —      instance ${INSTANCE0:0:8}…, génération de source $GEN"

# Écriture « déclaration de changement de référence » (un effet + un événement) avec clé donnée.
write() {  # write CLÉ [délai]
  python3 - "$H" "$1" "$GEN" "${2:-20}" <<'EOF'
import json, os, sys, urllib.request, urllib.error
h, key, gen, timeout = sys.argv[1], sys.argv[2], sys.argv[3], float(sys.argv[4])
body = json.dumps({"mountpoint": "QUAL", "effective_at_utc": "2026-11-01T18:00:00.000Z",
                   "reason": "new_survey", "comment": "qualification " + key[:8]}).encode()
r = urllib.request.Request(h + "/station/reference-change", data=body, method="POST", headers={
    "Authorization": "Bearer " + os.environ["STATION_TOKEN"], "Content-Type": "application/json",
    "Idempotency-Key": key, "If-Match": '"%s"' % gen})
try:
    with urllib.request.urlopen(r, timeout=timeout) as x:
        print(x.status, x.headers.get("Idempotent-Replayed", "non"), json.loads(x.read()).get("declaration_id"))
except urllib.error.HTTPError as e:
    print(e.code, "non", json.loads(e.read()).get("code"))
except Exception as e:
    print("coupé", "non", type(e).__name__)
EOF
}
effects() { q "SELECT count(*) FROM station_reference_declarations WHERE comment = 'qualification ${1:0:8}'"; }
events() { q "SELECT count(*) FROM station_events WHERE type = 'reference_change_declared' AND data->>'declaration_id' IN (SELECT id::text FROM station_reference_declarations WHERE comment = 'qualification ${1:0:8}')"; }

# Quota des jetons de station : 30 requêtes par minute (429 quota_exceeded au-delà) ; on laisse
# passer la minute avant chaque groupe de requêtes, pour essayer l'API et non le quota.
quota() { sleep 61; }
echo "== arrêts brutaux du serveur (kill -9)"
for stage in before_commit after_commit after_reply; do
  K=$(python3 -c "import uuid; print(uuid.uuid4())")
  crash
  if [ "$stage" = after_reply ]; then
    start
    R1=$(write "$K")
  else
    start "$stage"
    R1=$(write "$K" 4)          # le serveur s'arrête à l'étape : la réponse ne vient pas
  fi
  crash                         # SIGKILL
  E1=$(effects "$K")
  start
  R2=$(write "$K")              # reprise explicite de la même clé
  R3=$(write "$K")
  E2=$(effects "$K"); V2=$(events "$K")
  echo "  —      $stage : 1re tentative « $R1 », effets avant reprise $E1 ; reprise « $R2 », rejeu « $R3 »"
  case "$stage" in
    before_commit) exp_before=0 ;;
    *) exp_before=1 ;;
  esac
  if [ "$E1" = "$exp_before" ] && [ "$E2" = 1 ] && [ "$V2" = 1 ] && [[ "$R3" == "202 true "* ]]; then
    ok "$stage : $E1 effet avant reprise, 1 effet et 1 événement après, rejeu identique"
  else
    ko "$stage : effets $E1 → $E2, événements $V2, rejeu « $R3 »"
  fi
done
[ "$(q "SELECT instance_id FROM hub_instance")" = "$INSTANCE0" ] && ok "identité du hub conservée après trois arrêts brutaux" || ko "identité du hub changée"

echo "== concurrence, acquittement perdu après changement de génération"
python3 "$ROOT/scripts/station-api-writes.py" check "http://127.0.0.1:$PORT" QUAL "$W/w" > "$W/w.log" 2>&1 \
  && grep "simultanés\|réutilisée\|même clé" "$W/w.log" | sed 's/^  ok     /  ok     /' || { ko "écritures : $(tail -n 2 "$W/w.log")"; }
python3 "$ROOT/scripts/station-api-writes.py" ack "http://127.0.0.1:$PORT" QUAL "$W/w" >/dev/null || ko "écriture avant changement de génération"
q "SELECT station_new_generation('QUAL', 'source', 'qualification')" >/dev/null
GEN=$(q "SELECT source_generation FROM station_state WHERE mountpoint = 'QUAL'")
quota
python3 "$ROOT/scripts/station-api-writes.py" after-gen "http://127.0.0.1:$PORT" QUAL "$W/w" 2>&1 | sed 's/^/  /;s/^    ok/  ok/' | grep -v "^  $" \
  || ko "acquittement perdu après changement de génération"

echo "== consultation sans effet (GET /station/operations)"
digest() { q "SELECT md5(concat_ws('|',
  (SELECT string_agg(concat_ws(',', mountpoint, idem_key, kind, body_sha256, http_status, response::text, source_generation), ';' ORDER BY idem_key) FROM station_idempotency),
  (SELECT string_agg(concat_ws(',', mountpoint, seq, type, data::text), ';' ORDER BY mountpoint, seq) FROM station_events),
  (SELECT string_agg(id::text, ',' ORDER BY id) FROM station_reference_declarations),
  (SELECT count(*)::text FROM telemetry),
  (SELECT string_agg(concat_ws(',', mountpoint, source_generation, reference_generation, event_seq), ';') FROM station_state)))"; }
K1=$(q "SELECT idem_key FROM station_idempotency WHERE mountpoint = 'QUAL' AND response IS NOT NULL LIMIT 1")
D0=$(digest)
quota
CODES=$(for i in $(seq 1 20); do
  case $((i % 4)) in
    0) u="$K1?lookup_id=l$i" ;;
    1) u="$(python3 -c "import uuid; print(uuid.uuid4())")" ;;
    2) u="$K1?body_sha256=$(printf '0%.0s' $(seq 1 64))" ;;
    3) u="$K1?kind=metadata" ;;
  esac
  curl -s -o /dev/null -w '%{http_code} ' "$H/station/operations/$u" -H "authorization: Bearer $STATION_TOKEN"
done)
D1=$(digest)
[ "$D0" = "$D1" ] && ok "20 consultations (connue, inconnue, autre corps, autre type : $(echo $CODES | tr ' ' '\n' | sort | uniq -c | tr -s ' ' | tr '\n' ',' | sed 's/,$//')) : empreinte SQL inchangée" \
  || ko "la consultation a modifié la base ($D0 → $D1)"

quota
# Opération enregistrée avant la migration 0019 (génération inconnue) : jamais un ACK lié.
LK=$(python3 -c "import uuid; print(uuid.uuid4())")
q "INSERT INTO station_idempotency (mountpoint, idem_key, kind, body_sha256, http_status, response)
   VALUES ('QUAL', '$LK', 'telemetry', repeat('a', 64), 202, '{\"accepted\": true}')" >/dev/null
ST_U=$(curl -s "$H/station/operations/$LK" -H "authorization: Bearer $STATION_TOKEN" | python3 -c "import sys,json; print(json.load(sys.stdin).get('state'))")
C_U=$(curl -s -o /dev/null -w '%{http_code}' "$H/station/operations/$LK?source_generation=1" -H "authorization: Bearer $STATION_TOKEN")
[ "$ST_U" = committed_unbound ] && [ "$C_U" = 409 ] && ok "opération sans génération (avant 0019) : state committed_unbound, liaison à une génération refusée (409)" \
  || ko "opération sans génération : state $ST_U, liaison HTTP $C_U"

echo "== purge"
q "INSERT INTO station_idempotency (mountpoint, idem_key, kind, body_sha256, http_status, response, created_at)
   VALUES ('QUAL', gen_random_uuid(), 'telemetry', 'x', 202, '{}', now() - interval '8 days'),
          ('QUAL', gen_random_uuid(), 'telemetry', 'y', 202, '{}', now() - interval '2 days')" >/dev/null
OLDEST_BEFORE=$(q "SELECT min(seq) FROM station_events WHERE mountpoint = 'QUAL'")
q "UPDATE station_events SET at = now() - interval '40 days' WHERE mountpoint = 'QUAL' AND seq = $OLDEST_BEFORE" >/dev/null
"$HUBCTL" purge >/dev/null 2>&1 || ko "hubctl purge"
N8=$(q "SELECT count(*) FROM station_idempotency WHERE body_sha256 = 'x'"); N2=$(q "SELECT count(*) FROM station_idempotency WHERE body_sha256 = 'y'")
[ "$N8" = 0 ] && [ "$N2" = 1 ] && ok "clés d'idempotence : 8 jours purgées, 2 jours conservées (24 h garanties)" || ko "purge des clés : $N8 / $N2"
CODE=$(curl -s -o "$W/e.json" -w '%{http_code}' "$H/station/events?after=$((OLDEST_BEFORE - 1))&wait_s=0" -H "authorization: Bearer $STATION_TOKEN")
[ "$CODE" = 410 ] && grep -q events_expired "$W/e.json" && ok "curseur antérieur à la purge : 410 events_expired (pas de saut silencieux)" || ko "curseur purgé : HTTP $CODE $(head -c 200 "$W/e.json")"

echo "== restauration d'une sauvegarde"
pg_dump "$DATABASE_URL" --no-owner --clean --if-exists > "$W/dump.sql" || ko "pg_dump"
LAST_DUMP=$(q "SELECT event_seq FROM station_state WHERE mountpoint = 'QUAL'")
for i in 1 2 3; do write "$(python3 -c "import uuid; print(uuid.uuid4())")" >/dev/null; done
LAST_NOW=$(q "SELECT event_seq FROM station_state WHERE mountpoint = 'QUAL'")
crash
# Restauration en place (la sauvegarde supprime puis recrée chaque objet : pas besoin de CREATEDB).
psql "$DATABASE_URL" -q -v ON_ERROR_STOP=1 -f "$W/dump.sql" > "$W/restore.log" 2>&1 || ko "restauration : $(tail -n 2 "$W/restore.log")"
# Même étape que deploy/restore.sh.
q "DO \$\$ BEGIN IF to_regclass('hub_instance') IS NOT NULL THEN UPDATE hub_instance SET instance_id = gen_random_uuid(), created_at = now(); END IF; END \$\$;" >/dev/null
start
INSTANCE1=$(curl -fsS "$H/meta" | python3 -c "import sys,json; print(json.load(sys.stdin)['hub_instance_id'])")
[ "$INSTANCE1" != "$INSTANCE0" ] && ok "base restaurée : nouvelle instance (${INSTANCE1:0:8}… ≠ ${INSTANCE0:0:8}…)" || ko "instance inchangée après restauration"
CODE=$(curl -s -o "$W/e2.json" -w '%{http_code}' "$H/station/events?after=$LAST_NOW&wait_s=0" -H "authorization: Bearer $STATION_TOKEN")
[ "$CODE" = 409 ] && grep -q cursor_ahead "$W/e2.json" && ok "curseur de la station ($LAST_NOW) au-delà de la sauvegarde ($LAST_DUMP) : 409 cursor_ahead" \
  || ko "curseur après restauration : HTTP $CODE $(head -c 200 "$W/e2.json")"

echo "== bilan : $([ "$FAILS" = 0 ] && echo "tous les scénarios passent" || echo "$FAILS échec(s)")"
exit $FAILS
