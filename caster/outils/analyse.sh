#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Analyse statique (make analyse ; docs/analyse-statique.md). Lance chaque outil avec le réglage
# de la campagne de la PR 9, garde sa sortie brute dans build/analyse/OUTIL.txt, ramène chaque
# relevé à une ligne « outil | fichier | règle » (sans numéro de ligne, pour survivre aux
# modifications) dans build/analyse/releves.txt, et compare à outils/analyse-attendu.txt (les
# faux positifs examinés, un par ligne, avec leur nombre).
#
# Code 1 (ÉCHEC) dans chacun de ces cas :
#  - un relevé nouveau, ou un nombre changé ;
#  - un relevé attendu disparu (la liste attendue doit rester exacte : la mettre à jour) ;
#  - un outil absent (sauf s'il est sauté exprès, voir plus bas) ;
#  - un outil qui finit mal (code de sortie anormal, erreur de compilation, sortie vide ou
#    incomplète, ligne de sa sortie que ce script ne sait pas lire) ;
#  - aucun outil lancé (tous sautés ou absents).
#
# Sauter un outil exprès : VARIABLE=0 (il est alors dit « sauté », pas « absent ») :
# GCC_ANALYZER, SCAN_BUILD, CLANG_TIDY, CPPCHECK, FONCTIONS, FLAWFINDER, SEMGREP (il télécharge
# ses règles, p/c, à chaque fois : réseau nécessaire), SHELLCHECK, RUFF.
set -u
# Messages des outils non traduits : les motifs de lecture ci-dessous sont ceux de l'anglais
# (« warning: », « note: in expansion of macro »…). LANGUAGE est ignoré dans la locale C.
LC_ALL=C
LANG=C
export LC_ALL LANG
D=build/analyse
mkdir -p "$D"
TOUS_C=$(ls src/main.c src/*/*.c tests/*.c fuzz/*.c)
SCRIPTS="tests/binaire.sh tests/image.sh tests/sources_paralleles.sh banc/wasm/sources.sh banc/sondes/tout.sh outils/analyse.sh outils/afl.sh outils/nats.sh outils/wamr.sh"
PYTHON=$(ls banc/*.py banc/sondes/*.py tests/*.py tests/preuves/*.py outils/*.py)
FL="-std=c23 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wvla -Wformat=2 -Wmissing-prototypes \
-Wstrict-prototypes -Wcast-qual -Wundef -Isrc -isystem build/tiers/nats/include -isystem src/api/genere \
-isystem build/tiers/sources/wamr-src/core/iwasm/include"
R=$D/releves.txt
: > "$R"
: > "$D/problemes.txt"
: > "$D/sautes.txt"
: > "$D/lances.txt"
echec=0

probleme() {
	echo "analyse : ÉCHEC : $*" | tee -a "$D/problemes.txt"
	echec=1
}

# version COMMANDE : numéro de version de l'outil, tel que outils/analyse-versions.txt l'écrit.
version() {
	case $1 in
	gcc-14) gcc-14 -dumpfullversion ;;
	clang-18) clang-18 --version | sed -n '1s/.*clang version \([0-9][0-9.]*\).*/\1/p' ;;
	# Première ligne seulement. Sur le paquet Ubuntu, « LLVM version » y est
	# (« Ubuntu LLVM version … »). Les paquets publiés par LLVM la mettent plus bas.
	clang-tidy-18) clang-tidy-18 --version | sed -n '1s/.*LLVM version \([0-9][0-9.]*\).*/\1/p' ;;
	cppcheck) cppcheck --version | sed -n 's/^Cppcheck \([0-9][0-9.]*\).*/\1/p' ;;
	nm | readelf) "$1" --version | sed -n '1s/.* \([0-9][0-9.]*\)$/\1/p' ;;
	shellcheck) shellcheck --version | sed -n 's/^version: //p' ;;
	ruff) ruff --version | sed -n 's/^ruff //p' ;;
	*) "$1" --version 2> /dev/null | head -n 1 ;;
	esac
}

