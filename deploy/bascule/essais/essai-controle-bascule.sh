#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Essais de deploy/bascule/controle-bascule.sh sur des DONNÉES FABRIQUÉES, sur 127.0.0.1 seulement :
# une grappe PostgreSQL jetable (port tiré au hasard, effacée à la fin), le vrai schéma du hub
# (migrations du hub), cinq bases inventées. Aucune donnée réelle, aucune machine réelle.
#
#   A. éteint par défaut, réglages refusés, rien d'écrit sans --appliquer ;
#   B. migration complète : relevé avant, copie, base neuve, migrations, relevé après, comparaison ;
#   C. défauts détectés : ligne modifiée, ligne perdue, copie tronquée ;
#   D. migration coupée au milieu (arrêt brutal de PostgreSQL pendant la migration), puis reprise ;
#   E. retour arrière : la base remise est identique au relevé d'avant ;
#   F. place disque ; G. purge à borne stricte ; H. aucun secret dans les sorties ;
#   I. option --docker, avant ou après la commande (faux « docker »).
#
# L'outil est toujours lancé avec un compte PostgreSQL qui n'a que le droit de lire : s'il
# essayait d'écrire dans la base, l'essai échouerait.
#
# PG_BIN : dossier d'initdb et pg_ctl (défaut : la version installée la plus récente).
# Sortie 0 si tout passe, 1 sinon.
set -eu
LC_ALL=C
export LC_ALL

ICI=$(cd "$(dirname "$0")" && pwd)
RACINE=$(cd "$ICI/../../.." && pwd)
OUTIL=$RACINE/deploy/bascule/controle-bascule.sh
# Migrations du hub : dans crates/hub tant que le hub Rust existe, puis dans c/rtkc-hub
# (sortie du Rust, docs/hub-c/sortie-du-rust.md) ; HUB_MIGRATIONS les désigne à la main.
MIG=${HUB_MIGRATIONS:-$RACINE/c/rtkc-hub/migrations}
[ -d "$MIG" ] || MIG=$RACINE/crates/hub/migrations
SECRET=MOTDEPASSE-FACTICE-9431
ADRESSE=192.0.2.77

if [ -z "${PG_BIN:-}" ]; then
	for d in /usr/lib/postgresql/*/bin; do
		[ -x "$d/initdb" ] || continue
		n=${d%/bin}
		n=${n##*/}
		if [ -z "${PG_BIN:-}" ] || [ "$n" -gt "$n_max" ]; then
			PG_BIN=$d
			n_max=$n
		fi
	done
fi
[ -x "$PG_BIN/initdb" ] || { echo "essai : initdb absent (PG_BIN=$PG_BIN)" >&2; exit 1; }

T=$(mktemp -d "${TMPDIR:-/tmp}/essai-bascule.XXXXXX")
chmod 755 "$T"
# initdb refuse root : sous root, la grappe appartient à l'utilisateur postgres.
pg() {
	if [ "$(id -u)" -eq 0 ]; then runuser -u postgres -- "$@"; else "$@"; fi
}
mkdir "$T/pg" "$T/b" "$T/sorties"
[ "$(id -u)" -ne 0 ] || chown postgres "$T/pg"
PORT=$((20000 + $$ % 20000))
demarrer() {
	pg "$PG_BIN/pg_ctl" -D "$T/pg/d" -l "$T/pg/journal.log" -w \
		-o "-h 127.0.0.1 -p $PORT -k $T/pg -c fsync=off" start >/dev/null
}
nettoyer() {
	pg "$PG_BIN/pg_ctl" -D "$T/pg/d" -m immediate stop >/dev/null 2>&1 || true
	rm -rf "$T"
}
trap nettoyer EXIT
trap 'exit 1' INT TERM

pg "$PG_BIN/initdb" -D "$T/pg/d" -U postgres --auth=trust --no-locale -E UTF8 >/dev/null
demarrer
PGHOST=127.0.0.1 PGPORT=$PORT
export PGHOST PGPORT
admin() { # base, puis arguments de psql
	_b=$1
	shift
	PGUSER=postgres psql -X -q -A -t -v ON_ERROR_STOP=1 -d "$_b" "$@"
}
# L'outil : compte « lecteur », qui ne peut que lire.
outil() { # base, puis arguments de l'outil
	_b=$1
	shift
	PGUSER=lecteur PGDATABASE=$_b sh "$OUTIL" --dossier "$T/b" "$@"
}

