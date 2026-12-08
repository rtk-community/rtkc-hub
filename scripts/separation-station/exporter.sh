#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Export de la Station C vers un dossier qui deviendra son dépôt propre, privé (mission 19,
# docs/publication/separation-station.md). Ne publie rien : aucun dépôt créé, aucun envoi, aucun
# accès réseau sauf `cargo fetch` (dépendances Rust de la référence, depuis crates.io) quand une
# vérification le demande.
#
#   scripts/separation-station/exporter.sh [options] <dossier de sortie>
#
# Options :
#   --commit REF        commit exporté (défaut : HEAD). Seuls les fichiers suivis par Git sortent.
#   --liste FICHIER     liste de ce qui part (défaut : liste.txt à côté de ce script).
#   --variante NOM      oracle (défaut) | racine
#       oracle : la Station Rust de référence et ses crates (Cargo.toml, Cargo.lock, crates/, grille
#                RAF20) sont rangées sous oracle/, « référence de test, jamais livrée » ; les chemins
#                des oracles qui la visent sont réécrits dans la copie (chemins_oracles.py), les
#                fichiers propres à cette variante viennent de depot-oracle/, et liste-oracle.txt
#                complète la liste. Décision du propriétaire du 12/12/2026.
#       racine : l'export d'avant, Station Rust à la racine (inventaire inchangé).
#   --verifier NIVEAU   aucune | construction (défaut) | essais | tout
#       construction : la Station se construit seule (gcc-14 et clang, -std=c23 -Werror), son
#                      interface et ses programmes sont identiques à ceux du dépôt du hub, et
#                      la Station Rust de référence compile (cargo check --locked --offline).
#       essais       : en plus, `make test` dans le dossier exporté (oracles Rust, corpus,
#                      comparaison au bit près, bancs sur 127.0.0.1).
#       tout         : en plus, normes, asan, valgrind et fuzz (FUZZ_SECONDS, défaut 30 s).
#   --hors-ligne        n'appelle pas `cargo fetch` (dépendances déjà présentes).
#
# Le dossier de sortie ne doit pas exister ou être vide. Code de retour 0 seulement si l'export et
# la vérification demandée sont entièrement bons.
set -euo pipefail

ICI="$(cd "$(dirname "$0")" && pwd)"
DEPOT="$(git -C "$ICI" rev-parse --show-toplevel)"
#    Marque de la copie (décisions du propriétaire du 12/12/2026) : table et valeurs prises, comme
#    depot/, dans le dossier de travail de l'outil ; le dépôt de travail garde ses noms.
MARQUE=("python3" "-I" "$ICI/../../tools/marque/marque.py")
REF=HEAD
LISTE="$ICI/liste.txt"
NIVEAU=construction
VARIANTE=oracle
HORS_LIGNE=0
SORTIE=

while [ $# -gt 0 ]; do
  case "$1" in
    --commit) REF="${2:?commit attendu}"; shift 2 ;;
    --liste) LISTE="${2:?fichier attendu}"; shift 2 ;;
    --verifier) NIVEAU="${2:?niveau attendu}"; shift 2 ;;
    --variante) VARIANTE="${2:?variante attendue}"; shift 2 ;;
    --hors-ligne) HORS_LIGNE=1; shift ;;
    -h|--help) sed -n '3,32p' "$0"; exit 0 ;;
    -*) echo "option inconnue : $1" >&2; exit 2 ;;
    *) [ -z "$SORTIE" ] || { echo "un seul dossier de sortie" >&2; exit 2; }; SORTIE="$1"; shift ;;
  esac
done
[ -n "$SORTIE" ] || { echo "usage : $0 [options] <dossier de sortie>" >&2; exit 2; }
case "$NIVEAU" in aucune|construction|essais|tout) ;; *) echo "niveau inconnu : $NIVEAU" >&2; exit 2 ;; esac
case "$VARIANTE" in oracle|racine) ;; *) echo "variante inconnue : $VARIANTE" >&2; exit 2 ;; esac

