#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Variation du centre de phase des antennes de satellite : du fichier ANTEX au résultat de mh-ppp.

Un jeu simulé par mh-gnss-sim, des tables d'antennes qui ne diffèrent que par cette variation, puis
`mh-ppp post` et `mh-ppp survey`, sans réseau :
  1. variation nulle, ou table sans satellite : même résultat qu'une table sans la fonction ;
  2. variation présente : position différente, de quelques millimètres à quelques centimètres ;
  3. satellite absent de la table à cette date : nommé, et calculé comme avant ;
  4. corrections SSR : rien ne change, sauf avec PPP_SSR_SAT_PCV=1 ;
  5. ligne de base (`ppk`) : rien ne change, la variation s'annule entre les deux récepteurs.

    python3 -I tools/essai_antenne_satellite.py build/mh-ppp-san build/mh-gnss-sim-san
"""
import json
import math
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

DUREE = re.compile(r'"elapsed_s":\s*[-0-9.eE+]+')


def table(variation, sauf=(), satellites=True):
    """ANTEX : 32 GPS et 36 Galileo au décalage nul, variation (mm) de 0 à 17° de nadir."""
    t = f'{"     1.4            M":<60}ANTEX VERSION / SYST\n{"":<60}END OF HEADER\n'
    for s, n, bandes in (('G', 32, (1, 2, 5)), ('E', 36, (1, 5, 7))) if satellites else ():
        for prn in range(1, n + 1):
            if f'{s}{prn:02d}' in sauf:
                continue
            t += (f'{"":<60}START OF ANTENNA\n{"BLOC D ESSAI":<20}{f"{s}{prn:02d}":<40}TYPE / SERIAL NO\n'
                  f'{"     0.0":<60}DAZI\n{"     0.0  17.0   1.0":<60}ZEN1 / ZEN2 / DZEN\n')
            for b in bandes:
                f = f'   {s}{b:02d}'
                v = ''.join(f'{variation * (12 * math.cos(z / 8.5 * math.pi) + 0.04 * z * z):8.2f}' for z in range(18))
                t += (f'{f:<60}START OF FREQUENCY\n{"      0.00      0.00      0.00":<60}NORTH / EAST / UP\n'
                      f'   NOAZI{v}\n{f:<60}END OF FREQUENCY\n')
            t += f'{"":<60}END OF ANTENNA\n'
    return t


def environ(**extra):
    e = {k: v for k, v in os.environ.items() if k not in ('PPP_ANTEX', 'PPP_SSR_SAT_PCV', 'SURVEY_DIR')}
    return dict(e, SURVEY_DOWNLOAD='0', **extra)


def lancer(prog, args, **env):
    p = subprocess.run([prog] + args, capture_output=True, text=True, env=environ(**env), timeout=1200)
    if p.returncode:
        raise SystemExit(f'ÉCHEC {args} : code {p.returncode}\n{p.stderr[-2000:]}')
    return DUREE.sub('"elapsed_s": 0', p.stdout), p.stderr


def ecart(a, b):
    pa, pb = (json.loads(x)['last'] for x in (a, b))
    return math.dist([pa[k] for k in 'xyz'], [pb[k] for k in 'xyz'])


def main():
    prog, sim = (str(Path(p).resolve()) for p in sys.argv[1:3])
    n = 0

    def exiger(ok, quoi):
        nonlocal n
        n += 1
        if not ok:
            raise SystemExit(f'ÉCHEC : {quoi}')

    with tempfile.TemporaryDirectory(prefix='antenne-satellite-') as rep:
        d = Path(rep)
        subprocess.run([sim, 'files', str(d / 'jeu'), '7200', '30', '7'], check=True, capture_output=True, env=environ())
        retires = {f'G{k:02d}' for k in range(1, 11)}
        atx = {'sans': table(0, satellites=False), 'nulle': table(0), 'avec': table(1), 'manque': table(1, retires)}
        for nom, texte in atx.items():
            (d / nom).mkdir()
            (d / nom / 'a.atx').write_text(texte)
        f = {x: str(d / 'jeu' / f'sim.{x}') for x in ('obs', 'nav', 'sp3', 'clk', 'bia', 'rtcm')}
        produits = ['--obs', f['obs'], '--nav', f['nav'], '--sp3', f['sp3'], '--clk', f['clk'], '--bia', f['bia']]
        for commande in ('post', 'survey'):
            r = {k: lancer(prog, [commande] + produits + ['--atx', str(d / k / 'a.atx')], SURVEY_DIR=str(d / 'leves'))
                 for k in atx}
            exiger(r['sans'] == r['nulle'], f'{commande} : une variation nulle ne change rien')
            exiger(r['avec'][0] != r['nulle'][0], f'{commande} : la variation change le résultat')
            if commande == 'post':
                exiger(r['sans'][0] == lancer(prog, ['post'] + produits)[0], 'post : table sans satellite, comme sans table')
                e = ecart(r['avec'][0], r['nulle'][0])
                print(f'post : {e * 1000:.1f} mm entre les deux tables')
                exiger(0.002 < e < 0.1, f'écart attendu, trouvé {e} m')
                exiger('satellites_without_antenna' not in json.loads(r['avec'][0]), 'aucun satellite nommé à tort')
                noms = json.loads(r['manque'][0]).get('satellites_without_antenna')
                exiger(noms and noms == sorted(noms) and set(noms) <= retires,
                       f'satellites absents nommés : {noms}')
                exiger(', '.join(noms) in r['manque'][1], 'satellites absents dits à l\'écran')
        # --near : date des messages (le début du jeu, 31/10/2026 à 10 h UTC).
        ssr = ['post', '--rtcm', f['rtcm'], '--near', '1793440800', '--atx']
        nulle, avec = (lancer(prog, ssr + [str(d / k / 'a.atx')]) for k in ('nulle', 'avec'))
        exiger(nulle == avec, 'SSR : inchangé par défaut')
        exiger(lancer(prog, ssr + [str(d / 'nulle/a.atx')], PPP_SSR_SAT_PCV='1') == nulle, 'SSR : variation nulle sans effet')
        e = ecart(lancer(prog, ssr + [str(d / 'avec/a.atx')], PPP_SSR_SAT_PCV='1')[0], nulle[0])
        print(f'SSR avec PPP_SSR_SAT_PCV=1 : {e * 1000:.1f} mm')
        exiger(0.002 < e < 0.1, f'SSR : écart attendu, trouvé {e} m')
        subprocess.run([sim, 'files', str(d / 'rover'), '7200', '30', '7', 'lat=43.99', 'lon=4.85', 'h=90', 'rcv_seed=3',
                        'marker=ROV0'], check=True, capture_output=True, env=environ())
        ppk = ['ppk', '--base-obs', f['obs'], '--rover-obs', str(d / 'rover/sim.obs'), '--nav', f['nav'], '--atx']
        nulle, avec = (lancer(prog, ppk + [str(d / k / 'a.atx')]) for k in ('nulle', 'avec'))
        exiger(nulle == avec and len(nulle[0]) > 100, 'ppk : inchangé')
    print(f'antenne satellite, mh-ppp : {n} contrôles, 0 échec')


if __name__ == '__main__':
    main()
