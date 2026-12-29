#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Contrôles autour de la bascule du hub (deploy/bascule/README.md) : place disque, nombre
# de lignes et empreinte de chaque table avant et après, comparaison de deux relevés.
#
# PAR DÉFAUT L'OUTIL NE FAIT QUE LIRE ET RAPPORTER. Il n'écrit un fichier (un relevé, ou la
# purge des vieux relevés) qu'avec l'option --appliquer. Il n'écrit jamais dans la base : chaque
# session est ouverte en lecture seule. Il ne lance rien, n'arrête rien, ne migre rien.
#
# ÉTEINT PAR DÉFAUT : sans « actif=oui » dans <dossier>/reglages.conf, il refuse de travailler.
# Ce fichier s'écrit depuis le back-office du hub C (Secours › État et contrôles, bloc Contrôle de bascule) ou à la main.
#
#   controle-bascule.sh reglages                       réglages en vigueur
#   controle-bascule.sh etat [--migrations DOSSIER]    version de PostgreSQL et du schéma
#   controle-bascule.sh place                          place disque : suffisante ou non
#   controle-bascule.sh releve [--etiquette NOM] [--colonnes-de RELEVÉ] [--appliquer]
#   controle-bascule.sh comparer RELEVÉ_AVANT RELEVÉ_APRÈS
#   controle-bascule.sh empreinte FICHIER...           SHA-256 et taille de fichiers (copies)
#   controle-bascule.sh purge [--appliquer]            relevés plus vieux que la conservation
#
# Options communes :
#   --dossier D          dossier des réglages et des relevés (défaut : $BASCULE_DIR, sinon data/bascule)
#   --docker [SERVICE]   passer par « docker compose exec -T SERVICE psql -U hub -d hub » (défaut : db)
#                        (avant ou après la commande ; un service qui porte le nom d'une commande
#                        se donne après la commande)
#   --base NOM           nom de la base en accès direct (sinon PGDATABASE ; PGHOST, PGPORT, PGUSER
#                        et PGPASSFILE comme pour psql ; aucun mot de passe en argument)
# Options de « place » (répétition, sans toucher la machine) :
#   --base-ko N  --libre-docker-ko N  --total-docker-ko N  --libre-sauvegardes-ko N
#   --total-sauvegardes-ko N  --meme-disque  --dossier-docker D  --dossier-sauvegardes D
#
# Sorties : noms de tables, noms de colonnes, nombres et empreintes SHA-256. Jamais une ligne
# de données, jamais un mot de passe.
# Codes de sortie : 0 conforme ; 1 écart ou place insuffisante ; 2 erreur d'usage ou de réglage ;
# 3 outil éteint.
set -eu
LC_ALL=C
export LC_ALL
umask 077

moi=controle-bascule
mourir() {
	echo "$moi : $*" >&2
	exit 2
}

# ---------- réglages ----------
# Valeurs par défaut = choix recommandés (les mêmes que le hub C, src/bascule.h).
R_actif=non
R_facteur_docker=5
R_facteur_sauvegardes=2
R_reserve_mo=9000
R_seuil_disque_pct=90
R_conservation_jours=182
R_lignes_max_empreinte=0
R_tables_prevues=_sqlx_migrations

# Chiffres seulement, 12 au plus, sans zéro de tête (il serait lu en octal dans les calculs).
est_nombre() {
	case "$1" in '' | *[!0-9]* | 0?*) return 1 ;; esac
	[ "${#1}" -le 12 ]
}
dans_bornes() { # valeur min max
	est_nombre "$1" && [ "$1" -ge "$2" ] && [ "$1" -le "$3" ]
}
nom_sql() { # [a-z_][a-z0-9_]{0,62}
	case "$1" in '' | [!a-z_]* | *[!a-z0-9_]*) return 1 ;; esac
	[ "${#1}" -le 63 ]
}
liste_noms() { # noms séparés par des virgules, 32 au plus ; vide permis
	[ -z "$1" ] && return 0
	case "$1" in ,* | *, | *,,*) return 1 ;; esac
	_n=0
	_reste=$1
	while [ -n "$_reste" ]; do
		_un=${_reste%%,*}
		nom_sql "$_un" || return 1
		_n=$((_n + 1))
		case "$_reste" in *,*) _reste=${_reste#*,} ;; *) _reste= ;; esac
	done
	[ "$_n" -le 32 ]
}

