#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Règle N de bout en bout, sur des mesures simulées de trois heures : ce que le hub et la Station répondent.

mh-gnss-sim écrit les mesures et les produits ; tests/leve_seul.c fait le levé, ses deux moitiés et les mesures par
les sources communes ; mh-leve-regles répond aux mêmes questions en ligne de commande. Trois heures donnent toujours
« trop court » : chaque cas dit ce qui s'ajoute ou disparaît. Lancé par « make check-leve-partage » (dans make check).
Rien ne sort de la machine.
"""
import argparse
import json
import math
import os
import pathlib
import re
import subprocess
import sys
import tempfile

DEBUT = 1793440818          # 31 octobre 2026, 10 h 00 min 18 s : début des mesures de mh-gnss-sim
JOUR = '2026-304'
DUREE = 10800
ANTENNE = 'ESSAIUNE        NONE'
COURT = ['too_short']


def table(sauf=(), satellites=True, haut_mm=0.0):
    """ANTEX : deux antennes de récepteur au décalage nul, l'une sans L2 ; satellites GPS et Galileo, sauf ceux nommés."""
    t = f'{"     1.4            M":<60}ANTEX VERSION / SYST\n{"":<60}END OF HEADER\n'
    for nom, bandes in ((ANTENNE, ('G01', 'G02', 'G05', 'E01', 'E05')), ('ESSAIDEUX       NONE', ('G01', 'G05', 'E01', 'E05'))):
        t += f'{"":<60}START OF ANTENNA\n{nom:<60}TYPE / SERIAL NO\n{"     0.0":<60}DAZI\n{"     0.0  90.0  90.0":<60}ZEN1 / ZEN2 / DZEN\n'
        for b in bandes:
            t += (f'{"   " + b:<60}START OF FREQUENCY\n{"      0.00      0.00      0.00":<60}NORTH / EAST / UP\n'
                  f'   NOAZI    0.00    0.00\n{"   " + b:<60}END OF FREQUENCY\n')
        t += f'{"":<60}END OF ANTENNA\n'
    for s, n, bandes in (('G', 32, (1, 2, 5)), ('E', 36, (1, 5, 7))) if satellites else ():
        for prn in range(1, n + 1):
            if f'{s}{prn:02d}' in sauf:
                continue
            t += (f'{"":<60}START OF ANTENNA\n{"BLOC D ESSAI":<20}{f"{s}{prn:02d}":<40}TYPE / SERIAL NO\n'
                  f'{"     0.0":<60}DAZI\n{"     0.0  17.0  17.0":<60}ZEN1 / ZEN2 / DZEN\n')
            for b in bandes:
                t += (f'{f"   {s}{b:02d}":<60}START OF FREQUENCY\n{f"      0.00      0.00{haut_mm:10.2f}":<60}NORTH / EAST / UP\n'
                      f'   NOAZI    0.00    0.00\n{f"   {s}{b:02d}":<60}END OF FREQUENCY\n')
            t += f'{"":<60}END OF ANTENNA\n'
    return t


def epoques(texte):
    tete, fin, corps = texte.partition('END OF HEADER\n')
    return tete + fin, ['> ' + e for e in corps.split('> ')[1:]]


def antenne_annoncee(texte, nom):
    return re.sub(r'(?m)^.{60}ANT # / TYPE$', f'{"":<20}{nom:<40}ANT # / TYPE', texte)


