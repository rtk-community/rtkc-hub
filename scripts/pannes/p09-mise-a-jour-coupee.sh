#!/usr/bin/env bash
# P9 : la mise à jour d'une Station est coupée au milieu.
#   VARIANTE=a (défaut) : le lien vers le hub casse pendant le téléchargement, à chaque essai
#                         (la Station reprend là où elle en était : chaque reprise est coupée à
#                         son tour), pendant DUREE secondes (défaut 120) ; puis le lien redevient bon.
#   VARIANTE=b : la Station est tuée net (kill -9, comme une coupure de courant) au milieu du
#                téléchargement, puis relancée 10 s plus tard (rôle de systemd).
# C'est le vrai programme de Station (rtkc-station-master) qui tourne, avec le vrai lanceur
# A/B (deploy/station/station-launcher.sh), sur la machine d'essai, relié au hub par un mandataire
# lent que l'on peut couper (scripts/pannes/mandataire.py). La « nouvelle version » 9.9.9 est le
# même programme, publié et signé par le hub d'essai.
#   STATION_BIN=<chemin du programme construit> (cargo build --release -p rtkc-station
#   --bin rtkc-station-master). Absent : le scénario dit « non joué » et sort avec le code 2.
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
VARIANTE=${VARIANTE:-a}; DUREE=${DUREE:-120}
PORT_M=${PORT_M:-18444}; PORT_S=${PORT_S:-18098}; PORT_O=${PORT_O:-15098}
case "$VARIANTE" in a|b) ;; *) echo "VARIANTE=a ou b" >&2; exit 2 ;; esac
BIN=${STATION_BIN:-}
for c in "$ROOT/target/release/rtkc-station-master" "$ROOT/target/debug/rtkc-station-master"; do
  [ -n "$BIN" ] || { [ -x "$c" ] && BIN=$c; } || true
done
[ -n "$BIN" ] && [ -x "$BIN" ] || { echo "P9 non joué : programme de Station absent (STATION_BIN=…)" >&2; exit 2; }
ENV_SUPPL=(HUB_UPDATES_VPN=off)   # garde « VPN obligatoire » des mises à jour levée : essai sur la boucle locale
monter

ST="$W/station"; mkdir -p "$ST"; chmod 700 "$ST"
plan() { api "/updates/rollouts/$PLAN" | json "$1"; }
etat() { plan 'd["stations"][0]["state"] + " (plan " + d["state"] + ", " + str(d["failures"]) + " échec(s), raison : " + str(d["stations"][0].get("reason")) + ")"'; }
courant() { readlink "$ST/bin/current" 2>/dev/null || echo "version installée (aucune mise à jour appliquée)"; }
# Octets reçus en 3 s sur la sortie locale de la Station : dit si elle sert toujours son flux.
sert() {
  python3 - "$PORT_O" <<'PY'
import socket, sys, time
n, fin = 0, time.time() + 3
try:
    s = socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=3); s.settimeout(0.5)
    while time.time() < fin:
        try:
            d = s.recv(65536)
            if not d: break
            n += len(d)
        except socket.timeout:
            pass
except OSError:
    pass
print(n)
PY
}
nouveau_plan() {  # plan de mise à jour vers 9.9.9 pour EX01, à faire tout de suite ; rend son numéro
  api /updates/rollouts -H 'content-type: application/json' -d "{\"release_id\":$VERSION,\"name\":\"banc de pannes\",\"select\":{\"mountpoints\":[\"EX01\"]},\"batches\":[{\"at_utc\":\"$(date -u +%Y-%m-%dT%H:%M:%SZ)\",\"share\":1.0}],\"window_min\":30,\"jitter_min\":0}" | json 'd["id"]'
}
confirmee() { [ "$(plan 'd["stations"][0]["state"]')" = confirmed ]; }
lancer_boucle() {  # la Station sous son lanceur, relancée comme le ferait systemd
  # shellcheck disable=SC2016
  env STATION_BASE_DIR="$ST" STATION_UPDATE_MAX_AGE_S=120 P9_LANCEUR="$M/deploy/station/station-launcher.sh" P9_BIN="$BIN" P9_ST="$ST" \
    setsid bash -c 'while true; do "$P9_LANCEUR" "$P9_BIN" --config "$P9_ST/station.toml" >> "$P9_ST/station.log" 2>&1; echo "sortie $? à $(date +%s)" >> "$P9_ST/sorties.log"; sleep 1; done' &
  BOUCLE=$!; GROUPES_SUPPL+=("$BOUCLE"); disown "$BOUCLE"   # disown : pas de message du shell quand on la tue
}

