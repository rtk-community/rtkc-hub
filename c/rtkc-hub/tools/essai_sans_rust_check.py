#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contre-épreuve de tools/sans_rust_check.py : chaque façon de rappeler le Rust dans une cible
est relevée (code 1), et une cible sans Rust passe (code 0).

Chaque cas est une cible écrite dans un makefile temporaire (--en-plus), lu après le Makefile du hub
avec ses variables ; seule cette cible est parcourue (le passage sur make check entier est celui de
sans_rust_check.py lui-même, juste avant). Un témoin sans Rust doit passer. Rien n'est écrit dans le
dépôt.
"""
import concurrent.futures
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
OUTIL = ICI / 'sans_rust_check.py'

TEMOIN = ('témoin sans Rust (référence figée)', 'faux-0:\n\t$(PYTHON) -I tools/reference_rust.py verifier $(REF_RUST)/routes\n')
CAS = [
    ('hub Rust par $(RUST)', 'faux-1:\n\t$(PYTHON) -I tools/compare_frontal_service.py --rust $(RUST) --c x\n', None),
    ('oracle Rust par défaut ($(ORACLE_GNSS))', 'faux-2:\n\t$(PYTHON) -I tools/compare_gnss.py --oracle $(ORACLE_GNSS) --c x\n', None),
    ('oracle construit par cargo', 'faux-3:\n\tcd oracle && cargo build --offline --locked --release\n', None),
    ('exemple Rust (target/release/examples)', 'faux-4:\n\t$(EX_SSR_CORPUS) x.rtcm\n', None),
    ('rtkc-mcp Rust ($(RUST_MCP))', 'faux-5:\n\t$(PYTHON) -I tools/compare_mcp.py --rust $(RUST_MCP)\n', None),
    ('vrai oracle à côté d\'un nom ORACLE_FIGE_NOM (seul le nom est permis)',
     'faux-8:\n\tenv ORACLE_FIGE_NOM=hub-gnss-oracle $(ORACLE_GNSS) x\n', None),
    ('script qui trouve le Rust tout seul', 'faux-6:\n\t$(PYTHON) -I {script}\n',
     "import subprocess\nsubprocess.run(['../../target/debug/backoffice', '--version'])\n"),
    ('module importé par un script qui le trouve', 'faux-7:\n\t$(PYTHON) -I {script}\n', None),
]


def lancer(*args):
    p = subprocess.run([sys.executable, '-I', str(OUTIL), *args], capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def main():
    echecs = 0

    def controle(nom, ok, detail=''):
        nonlocal echecs
        print(f'  {"ok   " if ok else "ÉCHEC"} {nom}' + ('' if ok else f'\n{detail[-1500:]}'))
        echecs += 0 if ok else 1

    with tempfile.TemporaryDirectory() as d:
        mk0 = Path(d, 'en_plus0.mk')
        mk0.write_text(f'.PHONY: faux-0\n{TEMOIN[1]}', encoding='utf-8')
        jobs = [(TEMOIN[0], 0, ['--cibles', 'faux-0', '--en-plus', str(mk0)])]
        for i, (nom, regle, script) in enumerate(CAS, 1):
            cible = regle.split(':', 1)[0]
            s = Path(d, f'script{i}.py')
            if nom.startswith('module importé'):
                Path(d, 'module_rust7.py').write_text(
                    "CHEMIN = '../../target/release/hub-gnss-oracle'\n", encoding='utf-8')
                s.write_text('import module_rust7\nprint(module_rust7.CHEMIN)\n', encoding='utf-8')
            elif script:
                s.write_text(script, encoding='utf-8')
            mk = Path(d, f'en_plus{i}.mk')
            mk.write_text(f'.PHONY: {cible}\n' + regle.format(script=s), encoding='utf-8')
            jobs.append((f'{nom} : relevé', 1, ['--cibles', cible, '--en-plus', str(mk)]))
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as ex:
            res = list(ex.map(lambda j: lancer(*j[2]), jobs))
        for (nom, attendu, _), (code, out) in zip(jobs, res):
            controle(nom, code == attendu and ('RUST' in out) == (attendu == 1), out)
    print(f'essai-sans-rust-check : {len(CAS) + 1} cas, {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
