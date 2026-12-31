#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Logiciels d'autres projets, un dossier par logiciel (tiers/NOM/) : **téléchargés et vérifiés, jamais
# copiés dans le dépôt** (AGENTS.md § 4 quater ; décision du propriétaire : tous les programmes
# extérieurs dans un répertoire, un sous-répertoire par logiciel). Le dépôt ne garde que nos
# fichiers : ORIGINE (la version, écrite là seulement), MANIFESTE.sha256 (l'empreinte de chaque fichier
# gardé), recette.sh, LISEZMOI.md et LICENCE.md, et pour un moteur ou un service : Dockerfile,
# lanceur.sh, essais/ et les fichiers à nous cités par « nos_fichiers= » d'ORIGINE. Les sources vont dans tiers/sources/NOM (hors dépôt,
# .gitignore). Ce script lit la liste des dossiers : ajouter un logiciel ne le change pas. Mode
# d'emploi et règles : tiers/LISEZMOI.md.
#
#   tiers/tiers.sh liste                        les logiciels rangés ici, avec leur version
#   tiers/tiers.sh verifier                     sans réseau : fichiers permis, versions, manifestes et
#                                               licences cohérents, aucune autre version écrite
#                                               ailleurs ; sources déjà téléchargées intactes
#   tiers/tiers.sh recuperer NOM                télécharge la version épinglée dans tiers/sources/NOM et
#                                               la vérifie (commit, chaque fichier, licence) ; refuse
#                                               au moindre écart et ne laisse alors rien
#   tiers/tiers.sh compiler NOM                 compile la version épinglée dans tiers/build/NOM
#   tiers/tiers.sh jeux NOM [SORTIE]            passe les jeux d'essai publics avec la version épinglée
#   tiers/tiers.sh essayer NOM ETIQUETTE        bac à sable : récupère la version ETIQUETTE hors du
#                                               dépôt, la compile, passe les mêmes jeux avec les deux
#                                               versions et écrit le rapport des différences
#   tiers/tiers.sh adopter NOM ETIQUETTE        épingle la version essayée (ORIGINE, manifeste et
#                                               empreinte de la licence ; la PR porte le rapport)
#   tiers/tiers.sh --essai                      ce script lui-même, sur une copie, sans réseau
#
# Les jeux d'essai sont les données publiques livrées avec RTKLIB-EX (test/data de sa source) : rien
# d'autre n'est téléchargé que les sources des logiciels. Les jeux tournent sans réseau quand
# « unshare -rn » est permis.
set -euo pipefail

ICI="$(cd "$(dirname "$0")" && pwd)"
BUILD="${TIERS_BUILD:-$ICI/build}"
BAC="$BUILD/bac-a-sable"
SOURCES="${TIERS_SOURCES:-$ICI/sources}"
DONNEES="$SOURCES/rtklib-ex/test/data"

# Dossiers de tiers/ qui ne sont pas des logiciels.
RESERVES=" fiches rapports sources build cache "

