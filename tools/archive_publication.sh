#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Archive des sources d'une version du hub : c'est le fichier publié, celui dont l'empreinte est
# signée (docs/publication.md). Lancé par le flux .github/workflows/publication.yml.
#
#   tools/archive_publication.sh <version> <dossier de sortie> [révision]
#
#   <version>   X.Y.Z, X.Y.Z-rc.N ou X.Y.Z-essai (essai à blanc) ;
#   [révision]  commit ou étiquette à archiver, HEAD par défaut.
#
# Écrit <dossier de sortie>/rtkc-hub-<version>.tar.gz, dont tous les fichiers sont rangés sous
# rtkc-hub-<version>/, et affiche la ligne « <empreinte SHA-256>  rtkc-hub-<version>.tar.gz ».
#
# L'archive est faite par « git archive », à partir du commit et de rien d'autre : fichiers suivis
# seulement, date du commit, pas de nom d'utilisateur ; « gzip -n » n'écrit ni nom ni date. Elle est
# fabriquée deux fois et les deux résultats doivent être identiques. Refus si un fichier
# .gitattributes retire ou réécrit des fichiers à l'export (export-ignore, export-subst, ident,
# eol=crlf, filter, working-tree-encoding : « git archive » les applique tous), si les fichiers
# .gitattributes ne peuvent pas être lus, ou si le nombre de fichiers de l'archive n'est pas celui
# du commit. Les fins de ligne ne dépendent pas des réglages de la machine (core.autocrlf, core.eol
# fixés ici). Limite : le contenu de l'archive n'est pas recomparé fichier par fichier au commit ;
# c'est la liste d'attributs refusés ci-dessus qui tient lieu de garantie.
# On ne signe jamais l'archive « Source code » que GitHub fabrique à la demande : ses octets ne
# sont pas garantis stables.
set -euo pipefail

refus() { echo "REFUS : $*" >&2; exit 1; }

if [ $# -lt 2 ] || [ $# -gt 3 ]; then
  sed -n '3,/^set -euo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2
  exit 2
fi
version="$1"; sortie="$2"; revision="${3:-HEAD}"
[[ "$version" =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(-rc\.[1-9][0-9]*|-essai)?$ ]] \
  || refus "version « $version » : X.Y.Z, X.Y.Z-rc.N ou X.Y.Z-essai attendu"
[ -d "$sortie" ] || refus "dossier de sortie absent : $sortie"
racine="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
commit="$(git -C "$racine" rev-parse --verify --quiet "$revision^{commit}")" || refus "révision inconnue : $revision"

# Attributs que « git archive » applique et qui changent les octets ou la liste des fichiers. Une
# ligne de commentaire ne compte pas ; un attribut retiré (« -ident », « !filter ») non plus.
# « git grep » rend 0 (trouvé), 1 (rien) ou plus (lecture impossible) : seul 1 laisse passer.
attributs='^[[:space:]]*[^#[:space:]].*[[:space:]](export-ignore|export-subst|ident|eol=crlf|filter|working-tree-encoding)(=[^[:space:]]*)?([[:space:]]|$)'
trouve=0
git -C "$racine" grep -n -E "$attributs" "$commit" -- '.gitattributes' '**/.gitattributes' >&2 || trouve=$?
case "$trouve" in
  0) refus "un fichier .gitattributes change le contenu de l'export (lignes ci-dessus) : l'archive ne serait pas l'arbre du commit" ;;
  1) ;;
  *) refus "fichiers .gitattributes illisibles (git grep : code $trouve) : rien n'est fabriqué" ;;
esac

nom="rtkc-hub-$version"
fabriquer() {
  git -C "$racine" -c tar.umask=0022 -c core.autocrlf=false -c core.eol=lf archive --format=tar --prefix="$nom/" "$commit" | gzip -n -9 > "$1"
}
travail="$(mktemp -d "$sortie/.archive.XXXXXXXXXX")"
trap 'rm -rf -- "$travail"' EXIT
fabriquer "$travail/a.tar.gz"
fabriquer "$travail/b.tar.gz"
cmp -s "$travail/a.tar.gz" "$travail/b.tar.gz" || refus "deux fabrications de l'archive donnent deux fichiers différents"

attendus="$(git -C "$racine" ls-tree -r --name-only "$commit" | wc -l)"
obtenus="$(tar -tzf "$travail/a.tar.gz" | grep -vc '/$' || true)"
if [ "$attendus" -le 0 ] || [ "$obtenus" != "$attendus" ]; then
  refus "l'archive contient $obtenus fichiers, le commit en suit $attendus"
fi
hors="$(tar -tzf "$travail/a.tar.gz" | grep -vc "^$nom/" || true)"
if [ "$hors" != 0 ]; then
  refus "$hors fichier(s) de l'archive hors du dossier $nom/"
fi

mv -f -- "$travail/a.tar.gz" "$sortie/$nom.tar.gz"
(cd "$sortie" && sha256sum "$nom.tar.gz")
