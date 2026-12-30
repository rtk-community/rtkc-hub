#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Le hub C sans le hub Rust (sortie du Rust, étape 1 : docs/hub-c/sortie-du-rust.md).
#
# Copie le dépôt (fichiers suivis et nouveaux, tels qu'ils sont sur le disque, sans les fichiers
# ignorés) dans DOSSIER, SANS crates/hub : ses données (migrations SQL, fichiers servis) sont posées
# là où l'étape 4 les mettra (c/rtkc-hub/migrations, c/rtkc-hub/static), crates/hub est
# retiré du workspace Cargo, puis les CIBLES du hub C y sont lancées. Rien n'est lu dans le dépôt
# d'origine pendant les essais.
#
# Contrôles en plus des cibles :
#   - aucun fichier de crates/hub dans la copie ;
#   - les comparaisons au Rust de make check lisent les références figées (tests/reference-rust,
#     étape 4) et passent sans le Rust ; reference-rust-check vérifie leurs sommes ;
#   - les preuves qui demandent le hub Rust vivant (make verif-hub-complet-rust,
#     verif-integration-rust, oracle, compare-*) échouent clairement ; dans make valgrind, seules
#     les lignes qui lancent l'oracle GNSS sont sautées (et le disent), les essais C sous valgrind
#     tournent ; les cibles dont le côté Rust est figé avec ses effets (CIBLES_GEL_EFFETS, étape 6)
#     le rejouent, sans rien sauter.
#
#   tools/essai_sans_rust.sh DOSSIER_VIDE [cibles…]       (défaut : normes check valgrind essai-image banc)
set -euo pipefail
[ $# -ge 1 ] || { echo "usage : $0 DOSSIER_VIDE [cibles…]" >&2; exit 2; }
ICI="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEPOT="$(cd "$ICI/../.." && pwd)"
DEST="$1"; shift
CIBLES=("$@")
[ ${#CIBLES[@]} -gt 0 ] || CIBLES=(normes check valgrind essai-image banc)
mkdir -p "$DEST"
[ -z "$(ls -A "$DEST")" ] || { echo "essai_sans_rust : $DEST n'est pas vide" >&2; exit 2; }
DEST="$(cd "$DEST" && pwd)"

echo "== Copie du dépôt sans crates/hub dans $DEST"
# Les bibliothèques des pages (hors dépôt) partent avec les fichiers servis.
TIERS_STATIC="$DEPOT/crates/hub/static" "$DEPOT/tiers/bibliotheques.sh" leaflet echarts maplibre
# Fichiers suivis et nouveaux non ignorés (tout, sauf crates/hub).
git -C "$DEPOT" ls-files -z --cached --others --exclude-standard \
  | grep -zv -e '^crates/hub/' \
  | tar -C "$DEPOT" --null --no-recursion -T - -cf - | tar -xf - -C "$DEST"
mkdir -p "$DEST/c/rtkc-hub/migrations" "$DEST/c/rtkc-hub/static"
(cd "$DEPOT/crates/hub/migrations" && tar -cf - .) | tar -xf - -C "$DEST/c/rtkc-hub/migrations"
(cd "$DEPOT/crates/hub/static" && tar -cf - .) | tar -xf - -C "$DEST/c/rtkc-hub/static"
sed -i 's|"crates/horodate", "crates/hub", |"crates/horodate", |' "$DEST/Cargo.toml"

# Contrôles : un échec est compté, il n'arrête pas l'essai.
set +e
echecs=0
controle() { # nom, condition (code de retour)
	if [ "$2" -eq 0 ]; then echo "  ok    $1"; else echo "  ÉCHEC $1"; echecs=$((echecs + 1)); fi
}
[ ! -e "$DEST/crates/hub" ]; controle "aucun crates/hub dans la copie" $?
! grep -q '"crates/hub"' "$DEST/Cargo.toml"; controle "crates/hub hors du workspace Cargo de la copie" $?
diff -r -q "$DEPOT/crates/hub/migrations" "$DEST/c/rtkc-hub/migrations" >/dev/null; controle "migrations copiées octet pour octet" $?

H="$DEST/c/rtkc-hub"
# Autant de jeux figés dans la copie que dans le dépôt (tests/reference-rust/<jeu>/) ; ceux que la
# copie publique n'a pas sont déclarés dans tests/reference-rust/LISEZ-MOI (« Absents de cette copie »).
JEUX=$(find "$DEPOT/c/rtkc-hub/tests/reference-rust" -mindepth 1 -maxdepth 1 -type d | wc -l)
sortie=$(make -s -C "$H" reference-rust-check sql-rust-check routes-check pages-check mcp-tools-check 2>&1); r=$?
[ "$r" -eq 0 ]; controle "comparaisons statiques au Rust : vertes sans le Rust (références figées)" $?
for c in "reference-rust-check : $JEUX jeux" "sql-rust-check : 587 requêtes identiques à celles du Rust (référence figée)" \
	"pages-check : gabarits identiques à ceux du Rust (référence figée)" \
	"mcp-tools-check : table des outils identique à celle du Rust figée" "routes-check : 270 routes du routeur Rust"; do
	grep -qF "$c" <<<"$sortie"; controle "« $c »" $?
done
grep -q "routes-coherence : .* 0 écart(s)" <<<"$sortie"; controle "cohérence de la table des routes vérifiée sans le Rust" $?
for c in verif-hub-complet-rust verif-integration-rust verif-csp-rust banc-rust banc-figer banc-temoin; do
	sortie=$(make -s -C "$H" $c 2>&1) && r=0 || r=$?
	[ "$r" -ne 0 ] && grep -q "$c : impossible, hub Rust absent" <<<"$sortie"; controle "$c : échec clair" $?
done
# Jeux figés absents de cette copie : les cibles qui en ont besoin échouent clairement.
if grep -q '^- `verif-integration`' "$H/tests/reference-rust/LISEZ-MOI" 2>/dev/null; then
	sortie=$(make -s -C "$H" verif-integration 2>&1) && r=0 || r=$?
	[ "$r" -ne 0 ] && grep -q "verif-integration : jeu figé absent de cette copie" <<<"$sortie"
	controle "verif-integration : échec clair, jeu figé absent de cette copie" $?
fi
sortie=$(make -s -C "$H" oracle 2>&1) && r=0 || r=$?
[ "$r" -ne 0 ] && grep -q "impossible, hub Rust absent" <<<"$sortie"; controle "oracle : échec clair" $?
# Comparaison à l'oracle GNSS : échec clair. Dans make valgrind, plus rien n'est sauté (étape 7) :
# les cibles qui lançaient l'oracle rejouent le gel du Rust.
sortie=$(make -s -C "$H" compare-gnss-sim 2>&1) && r=0 || r=$?
[ "$r" -ne 0 ] && grep -q "compare-gnss-sim : impossible, hub Rust absent" <<<"$sortie"; controle "compare-gnss-sim : échec clair" $?
sortie=$(make -s -C "$H" valgrind-gnss-sim-net 2>&1) && r=0 || r=$?
[ "$r" -eq 0 ] && grep -q "test_gnss_sim_net : .* 0 échec(s)" <<<"$sortie" \
	&& grep -q "valgrind-gnss-sim-net : 75 relevés du Rust rejoués depuis le gel" <<<"$sortie" \
	&& grep -q "valgrind-caster-factice : 24 relevés du Rust rejoués depuis le gel" <<<"$sortie" \
	&& ! grep -q "SAUTÉ" <<<"$sortie"; controle "valgrind-gnss-sim-net : essai C lancé, côté Rust rejoué depuis le gel" $?
# Côté Rust figé avec ses effets (étape 6, tools/rust_fige.py) : rejoué, jamais sauté.
sortie=$(make -s -C "$H" valgrind-gnss-sim 2>&1) && r=0 || r=$?
[ "$r" -eq 0 ] && grep -q "valgrind-gnss-sim : 100 relevés du Rust rejoués depuis le gel" <<<"$sortie" \
	&& grep -q "TOTAL : 100 cas .*, 0 écarts" <<<"$sortie" && ! grep -q "SAUTÉ" <<<"$sortie"
controle "valgrind-gnss-sim : côté Rust rejoué depuis le gel, 0 écart" $?

for c in "${CIBLES[@]}"; do
	echo "== make $c (copie sans crates/hub)"
	# -k : toutes les cibles en échec sont relevées, pas seulement la première.
	if make -k -C "$H" -j"$(nproc)" "$c" > "$DEST/make-$c.log" 2>&1; then
		controle "make $c" 0
	else
		controle "make $c (journal : $DEST/make-$c.log)" 1
		grep -a "\*\*\*" "$DEST/make-$c.log" | head -n 20 || true
	fi
done
# make valgrind : plus aucune cible sautée (étape 7). Une cible dont le jeu figé manque à cette
# copie (tests/reference-rust/LISEZ-MOI) échoue clairement, après son essai C sous valgrind.
if [ -f "$DEST/make-valgrind.log" ]; then
	! grep -q "SAUTÉ" "$DEST/make-valgrind.log"; controle "make valgrind : aucune comparaison sautée" $?
	for c in valgrind-ppp valgrind-ginan; do
		if grep -q "^- \`oracle-[a-z]*/$c" "$H/tests/reference-rust/LISEZ-MOI" 2>/dev/null; then
			grep -q "$c : jeu figé absent de cette copie" "$DEST/make-valgrind.log"
			controle "make valgrind : $c, échec clair (jeu figé absent de cette copie)" $?
		fi
	done
fi
echo "essai_sans_rust : $echecs échec(s)"
[ "$echecs" -eq 0 ]