noms() { # un logiciel par dossier de tiers/
	local d n
	for d in "$ICI"/*/; do
		n="$(basename "$d")"
		[[ "$RESERVES" == *" $n "* ]] || echo "$n"
	done
}

connu() { # NOM : refuse un nom sans dossier
	[[ "${1:-}" =~ ^[a-z0-9][a-z0-9.-]*$ ]] && [[ "$RESERVES" != *" $1 "* ]] && [ -f "$ICI/$1/ORIGINE" ] ||
		{ echo "logiciel inconnu : ${1:-(aucun)} (dans tiers/ : $(noms | paste -sd ' '))" >&2; exit 2; }
}

origine() { # NOM CLE -> valeur(s) dans tiers/NOM/ORIGINE
	sed -n "s/^$2=//p" "$ICI/$1/ORIGINE"
}

# Fichiers du logiciel gardés et vérifiés (chemins relatifs à la racine de sa source) : la liste de sa
# recette, sans les binaires (DLL, .so, .exe).
selection() { # NOM SOURCE
	"$ICI/$1/recette.sh" selection "$2" |
		grep -v -E '\.(dll|so|exe|lib|a|o|obj|dylib)$|/\.git/' | LC_ALL=C sort
}

recuperer() { # NOM ETIQUETTE DOSSIER -> commit
	local depot commit
	depot="$(origine "$1" depot)"
	rm -rf "$3"
	mkdir -p "$3"
	git -C "$3" init -q
	if [ "$2" = aucune ]; then # auteur sans étiquette : le commit épinglé, que git vérifie
		git -C "$3" fetch -q --depth 1 "$depot" "$(origine "$1" commit)"
		git -C "$3" -c advice.detachedHead=false checkout -q FETCH_HEAD
	else
		git -C "$3" fetch -q --depth 1 "$depot" "refs/tags/$2:refs/tags/$2"
		git -C "$3" -c advice.detachedHead=false checkout -q "tags/$2"
	fi
	commit="$(git -C "$3" rev-parse HEAD)"
	echo "$commit"
}

copier_selection() { # NOM SOURCE CIBLE
	rm -rf "$3"
	mkdir -p "$3"
	selection "$1" "$2" | while IFS= read -r f; do
		mkdir -p "$3/$(dirname "$f")"
		cp -p "$2/$f" "$3/$f"
	done
}

manifeste() { # DOSSIER -> empreintes de tous ses fichiers, sur la sortie
	(cd "$1" && find . -type f | LC_ALL=C sort | sed 's|^\./||' | xargs -d '\n' sha256sum)
}

empreinte_de() { # NOM FICHIER -> son empreinte au manifeste
	awk -v f="$2" 'substr($0, 67) == f { print $1 }' "$ICI/$1/MANIFESTE.sha256"
}

controler_source() { # NOM DOSSIER : chaque fichier au manifeste, aucun de plus, licence présente
	local nom="$1" d="$2" m="$ICI/$1/MANIFESTE.sha256" attendus presents licence
	licence="$(origine "$nom" licence_fichier)"
	(cd "$d" && sha256sum --quiet -c "$m") || { echo "$nom : fichier différent du manifeste (voir ci-dessus)" >&2; return 1; }
	attendus="$(wc -l <"$m")"
	presents="$(cd "$d" && find . -type f | wc -l)"
	[ "$attendus" = "$presents" ] || { echo "$nom : $presents fichiers pour $attendus dans le manifeste" >&2; return 1; }
	[ -n "$(empreinte_de "$nom" "$licence")" ] || { echo "$nom : licence $licence absente du manifeste" >&2; return 1; }
}

# Fichiers permis sous tiers/ : les nôtres, et rien d'autre (§ 4 quater). Un outil d'essai n'a ni
# lanceur ni essais de lanceur.
PERMIS='^tiers/((tiers\.sh|bibliotheques\.sh|comparer\.py|LISEZMOI\.md)|(fiches|rapports)/[^/]+\.md|[a-z0-9][a-z0-9.-]*/(ORIGINE|MANIFESTE\.sha256|recette\.sh|Dockerfile|lanceur\.sh|LISEZMOI\.md|LICENCE\.md|essais/[^/]+\.(sh|py)))$'

# « tiers/NOM/fichier » cité par nos_fichiers= du dossier d'un moteur ou d'un service.
declare_a_nous() {
	local reste="${1#tiers/}" nom
	nom="${reste%%/*}"
	reste="${reste#*/}"
	[ -f "$ICI/$nom/ORIGINE" ] && [ "$(origine "$nom" genre)" != essai ] &&
		[[ " $(origine "$nom" nos_fichiers) " == *" $reste "* ]]
}

fichiers_tiers() { # fichiers versionnés de tiers/, et ceux qui allaient l'être
	git -C "$ICI/.." -c core.quotePath=false ls-files -co --exclude-standard -- tiers | while IFS= read -r f; do
		[ ! -e "$ICI/../$f" ] || echo "$f"
	done
}

