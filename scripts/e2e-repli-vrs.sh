#!/usr/bin/env bash
# Repli de la VRS vers la base la plus proche, prouvé de bout en bout (P2 de l'étude
# docs/etudes/comparatif-spider-pivot.md). Rapport : docs/vrs/essai-repli.md.
#
# Long (environ 8 minutes) : lancé à la demande et à l'intégration, pas à chaque poussée.
#
#   scripts/e2e-repli-vrs.sh              seul (E2E_KEEP=1 garde le dossier de travail)
#   E2E_REPLI_PAS=1 scripts/e2e-repli-vrs.sh   le même réseau à 1 Hz, en court (3 minutes) :
#                                         première VRS, accroc d'une époque (le rover reste),
#                                         base coupée 30 s (repli après 3 s sans époque valide)
#   E2E_REPLI=1 scripts/e2e.sh            à la fin de l'essai de bout en bout (les deux)
#
# Ce qui tourne, sur la boucle locale (rien ne sort de la machine, rien n'est téléchargé) :
# - un réseau simulé écrit en fichiers par `gnss-sim network` : quatre bases V1 à V4 et une
#   station témoin W, sous la même atmosphère, les mêmes fichiers à chaque lancement ;
# - `gnss-vrs repetition rejeu --simule` les publie au vrai caster (caster C23 de caster/, ou l'ancien caster
#   par E2E_CASTER) comme des bases en direct, en accéléré (60 fois : une époque de 30 s toutes les 0,5 s) ;
# - le vrai service VRS (`gnss-vrs repetition reseau`), à la même horloge ;
# - un rover qui s'abonne UNE fois au mountpoint VRS et note chaque seconde qui le sert
#   (`scripts/rover-repli-check.py`) ; un second, sur NEAR, tout près de V3. Les deux avancent
#   (1,2 et 2 m/s) : le caster ne recalcule la base d'un rover immobile, et ne redemande pour
#   lui la VRS, que toutes les deux minutes (le patch 0016, PR #244, lève ce délai).
#
# Trois refus de la VRS, chacun suivi du retour, sur la même connexion du rover :
#   1. base mise de côté : l'antenne de V3 monte de 20 cm puis redescend. V3 a trois voisines :
#      elles voient le saut (règle BASE) ;
#   2. zone retirée par la station témoin : la position déclarée du témoin W devient fausse de
#      15 cm (`--declarer`, son antenne ne bouge pas) ; il se voit à 15 cm de sa position,
#      comme si la station virtuelle était fausse, et retire sa zone (règle TEMOIN) ; puis
#      la position déclarée redevient juste ;
#   3. service arrêté, puis relancé ;
#   4. accroc à 30 s : V1, la plus proche du rover, se tait une époque ; le service refuse
#      l'époque du rover déjà servi : 30 s sans époque valide, plus que les 3 s tolérées
#      (`--refus-avant-renvoi-s`), il ferme son flux et le caster replie le rover en quelques
#      secondes (avant le 19/11 : 60 s sans corrections, le temps que le caster renonce à un flux
#      muet). Puis V1 revient, et la VRS.
# Et pendant le 1 : V3, mise de côté, n'est plus servie comme base la plus proche, même au
# rover qu'elle servait déjà. Le service publie la liste (`--bases-ecartees`) ; le hub marque
# ces bases « no-near » dans la table du caster (`castercfg::mark_set_aside`, essai
# `base_mise_de_cote_par_le_vrs_marquee_no_near`) ; le caster quitte une base marquée (patch
# 0017). Ici, sans back-office, quelques lignes de ce script tiennent le rôle du hub.
#
# Prérequis : dépendances du caster C23 (construit ici depuis la copie épinglée caster/ par
# scripts/caster-c23.sh, ou donné par E2E_CASTER), simulateur du hub C
# (c/rtkc-hub/build/mh-gnss-sim, `make -C c/rtkc-hub build/mh-gnss-sim`, ou E2E_SIM :
# un autre gnss-sim), gnss-vrs (target/debug, ou E2E_BIN), python3.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
B="${E2E_BIN:-$ROOT/target/debug}"
SIM="${E2E_SIM:-$ROOT/c/rtkc-hub/build/mh-gnss-sim}"
CASTER="${E2E_CASTER:-$("$ROOT/scripts/caster-c23.sh")}"
W="$(mktemp -d)"
PC=12401; PV=12402
# Vitesse du rejeu, et le plan de l'essai en secondes d'horloge du PC depuis le départ. Le caster
# ne redemande la VRS qu'une minute après un refus : chaque étape lui laisse ce temps.
V=${E2E_REPLI_VITESSE:-60}
# Cadence des données (s) : 30 (essai complet) ou 1 (essai court des refus à 1 Hz).
PAS=${E2E_REPLI_PAS:-30}
S_BASE_MONTE=${E2E_REPLI_S_BASE:-100}; S_BASE_DESCEND=$(( S_BASE_MONTE + 12 ))
S_TEMOIN_MONTE=$(( S_BASE_MONTE + 100 )); S_TEMOIN_DESCEND=$(( S_TEMOIN_MONTE + 40 ))
S_COUPE=$(( S_TEMOIN_MONTE + 175 ))
S_FIN=$(( S_COUPE + 120 ))
# Accrocs et coupures de V1 (secondes des données depuis le début) : à 30 s, V1 reste connectée
# mais n'envoie pas une époque (`--silences`).
COUPURES=(--silences "V1:$(( S_COUPE * V )):30"); FIX_MAX=$(( S_BASE_MONTE - 15 ))
ATTENTE=()
if [ "$PAS" = 1 ]; then
  # 1 Hz : accroc d'une époque (1 s, V1 connectée mais muette), puis V1 coupée 30 s.
  S_ACCROC=$(( S_BASE_MONTE + 30 )); S_COUPE=$(( S_ACCROC + 20 )); S_FIN=$(( S_COUPE + 100 ))
  COUPURES=(--silences "V1:$(( S_ACCROC * V )):1" --coupures "V1:$(( S_COUPE * V )):30"); FIX_MAX=$(( S_ACCROC - 15 ))
  # Le service attend une base en retard 2 s de données par défaut : 33 ms du PC à 60 fois la
  # vitesse, moins que les à-coups d'un PC chargé ; à 1 Hz, une base en retard ferait refuser des
  # époques sans accroc. On lui laisse 60 s de données, une seconde du PC.
  ATTENTE=(--attente-s 60)
