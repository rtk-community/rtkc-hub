#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Bibliothèques GNSS d'autres projets (RTKLIB-EX, MRTKLIB) : **téléchargées et vérifiées, jamais
# copiées dans le dépôt** (AGENTS.md § 4 quater ; réponse du 15/12/2026, passation § 14.1). Le dépôt
# ne garde que nos fichiers : la version épinglée (tiers/versions/NOM.ORIGINE), l'empreinte SHA-256 de
# chaque fichier gardé (tiers/versions/NOM.MANIFESTE.sha256), ce script, le comparateur et les
# rapports. Les sources vont dans tiers/sources/NOM (hors dépôt, .gitignore). Mode d'emploi :
# tiers/LISEZMOI.md.
#
#   tiers/tiers.sh verifier                     sans réseau : versions et manifestes cohérents, MRTKLIB
#                                               au commit de vbsd ; sources déjà téléchargées intactes
#   tiers/tiers.sh recuperer NOM                télécharge la version épinglée dans tiers/sources/NOM et
#                                               la vérifie (commit, chaque fichier, licence) ; refuse
#                                               au moindre écart et ne laisse alors rien
#   tiers/tiers.sh compiler NOM                 compile la version épinglée dans tiers/build/NOM
#   tiers/tiers.sh jeux NOM [SORTIE]            passe les jeux d'essai publics avec la version épinglée
#   tiers/tiers.sh essayer NOM ETIQUETTE        bac à sable : récupère la version ETIQUETTE hors du
#                                               dépôt, la compile, passe les mêmes jeux avec les deux
#                                               versions et écrit le rapport des différences
#   tiers/tiers.sh adopter NOM ETIQUETTE        épingle la version essayée (ORIGINE et manifeste de
#                                               tiers/versions ; la PR porte le rapport)
#
# NOM : rtklib-ex ou mrtklib. Les jeux d'essai sont les données publiques livrées avec RTKLIB-EX
# (test/data de sa source) : rien d'autre n'est téléchargé que les sources des bibliothèques.
# Les jeux tournent sans réseau quand « unshare -rn » est permis.
set -euo pipefail

ICI="$(cd "$(dirname "$0")" && pwd)"
BUILD="${TIERS_BUILD:-$ICI/build}"
BAC="$BUILD/bac-a-sable"
VERSIONS="$ICI/versions"
SOURCES="${TIERS_SOURCES:-$ICI/sources}"
DONNEES="$SOURCES/rtklib-ex/test/data"

depot_de() {
	case "$1" in
	rtklib-ex) echo "https://github.com/rtklibexplorer/RTKLIB.git" ;;
	mrtklib) echo "https://github.com/h-shiono/MRTKLIB.git" ;;
	*) echo "bibliothèque inconnue : $1 (rtklib-ex ou mrtklib)" >&2; exit 2 ;;
	esac
}

# Fichiers des chemins donnés qui existent (une version peut ne pas avoir tel dossier).
existants() {
	local c
	for c in "$@"; do
		[ ! -e "$c" ] || find "$c" -type f
	done
}

# Fichiers de la bibliothèque gardés dans le dépôt (chemins relatifs à la racine de sa source).
# Pas de binaires (DLL, .so, .exe), pas d'interfaces graphiques, pas de grosses données.
selection() {
	local nom="$1" src="$2"
	(
		cd "$src"
		case "$nom" in
		rtklib-ex)
			existants src app/consapp test/data/rinex test/data/rcvraw license.txt readme.txt
			;;
		mrtklib)
			existants src include apps cmake conf tests/utest tests/fuzz tests/cmake tests/consumer packaging/wasm \
				docs/getting-started/browser.md \
				CMakeLists.txt CMakePresets.json LICENSE README.md CHANGELOG.md
			[ ! -d tests/data ] || find tests/data -type f \( -name '*.in' -o -name '*.cmake' -o -name '*.toml' \
				-o -name '*.conf' -o -name '*.md' \)
			;;
		esac
	) | grep -v -E '\.(dll|so|exe|lib|a|o|obj|dylib)$|/\.git/' | LC_ALL=C sort
}