versions_des_fiches() { # FICHE -> « version<TAB>fichier » de ses lignes « - Version : `X`, écrite dans `F` »
	sed -n 's/^- Version : `\([^`]*\)`, écrite dans `\([^`]*\)`.*/\1\t\2/p' "$1"
}

verifier_logiciel() { # NOM
	local nom="$1" d="$ICI/$1" racine="$ICI/.." ok=0 f cle v commit etiquette depot genre licence empreinte
	refus() { echo "$nom : $*" >&2; ok=1; }
	for f in ORIGINE MANIFESTE.sha256 LISEZMOI.md LICENCE.md; do
		[ -s "$d/$f" ] || { echo "$nom : tiers/$nom/$f absent ou vide" >&2; return 1; }
	done
	# Une bibliothèque (archive officielle, sans commit) a ses propres règles.
	if grep -qx 'genre=bibliotheque' "$d/ORIGINE"; then "$ICI/bibliotheques.sh" --verifier "$nom"; return; fi
	for cle in nom genre depot etiquette commit epingle licence licence_fichier fichiers place memoire machines; do
		[ "$(grep -c "^$cle=." "$d/ORIGINE")" = 1 ] || refus "« $cle » doit être écrit une fois, et une seule, dans ORIGINE"
	done
	[ "$ok" = 0 ] || return 1
	genre="$(origine "$nom" genre)" depot="$(origine "$nom" depot)" commit="$(origine "$nom" commit)"
	etiquette="$(origine "$nom" etiquette)" licence="$(origine "$nom" licence_fichier)"
	[ "$(origine "$nom" nom)" = "$nom" ] || refus "ORIGINE porte un autre nom que son dossier"
	[[ "$commit" =~ ^[0-9a-f]{40}$ ]] || refus "commit incomplet ou mal formé : $commit"
	[[ "$depot" =~ ^https://[^[:space:]]+$ ]] || refus "adresse du dépôt mal formée : $depot"
	case "$genre" in
	essai)
		[ ! -e "$d/lanceur.sh" ] && [ ! -e "$d/essais" ] || refus "un outil d'essai (genre=essai) n'a pas de lanceur"
		[ -x "$d/recette.sh" ] || refus "recette.sh absente ou non exécutable" ;;
	moteur | service)
		[ -x "$d/lanceur.sh" ] || refus "lanceur.sh absent ou non exécutable"
		[ -x "$d/recette.sh" ] || [ -f "$d/Dockerfile" ] || refus "ni recette.sh exécutable, ni Dockerfile" ;;
	*) refus "genre inconnu : $genre (essai, moteur ou service)" ;;
	esac
	if [ "$(origine "$nom" fichiers)" != "$(wc -l <"$d/MANIFESTE.sha256")" ] ||
		grep -qvE '^[0-9a-f]{64}  [^/][^ ]*$' "$d/MANIFESTE.sha256"; then
		refus "ORIGINE et manifeste incohérents"
	fi
	# La licence relevée est bien celle de la version épinglée.
	empreinte="$(empreinte_de "$nom" "$licence")"
	if [ -z "$empreinte" ]; then refus "licence $licence absente du manifeste"
	elif ! grep -qF "$empreinte" "$d/LICENCE.md" || ! grep -qF "$(origine "$nom" licence)" "$d/LICENCE.md"; then
		refus "LICENCE.md ne porte pas la licence d'ORIGINE et l'empreinte de $licence ($empreinte)"
	fi
	# Une seule version : aucun autre commit dans nos textes de ce dossier, dans l'inventaire ni dans un
	# Dockerfile qui récupère ce dépôt ; et les fichiers cités par « aussi= » portent la même.
	while IFS= read -r v; do
		[ "$v" = "$commit" ] || refus "un autre commit est écrit dans tiers/$nom/ : $v"
	done < <(cat "$d"/*.md | grep -owE '[0-9a-f]{40}' | sort -u)
	grep -qF "${depot%.git}" "$racine/THIRD_PARTY.md" || refus "absent de THIRD_PARTY.md"
	while IFS= read -r v; do
		[ "$v" = "$commit" ] || refus "THIRD_PARTY.md l'inscrit au commit $v, ORIGINE au commit $commit"
	done < <(grep -E '^\|' "$racine/THIRD_PARTY.md" | grep -E "${depot%.git}([^A-Za-z0-9_-]|\$)" | grep -owE '[0-9a-f]{40}' | sort -u)
	while IFS=$'\t' read -r f v; do
		[ "$v" = "$commit" ] || refus "épinglé au commit $commit, $f au commit $v : mettre les deux à la même version"
	done < <(commits_des_dockerfile "$depot")
	while IFS= read -r f; do
		if [ ! -f "$racine/$f" ]; then refus "« aussi=$f » : fichier absent"
		# Pas de tube : `grep -q` s'arrête à la première ligne trouvée, et pipefail prendrait l'arrêt du premier pour un refus.
		elif ! grep -qE "$commit|\"${etiquette//./\\.}\"" < <(grep -v '^ *#' "$racine/$f"); then
			refus "$f n'emploie pas la version épinglée ($etiquette, $commit)"
		fi
	done < <(origine "$nom" aussi)
	[ "$ok" = 0 ] || return 1
	if [ -d "$SOURCES/$nom" ]; then
		controler_source "$nom" "$SOURCES/$nom" || return 1
		echo "$nom : $etiquette, $(origine "$nom" fichiers) fichiers téléchargés intacts"
	else
		echo "$nom : $etiquette, $(origine "$nom" fichiers) fichiers au manifeste (sources non téléchargées)"
	fi
}

commits_des_dockerfile() { # DEPOT -> « fichier<TAB>commit » des paires ARG X_REPO=DEPOT, ARG X_COMMIT=…
	local f x
	git -C "$ICI/.." ls-files -co --exclude-standard -- '*Dockerfile' | while IFS= read -r f; do
		[ -f "$ICI/../$f" ] || continue
		sed -n 's/^ARG \([A-Z0-9_]*\)_REPO=\(.*\)$/\1 \2/p' "$ICI/../$f" | while read -r x url; do
			[ "${url%.git}" = "${1%.git}" ] || continue
			printf '%s\t%s\n' "$f" "$(sed -n "s/^ARG ${x}_COMMIT=\([^ ]*\).*/\1/p" "$ICI/../$f")"
		done
	done
}

