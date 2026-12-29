#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Nos trames IGS SSR (4076) lues par un décodeur extérieur, RTKLIB-EX, et comparées champ par champ.

  1. les 42 messages par satellite écrits selon la norme (build/test-ssr-igs-san FICHIER), que notre codec relit et
     réécrit à l'identique (tests/test_ssr_igs.c) ;
  2. les envois du service pendant tools/essai_ssr_combine.py --garder DOSSIER, comparés à ce qu'y lit
     tools/ssr_independant.py.

Le VTEC (IM201) n'est pas comparé ici. Contrôle à la main : RTKLIB-EX n'est pas dans le dépôt, donc pas dans make check.

  python3 -I tools/controle_rtklib_ssr.py --rtklib DOSSIER_DES_SOURCES --norme norme.rtcm3 --publies DOSSIER
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import ssr_independant as si  # noqa: E402

SOURCES = 'rtcm rtcm2 rtcm3 rtcm3e rtkcmn trace ephemeris preceph sbas ionex geoid rinex sofa tides'.split()


class Rtklib:
    def __init__(self, src, d):
        self.prog, self.d = Path(d) / 'lecteur', Path(d)
        src = Path(src) / 'src'
        subprocess.run(['cc', '-O1', '-w', '-DTRACE', '-DENAGLO', '-DENAGAL', '-DENAQZS', '-DENACMP', '-DNFREQ=6', '-DNEXOBS=3',
                        f'-I{src}', str(ICI / 'controle_rtklib_ssr.c')] + [str(src / f'{x}.c') for x in SOURCES]
                       + ['-lm', '-lpthread', '-o', str(self.prog)], check=True)

    def lire(self, octets, gps):
        """[(satellite, champs)] et [(fournisseur, solution, iod)] par message."""
        trace = self.d / 'trace'
        r = subprocess.run([str(self.prog), str(gps), str(trace)], input=octets, capture_output=True, check=True)
        sats = [(x.split(' ')[0], dict(c.split('=', 1) for c in x.split(' ')[1:])) for x in r.stdout.decode().splitlines()]
        tetes = [tuple(int(v) for v in m) for m in
                 re.findall(r'decode_ssr\w*_head:.*iod=(\d+).*provid=(\d+) solid=(\d+)', trace.read_text(errors='replace'))]
        return sats, tetes


