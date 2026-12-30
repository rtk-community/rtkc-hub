#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Les bibliothèques d'autres projets que nos programmes emploient (tiers/NOM/ORIGINE, genre=bibliotheque) :
# leurs fichiers ne sont pas dans le dépôt. Ici, et ici seulement, ils sont téléchargés (archive officielle
# de la version épinglée), vérifiés (empreinte de l'archive, puis de chaque fichier gardé) et posés à leur
# place. Au moindre écart, rien n'est posé. La construction Docker, make, cargo et la CI passent par là.
# Il faut bash, curl, tar et sha256sum ; ni git ni compilateur.
#
#   tiers/bibliotheques.sh [NOM…]        prépare ces bibliothèques (toutes par défaut) ; sans réseau si
#                                        les fichiers sont déjà là et intacts, ou l'archive au cache
#   tiers/bibliotheques.sh --verifier NOM   contrôle de son dossier, sans réseau (tiers/tiers.sh verifier)
#   tiers/bibliotheques.sh --essai       cet outil lui-même, sur une copie, sans réseau
#
# TIERS_CACHE   archives téléchargées, réemployées (tiers/cache)
# TIERS_STATIC  dossier des pages servies par le hub (celui du dépôt par défaut)
set -euo pipefail
umask 022

ICI="$(cd "$(dirname "$0")" && pwd)"
DEPOT="$(dirname "$ICI")"
CACHE="${TIERS_CACHE:-$ICI/cache}"
SOURCES="${TIERS_SOURCES:-$ICI/sources}"

origine() { sed -n "s/^$2=//p" "$ICI/$1/ORIGINE"; }

toutes() {
	local d
	for d in "$ICI"/*/; do
		[ -f "${d}ORIGINE" ] && grep -qx 'genre=bibliotheque' "${d}ORIGINE" && basename "$d"
	done
	return 0
}

statique() {
	if [ -n "${TIERS_STATIC:-}" ]; then
		echo "$TIERS_STATIC"
	elif [ -f "$DEPOT/c/rtkc-hub/static/index.html" ]; then
		echo "$DEPOT/c/rtkc-hub/static"
	else
		echo "$DEPOT/crates/hub/static"
	fi
}

destination() { # NOM : « pose=static/… » dans les pages du hub ; sinon tiers/sources/NOM
	local pose
	pose="$(origine "$1" pose)"
	case "$pose" in
	static/*) echo "$(statique)/${pose#static/}" ;;
	"") echo "$SOURCES/$1" ;;
	*) echo "$1 : « pose=$pose » inconnu" >&2; return 1 ;;
	esac
}

conforme() { # NOM DOSSIER : chaque fichier du manifeste, intact, et aucun de plus
	[ -d "$2" ] && (cd "$2" && sha256sum --status -c "$ICI/$1/MANIFESTE.sha256") 2>/dev/null &&
		[ "$(find "$2" ! -type d | wc -l)" = "$(wc -l <"$ICI/$1/MANIFESTE.sha256")" ]
}

empreinte() { sha256sum "$1" | cut -d' ' -f1; }

archive() { # NOM URL SHA256 -> chemin de l'archive vérifiée, au cache
	local f
	f="$CACHE/$3-${2##*/}"
	if [ -f "$f" ] && [ "$(empreinte "$f")" = "$3" ]; then
		echo "$f"
		return 0
	fi
	rm -f "$f"
	if ! curl -fsSL --retry 2 --connect-timeout 20 --max-time 600 -o "$f.partiel" "$2"; then
		rm -f "$f.partiel"
		cat >&2 <<-FIN
			$1 : téléchargement impossible : $2
			Vérifier l'accès à internet de cette machine (ou le proxy), puis relancer.
			Sans réseau : déposer ce fichier, pris ailleurs, sous le nom $f
		FIN
		return 1
	fi
	if [ "$(empreinte "$f.partiel")" != "$3" ]; then
		echo "$1 : empreinte différente de celle épinglée pour $2 (reçue $(empreinte "$f.partiel"), voulue $3) : refusé, rien n'est posé" >&2
		rm -f "$f.partiel"
		return 1
	fi
	mv "$f.partiel" "$f"
	echo "$f"
}

