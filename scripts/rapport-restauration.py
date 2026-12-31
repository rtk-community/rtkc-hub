# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bilan minimal du banc. Ne lit ni les journaux ni les tables restaurées."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile
import time


def ecrire(dest, copie, version, donnees, debut, attendu, sante, mobile):
    if not re.fullmatch(r'hub-\d{8}-\d{4}\.sql\.gz', copie.name, re.ASCII):
        raise ValueError("nom de copie inattendu")
    if not re.fullmatch(r'\d+\.\d+\.\d+(?:[-+][\w.-]+)?', version, re.ASCII):
        raise ValueError("version inattendue")
    if not 0 < donnees <= debut <= time.time():
        raise ValueError("dates incohérentes")
    if sante is not None and (not attendu or not 0 <= sante < 1e9):
        raise ValueError("remise en ligne sans contrôle d’intégrité")
    if mobile is not None and (sante is None or not sante <= mobile < 1e9):
        raise ValueError("délai de réception incohérent")
    h = hashlib.sha256()
    with copie.open('rb') as f:
        for bloc in iter(lambda: f.read(1024 * 1024), b''):
            h.update(bloc)
    if attendu and h.hexdigest() != attendu:
        raise ValueError("la copie transférée diffère de l’original")
    attendu_sha = h.hexdigest()
    bilan = dict(format="rtkc-exercice-1", copie=copie.name, sha256=attendu_sha,
                 version=version, donnees_s=donnees, exercice_s=debut,
                 integrite=bool(attendu), restauration_s=sante, corrections_s=mobile)
    with tempfile.NamedTemporaryFile('w', dir=dest.parent, delete=False) as f:
        json.dump(bilan, f, allow_nan=False)
        f.write('\n')
    os.replace(f.name, dest)
    print(attendu_sha)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('dest', type=Path)
    p.add_argument('copie', type=Path)
    p.add_argument('version')
    p.add_argument('donnees', type=int)
    p.add_argument('debut', type=int)
    p.add_argument('--attendu')
    p.add_argument('--sante', type=float)
    p.add_argument('--mobile', type=float)
    ecrire(**vars(p.parse_args()))