NB=0
ECHECS=0
ok() { NB=$((NB + 1)); echo "ok      $1"; }
rate() { NB=$((NB + 1)); ECHECS=$((ECHECS + 1)); echo "ÉCHEC   $1"; }
# attendu CODE NOM commande… : la commande doit sortir avec ce code ; sortie gardée dans $S.
attendu() {
	_code=$1 _nom=$2
	shift 2
	S=$T/sorties/$NB.txt
	_rc=0
	"$@" >"$S" 2>&1 || _rc=$?
	if [ "$_rc" = "$_code" ]; then ok "$_nom"; else rate "$_nom (code $_rc, attendu $_code)"; sed 's/^/        | /' "$S" | head -8; fi
}
contient() { # NOM motif
	if grep -q -- "$2" "$S"; then ok "$1"; else rate "$1 (« $2 » absent)"; sed 's/^/        | /' "$S" | head -8; fi
}

somme_migration() { sha384sum <"$1" | cut -d' ' -f1; }
# Applique les migrations du hub de la version DE (exclue) à la version A (incluse), comme le hub :
# chaque fichier dans une seule transaction, puis sa ligne dans _sqlx_migrations.
migrer() { # base de a
	for f in "$MIG"/[0-9]*.sql; do
		nom=$(basename "$f" .sql)
		v=$(echo "${nom%%_*}" | sed 's/^0*//')
		if [ "$v" -le "$2" ] || [ "$v" -gt "$3" ]; then continue; fi
		admin "$1" -1 -f "$f" >/dev/null
		admin "$1" -c "INSERT INTO _sqlx_migrations (version, description, success, checksum, execution_time)
			VALUES ($v, '${nom#*_}', true, decode('$(somme_migration "$f")', 'hex'), 1)"
	done
}
numeros() { # numéro de chaque migration, un par ligne
	for f in "$MIG"/[0-9]*.sql; do
		nom=$(basename "$f" .sql)
		echo "${nom%%_*}" | sed 's/^0*//'
	done
}
DERNIERE=$(numeros | sort -n | tail -1)
# La numérotation a des trous : on compte les fichiers, pas les numéros.
NB_67=$(numeros | awk '$1 <= 67' | wc -l | tr -d ' ')
NB_TOUTES=$(numeros | wc -l | tr -d ' ')

# ---------- base fabriquée, schéma arrêté à la version 67 ----------
admin postgres -c "CREATE ROLE lecteur LOGIN" -c "GRANT pg_read_all_data TO lecteur" -c "CREATE DATABASE hub"
admin hub -c "CREATE TABLE _sqlx_migrations (version BIGINT PRIMARY KEY, description TEXT NOT NULL,
	installed_on TIMESTAMPTZ NOT NULL DEFAULT now(), success BOOLEAN NOT NULL, checksum BYTEA NOT NULL,
	execution_time BIGINT NOT NULL)"
migrer hub 0 67
admin hub >/dev/null <<EOF
INSERT INTO bases (mountpoint, origin, qc_enabled, source_user, source_password, lat, lon)
SELECT 'FAB' || i, 'remote', true, 'fabrique' || i, '$SECRET', 45 + i * 0.01, 3.5
  FROM generate_series(1, 5) i;
INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg,
                       msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, score)
SELECT 'FAB' || b, timestamptz '2026-11-01 00:00:00+00' + n * interval '10 seconds', 10, 4000 + n % 97,
       10, 0, 10, 12.5 + (n % 7) / 10.0, '{"1077": 10}', '{"G": 9}', '{"L1": 9}', true, true, false, true, 90
  FROM generate_series(1, 5) b, generate_series(1, 1500) n ORDER BY n, b;
INSERT INTO sessions (caster_id, kind, mountpoint, ip, port, started_at, last_seen_at, ended_at, sent_bytes)
SELECT n, 'client', 'FAB' || (1 + n % 5), '$ADRESSE', 40000 + n, timestamptz '2026-11-01 00:00:00+00',
       timestamptz '2026-11-01 01:00:00+00', timestamptz '2026-11-01 01:00:00+00', n * 1000
  FROM generate_series(1, 300) n;
EOF
echo "base fabriquée : schéma $(admin hub -c 'SELECT max(version) FROM _sqlx_migrations'), $(admin hub -c 'SELECT count(*) FROM stream_qc') fenêtres de contrôle qualité, PostgreSQL $("$PG_BIN/postgres" --version | awk '{print $3}')"

# ---------- A. éteint par défaut, réglages, rien d'écrit sans --appliquer ----------
attendu 3 "A1 sans réglage : l'outil refuse de travailler (code 3)" outil hub releve
contient "A1 le refus dit comment l'allumer" "actif=oui"
attendu 3 "A2 éteint : etat refusé" outil hub etat
attendu 3 "A3 éteint : place refusée" outil hub place --base-ko 1 --libre-docker-ko 1 --total-docker-ko 1 --meme-disque
attendu 0 "A4 éteint : « reglages » répond quand même" outil hub reglages
contient "A4 et dit que l'outil est éteint" "actif  *non"
[ -z "$(ls -A "$T/b")" ] && ok "A5 éteint : rien n'a été créé dans le dossier" || rate "A5 éteint : rien n'a été créé dans le dossier"

