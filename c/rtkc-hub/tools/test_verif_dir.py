#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""La variable VERIF_DIR des vérifications en service (tools/verif_*.py) fait ce que dit leur
documentation.

  - chaque tools/verif_*.py dont la documentation cite VERIF_DIR la lit vraiment, et s'il règle
    BANC_DIR (dossier du banc de banc.py), c'est depuis VERIF_DIR (les autres ne sont pas
    concernés) ;
  - verif_csp.py : VERIF_DIR donne le dossier du banc ; sans elle, BANC_DIR s'il est donné ;
    sinon un dossier propre à l'essai, jamais /var/tmp/hubc-banc (défaut de banc.py) ; et BANC_DIR est réglé avant l'import de
    verif_cadre (qui importe banc.py, lequel lit BANC_DIR une fois pour toutes).

  python3 -I tools/test_verif_dir.py
"""
import ast
import re
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def main():
    for f in sorted(ICI.glob('verif_*.py')):
        texte = f.read_text()
        doc = ast.get_docstring(ast.parse(texte)) or ''
        lit = re.search(r"\.get\(\s*'VERIF_DIR'", texte) is not None
        if 'VERIF_DIR' not in doc:
            continue
        verifier(f'{f.name} : VERIF_DIR documentée et lue', lit)
        for m in re.finditer(r"environ(?:\['BANC_DIR'\]\s*=|\.setdefault\(\s*'BANC_DIR',)\s*([^\n]*)", texte):
            verifier(f'{f.name} : BANC_DIR réglé depuis VERIF_DIR', 'VERIF_DIR' in m.group(1) or
                     'dossier_banc(' in m.group(1), m.group(1))

    sys.path.insert(0, str(ICI))
    import verif_csp
    verifier('verif_csp : VERIF_DIR donne le dossier du banc',
             verif_csp.dossier_banc({'VERIF_DIR': '/var/tmp/essai-x'}) == '/var/tmp/essai-x')
    defaut = verif_csp.dossier_banc({})
    verifier('verif_csp : sans VERIF_DIR, un dossier propre, pas celui de banc.py',
             defaut.startswith('/var/tmp/') and defaut != '/var/tmp/hubc-banc', defaut)
    verifier('verif_csp : VERIF_DIR vide ne vaut pas la racine', verif_csp.dossier_banc({'VERIF_DIR': ''}) == defaut)
    verifier('verif_csp : BANC_DIR donné seul est gardé',
             verif_csp.dossier_banc({'BANC_DIR': '/var/tmp/essai-b'}) == '/var/tmp/essai-b')
    verifier('verif_csp : VERIF_DIR passe avant BANC_DIR',
             verif_csp.dossier_banc({'VERIF_DIR': '/var/tmp/essai-v', 'BANC_DIR': '/var/tmp/essai-b'}) == '/var/tmp/essai-v')
    verifier('verif_csp : VERIF_DIR vide, BANC_DIR gardé',
             verif_csp.dossier_banc({'VERIF_DIR': '', 'BANC_DIR': '/var/tmp/essai-b'}) == '/var/tmp/essai-b')
    verifier('verif_csp : BANC_DIR vide, dossier propre', verif_csp.dossier_banc({'BANC_DIR': ''}) == defaut)
    doc = verif_csp.__doc__ or ''
    verifier('verif_csp : la documentation dit l\'ordre VERIF_DIR, BANC_DIR, défaut',
             re.search(r'VERIF_DIR.*sinon BANC_DIR.*sinon /var/tmp/hubc-verif-csp', doc, re.S) is not None)
    corps = Path(verif_csp.__file__).read_text()
    fonction = corps[corps.index('def verifier(args):'):]
    reglage, imp = fonction.find("os.environ['BANC_DIR']"), fonction.find('import verif_cadre')
    verifier('verif_csp : BANC_DIR réglé avant l\'import de verif_cadre', 0 <= reglage < imp, f'{reglage} {imp}')

    print(f'test_verif_dir : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