fi
PIDS=()
cleanup() {
  local rc=$?
  for p in "${PIDS[@]:-}"; do kill "$p" 2>/dev/null || true; done
  if [ "$rc" = 0 ] && [ -z "${E2E_KEEP:-}" ]; then sleep 1; rm -rf "$W"; fi
}
trap cleanup EXIT
fail() {
  echo "ÉCHEC (repli VRS) : $*" >&2
  echo "--- journaux dans $W" >&2
  tail -n 15 "$W"/vrs.log "$W"/rejeu.log "$W"/rover.log "$W"/caster.log >&2 2>/dev/null || true
  tail -n 5 "$W"/rover.csv >&2 2>/dev/null || true
  exit 1
}
ok() { echo "  ok  $*"; }
for f in "$CASTER" "$SIM" "$B/gnss-vrs"; do [ -x "$f" ] || fail "$f absent"; done

# Réseau serré, en losange (liaisons de 8 km) : V1 au sud et V3 au nord, reliées entre elles, ont
# trois voisines (V2 à l'est et V4 à l'ouest n'en ont que deux). Le rover est dans la zone
# V1–V3–V4, à 2,7 km de V1 (sa base la plus proche) ; le témoin W dans la même zone, à 2,3 km
# de V4. Le rover « NEAR » est à 0,9 km de V3 ; sans V3, sa base la plus proche est V2 (7,6 km).
declare -A POS=( [V1]="46.0,4.05,300" [V2]="46.035,4.14,250" [V3]="46.07,4.05,400" [V4]="46.035,3.96,350" [W]="46.035,3.99,320" )
ROVER="46.02,4.03,280"
ROVER_NEAR="46.075,4.06,300"