printf 'actif=oui\ninconnue=1\n' >"$T/b/reglages.conf"
attendu 2 "A6 clé inconnue dans les réglages : refusé (code 2)" outil hub releve
printf 'actif=oui\nconservation_jours=184\n' >"$T/b/reglages.conf"
attendu 2 "A7 conservation de 184 jours : refusée" outil hub releve
contient "A7 le refus nomme la borne de 6 mois" "6 mois"
printf 'actif=oui\nconservation_jours=183\n' >"$T/b/reglages.conf"
attendu 2 "A7 conservation de 183 jours : refusée (182 au plus, jamais 183)" outil hub releve
contient "A7 le refus nomme 182 jours" "hors de 1 à 182"
printf 'actif=non\nconservation_jours=182\n' >"$T/b/reglages.conf"
attendu 0 "A7 conservation de 182 jours : acceptée" outil hub reglages
contient "A7 182 jours en vigueur" "conservation_jours *182"
printf 'actif=oui\ntables_prevues=bases;DROP\n' >"$T/b/reglages.conf"
attendu 2 "A8 nom de table hors format : refusé" outil hub releve
printf 'actif=peut-etre\n' >"$T/b/reglages.conf"
attendu 2 "A9 actif autre que oui ou non : refusé" outil hub releve

printf '# réglages fabriqués pour l'"'"'essai\nactif=oui\n' >"$T/b/reglages.conf"
attendu 0 "A10 allumé : relevé sans --appliquer" outil hub releve --etiquette avant
contient "A10 le relevé sort à l'écran" "^table stream_qc lignes 7500 empreinte [0-9a-f]\{64\} "
contient "A10 et dit que rien n'a été écrit" "rien n'a été écrit"
[ ! -d "$T/b/releves" ] && ok "A11 sans --appliquer : aucun fichier créé" || rate "A11 sans --appliquer : aucun fichier créé"

# ---------- B. migration complète ----------
attendu 0 "B1 état de départ" outil hub etat --migrations "$MIG"
contient "B1 schéma à la version 67" "version 67"
contient "B1 la migration 68 n'est pas encore appliquée" "migration 68 : pas encore appliquée"
attendu 0 "B2 relevé avant, gardé (--appliquer)" outil hub releve --etiquette avant --appliquer
AVANT=$(ls "$T/b/releves"/releve-*-avant.txt)
[ -f "$AVANT" ] && ok "B2 le relevé est dans le dossier des relevés" || rate "B2 le relevé est dans le dossier des relevés"
[ "$(stat -c %a "$AVANT")" = 600 ] && ok "B2 lisible par son propriétaire seulement" || rate "B2 lisible par son propriétaire seulement"

PGUSER=postgres "$PG_BIN/pg_dump" -Fc -d hub -f "$T/avant.dump"
attendu 0 "B3 empreinte de la copie" outil hub empreinte "$T/avant.dump"
EMPREINTE_COPIE=$(cut -d' ' -f1 "$S")
cp "$T/avant.dump" "$T/copie-ailleurs.dump"
attendu 0 "B3 empreinte de la copie recopiée ailleurs" outil hub empreinte "$T/copie-ailleurs.dump"
[ "$(cut -d' ' -f1 "$S")" = "$EMPREINTE_COPIE" ] && ok "B3 les deux empreintes sont égales" || rate "B3 les deux empreintes sont égales"

admin postgres -c "CREATE DATABASE neuf"
PGUSER=postgres "$PG_BIN/pg_restore" -d neuf --no-owner --exit-on-error "$T/avant.dump"
attendu 0 "B4 base neuve rechargée : relevé" outil neuf releve --etiquette neuf --appliquer
NEUF=$(ls "$T/b/releves"/releve-*-neuf.txt)
attendu 0 "B4 base neuve identique au relevé d'avant" outil neuf comparer "$AVANT" "$NEUF"
contient "B4 aucun écart, même prévu" " 0 écarts prévus, 0 écarts inattendus"
# La base neuve n'a pas les réglages d'affichage de l'ancienne (constaté à la répétition de la
# bascule : base 17 en « Europe/Paris », base 19 neuve en « Etc/UTC »). Les données sont les mêmes :
# l'empreinte ne doit pas dépendre de la façon dont le serveur écrit une date ou un nombre.
admin postgres -c "ALTER DATABASE neuf SET timezone = 'Asia/Tokyo'" -c "ALTER DATABASE neuf SET datestyle = 'SQL, DMY'" \
	-c "ALTER DATABASE neuf SET intervalstyle = 'sql_standard'" -c "ALTER DATABASE neuf SET extra_float_digits = 0" \
	-c "ALTER DATABASE neuf SET bytea_output = 'escape'"