COMMIT="$(git -C "$DEPOT" rev-parse --verify "$REF^{commit}")"
mkdir -p "$SORTIE"
SORTIE="$(cd "$SORTIE" && pwd)"
case "$SORTIE/" in "$DEPOT"/*) echo "le dossier de sortie doit être hors du dépôt : $SORTIE" >&2; exit 2 ;; esac
[ -z "$(ls -A "$SORTIE")" ] || { echo "dossier de sortie non vide : $SORTIE" >&2; exit 2; }

echo "== Export de la Station C, commit $COMMIT, variante $VARIANTE"

# 1. Lecture de la liste : chemins pris, chemins retirés.
PRIS=(); RETIRES=()
while IFS= read -r ligne || [ -n "$ligne" ]; do
  ligne="${ligne%%#*}"; ligne="$(printf '%s' "$ligne" | sed 's/[[:space:]]*$//')"
  [ -n "$ligne" ] || continue
  case "$ligne" in
    *..*|/*) echo "chemin refusé dans la liste : $ligne" >&2; exit 1 ;;
    '!'*) RETIRES+=("${ligne#!}") ;;
    *) PRIS+=("$ligne") ;;
  esac
done < <(cat "$LISTE"; [ "$VARIANTE" = racine ] || cat "$ICI/liste-oracle.txt")
for p in "${PRIS[@]}" "${RETIRES[@]}"; do
  git -C "$DEPOT" cat-file -e "$COMMIT:$p" 2>/dev/null || { echo "absent du commit : $p" >&2; exit 1; }
done

# 2. Contrôles sur les noms des fichiers du commit, AVANT toute extraction : rien d'interdit
#    n'est jamais écrit sur le disque (les contenus ne sont pas lus).
#    Salle blanche : aucun fichier des zones interdites (AGENTS.md, c_port/REGLES.md § 5).
INTERDITS='^(ref-caster|docs/variante/|docs/vbs\.md$|patches/vbsd|cursor/)'
#    Secrets : aucun fichier dont le nom en annonce (les AC et clés factices des bancs sont
#    engendrées à chaque passage, jamais versionnées).
SECRETS='(^|/)(\.env(\..*)?|[^/]*\.(pem|key|p12|pfx|crt|age)|id_(rsa|ed25519|ecdsa)[^/]*|[^/]*\.auth)$'
NOMS="$(git -C "$DEPOT" -c core.quotePath=false ls-tree -r --name-only "$COMMIT" -- "${PRIS[@]}")"
#    Les noms de la salle blanche ne sont pas affichés : seulement leur nombre.
n="$(printf '%s\n' "$NOMS" | grep -cE "$INTERDITS" || true)"
if [ "$n" != 0 ]; then
  echo "ÉCHEC : la liste prend $n fichiers de la salle blanche (rien n'a été extrait)" >&2; exit 1
fi
if printf '%s\n' "$NOMS" | grep -E "$SECRETS"; then
  echo "ÉCHEC : la liste prend des fichiers qui ressemblent à des secrets (rien n'a été extrait)" >&2; exit 1
fi

# 3. Extraction des fichiers suivis par Git (rien du dossier de travail : ni compilation, ni
#    fichier oublié, ni secret local), puis les retraits de la liste.
git -C "$DEPOT" archive --format=tar "$COMMIT" -- "${PRIS[@]}" | tar -x -C "$SORTIE"
for p in "${RETIRES[@]}"; do rm -rf "${SORTIE:?}/$p"; done
#    Variante « oracle » : la Station Rust de référence, ses crates et la grille RAF20 (lue par un
#    de ses essais) passent sous oracle/ ; Cargo.toml et Cargo.lock y sont écrits plus bas.
#    RUST : racine de la Station Rust dans l'export.
RUST="$SORTIE"
if [ "$VARIANTE" = oracle ]; then
  RUST="$SORTIE/oracle"
  mkdir "$RUST"
  mv "$SORTIE/crates" "$SORTIE/espace-rover" "$RUST/"
fi
#    Liens symboliques : aucun ne doit sortir du dossier exporté.
while IFS= read -r l; do
  [ -n "$l" ] || continue
  cible="$(cd "$SORTIE/$(dirname "$l")" && realpath -m "$(readlink "$SORTIE/$l")")"
  case "$cible/" in "$SORTIE"/*) ;; *) echo "ÉCHEC : lien hors de l'export : $l" >&2; exit 1 ;; esac
done < <(cd "$SORTIE" && find . -type l | sed 's|^\./||')

# 4. Fichiers propres au dépôt séparé (les seuls qui ne viennent pas tels quels du hub) : tout
#    l'arbre depot/ d'à côté, posé à la même place dans l'export : c_port/Makefile, README.md, CI,
#    .gitignore, .gitattributes, c_port/REGLES.md, et les décisions du propriétaire du 08/12/2026
#    (REGLES.md, règles du dépôt réduites à la Station, rust-toolchain.toml). Comme avant, ces modèles sont pris dans
#    le dossier de travail de l'outil. Ils ne doivent rien écraser de ce qui vient du commit.
#    Jamais un fichier compilé de Python (__pycache__), laissé par un essai lancé dans depot/.
while IFS= read -r f; do
  [ ! -e "$SORTIE/$f" ] || { echo "ÉCHEC : depot/$f écraserait un fichier exporté du hub" >&2; exit 1; }
done < <(cd "$ICI/depot" && find . -type f -not -path "*/__pycache__/*" | sed 's|^\./||')
(cd "$ICI/depot" && tar --owner=0 --group=0 --mode=u+rw,go+r --exclude=__pycache__ -cf - .) | tar -x -C "$SORTIE" --no-same-owner
#    Variante « oracle » : depot-oracle/ par-dessus (chemins sous oracle/, mention « référence de
#    test, jamais livrée », oracle/README.md). Il ne remplace que des fichiers de depot/.
if [ "$VARIANTE" = oracle ]; then
  while IFS= read -r f; do
    [ ! -e "$SORTIE/$f" ] || [ -e "$ICI/depot/$f" ] \
      || { echo "ÉCHEC : depot-oracle/$f écraserait un fichier exporté du hub" >&2; exit 1; }
  done < <(cd "$ICI/depot-oracle" && find . -type f -not -path "*/__pycache__/*" | sed 's|^\./||')
  (cd "$ICI/depot-oracle" && tar --owner=0 --group=0 --mode=u+rw,go+r --exclude=__pycache__ -cf - .) | tar -x -C "$SORTIE" --no-same-owner
  #  Pages, CI, c_port/Makefile, .gitleaks.toml et .gitignore de depot/ : chemins sous oracle/
  #  et mention « référence de test, jamais livrée », réécrits dans la copie seulement (depot/
  #  reste leur seule source).
  python3 -I "$ICI/pages_oracle.py" "$SORTIE" \
    || { echo "ÉCHEC : réécriture des fichiers du dépôt pour oracle/" >&2; exit 1; }
  #  Chemins des oracles vers la Station Rust : réécrits dans la copie seulement.
  python3 -I "$ICI/chemins_oracles.py" reecrire "$SORTIE" \
    || { echo "ÉCHEC : réécriture des chemins des oracles" >&2; exit 1; }
fi
#    Garde (les deux variantes) : chaque chemin lu par un oracle existe dans l'export.
python3 -I "$ICI/chemins_oracles.py" controle "$SORTIE" \
  || { echo "ÉCHEC : un oracle lirait un fichier absent de l'export" >&2; exit 1; }
#    Inventaire des emprunts : depot/THIRD_PARTY.md, écrit pour la Station (mission 52) ; la liste
#    des paquets Rust (docs/tiers-rust.md) est produite plus bas, une fois les dépendances prises.
#    Espace Rust de référence : seuls membres, les crates de la Station. Le Cargo.lock du hub est
#    réduit par Cargo lui-même (il retire ce que la Station n'atteint plus, sans rien mettre à
#    jour), puis contrôlé : aucun paquet qui ne soit, à l'identique, dans celui du hub.
#    Tout Cargo de l'export, et de sa vérification, tourne avec la version de Rust fixée (rustup
#    l'installe si besoin) : ce qui est vérifié ici est ce que construira le dépôt séparé.
VERSION_RUST="$(sed -n 's/^channel = "\([0-9.]*\)"$/\1/p' "$SORTIE/rust-toolchain.toml")"
[ -n "$VERSION_RUST" ] || { echo "ÉCHEC : version de Rust illisible dans rust-toolchain.toml" >&2; exit 1; }
export RUSTUP_TOOLCHAIN="$VERSION_RUST"
RUSTC_VU="$(rustc --version | cut -d' ' -f1-2)"
[ "$RUSTC_VU" = "rustc $VERSION_RUST" ] || { echo "ÉCHEC : Rust $VERSION_RUST demandé, $RUSTC_VU obtenu" >&2; exit 1; }
echo "Rust fixé : $RUSTC_VU"
CRATES=(station-core station gnss-codec gnss-engine pairing-protocol ntrip horodate)
python3 -I "$ICI/espace_rust.py" espace <(git -C "$DEPOT" show "$COMMIT:Cargo.toml") "$RUST" "${CRATES[@]}"
git -C "$DEPOT" show "$COMMIT:Cargo.lock" > "$RUST/Cargo.lock"
#    La sortie d'erreur de Cargo n'est jamais jetée : avec Cargo 1.100, un avertissement fait
#    échouer `cargo fetch` quand sa sortie va vers /dev/null (vu le 08/12/2026).
if [ "$HORS_LIGNE" = 0 ]; then
  echo "== cargo fetch (dépendances de la référence Rust, versions du Cargo.lock du hub)"
  cargo fetch -q --manifest-path "$RUST/Cargo.toml"
else
  cargo metadata -q --offline --format-version 1 --manifest-path "$RUST/Cargo.toml" > "$RUST/.metadata.json"
  rm -f "$RUST/.metadata.json"
fi
python3 -I "$ICI/espace_rust.py" controle <(git -C "$DEPOT" show "$COMMIT:Cargo.lock") "$RUST/Cargo.lock"
python3 -I "$ICI/espace_rust.py" profils "$RUST"
#    Paquets Rust de tiers (référence et oracles) : docs/tiers-rust.md, depuis les Cargo.lock ; les
#    dépendances des oracles sont prises ici (elles ne l'étaient qu'à la vérification).
if [ "$HORS_LIGNE" = 0 ]; then
  for o in "$SORTIE"/c_port/oracle-station*/; do cargo fetch -q --locked --manifest-path "$o/Cargo.toml"; done
