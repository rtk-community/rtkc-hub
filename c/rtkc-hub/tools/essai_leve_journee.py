#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Règle N sur des journées entières et entièrement fabriquées : bonnes journées, puis journées qu'il ne faut pas accepter.

tests/leve_ciel.c écrit le ciel, tests/leve_seul.c fait le levé par les sources communes au hub et à la Station.
Lancé par « make check-leve-partage » (dans make check). Rien ne sort de la machine.

  --tableau FICHIER   à la place : bonnes journées et déplacements de fin de journée, valeur par valeur, pour choisir le
                      seuil MH_LEVE_FIN_M (une demi-heure environ).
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

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from essai_leve_regles import ANTENNE, antenne_annoncee, epoques, table

JOUR = 20753                # 27 octobre 2026, un mardi
JOUR_N = '2026-300'


def couper(texte, genre, heure):
    """Produit gardé jusqu'à `heure` comprise (24 : la journée entière, sans le lendemain)."""
    if genre == 'sp3':
        tete, *blocs = re.split(r'(?m)^(?=\*  )', texte)
        fin = blocs[-1][blocs[-1].find('EOF'):] if 'EOF' in blocs[-1] else ''
        garde = [b for b in blocs if dans(b[3:].split()[:6], heure)]
        return tete + ''.join(garde).replace('EOF\n', '') + (fin or 'EOF\n')
    return ''.join(x for x in texte.splitlines(True) if not x.startswith('AS ') or dans(x.split()[2:8], heure, genre))


def dans(date, heure, genre='sp3'):
    a, m, j, h, mi = (int(float(x)) for x in date[:5])
    t = (j - 27) * 24 + h + mi / 60
    return (a, m) == (2026, 10) and 0 <= t <= heure and not (genre == 'clk' and t >= 24)


class Banc:
    def __init__(self, ciel, seul, dossier):
        self.ciel, self.seul, self.d = ciel, seul, pathlib.Path(dossier)
        (self.d / 'atx').mkdir()
        self.atx = self.d / 'atx' / 'essai.atx'
        self.atx.write_text(table())
        self.env = dict(os.environ, SURVEY_DOWNLOAD='0', SURVEY_DIR=str(self.d), PPP_ANTEX=str(self.atx))

    def simuler(self, graine=5, deplacement=None, bruit=(), duree=86370, pas=30):
        """Mesures et produits d'une journée ; `deplacement` : (heure, est, nord, haut)."""
        j = self.d / 'ciel'
        subprocess.run([self.ciel, j, str(duree), str(pas), str(graine), str(JOUR), *map(str, deplacement or (-1, 0, 0, 0)),
                        *map(str, bruit)], check=True, capture_output=True)
        s = {'obs': antenne_annoncee((j / 'sim.obs').read_text(), ANTENNE)}
        for g in ('sp3', 'clk'):
            s[g] = couper((j / f'sim.{g}').read_text(), g, 24)
        bia = re.sub(r'2026:\d{3}:\d{5} 2026:\d{3}:\d{5}', '2026:300:00000 2026:301:00000', (j / 'sim.bia').read_text())
        s['bia'] = re.sub(r'(?m)^ OSB .* [CL]7Q .*\n', '', bia)
        v = json.loads((j / 'truth.json').read_text())['ecef']
        lat, lon = math.atan2(v[2], math.hypot(v[0], v[1])), math.atan2(v[1], v[0])
        s['verite'], s['axes'] = v, (lat, lon)
        return s

    def leve(self, s, antenne=ANTENNE, duree=86370, **autres):
        """(avis, résultat) du levé ; `autres` remplace un fichier."""
        s = {**s, **autres}
        for g in ('obs', 'sp3', 'clk', 'bia'):
            (self.d / f'cas.{g}').write_text(s[g])
        r = subprocess.run([self.seul, *(self.d / f'cas.{g}' for g in ('obs', 'sp3', 'clk', 'bia')), '0', str(JOUR * 86400),
                            str(JOUR * 86400 + duree), self.d / 'cas.json', antenne], capture_output=True, text=True, env=self.env)
        if r.returncode:
            return {'verdict': 'échec', 'reasons': [r.stderr[-300:]]}, {}
        return json.loads(r.stdout), json.loads((self.d / 'cas.json').read_text())

    @staticmethod
    def erreur_mm(s, r, enu=(0, 0, 0)):
        """Position retenue moins position de l'antenne en fin de journée (est, nord, haut), en mm."""
        lat, lon = s['axes']
        e = (-math.sin(lon), math.cos(lon), 0)
        n = (-math.sin(lat) * math.cos(lon), -math.sin(lat) * math.sin(lon), math.cos(lat))
        u = (math.cos(lat) * math.cos(lon), math.cos(lat) * math.sin(lon), math.sin(lat))
        d = [a - b for a, b in zip(r['itrf2020']['arp'], s['verite'])]
        return [round(1000 * (sum(x * y for x, y in zip(d, a)) - v), 1) for a, v in zip((e, n, u), enu)]