recuperer() { # NOM ETIQUETTE DOSSIER -> commit
	local depot commit
	depot="$(depot_de "$1")"
	rm -rf "$3"
	mkdir -p "$3"
	git -C "$3" init -q
	git -C "$3" fetch -q --depth 1 "$depot" "refs/tags/$2:refs/tags/$2"
	git -C "$3" -c advice.detachedHead=false checkout -q "tags/$2"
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

origine() { # NOM CLE -> valeur dans tiers/versions/NOM.ORIGINE
	sed -n "s/^$2=//p" "$VERSIONS/$1.ORIGINE"
}

# Licence attendue dans la source (vérifiée par son empreinte, comme les autres fichiers).
licence_de() {
	case "$1" in rtklib-ex) echo license.txt ;; mrtklib) echo LICENSE ;; esac
}

controler_source() { # NOM DOSSIER : chaque fichier au manifeste, aucun de plus, licence présente
	local nom="$1" d="$2" m="$VERSIONS/$1.MANIFESTE.sha256" attendus presents
	(cd "$d" && sha256sum --quiet -c "$m") || { echo "$nom : fichier différent du manifeste (voir ci-dessus)" >&2; return 1; }
	attendus="$(wc -l <"$m")"
	presents="$(cd "$d" && find . -type f | wc -l)"
	[ "$attendus" = "$presents" ] || { echo "$nom : $presents fichiers pour $attendus dans le manifeste" >&2; return 1; }
	grep -q "  $(licence_de "$nom")\$" "$m" || { echo "$nom : licence $(licence_de "$nom") absente du manifeste" >&2; return 1; }
}

verifier() {
	local ok=0 nom n
	for nom in rtklib-ex mrtklib; do
		[ -f "$VERSIONS/$nom.ORIGINE" ] && [ -f "$VERSIONS/$nom.MANIFESTE.sha256" ] ||
			{ echo "$nom : tiers/versions/$nom.ORIGINE ou .MANIFESTE.sha256 absent" >&2; ok=1; continue; }
		n="$(wc -l <"$VERSIONS/$nom.MANIFESTE.sha256")"
		if [ "$(origine "$nom" fichiers)" != "$n" ] || ! [[ "$(origine "$nom" commit)" =~ ^[0-9a-f]{40}$ ]] ||
			[ "$(origine "$nom" depot)" != "$(depot_de "$nom")" ] ||
			grep -qvE '^[0-9a-f]{64}  [^/][^ ]*$' "$VERSIONS/$nom.MANIFESTE.sha256"; then
			echo "$nom : ORIGINE et manifeste incohérents" >&2; ok=1; continue
		fi
		if [ -d "$SOURCES/$nom" ]; then
			if controler_source "$nom" "$SOURCES/$nom"; then echo "$nom : $(origine "$nom" etiquette), $n fichiers téléchargés intacts"
			else ok=1; fi
		else
			echo "$nom : $(origine "$nom" etiquette), $n fichiers au manifeste (sources non téléchargées)"
		fi
	done
	# Aucune source d'un autre projet versionnée dans le dépôt (§ 4 quater).
	if git -C "$ICI/.." ls-files --error-unmatch "tiers/sources" >/dev/null 2>&1 ||
		[ -n "$(git -C "$ICI/.." ls-files tiers | grep -vE '^tiers/(tiers\.sh|comparer\.py|LISEZMOI\.md|versions/[a-z-]+\.(ORIGINE|MANIFESTE\.sha256)|rapports/[^/]+\.md)$')" ]; then
		echo "tiers/ : fichier versionné qui n'est pas à nous :" >&2
		git -C "$ICI/.." ls-files tiers | grep -vE '^tiers/(tiers\.sh|comparer\.py|LISEZMOI\.md|versions/[a-z-]+\.(ORIGINE|MANIFESTE\.sha256)|rapports/[^/]+\.md)$' >&2 || true
		ok=1
	fi
	# MRTKLIB : la version épinglée suit le commit que compile vbsd (une seule version).
	local vbsd="$ICI/../deploy/docker/vbsd.Dockerfile" c_vbsd c_tiers
	if [ -f "$vbsd" ] && [ -f "$VERSIONS/mrtklib.ORIGINE" ]; then
		c_vbsd="$(sed -n 's/^ARG MRTKLIB_COMMIT=\([0-9a-f]\{40\}\).*/\1/p' "$vbsd")"
		c_tiers="$(origine mrtklib commit)"
		if [ "$c_vbsd" != "$c_tiers" ]; then
			echo "mrtklib : épinglée au commit $c_tiers, vbsd.Dockerfile au commit $c_vbsd : mettre les deux à la même version" >&2
			ok=1
		fi
	fi
	return $ok
}

