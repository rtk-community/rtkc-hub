#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essai de scripts/migrations-figees.py sur un petit dépôt temporaire : ce qu'il laisse passer et refuse.

    python3 -I scripts/essai-migrations-figees.py
"""
from itertools import product
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / 'migrations-figees.py'
PUBLIEES = {'0001_init.sql': 'SELECT 1;\n', '0198_station.sql': 'SELECT 198;\n', '0202_autre.sql': 'SELECT 202;\n'}
CAS = [
    ('rien de nouveau', {}, None),
    ('nouvelle après la dernière', {'0203_suite.sql': 'SELECT 203;\n'}, None),
    ('nouvelle glissée avant une publiée', {'0200_assistant.sql': 'SELECT 200;\n'}, '0200_assistant.sql : nouvelle, mais numérotée avant 0202_autre.sql'),
    ('même numéro qu\'une publiée, autre nom', {'0202_bis.sql': 'SELECT 2;\n'}, '0202_bis.sql : nouvelle, mais numérotée avant'),
    ('publiée modifiée', {'0198_station.sql': 'SELECT 0;\n'}, '0198_station.sql : modifiée'),
    ('publiée retirée', {'0198_station.sql': None}, '0198_station.sql : absente'),
]


def main():
    echecs = 0
    dossiers = ('crates/hub/migrations', 'c/rtkc-hub/migrations')
    for origine, (nom, change, attendu) in product(dossiers, CAS):
        with tempfile.TemporaryDirectory(prefix='essai-migrations-') as t:
            d = Path(t) / origine
            d.mkdir(parents=True)
            for n, s in PUBLIEES.items():
                (d / n).write_text(s)

            def git(*a):
                subprocess.run(['git', '-c', 'user.name=essai', '-c', 'user.email=essai@exemple.invalid', *a], cwd=t, check=True,
                               capture_output=True)
            git('init', '-q')
            git('add', '-A')
            git('-c', 'commit.gpgsign=false', 'commit', '-q', '-m', 'publiées')
            cible = Path(t) / 'c/rtkc-hub/migrations'
            if d != cible:
                cible.parent.mkdir(parents=True)
                d.rename(cible)
                d = cible
            for n, s in change.items():
                (d / n).unlink() if s is None else (d / n).write_text(s)
            r = subprocess.run([sys.executable, '-I', str(SCRIPT), 'HEAD'], cwd=t, capture_output=True, text=True)
        ok = r.returncode == 0 if attendu is None else r.returncode == 1 and attendu in r.stdout
        echecs += not ok
        print(f'{"ok   " if ok else "ÉCHEC"} {origine}, {nom} : {r.stdout.strip()} {r.stderr.strip()}')
    print(f'essai-migrations-figees : {len(CAS) * len(dossiers)} cas, {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
