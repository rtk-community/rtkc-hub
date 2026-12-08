#!/usr/bin/env bash
# P5 : le disque de la base de données est plein pendant DUREE secondes, puis la place est rendue.
# Le volume de PostgreSQL est monté petit (en mémoire, 600 Mo) par un fichier compose à part, et
# rempli par un fichier de lest. Attendus : docs/exploitation/pannes.md.
. "$(dirname "${BASH_SOURCE[0]}")/commun.sh"
DUREE=${DUREE:-90}
printf 'volumes:\n  db-data:\n    driver: local\n    driver_opts: { type: tmpfs, device: tmpfs, o: "size=600m" }\n' > "$W/petit-disque.yml"
COMPOSE_SUPPL="$W/petit-disque.yml"
monter
chauffe 30
avant=$(sql -c "SELECT count(*) FROM stream_qc")
comptes=$(sql -c "SELECT count(*) FROM users"); bases=$(sql -c "SELECT count(*) FROM bases")
debut_panne "disque de la base plein, $DUREE s"
dc exec -T db sh -c 'dd if=/dev/zero of=/var/lib/postgresql/data/lest bs=1M 2>/dev/null; sync; df -h /var/lib/postgresql/data | tail -n 1'
sleep "$DUREE"
dc exec -T db sh -c 'df -h /var/lib/postgresql/data | tail -n 1' || true
dc exec -T db rm -f /var/lib/postgresql/data/lest || docker exec "$(dc ps -aq db)" rm -f /var/lib/postgresql/data/lest
fin_panne
attendre_retour 240
a=$(alertes | tr '\n' ';')
attendu "le rover n'est pas coupé (≤ 3 s) : $(m rover1_coupure_max_s) s" le "$(m rover1_coupure_max_s)" 3
attendu "une alerte part : ${a:-aucune}" [ -n "$a" ]
attendu "aucune donnée déjà écrite n'est perdue : $(sql -c "SELECT count(*) FROM stream_qc WHERE at < to_timestamp(${T0%.*})") fenêtres d'avant la panne (au moins $avant), $(sql -c "SELECT count(*) FROM users") compte(s) sur $comptes, $(sql -c "SELECT count(*) FROM bases") base(s) sur $bases" \
  sh -c "[ '$(sql -c "SELECT count(*) FROM users")' = '$comptes' ] && [ '$(sql -c "SELECT count(*) FROM bases")' = '$bases' ] && [ '$(sql -c "SELECT count(*) FROM stream_qc WHERE at < to_timestamp(${T0%.*})")' -ge '$((avant - 1))' ]"
attendu "tout revient seul en ≤ 60 s une fois la place rendue : $(m retour_s) s" le "$(m retour_s)" 60
attendu "une sauvegarde pg_dump complète réussit après la panne" \
  sh -c "cd '$M' && docker compose exec -T db pg_dump -U hub -d hub --no-owner 2>/dev/null | tail -n 5 | grep -q 'PostgreSQL database dump complete'"
note "PostgreSQL pendant la panne : $(dc logs db 2>&1 | grep -c 'No space left' || true) ligne(s) « No space left », $(dc logs db 2>&1 | grep -c PANIC || true) arrêt(s) d'urgence (PANIC), $(docker inspect -f '{{.RestartCount}}' "$(dc ps -aq db)") relance(s) du conteneur"
note "fenêtres de contrôle qualité de EX02 écrites pendant la panne : $(fenetres_qc EX02) (soit $((DUREE / 10)) en temps normal)"
note "/health anormal pendant $(m health_coupure_max_s) s, premier signe après $(m health_premier_signe_s) s ; administrateur : $(m admin_coupure_max_s) s ; API des Stations : $(m station_coupure_max_s) s"
note "l'alerte « host:disk » du hub regarde le disque de la machine par l'agent « host », qui n'est pas lancé dans ce banc : elle ne peut pas partir ici"
conclure P5 "disque plein sur le hub (volume de la base)"
