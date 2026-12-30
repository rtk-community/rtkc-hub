#!/usr/bin/env python3
"""Calculs GNSS du hub C comparés à l'oracle Rust (oracle-gnss), au bit près.

Les mêmes commandes partent vers l'oracle (le vrai code du hub Rust : archive::hours,
archive::read_hour, archive::build, ppk::decode_bounded, ppk::decode, ppk::run, ppk::csv ;
gnss_engine::crinex::compress, gnss_engine::rinexqc::check_obs ; accept_gga et gz recopiés à
l'identique) et vers `mh-gnss oracle` (le C) ; réponses et fichiers produits sont comparés octet
pour octet. Seule exception, documentée : la date de création des RINEX (ligne « PGM / RUN BY /
DATE », horloge du système dans le Rust comme dans le C), masquée dans les fichiers.

Écart voulu, contrôlé : un journal de rover de 30 jours. Le Rust le place dans la semaine la plus proche
d'aujourd'hui et n'y trouve pas d'archive ; le C lit la semaine dans ses éphémérides et rend, octet pour
octet, ce que le Rust rend pour ce même journal le jour même (premier cas ppk).
Écart voulu contrôlé (ppk, base GZ) : la coordonnée donnée à cette base est fausse de 136 km. Le Rust rend des
positions fausses de plus de 100 km ; le C doit les retirer toutes et le dire (`withdrawn`).
Écart voulu contrôlé (ppk, rover en mouvement calculé comme immobile, q = 0) : positions et état identiques, mais
le C élargit les sigma que les distances mesurées ne confirment pas et le dit (`downgraded`).

Moteur côté hub (api/engine.rs, api/survey.rs) : noms d'antennes des fichiers ANTEX (ppp::load_antex,
fichier principal et autres « *.atx » du dossier, octets non UTF-8), lignes STR et flux classés d'une
sourcetable (ntrip::parse_str_line, engine::str_category), repère d'une base (ppp::frame_of),
comptes réservés (ssr::is_reserved_account) : cas tirés au hasard (graine), comparés aux mêmes
fonctions du C (engine.h).

Les données (archive RTCM 3 de bases, journaux de rovers) sont simulées par `mh-gnss archive` et
`mh-gnss rover` (port C de gnss-engine : SimWorld, MSM7, éphémérides), puis lues par les deux.

    python3 -I tools/compare_gnss.py --oracle …/hub-gnss-oracle --c build/mh-gnss [--dossier D]
"""
import argparse
import datetime
import gzip
import json
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

T0 = 1793433600  # 2026-10-31T08:00:00Z


def hx(s):
    return s.encode().hex() if s else '-'


class Prog:
    def __init__(self, argv):
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding='utf-8',
                                  env=dict(os.environ, ASAN_OPTIONS='detect_leaks=1'))

    def ask(self, line):
        self.p.stdin.write(line + '\n')
        self.p.stdin.flush()
        r = self.p.stdout.readline()
        if not r:
            sys.exit(f'programme arrêté sur : {line[:200]}')
        return r.rstrip('\n')

    def close(self):
        self.p.stdin.close()
        return self.p.wait(timeout=60)