# Versions des outils présents, comparées à outils/analyse-versions.txt (versions de la liste
# attendue). Une version différente est dite ici et rappelée en cas d'échec ; elle ne change
# rien d'autre (la liste attendue n'est jamais ajustée pour passer).
# Une ligne « paquet:NOM » compare la version du paquet Ubuntu (dpkg-query). L'écart est un
# avertissement, jamais un échec à lui seul. Sans dpkg-query, ou si le paquet n'est pas
# installé : on le dit, et on continue.
: > "$D/versions.txt"
: > "$D/versions-ecarts.txt"
grep -v '^#' outils/analyse-versions.txt | grep -v '^$' > "$D/versions-attendues.txt"
paquets_sans_dpkg=0
while read -r c attendue; do
	case $c in
	paquet:*)
		nom=${c#paquet:}
		if ! command -v dpkg-query > /dev/null; then
			if [ "$paquets_sans_dpkg" -eq 0 ]; then
				echo "analyse : versions des paquets non vérifiées (dpkg-query absent)"
				[ "${GITHUB_ACTIONS:-}" = true ] && echo "::warning title=make analyse::versions des paquets non vérifiées (dpkg-query absent)"
				paquets_sans_dpkg=1
			fi
			continue
		fi
		if ! trouvee=$(dpkg-query -W -f '${Version}' "$nom" 2> /dev/null) || [ -z "$trouvee" ]; then
			echo "analyse : versions des paquets non vérifiées ($nom non installé)"
			[ "${GITHUB_ACTIONS:-}" = true ] && echo "::warning title=make analyse::versions des paquets non vérifiées ($nom non installé)"
			continue
		fi
		echo "$c $trouvee" >> "$D/versions.txt"
		[ "$trouvee" = "$attendue" ] || echo "$c : $trouvee (liste attendue faite avec $attendue)" >> "$D/versions-ecarts.txt"
		;;
	*)
		command -v "$c" > /dev/null || continue
		trouvee=$(version "$c" 2> /dev/null)
		echo "$c ${trouvee:-?}" >> "$D/versions.txt"
		[ "$trouvee" = "$attendue" ] || echo "$c : ${trouvee:-version illisible} (liste attendue faite avec $attendue)" >> "$D/versions-ecarts.txt"
		;;
	esac
done < "$D/versions-attendues.txt"
echo "analyse : versions : $(tr '\n' ' ' < "$D/versions.txt")"
if [ -s "$D/versions-ecarts.txt" ]; then
	echo "analyse : ATTENTION, version différente de celle de la liste attendue :"
	sed 's/^/  /' "$D/versions-ecarts.txt"
	# Dans GitHub Actions : une annotation par version différente, visible sur la page du travail.
	[ "${GITHUB_ACTIONS:-}" = true ] && sed 's/^/::warning title=make analyse::version différente : /' "$D/versions-ecarts.txt"
fi

# lancer OUTIL VARIABLE COMMANDE… : vrai si l'outil est à lancer. VARIABLE=0 : sauté (dit) ;
# une commande absente : échec.
lancer() {
	o=$1
	v=$2
	shift 2
	eval "val=\${$v:-1}"
	# shellcheck disable=SC2154 # val est écrit par eval
	if [ "$val" = 0 ]; then
		echo "analyse : $o sauté ($v=0)"
		echo "$o" >> "$D/sautes.txt"
		return 1
	fi
	for c in "$@"; do
		if ! command -v "$c" > /dev/null; then
			probleme "$o : $c absent (installer, ou sauter exprès : $v=0)"
			echo "$o" >> "$D/sautes.txt"
			return 1
		fi
	done
	echo "$o" >> "$D/lances.txt"
	return 0
}

# relatif : retire « $PWD/ » en tête de ligne (sans sed, donc sans souci de caractère spécial
# dans le chemin).
relatif() {
	awk -v p="$PWD/" 'index($0, p) == 1 { $0 = substr($0, length(p) + 1) } { print }'
}