sleep 1
attendu 0 "B4b base neuve, autres réglages d'affichage (fuseau, dates, nombres) : relevé" outil neuf releve --etiquette fuseau --appliquer
attendu 0 "B4b mêmes données, autre fuseau : identique au relevé d'avant" outil neuf comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-fuseau.txt)"
contient "B4b aucun écart, même prévu" " 0 écarts prévus, 0 écarts inattendus"

migrer neuf 67 "$DERNIERE"
attendu 0 "B5 état après migration" outil neuf etat --migrations "$MIG"
contient "B5 schéma à la dernière version" "version $DERNIERE "
contient "B5 empreintes des migrations conformes aux fichiers" "sont celles des fichiers"
sleep 1
attendu 0 "B6 relevé après, sur les colonnes d'avant" outil neuf releve --etiquette apres --colonnes-de "$AVANT" --appliquer
APRES=$(ls "$T/b/releves"/releve-*-apres.txt)
attendu 0 "B7 comparaison avant / après : conforme" outil neuf comparer "$AVANT" "$APRES"
contient "B7 seul écart : le journal des migrations, prévu" "prévu      _sqlx_migrations : lignes $NB_67 → $NB_TOUTES"
contient "B7 aucun écart inattendu" " 1 écarts prévus, 0 écarts inattendus"
contient "B7 la colonne ajoutée par 0069 est nommée" "colonnes ajoutées  station_generations : bytes"
contient "B7 résultat conforme" "RÉSULTAT : conforme"
contient "B7 la ligne de réglages posée par 0200 est annoncée" "table ajoutée  ai_reglages : 1 ligne de réglages (posée par la migration 0200)"
sed 's/^table ai_reglages lignes 1 /table ai_reglages lignes 2 /' "$APRES" >"$T/releve-reglages-2.txt"
attendu 1 "B8 une ligne de plus dans ai_reglages : écart (code 1)" outil neuf comparer "$AVANT" "$T/releve-reglages-2.txt"
contient "B8 la table est nommée" "INATTENDU  ai_reglages : table nouvelle (2 lignes)"

# ---------- C. défauts détectés ----------
admin neuf -c "UPDATE bases SET identifier = 'modifie' WHERE mountpoint = 'FAB3'"
sleep 1
attendu 0 "C1 relevé après une ligne modifiée" outil neuf releve --etiquette modifie --colonnes-de "$AVANT" --appliquer
attendu 1 "C1 ligne modifiée : écart (code 1)" outil neuf comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-modifie.txt)"
contient "C1 la table est nommée, même nombre de lignes" "INATTENDU  bases : même nombre de lignes, contenu différent"
admin neuf -c "UPDATE bases SET identifier = '' WHERE mountpoint = 'FAB3'"
admin neuf -c "DELETE FROM stream_qc WHERE id = (SELECT max(id) FROM stream_qc)"
sleep 1
attendu 0 "C2 relevé après une ligne perdue" outil neuf releve --etiquette perdue --colonnes-de "$AVANT" --appliquer
attendu 1 "C2 ligne perdue : écart (code 1)" outil neuf comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-perdue.txt)"
contient "C2 les deux nombres de lignes sont donnés" "INATTENDU  stream_qc : lignes 7500 → 7499"
contient "C2 la consigne est le retour arrière" "retour arrière"
admin neuf -c "CREATE TABLE essai_nouvelle (x integer); INSERT INTO essai_nouvelle VALUES (1), (2); GRANT SELECT ON essai_nouvelle TO PUBLIC"
sleep 1
attendu 0 "C2b relevé après une table nouvelle remplie" outil neuf releve --etiquette nouvelle --colonnes-de "$AVANT" --appliquer
attendu 1 "C2b table nouvelle avec des lignes : écart (code 1)" outil neuf comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-nouvelle.txt)"
contient "C2b la table nouvelle remplie est inattendue" "INATTENDU  essai_nouvelle : table nouvelle (2 lignes)"
admin neuf -c "DELETE FROM essai_nouvelle"
sleep 1
attendu 0 "C2c relevé après une table nouvelle vide" outil neuf releve --etiquette nouvellevide --colonnes-de "$AVANT" --appliquer
outil neuf comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-nouvellevide.txt)" >"$S" 2>&1 || true
contient "C2c une table nouvelle vide est annoncée, pas un écart" "table ajoutée  essai_nouvelle : vide (créée par une migration)"
if grep -q "INATTENDU  essai_nouvelle" "$S"; then rate "C2c une table nouvelle vide n'est pas un écart"; else ok "C2c une table nouvelle vide n'est pas un écart"; fi
admin neuf -c "DROP TABLE essai_nouvelle"

