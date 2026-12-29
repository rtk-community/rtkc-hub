#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Durée utile d'un levé absolu selon la cadence de la base, sur des jeux simulés de deux heures.

mh-gnss-sim files écrit les mesures à 1, 15, 30 et 60 s ; mh-ppp survey calcule le levé, avec ou sans lacune
d'une demi-heure, puis avec un changement de cadence en cours d'enregistrement. La durée rendue est celle des mesures traitées, la lacune en moins, et la position ne dépend
pas de ce compte. Lancé par « make essai-leve-duree » (dans make check). Rien ne sort de la machine.
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import essai_antenne_satellite as eas  # noqa: E402

DUREE_S = 7200
LACUNE = (1800, 3600)   # secondes depuis le début


def sans(texte, pas):
    """RINEX d'observation sans les époques de la lacune."""
    tete, fin, corps = texte.partition('END OF HEADER\n')
    epoques = ['>' + e for e in corps.split('\n>')]
    epoques[0] = epoques[0][1:]
    garde = [e.rstrip('\n') for i, e in enumerate(epoques) if not LACUNE[0] <= i * pas < LACUNE[1]]
    return tete + fin + '\n'.join(garde) + '\n'


def deux_cadences(texte, pas, change, trou):
    """RINEX à la cadence `pas`, puis une époque sur deux à partir de `change` s ; rien pendant `trou` s avant."""
    tete, fin, corps = texte.partition('END OF HEADER\n')
    epoques = ['>' + e for e in corps.split('\n>')]
    epoques[0] = epoques[0][1:]
    garde = [e.rstrip('\n') for i, e in enumerate(epoques)
             if i * pas <= change - trou or (i * pas >= change and i % 2 == 0)]
    return tete + fin + '\n'.join(garde) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--sim', required=True, type=pathlib.Path)
    ap.add_argument('--ppp', required=True, type=pathlib.Path)
    a = ap.parse_args()
    echecs = 0
    with tempfile.TemporaryDirectory(prefix='leve-duree-') as d:
        antennes = pathlib.Path(d) / 'satellites.atx'   # sans antenne de satellite, le levé est refusé
        antennes.write_text(eas.table(0))
        for pas in (1, 15, 30, 60):
            j = pathlib.Path(d) / str(pas)
            subprocess.run([a.sim.resolve(), 'files', j, str(DUREE_S), str(pas), '3'], check=True, capture_output=True)
            for lacune in (False, True) + (('cadence', 'cadence et lacune') if pas == 30 else ()):
                obs = j / ('lacune.obs' if lacune else 'sim.obs')
                if isinstance(lacune, str):
                    obs.write_text(deux_cadences((j / 'sim.obs').read_text(), pas, 3600, 1800 if 'lacune' in lacune else 0))
                elif lacune:
                    obs.write_text(sans((j / 'sim.obs').read_text(), pas))
                r = subprocess.run([a.ppp.resolve(), 'survey', '--obs', obs, '--nav', j / 'sim.nav', '--sp3', j / 'sim.sp3', '--clk',
                                    j / 'sim.clk', '--bia', j / 'sim.bia', '--json', j / 'r.json'],
                                   capture_output=True, text=True, env=dict(os.environ, SURVEY_DOWNLOAD='0', SURVEY_DIR=str(j),
                                                                          PPP_ANTEX=str(antennes)))
                if r.returncode:
                    sys.exit(f'mh-ppp survey : code {r.returncode}\n{r.stderr[-1500:]}')
                leve = json.loads((j / 'r.json').read_text())
                attendu = 1.5 if lacune is True or lacune == 'cadence et lacune' else 2.0
                # Une époque de plus ou de moins aux bords ; deux si la cadence change.
                bon = isinstance(leve['hours'], float) and abs(leve['hours'] - attendu) <= (120 if isinstance(lacune, str) else max(pas, 30)) * 1.01 / 3600
                bon &= any(f'session de {attendu:.1f} h' in x for x in leve['warnings'])
                bon &= not {'step_s', 'check_retained_enu', 'check_retained_minus_last_enu', 'mesures_n'} & set(leve)   # sortie de la commande inchangée
                echecs += not bon
                print(f'  {"ok   " if bon else "ÉCHEC"} mesures toutes les {pas} s{", puis 60 s" if isinstance(lacune, str) else ""}{", lacune de 30 min" if attendu == 1.5 else ""} : '
                      f'{leve["hours"]} h pour {attendu} attendues, {leve["solutions"]:.0f} solutions')
    print(f'essai_leve_duree : {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