lire_reglages() {
	f=$DOSSIER/reglages.conf
	[ -e "$f" ] || return 0
	[ -f "$f" ] || mourir "$f n'est pas un fichier ordinaire"
	taille=$(wc -c <"$f")
	[ "$taille" -le 4096 ] || mourir "$f dépasse 4096 octets"
	[ "$(tr -d '\000\r' <"$f" | wc -c)" -eq "$taille" ] || mourir "$f : octet nul ou retour chariot"
	while IFS= read -r ligne || [ -n "$ligne" ]; do
		case "$ligne" in '' | '#'*) continue ;; esac
		case "$ligne" in *=*) ;; *) mourir "$f : ligne sans « = »" ;; esac
		cle=${ligne%%=*}
		val=${ligne#*=}
		case "$cle" in
			actif)
				case "$val" in oui | non) R_actif=$val ;; *) mourir "$f : actif doit valoir oui ou non" ;; esac ;;
			facteur_docker)
				dans_bornes "$val" 1 20 || mourir "$f : facteur_docker hors de 1 à 20"
				R_facteur_docker=$val ;;
			facteur_sauvegardes)
				dans_bornes "$val" 1 20 || mourir "$f : facteur_sauvegardes hors de 1 à 20"
				R_facteur_sauvegardes=$val ;;
			reserve_mo)
				dans_bornes "$val" 0 1048576 || mourir "$f : reserve_mo hors de 0 à 1048576"
				R_reserve_mo=$val ;;
			seuil_disque_pct)
				dans_bornes "$val" 50 99 || mourir "$f : seuil_disque_pct hors de 50 à 99"
				R_seuil_disque_pct=$val ;;
			conservation_jours)
				dans_bornes "$val" 1 182 || mourir "$f : conservation_jours hors de 1 à 182 (6 mois au plus)"
				R_conservation_jours=$val ;;
			lignes_max_empreinte)
				dans_bornes "$val" 0 999999999999 || mourir "$f : lignes_max_empreinte hors bornes"
				R_lignes_max_empreinte=$val ;;
			tables_prevues)
				liste_noms "$val" || mourir "$f : tables_prevues doit être une liste de noms de tables"
				R_tables_prevues=$val ;;
			*) mourir "$f : clé inconnue" ;;
		esac
	done <"$f"
}

exiger_actif() {
	[ "$R_actif" = oui ] && return 0
	echo "$moi : contrôle de bascule éteint. Rien n'a été lu ni écrit." >&2
	echo "Pour l'allumer : back-office du hub C, Secours › État et contrôles, bloc Contrôle de bascule ; ou écrire « actif=oui » dans $DOSSIER/reglages.conf." >&2
	exit 3
}

# ---------- accès à la base, toujours en lecture seule ----------
MODE_DOCKER=0
SERVICE=db
# Réglages de session fixés par l'outil : une date, un nombre ou des octets s'écrivent de la même
# façon quels que soient les réglages du serveur ou de la base (fuseau horaire, style des dates…).
# Sans cela, les mêmes données donnent deux empreintes différentes dès que la base d'après n'a
# pas le fuseau de la base d'avant (base 17 en Europe/Paris, base 19 neuve en Etc/UTC).
OPTIONS_SESSION='-c default_transaction_read_only=on -c TimeZone=UTC -c DateStyle=ISO,YMD -c IntervalStyle=postgres -c extra_float_digits=1 -c bytea_output=hex'
sql() { # script psql sur l'entrée standard
	if [ "$MODE_DOCKER" = 1 ]; then
		docker compose exec -T -e PGOPTIONS="$OPTIONS_SESSION" "$SERVICE" \
			psql -U hub -d hub -X -q -A -t -v ON_ERROR_STOP=1 -f -
	else
		PGOPTIONS="$OPTIONS_SESSION" psql -X -q -A -t -v ON_ERROR_STOP=1 -f -
	fi
}

