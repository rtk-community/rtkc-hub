#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""crates/hub/src/sim_scenarios.rs (Rust, oracle-gnss, commandes sim_*) contre
src/sim_scenarios.c (C, mh-sim-cli), au bit près. Graine fixe.

- sim_traj : trajectoires de tous les métiers, graines tirées (petites, grandes, 2⁶⁴ − 1),
  altitude du sol, origine (latitude et longitude, pôles et antiméridien compris), cadence GGA
  imposée ou non (NaN, infinis, zéro), paramètres du métier ou paramètres tirés (intervalles
  inversés, nuls, extrêmes, sans arrêt ou à arrêts fréquents, taux d'événements forts) ; temps
  découpé en pas fixes, en pas tirés (minuscules, négatifs, NaN, infinis) ou en cibles
  (`avancer_jusqu_a`), jusqu'à plusieurs heures simulées. Comparés après chaque pas : phase,
  échantillon, position, écart à la ligne AB, hauteur, compteurs, évènements, fin de séance.
- sim_alea : dérivée de graine et tirages (entier, réel, intervalle, chance, évènement).
- sim_parse : noms (casse, accents, espaces Unicode, inconnus).

    python3 -I tools/compare_sim_scenarios.py --oracle …/hub-gnss-oracle --c build/mh-sim-cli-san
"""
import argparse
import json
import math
import random
import struct
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402

NOMS = ['statique', 'pieton', 'geometre', 'tracteur', 'moissonneuse', 'pulverisateur', 'voiture', 'train',
        'bateau', 'drone', 'avion']


def b(x):
    return struct.pack('>d', x).hex()


def hx(s):
    return s.encode().hex()


def graine(rnd):
    k = rnd.random()
    if k < 0.1:
        return str(rnd.choice([0, 1, 2 ** 64 - 1, 2 ** 63, 0x9E3779B97F4A7C15]))
    if k < 0.5:
        return str(rnd.randint(0, 100))
    return str(rnd.getrandbits(64))


def iv(rnd, lo, hi):
    k = rnd.random()
    a, c = rnd.uniform(lo, hi), rnd.uniform(lo, hi)
    if k < 0.1:
        return [b(a), b(a)]
    if k < 0.15:
        return [b(0.0), b(0.0)]
    if k < 0.2:
        return [b(max(a, c)), b(min(a, c))]  # intervalle inversé
    return [b(min(a, c)), b(max(a, c))]


def params(rnd):
    return {
        'vitesse': iv(rnd, 0.0, 80.0), 'vitesse_verticale': iv(rnd, 0.0, 6.0),
        'espacement': iv(rnd, 0.0, 200.0), 'longueur': iv(rnd, 0.0, rnd.choice([1000.0, 300000.0])),
        'arret': iv(rnd, 0.0, 2000.0),
        'arret_intervalle': iv(rnd, 0.0, 6000.0) if rnd.random() < 0.7 else [b(0.0), b(0.0)],
        'hauteur': iv(rnd, 0.0, 3000.0), 'session': iv(rnd, 0.0, 20000.0), 'gga': iv(rnd, 0.0, 6.0),
        'masque_par_h': b(rnd.choice([0.0, rnd.uniform(0, 10), rnd.uniform(0, 500)])),
        'masque': iv(rnd, 0.0, 200.0),
        'coupure_par_h': b(rnd.choice([0.0, rnd.uniform(0, 10), rnd.uniform(0, 500)])),
        'coupure': iv(rnd, 0.0, 300.0),
        'coupure_reseau_proba': b(rnd.choice([0.0, 1.0, rnd.random()])),
        'reconnexion_par_h': b(rnd.choice([0.0, rnd.uniform(0, 5), rnd.uniform(0, 300)])),
        'mavlink': rnd.random() < 0.3,
    }


def pas(rnd, duree):
    k = rnd.random()
    out = []
    t = 0.0
    if k < 0.35:
        dt = rnd.choice([0.2, 0.5, 1.0, 2.0, 5.0, 0.3, 0.7])
        while t < duree and len(out) < 4000:
            out.append(['a', b(dt)])
            t += dt
    elif k < 0.7:
        while t < duree and len(out) < 4000:
            r = rnd.random()
            if r < 0.02:
                dt = rnd.choice([float('nan'), float('inf'), -1.0, 0.0, -0.0, 1e-12, float('-inf')])
            else:
                dt = rnd.uniform(0.001, 20.0)
            out.append(['a', b(dt)])
            if math.isfinite(dt) and dt > 0:
                t += dt
    else:
        while t < duree and len(out) < 4000:
            t += rnd.uniform(0.0, 15.0)
            c = t if rnd.random() > 0.02 else rnd.choice([t - 50.0, float('nan'), 0.0])
            out.append(['j', b(c)])
    return out


def traj(rnd):
    j = {'scenario': rnd.randrange(11), 'graine': graine(rnd), 'sol': b(rnd.choice([0.0, 100.0, rnd.uniform(-400, 4800)])),
         'lat0': b(rnd.choice([rnd.uniform(-90, 90), 89.99, -89.99, 0.0, 45.0])),
         'lon0': b(rnd.choice([rnd.uniform(-180, 180), 179.999, -180.0, 3.0]))}
    if rnd.random() < 0.3:
        j['params'] = params(rnd)
    if rnd.random() < 0.2:
        j['gga_hz'] = b(rnd.choice([10.0, 0.5, 0.0, -1.0, float('nan'), float('inf'), 100.0, rnd.uniform(0, 30)]))
    duree = rnd.choice([600.0, 3600.0, 3 * 3600.0, 6 * 3600.0])
    j['pas'] = pas(rnd, duree)
    return 'sim_traj ' + hx(json.dumps(j))


def alea(rnd):
    j = {'graine': graine(rnd), 'i': graine(rnd), 'n': rnd.randint(0, 50),
         'par_h': b(rnd.choice([0.0, -1.0, rnd.uniform(0, 100), float('inf'), float('nan')])),
         'dt': b(rnd.choice([0.5, 1.0, rnd.uniform(0, 100), float('nan')])),
         'a': b(rnd.uniform(-10, 10)), 'b': b(rnd.uniform(-10, 10))}
    return 'sim_alea ' + hx(json.dumps(j))


def nom(rnd):
    s = rnd.choice(NOMS + ['Géomètre', 'PIÉTON', 'Pulvérisateur', 'géomètre', 'inconnu', '', 'Voiture',
                           'DRONE', 'avion ', 'tracteur ', '　bateau', 'Géomètre', 'stat ique'])
    if rnd.random() < 0.3:
        s = rnd.choice([' ', '\t', '\n', ' ']) + s + rnd.choice(['', ' ', ' '])
    return 'sim_parse ' + hx(s)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--cas', type=int, default=3000)
    ap.add_argument('--graine', type=int, default=20261216)
    ap.add_argument('--valgrind', action='store_true')
    args = ap.parse_args()
    rnd = random.Random(args.graine)
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
        if args.valgrind else []
    o, c = cg.Prog([args.oracle]), cg.Prog(vg + [args.c])
    ecarts = 0
    comptes = {'sim_traj': 0, 'sim_alea': 0, 'sim_parse': 0}
    pas_total = 0
    for k in range(args.cas):
        r = rnd.random()
        line = traj(rnd) if r < 0.7 else alea(rnd) if r < 0.85 else nom(rnd)
        cmd = line.split(' ', 1)[0]
        comptes[cmd] += 1
        ro, rc = o.ask(line), c.ask(line)
        if cmd == 'sim_traj':
            pas_total += ro.count(';')
        if ro == 'skip':
            ecarts += 1
            print(f'ÉCART : l\'oracle refuse {line[:200]}')
        elif ro != rc:
            ecarts += 1
            if ecarts <= 10:
                a, bb = ro.split(';'), rc.split(';')
                i = next((i for i, (x, y) in enumerate(zip(a, bb)) if x != y), min(len(a), len(bb)))
                print(f'ÉCART {cmd} pas {i}\n  Rust : {a[i][:400] if i < len(a) else None}\n'
                      f'  C    : {bb[i][:400] if i < len(bb) else None}\n  {line[:200]}')
        if (k + 1) % 500 == 0:
            print(f'{k + 1} cas, {ecarts} écarts', flush=True)
    o.close()
    if c.close() != 0:
        ecarts += 1
        print('ÉCART : mh-sim-cli ne s\'est pas arrêté proprement (valgrind ou ASan)')
    print(f'TOTAL : {args.cas} cas ({comptes["sim_traj"]} trajectoires, {pas_total} pas comparés ; '
          f'{comptes["sim_alea"]} suites de tirages ; {comptes["sim_parse"]} noms), {ecarts} écarts')
    sys.exit(1 if ecarts else 0)


if __name__ == '__main__':
    main()