def gps_seul(texte):
    """Mesures d'un récepteur sans Galileo."""
    tete, corps = epoques(texte)
    return tete + ''.join(re.sub(r'(?m)^E\d\d.*\n', '', re.sub(r'^(.{32})...', lambda x, e=e: x[1] + f'{e.count(chr(10) + "G"):3d}', e)) for e in corps)


def decaler(texte, apres_h, s, pas=30):
    """Récepteur dont l'horloge prend `s` secondes à partir de `apres_h` : heures écrites ET mesures de ces heures-là (chaque
    valeur est avancée de sa pente, lue sur les époques voisines)."""
    tete, blocs = epoques(texte)
    lues = []
    for b in blocs:
        l = b.rstrip('\n').split('\n')
        lues.append((l[0], {x[:3]: [(x[k:k + 14], x[k + 14:k + 16]) for k in range(3, len(x), 16)] for x in l[1:]}))
    sortie = []
    for i, (e, sats) in enumerate(lues):
        h, mi, sec = int(e[13:15]), int(e[16:18]), float(e[18:29])
        if h + mi / 60 < apres_h:
            sortie.append(blocs[i])
            continue
        avant, apres = lues[max(i - 1, 0)][1], lues[min(i + 1, len(lues) - 1)][1]
        lignes = [f'{e[:18]}{sec + s:11.7f}{e[29:]}']
        for nom, valeurs in sats.items():
            x = nom
            for k, (v, drapeau) in enumerate(valeurs):
                a, c = ((d[nom][k][0] if nom in d and k < len(d[nom]) else '') for d in (avant, apres))
                if v.strip():
                    bords = [(float(q), t) for q, t in ((a, -pas), (v, 0), (c, pas)) if q.strip()]
                    pente = (bords[-1][0] - bords[0][0]) / (bords[-1][1] - bords[0][1]) if len(bords) > 1 else 0.0
                    x += f'{float(v) + pente * s:14.3f}{drapeau}'
                else:
                    x += v + drapeau
            lignes.append(x)
        sortie.append('\n'.join(lignes) + '\n')
    return tete + ''.join(sortie)