maintenant_utc() { date -u +%Y%m%dT%H%M%SZ; }

# ---------- reglages ----------
cmd_reglages() {
	cat <<EOF
dossier                $DOSSIER
actif                  $R_actif
facteur_docker         $R_facteur_docker   (fois la taille de la base, côté Docker)
facteur_sauvegardes    $R_facteur_sauvegardes   (fois la taille de la base, côté sauvegardes)
reserve_mo             $R_reserve_mo
seuil_disque_pct       $R_seuil_disque_pct
conservation_jours     $R_conservation_jours
lignes_max_empreinte   $R_lignes_max_empreinte   (0 : toutes les tables)
tables_prevues         $R_tables_prevues
EOF
	depasses=$(lister_perimes | wc -l)
	[ "$depasses" -eq 0 ] || echo "ATTENTION : $depasses relevé(s) dépassent la conservation (purge --appliquer)."
}

# ---------- etat ----------
cmd_etat() {
	exiger_actif
	sortie=$(sql <<'EOF'
SELECT 'postgresql', current_setting('server_version_num');
SELECT 'tables', count(*) FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
 WHERE n.nspname = 'public' AND c.relkind = 'r';
SELECT 'journal_migrations', (to_regclass('public._sqlx_migrations') IS NOT NULL)::int;
EOF
	) || mourir "lecture de la base impossible"
	echo "$sortie" | awk -F'|' '
		$1 == "postgresql" { printf "PostgreSQL : %d.%d\n", int($2 / 10000), $2 % 10000 }
		$1 == "tables" { print "Tables : " $2 }'
	case "$sortie" in *'journal_migrations|1'*) ;; *)
		echo "Schéma : aucune migration enregistrée (base vide ou étrangère au hub)."
		return 0 ;;
	esac
	mig=$(sql <<'EOF'
SELECT version, success::int, encode(checksum, 'hex') FROM _sqlx_migrations ORDER BY version;
EOF
	) || mourir "lecture des migrations impossible"
	echo "$mig" | awk -F'|' '
		{ n++; if ($2 == 1) { if ($1 > haut) haut = $1 } else echecs = echecs " " $1 }
		END {
			print "Schéma : version " haut + 0 " (" n + 0 " migrations enregistrées)"
			if (echecs != "") { print "MIGRATION EN ÉCHEC :" echecs; exit 1 }
		}' || return 1
	[ -n "$MIGRATIONS" ] || return 0
	[ -d "$MIGRATIONS" ] || mourir "dossier de migrations introuvable"
	ecart=0
	for fichier in "$MIGRATIONS"/[0-9]*.sql; do
		[ -f "$fichier" ] || continue
		nom=$(basename "$fichier" .sql)
		ver=$(echo "${nom%%_*}" | sed 's/^0*//')
		est_nombre "$ver" || continue
		somme=$(sha384sum <"$fichier" | cut -d' ' -f1)
		enreg=$(echo "$mig" | awk -F'|' -v v="$ver" '$1 == v { print $3 }')
		if [ -z "$enreg" ]; then
			echo "migration $ver : pas encore appliquée"
		elif [ "$enreg" != "$somme" ]; then
			echo "migration $ver : EMPREINTE DIFFÉRENTE du fichier (le hub refuserait cette base)"
			ecart=1
		fi
	done
	inconnues=$(echo "$mig" | awk -F'|' '{ print $1 }' | while read -r v; do
		trouve=0
		for fichier in "$MIGRATIONS"/[0-9]*.sql; do
			nom=$(basename "$fichier" .sql)
			[ "$(echo "${nom%%_*}" | sed 's/^0*//')" = "$v" ] && trouve=1 && break
		done
		[ "$trouve" = 1 ] || printf ' %s' "$v"
	done)
	if [ -n "$inconnues" ]; then
		echo "MIGRATION APPLIQUÉE MAIS ABSENTE du dossier :$inconnues (le hub refuserait cette base)"
		ecart=1
	fi
	[ "$ecart" = 0 ] && echo "Migrations : les empreintes enregistrées sont celles des fichiers."
	return "$ecart"
}