def sans_seconde_frequence(texte):
    """Types de la seconde et de la troisième fréquence renommés en Doppler : les valeurs restent, sans code ni phase."""
    return re.sub(r'(?m)^([GE]    6) C1C L1C \w{3} \w{3} \w{3} \w{3}', r'\1 C1C L1C D2W D2L D5Q D5X', texte)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for o in ('--sim', '--seul', '--regles'):
        ap.add_argument(o, required=True, type=lambda p: pathlib.Path(p).resolve())
    a = ap.parse_args()
    n = echecs = 0

    def exiger(bon, quoi, detail=''):
        nonlocal n, echecs
        n += 1
        echecs += not bon
        print(f'  {"ok   " if bon else "ÉCHEC"} {quoi} {"" if bon else detail}')

    with tempfile.TemporaryDirectory(prefix='leve-regles-') as t:
        d = pathlib.Path(t)
        (d / 'atx').mkdir()
        (d / 'atx' / 'essai.atx').write_text(table())
        env = dict(os.environ, SURVEY_DOWNLOAD='0', SURVEY_DIR=t, PPP_ANTEX=str(d / 'atx' / 'essai.atx'))

        def simuler(nom, **plus):
            subprocess.run([a.sim, 'files', d / nom, str(DUREE), '30', '5', *(f'{k}={v}' for k, v in plus.items())],
                           check=True, capture_output=True)
            bia = re.sub(r'2026:\d{3}:\d{5} 2026:\d{3}:\d{5}', '2026:304:00000 2026:305:00000', (d / nom / 'sim.bia').read_text())
            # Comme CODE : aucun biais pour E5b.
            (d / nom / 'sim.bia').write_text(re.sub(r'(?m)^ OSB .* [CL]7Q .*\n', '', bia))
            obs = antenne_annoncee((d / nom / 'sim.obs').read_text(), ANTENNE)
            (d / nom / 'sim.obs').write_text(obs)
            return obs

        def leve(nom, obs, antenne=ANTENNE, hauteur='1.5', dossier='un'):
            """Avis de la règle N et résultat ; None si le calcul échoue."""
            j = d / dossier
            (d / 'cas.obs').write_text(obs)
            r = subprocess.run([a.seul, d / 'cas.obs', j / 'sim.sp3', j / 'sim.clk', j / 'sim.bia', hauteur, str(DEBUT),
                                str(DEBUT + DUREE), d / 'cas.json', antenne], capture_output=True, text=True, env=env)
            if r.returncode:
                return {'verdict': 'échec', 'reasons': [r.stderr[-300:]]}, None
            return json.loads(r.stdout), json.loads((d / 'cas.json').read_text())

        def demander(question, **cles):
            r = subprocess.run([a.regles, question, *(f'{k}={v}' for k, v in cles.items())], capture_output=True, text=True, env=env)
            return json.loads(r.stdout) if r.returncode == 0 else {'code': r.returncode, 'erreur': r.stderr}

        def en_ligne(mesures, **plus):
            """Même décision en ligne de commande, à partir de « mesures_n »."""
            cles = {k: int(v) if isinstance(v, bool) else v for k, v in {**mesures, **plus}.items() if v is not None and k != 'epoques'}
            return demander('N', **cles)

        def cas(nom, verdict, raisons, *p, **k):
            avis, r = leve(nom, *p, **k)
            exiger(avis['verdict'] == verdict and avis['reasons'] == raisons, f'{nom} : {verdict}, {raisons}', avis)
            if r:
                x = en_ligne(r['mesures_n'])
                exiger(x.get('verdict') == avis['verdict'] and x.get('raisons') == avis['reasons'], f'{nom} : même réponse de mh-leve-regles', x)
            return r

        un = simuler('un')
        bon = cas('levé de trois heures', 'refused', COURT, un)
        m = bon['mesures_n']
        exiger(m['duree_h'] == 3 + 1 / 120 and m['trou_h'] == 0 and m['part_4gal'] == 1 and m['jour'] == m['jour_biais'] == JOUR,
               'durée, trou, Galileo et jours', m)
        # Les mêmes mesures en ligne de commande, sur la journée entière.
        j = d / 'un'
        (d / 'cas.obs').write_text(un)
        fichiers = {'obs': d / 'cas.obs', 'jour': JOUR, 'orbites': j / 'sim.sp3', 'horloges': j / 'sim.clk', 'biais': j / 'sim.bia',
                    'antex': d / 'atx' / 'essai.atx', 'antenne': ANTENNE}
        decale = {**fichiers, 'obs': d / 'zero.obs'}
        (d / 'zero.obs').write_text(re.sub(r'(?m)^(> 2026 10 31 \d\d \d\d )(\d\d)', lambda x: x[1] + f'{int(x[2]) - 18:02d}', un))
        x = demander('MESURES', **decale)
        exiger(x.get('epoques') == 361 and all(x[k] == m[k] for k in x if k in m), 'MESURES : mêmes valeurs que le levé', (x, m))

        # Récepteur GPS seul, puis Galileo E1/E5b, sans biais chez CODE : pas de second avis, jamais un écart nul (N7).
        tete, corps = epoques(un)
        gps = tete + ''.join(re.sub(r'(?m)^E\d\d.*\n', '', re.sub(r'^(.{32})...', lambda x, e=e: x[1] + f'{e.count(chr(10) + "G"):3d}', e)) for e in corps)
        cas('GPS seul', 'refused', [*COURT, 'no_second_opinion'], gps)
        sans_e5a = re.sub(r'(?m)^E    6 C1C L1C C5Q L5Q', 'E    6 C1C L1C D5Q D5X', un)
        r = cas('Galileo E1/E5b', 'refused', [*COURT, 'no_second_opinion'], sans_e5a)
        exiger(r and r['mesures_n']['part_4gal'] == 0, 'Galileo E1/E5b : aucun satellite à deux bandes avec biais')

        # Une seule fréquence (N6) : la mesure suffit à refuser, que le calcul rende une position ou non.
        (d / 'cas.obs').write_text(sans_seconde_frequence(un))
        x = demander('MESURES', **fichiers | {'obs': d / 'cas.obs'})
        exiger(x.get('part_5gps') == 0 and x.get('part_4gal') == 0, 'une seule fréquence : aucune époque utile', x)
        avis, _ = leve('une seule fréquence', sans_seconde_frequence(un))
        exiger(avis['verdict'] == 'échec' or 'too_few_dual_gps' in avis['reasons'], 'une seule fréquence : pas accepté', avis)

        # Base montée de 10 cm au milieu (N9), et changement d'antenne annoncé au milieu (N2).
        haut = simuler('haut', h=87.4)
        deux = epoques(haut)[1]
        for sens, texte in (('montée', tete + ''.join(corps[:180] + deux[180:])), ('descendue', tete + ''.join(deux[:180] + corps[180:]))):
            avis, r = leve(sens, texte)
            exiger(avis['verdict'] == 'refused' and 'halves_disagree' in avis['reasons'], f'base {sens} de 10 cm au milieu', avis)
            exiger(r and 0.05 < r['mesures_n']['moities_haut_m'] < 0.15, f'base {sens} : écart des moitiés', r and r['mesures_n'])
        evenement = f'>                              4  1\n{"99":<20}{ANTENNE:<40}ANT # / TYPE\n'
        cas('antenne remplacée par une autre du même type', 'refused', ['equipment_changed', *COURT],
            tete + ''.join(corps[:180]) + evenement + ''.join(corps[180:]))

        # Antenne (N1, N2, N11).
        cas('antenne vide', 'refused', ['antenna_missing', 'antenna_differs_from_file', *COURT], un, antenne='')
        cas('antenne dite sans « NONE » : la même', 'refused', COURT, un, antenne='ESSAIUNE')
        cas('ADVNULLANTENNA', 'refused', ['antenna_missing', *COURT], antenne_annoncee(un, 'ADVNULLANTENNA'), antenne='ADVNULLANTENNA')
        inconnue = 'ESSAITROIS      NONE'
        avis, _ = leve('antenne absente de la table', antenne_annoncee(un, inconnue), antenne=inconnue)
        exiger(avis['verdict'] == 'échec' or 'antenna_not_in_table' in avis['reasons'], 'antenne absente de la table : pas accepté', avis)
        x = en_ligne(m, antenne=inconnue, antenne_dans_table=False)
        exiger(x['raisons'] == ['antenna_not_in_table', *COURT], 'antenne absente de la table : N1', x)
        cas('antenne corrigée après les mesures, sans confirmation', 'refused', ['antenna_differs_from_file', *COURT],
            antenne_annoncee(un, 'ESSAIDEUX       NONE'))
        x = en_ligne({**m, 'reglage_differe': True}, antenne_confirmee=1)
        exiger(x['raisons'] == COURT, 'antenne corrigée et confirmée en place : plus de raison', x)
        cas('étalonnage sans L2', 'refused', [*COURT, 'calibration_incomplete'], antenne_annoncee(un, 'ESSAIDEUX       NONE'), antenne='ESSAIDEUX       NONE')
        cas('radôme non étalonné', 'refused', [*COURT, 'radome_not_calibrated'], antenne_annoncee(un, 'ESSAIUNE        SCIS'), antenne='ESSAIUNE        SCIS')

        # Table d'antennes sans satellite : les deux calculs partagent l'erreur de hauteur, rien d'autre ne la montre.
        atx = d / 'atx' / 'essai.atx'
        atx.write_text(table(satellites=False))
        cas('table sans aucune antenne de satellite', 'refused', ['satellite_antennas_missing', *COURT], un)
        # Réponse non donnée à mh-leve-regles : inconnue, donc refusée.
        x = en_ligne({k: v for k, v in bon['mesures_n'].items() if k != 'satellites_dans_table'})
        exiger(x.get('verdict') == 'refused' and x.get('raisons') == ['satellite_antennas_missing', *COURT],
               'antennes de satellite non dites : refusé', x)
        # Quelques satellites absents : écartés, nommés, comptés ; le levé reste jugé sur les autres.
        atx.write_text(table(sauf=('G02', 'E04')))
        r = cas('deux satellites absents de la table', 'refused', COURT, un)
        exiger(r and r['satellites_without_antenna'] == ['G02', 'E04'] and r['mesures_n']['satellites_ecartes'] == 2
               and any('écartés du calcul : G02, E04' in x for x in r['warnings']), 'satellites écartés nommés et comptés', r)
        sans = tete + ''.join(re.sub(r'(?m)^(G02|E04).*\n', '', re.sub(r'^(.{32})...', lambda x, e=e: x[1] + f'{e.count(chr(10) + "G") + e.count(chr(10) + "E") - e.count(chr(10) + "G02") - e.count(chr(10) + "E04"):3d}', e))
                              for e in corps)
        atx.write_text(table())
        r2 = leve('sans ces satellites', sans)[1]
        exiger(r and r2 and r['itrf2020'] == r2['itrf2020'], 'satellites écartés : même position que sans leurs mesures', (r, r2))
        exiger(bon['mesures_n']['satellites_ecartes'] == 0 and 'satellites_without_antenna' not in bon, 'table complète : rien d\'écarté')

        # Hauteur d'antenne absente, nulle, juste ou fausse : le même ARP, à 0,1 mm, et le même avis.
        ref = bon['itrf2020']['arp']
        for h in ('0', '1.6', '-'):
            avis, r = leve(f'hauteur {h}', un, hauteur=h)
            exiger(r and avis['reasons'] == COURT and math.dist(r['itrf2020']['arp'], ref) < 1e-4, f'hauteur {h} : même ARP', avis)

        # Produits d'un autre jour, puis de deux familles : N3, même quand le calcul échoue.
        for k, ext, avant, apres in (('orbites', 'sp3', '*  2026 10 31', '*  2026 10 30'), ('horloges', 'clk', ' 2026 10 31', ' 2026 10 30'),
                                     ('biais', 'bia', '2026:304:00000 2026:305:00000', '2026:303:00000 2026:304:00000')):
            f = d / f'autre.{ext}'
            f.write_text((j / f'sim.{ext}').read_text().replace(avant, apres))
            x = demander('MESURES', **decale | {k: f})
            y = demander('N', **{c: int(v) if isinstance(v, bool) else v for c, v in x.items() if c not in ('regle', 'epoques')},
                         satellites_dans_table='sans_objet', jour=JOUR, antenne=ANTENNE, antenne_confirmee=0, voisine='sans_objet', c_plan_m=0.01, c_haut_m=0.02, moyenne_retenue=0)
            exiger(x.get(f'jour_{k}') == '2026-303' and 'products_other_day' in y.get('raisons', []) and y['verdict'] == 'refused',
                   f'{k} de la veille, sans aucun calcul : N3', (x, y))
            exiger('satellite_antennas_missing' not in y['raisons'], f'{k} de la veille : pas de calcul, pas de question sur les satellites', y)
        for ext, mot in (('sp3', 'RAPID'), ('clk', 'FINAL')):
            f = j / f'sim.{ext}'
            f.write_text(f.read_text().replace('\n', f'\n/* {mot} ORBITS\n' if ext == 'sp3' else f'\n{mot + " CLOCKS":<60}COMMENT\n', 1))
        cas('orbites rapides, horloges finales', 'refused', ['products_mixed', *COURT], un)

        # ECARTS : fichiers de post et de survey, positions absentes, position autonome.
        def resume(z, fixees=10, moyenne=0.0):
            f = d / f'post{len(list(d.glob("post*")))}.json'
            f.write_text(json.dumps({'summary': {'solutions': 10, 'fixed': fixees, 'last': {'x': ref[0], 'y': ref[1], 'z': ref[2] + z},
                                                 'fixed_mean_ecef': None if moyenne is None else [ref[0], ref[1], ref[2] + moyenne]}}))
            return f
        zero = resume(0.0)
        x = demander('ECARTS', ge=zero, g=resume(0.02, 0, None), ge_1=zero, hauteur='0.0', autonome=','.join(map(repr, ref)))
        exiger(x.get('code') == 1, 'ECARTS sans survey et deux solutions : on ne sait pas laquelle est retenue', x)
        x = demander('ECARTS', ge=zero, ge_1=zero, ge_2=resume(0.0, 10, 0.03), g_1=zero, hauteur='0.0', autonome=','.join(map(repr, ref)))
        exiger(x.get('ecart_plan_m', 0) is None and x['moyenne_retenue'] is True and x['moyenne_plan_m'] == 0 and x['sigma_plan_m'] is None
               and abs(math.hypot(x['moities_plan_m'], x['moities_haut_m']) - 0.03) < 1e-6 and x['autonome_plan_m'] < 1e-6, 'ECARTS : un seul calcul', x)
        for args in (['N', 'duree_h=24', 'duree_h=24'], ['N', 'duree=24'], ['N', 'duree_h'], ['N', 'c_plan_m=0.5'], ['N', 'jour=hier'], ['MESURES'],
                     ['ECARTS'], ['H'], []):
            r = subprocess.run([a.regles, *args], capture_output=True, text=True)
            exiger(r.returncode == 2 and not r.stdout and r.stderr, f'commande refusée : {" ".join(args) or "(rien)"}', r)
    print(f'essai_leve_regles : {n} contrôles, {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
