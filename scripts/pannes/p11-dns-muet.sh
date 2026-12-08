#!/usr/bin/env bash
# P11 : le DNS ne répond plus pendant DUREE secondes (défaut 120), pour le hub (back-office,
# contrôle qualité, caster) et pour les Stations de EX01 et EX02. Les demandes de nom partent et
# aucune réponse ne revient (paquets jetés dans le réseau de chaque conteneur, par nsenter et
# iptables : il faut être root sur la machine d'essai). Dix secondes après le début, la Station de
# EX01 redémarre : elle doit retrouver le hub par son nom, et ne le peut pas. La Station de EX02
# n'est pas touchée : elle est déjà branchée. Pour que la coupure du DNS survive au redémarrage de
# la Station de EX01, son réseau est porté par un petit conteneur à part, qui ne redémarre pas.
# Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
DUREE=${DUREE:-120}
for o in nsenter iptables; do command -v "$o" >/dev/null || { echo "P11 non joué : outil manquant : $o" >&2; exit 2; }; done
monter
docker run -d --network "${P}_default" --name "$P-porteur-1" --entrypoint sleep "$IMG" infinity >/dev/null
STATION_RESEAU="container:$P-porteur-1"; lancer_station 1; STATION_RESEAU=""
chauffe 30
CIBLES=("$(dc ps -q backoffice)" "$(dc ps -q qc)" "$(dc ps -q caster)" "$P-porteur-1" "$P-station-2")
dns() {  # dns -I (couper) | -D (rendre) <conteneur>
  nsenter -t "$(docker inspect -f '{{.State.Pid}}' "$2")" -n iptables "$1" OUTPUT -d 127.0.0.11 -j DROP
}
debut_panne "le DNS ne répond plus (hub et Stations de EX01 et EX02), $DUREE s"
for c in "${CIBLES[@]}"; do dns -I "$c"; done
r=$(docker exec "$P-station-2" sh -c 'timeout 5 getent hosts caster >/dev/null 2>&1; echo $?')
attendu "le DNS est bien muet dans les conteneurs (recherche de « caster » en échec : code $r)" [ "$r" != 0 ]
sleep 10
docker restart -t 2 "$P-station-1" >/dev/null
sleep $((DUREE - 10))
red=$(docker inspect -f '{{.RestartCount}}' "$P-station-1")
jst=$(docker logs --tail 3 "$P-station-1" 2>&1 | tr '\n' ' ' | cut -c1-200)
h=$(curl -fsS "http://127.0.0.1:$PORT_H/health" 2>/dev/null || echo "pas de réponse")
for c in "${CIBLES[@]}"; do dns -D "$c" 2>/dev/null || true; done
fin_panne
attendre_retour 120
attendre_fermeture caster:down 60
note "/health à la fin de la panne : $h"
note "Station de EX01 pendant la panne : $red relance(s) par Docker ; dernières lignes : $jst"
attendu "ce qui est déjà branché continue (rover de EX02, ≤ 3 s) : $(m rover2_coupure_max_s) s" le "$(m rover2_coupure_max_s)" 3
attendu "le nouvel appel par nom échoue : le rover de EX01 n'est plus servi après le redémarrage de sa Station ($(m rover1_coupure_max_s) s, ≥ $((DUREE - 30)) s)" [ "$(m rover1_coupure_max_s)" -ge $((DUREE - 30)) ]
attendu "… et il échoue proprement : aucun service du hub arrêté ni en redémarrage" \
  sh -c "! (cd '$M' && docker compose ps -a --format '{{.Status}}' | grep -qiE 'restarting|exited')"
note "regard de l'administrateur : /health anormal $(m health_coupure_max_s) s ; back-office en échec $(m admin_coupure_max_s) s"
attendu "tout revient seul en ≤ 60 s quand le DNS répond de nouveau : $(m retour_s) s" le "$(m retour_s)" 60
controle_donnees
conclure P11 "le DNS ne répond plus, $DUREE s"