# ---------- place ----------
df_ko() { # dossier → « libre total montage disque »
	df -Pk "$1" | awk 'NR == 2 { print $4, $2, $6, $1 }'
}
verdict_disque() { # nom libre total besoin
	awk -v nom="$1" -v libre="$2" -v total="$3" -v besoin="$4" -v seuil="$R_seuil_disque_pct" 'BEGIN {
		apres = (total > 0) ? 100 * (total - libre + besoin) / total : 100
		ok = (libre >= besoin && apres <= seuil)
		printf "%s : libre %d Mo, besoin %d Mo, disque rempli à %.0f %% après (seuil %d %%) : %s\n",
			nom, libre / 1024, besoin / 1024, apres, seuil, ok ? "suffisant" : "INSUFFISANT"
		exit ok ? 0 : 1
	}'
}
cmd_place() {
	exiger_actif
	if [ -z "$P_base_ko" ]; then
		P_base_ko=$(echo "SELECT pg_database_size(current_database()) / 1024;" | sql) ||
			mourir "taille de la base illisible"
	fi
	est_nombre "$P_base_ko" || mourir "taille de la base illisible"
	if [ -z "$P_libre_docker" ]; then
		# shellcheck disable=SC2046
		set -- $(df_ko "$P_dossier_docker")
		P_libre_docker=$1 P_total_docker=$2 mont_docker=$3 disque_docker=$4
	else
		mont_docker=docker disque_docker=docker
	fi
	if [ -z "$P_libre_sauv" ]; then
		# shellcheck disable=SC2046
		set -- $(df_ko "$P_dossier_sauv")
		P_libre_sauv=$1 P_total_sauv=$2 mont_sauv=$3 disque_sauv=$4
	else
		mont_sauv=sauvegardes disque_sauv=sauvegardes
	fi
	for v in "$P_libre_docker" "$P_total_docker" "$P_libre_sauv" "$P_total_sauv"; do
		est_nombre "$v" || mourir "place disque illisible"
	done
	# Même disque : même point de montage, ou même disque monté en deux endroits (les deux besoins
	# s'ajoutent alors, sinon chacun serait jugé seul sur la même place libre).
	[ "$mont_docker" = "$mont_sauv" ] && P_meme=1
	[ "$disque_docker" = "$disque_sauv" ] && P_meme=1
	besoin_docker=$((P_base_ko * R_facteur_docker + R_reserve_mo * 1024))
	besoin_sauv=$((P_base_ko * R_facteur_sauvegardes))
	echo "Base : $((P_base_ko / 1024)) Mo"
	echo "Règle : Docker $R_facteur_docker × base + $R_reserve_mo Mo ; sauvegardes $R_facteur_sauvegardes × base"
	rc=0
	if [ "$P_meme" = 1 ]; then
		verdict_disque "Disque unique" "$P_libre_docker" "$P_total_docker" $((besoin_docker + besoin_sauv)) || rc=1
	else
		verdict_disque "Disque de Docker" "$P_libre_docker" "$P_total_docker" "$besoin_docker" || rc=1
		verdict_disque "Disque des sauvegardes" "$P_libre_sauv" "$P_total_sauv" "$besoin_sauv" || rc=1
	fi
	if [ "$rc" = 0 ]; then echo "Place : suffisante."; else echo "Place : INSUFFISANTE. Ne pas commencer."; fi
	return "$rc"
}