echo "== repli VRS → base la plus proche : réseau simulé à $PAS s rejoué $V fois plus vite, caster, service VRS, rover"
# Le réseau : S_FIN secondes du PC à la vitesse V, plus une marge, époques de PAS secondes.
"$SIM" network "$W/reseau" $(( (S_FIN + 60) * V )) "$PAS" 7 lat=46.035 lon=4.05 h=300 \
  "base=V1@${POS[V1]}" "base=V2@${POS[V2]}" "base=V3@${POS[V3]}" "base=V4@${POS[V4]}" "base=W@${POS[W]}" \
  ${E2E_REPLI_SIM:-} > "$W/reseau.log" 2>&1 || fail "gnss-sim network : $(tail -n 3 "$W/reseau.log")"
# Début des fichiers (première époque du premier fichier, en heure GPS) : heure Unix, et heure
# du jour GPS, dans laquelle le rejeu compte sa fenêtre.
read -r DEBUT_UNIX DEBUT_H < <(python3 -I - "$W/reseau/V1.obs" <<'EOF'
import calendar, sys
for ligne in open(sys.argv[1]):
    if ligne.startswith(">"):
        p = ligne.split()
        a, mo, j, h, mi = (int(x) for x in p[1:6])
        s = float(p[6])
        print(calendar.timegm((a, mo, j, h, mi, 0)) + int(s) - 18, "%.6f" % ((h * 3600 + mi * 60 + s) / 3600))
        break
EOF
)
[ -n "${DEBUT_UNIX:-}" ] || fail "début du réseau simulé illisible"

# Caster : ses fichiers écrits ici (pas de back-office), fenêtre VBS large (1 à 50 km).
: > "$W/source.auth"; echo "# vide" > "$W/host.auth"; printf '127.0.0.1 -1\n' > "$W/blocklist"
MDP=""
{
  echo "STR;NEAR;NEAR;RTCM 3.3;1005(10),1077(1),1097(1);2;GPS+GAL;RTKC-HUB;FRA;46.000;4.000;1;0;RTK Community-NEAR;none;B;N;;"
  echo "STR;VRS;VRS;RTCM 3.3;1005(10),1077(1),1097(1);2;GPS+GAL;RTKC-HUB;FRA;46.000;4.000;1;0;RTK Community-VBS;none;B;N;;"
  for m in V1 V2 V3 V4 W; do
    IFS=, read -r la lo _ <<< "${POS[$m]}"
    echo "$m:$m:mdp-$m" >> "$W/source.auth"
    MDP="$MDP${MDP:+,}$m=mdp-$m"
    # Le témoin ne sert jamais de base la plus proche (patch 0006 du caster).
    marque=""; [ "$m" = W ] && marque="no-near"
    echo "STR;$m;$m;RTCM 3.3;1005(10),1077(1),1097(1);2;GPS+GAL;RTKC-HUB;FRA;$la;$lo;0;0;RtkcHub;none;B;N;;$marque"
  done
} > "$W/sourcetable.base"
cp "$W/sourcetable.base" "$W/sourcetable.dat"
cat > "$W/caster.yaml" <<EOF
listen:
  - port: $PC
    ip: 127.0.0.1
    no_adm: true
host_auth_file: $W/host.auth
blocklist_file: $W/blocklist
source_auth_file: $W/source.auth
sourcetable_file: $W/sourcetable.dat
log: $W/caster.log
access_log: $W/access.log
log_level: INFO
admin_user: admin
vbs:
  - host: 127.0.0.1
    port: $PV
    vbs_min_km: 1
    vbs_max_km: 50
    hysteresis_m: 500
    vbs_mountpoint: VRS
EOF
# ANTEX vide : l'antenne simulée n'a pas de calibration (le service le dit et s'en passe).
printf '     1.4            M                                       ANTEX VERSION / SYST\nA                                                           PCV TYPE / REFANT\n                                                            END OF HEADER\n' > "$W/vide.atx"

"$CASTER" -c "$W/caster.yaml" > "$W/caster.out" 2>&1 & PID_CASTER=$!; PIDS+=("$PID_CASTER")
sleep 1
DEPART=$(( $(date +%s) + 3 ))
HORLOGE=(--decalage $(( DEPART - DEBUT_UNIX )) --vitesse "$V" --depart-mur "$DEPART")
# depuis : secondes du PC écoulées depuis le départ.
depuis() { echo $(( $(date +%s) - DEPART )); }

