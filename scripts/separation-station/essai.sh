#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai de l'outil d'export de la Station (mission 19) : un export normal doit passer la
# vérification « construction » ; chaque export volontairement faux doit être refusé.
#
#   scripts/separation-station/essai.sh [dossier de travail]
#
# Code 0 seulement si les neuf cas donnent le résultat attendu. Aucun accès réseau sauf
# `cargo fetch` (crates.io), comme exporter.sh.
set -euo pipefail

ICI="$(cd "$(dirname "$0")" && pwd)"
TRAVAIL="${1:-$(mktemp -d "${TMPDIR:-/tmp}/essai-separation.XXXXXX")}"
mkdir -p "$TRAVAIL"
ECHECS=0

attendu() {  # attendu <bon|refus> <nom> <motif attendu dans la sortie> -- <arguments d'exporter.sh>
  local voulu="$1" nom="$2" motif="$3"; shift 4
  local sortie="$TRAVAIL/$nom" journal="$TRAVAIL/$nom.log" code=0
  rm -rf "$sortie"
  "$ICI/exporter.sh" "$@" "$sortie" > "$journal" 2>&1 || code=$?
  if { [ "$voulu" = bon ] && [ "$code" = 0 ]; } || { [ "$voulu" = refus ] && [ "$code" != 0 ]; }; then
    if grep -qE -- "$motif" "$journal"; then
      echo "ok   $nom ($voulu, code $code)"
      return
    fi
  fi
  echo "FAUX $nom : attendu $voulu avec « $motif », code $code ; fin du journal :"
  tail -n 15 "$journal" | sed 's/^/     /'
  ECHECS=$((ECHECS + 1))
}

liste_sans() {  # liste_sans <nom> <ligne retirée> : copie de liste.txt sans cette ligne
  grep -vxF -- "$2" "$ICI/liste.txt" > "$TRAVAIL/$1.txt"
  ! cmp -s "$ICI/liste.txt" "$TRAVAIL/$1.txt" || { echo "ligne absente de liste.txt : $2"; exit 1; }
}

# 1. Export normal (variante « oracle », par défaut) : construit seul, programmes identiques à ceux
#    du dépôt du hub ; la Station Rust de référence et ses crates sont sous oracle/, rien à la racine.
attendu bon normal 'Vérification \(construction\) : bonne' --
for f in oracle/README.md oracle/Cargo.toml oracle/Cargo.lock oracle/crates/station-core/Cargo.toml \
         oracle/espace-rover/releve/data/raf20.bin; do
  [ -e "$TRAVAIL/normal/$f" ] || { echo "FAUX normal : variante oracle, $f absent"; ECHECS=$((ECHECS + 1)); }
done
for f in crates Cargo.toml Cargo.lock espace-rover deploy/station/conteneur/build-image.sh; do
  [ ! -e "$TRAVAIL/normal/$f" ] || { echo "FAUX normal : variante oracle, $f présent"; ECHECS=$((ECHECS + 1)); }
done
#    Décisions du propriétaire du 08/12/2026 : version de Rust fixée et règles de travail posées.
#    La version fixée est celle avec laquelle tout l'export a été construit et vérifié.
VERSION_RUST="$(sed -n 's/^channel = "\([0-9.]*\)"$/\1/p' "$ICI/depot/rust-toolchain.toml" 2>/dev/null || true)"
#    REGLES.md attendu : celui de depot/, passé par la même réécriture que l'export (pages_oracle.py,
#    variante oracle, puis la marque) ; comparé octet pour octet.
rm -rf "$TRAVAIL/depot-oracle-attendu"; cp -a "$ICI/depot" "$TRAVAIL/depot-oracle-attendu"
{ python3 -I "$ICI/pages_oracle.py" "$TRAVAIL/depot-oracle-attendu" > /dev/null \
    && python3 -I "$ICI/../../tools/marque/marque.py" appliquer "$TRAVAIL/depot-oracle-attendu" > /dev/null; } \
  || { echo "FAUX normal : réécriture de depot/ pour oracle/ impossible"; ECHECS=$((ECHECS + 1)); }
if [ -z "$VERSION_RUST" ] \
   || ! cmp -s "$ICI/depot/rust-toolchain.toml" "$TRAVAIL/normal/rust-toolchain.toml" \
   || ! grep -qxF "Rust fixé : rustc $VERSION_RUST" "$TRAVAIL/normal.log" \
   || ! cmp -s "$TRAVAIL/depot-oracle-attendu/REGLES.md" "$TRAVAIL/normal/REGLES.md"; then
  echo "FAUX normal : rust-toolchain.toml ou REGLES.md absent, ou export non construit avec la version fixée"
  ECHECS=$((ECHECS + 1))
fi

#    Mission 52 : l'export ne touche à rien hors de son dossier. Lancé en administrateur, il
#    remplaçait /dev/null par un fichier ordinaire (page « À propos » écrite dessus, 10/12/2026).
if [ ! -c /dev/null ]; then
  echo "FAUX normal : /dev/null n'est plus un périphérique après l'export"
  ECHECS=$((ECHECS + 1))
fi