head -c $(($(wc -c <"$T/avant.dump") / 2)) "$T/avant.dump" >"$T/tronquee.dump"
attendu 0 "C3 empreinte d'une copie tronquée" outil hub empreinte "$T/tronquee.dump"
[ "$(cut -d' ' -f1 "$S")" != "$EMPREINTE_COPIE" ] && ok "C3 l'empreinte diffère de celle de la copie entière" || rate "C3 l'empreinte diffère de celle de la copie entière"
admin postgres -c "CREATE DATABASE tronquee"
PGUSER=postgres "$PG_BIN/pg_restore" -d tronquee --no-owner "$T/tronquee.dump" >/dev/null 2>&1 || true
attendu 0 "C4 relevé d'une base rechargée depuis la copie tronquée" outil tronquee releve --etiquette tronquee --appliquer
attendu 1 "C4 rechargement incomplet : écart (code 1)" outil tronquee comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-tronquee.txt)"
head -n 12 "$AVANT" >"$T/releve-coupe.txt"
attendu 2 "C5 relevé coupé (sans sa dernière ligne) : refusé (code 2)" outil hub comparer "$AVANT" "$T/releve-coupe.txt"

# ---------- D. migration coupée au milieu, puis reprise ----------
admin postgres -c "CREATE DATABASE coupe"
PGUSER=postgres "$PG_BIN/pg_restore" -d coupe --no-owner --exit-on-error "$T/avant.dump"
# Une autre session tient la table sessions : la migration 0068 crée ses premiers index, puis
# attend. PostgreSQL est alors arrêté brutalement, comme par une coupure de courant.
(PGUSER=postgres psql -X -q -d coupe -c "BEGIN" -c "LOCK TABLE sessions IN ACCESS EXCLUSIVE MODE" -c "SELECT pg_sleep(300)" >/dev/null 2>&1 || true) &
i=0
while [ "$(admin coupe -c "SELECT count(*) FROM pg_locks WHERE relation = 'sessions'::regclass AND mode = 'AccessExclusiveLock' AND granted")" != 1 ]; do
	i=$((i + 1)); [ "$i" -lt 100 ] || { echo "essai : verrou jamais pris" >&2; exit 1; }
	sleep 0.1
done
(PGUSER=postgres psql -X -q -v ON_ERROR_STOP=1 -d coupe -1 -f "$MIG/0068_perf_indexes.sql" >/dev/null 2>&1 || true) &
i=0
while [ "$(admin coupe -c "SELECT count(*) FROM pg_stat_activity WHERE wait_event_type = 'Lock' AND query LIKE '%idx_sessions_active_mp%'")" != 1 ]; do
	i=$((i + 1)); [ "$i" -lt 100 ] || { echo "essai : la migration n'a jamais attendu" >&2; exit 1; }
	sleep 0.1
done
pg "$PG_BIN/pg_ctl" -D "$T/pg/d" -m immediate stop >/dev/null
wait
ok "D1 PostgreSQL arrêté brutalement pendant la migration 0068"
demarrer
attendu 0 "D2 après redémarrage : état" outil coupe etat --migrations "$MIG"
contient "D2 le schéma est resté à la version 67" "version 67"
[ "$(admin coupe -c "SELECT count(*) FROM pg_indexes WHERE indexname LIKE 'idx_stream_qc_%'")" = 0 ] && ok "D2 aucun index à moitié créé" || rate "D2 aucun index à moitié créé"
sleep 1
attendu 0 "D3 relevé après la coupure" outil coupe releve --etiquette coupure --appliquer
attendu 0 "D3 la base coupée est identique au relevé d'avant" outil coupe comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-coupure.txt)"
contient "D3 aucun écart, même prévu" " 0 écarts prévus, 0 écarts inattendus"
migrer coupe 67 "$DERNIERE"
sleep 1
attendu 0 "D4 reprise : relevé après" outil coupe releve --etiquette reprise --colonnes-de "$AVANT" --appliquer
attendu 0 "D4 reprise : conforme" outil coupe comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-reprise.txt)"
contient "D4 seul écart prévu, aucun inattendu" " 1 écarts prévus, 0 écarts inattendus"
attendu 0 "D5 reprise : état" outil coupe etat --migrations "$MIG"
contient "D5 schéma à la dernière version" "version $DERNIERE "