api /bases/EX01/station-tokens -H 'content-type: application/json' -d '{"scopes":["status:read","telemetry:write"],"expires_days":1}' \
  | json 'd["token"]' > "$ST/jeton"; chmod 600 "$ST/jeton"
cp "$SEC/ca-epinglee.pem" "$ST/hub-ca.pem"
CLE=$(curl -fsS "http://127.0.0.1:$PORT_H/api/v1/meta" | json 'd["update_signing_key"]')
strip -o "$ST/v999" "$BIN" 2>/dev/null || cp "$BIN" "$ST/v999"
TAILLE=$(stat -c %s "$ST/v999")
VERSION=$(api /updates/releases/upload -X POST -H "X-Version: 9.9.9" -H "X-Edition: master" -H "X-Arch: $(uname -m)-gnu" \
  -H "X-Notes: banc de pannes" --data-binary "@$ST/v999" | json 'd["id"]')
# Lien lent : le téléchargement entier dure environ 20 s. Tant que le fichier « couper » existe,
# chaque connexion est coupée après un huitième du programme.
setsid python3 "$PANNES/mandataire.py" --ecoute "127.0.0.1:$PORT_M" --vers "127.0.0.1:$PORT_T" --debit $((TAILLE / 20)) \
  --seuil $((TAILLE / 8)) --coupe "$ST/couper" --journal "$ST/lien.tsv" --temoin "$ST/en-cours" 2> "$ST/mandataire.err" &
