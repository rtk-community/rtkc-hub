#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai de tools/oracle_fige.py avec un faux oracle (aucun Rust) : `make oracle-fige-check`.

1. enregistrement puis rejeu dans un autre dossier temporaire : mêmes réponses (chemins remis au
   nouveau dossier, y compris dans un mot hexadécimal qui porte « chemin : message »), même
   fichier écrit, mêmes erreurs, même code ;
2. fichier d'entrée changé : « absent », code 97 ;
3. ligne en plus : « absent », code 97 ;
4. enregistrement changé sans son LISEZ-MOI : « abîmée », code 96 ;
5. enregistrement changé et LISEZ-MOI réécrit : la réponse changée est rejouée telle quelle
   (c'est la comparaison au C qui la verra) ;
6. arguments jamais enregistrés : « absent », code 97 ;
7. lignes gardées par leur empreinte (ORACLE_FIGE_EMPREINTES=1) : aucune ligne reçue en clair dans
   l'enregistrement ; rejeu identique ; une ligne changée : « absent », code 97.
"""
import gzip
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
FIGE = ICI / 'oracle_fige.py'
sys.path.insert(0, str(ICI))
import reference_rust  # noqa: E402

FAUX = r'''
import sys
for l in sys.stdin:
    w = l.split()
    if w[0] == 'write':
        p = bytes.fromhex(w[1]).decode()
        open(p, 'w').write(w[2])
        print('ok ' + w[1], flush=True)
    elif w[0] == 'erreur':
        m = bytes.fromhex(w[1]).decode() + ' : No such file or directory (os error 2) 100%'
        print('err ' + m.encode().hex(), flush=True)
    elif w[0] == 'lire':
        print('lu ' + open(w[1]).read().strip() + ' ' + w[1], flush=True)
    else:
        print('echo ' + l.strip(), flush=True)
sys.stderr.write('fin\n')
sys.exit(3)
'''


def session(jeu, t, vrai=None, entree_x='x', plus=False, args=('arg1',), empreintes=False, autre=False):
    (t / 'in.txt').write_text(entree_x + '\n')
    hx = str(t / 'sortie.txt').encode().hex()
    absente = str(t / 'absente.txt').encode().hex()
    lignes = (f'a {2 if autre else 1}\nlire {t}/in.txt\nwrite {hx} bonjour\nerreur {absente}\n'
              + ('b 2\n' if plus else ''))
    env = dict(os.environ, ORACLE_FIGE=str(jeu))
    env.pop('ORACLE_FIGE_VRAI', None)
    env.pop('ORACLE_FIGE_EMPREINTES', None)
    if empreintes:
        env['ORACLE_FIGE_EMPREINTES'] = '1'
    if vrai:
        env['ORACLE_FIGE_VRAI'] = str(vrai)
    r = subprocess.run([sys.executable, '-I', str(FIGE)] + list(args) + [str(t)], input=lignes.encode(),
                       capture_output=True, env=env, timeout=60)
    sortie = (t / 'sortie.txt').read_text() if (t / 'sortie.txt').exists() else None
    return (r.returncode, r.stdout.decode().replace(str(t).encode().hex(), '<HT>').replace(str(t), '<T>'),
            r.stderr.decode(), sortie)


def main():
    echecs = 0

    def cas(nom, ok):
        nonlocal echecs
        print(('OK ' if ok else 'ÉCHEC ') + nom)
        echecs += not ok

    with tempfile.TemporaryDirectory(prefix='essai-oracle-fige-') as d:
        d = Path(d)
        faux = d / 'faux'
        faux.write_text(f'#!/bin/sh\nexec {sys.executable} -I {d / "faux.py"} "$@"\n')
        faux.chmod(0o755)
        (d / 'faux.py').write_text(FAUX)
        jeu = d / 'ref' / 'cible'
        with tempfile.TemporaryDirectory() as t1:
            ref = session(jeu, Path(t1), vrai=faux)
        reference_rust.lisez_moi(d / 'ref', 'essai', '0' * 40, note='essai')
        cas('enregistrement : réponses du faux oracle, code 3', ref[0] == 3 and 'ok ' in ref[1] and ref[3] == 'bonjour')
        with tempfile.TemporaryDirectory() as t2:
            rej = session(jeu, Path(t2))
        cas('1. rejeu ailleurs : mêmes réponses, même fichier, mêmes erreurs, même code', rej == ref)
        with tempfile.TemporaryDirectory() as t3:
            r = session(jeu, Path(t3), entree_x='y')
        cas('2. fichier d\'entrée changé : absent (97)', r[0] == 97 and 'absent' in r[2])
        with tempfile.TemporaryDirectory() as t4:
            r = session(jeu, Path(t4), plus=True)
        cas('3. ligne en plus : absent (97)', r[0] == 97 and 'absent' in r[2])
        with tempfile.TemporaryDirectory() as t6:
            r = session(jeu, Path(t6), args=('arg2',))
        cas('6. arguments jamais enregistrés : absent (97)', r[0] == 97 and 'absent' in r[2])
        f = next(jeu.glob('*.json.gz'))
        s = json.loads(gzip.decompress(f.read_bytes()))
        for seg in s['segments']:
            seg[1] = seg[1].replace('echo a 1', 'echo a 9')
        f.write_bytes(gzip.compress(json.dumps(s).encode(), mtime=0))
        with tempfile.TemporaryDirectory() as t5:
            r = session(jeu, Path(t5))
        cas('4. enregistrement changé sans son LISEZ-MOI : abîmée (96)', r[0] == 96 and 'abîmée' in r[2])
        reference_rust.lisez_moi(d / 'ref', 'essai', '0' * 40, note='essai')
        with tempfile.TemporaryDirectory() as t5:
            r = session(jeu, Path(t5))
        cas('5. changé et LISEZ-MOI réécrit : réponse changée rejouée', r[0] == 3 and 'echo a 9' in r[1]
            and r[1] != ref[1])
        # 7. Lignes reçues gardées par leur empreinte.
        jeu7 = d / 'ref7' / 'cible'
        with tempfile.TemporaryDirectory() as t1:
            ref7 = session(jeu7, Path(t1), vrai=faux, empreintes=True)
        reference_rust.lisez_moi(d / 'ref7', 'essai', '0' * 40, note='essai')
        s7 = json.loads(gzip.decompress(next(jeu7.glob('*.json.gz')).read_bytes()))
        cas('7a. empreintes : aucune ligne reçue en clair, réponses entières',
            s7.get('entrees') == 'sha256' and all(x[0].startswith('sha256:') for x in s7['segments'][1:])
            and 'echo a 1' in ''.join(x[1] for x in s7['segments']))
        with tempfile.TemporaryDirectory() as t2:
            r = session(jeu7, Path(t2))
        cas('7b. empreintes : rejeu ailleurs identique', r == ref7)
        with tempfile.TemporaryDirectory() as t3:
            r = session(jeu7, Path(t3), autre=True)
        cas('7c. empreintes : ligne changée : absent (97)', r[0] == 97 and 'absent' in r[2])
    print(f'essai-oracle-fige : 10 cas, {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
