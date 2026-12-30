#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le levé fait par les seules sources communes (tests/leve_seul.c) est celui de mh-ppp survey, au bit près.

Deux heures simulées par mh-gnss-sim, avec et sans biais, avec et sans hauteur d'antenne. Lancé par
« make check-leve-partage » (dans make check). Rien ne sort de la machine.
"""
import argparse
import datetime
import os
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import essai_antenne_satellite as eas  # noqa: E402


def instants(obs):
    """Première et dernière époque du RINEX (GPS), en secondes depuis 1970, comme mh-ppp survey les lit."""
    t = [datetime.datetime(*(int(x) for x in e[2:18].split()), int(float(e[18:29])), tzinfo=datetime.timezone.utc)
         for e in obs.read_text().splitlines() if e.startswith('> ')]
    return int(t[0].timestamp()), int(t[-1].timestamp())


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--sim', required=True, type=pathlib.Path)
    ap.add_argument('--ppp', required=True, type=pathlib.Path)
    ap.add_argument('--seul', required=True, type=pathlib.Path, action='append')
    a = ap.parse_args()
    echecs = 0
    with tempfile.TemporaryDirectory(prefix='leve-partage-') as d:
        j = pathlib.Path(d)
        (j / 'satellites.atx').write_text(eas.table(0))   # sans antenne de satellite, le levé est refusé
        env = os.environ | {'SURVEY_DOWNLOAD': '0', 'SURVEY_DIR': d, 'PPP_ANTEX': str(j / 'satellites.atx')}
        subprocess.run([a.sim.resolve(), 'files', j, '7200', '30', '11'], check=True, capture_output=True)
        debut, fin = instants(j / 'sim.obs')
        for biais in (True, False):
            for hauteur in ('1.5', None):
                bia = ['--bia', j / 'sim.bia'] if biais else []
                h = ['--arp-height', hauteur] if hauteur else []
                subprocess.run([a.ppp.resolve(), 'survey', '--obs', j / 'sim.obs', '--sp3', j / 'sim.sp3', '--clk',
                                j / 'sim.clk', *bia, *h, '--json', j / 'hub.json'], check=True, capture_output=True, env=env)
                attendu = (j / 'hub.json').read_bytes()
                for seul in a.seul:
                    r = subprocess.run([seul.resolve(), j / 'sim.obs', j / 'sim.sp3', j / 'sim.clk', j / 'sim.bia' if biais else '-',
                                        hauteur or '-', str(debut), str(fin), j / 'seul.json'], capture_output=True, text=True, env=env)
                    bon = r.returncode == 0 and (j / 'seul.json').read_bytes() == attendu and re.search(rb'"arp": \[', attendu)
                    echecs += not bon
                    print(f'  {"ok   " if bon else "ÉCHEC"} {seul.name} : {"avec" if biais else "sans"} biais, hauteur {hauteur} '
                          f'{"" if bon else r.stderr[-500:]}')
                    (j / 'seul.json').unlink(missing_ok=True)
        # Horloges à la seconde, en deux fichiers qui se recouvrent : réunies en un temps proportionnel à leur nombre, et
        # pour une date donnée deux fois la première valeur est gardée.
        lignes = (j / 'sim.clk').read_text().splitlines(True)
        tete = ''.join(x for x in lignes if not x.startswith('AS '))
        dense, double = [], []
        for x in (x for x in lignes if x.startswith('AS ')):
            c = x.split()
            h, mi, s = int(c[5]), int(c[6]), float(c[7])
            for k in range(30):
                t = h * 3600 + mi * 60 + int(s) + k
                date = f'{t // 3600:02d} {t // 60 % 60:02d} {t % 60:9.6f}'
                dense.append(' '.join(c[:5]) + f' {date} ' + ' '.join(c[8:]) + '\n')
                double.append(' '.join(c[:5]) + f' {date}  1 9.999000000000E-02\n')
        # Trois satellites sur les deux jours d'avant, à la seconde aussi : 172 800 dates chacun.
        x = next(x for x in lignes if x.startswith('AS ')).split()
        jour = datetime.date(int(x[2]), int(x[3]), int(x[4]))
        for avant in (2, 1):
            jj = jour - datetime.timedelta(days=avant)
            dense += [f'AS {sat}  {jj.year} {jj.month:02d} {jj.day:02d} {t // 3600:02d} {t // 60 % 60:02d} {t % 60:9.6f}  1 '
                      '1.000000000000E-04\n' for sat in ('G01', 'G02', 'E01') for t in range(86400)]
        (j / 'dense.clk').write_text(tete + ''.join(dense))
        (j / 'double.clk').write_text(tete + ''.join(double[len(double) // 2:]))
        sorties = []
        for clk in (['dense.clk'], ['dense.clk', 'double.clk']):
            r = subprocess.run([a.ppp.resolve(), 'post', '--obs', j / 'sim.obs', '--sp3', j / 'sim.sp3',
                                *(x for f in clk for x in ('--clk', j / f)), '--csv', j / 'post.csv', '--quiet'],
                               capture_output=True, text=True, env=env, timeout=90)
            sorties.append((j / 'post.csv').read_bytes() if r.returncode == 0 else r.stderr[-300:])
        bon = isinstance(sorties[0], bytes) and sorties[0] == sorties[1]
        echecs += not bon
        print(f'  {"ok   " if bon else "ÉCHEC"} horloges à 1 s : {len(dense)} dates réunies, la première valeur gardée')
    print(f'essai_leve_partage : {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