# Les déplacements d'antenne, en secondes des données depuis le début (essai complet).
ESSAIS=(--deplacer "V3:$(( S_BASE_MONTE * V )):0.20,V3:$(( S_BASE_DESCEND * V )):-0.20"
  --declarer "W:$(( S_TEMOIN_MONTE * V )):0.15,W:$(( S_TEMOIN_DESCEND * V )):-0.15")
[ "$PAS" = 1 ] && ESSAIS=()
"$B/gnss-vrs" repetition rejeu --simule "$W/reseau" --caster 127.0.0.1:$PC --mdp "$MDP" \
  --debut-h "$DEBUT_H" --heures $(( (S_FIN + 60) * V / 3600 + 1 )) "${HORLOGE[@]}" \
  "${ESSAIS[@]}" "${COUPURES[@]}" > "$W/rejeu.log" 2>&1 & PIDS+=($!)
# service : (re)lance le service VRS. Durées de la surveillance raccourcies (en secondes des
# données) : retour du témoin jugé sur 5 minutes, calme d'une base sur 10, au lieu de 30.
# E2E_SERVICE_BIN : un autre gnss-vrs pour le service seulement (comparer avant / après).
SERVICE_BIN="${E2E_SERVICE_BIN:-$B/gnss-vrs}"
service() {
  "$SERVICE_BIN" repetition reseau --caster 127.0.0.1:$PC --bases V1,V2,V3,V4 --atx "$W/vide.atx" \
    --ecoute 127.0.0.1:$PV --sonde "$ROVER" --journal "$W/reseau-$1.csv" "${HORLOGE[@]}" "${ATTENTE[@]}" \
    --temoin W --temoin-retour-s 300 --journal-temoin "$W/temoin.csv" --alertes "$W/alertes.csv" \
    --bases-calme-s 600 --bases-ecartees "$W/bases-ecartees.txt" >> "$W/vrs.log" 2>&1 &
  PID_VRS=$!
  PIDS+=("$PID_VRS")
}
service 1

# Le rôle du hub, sans back-office : relire chaque seconde la liste publiée par le service,
# marquer « no-near » les bases mises de côté dans la table du caster, et le faire recharger.
# (Le hub le fait à chaque tour de son poller, toutes les minutes.)
(
  avant=""
  while sleep 1; do
    liste=$(grep -v '^#' "$W/bases-ecartees.txt" 2>/dev/null | tr '\n' ' ' || true)
    [ "$liste" = "$avant" ] && continue
    avant=$liste
    awk -F';' -v OFS=';' -v liste=" $liste" '
      $1 == "STR" && index(liste, " " $2 " ") { $19 = "no-near" } { print }' \
      "$W/sourcetable.base" > "$W/sourcetable.tmp" && mv "$W/sourcetable.tmp" "$W/sourcetable.dat"
    kill -HUP "$PID_CASTER" 2>/dev/null || true
    echo "$(date +%s) no-near : ${liste:-aucune}" >> "$W/hub.log"
  done
) & PIDS+=($!)

# Le rover ne s'abonne qu'une fois le réseau fixé (le journal du service dit « SERT » à sa
# position) : refusé plus tôt, il attendrait la minute que le caster laisse avant de redemander.
while [ "$(tail -n 1 "$W/reseau-1.csv" 2>/dev/null | cut -d, -f12)" != SERT ]; do
  kill -0 "$PID_VRS" 2>/dev/null || fail "le service VRS s'est arrêté"
  [ "$(depuis)" -lt "$FIX_MAX" ] || fail "réseau pas fixé à $FIX_MAX s ($(tail -n 1 "$W/reseau-1.csv" | cut -d, -f12-14))"
  sleep 1
done
ok "à $(depuis) s : réseau fixé, le service peut servir la position du rover"
IFS=, read -r rla rlo rh <<< "$ROVER"
python3 -I "$ROOT/scripts/rover-repli-check.py" 127.0.0.1 $PC VRS "$rla" "$rlo" "$rh" "$W/rover.csv" "$W/rover.etat" \
  V1="${POS[V1]}" V2="${POS[V2]}" V3="${POS[V3]}" V4="${POS[V4]}" nord=1.2 > "$W/rover.log" 2>&1 &