def grille(ligne, rust, c):
    """Jeux de 2026 à UTC + 18 s, avec pas demi-entiers exacts en millisecondes."""
    mots = ligne.split()
    pas = int(1000 * float(mots[5]))
    a, b = [int(x) - 315964800000 + 18000 for x in mots[3:5]]
    semaine = 604800000
    sa, x = divmod(a, semaine)
    sb, y = divmod(b, semaine)
    attendu = max(0, (sb - sa) * (-(-semaine // pas)) + y // pas - (-(-x // pas)) + 1)
    avant, apres = rust.split(), c.split()
    if len(avant) < 5 or len(apres) < 5 or avant[2] != str((b - a) // pas + 1) or apres[2] != str(attendu):
        return False
    avant[2] = apres[2]
    return ' '.join(avant) == c


def pas_observe(ligne, rust, c):
    """Le reste des observations, y compris chaque indicateur de phase, reste comparé."""
    pas = float(ligne.split()[5])
    dates = []
    for l in rust.splitlines():
        if l.startswith('> '):
            v = l.split()
            date = datetime.datetime(*map(int, v[1:6])) + datetime.timedelta(seconds=float(v[6]))
            dates.append(date)
    intervalles = [round((b - a).total_seconds() / pas) * pas for a, b in zip(dates, dates[1:])]
    observe = min((dt for dt in intervalles if dt > 0), default=pas)
    avant = [l for l in rust.splitlines() if l[60:].strip() == 'INTERVAL']
    if len(avant) != 1 or avant[0][:10] != f'{pas:10.3f}':
        return False
    return rust.replace(avant[0], f'{observe:10.3f}' + avant[0][10:], 1) == c


def pgm_masque(t):
    """Date de création (colonnes 41 à 60 de la ligne PGM / RUN BY / DATE) masquée."""
    return re.sub(r'^(.{40}).{20}(PGM / RUN BY / DATE *)$', r'\1<date de création>  \2', t, flags=re.M)


def gz_fixe(data):
    """Membre gzip aux octets fixés, quelle que soit la version de Python : en-tête écrit ici
    (mtime 0, XFL 2, OS 255), flux deflate brut de zlib au niveau 9, CRC-32 et taille.

    gzip.compress(mtime=0) n'écrit pas le même octet OS selon Python (3 jusqu'à 3.12, 255 depuis
    3.13) : les fichiers abîmés tirés de ce membre changeaient d'empreinte, et l'oracle figé
    (tools/oracle_fige.py) ne retrouvait plus ses enregistrements. Ces octets sont ceux de
    gzip.compress(data, mtime=0) de Python 3.13, avec lequel le jeu figé a été enregistré.
    """
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    return (b'\x1f\x8b\x08\x00' + struct.pack('<L', 0) + b'\x02\xff' + z.compress(data) + z.flush()
            + struct.pack('<LL', zlib.crc32(data), len(data) & 0xFFFFFFFF))


def donnees(mh, d):
    """Archive simulée : bases à 1 s, à 30 s, compressée, abîmée ; journaux de rovers."""
    a = d / 'archive'
    run = lambda *x: subprocess.run([mh] + [str(v) for v in x] + [str(T0 - 3600)], check=True, timeout=600)
    # CT01 : 1 Hz, 08:30 → 11:00, heures finies avant 10:00 compressées
    run('archive', a, 'CT01', T0 + 1800, 9000, 1, 7, 1, 45.0, 3.0, 300.0, T0 + 7200)
    # B30 : 30 s, 6 h, sans compression
    run('archive', a, 'B30', T0, 21600, 30, 11, 3, 44.5, 2.5, 150.0, 0)
    # GZ : tout compressé
    run('archive', a, 'GZ', T0, 7200, 5, 7, 2, 46.0, 4.0, 900.0, T0 + 99999)
    # NEAR : même ciel que CT01, 12 km plus au nord (lignes de base PPK)
    run('archive', a, 'NORD', T0 + 1800, 5400, 1, 7, 5, 45.11, 3.0, 310.0, 0)
    # Fichiers abîmés
    j = a / 'BAD' / '20261031'
    j.mkdir(parents=True)
    brut = (a / 'B30' / '20261031' / '08.rtcm3').read_bytes()
    g = gz_fixe(brut)
    (j / '08.rtcm3.gz').write_bytes(g[: len(g) // 2])                       # tronqué
    (j / '09.rtcm3.gz').write_bytes(b'\x1f\x8c' + g[2:])                    # magie fausse
    crc = bytearray(g)
    crc[-6] ^= 0xFF
    (j / '10.rtcm3.gz').write_bytes(bytes(crc))                             # CRC faux
    (j / '11.rtcm3.gz').write_bytes(b'')                                     # vide
    (j / '12.rtcm3.gz').write_bytes(g[:5])                                   # en-tête tronqué
    taille = bytearray(g)
    taille[-1] ^= 0x01
    (j / '13.rtcm3.gz').write_bytes(bytes(taille))                          # ISIZE faux
    corps = bytearray(g)
    corps[20] ^= 0xFF
    corps[21] ^= 0xFF
    (j / '14.rtcm3.gz').write_bytes(bytes(corps))                           # données abîmées
    import io
    b = io.BytesIO()
    with gzip.GzipFile(filename='heure.rtcm3', mode='wb', fileobj=b, mtime=12345) as z:
        z.write(brut[:5000])
    (j / '15.rtcm3.gz').write_bytes(b.getvalue() + gz_fixe(b'second'))  # FNAME, 2 membres
    (j / '16.rtcm3').write_bytes(b'\xd3\x00\x13' + bytes(300))               # parasites
    (j / '17.rtcm3.gz').write_bytes(g + b'reste')                            # données après le membre
    (j / '18.rtcm3.gz').write_bytes(b'\x1f\x8b\x09' + g[3:])                # méthode inconnue
    # Rovers
    r = d / 'rovers'
    r.mkdir()
    run('rover', r / 'cercle.rtcm3', T0 + 3600, 300, 1, 7, 9, 45.11, 3.0, 312.0, 20.0, 10)
    run('rover', r / 'fixe.rtcm3', T0 + 3600 + 600, 600, 1, 7, 4, 45.0005, 3.0, 302.0, 0, 0)
    run('rover', r / 'lent.rtcm3', T0 + 3600, 1200, 30, 11, 8, 44.55, 2.55, 160.0, 0, 0)
    run('rover', r / 'hors.rtcm3', T0 + 20 * 3600, 60, 1, 7, 9, 45.0, 3.0, 300.0, 0, 0)
    (r / 'vide.rtcm3').write_bytes(b'pas du RTCM' * 10)
    return a, r


def cas_rinex(a, d, rnd):
    out = []
    sys_ = ['GPS,GAL,GLO,BDS', 'GPS', 'GPS,GAL', 'GLO', 'BDS,QZS', 'GAL,GPS,GAL', 'QZS', 'GLO,BDS']
    ant = ['', 'TRM57971.00     NONE', 'LEIAR25.R3      LEIT   ', 'ANTÉ   ', '   ']
    rec = ['RTCM', 'SEPT POLARX5', 'u-blox ZED-F9P', '']
    k = 0
    for mp, deb, fin in [('CT01', T0 + 1800, T0 + 1800 + 9000), ('B30', T0, T0 + 21600), ('GZ', T0, T0 + 7200),
                         ('BAD', T0, T0 + 12 * 3600), ('NORD', T0, T0 + 3 * 3600), ('ABSENT', T0, T0 + 3600)]:
        for _ in range(12 if mp not in ('ABSENT',) else 2):
            f = deb + rnd.randint(-1200, (fin - deb))
            dur = rnd.choice([1, 30, 299, 600, 1800, 3600, 5400, 7200])
            ivl = rnd.choice([1, 1, 5, 7.5, 30, 60, 2.5, 1.5])
            fms = f * 1000 + rnd.choice([0, 0, 1, 500, 999])
            tms = fms + dur * 1000 + rnd.choice([0, 0, 250])
            xyz = rnd.choice(['-', '4198944.6,253863.2,4776582.1', '0,0,0'])
            k += 1
            out.append(f'rinex {a} {mp} {fms} {tms} {ivl} {hx(rnd.choice(sys_))} {xyz} '
                       f'{hx(rnd.choice(ant))} {hx(rnd.choice(rec))} {d}/sortie{k}')
    return out


def cas_lire(a):
    out = []
    for p in sorted((a / 'BAD').rglob('*')) + sorted((a / 'GZ').rglob('*'))[:2] + sorted((a / 'B30').rglob('*'))[:2]:
        if p.is_file():
            out.append(f'lire {p}')
            if p.name.endswith('.gz'):
                out.append(f'lire {str(p)[:-3]}')  # chemin trouvé avant la compression
    out.append(f'lire {a}/absent/00.rtcm3')
    return out


def gga_aleatoire(rnd):
    b = (f"G{rnd.choice('PNLA')}GGA,{rnd.randint(0, 23):02d}{rnd.randint(0, 59):02d}{rnd.uniform(0, 59.99):05.2f},"
         f"{rnd.randint(0, 89):02d}{rnd.uniform(0, 59.9999):07.4f},{rnd.choice('NS')},"
         f"{rnd.randint(0, 179):03d}{rnd.uniform(0, 59.9999):07.4f},{rnd.choice('EW')},"
         f"{rnd.choice([0, 1, 2, 4, 5, 6, 9])},{rnd.randint(0, 40):02d},{rnd.uniform(0.5, 9):.1f},"
         f"{rnd.uniform(-100, 4000):.3f},M,{rnd.uniform(-50, 60):.1f},M,"
         f"{rnd.choice(['', '1.0', '12'])},{rnd.choice(['', '0000', '0123'])}")
    c = 0
    for ch in b:
        c ^= ord(ch)
    return '$' + b, c


def cas_gga(rnd, n):
    out = []
    blancs = [' ', '\t', '\r\n', '　', ' ', ' ', '﻿', '\u0085', '']
    for i in range(n):
        corps, c = gga_aleatoire(rnd)
        s = f'{corps}*{c:02X}'
        m = i % 12
        if m == 1:
            s = f'{corps}*{c:02x}'
        elif m == 2:
            s = f'{corps}*{(c + 1) % 256:02X}'
        elif m == 3:
            s = corps
        elif m == 4:
            s = rnd.choice(blancs) + s + rnd.choice(blancs)
        elif m == 5:
            s = s.replace('GGA', 'RMC')
        elif m == 6:
            s = s[: rnd.randint(0, len(s))]
        elif m == 7:
            s = s + 'X' * rnd.randint(0, 60)
        elif m == 8:
            s = s.replace(',', ',,', 1)
        elif m == 9:
            s = 'A' + s
        elif m == 10:
            s = s.replace('$', '$' + 'é', 1)
        out.append('gga ' + (s.encode().hex() or '-'))
    out += ['gga -', 'gga ' + '$*'.encode().hex(), 'gga ' + ('$' + 'A' * 119 + '*').encode().hex()]
    return out


def cas_fichiers(d, da):
    """gz, Hatanaka et conformité sur les RINEX produits par l'oracle (cas rinex) et des textes
    choisis (vide, une ligne, longues répétitions, octets de toutes valeurs ASCII)."""
    out = []
    t = d / 'textes'
    t.mkdir(exist_ok=True)
    rnd = random.Random(7)
    exemples = {'vide': '', 'un': 'a', 'repete': 'ABC' * 50000, 'aleatoire': ''.join(chr(rnd.randint(32, 126)) for _ in range(70000)),
                'mixte': ''.join(rnd.choice(['RINEX ', 'G01 ', '  1234.567', '\n', 'é']) for _ in range(40000)),
                'long': ''.join(chr(rnd.randint(32, 40)) for _ in range(300000))}
    for nom, v in exemples.items():
        (t / nom).write_text(v, encoding='utf-8')
        out.append(f'gz {t / nom} {{sortie}}/gz-{nom}')
    return out


def cas_produits(da):
    """Après les cas rinex : gz, crx et qc de chaque RINEX produit par l'oracle."""
    out = []
    for f in sorted(da.glob('sortie*.obs')) + sorted(da.glob('sortie*.nav'))[:10]:
        out.append(f'gz {f} {{sortie}}/gz-{f.name}')
        if f.suffix == '.obs':
            out.append(f'crx {f} {hx("rtkc-hub 0.1.0")} {hx("20-Nov-26 23:59")} {{sortie}}/crx-{f.name}')
            out.append(f'qc {f}')
    return out


def ecef(lat, lon, h):
    import math
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo), (n * (1 - e2) + h) * math.sin(la))


def cas_ppk(a, r):
    out = []
    ct, nord, b30 = ecef(45.0, 3.0, 300.0), ecef(45.11, 3.0, 310.0), ecef(44.5, 2.5, 150.0)
    now = T0 + 5000
    k = 0
    for mp, pos, rover, q, rec, maint in [
            ('CT01', ct, 'cercle', 1500, '', now), ('CT01', ct, 'cercle', 0, '', now),
            ('CT01', ct, 'cercle', 100000, 'TRIMBLE NETR9', now), ('NORD', nord, 'cercle', 1500, 'SEPT POLARX5', now),
            ('NORD', nord, 'cercle', 50, '', now), ('CT01', ct, 'fixe', 0, '', now),
            ('CT01', ct, 'fixe', 1500, 'LEICA GR50', now), ('B30', b30, 'lent', 1500, '', now),
            ('B30', b30, 'lent', 0, '', now), ('CT01', ct, 'hors', 1500, '', now), ('CT01', ct, 'vide', 1500, '', now),
            ('ABSENT', ct, 'cercle', 1500, '', now), ('GZ', ct, 'cercle', 1500, '', now),
            ('CT01', ct, 'cercle', 1500, '', now + 30 * 86400), ('BAD', ct, 'cercle', 1500, '', now),
            ('CT01', (ct[0] + 0.5, ct[1] - 0.25, ct[2] + 1.0), 'fixe', 0.001, '', now)]:
        k += 1
        out.append(f'ppk {a} {mp} {r}/{rover}.rtcm3 {pos[0]!r} {pos[1]!r} {pos[2]!r} {q} {hx(rec)} {maint} '
                   f'{{sortie}}/ppk{k}')
    return out


def base_fausse(rust, c, positions):
    """Coordonnée de la base fausse : le Rust rend des positions, le C les retire toutes et le dit."""
    if not rust.startswith('ok ') or not c.startswith('ok '):
        return False
    (_, de, a, br), (_, de2, a2, bc) = rust.split(' ', 3), c.split(' ', 3)
    br, bc = json.loads(br), json.loads(bc)
    return ((de, a) == (de2, a2) and br['solved'] > 0 and bc['solved'] == 0 and bc['withdrawn'] == br['solved']
            and bc['paired'] == br['paired'] and 'coordonnée de la base' in (bc['last_error'] or '')
            and positions.count('\n') == 1)


def mobile_immobile(ligne):
    """Cas ppk du rover en mouvement (cercle), calculé comme immobile (q = 0)."""
    m = ligne.split()
    return m[3].endswith('/cercle.rtcm3') and m[7] == '0'


def precision_reduite(rust, c, csv_rust, csv_c):
    """Rover mobile calculé comme immobile : même bilan et mêmes positions, sigma jamais plus petits, le C le dit."""
    if not rust.startswith('ok ') or not c.startswith('ok '):
        return False
    (_, de, a, br), (_, de2, a2, bc) = rust.split(' ', 3), c.split(' ', 3)
    br, bc = json.loads(br), json.loads(bc)
    n = bc.pop('downgraded', 0)
    lr, lc = ([x.split(',') for x in t.splitlines()] for t in (csv_rust, csv_c))
    elargies = 0
    for x, y in zip(lr[1:], lc[1:]):
        sr, sc = [float(v) for v in x[9:12]], [float(v) for v in y[9:12]]
        if x[:9] != y[:9] or x[12:] != y[12:] or any(q < p for p, q in zip(sr, sc)):
            return False
        elargies += sr != sc
    return (de, a) == (de2, a2) and br == bc and lr[0] == lc[0] and len(lr) == len(lc) and 0 < n == elargies


STR_BASE = [
    'STR;SSRA00CNE0;CNES;RTCM 3 SSR;1057(5),1058(5),1059(5);0;GPS;IGS;FRA;43.56;1.48;0;1;gen;none;B;N;3000;',
    'STR;BCEP00BKG0;BKG;RTCM 3.3;1019(5),1020(5),1045(5);0;GPS;IGS;DEU;0;0;0;1;gen;none;B;N;3000;',
    'STR;BASE01;Base;RTCM 3.3;1005(10),1077(1),1087(1);2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;',
    'STR;CMR01;Base;CMR+;;2;GPS;NET;FRA;45;3;0;0;gen;none;B;N;3000;',
    'STR;SSRA00RTK0;Combiné;IGS SSR;4076(5);0;GPS;NET;FRA;0;0;0;1;gen;none;B;N;3000;',
]
MORCEAUX = ['STR', 'str', ' ', '\t', ';', ',', '(', ')', '+', '-', '1057', '1019', '1020', '1041', '1046', '1001',
            '1012', '1071', '1137', '1138', '1240', '1270', '4076', '99999', '65535', '0', 'RTCM 3', 'RTCM3', 'rtcm 3',
            'R T C M 3', 'SSR', 'ssr', 'CMR', 'é', 'Ω', '\u3000', '\u00a0', 'X', 'GPS', 'FRA', '\r']


def str_aleatoire(rnd):
    if rnd.random() < 0.4:
        l = rnd.choice(STR_BASE)
        f = l.split(';')
        k = rnd.randrange(len(f))
        f[k] = ''.join(rnd.choice(MORCEAUX) for _ in range(rnd.randint(0, 6)))
        if rnd.random() < 0.2:
            f = f[:rnd.randint(1, len(f))]
        return ';'.join(f)
    champs = ['STR'] + [''.join(rnd.choice(MORCEAUX) for _ in range(rnd.randint(0, 4))) for _ in range(rnd.randint(8, 20))]
    if rnd.random() < 0.5:
        champs[4] = ','.join(rnd.choice(['1057(5)', ' 1019 ', '+1045', '-3', '4076', '1074(1)', '', '1004', '99999', '1230', ' 1265 (1)'])
                             for _ in range(rnd.randint(0, 6)))
    if rnd.random() < 0.5:
        champs[3] = rnd.choice(['RTCM 3', 'RTCM 3.3', 'RTCM3', 'rtcm 3 ssr', 'IGS SSR', 'CMR+', 'R T C M 3', 'RTCM 2', ''])
    return rnd.choice(['', ' ', '\t', '\u3000']) + ';'.join(champs) + rnd.choice(['', ' ', '\r', '\t'])


ANTEX_TETE = '     1.4            M                                       ANTEX VERSION / SYST\n' \
             '                                                            END OF HEADER\n'


def antenne(nom, serie=''):
    return ('                                                            START OF ANTENNA\n'
            f'{nom:<20}{serie:<20}                    TYPE / SERIAL NO\n'
            '   G01                                                      START OF FREQUENCY\n'
            '      1.29      -0.47     66.19                             NORTH / EAST / UP\n'
            '   G01                                                      END OF FREQUENCY\n'
            '                                                            END OF ANTENNA\n')


NOMS_ANT = ['TRM59800.00     SCIS', 'LEIAR20         LEIM', 'TRM57971.00     NONE', 'AS-ANT3BCAL01   NONE',
            'JAVRINGANT_DM   NONE', 'TRM59800.00', '  ESPACES  ', 'é accent        NONE', 'SEPCHOKE_B3E6   SPKE',
            'trm59800.00     scis', 'TRM59800.00\tSCIS', 'BLOCK IIF']


def cas_moteur(d, rnd, n):
    out = []
    for _ in range(n):
        out.append('str ' + hx(str_aleatoire(rnd)))
    for _ in range(max(1, n // 10)):
        corps = '\r\n'.join(str_aleatoire(rnd) for _ in range(rnd.randint(0, 40)))
        if rnd.random() < 0.5:
            corps += '\r\nENDSOURCETABLE\r\n'
        out.append('streams ' + hx(corps))
    noms = ['ETRF2000', 'etrf 2000', 'ETRS89', 'RGF93', 'rgf93 v2b', 'RGF93-V2', 'ITRF2020', 'itrf', 'IGS20', 'WGS-84',
            'WGS84 ', 'GRS80', '', 'é', 'ITRF2014', 'R.G.F.9.3', 'I' * 70 + 'ITRF']
    for _ in range(max(1, n // 20)):
        r = rnd.choice(noms + ['~'])
        b = rnd.choice(noms + ['~'])
        out.append(f'frame {r if r == "~" else hx(r)} {b if b == "~" else hx(b)}')
    comptes = ['club', 'Club', ' basegnss ', '', 'x', 'vide', 'é', 'CLUB@x']
    hotes = ['euref-ip.net', 'caster.EUREF-IP.net', 'products.igs-ip.net', '', ' ', 'xeuref-ip.net', '.', 'a.b']
    listes = ['basegnss, club@euref-ip.net', 'CLUB@Euref-IP.net\u3000vide@', ',,, ,', 'x@', '@', 'club@', 'é@é', '~',
              'basegnss\tclub@products.igs-ip.net\u00a0x']
    for _ in range(max(1, n // 10)):
        l = rnd.choice(listes)
        out.append(f'reserved {hx(rnd.choice(comptes))} {hx(rnd.choice(hotes))} {l if l == "~" else hx(l)}')
    # ANTEX : dossiers tirés au hasard (fichier principal, autres *.atx, fichiers abîmés)
    for k in range(max(1, n // 200)):
        dd = d / f'antex{k}'
        dd.mkdir()
        nf = rnd.randint(0, 4)
        for j in range(nf):
            nom = rnd.choice(['igs20.atx', f'x{j}.atx', f'Y{j}.ATX', f'.{j}atx', f'z{j}.txt', f'w{j}.atx', '.atx'])
            contenu = ANTEX_TETE + ''.join(antenne(rnd.choice(NOMS_ANT), rnd.choice(['', '12345', 'NONE']))
                                           for _ in range(rnd.randint(0, 6)))
            octets = contenu.encode()
            if rnd.random() < 0.2:
                i = rnd.randrange(len(octets))
                octets = octets[:i] + bytes([rnd.choice([0xe9, 0xff, 0xc3, 0x80])]) + octets[i:]
            if rnd.random() < 0.1:
                octets = octets[:rnd.randrange(len(octets) + 1)]
            (dd / nom).write_bytes(octets)
        if rnd.random() < 0.2:
            (dd / 'rep.atx').mkdir(exist_ok=True)
        principal = rnd.choice(['igs20.atx', 'absent.atx', 'x0.atx', 'rep.atx'])
        out.append('antex ' + hx(rnd.choice(['', ' ', '\t']) + str(dd / principal) + rnd.choice(['', ' '])))
    out.append('antex ' + hx(''))
    out.append('antex ' + hx('   '))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--dossier')
    ap.add_argument('--gga', type=int, default=20000)
    ap.add_argument('--graine', type=int, default=20261120)
    ap.add_argument('--moteur', type=int, default=20000)
    args = ap.parse_args()
    d = Path(args.dossier or tempfile.mkdtemp(prefix='rovers-gnss-'))
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    rnd = random.Random(args.graine)
    a, r = donnees(str(Path(args.c).resolve()), d)
    da, dc = d / 'rust', d / 'c'
    da.mkdir()
    dc.mkdir()
    familles = {'rinex': cas_rinex(a, '{sortie}', rnd), 'lire': cas_lire(a), 'gga': cas_gga(rnd, args.gga),
                'ppk': cas_ppk(a, r), 'moteur': cas_moteur(d, rnd, args.moteur)}
    familles['textes'] = cas_fichiers(d, da)
    o, c = Prog([args.oracle]), Prog([str(Path(args.c).resolve()), 'oracle'])
    total = ecarts = grilles = intervalles = dates = dementies = reduites = 0
    jour_meme = None
    for fam in list(familles) + ['produits']:
        cas = familles[fam] if fam != 'produits' else cas_produits(da)
        n_ok = 0
        for ligne in cas:
            ra = o.ask(ligne.replace('{sortie}', str(da)))
            rc = c.ask(ligne.replace('{sortie}', str(dc)))
            total += 1
            e = []
            if ra == 'skip':
                e.append('oracle : skip')
            if fam == 'rinex' and ra != rc and ra.startswith('ok ') and grille(ligne, ra, rc):
                grilles += 1
            elif fam == 'ppk' and int(ligne.split()[9]) > T0 + 5000:
                dates += 1
                if ra != 'err aucune donnée archivée de la base pour la période du journal' or rc != jour_meme[0] or \
                        (dc / f"ppk{ligne.split('/ppk')[-1]}.csv").read_bytes() != jour_meme[1]:
                    e.append(f'date du journal : Rust {ra[:300]!r}, C {rc[:300]!r}')
            elif fam == 'ppk' and ligne.split()[2] == 'GZ':
                dementies += 1
                if not base_fausse(ra, rc, (dc / f"ppk{ligne.split('/ppk')[-1]}.csv").read_text(encoding='utf-8')):
                    e.append(f'positions démenties : Rust {ra[:300]!r}, C {rc[:300]!r}')
            elif fam == 'ppk' and mobile_immobile(ligne):
                reduites += 1
                k = ligne.split('/ppk')[-1]
                if not precision_reduite(ra, rc, *((x / f'ppk{k}.csv').read_text(encoding='utf-8') for x in (da, dc))):
                    e.append(f'précision réduite : Rust {ra[:300]!r}, C {rc[:300]!r}')
            elif ra != rc:
                e.append(f'réponse : Rust {ra[:300]!r} ≠ C {rc[:300]!r}')
            if fam == 'rinex' and ra.startswith('ok'):
                k = ligne.split('/sortie')[1]
                for ext in ('obs', 'nav'):
                    fa = (da / f'sortie{k}.{ext}').read_text(encoding='utf-8')
                    fc = (dc / f'sortie{k}.{ext}').read_text(encoding='utf-8')
                    if pgm_masque(fa) != pgm_masque(fc):
                        if ext == 'obs' and pas_observe(ligne, pgm_masque(fa), pgm_masque(fc)):
                            intervalles += 1
                        else:
                            e.append(f'fichier {ext} différent')
            if ligne.startswith(('gz ', 'crx ')) and ra.startswith('ok'):
                k = ligne.split('{sortie}/')[-1]
                if (da / k).read_bytes() != (dc / k).read_bytes():
                    e.append('fichier compressé différent')
            if fam == 'ppk' and ra.startswith('ok') and ligne.split()[2] != 'GZ' and not mobile_immobile(ligne):
                k = ligne.split('/ppk')[-1]
                jour_meme = jour_meme or (ra, (da / f'ppk{k}.csv').read_bytes())
                if (da / f'ppk{k}.csv').read_bytes() != (dc / f'ppk{k}.csv').read_bytes():
                    e.append('positions.csv différent')
            if e:
                ecarts += 1
                print(f'ÉCART {fam} : {ligne[:160]} : {"; ".join(e)}')
            else:
                n_ok += 1
        print(f'{fam} : {n_ok}/{len(cas)} cas identiques')
    o.close()
    if c.close() != 0:
        ecarts += 1
        print('mh-gnss : arrêt anormal')
    print(f'Grilles GPS contrôlées : {grilles}, intervalles observés contrôlés : {intervalles}, '
          f'dates de journal contrôlées : {dates}, positions démenties contrôlées : {dementies}, '
          f'précisions réduites contrôlées : {reduites}')
    print(f'TOTAL : {total} cas, {ecarts} écarts')
    if not args.dossier:
        shutil.rmtree(d)
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
