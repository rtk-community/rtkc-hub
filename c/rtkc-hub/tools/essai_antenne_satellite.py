#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Variation du centre de phase des antennes de satellite : du fichier ANTEX au résultat de mh-ppp.

Un jeu simulé par mh-gnss-sim, des tables d'antennes qui ne diffèrent que par cette variation, puis
`mh-ppp post` et `mh-ppp survey`, sans réseau :
  1. variation nulle, ou table sans satellite : même position que sans table ;
  2. variation présente : déplacement attendu en est, nord et haut, à 3 mm près ; le reste du résultat ne change pas ;
  3. aucune antenne de satellite : `post` nomme les satellites, `survey` refuse le levé ;
  4. satellite absent, ou dont une valeur est impossible : nommé ; calculé sans correction par `post`, écarté par `survey` ;
  5. bande sans variation : satellite nommé, aucune de ses bandes n'est corrigée ;
  6. corrections SSR : rien ne change, sauf avec PPP_SSR_SAT_PCV=1 ;
  7. ligne de base (`ppk`) : rien ne change, la variation s'annule entre les deux récepteurs.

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

# Déplacement (mm) dû à la variation de table(1) sur ce jeu : est, nord, haut. Son sens et sa taille sont établis sans le
# moteur par tests/test_antenne_satellite.c ; ici, il ne doit plus bouger.
ATTENDU = {'post': (0.9, 1.4, 40.8), 'survey': (3.0, 3.1, 51.3), 'ssr': (0.6, 1.6, 45.1)}
# Ce que la variation peut changer dans le résumé ; tout le reste est comparé tel quel.
BOUGE = {'post': {'last', 'last_cov_ecef', 'fixed', 'ar_refusals', 'fixed_mean_ecef', 'fixed_mean_enu_vs_ref',
                  'fixed_mean_llh', 'fixed_mean_n'},
         'survey': {'itrf2020', 'etrf2000', 'fixed', 'sigma_enu', 'check_ge_minus_g_enu'}}
DERNIERE = {'de', 'dn', 'du', 'x', 'y', 'z', 'lat', 'lon', 'h', 'ztd_wet', 'ratio', 'rms_code', 'rms_phase',
            'sigma_e', 'sigma_n', 'sigma_u'}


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


def position(x):
    return [x['last'][k] for k in 'xyz'] if 'last' in x else x['itrf2020']['arp']


def ecart(a, b):
    """Position de `a` moins celle de `b`, en est, nord, haut (mm)."""
    a, b = json.loads(a), json.loads(b)
    d = [p - q for p, q in zip(position(a), position(b))]
    lat, lon = (math.radians(v) for v in ((b['last']['lat'], b['last']['lon']) if 'last' in b
                                          else b['itrf2020']['arp_llh'][:2]))
    h = math.cos(lon) * d[0] + math.sin(lon) * d[1]
    return [1000 * v for v in (-math.sin(lon) * d[0] + math.cos(lon) * d[1],
                               -math.sin(lat) * h + math.cos(lat) * d[2], math.cos(lat) * h + math.sin(lat) * d[2])]


def precisions(x):
    return [x['last'][k] for k in ('sigma_e', 'sigma_n', 'sigma_u')] if 'last' in x else x['sigma_enu']


def reste_egal(a, b, commande):
    """Ce qui ne dépend pas des antennes est égal ; précisions à 0,1 % près, résidus à 1 et 10 %."""
    a, b = json.loads(a), json.loads(b)
    diff = sorted(k for k in a.keys() | b.keys() if k not in BOUGE[commande] and a.get(k) != b.get(k))
    for p, q in zip(precisions(a), precisions(b)):
        if abs(p / q - 1) > 1e-3:
            diff.append(f'précision {p} au lieu de {q}')
    if commande == 'post':
        a, b = a['last'], b['last']
        diff += sorted(k for k in a.keys() | b.keys() if k not in DERNIERE and a.get(k) != b.get(k))
        diff += [k for k, r in (('rms_code', 0.01), ('rms_phase', 0.1)) if abs(a[k] / b[k] - 1) > r]
    return diff