# ---------- E. retour arrière ----------
# La base migrée a vécu : une base créée, des sessions. Le retour remet la copie d'avant.
admin coupe >/dev/null <<EOF
INSERT INTO bases (mountpoint, origin) VALUES ('APRES1', 'remote');
INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at, ended_at)
SELECT 9000 + n, 'client', 'APRES1', now(), now(), now() FROM generate_series(1, 20) n;
EOF
sleep 1
attendu 0 "E1 relevé de la base migrée qui a vécu" outil coupe releve --etiquette vecu --colonnes-de "$AVANT" --appliquer
VECU=$(ls "$T/b/releves"/releve-*-vecu.txt)
admin postgres -c "CREATE DATABASE retour"
PGUSER=postgres "$PG_BIN/pg_restore" -d retour --no-owner --exit-on-error "$T/avant.dump"
attendu 0 "E2 relevé de la base remise" outil retour releve --etiquette retour --appliquer
RETOUR=$(ls "$T/b/releves"/releve-*-retour.txt)
attendu 0 "E3 retour arrière : identique au relevé d'avant" outil retour comparer "$AVANT" "$RETOUR"
contient "E3 aucun écart, même prévu" " 0 écarts prévus, 0 écarts inattendus"
attendu 0 "E4 retour arrière : schéma revenu à 67" outil retour etat
contient "E4 version 67" "version 67"
attendu 1 "E5 ce que le retour fait perdre est montré (base migrée contre base remise)" outil retour comparer "$VECU" "$RETOUR"
contient "E5 la base créée après la bascule" "INATTENDU  bases : lignes 6 → 5"
contient "E5 les sessions d'après la bascule" "INATTENDU  sessions : lignes 320 → 300"

# ---------- F. place disque ----------
# F1 lit le vrai disque de la machine d'essai : le verdict dépend d'elle (une machine de CI presque
# pleine répond « insuffisante », à raison). On vérifie donc que l'outil lit la même place libre que
# df, et que son code de sortie dit la même chose que son verdict. Les verdicts eux-mêmes sont
# vérifiés avec des chiffres fixés, de F2 à F6.
S=$T/sorties/$NB.txt
F1_RC=0
outil hub place --dossier-docker "$T" --dossier-sauvegardes "$T" >"$S" 2>&1 || F1_RC=$?
F1_DF=$(($(df -Pk "$T" | awk 'NR == 2 { print $4 }') / 1024))
F1_LU=$(sed -n 's/.*libre \([0-9][0-9]*\) Mo.*/\1/p' "$S" | head -1)
if [ -n "$F1_LU" ] && [ "$F1_LU" -ge $((F1_DF - 64)) ] && [ "$F1_LU" -le $((F1_DF + 64)) ]; then
	ok "F1 place réelle : la place libre lue est celle de df"
else
	rate "F1 place réelle : libre lu « $F1_LU » Mo, df $F1_DF Mo"
	sed 's/^/        | /' "$S" | head -8
fi
if { [ "$F1_RC" = 0 ] && grep -q '^Place : suffisante\.$' "$S" && ! grep -q INSUFFISANT "$S"; } ||
	{ [ "$F1_RC" = 1 ] && grep -q '^Place : INSUFFISANTE\. Ne pas commencer\.$' "$S"; }; then
	ok "F1 place réelle : le code de sortie ($F1_RC) dit la même chose que le verdict"
else
	rate "F1 place réelle : code $F1_RC contraire au verdict"
	sed 's/^/        | /' "$S" | head -8
fi
contient "F1 la règle est rappelée" "5 × base + 9000 Mo"
# Base de 1 000 Mo : 7 × 1 000 + 9 000 = 16 000 Mo.
attendu 1 "F2 disque unique, 15 Go libres pour 16 Go de besoin : insuffisant (code 1)" outil hub place \
	--base-ko 1024000 --libre-docker-ko 15360000 --total-docker-ko 61440000 --meme-disque
contient "F2 le besoin calculé est 16 000 Mo" "besoin 16000 Mo"
contient "F2 consigne : ne pas commencer" "Ne pas commencer"
# 20 000 Mo occupés + 16 000 = 36 000 sur 60 000 : 60 %.
attendu 0 "F3 disque unique, 40 Go libres sur 60 : suffisant" outil hub place \
	--base-ko 1024000 --libre-docker-ko 40960000 --total-docker-ko 61440000 --meme-disque
contient "F3 le remplissage après l'opération est donné" "rempli à 60 % après"
# 17 000 Mo libres pour 16 000 de besoin, mais 13 000 + 16 000 = 29 000 sur 30 000 : 97 %.
attendu 1 "F4 assez de place, mais le disque dépasserait 90 % : insuffisant" outil hub place \
	--base-ko 1024000 --libre-docker-ko 17408000 --total-docker-ko 30720000 --meme-disque
contient "F4 le remplissage est la cause" "rempli à 97 % après"
attendu 0 "F5 deux disques : chacun son besoin" outil hub place --base-ko 1024000 \
	--libre-docker-ko 40960000 --total-docker-ko 61440000 --libre-sauvegardes-ko 14336000 --total-sauvegardes-ko 30720000
contient "F5 besoin côté Docker : 5 × 1 000 + 9 000 = 14 000 Mo" "Disque de Docker : libre 40000 Mo, besoin 14000 Mo"
contient "F5 besoin côté sauvegardes : 2 000 Mo" "Disque des sauvegardes : libre 14000 Mo, besoin 2000 Mo"
attendu 1 "F6 deux disques, sauvegardes trop petites : insuffisant" outil hub place --base-ko 1024000 \
	--libre-docker-ko 40960000 --total-docker-ko 61440000 --libre-sauvegardes-ko 1024000 --total-sauvegardes-ko 30720000