PID_ROVER=$!; PIDS+=("$PID_ROVER")
IFS=, read -r nla nlo nh <<< "$ROVER_NEAR"
python3 -I "$ROOT/scripts/rover-repli-check.py" 127.0.0.1 $PC NEAR "$nla" "$nlo" "$nh" "$W/near.csv" "$W/near.etat" \
  V1="${POS[V1]}" V2="${POS[V2]}" V3="${POS[V3]}" V4="${POS[V4]}" nord=2 > "$W/near.log" 2>&1 &
PIDS+=($!)

# source_de ETAT : qui sert ce rover en ce moment (VRS, V1…), d'après sa dernière ligne.
source_de() { cut -d, -f3 "$1" 2>/dev/null || true; }
# attendre ETAT SOURCE JUSQU_A QUOI : jusqu'à ce que le rover soit servi par SOURCE, au plus tard
# JUSQU_A secondes après le départ ; rend la seconde (depuis le départ) où c'est arrivé.
attendre() {
  local etat=$1 voulu=$2 limite=$3 quoi=$4
  while [ "$(source_de "$etat")" != "$voulu" ]; do
    kill -0 "$PID_ROVER" 2>/dev/null || fail "$quoi : le rover a perdu sa connexion ($(tail -n 1 "$W/rover.log"))"
    [ "$(depuis)" -lt "$limite" ] || fail "$quoi : pas servi par $voulu à $limite s (servi par $(source_de "$etat"))"
    sleep 1
  done
  depuis
}
# jusqua S : dort jusqu'à S secondes après le départ.
jusqua() { local r=$(( $1 - $(depuis) )); [ "$r" -le 0 ] || sleep "$r"; }
R="$W/rover.etat"

# repli_apres DEBUT QUOI : attend que le rover soit servi par une base (pas la VRS), au plus 120 s
# après DEBUT ; écrit la mesure et rend la base et le délai.
repli_apres() {
  local debut=$1 quoi=$2 src
  while :; do
    src=$(source_de "$R")
    [ "$src" != VRS ] && [ "$src" != "-" ] && [ "$src" != "?" ] && break
    kill -0 "$PID_ROVER" 2>/dev/null || fail "$quoi : le rover a perdu sa connexion"
    [ "$(depuis)" -lt $(( debut + 120 )) ] || fail "$quoi : rover toujours sur la VRS 120 s après"
    sleep 1
  done
  echo "$src $(( $(depuis) - debut ))"
}

if [ "$PAS" = 1 ]; then
  t=$(attendre "$R" VRS $(( S_ACCROC - 5 )) "première station virtuelle (1 Hz)")
  ok "à $t s : rover servi par la VRS (données à 1 Hz)"
  # Accroc : V1 se tait une époque ; le service perd une ou deux secondes, moins de 3 s.
  jusqua "$S_ACCROC"
  while [ "$(depuis)" -lt $(( S_ACCROC + 12 )) ]; do
    src=$(source_de "$R")
    [ "$src" = VRS ] || fail "accroc à 1 Hz : rover renvoyé sur $src (moins de 3 s sans époque valide)"
    sleep 1
  done
  refusees=$(awk -F, 'NR > 1 && $11 > 0' "$W/reseau-1.csv" | wc -l)
  [ "$refusees" -ge 1 ] || fail "accroc à 1 Hz : aucune époque refusée au service (l'essai n'a rien essayé)"
  grep -q "sans époque valide" "$W/vrs.log" && fail "accroc à 1 Hz : flux fermé"
  ok "à $(depuis) s : accroc de V1 à 1 Hz ($refusees époque(s) refusée(s), moins de 3 s) : rover resté sur la VRS"
  # Base coupée 30 s : le service ferme le flux après 3 s sans époque valide.
  jusqua "$S_COUPE"
  read -r src delai < <(repli_apres "$S_COUPE" "base coupée à 1 Hz")
  echo "  mesure : base V1 coupée à $S_COUPE s, rover replié sur $src $delai s après" | tee "$W/mesure-coupure.txt"
  grep -q "3 s sans époque valide" "$W/vrs.log" || fail "base coupée à 1 Hz : flux fermé sans « 3 s sans époque valide » ($(grep 'renvoyé' "$W/vrs.log" | tail -n 1))"
  [ "$delai" -le 15 ] || fail "base coupée à 1 Hz : repli $delai s après (attendu : 15 s au plus)"
  ok "à $(depuis) s : V1 coupée à $S_COUPE s ; flux fermé après 3 s sans époque valide (trois époques) ; rover replié sur $src en $delai s, même connexion"
  t=$(attendre "$R" VRS "$S_FIN" "retour à la VRS (1 Hz)")
  ok "à $t s : rover revenu à la VRS"
  kill -0 "$PID_ROVER" 2>/dev/null || fail "le rover a perdu sa connexion"
  ! grep -q COUPURE "$W/rover.csv" || fail "coupure de la connexion du rover"
  echo "== repli VRS à 1 Hz : réussi en $(depuis) s"
  exit 0
