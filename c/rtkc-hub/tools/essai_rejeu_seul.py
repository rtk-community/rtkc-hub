#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Les anciennes commandes ne peuvent plus réécrire les références publiées."""
import os
from pathlib import Path
import re
import subprocess
import sys

RACINE = Path(__file__).resolve().parents[1]
RETIRES = {
    'oracle-transform', 'compare-transform-figer', 'compare-gnss-figer',
    'oracle-effets-figer', 'oracle-gnss-figer', 'banc-figer',
    'verif-hub-complet-figer', 'verif-integration-figer', 'verif-csp-figer',
    'verif-integration-rust', 'sql-rust', 'mcp-tools', 'pages', 'routes',
}
REJEUX = {
    'compare-transform-fige', 'compare-gnss-fige', 'rust-fige-check', 'oracle-fige-check',
    'banc', 'verif-hub-complet', 'verif-integration-c', 'contre-integration-c',
    'verif-csp', 'sql-rust-check', 'mcp-tools-check', 'pages-check', 'routes-check',
}


def sortie(*args):
    env = os.environ.copy()
    for cle in ('MAKEFLAGS', 'MFLAGS', 'MAKELEVEL'):
        env.pop(cle, None)
    return subprocess.check_output(args, cwd=RACINE, env=env, text=True)


def main():
    # Lire les règles développées sans exécuter de recette, même sur une ancienne version.
    regles = sortie('make', '-pn', 'mcp-tools-check')
    cibles = set(re.findall(r'^([a-z][-a-z0-9]+):', regles, re.M))
    erreurs = [f'cible encore présente : {n}' for n in sorted(RETIRES & cibles)]
    erreurs += [f'rejeu absent : {n}' for n in sorted(REJEUX - cibles)]
    for script, options, interdit in (
        ('tools/verif_integration.py', ['rejouer'], '--figer'),
        ('tools/verif_csp.py', [], '--figer'),
        ('tools/verif_hub_complet.py', [], '--figer'),
        ('tools/routes_rust.py', [], '--figer'),
        ('banc/banc.py', [], 'enregistrer'),
    ):
        try:
            aide = sortie(sys.executable, '-I', script, *options, '--help')
        except subprocess.CalledProcessError:
            erreurs.append(f'{script} : aide indisponible')
            continue
        if interdit in aide:
            erreurs.append(f'{script} propose encore {interdit}')
    for erreur in erreurs:
        print(erreur)
    print(f'rejeu seul : {len(RETIRES)} retraits, {len(REJEUX)} rejeux, 5 aides, {len(erreurs)} écart(s)')
    return int(bool(erreurs))


if __name__ == '__main__':
    sys.exit(main())