# lu OUTIL BRUT LARGE EXACT : chaque ligne de BRUT qui ressemble à un relevé (LARGE, regex
# étendue) doit avoir été lue (une ligne dans releves.txt) : sinon un relevé serait perdu en
# silence. Les lignes larges qui ne suivent pas le motif EXACT (celui de la lecture) sont
# montrées : avertissement ordinaire d'un compilateur (option de make normes, qui l'aurait
# refusé), erreur, ou format que ce script ne connaît pas.
lu() {
	attendu=$(grep -cE "$3" "$2")
	obtenu=$(grep -c "^$1 | " "$R")
	if [ "$attendu" != "$obtenu" ]; then
		probleme "$1 : $attendu ligne(s) qui ressemblent à un relevé dans $2, $obtenu lue(s) ; non lues \
(avertissement ordinaire du compilateur, erreur, ou format inconnu), les 5 premières :"
		grep -E "$3" "$2" | grep -vE "$4" | head -n 5 | tee -a "$D/problemes.txt"
	fi
}

# 1. gcc-14 -fanalyzer, chaque fichier seul (comme make normes).
if lancer gcc-analyzer GCC_ANALYZER gcc-14; then
	: > "$D/gcc-analyzer.txt"
	for f in $TOUS_C; do
		# shellcheck disable=SC2086 # FL : liste d'options, découpée exprès
		gcc-14 $FL -O2 -fanalyzer -c "$f" -o /dev/null >> "$D/gcc-analyzer.txt" 2>&1 ||
			probleme "gcc-analyzer : $f : code $?"
	done
	grep -q ': error:' "$D/gcc-analyzer.txt" && probleme "gcc-analyzer : erreur de compilation ($D/gcc-analyzer.txt)"
	# Un relevé né dans une macro d'un en-tête est donné par gcc à la ligne de la macro (dans le
	# .h) ; il est rangé sous le .c où la macro est employée (première note « in expansion of
	# macro » dans un .c), comme le fait clang. Un relevé dans une fonction d'un en-tête reste
	# sous l'en-tête.
	awk '
	function sortir() { if (fic != "") print "gcc-analyzer | " fic " | " regle; fic = "" }
	/: warning: .*\[-Wanalyzer-[A-Za-z0-9_-]*\]$/ {
		sortir(); split($0, a, ":"); fic = a[1]; dans_h = (fic ~ /\.h$/)
		regle = $0; sub(/.*\[-W/, "", regle); sub(/\]$/, "", regle); next
	}
	/: note: in expansion of macro / {
		if (fic != "" && dans_h) { split($0, a, ":"); if (a[1] ~ /\.c$/) { fic = a[1]; dans_h = 0 } }
		next
	}
	/: (warning|error):/ { sortir() }
	END { sortir() }' "$D/gcc-analyzer.txt" >> "$R"
	lu gcc-analyzer "$D/gcc-analyzer.txt" ': (warning|error):' ': warning: .*\[-Wanalyzer-[A-Za-z0-9_-]*\]$'
fi