recuperer_epinglee() { # NOM : télécharge, vérifie, pose tiers/sources/NOM (rien si un contrôle échoue)
	local nom="$1" tmp commit
	commit="$(origine "$nom" commit)"
	tmp="$(mktemp -d "$BUILD/recuperer-$nom.XXXXXX")"
	trap 'rm -rf "$tmp"' RETURN
	local c
	c="$(recuperer "$nom" "$(origine "$nom" etiquette)" "$tmp/git")"
	[ "$c" = "$commit" ] || { echo "$nom : l'étiquette $(origine "$nom" etiquette) pointe sur $c, épinglé $commit : refusé" >&2; return 1; }
	copier_selection "$nom" "$tmp/git" "$tmp/source"
	controler_source "$nom" "$tmp/source" || { echo "$nom : téléchargement refusé, rien n'est posé" >&2; return 1; }
	rm -rf "$SOURCES/$nom"
	mkdir -p "$SOURCES"
	mv "$tmp/source" "$SOURCES/$nom"
	echo "$nom : $(origine "$nom" etiquette) ($commit), $(wc -l <"$VERSIONS/$nom.MANIFESTE.sha256") fichiers vérifiés dans $SOURCES/$nom"
}

source_epinglee() { # NOM : la source vérifiée, téléchargée si besoin
	if [ -d "$SOURCES/$1" ]; then controler_source "$1" "$SOURCES/$1"; else recuperer_epinglee "$1" >&2; fi
}