def norme(rk, fichier):
    """Mêmes valeurs que tests/test_ssr_igs.c."""
    def v(sat, champ, maxi):
        return (sat * 7919 + champ * 104729 + 13) % maxi * (-1 if champ % 2 else 1)
    prn = {'G': (1, 17, 32), 'R': (1, 13, 27), 'E': (2, 19, 36), 'J': (1, 4, 10), 'C': (1, 35, 63), 'S': (20, 39, 58)}
    sig = {'G': '1C 2W 2C 2D', 'R': '1P 2C 6A 3Q', 'E': '1C 5Q 7I 6C', 'J': '1C 6E 2S 6L', 'C': '2I 5D 7Q 6A', 'S': '1C 5I 5Q 5Q'}
    trames = si.trames(fichier.read_bytes())
    n = ecarts = inconnus = 0
    for i, corps in enumerate(trames):
        s, genre = 'GREJCS'[i // 7], i % 7 + 1
        t = b'\xd3' + len(corps).to_bytes(2, 'big') + corps
        lus, tetes = rk.lire(t + si.crc24q(t).to_bytes(3, 'big'), 2442 * 604800 + 345678)
        if tetes != [(9, 0xA5C3, 6)]:
            ecarts += 1
            print(f'ÉCART {s} IGM0{genre} : IOD, fournisseur, solution {tetes}')
        lus = dict(lus)
        for k in range(3):
            nom = f'{s}{prn[s][k]:02d}' if s != 'S' else f'{100 + prn[s][k]}'
            if nom not in lus:
                inconnus += 1
                print(f'non lu par RTKLIB (il s\'arrête à C50) : {nom}, IGM0{genre}')
                ecarts += nom != 'C63'
                continue
            x, faux = lus[nom], []

            def voir(champ, attendu, pas):
                vu = [float(y) for y in x.get(champ, 'nan').split(',')]
                if len(vu) != len(attendu) or any(not abs(a - b) <= p / 2 for a, b, p in zip(vu, attendu, pas)):
                    faux.append(f'{champ} {vu} au lieu de {attendu}')
            rang = {1: (0,), 2: (1,), 3: (0, 1), 4: (2,), 5: (4,), 6: (5,), 7: (3,)}[genre]
            for q in rang:
                if x[f't{q}'] != '345678/10/9':
                    faux.append(f't{q} {x[f"t{q}"]}')
            if genre in (1, 3):
                o = [v(k, j, 1 << b - 1) * p for j, (b, p) in enumerate(zip(si.BITS_ORBITE, si.LSB_ORBITE))]
                voir('o', o, si.LSB_ORBITE)
                voir('iode', [200 + k], [1])
                voir('repere', [1], [1])
            if genre in (2, 3):
                voir('c', [v(k, 6 + j, 1 << b - 1) * p for j, (b, p) in enumerate(zip(si.BITS_HORLOGE, si.LSB_HORLOGE))], si.LSB_HORLOGE)
            if genre == 4:
                voir('hr', [v(k, 9, 1 << 21) * 1e-4], [1e-4])
            if genre == 7:
                voir('ura', [40 + k], [1])
            if genre == 6:
                voir('lacet', [(300 + k) / 256 * 180, -5 / 8192 * 180], [.01, .001])
            if genre in (5, 6):
                noms = sig[s].split()
                for j, g in enumerate(noms):
                    if g in noms[j + 1:]:    # SBAS : trois signaux seulement, le dernier est écrit deux fois
                        continue
                    voir(('C' if genre == 5 else 'P') + g, [v(k, j, 1 << 13) * .01 if genre == 5 else v(k, j, 1 << 19) * 1e-4],
                         [.01 if genre == 5 else 1e-4])
                autres = {c[1:] for c in x if re.fullmatch('[CP][0-9][A-Z]', c)} - set(noms)
                if autres:
                    faux.append(f'signaux en trop {sorted(autres)}')
            n += 1
            ecarts += bool(faux)
            for f in faux:
                print(f'ÉCART {nom}, IGM0{genre} : {f}')
    print(f'norme : {len(trames)} messages, {n} satellites comparés, {inconnus} non lus par RTKLIB, {ecarts} écart(s)')
    return ecarts


def publies(rk, dossier):
    n = biais = ecarts = 0
    envois = sorted(dossier.glob('*.rtcm3'))
    for f in envois:
        t, d = int(f.stem.split('-')[1]), f.read_bytes()
        lus, tetes = rk.lire(d, si.gps(t)[0] * 604800 + si.gps(t)[1])
        p = si.lire_ssr(d)
        vus, faux = {}, []
        for nom, x in lus:
            vus.setdefault(nom, {}).update(x)
        if sorted(tetes) != sorted((e['iod'], e['fournisseur'], e['solution']) for e in p['entetes']):
            faux.append(f'en-têtes {tetes}')
        if set(vus) != set(p['sats']):
            faux.append(f'satellites {sorted(set(vus) ^ set(p["sats"]))}')
        tow, udi, iod = (p['entetes'][0][c] for c in ('tow', 'udi', 'iod'))
        for nom, c in p['sats'].items():
            x = vus.get(nom, {})
            if 'c' in c:
                n += 1
                o, h = ([float(y) for y in x[q].split(',')] for q in 'oc')
                if any(abs(a - b) > l / 2 for a, b, l in zip(o + h, c['o'] + c['c'], si.LSB_ORBITE + si.LSB_HORLOGE)) \
                        or int(x['iode']) != c['iode'] or x['repere'] != '0' or {x['t0'], x['t1']} != {f'{tow}/{udi}/{iod}'}:
                    faux.append(f'{nom} : {x} au lieu de {c}')
            if 'b' in c:
                b = {q[1:]: float(y) for q, y in x.items() if re.fullmatch('C[0-9][A-Z]', q)}
                biais += len(c['b'])
                # Un biais nul ne se distingue pas d'un biais absent dans RTKLIB.
                if set(b) - set(c['b']) or any(abs(b.get(g, 0.0) - y) > .005 for g, y in c['b'].items()):
                    faux.append(f'{nom} : biais {b} au lieu de {c["b"]}')
        ecarts += bool(faux)
        for q in faux[:3]:
            print(f'ÉCART {f.name} : {q}')
    print(f'publiés : {len(envois)} envois, {n} satellites et {biais} biais comparés, {ecarts} envoi(s) en écart')
    return ecarts + (not envois)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rtklib', required=True)
    ap.add_argument('--norme', type=Path, required=True)
    ap.add_argument('--publies', type=Path, required=True)
    a = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='rtklib-ssr-') as d:
        rk = Rtklib(a.rtklib, d)
        return 1 if norme(rk, a.norme) + publies(rk, a.publies) else 0


if __name__ == '__main__':
    sys.exit(main())