# 2. scan-build-18 (analyseur de clang) sur le binaire, construit à part dans build/analyse/obj
#    (build/caster n'est pas touché) : vérificateurs par défaut, plus security,
#    optin.portability et valist ; security.insecureAPI.DeprecatedOrUnsafeBufferHandling est
#    retiré (il demande memcpy_s et vsnprintf_s de l'annexe K, absente de la glibc :
#    docs/analyse-statique.md). Un rapport plist par fichier analysé (--keep-empty) : leur
#    nombre prouve que tous les fichiers du binaire ont été lus.
if lancer scan-build SCAN_BUILD scan-build-18 clang-18 python3; then
	rm -rf "$D/scan" "$D/obj"
	# shellcheck disable=SC2016 # « $(CC) » est pour make, pas pour le shell
	scan-build-18 --use-cc=clang-18 --keep-empty -plist -o "$D/scan" -enable-checker security \
		-enable-checker optin.portability -enable-checker valist \
		-disable-checker security.insecureAPI.DeprecatedOrUnsafeBufferHandling \
		make -B -s B="$D/obj" "$D/obj/caster" 'CC_GCC=$(CC)' > "$D/scan-build.txt" 2>&1
	code=$?
	[ $code -eq 0 ] || probleme "scan-build : construction en échec (code $code, $D/scan-build.txt)"
	grep -q ': error:' "$D/scan-build.txt" && probleme "scan-build : erreur de compilation ($D/scan-build.txt)"
	[ -x "$D/obj/caster" ] || probleme "scan-build : binaire $D/obj/caster non produit"
	ls -d "$D"/scan/*/failures > /dev/null 2>&1 && probleme "scan-build : l'analyseur a échoué ($D/scan/*/failures)"
	# Le code généré de l'API Protobuf (PB_C) est construit avec le binaire : lu aussi.
	n_tu=$(make -s -pq 2> /dev/null | sed -n 's/^\(PRINCIPAL\|MODULES\|PB_C\) := //p' | wc -w)
	n_plist=$(find "$D/scan" -name '*.plist' | wc -l)
	if [ "$n_tu" -eq 0 ] || [ "$n_plist" -ne "$n_tu" ]; then
		probleme "scan-build : $n_plist fichier(s) analysé(s) sur $n_tu attendu(s)"
	fi
	find "$D/scan" -name '*.plist' -print0 | xargs -0 -r python3 -I -c 'import plistlib, sys
for f in sys.argv[1:]:
    with open(f, "rb") as e:
        d = plistlib.load(e)
    for r in d["diagnostics"]:
        print("scan-build | %s | %s" % (d["files"][r["location"]["file"]], r["type"]))' \
		> "$D/scan-build.releves" || probleme "scan-build : rapports illisibles"
	relatif < "$D/scan-build.releves" >> "$R"
fi

# 3. clang-tidy-18 : réglage dans outils/clang-tidy.yaml.
if lancer clang-tidy CLANG_TIDY clang-tidy-18; then
	: > "$D/clang-tidy.txt"
	: > "$D/clang-tidy.err"
	for f in $TOUS_C; do
		# shellcheck disable=SC2086
		clang-tidy-18 --quiet --config-file=outils/clang-tidy.yaml "$f" -- $FL -O2 >> "$D/clang-tidy.txt" \
			2>> "$D/clang-tidy.err" || probleme "clang-tidy : $f : code $?"
	done
	grep -qE ': error:|^Error' "$D/clang-tidy.txt" "$D/clang-tidy.err" &&
		probleme "clang-tidy : erreur ($D/clang-tidy.txt, $D/clang-tidy.err)"
	sed -n 's/^\([^:]*\):[0-9]*:[0-9]*: warning: .*\[\([A-Za-z0-9._,-]*\)\]$/\1 | \2/p' "$D/clang-tidy.txt" |
		relatif | sed 's/^/clang-tidy | /' >> "$R"
	lu clang-tidy "$D/clang-tidy.txt" ': (warning|error):' ': warning: .*\[[A-Za-z0-9._,-]*\]$'
fi

# 4. cppcheck : tout, y compris les avertissements incertains ; C23.
if lancer cppcheck CPPCHECK cppcheck; then
	# Code généré (src/api/genere, THIRD_PARTY.md) laissé de côté, comme une bibliothèque.
	cppcheck -j2 --enable=all --inconclusive --std=c23 -Isrc -i src/api/genere --suppress=missingIncludeSystem \
		--suppress=checkersReport --template='{file}:{line}:{severity}:{id}:{message}' \
		src tests fuzz 2> "$D/cppcheck.txt" > "$D/cppcheck.out" || probleme "cppcheck : code $?"
	grep -q '^Checking ' "$D/cppcheck.out" || probleme "cppcheck : aucun fichier lu ($D/cppcheck.out)"
	sed -n 's/^\([^:]*\):[0-9]*:[a-z]*:\([A-Za-z0-9_]*\):.*$/cppcheck | \1 | \2/p' "$D/cppcheck.txt" >> "$R"
	lu cppcheck "$D/cppcheck.txt" '.' '^[^:]*:[0-9]*:[a-z]*:[A-Za-z0-9_]*:'