fi
python3 -I "$ICI/tiers.py" "$SORTIE"
#    Espace propre : Cargo ne doit plus rien signaler (aucun champ ni profil orphelin).
avert="$(cargo metadata --locked --offline --format-version 1 --manifest-path "$RUST/Cargo.toml" 2>&1 >/dev/null || true)"
if [ -n "$avert" ]; then
  printf '%s\n' "$avert" >&2; echo "ÉCHEC : Cargo signale quelque chose sur l'espace Rust exporté" >&2; exit 1
fi

# Marque : l'ancien nom est remplacé dans les textes et les chemins de la copie, hors des noms
# protégés (tools/marque/proteges.tsv). Après les contrôles de Cargo, faits avec les noms du hub.
"${MARQUE[@]}" appliquer "$SORTIE"

# Inventaire : d'où vient chaque fichier (empreintes), pour retrouver l'export plus tard et
# vérifier que le socle copié n'a pas divergé (voir la note, « Dépendances partagées »).
{
  echo "# Export de la Station C depuis le dépôt du hub"
  echo "commit $COMMIT"
  [ "$VARIANTE" = racine ] || echo "variante $VARIANTE"
  echo "liste $(git -C "$DEPOT" rev-parse "$COMMIT:scripts/separation-station/liste.txt" 2>/dev/null || echo hors-commit)"
  echo "# empreintes sha256 de chaque fichier exporté"
  (cd "$SORTIE" && find . -type f ! -name EXPORT -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sed 's|  \./|  |')
} > "$SORTIE/EXPORT"
echo "Export : $(grep -c '  ' "$SORTIE/EXPORT") fichiers dans $SORTIE"