def abimer(texte, sat, bande, valeur):
    """Remplace une valeur de la variation de `sat` à cette bande, ou retire la ligne (None)."""
    l = texte.split('\n')
    i = next(k for k, x in enumerate(l) if x[20:23] == sat and x[60:].startswith('TYPE'))
    i = next(k for k in range(i, len(l)) if l[k].strip().startswith(bande) and l[k][60:] == 'START OF FREQUENCY') + 2
    if not l[i].startswith('   NOAZI'):
        raise ValueError(l[i])
    l[i:i + 1] = [] if valeur is None else [l[i][:48] + f'{valeur:>8}' + l[i][56:]]
    return '\n'.join(l)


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
        atx = {'sans': table(0, satellites=False), 'nulle': table(0), 'avec': table(1), 'manque': table(1, retires),
               'manque1': table(1, {'G02'}), 'trou': abimer(table(1), 'G02', 'G02', None),
               'nul1': table(1, {'G02'}) + table(0, {f'{s}{k:02d}' for s in 'GE' for k in range(1, 37)} - {'G02'}).split('END OF HEADER\n')[1]}
        faux = {v: abimer(table(1), 'G02', 'G02', v) for v in ('nan', 'inf', '1e300', '999.99')}
        for nom, texte in (atx | faux).items():
            (d / nom).mkdir()
            (d / nom / 'a.atx').write_text(texte)
        f = {x: str(d / 'jeu' / f'sim.{x}') for x in ('obs', 'nav', 'sp3', 'clk', 'bia', 'rtcm')}
        produits = ['--obs', f['obs'], '--nav', f['nav'], '--sp3', f['sp3'], '--clk', f['clk'], '--bia', f['bia']]

        def proche(e, quoi):
            print(f'{quoi} : est {e[0]:+.1f}, nord {e[1]:+.1f}, haut {e[2]:+.1f} mm')
            exiger(all(abs(x - y) < 3 for x, y in zip(e, ATTENDU[quoi])), f'{quoi} : attendu {ATTENDU[quoi]}, trouvé {e}')

        for commande in ('post', 'survey'):
            env = {'SURVEY_DIR': str(d / 'leves')}
            r = {k: lancer(prog, [commande] + produits + ['--atx', str(d / k / 'a.atx')], **env)
                 for k in (atx | faux if commande == 'post' else (atx.keys() - {'sans'}) | {'nan'})}
            proche(ecart(r['avec'][0], r['nulle'][0]), commande)
            diff = reste_egal(r['avec'][0], r['nulle'][0], commande)
            exiger(not diff, f'{commande} : la variation change aussi {diff}')
            exiger('satellites' not in r['avec'][0] + r['avec'][1], f'{commande} : aucun satellite nommé à tort')
            # Valeur impossible : comme si le satellite n'était pas dans la table.
            for v in faux.keys() & r.keys():
                exiger(r[v] == r['manque1'], f'{commande} : valeur {v}, satellite traité comme absent et nommé')
            if commande == 'post':
                rien = lancer(prog, ['post'] + produits)
                exiger(r['sans'] == rien, 'post : table sans satellite, comme sans table')
                x, y = json.loads(rien[0]), json.loads(r['nulle'][0])
                noms = x.pop('satellites_without_antenna', [])
                exiger(x == y, 'post : sans table, même position qu\'avec des antennes nulles')
                exiger(len(noms) >= x['last']['n_sat'] and 'aucune antenne de satellite' in rien[1] and ', '.join(noms) in rien[1],
                       f'post : aucune antenne de satellite, dit à l\'écran et dans le résultat : {noms}')
                exiger(json.loads(lancer(prog, ['post'] + produits[:4])[0]) and
                       lancer(prog, ['post'] + produits[:4])[1] == '', 'post : orbites radiodiffusées, rien à dire')
                noms = json.loads(r['manque'][0]).get('satellites_without_antenna')
                exiger(noms and noms == sorted(noms) and set(noms) <= retires,
                       f'satellites absents nommés : {noms}')
                exiger(', '.join(noms) in r['manque'][1], 'satellites absents dits à l\'écran')
                trou = json.loads(r['trou'][0])
                exiger(trou.pop('satellites_without_variation', None) == ['G02'] and 'G02' in r['trou'][1],
                       'bande sans variation : satellite nommé')
                exiger(trou == json.loads(r['nul1'][0]), 'bande sans variation : aucune bande de ce satellite corrigée')
            else:
                for args, e in ((['--atx', str(d / 'sans/a.atx')], env), ([], env), ([], dict(env, PPP_ANTEX=str(d / 'absent.atx')))):
                    p = subprocess.run([prog, 'survey'] + produits + args, capture_output=True, text=True, env=environ(**e),
                                       timeout=1200)
                    exiger(p.returncode == 1 and p.stdout == '' and 'levé refusé' in p.stderr,
                           f'survey sans antenne de satellite : code {p.returncode}, {p.stderr}')
                for k, attendus, quoi in (('manque', noms, 'écartés du calcul : '), ('manque1', ['G02'], 'écartés du calcul : '),
                                          ('trou', ['G02'], 'décalage seul : ')):
                    dits = [x for x in json.loads(r[k][0])['warnings'] if 'satellites ' in x and 'table d' in x]
                    exiger(len(dits) == 1 and f'{quoi}{", ".join(attendus)} ; mettre la table à jour' in dits[0],
                           f'survey : satellites nommés une fois dans les avertissements ({k}) : {dits}')
                a, b = json.loads(r['trou'][0]), json.loads(r['nul1'][0])
                a.pop('warnings'), b.pop('warnings')
                exiger(a == b, 'survey : bande sans variation, aucune bande de ce satellite corrigée')
        # --near : date des messages (le début du jeu, 31/10/2026 à 10 h UTC).
        ssr = ['post', '--rtcm', f['rtcm'], '--near', '1793440800', '--atx']
        nulle, avec = (lancer(prog, ssr + [str(d / k / 'a.atx')]) for k in ('nulle', 'avec'))
        exiger(nulle == avec, 'SSR : inchangé par défaut')
        exiger(lancer(prog, ssr + [str(d / 'nulle/a.atx')], PPP_SSR_SAT_PCV='1') == nulle, 'SSR : variation nulle sans effet')
        exiger(lancer(prog, ssr + [str(d / 'avec/a.atx')], PPP_SSR_SAT_PCV='0') == nulle, 'SSR : inchangé avec PPP_SSR_SAT_PCV=0')
        proche(ecart(lancer(prog, ssr + [str(d / 'avec/a.atx')], PPP_SSR_SAT_PCV='1')[0], nulle[0]), 'ssr')
        subprocess.run([sim, 'files', str(d / 'rover'), '7200', '30', '7', 'lat=43.99', 'lon=4.85', 'h=90', 'rcv_seed=3',
                        'marker=ROV0'], check=True, capture_output=True, env=environ())
        ppk = ['ppk', '--base-obs', f['obs'], '--rover-obs', str(d / 'rover/sim.obs'), '--nav', f['nav'], '--atx']
        nulle, avec = (lancer(prog, ppk + [str(d / k / 'a.atx')]) for k in ('nulle', 'avec'))
        exiger(nulle == avec and len(nulle[0]) > 100, 'ppk : inchangé')
    print(f'antenne satellite, mh-ppp : {n} contrôles, 0 échec')


if __name__ == '__main__':
    main()