fi

# 4 bis. Fonctions non static du caster que le binaire n'emploie pas (ni cppcheck -j2, qui coupe
#    sa règle unusedFunction, ni cppcheck -j1, qui ignore toute fonction [[nodiscard]], ne le
#    font). Chaque .c du binaire (main.c compris), puis chaque .c des essais et des cibles de
#    fuzz, compilé seul sans optimisation (-O0 : chaque appel, même dans le fichier même, garde
#    sa relocation vers le nom de la fonction). Une fonction globale définie (nm, type T) dans
#    un objet du binaire est employée si une relocation d'un objet du binaire la nomme (appel
#    ou adresse prise). Sinon : « essais-seulement NOM » si un essai ou une cible de fuzz la
#    nomme, « jamais-employee NOM » sinon. main est à part.
if lancer fonctions FONCTIONS gcc-14 nm readelf; then
	F=$D/fonctions
	rm -rf "$F"
	mkdir -p "$F/binaire" "$F/essais"
	: > "$F/compilation.txt"
	: > "$F/sources.txt"
	n_bin=0
	for f in $(make -s -pq 2> /dev/null | sed -n 's/^\(PRINCIPAL\|MODULES\) := //p'); do
		o=$F/binaire/$(echo "$f" | tr / _).o
		# shellcheck disable=SC2086
		gcc-14 $FL -O0 -c "$f" -o "$o" >> "$F/compilation.txt" 2>&1 || probleme "fonctions : $f : code $?"
		echo "$o $f" >> "$F/sources.txt"
		n_bin=$((n_bin + 1))
	done
	n_ess=0
	for f in tests/*.c fuzz/*.c; do
		# shellcheck disable=SC2086
		gcc-14 $FL -O0 -c "$f" -o "$F/essais/$(echo "$f" | tr / _).o" >> "$F/compilation.txt" 2>&1 ||
			probleme "fonctions : $f : code $?"
		n_ess=$((n_ess + 1))
	done
	[ "$n_bin" -gt 0 ] && [ "$(find "$F/binaire" -name '*.o' | wc -l)" -eq "$n_bin" ] ||
		probleme "fonctions : $(find "$F/binaire" -name '*.o' | wc -l) objet(s) du binaire sur $n_bin"
	[ "$n_ess" -gt 0 ] && [ "$(find "$F/essais" -name '*.o' | wc -l)" -eq "$n_ess" ] ||
		probleme "fonctions : $(find "$F/essais" -name '*.o' | wc -l) objet(s) d'essai sur $n_ess"
	# Définitions : « nom source ».
	: > "$F/definies.brut"
	while read -r o f; do
		if nm --defined-only -g "$o" > "$F/nm.txt"; then
			awk -v f="$f" '$2 == "T" { print $3, f }' "$F/nm.txt" >> "$F/definies.brut"
		else
			probleme "fonctions : nm $o : code $?"
		fi
	done < "$F/sources.txt"
	sort "$F/definies.brut" > "$F/definies.txt"
	readelf -rW "$F"/binaire/*.o | awk 'NF >= 5 && $1 ~ /^[0-9a-f]+$/ { print $5 }' | sort -u > "$F/binaire.rel"
	readelf -rW "$F"/essais/*.o | awk 'NF >= 5 && $1 ~ /^[0-9a-f]+$/ { print $5 }' | sort -u > "$F/essais.rel"
	grep -q '^main src/main.c$' "$F/definies.txt" || probleme "fonctions : main introuvable (nm)"
	[ "$(wc -l < "$F/definies.txt")" -gt 1 ] || probleme "fonctions : aucune fonction définie lue (nm)"
	[ -s "$F/binaire.rel" ] || probleme "fonctions : aucune relocation lue dans le binaire (readelf)"
	[ -s "$F/essais.rel" ] || probleme "fonctions : aucune relocation lue dans les essais (readelf)"
	awk 'FILENAME == ARGV[1] { bin[$1] = 1; next } FILENAME == ARGV[2] { ess[$1] = 1; next }
	     $1 != "main" && !($1 in bin) {
		print "fonctions | " $2 " | " (($1 in ess) ? "essais-seulement " : "jamais-employee ") $1
	     }' "$F/binaire.rel" "$F/essais.rel" "$F/definies.txt" >> "$R"
fi

# 5. flawfinder : tous les niveaux (repérage lexical ; voir la doc pour la lecture).
if lancer flawfinder FLAWFINDER flawfinder; then
	flawfinder --minlevel=1 --columns --dataonly --quiet src tests fuzz > "$D/flawfinder.txt" 2>&1 ||
		probleme "flawfinder : code $?"
	sed -n 's/^\([^:]*\):[0-9]*:[0-9]*: *\[\([0-9]\)\] (\([A-Za-z_]*\)) \([A-Za-z_0-9]*\):.*$/flawfinder | \1 | \2 \3 \4/p' \
		"$D/flawfinder.txt" >> "$R"
	lu flawfinder "$D/flawfinder.txt" '^[^ ]+:[0-9]+:[0-9]+: *\[' '^[^:]*:[0-9]*:[0-9]*: *\[[0-9]\] \([A-Za-z_]*\) [A-Za-z_0-9]*:'
fi

# 6. semgrep, règles publiques p/c (téléchargées : réseau nécessaire ; SEMGREP=0 pour sauter).
#    Fichiers nommés un à un : donné en dossiers dans un dépôt git sans .semgrepignore,
#    semgrep applique sa liste d'exclusion par défaut, qui contient tests/ (hors dépôt git, il
#    lit tout). Tous doivent être lus.
if lancer semgrep SEMGREP semgrep python3; then
	SG=$(find src tests fuzz -path src/api/genere -prune -o -name '*.[ch]' -print | sort)
	# shellcheck disable=SC2086 # SG : liste de fichiers, découpée exprès
	if semgrep --config p/c --metrics=off --quiet --json -o "$D/semgrep.json" $SG 2> "$D/semgrep.err"; then
		python3 -I -c 'import json, sys
with open(sys.argv[1]) as e:
    d = json.load(e)
if len(d["paths"]["scanned"]) != int(sys.argv[2]):
    sys.exit("semgrep : %d fichier(s) lu(s) seulement" % len(d["paths"]["scanned"]))
for r in d["results"]:
    print("semgrep | %s | %s" % (r["path"], r["check_id"].split(".")[-1]))' "$D/semgrep.json" \
			"$(echo "$SG" | wc -w)" >> "$R" || probleme "semgrep : sortie illisible ou incomplète"
	else
		probleme "semgrep : code $? (règles non téléchargées ? $D/semgrep.err ; sauter exprès : SEMGREP=0)"
	fi
fi

# 7. shellcheck sur les scripts shell du dépôt (code 1 : relevés ; au-delà : erreur).
if lancer shellcheck SHELLCHECK shellcheck; then
	# shellcheck disable=SC2086
	shellcheck -f gcc $SCRIPTS > "$D/shellcheck.txt" 2>&1
	code=$?
	[ $code -le 1 ] || probleme "shellcheck : code $code"
	sed -n 's/^\([^:]*\):[0-9]*:[0-9]*: [a-z]*: .*\[\(SC[0-9]*\)\]$/shellcheck | \1 | \2/p' "$D/shellcheck.txt" >> "$R"
	lu shellcheck "$D/shellcheck.txt" '.' '^[^:]*:[0-9]*:[0-9]*: [a-z]*: .*\[SC[0-9]*\]$'
fi

# 8. ruff sur les scripts Python du dépôt : erreurs de syntaxe (E9) et pyflakes (F : nom non
#    défini, import ou variable inutile…). F403 et F405 (« from sonde import * » des sondes,
#    voulu) retirés. Code 1 : relevés ; au-delà : erreur.
if lancer ruff RUFF ruff; then
	# shellcheck disable=SC2086
	ruff check --no-cache --isolated --select E9,F --ignore F403,F405 --output-format=concise $PYTHON \
		> "$D/ruff.txt" 2>&1
	code=$?
	[ $code -le 1 ] || probleme "ruff : code $code"
	sed -n 's/^\([^:]*\):[0-9]*:[0-9]*: \([A-Z][A-Z0-9]*\) .*$/ruff | \1 | \2/p' "$D/ruff.txt" >> "$R"
	lu ruff "$D/ruff.txt" '^[^ ]+:[0-9]+:[0-9]+: ' '^[^:]*:[0-9]*:[0-9]*: [A-Z][A-Z0-9]* '
fi

# Aucun outil lancé (tous sautés exprès ou absents) : rien n'a été vérifié. C'est un échec, pas
# un « rien de nouveau » : un code 0 doit vouloir dire qu'au moins un outil a lu le code.
[ -s "$D/lances.txt" ] || probleme "aucun outil lancé (tous sautés ou absents) : rien n'a été vérifié"

# Comparaison : relevés comptés par (outil, fichier, règle). Les lignes attendues d'un outil
# sauté (ou absent) ne sont pas comparées.
sort "$R" | uniq -c | sed 's/^ *\([0-9]*\) /\1 | /' | sort > "$D/obtenu.txt"
grep -v '^#' outils/analyse-attendu.txt | grep -v '^$' |
	awk -F' [|] ' -v s="$D/sautes.txt" 'BEGIN { while ((getline l < s) > 0) saute[l] = 1 } !($2 in saute)' |
	sort > "$D/attendu.txt"
# Un outil lancé dont des relevés sont attendus mais qui n'en rend aucun : sans doute cassé.
outils_attendus=$(cut -d'|' -f2 "$D/attendu.txt" | tr -d ' ' | sort -u)
for o in $outils_attendus; do
	grep -q "^$o | " "$R" || probleme "$o : aucun relevé, alors que $(grep -c " | $o | " "$D/attendu.txt") ligne(s) sont attendues"
done
nouveaux=$(comm -13 "$D/attendu.txt" "$D/obtenu.txt")
partis=$(comm -23 "$D/attendu.txt" "$D/obtenu.txt")
echo "analyse : $(wc -l < "$R") relevé(s), par outil :"
cut -d'|' -f1 "$R" | sort | uniq -c
while read -r o; do
	grep -q "^$o | " "$R" || echo "      0 $o"
done < "$D/lances.txt"
if [ -s "$D/sautes.txt" ]; then
	echo "analyse : non lancé(s) : $(tr '\n' ' ' < "$D/sautes.txt")"
fi
if [ -n "$partis" ]; then
	echo "analyse : RELEVÉS ATTENDUS DISPARUS ou en nombre différent (à retirer ou corriger dans"
	echo "outils/analyse-attendu.txt, et dans docs/analyse-statique.md) :"
	echo "$partis"
	echec=1
fi
if [ -n "$nouveaux" ]; then
	echo "analyse : RELEVÉS NOUVEAUX (à examiner : vrai défaut à corriger, ou faux positif à écrire dans"
	echo "docs/analyse-statique.md et outils/analyse-attendu.txt) :"
	echo "$nouveaux"
	echec=1
fi
if [ $echec -ne 0 ]; then
	if [ -s "$D/versions-ecarts.txt" ]; then
		echo "analyse : ces outils n'ont pas la version de la liste attendue (cause possible des écarts ;"
		echo "examiner chaque relevé, ne jamais ajuster la liste pour passer) :"
		sed 's/^/  /' "$D/versions-ecarts.txt"
		[ "${GITHUB_ACTIONS:-}" = true ] &&
			echo "::error title=make analyse::échec avec des outils d'une autre version que la liste attendue (voir le journal)"
	fi
	echo "analyse : ÉCHEC"
	exit 1
fi
echo "analyse : rien de nouveau ni de disparu par rapport à outils/analyse-attendu.txt"