verifier() {
	local ok=0 nom etrangers double f v ou
	git -C "$ICI/.." rev-parse --git-dir >/dev/null 2>&1 ||
		{ echo "tiers/ : à vérifier dans une copie git du dépôt (liste des fichiers versionnés)" >&2; return 1; }
	for nom in $(noms); do
		verifier_logiciel "$nom" || ok=1
	done
	[ -n "$(noms)" ] || { echo "tiers/ : aucun logiciel trouvé" >&2; ok=1; }
	double="$(for nom in $(noms); do [ ! -f "$ICI/$nom/ORIGINE" ] || origine "$nom" depot; done | sort | uniq -d)"
	[ -z "$double" ] || { echo "tiers/ : le même logiciel dans deux dossiers, donc deux versions : $double" >&2; ok=1; }
	# Aucune source d'un autre projet versionnée dans le dépôt (§ 4 quater).
	# fiches/ et rapports/ ne sont pas des logiciels : du texte seulement.
	etrangers="$(fichiers_tiers | grep -vE "$PERMIS" | while IFS= read -r f; do declare_a_nous "$f" || echo "$f"; done || true; fichiers_tiers | grep -E '^tiers/(fiches|rapports)/' | grep -vE '^[^/]+/[^/]+/[^/]+\.md$' || true)"
	if [ -n "$etrangers" ]; then
		printf 'tiers/ : fichier hors de la convention (pas à nous, ou mal rangé) :\n%s\n' "$etrangers" >&2
		ok=1
	fi
	# Fiches : la version qu'elles disent est bien celle du fichier qui l'emploie.
	for f in "$ICI"/fiches/*.md; do
		[ -f "$f" ] || continue
		while IFS=$'\t' read -r v ou; do
			[ -f "$ICI/../$ou" ] && grep -qF -- "$v" "$ICI/../$ou" ||
				{ echo "tiers/fiches/$(basename "$f") : $v n'est pas dans $ou" >&2; ok=1; }
		done < <(versions_des_fiches "$f")
	done
	return $ok
}

recuperer_epinglee() { # NOM : télécharge, vérifie, pose tiers/sources/NOM (rien si un contrôle échoue)
	local nom="$1" tmp commit
	if grep -qx 'genre=bibliotheque' "$ICI/$nom/ORIGINE"; then "$ICI/bibliotheques.sh" "$nom"; return; fi
	commit="$(origine "$nom" commit)"
	tmp="$(mktemp -d "$BUILD/recuperer-$nom.XXXXXX")"
	# Le piège RETURN reste posé pour la fonction appelante, où tmp n'existe plus : il se retire lui-même.
	trap 'rm -rf "$tmp"; trap - RETURN' RETURN
	local c
	c="$(recuperer "$nom" "$(origine "$nom" etiquette)" "$tmp/git")"
	[ "$c" = "$commit" ] || { echo "$nom : l'étiquette $(origine "$nom" etiquette) pointe sur $c, épinglé $commit : refusé" >&2; return 1; }
	copier_selection "$nom" "$tmp/git" "$tmp/source"
	controler_source "$nom" "$tmp/source" || { echo "$nom : téléchargement refusé, rien n'est posé" >&2; return 1; }
	rm -rf "${SOURCES:?}/$nom"
	mkdir -p "$SOURCES"
	mv "$tmp/source" "$SOURCES/$nom"
	echo "$nom : $(origine "$nom" etiquette) ($commit), $(origine "$nom" fichiers) fichiers vérifiés dans $SOURCES/$nom"
}

source_epinglee() { # NOM : la source vérifiée, téléchargée si besoin
	if [ -d "$SOURCES/$1" ]; then controler_source "$1" "$SOURCES/$1"; else recuperer_epinglee "$1" >&2; fi
}

compiler() { # NOM SOURCE SORTIE
	"$ICI/$1/recette.sh" construire "$2" "$3"
}

sans_reseau() {
	if unshare -rn true 2>/dev/null; then unshare -rn "$@"; else "$@"; fi
}

jeux() { # NOM BINAIRES SORTIE
	local out="$3" d="$DONNEES" recette="$ICI/$1/recette.sh"
	local post=("$recette" positionner "$2") conv=("$recette" convertir "$2")
	rm -rf "$out"
	mkdir -p "$out"
	local r="$d/rinex" b="$d/rcvraw"
	sans_reseau "${post[@]}" -p 0 -o "$out/j1-seul.pos" "$r/07590920.05o" "$r/07590920.05n" 2>/dev/null
	sans_reseau "${post[@]}" -p 2 -f 2 -o "$out/j2-cinematique.pos" "$r/07590920.05o" "$r/30400920.05o" "$r/07590920.05n" 2>/dev/null
	sans_reseau "${post[@]}" -p 3 -f 2 -o "$out/j3-statique.pos" "$r/07590920.05o" "$r/30400920.05o" "$r/07590920.05n" 2>/dev/null
	sans_reseau "${conv[@]}" -r rtcm3 -tr 2012/10/14 0:00:00 -d "$out" -o "$out/j4-rtcm3.obs" -n "$out/j4-rtcm3.nav" "$b/GMSD7_20121014.rtcm3" >/dev/null 2>&1
	sans_reseau "${conv[@]}" -r rtcm2 -tr 2009/12/18 23:20 -d "$out" -o "$out/j5-rtcm2.obs" -n "$out/j5-rtcm2.nav" "$b/testglo.rtcm2" >/dev/null 2>&1
	sans_reseau "${conv[@]}" -r ubx -d "$out" -o "$out/j6-ubx.obs" -n "$out/j6-ubx.nav" "$b/ubx_20080526.ubx" >/dev/null 2>&1
	ls "$out"
}

epingler() { # NOM GIT ETIQUETTE : écrit la version dans tiers/NOM/ depuis le clone GIT
	local nom="$1" d="$ICI/$1" tmp licence avant apres
	licence="$(origine "$nom" licence_fichier)"
	avant="$(empreinte_de "$nom" "$licence")"
	tmp="$(mktemp -d "$BUILD/epingler-$nom.XXXXXX")"
	copier_selection "$nom" "$2" "$tmp/source"
	manifeste "$tmp/source" >"$tmp/MANIFESTE"
	apres="$(awk -v f="$licence" 'substr($0, 67) == f { print $1 }' "$tmp/MANIFESTE")"
	[ -n "$apres" ] || { echo "$nom $3 : fichier de licence $licence absent, rien n'est changé" >&2; rm -rf "$tmp"; return 1; }
	cat "$tmp/MANIFESTE" >"$d/MANIFESTE.sha256"
	sed -i -e "s|^etiquette=.*|etiquette=$3|" -e "s|^commit=.*|commit=$(git -C "$2" rev-parse HEAD)|" \
		-e "s|^epingle=.*|epingle=$(date -u +%Y-%m-%d)|" -e "s|^fichiers=.*|fichiers=$(wc -l <"$tmp/MANIFESTE")|" "$d/ORIGINE"
	rm -rf "${SOURCES:?}/$nom"
	mkdir -p "$SOURCES"
	mv "$tmp/source" "$SOURCES/$nom"
	rm -rf "$tmp"
	echo "tiers/$nom : $3 ($(origine "$nom" commit)), $(origine "$nom" fichiers) fichiers"
	[ "$avant" = "$apres" ] ||
		echo "ATTENTION : le texte de la licence a changé. Le relire, puis corriger LICENCE.md (nouvelle empreinte $apres)" >&2
}

essai() { # le contrôle « verifier » lui-même, sur une copie jetable du dépôt : chaque faute est refusée
	local r c echecs=0 n=0 faux vbsd
	r="$(mktemp -d "$BUILD/essai.XXXXXX")"
	# shellcheck disable=SC2064
	trap "rm -rf '$r'" EXIT
	c="$r/copie"
	copie() {
		rm -rf "$c"
		mkdir -p "$c"
		{
			fichiers_tiers
			printf '%s\n' THIRD_PARTY.md .gitignore
			git -C "$ICI/.." ls-files -- '*Dockerfile'
			local x
			for x in $(noms); do origine "$x" aussi; done
			for x in "$ICI"/fiches/*.md; do versions_des_fiches "$x" | cut -f2; done
		} | sort -u | while IFS= read -r x; do
			[ ! -f "$ICI/../$x" ] || (cd "$ICI/.." && cp --parents -p "$x" "$c/")
		done
		git -C "$c" init -q
	}
	attendu() { # NOM_DE_L_ESSAI « texte du refus » ou vide si tout doit passer
		local s rc=0
		n=$((n + 1))
		s="$(env -u TIERS_SOURCES -u TIERS_BUILD "$c/tiers/tiers.sh" verifier 2>&1)" || rc=$?
		if { [ -z "$2" ] && [ "$rc" = 0 ]; } || { [ -n "$2" ] && [ "$rc" != 0 ] && grep -qF -- "$2" <<<"$s"; }; then return 0; fi
		printf 'essai « %s » : inattendu (code %s, voulu « %s »)\n%s\n' "$1" "$rc" "$2" "$s" >&2
		echecs=$((echecs + 1))
	}
	faux="$(printf '1%.0s' {1..40})"
	vbsd="$(origine mrtklib aussi | grep vbsd)"
	copie; attendu "dépôt intact" ""
	echo 'int main(void);' >"$c/tiers/rtklib-ex/lambda.c"; attendu "source étrangère" "fichier hors de la convention"
	copie; mkdir "$c/tiers/versions"; echo x >"$c/tiers/versions/mrtklib.ORIGINE"; attendu "ancien rangement" "fichier hors de la convention"
	copie; echo 'int x;' >"$c/tiers/vbsd/autre.c"; attendu "source dans le dossier d'un moteur" "fichier hors de la convention"
	copie; echo x >"$c/tiers/notes.txt"; attendu "fichier de plus à la racine" "fichier hors de la convention"
	copie; mkdir -p "$c/tiers/fiches"; echo 'int x;' >"$c/tiers/fiches/recette.sh"; attendu "source parmi les fiches" "fichier hors de la convention"
	copie; sed -i 's/^\(commit=.\{12\}\).*/\1/' "$c/tiers/rtklib-ex/ORIGINE"; attendu "commit tronqué" "commit incomplet"
	copie; echo etiquette=v0.0.1 >>"$c/tiers/mrtklib/ORIGINE"; attendu "deux versions dans ORIGINE" "une fois, et une seule"
	copie; sed -i "s/^ARG MRTKLIB_COMMIT=.*/ARG MRTKLIB_COMMIT=$faux/" "$c/$vbsd"; attendu "autre commit dans vbsd" "mettre les deux à la même version"
	copie; sed -i '/^ARG MRTKLIB_/d' "$c/$vbsd"; attendu "version retirée de vbsd" "n'emploie pas la version épinglée"
	copie; seq 1 200000 >>"$c/c/rtkc-hub/src/moteurs.c"; attendu "version en tête d'un gros fichier" ""
	copie; sed -i "s/$(origine rtklib-ex commit)/$faux/" "$c/THIRD_PARTY.md"; attendu "autre commit dans l'inventaire" "THIRD_PARTY.md l'inscrit"
	copie; sed -i "s/\"$(origine rtklib-ex etiquette)\"/\"v0.0.1\"/" "$c/c/rtkc-hub/src/moteurs.c"; attendu "autre version dans le hub" "n'emploie pas la version épinglée"
	copie; echo "commit $faux" >>"$c/tiers/mrtklib/LISEZMOI.md"; attendu "autre commit dans le guide" "un autre commit est écrit"
	copie; sed -i 1d "$c/tiers/mrtklib/MANIFESTE.sha256"; attendu "manifeste raccourci" "manifeste incohérents"
	copie; rm "$c/tiers/mrtklib/LICENCE.md"; attendu "licence absente" "LICENCE.md absent"
	copie; sed -i "s/$(empreinte_de rtklib-ex license.txt)/$faux$faux/" "$c/tiers/rtklib-ex/LICENCE.md"; attendu "autre texte de licence" "LICENCE.md ne porte pas"
	copie; cp "$c/tiers/mrtklib/recette.sh" "$c/tiers/mrtklib/lanceur.sh"; attendu "lanceur d'un outil d'essai" "n'a pas de lanceur"
	copie; sed -i 's/image: mongo:7/image: mongo:8/' "$c/docker-compose.yml"; attendu "fiche périmée" "mongo:7 n'est pas dans docker-compose.yml"
	copie; cp -r "$c/tiers/mrtklib" "$c/tiers/autre"; sed -i 's/^nom=.*/nom=autre/' "$c/tiers/autre/ORIGINE"; attendu "même logiciel en double" "dans deux dossiers"
	# Un logiciel de plus n'a besoin que de son dossier ; sa source téléchargée est contrôlée aussi.
	copie
	sed -i -e 's/^nom=.*/nom=nouveau/' -e 's|^depot=.*|depot=https://example.org/nouveau.git|' -e '/^aussi=/d' \
		-e 's/^fichiers=.*/fichiers=1/' -e 's/^licence_fichier=.*/licence_fichier=LICENSE/' "$c/tiers/mrtklib/ORIGINE"
	mv "$c/tiers/mrtklib" "$c/tiers/nouveau"
	mkdir -p "$c/tiers/sources/nouveau"
	echo licence >"$c/tiers/sources/nouveau/LICENSE"
	(cd "$c/tiers/sources/nouveau" && sha256sum LICENSE) >"$c/tiers/nouveau/MANIFESTE.sha256"
	{ cut -c1-64 "$c/tiers/nouveau/MANIFESTE.sha256"; origine mrtklib licence; } >"$c/tiers/nouveau/LICENCE.md"
	echo 'https://example.org/nouveau' >>"$c/THIRD_PARTY.md"
	attendu "logiciel ajouté par son seul dossier" ""
	echo autre >"$c/tiers/sources/nouveau/LICENSE"; attendu "source téléchargée changée" "fichier différent du manifeste"
	"$ICI/bibliotheques.sh" --essai || echecs=$((echecs + 1))
	[ "$echecs" = 0 ] || { echo "essai : $echecs échec(s) sur $n" >&2; return 1; }
	echo "essai : ok ($n cas)"
}