# ---------- releve ----------
# Colonnes d'un relevé antérieur, pour ne comparer que ce qui existait avant (une migration qui
# ajoute une colonne ne change pas l'empreinte des colonnes d'avant).
colonnes_de() { # relevé table → liste, ou rien
	awk -v t="$2" '$1 == "table" && $2 == t { print $8 }' "$1"
}
cmd_releve() {
	exiger_actif
	case "$ETIQUETTE" in '' | *[!a-z0-9-]*) mourir "étiquette : lettres minuscules, chiffres et tirets" ;; esac
	[ "${#ETIQUETTE}" -le 32 ] || mourir "étiquette trop longue (32 caractères au plus)"
	if [ -n "$COLONNES_DE" ]; then
		[ -f "$COLONNES_DE" ] || mourir "relevé de référence introuvable"
		verifier_releve "$COLONNES_DE"
	fi
	meta=$(sql <<'EOF'
BEGIN TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY;
SELECT 'P', current_setting('server_version_num');
SELECT 'B', pg_database_size(current_database()) / 1024;
SELECT 'J', (to_regclass('public._sqlx_migrations') IS NOT NULL)::int;
SELECT 'T', c.relname, string_agg(a.attname, ',' ORDER BY a.attnum)
  FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
  JOIN pg_attribute a ON a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped
 WHERE n.nspname = 'public' AND c.relkind = 'r'
 GROUP BY c.relname ORDER BY c.relname;
COMMIT;
EOF
	) || mourir "lecture de la base impossible"
	pgver=$(echo "$meta" | awk -F'|' '$1 == "P" { print $2 }')
	base_ko=$(echo "$meta" | awk -F'|' '$1 == "B" { print $2 }')
	journal=$(echo "$meta" | awk -F'|' '$1 == "J" { print $2 }')
	tables=$(echo "$meta" | awk -F'|' '$1 == "T" { print $2 "|" $3 }')
	# Chaque nom vient du catalogue : refusé s'il sort de [a-z_][a-z0-9_]*, plutôt que cité au hasard.
	script="BEGIN TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY;"
	if [ "$journal" = 1 ]; then
		script="$script
SELECT 'S', COALESCE(max(version), 0) FROM _sqlx_migrations WHERE success;
SELECT 'M', version, substr(encode(checksum, 'hex'), 1, 16) FROM _sqlx_migrations ORDER BY version;"
	fi
	plan=
	for ligne in $tables; do
		t=${ligne%%|*}
		cols=${ligne#*|}
		nom_sql "$t" || mourir "nom de table hors du format attendu"
		liste_noms "$cols" 2>/dev/null || {
			# plus de 32 colonnes : vérifier nom par nom
			for c in $(echo "$cols" | tr ',' ' '); do nom_sql "$c" || mourir "nom de colonne hors du format attendu"; done
		}
		choisies=$cols
		ajoutees=-
		if [ -n "$COLONNES_DE" ]; then
			avant=$(colonnes_de "$COLONNES_DE" "$t")
			if [ -n "$avant" ]; then
				manque=0
				for c in $(echo "$avant" | tr ',' ' '); do
					case ",$cols," in *",$c,"*) ;; *) manque=1 ;; esac
				done
				if [ "$manque" = 0 ]; then
					choisies=$avant
					ajoutees=
					for c in $(echo "$cols" | tr ',' ' '); do
						case ",$avant," in *",$c,"*) ;; *) ajoutees="$ajoutees${ajoutees:+,}$c" ;; esac
					done
					[ -n "$ajoutees" ] || ajoutees=-
				fi
			fi
		fi
		plan="$plan $t|$choisies|$ajoutees"
		script="$script
SELECT 'L', '$t', count(*) FROM public.\"$t\";"
	done
	script="$script