printf 'actif=oui\nfacteur_docker=3\nreserve_mo=1000\nseuil_disque_pct=95\n' >"$T/b/reglages.conf"
attendu 0 "F7 les réglages changent la règle" outil hub place \
	--base-ko 1024000 --libre-docker-ko 15360000 --total-docker-ko 61440000 --meme-disque
contient "F7 besoin : (3 + 2) × 1 000 + 1 000 = 6 000 Mo" "besoin 6000 Mo"
# F8 : un seul disque vu par deux points de montage (constaté à la répétition de la bascule :
# /var/lib/docker et le dossier du hub sur le même /dev/vda). Les deux besoins s'ajoutent.
# Faux « df » : même disque de 30 000 Mo, 15 000 Mo libres, monté en deux endroits.
mkdir "$T/fauxdf" "$T/docker-essai" "$T/sauvegardes-essai"
cat >"$T/fauxdf/df" <<'FAUX'
#!/bin/sh
# Faux df de l'essai : « df -Pk DOSSIER ».
case "$2" in
	*/docker-essai) disque=${FAUX_DF_DOCKER:-/dev/faux1} montage=/var/lib/docker ;;
	*) disque=/dev/faux1 montage=/ ;;
esac
echo "Filesystem 1024-blocks Used Available Capacity Mounted on"
echo "$disque 30720000 15360000 15360000 50% $montage"
FAUX
chmod 755 "$T/fauxdf/df"
outil_fauxdf() { PATH=$T/fauxdf:$PATH PGUSER=lecteur PGDATABASE=hub sh "$OUTIL" --dossier "$T/b" "$@"; }
printf 'actif=oui\nseuil_disque_pct=99\n' >"$T/b/reglages.conf"
# Besoin : 5 000 + 9 000 côté Docker, 2 000 côté sauvegardes : 16 000 Mo pour 15 000 Mo libres.
attendu 1 "F8 même disque monté en deux endroits : les besoins s'ajoutent, insuffisant (code 1)" outil_fauxdf place \
	--base-ko 1024000 --dossier-docker "$T/docker-essai" --dossier-sauvegardes "$T/sauvegardes-essai"
contient "F8 un seul disque est annoncé" "Disque unique : libre 15000 Mo, besoin 16000 Mo"
contient "F8 consigne : ne pas commencer" "Ne pas commencer"
FAUX_DF_DOCKER=/dev/faux2
export FAUX_DF_DOCKER
attendu 0 "F9 deux disques différents : chacun son besoin, suffisant" outil_fauxdf place \
	--base-ko 1024000 --dossier-docker "$T/docker-essai" --dossier-sauvegardes "$T/sauvegardes-essai"
contient "F9 besoin côté Docker seul" "Disque de Docker : libre 15000 Mo, besoin 14000 Mo"
unset FAUX_DF_DOCKER
printf 'actif=oui\n' >"$T/b/reglages.conf"

# ---------- G. purge à borne stricte (182 jours, jamais 183) ----------
nom_date() { date -u -d "$1" +releve-%Y%m%dT%H%M%SZ-vieux.txt; }
VIEUX=$(nom_date '183 days ago')
LIMITE=$(nom_date '182 days ago 1 hour ago')
JEUNE=$(nom_date '181 days ago 23 hours ago')
for f in "$VIEUX" "$LIMITE" "$JEUNE"; do cp "$AVANT" "$T/b/releves/$f"; touch "$T/b/releves/$f"; done
echo "pas un relevé" >"$T/b/releves/notes.txt"
nb_releves() { find "$T/b/releves" -type f | wc -l | tr -d ' '; }
AVANT_PURGE=$(nb_releves)
attendu 0 "G1 purge sans --appliquer" outil hub purge
contient "G1 les deux relevés trop vieux sont annoncés" "2 relevé(s) à supprimer"
[ "$(nb_releves)" = "$AVANT_PURGE" ] && ok "G1 rien n'a été supprimé" || rate "G1 rien n'a été supprimé"
attendu 0 "G2 « reglages » signale les relevés qui dépassent" outil hub reglages
contient "G2 le nombre est donné" "2 relevé(s) dépassent la conservation"
attendu 0 "G3 purge --appliquer" outil hub purge --appliquer
[ ! -e "$T/b/releves/$VIEUX" ] && [ ! -e "$T/b/releves/$LIMITE" ] && ok "G3 les relevés de plus de 182 jours sont supprimés (même d'une heure)" || rate "G3 les relevés de plus de 182 jours sont supprimés"
[ -e "$T/b/releves/$JEUNE" ] && [ -e "$AVANT" ] && ok "G3 les relevés plus récents sont gardés" || rate "G3 les relevés plus récents sont gardés"
[ -e "$T/b/releves/notes.txt" ] && ok "G3 un fichier qui n'est pas un relevé n'est pas touché" || rate "G3 un fichier qui n'est pas un relevé n'est pas touché"
cp "$AVANT" "$T/b/releves/$VIEUX"
sleep 1
attendu 0 "G4 un relevé gardé (--appliquer) purge d'abord les trop vieux" outil hub releve --etiquette purge --appliquer
[ ! -e "$T/b/releves/$VIEUX" ] && ok "G4 le relevé trop vieux a disparu" || rate "G4 le relevé trop vieux a disparu"