fi

t=$(attendre "$R" VRS $(( S_BASE_MONTE - 5 )) "première station virtuelle")
ok "à $t s : rover servi par la VRS"
t=$(attendre "$W/near.etat" V3 $(( S_BASE_MONTE - 2 )) "rover NEAR servi par V3")
ok "à $t s : rover NEAR, à 0,9 km de V3, servi par V3"

# 1. Base mise de côté : V3 monte de 20 cm à S_BASE_MONTE, redescend à S_BASE_DESCEND.
t=$(attendre "$R" V1 $(( S_BASE_DESCEND - 2 )) "base V3 déplacée (règle BASE)")
[ "$t" -ge "$S_BASE_MONTE" ] || fail "repli à $t s, avant le déplacement de V3"
grep -q "base V3 : antenne déplacée" "$W/vrs.log" || fail "repli sans mise de côté de V3"
grep -qx "V3" "$W/bases-ecartees.txt" || fail "V3 absente de la liste publiée des bases mises de côté"
ok "à $t s : V3 montée de 20 cm, mise de côté par ses voisines ; rover replié sur V1, même connexion ($(grep -o 'antenne déplacée de [^(]*' "$W/vrs.log" | head -n 1))"
t=$(attendre "$W/near.etat" V2 $(( S_BASE_DESCEND + 8 )) "V3 retirée du choix de la base la plus proche")
ok "à $t s : V3 n'est plus « la plus proche » (liste publiée, table marquée no-near) : rover NEAR servi par V2"
t=$(attendre "$R" VRS $(( S_TEMOIN_MONTE - 10 )) "retour après le retour de V3")
grep -q "base V3 : réintégrée" "$W/vrs.log" || fail "retour à la VRS sans réintégration de V3"
ok "à $t s : V3 redescendue, réintégrée ; rover revenu à la VRS"
t=$(attendre "$W/near.etat" V3 $(( S_TEMOIN_MONTE - 2 )) "V3 de nouveau la plus proche")
ok "à $t s : V3 de nouveau « la plus proche » : rover NEAR servi par V3"

# 2. Zone retirée par la station témoin : la position déclarée de W monte de 15 cm à
# S_TEMOIN_MONTE, redevient juste à S_TEMOIN_DESCEND.
t=$(attendre "$R" V1 $(( S_TEMOIN_DESCEND - 2 )) "zone retirée par le témoin (règle TEMOIN)")
[ "$t" -ge "$S_TEMOIN_MONTE" ] || fail "repli à $t s, avant l'erreur du témoin"
[ "$(grep -c "base_ecartee" "$W/alertes.csv")" = 1 ] || fail "une base mise de côté pendant l'essai du témoin"
grep -q "retir" "$W/alertes.csv" || fail "repli sans retrait par le témoin"
ok "à $t s : témoin W à 15 cm de sa position déclarée, sa zone retirée ; rover replié sur V1, même connexion"
t=$(attendre "$R" VRS $(( S_FIN - 160 )) "retour après le témoin")
ok "à $t s : témoin de nouveau juste, zone rendue ; rover revenu à la VRS"

# 3. Service arrêté, puis relancé 15 s après.
sleep 5
kill "$PID_VRS"; wait "$PID_VRS" 2>/dev/null || true
arret=$(depuis)
t=$(attendre "$R" V1 $(( arret + 30 )) "service VRS arrêté")
ok "à $t s : service VRS arrêté à $arret s ; rover replié sur V1, même connexion"
jusqua $(( arret + 15 ))
service 2
t=$(attendre "$R" VRS $(( S_COUPE - 2 )) "retour après la relance du service")
ok "à $t s : service VRS relancé à $(( arret + 15 )) s ; rover revenu à la VRS"

