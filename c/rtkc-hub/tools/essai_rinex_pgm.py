# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle du rapport de conformité RINEX rendu par le Hub, sans réseau."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def ligne(contenu, etiquette):
    return f'{contenu:<60}{etiquette}\n'


def observation(version, entete_pgm):
    entete = [
        ligne(f'{version:>9}{"":11}{"OBSERVATION DATA":20}M: Mixed', 'RINEX VERSION / TYPE'),
        *entete_pgm,
        ligne('TEST00FRA', 'MARKER NAME'),
        ligne('GEODETIC', 'MARKER TYPE'),
        ligne('essai', 'OBSERVER / AGENCY'),
        ligne(f'{"0001":20}{"Recepteur":20}1', 'REC # / TYPE / VERS'),
        ligne(f'{"0002":20}Antenne', 'ANT # / TYPE'),
        ligne(f'{4274183.0:14.4f}{1010921.0:14.4f}{4614795.0:14.4f}', 'APPROX POSITION XYZ'),
        ligne(f'{0.0:14.4f}{0.0:14.4f}{0.0:14.4f}', 'ANTENNA: DELTA H/E/N'),
        ligne('G    1 C1C', 'SYS / # / OBS TYPES'),
        ligne(f'{30.0:10.3f}', 'INTERVAL'),
        ligne(f'{2026:6}{11:6}{1:6}{0:6}{0:6}{0.0:13.7f}     GPS', 'TIME OF FIRST OBS'),
        ligne(f'{18:6}', 'LEAP SECONDS'),
    ]
    if version == '3.05':
        entete.append(ligne('G', 'SYS / PHASE SHIFT'))
    entete.append(ligne('', 'END OF HEADER'))
    return ''.join(entete) + '> 2026 11 01 00 00  0.0000000  0  1\nG05  21000000.000  \n'


def principal(gnss):
    pgm = ligne(f'{"banc":20}{"RTK Community":20}20261101 010203 UTC', 'PGM / RUN BY / DATE')
    commentaire = ligne('Historique de la station', 'COMMENT')
    with tempfile.TemporaryDirectory(prefix='rinex-pgm-') as tmp:
        dossier = Path(tmp)
        cas = [
            ('4.02', [pgm, commentaire], None),
            ('4.02', [pgm, pgm, commentaire], None),
            ('4.02', [commentaire, pgm], 2),
            ('4.02', [pgm, commentaire, pgm], 4),
            ('4.00', [commentaire, pgm], 2),
            ('4.01', [commentaire, pgm], 2),
            ('3.05', [commentaire, pgm], None),
        ]
        commandes = []
        for i, (version, entete, _) in enumerate(cas):
            p = dossier / f'{i}.rnx'
            p.write_text(observation(version, entete), encoding='ascii')
            commandes.append(f'qc {p}\n')
        resultat = subprocess.run([gnss, 'oracle'], input=''.join(commandes), text=True,
                                 stdout=subprocess.PIPE, check=True, timeout=10)
        sorties = resultat.stdout.splitlines()
        assert len(sorties) == len(cas), resultat.stdout
        for sortie, (version, _, erreur) in zip(sorties, cas, strict=True):
            assert sortie.startswith('ok '), sortie
            q = json.loads(sortie[3:])
            assert q['version'] == version and q['sats'] == 1 and q['warnings'] == 0, q
            if erreur is None:
                assert q['conform'] and q['errors'] == 0, q
            else:
                assert not q['conform'] and q['errors'] == 1, q
                constat = next(f for f in q['findings'] if f['level'] == 'error')
                assert constat['line'] == erreur and 'PGM / RUN BY / DATE' in constat['message'], q
    print(f'{len(cas)} contrôles de l’ordre des lignes PGM')


if __name__ == '__main__':
    principal(sys.argv[1])