# ---------- I. option --docker (faux « docker » : la commande demandée est lancée ici) ----------
# Constaté à la répétition de la bascule : « controle-bascule.sh --docker releve » prenait « releve »
# pour le nom du service, ne trouvait plus de commande et n'affichait que l'aide.
mkdir "$T/bin"
cat >"$T/bin/docker" <<'FAUX'
#!/bin/sh
# Faux docker de l'essai : « docker compose exec -T -e VAR=VALEUR SERVICE commande… ».
[ "${1:-}" = compose ] && [ "${2:-}" = exec ] || exit 64
shift 2
while [ $# -gt 0 ]; do
	case "$1" in
		-T) shift ;;
		-e) export "${2?}"; shift 2 ;;
		*) break ;;
	esac
done
echo "$1" >>"$FAUX_DOCKER_SERVICES"
shift
exec "$@"
FAUX
chmod 755 "$T/bin/docker"
FAUX_DOCKER_SERVICES=$T/services-demandes.txt
export FAUX_DOCKER_SERVICES
admin postgres -c "CREATE ROLE hub LOGIN" -c "GRANT pg_read_all_data TO hub"
outil_docker() { PATH=$T/bin:$PATH sh "$OUTIL" --dossier "$T/b" "$@"; }
attendu 0 "I1 « --docker » avant la commande : le relevé est fait" outil_docker --docker releve --etiquette docker
contient "I1 le relevé sort à l'écran" "^table stream_qc lignes 7500 empreinte [0-9a-f]\{64\} "
[ "$(tail -n 1 "$FAUX_DOCKER_SERVICES")" = db ] && ok "I1 service par défaut : db" || rate "I1 service par défaut : db"
attendu 0 "I2 « --docker » après la commande" outil_docker etat --docker
contient "I2 l'état est lu" "version 67"
attendu 0 "I3 service nommé avant la commande" outil_docker --docker base_bis etat
[ "$(tail -n 1 "$FAUX_DOCKER_SERVICES")" = base_bis ] && ok "I3 le service demandé est base_bis" || rate "I3 le service demandé est base_bis"
attendu 0 "I4 service nommé après la commande" outil_docker etat --docker base_ter
[ "$(tail -n 1 "$FAUX_DOCKER_SERVICES")" = base_ter ] && ok "I4 le service demandé est base_ter" || rate "I4 le service demandé est base_ter"
attendu 2 "I5 nom de service hors format : refusé" outil_docker etat --docker 'db;rm'

# ---------- H. aucun secret, et la base n'a pas été écrite ----------
if grep -r -q -e "$SECRET" -e "$ADRESSE" "$T/sorties" "$T/b"; then
	rate "H1 ni mot de passe ni adresse dans les sorties et les relevés"
else
	ok "H1 ni mot de passe ni adresse dans les sorties et les relevés"
fi
if grep -r -q -E 'FAB[0-9]|fabrique[0-9]' "$T/sorties" "$T/b"; then
	rate "H2 aucune donnée de ligne (nom de base, compte) dans les sorties et les relevés"
else
	ok "H2 aucune donnée de ligne (nom de base, compte) dans les sorties et les relevés"
fi
attendu 0 "H3 la base de départ n'a pas bougé : relevé final" outil hub releve --etiquette final --appliquer
attendu 0 "H3 identique au premier relevé" outil hub comparer "$AVANT" "$(ls "$T/b/releves"/releve-*-final.txt)"
contient "H3 aucun écart, même prévu" " 0 écarts prévus, 0 écarts inattendus"
S=$T/sorties/ecriture.txt
if PGUSER=lecteur psql -X -q -d hub -c "UPDATE bases SET identifier = 'x'" >"$S" 2>&1; then
	rate "H4 le compte de l'outil ne peut pas écrire (contrôle de l'essai lui-même)"
else
	ok "H4 le compte de l'outil ne peut pas écrire (contrôle de l'essai lui-même)"
fi

echo
echo "$NB vérifications, $ECHECS en échec."
[ "$ECHECS" -eq 0 ]