GROUPES_SUPPL+=("$!")
cat > "$ST/station.toml" <<TOML
[station]
name = "Banc de pannes"
[api]
listen = "127.0.0.1:$PORT_S"
[hub]
url = "https://127.0.0.1:$PORT_M"
ca_file = "hub-ca.pem"
token_file = "jeton"
telemetry = true
update_min_uptime_s = 5
update_signing_key = "$CLE"
[[pipeline]]
id = "base"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = $PORT_C
mountpoint = "EX02"
[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:$PORT_O"
TOML
lancer_boucle
for _ in $(seq 1 60); do [ "$(sert)" -gt 0 ] && break; sleep 1; done
AVANT=$(sert)
[ "$AVANT" -gt 0 ] || { tail -n 20 "$ST/station.log" >&2; echo "la Station réelle ne sert pas son flux : scénario abandonné" >&2; exit 2; }
ok "vraie Station lancée (programme de $TAILLE octets), elle sert son flux : $AVANT octets en 3 s"
chauffe 30

# La Station apprend le plan à son prochain passage au hub : la panne commence quand son
# téléchargement est en cours (signal du mandataire), pas quand le plan est créé.
[ "$VARIANTE" = b ] || touch "$ST/couper"
c0=$(date +%s)
PLAN=$(nouveau_plan)
for _ in $(seq 1 1200); do [ -e "$ST/en-cours" ] && break; sleep 0.5; done
[ -e "$ST/en-cours" ] || { tail -n 5 "$ST/station.log" >&2; echo "aucun téléchargement commencé en 600 s : scénario abandonné" >&2; exit 2; }
note "la Station a commencé à télécharger $(( $(date +%s) - c0 )) s après la création du plan"
if [ "$VARIANTE" = a ]; then
  debut_panne "le lien casse pendant le téléchargement de la mise à jour, à chaque essai, $DUREE s"
  sleep "$DUREE"
else
  debut_panne "la Station est tuée net (kill -9) pendant le téléchargement de la mise à jour, relancée 10 s après"
  kill -9 -- "-$BOUCLE" 2>/dev/null || true
  sleep 10
fi
SERT_PENDANT=$(sert); ETAT_PENDANT=$(etat); COURANT_PENDANT=$(courant)
COUPES=$(grep -c coupee "$ST/lien.tsv" 2>/dev/null || true)
rm -f "$ST/couper"
[ "$VARIANTE" = a ] || lancer_boucle
fin_panne
# Reprise sans geste : au plus 300 s (un état « failed » est définitif : on n'attend pas plus).
for _ in $(seq 1 100); do
  e=$(plan 'd["stations"][0]["state"]'); { [ "$e" = confirmed ] || [ "$e" = failed ]; } && break; sleep 3
done
REPRISE=$(( $(date +%s) - ${T1%.*} )); ETAT_APRES=$(etat)
attendre_retour 30
note "pendant la panne : $COUPES téléchargement(s) coupé(s) ; état vu par le hub : $ETAT_PENDANT"
note "après : $ETAT_APRES ; version en service sur la Station : $(courant)"
if [ "$VARIANTE" = a ]; then
  attendu "la Station garde sa version d'avant pendant la panne : $COURANT_PENDANT" [ "$COURANT_PENDANT" != 9.9.9 ]
  attendu "elle continue de servir son flux pendant la panne : $SERT_PENDANT octets en 3 s (avant : $AVANT)" [ "$SERT_PENDANT" -gt 0 ]
  attendu "le hub montre que la mise à jour n'est pas faite : $ETAT_PENDANT" sh -c "! echo '$ETAT_PENDANT' | grep -qE '^(confirmed|applied)'"
else
  attendu "après la coupure de courant, la Station relancée n'est pas sur une version à moitié écrite : $(courant)" \
    sh -c "[ ! -L '$ST/bin/current' ] || cmp -s '$ST/bin/current/rtkc-station' '$ST/v999'"
fi
if confirmee; then
  attendu "la mise à jour reprend seule et aboutit : confirmée $REPRISE s après la fin de la panne" true
  attendu "la version en service est la nouvelle, entière : $(courant)" cmp -s "$ST/bin/current/rtkc-station" "$ST/v999"
else
  note "la mise à jour ne reprend pas seule : $ETAT_APRES"
  note "alertes ouvertes par cet échec : $(alertes | tr '\n' ';')"
  # Reste-t-elle rejouable ? Premier geste : reprendre le plan. Second geste : un nouveau plan.
  if api "/updates/rollouts/$PLAN/resume" -X POST >/dev/null 2>&1; then geste="reprendre le plan"
  else geste="créer un nouveau plan (« reprendre le plan » est refusé : le plan est terminé)"; PLAN=$(nouveau_plan); fi
  g0=$(date +%s)
  for _ in $(seq 1 160); do confirmee && break; [ "$(plan 'd["stations"][0]["state"]')" = failed ] && break; sleep 3; done
  attendu "elle reste rejouable — geste de l'administrateur : $geste ; ensuite : $(etat), $(( $(date +%s) - g0 )) s après ce geste" confirmee
  attendu "la version en service est alors la nouvelle, entière : $(courant)" cmp -s "$ST/bin/current/rtkc-station" "$ST/v999"
fi
attendu "aucune Station bloquée : elle sert son flux à la fin ($(sert) octets en 3 s)" [ "$(sert)" -gt 0 ]
attendu "le hub et les rovers ne sont pas touchés (rover ≤ 3 s, /health) : $(m rover1_coupure_max_s) s, $(m health_coupure_max_s) s" \
  sh -c "[ '$(m rover1_coupure_max_s)' -le 3 ] && [ '$(m health_coupure_max_s)' -le 3 ]"
note "sorties du programme de Station : $(cut -d' ' -f2 "$ST/sorties.log" 2>/dev/null | sort | uniq -c | tr -s ' \n' ' ' || true)"
[ -z "${GARDER:-}" ] || cp -r "$ST" "$R/station-gardee" 2>/dev/null || true
controle_donnees
conclure "P9$VARIANTE" "mise à jour d'une Station coupée au milieu (variante $VARIANTE)"
