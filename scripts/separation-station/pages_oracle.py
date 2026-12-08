# SPDX-License-Identifier: AGPL-3.0-or-later
"""Fichiers du dépôt Station réécrits pour la variante « oracle/ » (exporter.sh, après la pose de
depot/). La Station Rust de référence et ses crates sont sous oracle/ : les pages, la CI et le
Makefile de c_port/ qui les nomment sont ajustés dans la copie exportée, jamais dans depot/.

  python3 -I pages_oracle.py <dossier exporté>

depot/ reste la seule source de ces fichiers (aucune copie à tenir à jour en double). Chaque
remplacement doit trouver son texte exactement le nombre de fois prévu : sinon code 1, avec le
fichier et le texte, et rien n'est écrit (un fichier de depot/ changé depuis se voit tout de suite,
au lieu d'un remplacement sauté en silence).
"""
import os
import sys

REFERENCE_FR = 'référence de test, jamais livrée'
REFERENCE_EN = 'test reference, never shipped'

# fichier : [(texte de depot/, texte de la variante, nombre d'occurrences attendu)]
REGLES = {
    'c_port/Makefile': [
        ('du dépôt du hub, mission 19).',
         'du dépôt du hub, mission 19 ; variante « oracle/ »).', 1),
        ('# ---- Station C ----\n',
         '# Station Rust de référence (oracles des preuves) : sous ../oracle dans ce dépôt, '
         'jamais livrée.\nST16RUST := ../oracle\n\n# ---- Station C ----\n', 1),
    ],
    '.github/workflows/station.yml': [
        ('      - uses: Swatinem/rust-cache@v2\n',
         '      - uses: Swatinem/rust-cache@v2\n        with:\n          workspaces: oracle\n', 3),
        ('          cargo fetch --locked\n',
         '          cargo fetch --locked --manifest-path oracle/Cargo.toml\n', 1),
        ("    name: référence Rust (fmt, clippy, essais)\n"
         "    if: github.event_name != 'pull_request' || github.event.pull_request.draft == false\n"
         "    runs-on: ubuntu-24.04\n"
         "    timeout-minutes: 60\n",
         "    name: référence Rust (fmt, clippy, essais)\n"
         "    if: github.event_name != 'pull_request' || github.event.pull_request.draft == false\n"
         "    runs-on: ubuntu-24.04\n"
         "    timeout-minutes: 60\n"
         "    # Station Rust de référence : dans oracle/, " + REFERENCE_FR + ".\n"
         "    defaults:\n"
         "      run:\n"
         "        working-directory: oracle\n", 1),
        ('          cargo build --locked -p rtkc-station\n',
         '          cargo build --locked --manifest-path oracle/Cargo.toml -p rtkc-station\n', 1),
        ('R="$PWD/target/debug"', 'R="$PWD/oracle/target/debug"', 1),
        ('--manifest-path Cargo.toml check', '--manifest-path oracle/Cargo.toml check', 1),
    ],
    'README.md': [
        ('| `crates/`, `c_port/oracle-station*` | la version Rust de référence, figée, jamais livrée :',
         '| [`oracle/`](oracle/README.md), `c_port/oracle-station*` | la version Rust de référence, figée, '
         + REFERENCE_FR + ' :', 1),
        ('| `crates/`, `c_port/oracle-station*` | the frozen Rust reference version, never shipped:',
         '| [`oracle/`](oracle/README.md), `c_port/oracle-station*` | the frozen Rust reference version, '
         + REFERENCE_EN + ':', 1),
    ],
    'INSTALL.md': [
        ('cargo fetch --locked                       # une fois',
         'cargo fetch --locked --manifest-path oracle/Cargo.toml   # une fois', 1),
        ('cargo fetch --locked                       # once',
         'cargo fetch --locked --manifest-path oracle/Cargo.toml   # once', 1),
        ('cargo test --locked --workspace            # essais de la Station Rust de référence',
         '(cd oracle && cargo test --locked --workspace)   # essais de la Station Rust de référence', 1),
        ('cargo test --locked --workspace            # tests of the Rust reference Station',
         '(cd oracle && cargo test --locked --workspace)   # tests of the Rust reference Station', 1),
    ],
    'REGLES.md': [
        ('| **Station Rust de référence** (`crates/`), **oracles** (`c_port/oracle-station*`) '
         '| référence des preuves de parité |',
         '| **Station Rust de référence** (`oracle/`, ' + REFERENCE_FR + '), **oracles** '
         '(`c_port/oracle-station*`) | référence des preuves de parité |', 1),
    ],
    'THIRD_PARTY.md': [
        ('| `crates/station-core/src/ui/antennes-igs.js` (produit',
         '| `oracle/crates/station-core/src/ui/antennes-igs.js` (produit', 1),
        ('| `crates/station-core/src/firmware_unicore.rs` et son port C',
         '| `oracle/crates/station-core/src/firmware_unicore.rs` et son port C', 1),
        ('| `espace-rover/releve/data/raf20.bin` (avec',
         '| `oracle/espace-rover/releve/data/raf20.bin` (avec', 1),
        ('(`raf20_ecart_crete`, `crates/gnss-engine`)', '(`raf20_ecart_crete`, `oracle/crates/gnss-engine`)', 1),
        ('La **Station Rust de référence** (`crates/`, figée, jamais livrée)',
         'La **Station Rust de référence** (`oracle/`, figée, ' + REFERENCE_FR + ')', 1),
    ],
    '.gitleaks.toml': [
        ('(crates/station-core/src/hub/tests*.rs)', '(oracle/crates/station-core/src/hub/tests*.rs)', 1),
    ],
    '.gitignore': [
        ('\n/target/\n', '\n/target/\n/oracle/target/\n', 1),
    ],
}


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    racine = sys.argv[1]
    textes, fautes = {}, []
    for rel, regles in REGLES.items():
        try:
            with open(os.path.join(racine, rel), encoding='utf-8') as f:
                t = f.read()
        except OSError:
            fautes.append('%s : fichier absent' % rel)
            continue
        for avant, apres, n in regles:
            vu = t.count(avant)
            if vu != n:
                fautes.append('%s : %d fois au lieu de %d : %r' % (rel, vu, n, avant[:70]))
                continue
            t = t.replace(avant, apres)
        textes[rel] = t
    if fautes:
        for f in fautes:
            print('réécriture impossible, ' + f)
        return 1
    for rel, t in textes.items():
        with open(os.path.join(racine, rel), 'w', encoding='utf-8', newline='\n') as f:
            f.write(t)
    print('fichiers du dépôt réécrits pour oracle/ : %d (%d remplacements)'
          % (len(textes), sum(n for r in REGLES.values() for _, _, n in r)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