# Contrôles de publication (mission 52) : aucun nom interdit, aucune mention de la salle blanche,
# aucun lien interne mort ; le contrôleur est celui du dépôt Station (tools/, posé par depot/).
python3 -I -B "$SORTIE/tools/controle_publication.py" --essai >/dev/null \
  || { echo "ÉCHEC : le contrôleur de publication ne passe pas son propre essai" >&2; exit 1; }
python3 -I -B "$SORTIE/tools/controle_publication.py" "$SORTIE" \
  || { echo "ÉCHEC : contrôles de publication de l'export" >&2; exit 1; }
"${MARQUE[@]}" controle "$SORTIE" \
  || { echo "ÉCHEC : l'ancien nom reste dans l'export (contrôle de la marque)" >&2; exit 1; }

[ "$NIVEAU" = aucune ] && exit 0

# 5. Vérification : la Station séparée se construit et passe ses essais seule.
#    Cargo : dépendances téléchargées d'abord (versions figées par les Cargo.lock), puis tout hors
#    ligne, comme dans la CI du hub.
echo "== Espace Rust de référence (cargo metadata --locked --offline)"
cargo metadata --locked --offline --format-version 1 --manifest-path "$RUST/Cargo.toml" >/dev/null
for o in "$SORTIE"/c_port/oracle-station*/; do
  cargo metadata --locked --offline --format-version 1 --manifest-path "$o/Cargo.toml" >/dev/null
done

TRAVAIL="$(mktemp -d "${TMPDIR:-/tmp}/separation-station.XXXXXX")"
TRAVAIL="$(cd "$TRAVAIL" && pwd -P)"
trap 'rm -rf "$TRAVAIL"' EXIT
read -r -a CIBLES_BIN <<< "$("${MARQUE[@]}" nom rtkc-station rtkc-station-master)"
PAQUET="$("${MARQUE[@]}" nom rtkc-station)"