#    Mission 52 : la CI posée dans l'export fait tout ce que le dépôt Station doit prouver seul.
if ! python3 -I "$ICI/essai_ci.py" "$TRAVAIL/normal" > "$TRAVAIL/normal-ci.log" 2>&1; then
  echo "FAUX normal : CI du dépôt Station incomplète :"; sed 's/^/     /' "$TRAVAIL/normal-ci.log"
  ECHECS=$((ECHECS + 1))
fi

#    Mission 52 : pages du dépôt (README, installation, sécurité, contribution, modèles d'issue).
if ! python3 -I "$ICI/essai_pages.py" "$TRAVAIL/normal" > "$TRAVAIL/normal-pages.log" 2>&1; then
  echo "FAUX normal : pages du dépôt Station incomplètes :"; sed 's/^/     /' "$TRAVAIL/normal-pages.log"
  ECHECS=$((ECHECS + 1))
fi

#    Mission 52 : inventaire des composants tiers (THIRD_PARTY.md, docs/tiers-rust.md).
if ! python3 -I "$ICI/essai_tiers.py" "$TRAVAIL/normal" > "$TRAVAIL/normal-tiers.log" 2>&1; then
  echo "FAUX normal : inventaire des composants tiers incomplet :"; sed 's/^/     /' "$TRAVAIL/normal-tiers.log"
  ECHECS=$((ECHECS + 1))
fi

# 1 bis. Variante « racine » (l'export d'avant, réglage de l'exporteur) : Station Rust à la racine.
attendu bon racine 'Vérification \(construction\) : bonne' -- --variante racine
for f in crates/station-core/Cargo.toml Cargo.toml Cargo.lock espace-rover/releve/data/raf20.bin \
         deploy/station/conteneur/build-image.sh; do
  [ -e "$TRAVAIL/racine/$f" ] || { echo "FAUX racine : $f absent"; ECHECS=$((ECHECS + 1)); }
done
[ ! -e "$TRAVAIL/racine/oracle" ] || { echo "FAUX racine : oracle/ présent"; ECHECS=$((ECHECS + 1)); }
#    Le Cargo.lock est déplacé tel quel : le même octet pour octet dans les deux variantes.
cmp -s "$TRAVAIL/racine/Cargo.lock" "$TRAVAIL/normal/oracle/Cargo.lock" \
  || { echo "FAUX : Cargo.lock différent entre les variantes racine et oracle"; ECHECS=$((ECHECS + 1)); }

# 1 ter. Variante inconnue : refusée.
attendu refus variante-inconnue 'variante inconnue : autre' -- --variante autre --verifier aucune

# 2. Socle C oublié (moteur GNSS) : la Station C ne se construit plus.
liste_sans sans-moteur c_port/engine/src
attendu refus sans-moteur 'No rule to make target|No such file|Error|error' -- --liste "$TRAVAIL/sans-moteur.txt"

# 3. Module Rust partagé oublié (inclus par #[path] dans station-core) : la référence ne compile plus.
liste_sans sans-bail crates/storage_lease.rs
attendu refus sans-bail 'storage_lease' -- --liste "$TRAVAIL/sans-bail.txt"

# 4. Liste qui prendrait tout c_port/ (donc la zone de la salle blanche) : refusée avant extraction.
{ cat "$ICI/liste.txt"; echo c_port; } > "$TRAVAIL/salle-blanche.txt"
attendu refus salle-blanche 'fichiers de la salle blanche \(rien n.a été extrait\)' -- --liste "$TRAVAIL/salle-blanche.txt" --verifier aucune
[ ! -e "$TRAVAIL/salle-blanche/c_port" ] || { echo "FAUX salle-blanche : des fichiers ont été extraits"; ECHECS=$((ECHECS + 1)); }

# 5. Chemin qui n'existe pas dans le commit : refusé.
{ cat "$ICI/liste.txt"; echo c_port/station-inexistante; } > "$TRAVAIL/absent.txt"
attendu refus absent 'absent du commit : c_port/station-inexistante' -- --liste "$TRAVAIL/absent.txt" --verifier aucune

# 6. Liste qui prendrait une note du hub qui nomme le caster amont : refusée par les contrôles de
#    publication (mission 52), après extraction mais avant toute vérification.
{ cat "$ICI/liste.txt"; echo docs/caster-modifications.md; } > "$TRAVAIL/nom-interdit.txt"
attendu refus nom-interdit 'ÉCHEC : contrôles de publication' -- --liste "$TRAVAIL/nom-interdit.txt" --verifier aucune

# 7. Fichier lu par un oracle Rust (m_toml.rs le saute en silence s'il manque) retiré de l'export :
#    refusé, avec le chemin, au lieu d'un corpus plus petit sans le dire.
{ cat "$ICI/liste.txt"; echo '!crates/station-core/tests/fixtures/station-essai-master.toml'; } > "$TRAVAIL/fixture-absente.txt"
attendu refus fixture-absente 'chemin lu par un oracle introuvable : .*station-essai-master\.toml' -- --liste "$TRAVAIL/fixture-absente.txt" --verifier aucune

if [ "$ECHECS" = 0 ]; then
  echo "essai de l'outil d'export : 9 cas sur 9 conformes"
else
  echo "essai de l'outil d'export : $ECHECS cas non conformes"; exit 1
fi