commande="${1:-}"
mkdir -p "$BUILD"
case "$commande" in
liste) for n in $(noms); do echo "$n $(origine "$n" etiquette) ($(origine "$n" licence))"; done ;;
verifier) verifier ;;
--essai) essai ;;
recuperer) connu "${2:-}" && recuperer_epinglee "$2" ;;
compiler) connu "${2:-}" && source_epinglee "$2" && compiler "$2" "$SOURCES/$2" "$BUILD/$2" && echo "programmes dans $BUILD/$2" ;;
jeux)
	connu "${2:-}"
	source_epinglee rtklib-ex && source_epinglee "$2"
	compiler "$2" "$SOURCES/$2" "$BUILD/$2" && jeux "$2" "$BUILD/$2" "${3:-$BUILD/jeux-$2}"
	;;
essayer)
	connu "${2:-}"
	nom="$2" etiquette="$3"
	source_epinglee rtklib-ex && source_epinglee "$nom"
	actuelle="$(origine "$nom" etiquette)"
	echo "== $nom : $actuelle (épinglée) contre $etiquette (bac à sable $BAC)"
	commit="$(recuperer "$nom" "$etiquette" "$BAC/$nom-$etiquette/git")"
	copier_selection "$nom" "$BAC/$nom-$etiquette/git" "$BAC/$nom-$etiquette/source"
	compiler "$nom" "$SOURCES/$nom" "$BUILD/$nom"
	compiler "$nom" "$BAC/$nom-$etiquette/source" "$BAC/$nom-$etiquette/bin"
	jeux "$nom" "$BUILD/$nom" "$BAC/$nom-$etiquette/jeux-$actuelle" >/dev/null
	jeux "$nom" "$BAC/$nom-$etiquette/bin" "$BAC/$nom-$etiquette/jeux-$etiquette" >/dev/null
	rapport="$BAC/$nom-$etiquette/rapport.md"
	python3 -I "$ICI/comparer.py" --titre "$nom $actuelle → $etiquette ($commit)" \
		--sources "$SOURCES/$nom" "$BAC/$nom-$etiquette/source" \
		"$BAC/$nom-$etiquette/jeux-$actuelle" "$BAC/$nom-$etiquette/jeux-$etiquette" >"$rapport" || true
	cat "$rapport"
	echo "rapport : $rapport"
	;;
adopter)
	connu "${2:-}"
	nom="$2" etiquette="$3" g="$BAC/$2-$3/git"
	[ -d "$g" ] || { echo "lancer d'abord : tiers/tiers.sh essayer $nom $etiquette" >&2; exit 2; }
	epingler "$nom" "$g" "$etiquette"
	;;
*) sed -n '5,37p' "$0" >&2; exit 2 ;;
esac
