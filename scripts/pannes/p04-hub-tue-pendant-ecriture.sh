#!/usr/bin/env bash
# P4 : le back-office est tué (kill -9) pendant qu'un administrateur enchaîne des écritures
# (création de bases, environ 5 par seconde). Docker le relance comme après un plantage.
# Attendus : docs/exploitation/pannes.md. Les reprises de l'API des Stations (clés d'idempotence)
# ont déjà leur essai : scripts/station-crash-qualif.sh.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
monter
chauffe 30
J="$R/ecritures.txt"; : > "$J"
ecrire() {  # une base par tour ; on réessaie la même tant qu'elle n'est ni acquittée ni refusée
  local i=0 mp code
  while [ ! -f "$W/arret-ecritures" ]; do
    i=$((i + 1)); mp=$(printf 'W%03d' "$i")
    while [ ! -f "$W/arret-ecritures" ]; do
      code=$(curl -s -o /dev/null -w '%{http_code}' -m 5 "http://127.0.0.1:$PORT_H/api/v1/bases" \
        -H "authorization: Bearer $(cat "$SEC/admin.jeton")" -H 'content-type: application/json' \
        -d "{\"mountpoint\":\"$mp\",\"lat\":46.0,\"lon\":2.0}") || true
      case "$code" in
        200|201) echo "$mp acquittee" >> "$J"; break ;;
        409) echo "$mp conflit" >> "$J"; break ;;
        *) echo "$mp sans-reponse-$code" >> "$J"; sleep 0.2 ;;
      esac
    done
    sleep 0.15
  done
}
ecrire & ECRIVAIN=$!
for _ in $(seq 1 100); do [ "$(grep -c acquittee "$J" || true)" -ge 15 ] && break; sleep 0.2; done
debut_panne "back-office tué (kill -9) pendant des écritures"
kill -9 "$(pid_de backoffice)"
for _ in $(seq 1 240); do curl -fsS -m 1 "http://127.0.0.1:$PORT_H/health" >/dev/null 2>&1 && break; sleep 0.25; done
fin_panne
sleep 8; touch "$W/arret-ecritures"; wait "$ECRIVAIN" 2>/dev/null || true
attendre_retour 120
acq=$(grep -c acquittee "$J" || true); conflits=$(grep -c conflit "$J" || true)
perdues=0; while read -r mp _; do
  [ "$(sql -c "SELECT count(*) FROM bases WHERE mountpoint = '$mp'")" = 1 ] || perdues=$((perdues + 1))
done < <(grep acquittee "$J")
en_base=$(sql -c "SELECT count(*) FROM bases WHERE mountpoint LIKE 'W___'")
table=$(dc exec -T caster cat /etc/rtkc/generated/sourcetable.dat 2>/dev/null | grep -c '^STR;W[0-9][0-9][0-9];' || true)
attendu "le rover n'est pas coupé (≤ 3 s) : $(m rover1_coupure_max_s) s" le "$(m rover1_coupure_max_s)" 3
attendu "le hub repart seul en ≤ 30 s : $(awk -v a="$T0" -v b="$T1" 'BEGIN { printf "%.0f", b - a }') s" le "$(awk -v a="$T0" -v b="$T1" 'BEGIN { printf "%.0f", b - a }')" 30
attendu "toute écriture acquittée est retrouvée : $acq acquittées, $perdues perdue(s)" [ "$perdues" = 0 ]
attendu "aucune écriture en double ni inconnue : $en_base bases en base pour $acq acquittées et $conflits faite(s) sans acquittement reçu" [ "$en_base" = $((acq + conflits)) ]
attendu "aucune écriture à moitié faite : $table bases sur $en_base dans la table du caster après la reprise" [ "$table" = "$en_base" ]
controle_donnees
note "écritures restées sans réponse pendant la panne (réessayées) : $(grep -c sans-reponse "$J" || true)"
conclure P4 "hub tué pendant une écriture"