COMMIT;"
	comptes=$(echo "$script" | sql) || mourir "comptage impossible"
	schema=$(echo "$comptes" | awk -F'|' '$1 == "S" { print $2 }')
	[ -n "$schema" ] || schema=0

	script="BEGIN TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY;"
	for entree in $plan; do
		t=${entree%%|*}
		reste=${entree#*|}
		choisies=${reste%%|*}
		n=$(echo "$comptes" | awk -F'|' -v t="$t" '$1 == "L" && $2 == t { print $3 }')
		if [ "$R_lignes_max_empreinte" -gt 0 ] && [ "$n" -gt "$R_lignes_max_empreinte" ]; then
			continue
		fi
		citees=$(echo "$choisies" | sed 's/,/","/g')
		script="$script
\\o | sha256sum | sed 's/ .*//;s/^/E|$t|/'
COPY (SELECT \"$citees\" FROM public.\"$t\" ORDER BY ROW(\"$citees\")::text COLLATE \"C\") TO STDOUT;
\\o"
	done
	script="$script
COMMIT;"
	empreintes=$(echo "$script" | sql) || mourir "calcul des empreintes impossible"

	releve=$(
		echo "releve-bascule 1"
		echo "date_utc $(maintenant_utc)"
		echo "etiquette $ETIQUETTE"
		echo "postgresql $pgver"
		echo "schema $schema"
		echo "base_ko $base_ko"
		echo "$comptes" | awk -F'|' '$1 == "M" { print "migration", $2, $3 }'
		nt=0
		for entree in $plan; do
			t=${entree%%|*}
			reste=${entree#*|}
			choisies=${reste%%|*}
			ajoutees=${reste#*|}
			n=$(echo "$comptes" | awk -F'|' -v t="$t" '$1 == "L" && $2 == t { print $3 }')
			e=$(echo "$empreintes" | awk -F'|' -v t="$t" '$1 == "E" && $2 == t { print $3 }')
			[ -n "$e" ] || e=-
			echo "table $t lignes $n empreinte $e colonnes $choisies ajoutees $ajoutees"
			nt=$((nt + 1))
		done
		echo "fin $nt"
	)
	if [ "$APPLIQUER" = 1 ]; then
		purger 1
		mkdir -p "$DOSSIER/releves"
		cible="$DOSSIER/releves/releve-$(maintenant_utc)-$ETIQUETTE.txt"
		[ ! -e "$cible" ] || mourir "un relevé porte déjà ce nom : attendre une seconde"
		echo "$releve" >"$cible.tmp"
		mv "$cible.tmp" "$cible"
		echo "Relevé écrit : $cible"
		echo "$releve" | awk '$1 == "table" { n++; l += $4; if ($6 == "-") s++ }
			END { printf "%d tables, %d lignes, %d sans empreinte\n", n, l, s }'
	else
		echo "$releve"
		echo "$moi : rien n'a été écrit (ajouter --appliquer pour garder ce relevé)." >&2
	fi
}

# ---------- comparer ----------
verifier_releve() {
	[ -f "$1" ] || mourir "relevé introuvable : $1"
	awk 'NR == 1 && $0 != "releve-bascule 1" { exit 1 }
	     $1 == "table" { if (NF != 10) exit 1; n++ }
	     $1 == "fin" { fin = 1; if ($2 != n) exit 1 }
	     END { if (!fin) exit 1 }' "$1" || mourir "relevé illisible ou incomplet : $1"
}
cmd_comparer() {
	exiger_actif
	verifier_releve "$1"
	verifier_releve "$2"
	awk -v prevues="$R_tables_prevues" '
	BEGIN { np = split(prevues, p, ","); for (i = 1; i <= np; i++) prevue[p[i]] = 1 }
	FNR == 1 { fichier++ }
	$1 == "postgresql" { pg[fichier] = $2 }
	$1 == "schema" { sch[fichier] = $2 }
	$1 == "etiquette" { eti[fichier] = $2 }
	$1 == "table" {
		vu[$2] = 1; la[fichier, $2] = $4; em[fichier, $2] = $6; co[fichier, $2] = $8; aj[fichier, $2] = $10
		ici[fichier, $2] = 1
	}
	function ecart(t, texte) {
		if (t in prevue) { nprev++; print "  prévu      " t " : " texte }
		else { ninat++; print "  INATTENDU  " t " : " texte }
	}
	END {
		printf "Avant : %s, PostgreSQL %d, schéma %s\n", eti[1], int(pg[1] / 10000), sch[1]
		printf "Après : %s, PostgreSQL %d, schéma %s\n", eti[2], int(pg[2] / 10000), sch[2]
		n = 0
		for (t in vu) noms[++n] = t
		for (i = 1; i <= n; i++) for (j = i + 1; j <= n; j++) if (noms[j] < noms[i]) { x = noms[i]; noms[i] = noms[j]; noms[j] = x }
		for (i = 1; i <= n; i++) {
			t = noms[i]
			# Table créée par une migration et encore vide : rien ne peut y être perdu, elle est annoncée.
			# Une table nouvelle qui contient déjà des lignes reste un écart.
			if (!((1, t) in ici) && la[2, t] == 0) { print "  table ajoutée  " t " : vide (créée par une migration)"; continue }
			# Seule exception connue : la migration 0200 pose elle-même la ligne unique des réglages de l'"'"'assistant.
			if (!((1, t) in ici) && t == "ai_reglages" && la[2, t] == 1 && sch[1] + 0 < 200 && sch[2] + 0 >= 200) { print "  table ajoutée  " t " : 1 ligne de réglages (posée par la migration 0200)"; continue }
			if (!((1, t) in ici)) { ecart(t, "table nouvelle (" la[2, t] " lignes)"); continue }
			if (!((2, t) in ici)) { ecart(t, "table disparue (" la[1, t] " lignes avant)"); continue }
			lignes += la[1, t]
			if (la[1, t] != la[2, t]) { ecart(t, "lignes " la[1, t] " → " la[2, t]); continue }
			if (co[1, t] != co[2, t]) { ecart(t, "colonnes différentes, empreintes non comparables"); continue }
			if (em[1, t] == "-" || em[2, t] == "-") { nsans++; print "  sans empreinte  " t " : " la[1, t] " lignes des deux côtés"; continue }
			if (em[1, t] != em[2, t]) { ecart(t, "même nombre de lignes, contenu différent"); continue }
			nident++
			if (aj[2, t] != "-") print "  colonnes ajoutées  " t " : " aj[2, t] " (colonnes d'"'"'avant identiques)"
		}
		printf "%d tables comparées, %d lignes : %d identiques, %d sans empreinte, %d écarts prévus, %d écarts inattendus\n", n, lignes, nident, nsans + 0, nprev + 0, ninat + 0
		if (ninat > 0) { print "RÉSULTAT : ÉCART. Ne pas continuer : retour arrière."; exit 1 }
		print "RÉSULTAT : conforme."
	}' "$1" "$2"
}

# ---------- empreinte ----------
cmd_empreinte() {
	exiger_actif
	[ $# -ge 1 ] || mourir "empreinte : donner au moins un fichier"
	for f in "$@"; do
		[ -f "$f" ] || mourir "fichier introuvable : $(basename "$f")"
		printf '%s  %s octets  %s\n' "$(sha256sum <"$f" | cut -d' ' -f1)" "$(wc -c <"$f" | tr -d ' ')" "$(basename "$f")"
	done
}

# ---------- purge (borne stricte : plus vieux que conservation_jours, à la seconde) ----------
# L'âge se lit dans le nom du relevé (date UTC de sa création), pas dans la date du fichier, qu'une
# copie peut changer.
lister_perimes() {
	[ -d "$DOSSIER/releves" ] || return 0
	# shellcheck disable=SC2012
	ls "$DOSSIER/releves" 2>/dev/null | awk -v now="$(date -u +%Y%m%d%H%M%S)" -v jours="$R_conservation_jours" '
	function jour(a, m, j) { if (m <= 2) { a--; m += 12 }
		return 365 * a + int(a / 4) - int(a / 100) + int(a / 400) + int((153 * (m - 3) + 2) / 5) + j }
	function secondes(s) { return jour(substr(s, 1, 4) + 0, substr(s, 5, 2) + 0, substr(s, 7, 2) + 0) * 86400 \
		+ substr(s, 9, 2) * 3600 + substr(s, 11, 2) * 60 + substr(s, 13, 2) }
	length($0) >= 29 && length($0) < 96 && substr($0, 1, 7) == "releve-" && substr($0, 16, 1) == "T" \
		&& substr($0, 23, 2) == "Z-" && substr($0, 8, 8) ~ /^[0-9]+$/ && substr($0, 17, 6) ~ /^[0-9]+$/ \
		&& substr($0, 25) ~ /^[a-z0-9-]+\.txt$/ {
		d = substr($0, 8, 8) substr($0, 17, 6)
		if (secondes(now) - secondes(d) > jours * 86400) print
	}'
}
purger() { # 1 : supprimer ; 0 : seulement lister
	lister_perimes | while IFS= read -r nom; do
		if [ "$1" = 1 ]; then
			rm -f -- "$DOSSIER/releves/$nom"
			echo "supprimé : $nom"
		else
			echo "à supprimer : $nom"
		fi
	done
}
cmd_purge() {
	exiger_actif
	echo "Conservation : $R_conservation_jours jours."
	n=$(lister_perimes | wc -l | tr -d ' ')
	purger "$APPLIQUER"
	if [ "$APPLIQUER" = 1 ]; then
		echo "$n relevé(s) supprimé(s)."
	else
		echo "$n relevé(s) à supprimer. Rien n'a été supprimé (ajouter --appliquer)."
	fi
}

# ---------- arguments ----------
aide() { sed -n '4,37p' "$0" | sed 's/^# \{0,1\}//'; }
[ $# -ge 1 ] || { aide; exit 2; }
CMD=
DOSSIER=${BASCULE_DIR:-data/bascule}
APPLIQUER=0
ETIQUETTE=releve
COLONNES_DE=
MIGRATIONS=
P_base_ko=''
P_libre_docker=''
P_total_docker=''
P_libre_sauv=''
P_total_sauv=''
P_meme=0
P_dossier_docker=.
P_dossier_sauv=.
[ -d /var/lib/docker ] && P_dossier_docker=/var/lib/docker
[ -d backups ] && P_dossier_sauv=backups
ARGS=
besoin_valeur() { [ $# -ge 2 ] || mourir "$1 demande une valeur"; }
while [ $# -gt 0 ]; do
	case "$1" in
		--appliquer) APPLIQUER=1 ;;
		--dossier) besoin_valeur "$@"; DOSSIER=$2; shift ;;
		--docker)
			MODE_DOCKER=1
			# Le mot suivant est le nom du service, sauf si c'est la commande elle-même
			# (« --docker releve ») : sans cela la commande était prise pour le service.
			case "${2:-}" in
				'' | -*) ;;
				reglages | etat | place | releve | comparer | empreinte | purge)
					[ -z "$CMD" ] || { SERVICE=$2; shift; } ;;
				*) nom_sql "$2" || mourir "nom de service refusé"; SERVICE=$2; shift ;;
			esac ;;
		--base) besoin_valeur "$@"; PGDATABASE=$2; export PGDATABASE; shift ;;
		--etiquette) besoin_valeur "$@"; ETIQUETTE=$2; shift ;;
		--colonnes-de) besoin_valeur "$@"; COLONNES_DE=$2; shift ;;
		--migrations) besoin_valeur "$@"; MIGRATIONS=$2; shift ;;
		--base-ko) besoin_valeur "$@"; P_base_ko=$2; shift ;;
		--libre-docker-ko) besoin_valeur "$@"; P_libre_docker=$2; shift ;;
		--total-docker-ko) besoin_valeur "$@"; P_total_docker=$2; shift ;;
		--libre-sauvegardes-ko) besoin_valeur "$@"; P_libre_sauv=$2; shift ;;
		--total-sauvegardes-ko) besoin_valeur "$@"; P_total_sauv=$2; shift ;;
		--meme-disque) P_meme=1 ;;
		--dossier-docker) besoin_valeur "$@"; P_dossier_docker=$2; shift ;;
		--dossier-sauvegardes) besoin_valeur "$@"; P_dossier_sauv=$2; shift ;;
		-h | --help) aide; exit 0 ;;
		--) shift; break ;;
		-*) mourir "option inconnue : $1" ;;
		*)
			if [ -z "$CMD" ]; then
				CMD=$1
			else
				ARGS="$ARGS
$1"
			fi ;;
	esac
	shift
done
# Arguments libres (chemins) : un par ligne, pour garder les espaces.
OLDIFS=$IFS
IFS='
'
# shellcheck disable=SC2086
set -- $ARGS "$@"
IFS=$OLDIFS

[ -n "$CMD" ] || { aide; exit 2; }
lire_reglages
case "$CMD" in
	reglages) cmd_reglages ;;
	etat) cmd_etat ;;
	place) cmd_place ;;
	releve) cmd_releve ;;
	comparer)
		[ $# -eq 2 ] || mourir "comparer : donner le relevé d'avant puis celui d'après"
		cmd_comparer "$1" "$2" ;;
	empreinte) cmd_empreinte "$@" ;;
	purge) cmd_purge ;;
	*) mourir "commande inconnue : $CMD" ;;
esac