preparer() ( # NOM
	nom="$1" dest="$(destination "$1")"
	conforme "$nom" "$dest" && exit 0
	mkdir -p "$CACHE" "$(dirname "$dest")"
	if command -v flock >/dev/null; then # plusieurs make à la fois : un seul prépare
		exec 9>"$CACHE/.verrou"
		flock 9
		conforme "$nom" "$dest" && exit 0
	fi
	tmp="$(mktemp -d "$CACHE/preparer.XXXXXX")"
	pose="$(mktemp -d "$(dirname "$dest")/.preparer.XXXXXX")"
	trap 'rm -rf "$tmp" "$pose"' EXIT
	etiquette="$(origine "$nom" etiquette)"
	while read -r alias somme url; do
		f="$(archive "$nom" "${url//\{etiquette\}/$etiquette}" "$somme")" || exit 1
		mkdir -p "$tmp/$alias"
		tar -xzf "$f" --no-same-owner -C "$tmp/$alias"
	done < <(origine "$nom" archive)
	while IFS=$'\t' read -r cible source; do
		mkdir -p "$pose/$(dirname "$cible")"
		cp "$tmp/$source" "$pose/$cible"
	done < <("$ICI/$nom/recette.sh" selection)
	conforme "$nom" "$pose" || {
		(cd "$pose" && sha256sum --quiet -c "$ICI/$nom/MANIFESTE.sha256") >&2 || true
		echo "$nom : fichiers différents du manifeste : refusé, rien n'est posé" >&2
		exit 1
	}
	chmod -R u=rwX,go=rX "$pose"
	rm -rf "$dest"
	mv "$pose" "$dest"
	echo "$nom : $etiquette, fichiers vérifiés dans $dest" >&2
)

verifier() { # NOM : sans réseau
	local nom="$1" d="$ICI/$1" ok=0 cle f n licence somme etiquette depot pose dest
	refus() { echo "$nom : $*" >&2; ok=1; }
	for cle in nom genre depot etiquette epingle licence licence_fichier fichiers place memoire machines; do
		[ "$(grep -c "^$cle=." "$d/ORIGINE")" = 1 ] || refus "« $cle » doit être écrit une fois, et une seule, dans ORIGINE"
	done
	[ "$ok" = 0 ] || return 1
	[ "$(origine "$nom" nom)" = "$nom" ] || refus "ORIGINE porte un autre nom que son dossier"
	etiquette="$(origine "$nom" etiquette)" depot="$(origine "$nom" depot)" licence="$(origine "$nom" licence_fichier)"
	n="$(origine "$nom" archive | wc -l)"
	[ "$n" -ge 1 ] && [ "$(origine "$nom" archive | grep -cE '^[a-z0-9-]+ [0-9a-f]{64} https://[^ ]+$')" = "$n" ] ||
		refus "lignes « archive=NOM SHA256 https://… » absentes ou mal formées"
	[[ "$depot" =~ ^https://[^[:space:]]+$ ]] || refus "adresse du dépôt mal formée : $depot"
	[ -x "$d/recette.sh" ] || refus "recette.sh absente ou non exécutable"
	[ ! -e "$d/lanceur.sh" ] && [ ! -e "$d/essais" ] || refus "une bibliothèque n'a pas de lanceur"
	if [ "$(origine "$nom" fichiers)" != "$(wc -l <"$d/MANIFESTE.sha256")" ] ||
		grep -qvE '^[0-9a-f]{64}  [^/][^ ]*$' "$d/MANIFESTE.sha256" ||
		[ "$("$d/recette.sh" selection | cut -f1 | LC_ALL=C sort)" != "$(cut -c67- "$d/MANIFESTE.sha256" | LC_ALL=C sort)" ]; then
		refus "ORIGINE, manifeste et recette incohérents"
	fi
	somme="$(awk -v f="$licence" 'substr($0, 67) == f { print $1 }' "$d/MANIFESTE.sha256")"
	if [ -z "$somme" ]; then refus "licence $licence absente du manifeste"
	elif ! grep -qF "$somme" "$d/LICENCE.md" || ! grep -qF "$(origine "$nom" licence)" "$d/LICENCE.md"; then
		refus "LICENCE.md ne porte pas la licence d'ORIGINE et l'empreinte de $licence ($somme)"
	fi
	grep -qF "${depot%.git}" "$DEPOT/THIRD_PARTY.md" || refus "absent de THIRD_PARTY.md"
	while IFS= read -r f; do
		if [ ! -f "$DEPOT/$f" ]; then refus "« aussi=$f » : fichier absent"
		elif ! grep -qF -e "'$etiquette'" -e "\"$etiquette\"" "$DEPOT/$f" &&
			! origine "$nom" archive | cut -d' ' -f2 | grep -qFf - "$DEPOT/$f"; then
			refus "$f n'emploie pas la version épinglée ($etiquette)"
		fi
	done < <(origine "$nom" aussi)
	pose="$(origine "$nom" pose)"
	if [ -n "$pose" ]; then
		f="$(git -C "$DEPOT" ls-files -- "crates/hub/$pose" "c/rtkc-hub/$pose")"
	else
		f=""
	fi
	[ -z "$f" ] || refus "ses fichiers ne doivent pas être dans le dépôt : $f"
	[ "$ok" = 0 ] || return 1
	dest="$(destination "$nom")"
	if [ -d "$dest" ]; then
		conforme "$nom" "$dest" || { refus "fichier différent du manifeste dans $dest (relancer tiers/bibliotheques.sh $nom)"; return 1; }
		echo "$nom : $etiquette, $(origine "$nom" fichiers) fichiers préparés intacts"
	else
		echo "$nom : $etiquette, $(origine "$nom" fichiers) fichiers au manifeste (non préparés)"
	fi
}

essai() ( # sans réseau : une fausse bibliothèque, son archive prise au cache
	r="$(mktemp -d)"
	trap 'rm -rf "$r"' EXIT
	mkdir -p "$r/tiers/faux" "$r/src/package"
	cp "$ICI/bibliotheques.sh" "$r/tiers/"
	echo licence >"$r/src/package/LICENSE"
	tar -czf "$r/a.tgz" -C "$r/src" package
	s="$(empreinte "$r/a.tgz")"
	# 127.0.0.1, port 9 : rien n'y répond, donc tout vient du cache ou échoue.
	printf '%s\n' genre=bibliotheque etiquette=1 "archive=a $s https://127.0.0.1:9/a.tgz" >"$r/tiers/faux/ORIGINE"
	printf '#!/bin/sh\nprintf "LICENSE\\ta/package/LICENSE\\n"\n' >"$r/tiers/faux/recette.sh"
	chmod +x "$r/tiers/faux/recette.sh"
	(cd "$r/src/package" && sha256sum LICENSE) >"$r/tiers/faux/MANIFESTE.sha256"
	n=0 echecs=0
	attendu() { # ESSAI code_voulu texte
		local s2 rc=0
		n=$((n + 1))
		s2="$(env -u TIERS_STATIC TIERS_CACHE="$r/cache" TIERS_SOURCES="$r/sources" "$r/tiers/bibliotheques.sh" faux 2>&1)" || rc=$?
		[ "$rc" = "$2" ] && grep -qF -- "$3" <<<"$s2" && return 0
		printf 'essai « %s » : inattendu (code %s)\n%s\n' "$1" "$rc" "$s2" >&2
		echecs=$((echecs + 1))
	}
	attendu "sans réseau ni cache" 1 "téléchargement impossible"
	[ ! -e "$r/sources/faux" ] || { echo "essai : quelque chose a été posé" >&2; exit 1; }
	mkdir -p "$r/cache" && cp "$r/a.tgz" "$r/cache/$s-a.tgz"
	attendu "archive au cache, sans réseau" 0 "fichiers vérifiés"
	rm "$r/cache/$s-a.tgz"
	attendu "déjà préparée : rien à faire" 0 ""
	echo autre >"$r/sources/faux/LICENSE"
	echo faux >"$r/cache/$s-a.tgz"
	attendu "cache faux, sans réseau" 1 "téléchargement impossible"
	# Archive servie par un fichier local, à l'empreinte différente de celle épinglée.
	sed -i "s|^archive=.*|archive=a $(printf '1%.0s' {1..64}) file://$r/a.tgz|" "$r/tiers/faux/ORIGINE"
	attendu "empreinte fausse" 1 "empreinte différente"
	sed -i "s|^archive=.*|archive=a $s file://$r/a.tgz|" "$r/tiers/faux/ORIGINE"
	sed -i 's/^./0/' "$r/tiers/faux/MANIFESTE.sha256"
	attendu "fichier différent du manifeste" 1 "différents du manifeste"
	[ "$echecs" = 0 ] || { echo "essai des bibliothèques : $echecs échec(s) sur $n" >&2; exit 1; }
	echo "essai des bibliothèques : ok ($n cas)"
)

case "${1:-}" in
--essai) essai ;;
--verifier) verifier "$2" ;;
-*) sed -n '5,19p' "$0" >&2; exit 2 ;;
*)
	# shellcheck disable=SC2046
	[ $# -gt 0 ] || set -- $(toutes)
	for nom in "$@"; do
		[ -f "$ICI/$nom/ORIGINE" ] || { echo "bibliothèque inconnue : $nom" >&2; exit 2; }
		preparer "$nom"
	done
	;;
esac