def essai(b):
    n = echecs = 0

    def cas(nom, s, verdict, raisons, limite_mm=None, verifier=lambda r: True, enu=(0, 0, 0), **autres):
        nonlocal n, echecs
        avis, r = b.leve(s, **autres)
        e = b.erreur_mm(s, r, enu) if r else None
        n += 1
        bon = avis['verdict'] == verdict and avis['reasons'] == raisons and verifier(r) and \
            (limite_mm is None or (e and max(map(abs, e)) < limite_mm))
        echecs += not bon
        print(f'  {"ok   " if bon else "ÉCHEC"} {nom} : {verdict}, {raisons} {"" if bon else (avis, e, r.get("mesures_n"))}', flush=True)
        return r

    s = b.simuler()
    cas('bonne journée', s, 'ok', [], 5, lambda r: r['mesures_n']['part_calculee'] == r['mesures_n']['part_4gal_calcul'] == 1 and r['mesures_n']['duree_calcul_h'] == 24)
    # Le fichier de mesures couvre la journée, pas les produits : la durée est celle du calcul.
    for nom, g, h, raisons in (('horloges arrêtées à 3 h', 'clk', 3, ['incomplete_solution', 'too_short']),
                               ('orbites arrêtées à 6 h', 'sp3', 6, ['incomplete_solution', 'too_short']),
                               ('horloges arrêtées à 13 h', 'clk', 13, ['incomplete_solution', 'short_session'])):
        cas(nom, s, 'refused', raisons, verifier=lambda r, h=h: r['mesures_n']['duree_h'] == 24 and abs(r['mesures_n']['duree_calcul_h'] - h) < 0.2,
            **{g: couper(s[g], g, h)})
    # Horloge du récepteur en avance de 2 ms à partir de 4 h : les mesures servent toutes.
    cas('heures en avance de 2 ms', s, 'ok', [], 5, lambda r: r['solutions'] == 2880, obs=decaler(s['obs'], 4, 0.002))
    # Deux Galileo seulement dans les orbites, puis dans la table d'antennes : « GPS + Galileo » est presque GPS seul.
    def peu_employe(r):
        return r['mesures_n']['part_4gal'] == 1 and r['mesures_n']['part_4gal_calcul'] < 0.1
    deux = re.sub(r'(?m)^PE(?!01|09)\d\d.*\n', '', s['sp3'])
    cas('orbites de deux Galileo', s, 'confirm', ['no_second_opinion'], 5, peu_employe, sp3=deux)
    b.atx.write_text(table(sauf=[f'E{k:02d}' for k in range(1, 37) if k not in (1, 9)]))
    cas('antennes de deux Galileo', s, 'confirm', ['satellites_excluded', 'no_second_opinion'], 5,
        lambda r: peu_employe(r) and r['mesures_n']['satellites_ecartes'] > 3)
    b.atx.write_text(table())
    # Horloges GPS arrêtées à 1 h : le calcul GPS seul ne couvre qu'une heure, il ne confirme rien.
    sans_gps = ''.join(x for x in s['clk'].splitlines(True) if not x.startswith('AS G') or dans(x.split()[2:8], 1, 'clk'))
    cas('horloges GPS arrêtées à 1 h', s, 'confirm', ['no_second_opinion'], 5,
        lambda r: r['mesures_n']['part_4gal_calcul'] < 0.1, clk=sans_gps)
    # Horloge du récepteur décalée de 0,7 s après 4 h : les pas perdus sont dits.
    cas('heures décalées de 0,7 s', s, 'refused', ['too_short'], verifier=lambda r: 'epochs_off_time' in [x['code'] for x in r['warnings_text']]
        and any('2400 ' in w for w in r['warnings']), obs=decaler(s['obs'], 4, 0.7))
    # Base montée de 5 cm à 20 h : les moitiés s'accordent, les dernières heures non.
    m = b.simuler(deplacement=(20, 0, 0, 0.05), bruit=(1.0, 0.005))
    cas('base montée de 5 cm à 20 h', m, 'confirm', ['end_differs'], verifier=lambda r: r['mesures_n']['fin_haut_m'] > 0.04)
    print(f'essai_leve_journee : {n} contrôles, {echecs} échec(s)')
    return echecs


def tableau(b, f):
    """Dernières heures contre position retenue : bonnes journées, puis base déplacée. Bruit d'origine du simulateur, et bruit
    fort (code 1 m, phase 5 mm)."""
    fort = (1.0, 0.005)
    cas = [(f'bonne journée {g}{", bruit fort" if br else ""}{", GPS seul" if gps else ""}', g, None, br, gps)
           for br, gps, graines in (((), False, range(1, 7)), (fort, False, range(1, 7)), (fort, True, range(1, 4))) for g in graines]
    cas += [(f'{round(100 * d)} cm vers {"le haut" if haut else "l est"} à {h} h, bruit fort', 5, (h, 0 if haut else d, 0, d if haut else 0), fort, False)
            for d in (0.05, 0.10) for haut in (True, False) for h in (16, 18, 20, 22, 23)]
    print('journée | fin, plan (mm) | fin, hauteur (mm) | moitiés, plan et hauteur (mm) | verdict', file=f)
    for nom, graine, dep, bruit, gps in cas:
        s = b.simuler(graine, dep, bruit)
        avis, r = b.leve(s, **({'obs': gps_seul(s['obs'])} if gps else {}))
        m = {k: '-' if v is None else f'{1000 * v:.1f}' for k, v in r['mesures_n'].items() if k[-2:] == '_m' and not isinstance(v, str)}
        print(nom, m['fin_plan_m'], m['fin_haut_m'], f"{m['moities_plan_m']} et {m['moities_haut_m']}",
              f"{avis['verdict']} {' '.join(avis['reasons'])}", sep=' | ', file=f, flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for o in ('--ciel', '--seul'):
        ap.add_argument(o, required=True, type=lambda p: pathlib.Path(p).resolve())
    ap.add_argument('--tableau', type=argparse.FileType('w'))
    a = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='leve-journee-') as t:
        b = Banc(a.ciel, a.seul, t)
        if a.tableau:
            return tableau(b, a.tableau)
        return 1 if essai(b) else 0


if __name__ == '__main__':
    sys.exit(main())
