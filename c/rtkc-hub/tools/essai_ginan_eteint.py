#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interrupteur de Ginan vu par son moteur : le fichier « eteint » (tiers/ginan/lanceur.sh).

Usage : tools/base_jetable.sh python3 -I tools/essai_ginan_eteint.py --c build/mh-service-san \
           --hubctl build/mh-hubctl-san
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_ginan_sync as cs  # noqa: E402
from rust_fige import migrer_c  # noqa: E402


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--c', required=True)
    p.add_argument('--hubctl', required=True)
    a = p.parse_args()
    url = os.environ['MH_PUB_DB_URL']
    migrer_c(url, a.hubctl)
    racine = Path(tempfile.mkdtemp(prefix='ginan-eteint-'))
    dossier = racine / 'ginan'
    echecs = total = 0

    def passage(allume, d=dossier):
        cs.psql(url, 'SET client_min_messages = warning; DELETE FROM ssr_config; INSERT INTO ssr_config'
                     ' (id, output_password, eph_password, ginan_enabled, ginan_password)'
                     f" VALUES (1, 'x', 'y', {str(allume).lower()}, 'z');")
        demande = {'url': url, 'dir': str(d) if d else None, 'caster': 'http://caster:2101/', 'atx': None,
                   'now': cs.cg.bits(time.time()), 'managed': False}
        r = subprocess.run([a.c, 'oracle'], input='ginan_sync ' + json.dumps(demande).encode().hex() + '\n',
                           capture_output=True, text=True, timeout=60, check=True)
        mots = r.stdout.split()
        assert mots[:1] == ['ok'], r.stdout[:300] + r.stderr[:300]
        return json.loads(bytes.fromhex(mots[1]))['status']

    def verifier(bon, quoi):
        nonlocal echecs, total
        total += 1
        echecs += not bon
        print(('ok    ' if bon else 'ÉCHEC ') + quoi, flush=True)

    def present():
        return sorted(x.name for x in dossier.iterdir()) if dossier.exists() else None

    try:
        verifier(passage(False) == 'disabled' and present() is None, 'jamais allumé : aucun fichier, le moteur est déjà au repos')
        verifier(passage(True) == 'written' and present() == ['secret.yaml', 'stations.yaml'], 'allumé : réglages écrits, pas de signal d’arrêt')
        verifier(passage(False) == 'disabled' and present() == ['eteint', 'secret.yaml', 'stations.yaml'], 'éteint : signal d’arrêt posé')
        avant = (dossier / 'eteint').stat().st_mtime_ns
        verifier(passage(False) == 'disabled' and (dossier / 'eteint').stat().st_mtime_ns == avant, '... pas réécrit à chaque passage')
        verifier(passage(True) == 'unchanged' and present() == ['secret.yaml', 'stations.yaml'], 'rallumé sans autre changement : signal retiré')
        verifier(passage(False, None) == 'disabled', 'sans dossier de Ginan : rien à écrire, pas d’erreur')
    finally:
        shutil.rmtree(racine)
    print(f'{total} cas, {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