compiler() { # NOM SOURCE SORTIE
	local nom="$1" src="$2" out="$3"
	mkdir -p "$out"
	case "$nom" in
	rtklib-ex)
		# Mêmes définitions que le CMakeLists.txt de RTKLIB-EX ; objets hors des sources.
		local defs=(-DENAGLO -DENAQZS -DENACMP -DENAGAL -DENAIRN -DNFREQ=3 -DNEXOBS=3 -DTRACE -DSVR_REUSEADDR -DDLL)
		local objs=() f o
		mkdir -p "$out/obj"
		# Fichiers de src/CMakeLists.txt de RTKLIB-EX (rcv/comnav.c et rcv/tersus.c n'y sont pas :
		# elle ne les compile pas). Standard C99 (-std=gnu99, ce que CMake donne pour son C_STANDARD 99).
		local rcv=()
		mapfile -t rcv < <(sed -n "s|^ *rcv/\([a-z0-9_]*\.c\)$|$src/src/rcv/\1|p" "$src/src/CMakeLists.txt")
		[ "${#rcv[@]}" -gt 0 ] || { echo "liste rcv/ introuvable dans $src/src/CMakeLists.txt" >&2; exit 1; }
		for f in "$src"/src/*.c "${rcv[@]}"; do
			o="$out/obj/$(basename "$(dirname "$f")")-$(basename "$f" .c).o"
			objs+=("$o")
			[ "$o" -nt "$f" ] || cc -std=gnu99 -O2 -fPIC -w "${defs[@]}" -I"$src/src" -c "$f" -o "$o" &
		done
		wait
		# Bibliothèque partagée, comme son CMake : les programmes redéfinissent showmsg, settime…
		cc -shared "${objs[@]}" -lm -lpthread -o "$out/librtklib.so"
		for p in rnx2rtkp convbin; do
			cc -std=gnu99 -O2 -w "${defs[@]}" -I"$src/src" "$src/app/consapp/$p/$p.c" -L"$out" -lrtklib \
				-Wl,-rpath,"$out" -lm -lpthread -o "$out/$p"
		done
		;;
	mrtklib)
		# Son propre CMakeLists.txt (C11), construit hors des sources.
		cmake -S "$src" -B "$out/cmake" -DCMAKE_BUILD_TYPE=Release >"$out/cmake.log" 2>&1
		cmake --build "$out/cmake" -j"$(nproc)" --target mrtk >"$out/build.log" 2>&1
		cp "$out/cmake/mrtk" "$out/mrtk"
		;;
	esac
}

sans_reseau() {
	if unshare -rn true 2>/dev/null; then unshare -rn "$@"; else "$@"; fi
}

jeux() { # NOM BINAIRES SORTIE
	local nom="$1" bin="$2" out="$3" post conv d="$DONNEES"
	rm -rf "$out"
	mkdir -p "$out"
	if [ "$nom" = rtklib-ex ]; then post=("$bin/rnx2rtkp"); conv=("$bin/convbin"); else post=("$bin/mrtk" post); conv=("$bin/mrtk" convert); fi
	local r="$d/rinex" b="$d/rcvraw"
	sans_reseau "${post[@]}" -p 0 -o "$out/j1-seul.pos" "$r/07590920.05o" "$r/07590920.05n" 2>/dev/null
	sans_reseau "${post[@]}" -p 2 -f 2 -o "$out/j2-cinematique.pos" "$r/07590920.05o" "$r/30400920.05o" "$r/07590920.05n" 2>/dev/null
	sans_reseau "${post[@]}" -p 3 -f 2 -o "$out/j3-statique.pos" "$r/07590920.05o" "$r/30400920.05o" "$r/07590920.05n" 2>/dev/null
	sans_reseau "${conv[@]}" -r rtcm3 -tr 2012/10/14 0:00:00 -d "$out" -o "$out/j4-rtcm3.obs" -n "$out/j4-rtcm3.nav" "$b/GMSD7_20121014.rtcm3" >/dev/null 2>&1
	sans_reseau "${conv[@]}" -r rtcm2 -tr 2009/12/18 23:20 -d "$out" -o "$out/j5-rtcm2.obs" -n "$out/j5-rtcm2.nav" "$b/testglo.rtcm2" >/dev/null 2>&1
	sans_reseau "${conv[@]}" -r ubx -d "$out" -o "$out/j6-ubx.obs" -n "$out/j6-ubx.nav" "$b/ubx_20080526.ubx" >/dev/null 2>&1
	ls "$out"
}

epingler() { # NOM GIT ETIQUETTE : écrit tiers/versions/NOM.* depuis le clone GIT
	local tmp
	tmp="$(mktemp -d "$BUILD/epingler-$1.XXXXXX")"
	copier_selection "$1" "$2" "$tmp/source"
	manifeste "$tmp/source" >"$VERSIONS/$1.MANIFESTE.sha256"
	# Clé facultative écrite à la main (bibliothèque du système demandée), gardée d'une version à l'autre.
	local demande; demande="$(origine "$1" demande)"
	cat >"$VERSIONS/$1.ORIGINE" <<FIN
nom=$1
depot=$(depot_de "$1")
etiquette=$3
commit=$(git -C "$2" rev-parse HEAD)
epingle=$(date -u +%Y-%m-%d)
fichiers=$(wc -l <"$VERSIONS/$1.MANIFESTE.sha256")
FIN
	[ -z "$demande" ] || echo "demande=$demande" >>"$VERSIONS/$1.ORIGINE"
	rm -rf "$SOURCES/$1"
	mkdir -p "$SOURCES"
	mv "$tmp/source" "$SOURCES/$1"
	rm -rf "$tmp"
	echo "tiers/versions/$1 : $3 ($(origine "$1" commit)), $(origine "$1" fichiers) fichiers"
}

commande="${1:-}"
mkdir -p "$BUILD"
case "$commande" in
verifier) verifier ;;
recuperer) depot_de "$2" >/dev/null && recuperer_epinglee "$2" ;;
compiler) source_epinglee "$2" && compiler "$2" "$SOURCES/$2" "$BUILD/$2" && echo "programmes dans $BUILD/$2" ;;
jeux)
	source_epinglee rtklib-ex && source_epinglee "$2"
	compiler "$2" "$SOURCES/$2" "$BUILD/$2" && jeux "$2" "$BUILD/$2" "${3:-$BUILD/jeux-$2}"
	;;
essayer)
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
	nom="$2" etiquette="$3" g="$BAC/$2-$3/git"
	[ -d "$g" ] || { echo "lancer d'abord : tiers/tiers.sh essayer $nom $etiquette" >&2; exit 2; }
	epingler "$nom" "$g" "$etiquette"
	;;
*) sed -n '2,26p' "$0" >&2; exit 2 ;;
esac
