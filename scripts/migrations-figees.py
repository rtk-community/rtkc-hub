#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Une migration du hub déjà dans la référence ne change plus jamais, et une nouvelle vient après elle.

    python3 -I scripts/migrations-figees.py [RÉFÉRENCE]      (par défaut : origin/main)

Une base qui a appliqué une migration garde son numéro et son empreinte (SHA-384 du fichier, table
_sqlx_migrations) ; le hub, C comme Rust, refuse de démarrer si le fichier a changé depuis. Ce
contrôle compare chaque migration de RÉFÉRENCE (crates/hub/migrations/NNNN_*.sql) au fichier du même
nom dans l'arbre de travail : absent, renuméroté ou modifié d'un seul octet = échec. Un changement de
schéma passe par une NOUVELLE migration, dont le numéro est plus grand que tous ceux de RÉFÉRENCE. Un
numéro glissé au milieu passe au démarrage (le hub rattrape les absentes), mais la restauration d'une
sauvegarde faite entre-temps est refusée : « historique de la copie incomplet ou incompatible »
(hubctl migrate-restore, c/rtkc-hub/src/migrate.c). Deux chantiers qui ont réservé des numéros se
publient donc dans l'ordre, ou le second renumérote. Les commentaires de travail cités par une ancienne migration
sont retirés à l'export public (tools/export-public/remplacements.tsv), jamais dans le fichier.
"""
import hashlib
import re
import subprocess
import sys
from pathlib import Path

DOSSIER = 'crates/hub/migrations'


def git(*args):
    return subprocess.run(['git', *args], capture_output=True, check=True).stdout


def main():
    ref = sys.argv[1] if len(sys.argv) > 1 else 'origin/main'
    racine = Path(git('rev-parse', '--show-toplevel').decode().strip())
    noms = [n for n in git('ls-tree', '--name-only', f'{ref}:{DOSSIER}').decode().splitlines()
            if re.match(r'^\d+_.*\.sql$', n)]
    if not noms:
        print(f'migrations-figees : aucune migration dans {ref}:{DOSSIER}')
        return 1
    echecs = []
    for n in noms:
        ici = racine / DOSSIER / n
        ref_octets = git('show', f'{ref}:{DOSSIER}/{n}')
        if not ici.is_file():
            echecs.append(f'{n} : absente (retirée ou renumérotée)')
        elif hashlib.sha384(ici.read_bytes()).digest() != hashlib.sha384(ref_octets).digest():
            echecs.append(f'{n} : modifiée (empreinte différente de {ref})')
    derniere = max(noms, key=lambda n: int(n.split('_', 1)[0]))
    for f in sorted((racine / DOSSIER).glob('*.sql')):
        m = re.match(r'^(\d+)_', f.name)
        if m and f.name not in noms and int(m[1]) <= int(derniere.split('_', 1)[0]):
            echecs.append(f'{f.name} : nouvelle, mais numérotée avant {derniere}, déjà dans {ref} (à renuméroter après elle)')
    for e in echecs:
        print(f'  ÉCHEC {e}')
    print(f'migrations-figees : {len(noms)} migrations de {ref} vérifiées, {len(echecs)} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