echo "== Station Rust de référence : cargo check --locked --offline -p $PAQUET"
CARGO_TARGET_DIR="$TRAVAIL/cargo" cargo check -q --release --locked --offline \
  --manifest-path "$RUST/Cargo.toml" -p "$PAQUET"

echo "== Construction dans le dossier exporté (gcc-14 puis clang, -std=c23 -Werror)"
for cc in gcc-14 clang; do
  make -s -C "$SORTIE/c_port" -j"$(nproc)" CC="$cc" BUILD="$TRAVAIL/export-$cc" all >/dev/null
  echo "   $cc : toute la Station C construite, 0 avertissement"
done

echo "== Comparaison avec le dépôt du hub (même commit, gcc-14)"
#    Le même commit est extrait à part : la comparaison ne dépend pas du dossier de travail.
#    Les zones de salle blanche n'y sont pas extraites (même liste INTERDITS qu'à l'étape 2) : la
#    construction de la Station n'en a pas besoin, et la marque ne doit rien y écrire. tar
#    n'écrit que les fichiers de la liste.
git -C "$DEPOT" ls-tree -r -z --format='%(objecttype) %(path)' "$COMMIT" | sed -zn 's/^blob //p' |
  { grep -zEv "$INTERDITS" || true; } > "$TRAVAIL/hub.liste"
mkdir "$TRAVAIL/hub"
git -C "$DEPOT" archive --format=tar "$COMMIT" | tar -x -C "$TRAVAIL/hub" --null -T "$TRAVAIL/hub.liste"
rm -f "$TRAVAIL/hub.liste"
#    La copie du hub reçoit la même marque : seuls les noms changent, des deux côtés pareil.
"${MARQUE[@]}" appliquer "$TRAVAIL/hub" >/dev/null
#    Seul écart voulu : la page « À propos » est tirée du Cargo.lock, réduit dans le dépôt séparé.
#    Il est nommé ici, puis le dépôt du hub est construit avec le même Cargo.lock : tout le reste
#    doit être identique octet pour octet.
python3 -I "$ICI/espace_rust.py" apropos "$TRAVAIL/hub/c_port/station-reseau/gen_ui.py" "$TRAVAIL/hub" "$RUST"
cp "$RUST/Cargo.lock" "$TRAVAIL/hub/Cargo.lock"
make -s -C "$TRAVAIL/hub/c_port" -j"$(nproc)" CC=gcc-14 BUILD="$TRAVAIL/hub-gcc-14" \
  "$TRAVAIL/hub-gcc-14/gen/st_ui_data.c" "${CIBLES_BIN[@]/#/$TRAVAIL/hub-gcc-14/}" >/dev/null
cmp "$TRAVAIL/hub-gcc-14/gen/st_ui_data.c" "$TRAVAIL/export-gcc-14/gen/st_ui_data.c" \
  || { echo "ÉCHEC : l'interface web engendrée diffère (Cargo.lock, charte ou pages)" >&2; exit 1; }
echo "   interface web engendrée (st_ui_data.c) : identique"
for b in "${CIBLES_BIN[@]}"; do
  cmp "$TRAVAIL/hub-gcc-14/$b" "$TRAVAIL/export-gcc-14/$b" \
    || { echo "ÉCHEC : $b diffère de celui du dépôt du hub" >&2; exit 1; }
  echo "   $b : identique octet pour octet ($(sha256sum < "$TRAVAIL/export-gcc-14/$b" | cut -c1-16)…)"
done

case "$NIVEAU" in
  essais|tout)
    echo "== make test dans le dossier exporté (oracles, corpus, bancs sur 127.0.0.1)"
    #    Dossier de compilation par défaut (ST16BUILD) : les bancs l'attendent relatif à c_port/
    #    ($(CURDIR)/$(SRBUILD)) ; il est ignoré par le .gitignore de l'export.
    make -C "$SORTIE/c_port" ST16CARGO="$TRAVAIL/cargo" test
    ;;
esac
if [ "$NIVEAU" = tout ]; then
  for c in normes asan valgrind fuzz; do
    echo "== make $c dans le dossier exporté"
    make -C "$SORTIE/c_port" ST16CARGO="$TRAVAIL/cargo" "$c"
  done
fi
echo "== Vérification ($NIVEAU) : bonne"