# 4. Accroc à 30 s : V1 se tait une époque à S_COUPE. Le service refuse l'époque du rover : 30 s
# sans époque valide, plus que les 3 s tolérées : flux fermé, repli en quelques secondes.
jusqua "$S_COUPE"
read -r src delai < <(repli_apres "$S_COUPE" "accroc à 30 s")
echo "  mesure : V1 muette une époque à $S_COUPE s, rover replié sur $src $delai s après" | tee "$W/mesure-coupure.txt"
grep -q "s sans époque valide" "$W/vrs.log" || fail "accroc à 30 s : repli sans fermeture du flux par le service"
[ "$delai" -le 15 ] || fail "accroc à 30 s : repli $delai s après (attendu : 15 s au plus)"
ok "à $(depuis) s : V1 muette une époque à $S_COUPE s ; à 30 s, un refus = 30 s sans époque valide : flux fermé, rover replié sur $src en $delai s, même connexion"
t=$(attendre "$R" VRS "$S_FIN" "retour après l'accroc")
ok "à $t s : rover revenu à la VRS"
sleep 5

kill -0 "$PID_ROVER" 2>/dev/null || fail "le rover a perdu sa connexion"
python3 -I - "$W/rover.csv" "$W/near.csv" "$W/hub.log" "$DEPART" > "$W/bilan.txt" <<'EOF' || fail "journal du rover : $(tail -n 2 "$W/bilan.txt")"
import csv, sys
depart = float(sys.argv[4])
lignes = list(csv.reader(open(sys.argv[1])))
assert not any(l[2] == "COUPURE" for l in lignes), "coupure"
# Pas de silence de plus de 15 s dans les données reçues : le repli se fait sous le rover.
pire, vu = 0.0, float(lignes[0][0])
for a, b in zip(lignes, lignes[1:]):
    if int(b[1]) > int(a[1]):
        vu = float(b[0])
    pire = max(pire, float(b[0]) - vu)
assert pire <= 15, f"silence de {pire:.0f} s"
# Seconde par seconde : les périodes, dans l'ordre.
periodes = []
for l in lignes:
    if l[2] in ("-", "?"):
        continue
    if not periodes or periodes[-1][0] != l[2]:
        periodes.append([l[2], float(l[0]), float(l[0])])
    periodes[-1][2] = float(l[0])
suite = [p[0] for p in periodes]
# Après l'accroc : une base (V1 si elle est déjà revenue), puis la VRS.
attendu = ["VRS", "V1", "VRS", "V1", "VRS", "V1", "VRS"]
fin = suite[len(attendu):]
assert suite[:len(attendu)] == attendu and fin[-1:] == ["VRS"] and fin[0] in ("V1", "V2", "V3", "V4")     and all(b in ("V1", "V2", "V3", "V4") for b in fin[:-1]) and len(fin) <= 3, f"suite {suite}"
# Tant que V3 est marquée no-near, le rover NEAR n'est plus servi par V3 (12 s pour basculer : le
# caster recalcule la base d'un rover qui avance toutes les 10 s).
marques = [l.split() for l in open(sys.argv[3])]
pose = next(float(m[0]) for m in marques if "V3" in m[3:])
leve = next(float(m[0]) for m in marques if float(m[0]) > pose and "V3" not in m[3:])
near = [l for l in csv.reader(open(sys.argv[2])) if pose + 12 <= float(l[0]) <= leve]
assert near and all(l[2] != "V3" for l in near), "V3 servie en NEAR pendant sa mise de côté"
print(f"{len(lignes)} secondes notées, plus long silence {pire:.0f} s, "
      f"V3 hors du choix NEAR pendant {leve - pose:.0f} s")
for nom, a, b in periodes:
    print(f"    {a - depart:5.0f} s à {b - depart:5.0f} s : {nom}")
EOF
ok "une seule connexion du rover du début à la fin : $(head -n 1 "$W/bilan.txt")"
tail -n +2 "$W/bilan.txt"
echo "== repli VRS : réussi en $(depuis) s"
