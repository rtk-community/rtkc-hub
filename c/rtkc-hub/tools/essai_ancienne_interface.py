#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai de tools/ancienne_interface.py : la vraie coquille passe ; une reprise vers une page Vigie
absente, un lien sortant (ANCIENNES, ANCIENNE_COMPTE) revenu, une vue absente de l'ancienne
interface ou une table REPRISES illisible sont refusés.
Copies dans un dossier jetable : rien n'est modifié dans vigie/.

  python3 -I tools/essai_ancienne_interface.py
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
OUTIL = ICI / 'ancienne_interface.py'
VIGIE = ICI.parent / 'vigie'
echecs = 0
passes = 0


def verifier(ok, nom, detail=''):
    global echecs, passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs += 1


def lancer(*args):
    r = subprocess.run([sys.executable, '-I', str(OUTIL), '--verifier', *args],
                       capture_output=True, text=True, timeout=60)
    return r.returncode, r.stdout + r.stderr


def main():
    rc, sortie = lancer()
    verifier(rc == 0 and ' 0 erreur(s)' in sortie, 'la vraie coquille : aucune erreur', sortie[-400:])
    with tempfile.TemporaryDirectory(prefix='essai-ancienne-') as t:
        v = Path(t) / 'vigie'
        v.mkdir()
        for f in VIGIE.glob('*.html'):
            shutil.copy2(f, v / f.name)
        coq = (VIGIE / 'coquille.js').read_text(encoding='utf-8')
        (v / 'coquille.js').write_text(coq, encoding='utf-8')
        rc, sortie = lancer('--vigie', str(v))
        verifier(rc == 0, 'copie identique : lue sans erreur', sortie[-400:])
        # une page Vigie retirée : la reprise qui y mène est refusée
        cible = re.search(r'"bases/moderation":\s*"([a-z0-9-]+\.html)"', coq)
        verifier(cible is not None, 'mutation possible (reprise de bases/moderation)')
        if cible:
            (v / cible.group(1)).unlink()
            rc, sortie = lancer('--vigie', str(v))
            verifier(rc != 0 and 'page Vigie absente' in sortie, 'reprise vers une page absente : refusée', sortie[-400:])
            shutil.copy2(VIGIE / cible.group(1), v / cible.group(1))
        # un lien sortant revenu : refusé
        (v / 'coquille.js').write_text(coq + '\nvar ANCIENNES = {};\n', encoding='utf-8')
        rc, sortie = lancer('--vigie', str(v))
        verifier(rc != 0 and 'ANCIENNES est revenu' in sortie, 'table ANCIENNES revenue : refusée', sortie[-400:])
        (v / 'coquille.js').write_text(coq + '\nvar ANCIENNE_COMPTE = "/#/connexion";\n', encoding='utf-8')
        rc, sortie = lancer('--vigie', str(v))
        verifier(rc != 0 and 'ANCIENNE_COMPTE est revenu' in sortie, 'ANCIENNE_COMPTE revenue : refusée', sortie[-400:])
        # ancienne interface présente : une reprise vers une vue absente est refusée
        idx = Path(t) / 'index.html'
        idx.write_text("const ROUTES = [\n  ['apercu', 'x', f],\n];\n", encoding='utf-8')
        (v / 'coquille.js').write_text(coq, encoding='utf-8')
        rc, sortie = lancer('--vigie', str(v), '--index', str(idx))
        verifier(rc != 0 and 'vue absente de l\'ancienne interface' in sortie, 'vue absente de l\'ancienne interface : refusée', sortie[-400:])
        (v / 'coquille.js').write_text('// sans table\n', encoding='utf-8')
        rc, sortie = lancer('--vigie', str(v))
        verifier(rc != 0 and 'REPRISES introuvable' in sortie, 'table REPRISES absente : refusée', sortie[-400:])
    print(f'essai_ancienne_interface : {passes} vérifications, {echecs} échec(s)')
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
