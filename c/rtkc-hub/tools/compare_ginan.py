#!/usr/bin/env python3
"""Ginan en mode réseau (crates/hub/src/ginan.rs) : le C (src/ginan.c) comparé à l'oracle Rust.

Les mêmes commandes partent vers l'oracle (`hub-gnss-oracle`, le vrai code de `ginan.rs` :
pick_id, sinex_antenna, station, render_stations, render_secret, apriori_epoch, silent,
write_if_changed) et vers `mh-gnss oracle` (le C) ; réponses comparées octet pour octet (réels par
leurs 64 bits ; seule tolérance, celle de `c_port/REGLES.md` § 4 : un NaN calculé vaut un NaN, son
signe n'est pas comparé, il ne se voit ni dans stations.yaml, « NaN », ni dans ginan_state, null), et pour write_if_changed le contenu, les droits et la liste des fichiers du dossier
après chaque écriture.

Cas tirés au hasard (graine) : identifiants et points de montage (codes de 4 et 9 caractères,
blancs Unicode, caractères non ASCII), ensembles d'identifiants pris (jusqu'à l'épuisement),
noms d'antennes, bases (antenne nulle ou réelle, point de référence, hauteur, repère, positions
manquantes, NaN, infinis), fichiers ANTEX (avec ou sans PCO L1 GPS), réglages (orbites, flux
d'éphémérides, identifiants de solution hors bornes), dates (bornes de chrono comprises), instants
du constat « Ginan ne publie pas ».

    python3 -I tools/compare_ginan.py --oracle …/hub-gnss-oracle --c build/mh-gnss [--cas N]
"""
import argparse
import json
import os
import random
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ESPACES = [' ', '\t', '　', ' ', ' ', '\n', '\r', '\x0b', '\x0c', '\u0085', '​']


def hx(s):
    return s.encode().hex() if s else '-'


def bits(x):
    return struct.pack('>d', x).hex()


class Prog:
    def __init__(self, argv):
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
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


def texte(rnd, n=12):
    alph = 'abcXYZ019 -_./é"\\\t　ß日'
    return ''.join(rnd.choice(alph) for _ in range(rnd.randint(0, n)))


def blancs(rnd, s):
    if rnd.random() < 0.3:
        s = rnd.choice(ESPACES) + s
    if rnd.random() < 0.3:
        s = s + rnd.choice(ESPACES)
    return s


def alnum(rnd, n):
    return ''.join(rnd.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789') for _ in range(n))


def identifiant(rnd):
    k = rnd.random()
    if k < 0.2:
        s = alnum(rnd, 4)
    elif k < 0.35:
        s = alnum(rnd, 4) + ''.join(rnd.choice('0123456789') for _ in range(2)) + \
            ''.join(rnd.choice('FRAfraXYZ') for _ in range(3))
    elif k < 0.45:
        # presque un code : un caractère de travers
        s = alnum(rnd, 4) + rnd.choice(['0A', 'A0', '1-']) + rnd.choice(['FRA', 'FR1', 'F_A'])
    elif k < 0.55:
        s = rnd.choice(['', 'é', 'Ma base', 'lyon', 'LYON00FRA', 'monde simule', 'ab', 'éàçü', 'ab-c', 'a b c d'])
    else:
        s = texte(rnd, 14)
    return blancs(rnd, s)


def montage(rnd):
    return rnd.choice(['SIM0', 'BASE-34', 'ab', '', 'é-1', 'MP-1', 'X', alnum(rnd, rnd.randint(0, 10)),
                       texte(rnd, 10), 'BAS', 'B-A-S-E', 'base_99'])


def cas_pick(rnd, n):
    out = []
    for _ in range(n):
        ident, mp = identifiant(rnd), montage(rnd)
        taken = []
        k = rnd.random()
        if k < 0.3:
            taken = []
        elif k < 0.8:
            # identifiants proches de la graine : il faut la changer une ou deux fois
            base = (''.join(c for c in (ident.strip() + mp) if c.isascii() and c.isalnum()).upper() + '0000')[:4]
            alph = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ'
            taken = [base] + [base[:3] + c for c in alph if rnd.random() < 0.9]
            if rnd.random() < 0.5:
                taken += [base[:2] + a + b for a in alph for b in alph if rnd.random() < 0.3]
        else:
            taken = [alnum(rnd, 4).upper() for _ in range(rnd.randint(1, 50))]
        out.append('ginan_pick ' + hx(json.dumps({'identifier': ident, 'mountpoint': mp, 'taken': taken})))
    # épuisement : toutes les variantes prises
    alph = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ'
    tous = ['ZZZZ'] + ['ZZZ' + c for c in alph] + ['ZZ' + a + b for a in alph for b in alph]
    out.append('ginan_pick ' + hx(json.dumps({'identifier': '', 'mountpoint': 'ZZZZ', 'taken': tous})))
    out.append('ginan_pick ' + hx(json.dumps({'identifier': '', 'mountpoint': 'ZZZZ', 'taken': tous[:-1]})))
    return out


TYPES = ['TRM59800.00', 'trm59800.00', 'LEIAR20', 'JAVRINGANT_DM', 'HXCGNSS_A', 'ADVNULLANTENNA', 'NONE', 'unknown',
         'A' * 16, 'B' * 17, 'é', 'SEPCHOKE_B3E6', 'AS-ANT3BCAL01', 'Ünï', 'TRM57971.00']
RADOMES = ['NONE', 'SCIS', 'leim', 'SPKE', 'ABCDE', 'é', 'X', '']


def antenne_texte(rnd):
    k = rnd.random()
    if k < 0.1:
        return rnd.choice(['', ' ', '\t', '　', 'A B C', 'UNNOMDANTENNEBIENTROPLONG NONE'])
    t = rnd.choice(TYPES)
    s = t
    if rnd.random() < 0.7:
        s += rnd.choice(ESPACES[:6]) * rnd.randint(1, 3) + rnd.choice(RADOMES)
    if rnd.random() < 0.05:
        s += ' ' + rnd.choice(RADOMES + ['Z'])
    return blancs(rnd, s)


def cas_sinex(rnd, n):
    return ['ginan_sinex ' + hx(antenne_texte(rnd)) for _ in range(n)]


ANTEX_TETE = '     1.4            M                                       ANTEX VERSION / SYST\n' \
             '                                                            END OF HEADER\n'


def antex_bloc(nom, serie, g1, rnd):
    freq = 'G01' if g1 else 'E01'
    n, e, u = (round(rnd.uniform(-5, 5), 2), round(rnd.uniform(-5, 5), 2), round(rnd.uniform(40, 160), 2))
    return ('                                                            START OF ANTENNA\n'
            f'{nom:<20}{serie:<20}                    TYPE / SERIAL NO\n'
            f'   {freq}                                                      START OF FREQUENCY\n'
            f'{n:10.2f}{e:10.2f}{u:10.2f}                              NORTH / EAST / UP\n'
            f'   {freq}                                                      END OF FREQUENCY\n'
            '                                                            END OF ANTENNA\n')


def fichiers_antex(d, rnd):
    """Quelques ANTEX : noms uniques par fichier (pas de choix d'ordre de table de hachage)."""
    noms = ['TRM59800.00     NONE', 'TRM59800.00     SCIS', 'LEIAR20         LEIM', 'HXCGNSS_A       NONE',
            'JAVRINGANT_DM   NONE', 'SEPCHOKE_B3E6   SPKE', 'AAAAAAAAAAAAAAAANONE', 'TRM57971.00     NONE']
    chemins = []
    for k in range(6):
        p = d / f'a{k}.atx'
        txt = ANTEX_TETE
        for nom in noms:
            if rnd.random() < 0.7:
                txt += antex_bloc(nom, rnd.choice(['', '', 'NONE', '12345']), rnd.random() < 0.8, rnd)
        p.write_text(txt)
        chemins.append(str(p))
    (d / 'abime.atx').write_bytes(b'\xff\xfe pas un ANTEX')
    chemins += [str(d / 'abime.atx'), str(d / 'absent.atx')]
    return chemins


def reel(rnd, centre, ecart):
    k = rnd.random()
    if k < 0.03:
        return None
    if k < 0.04:
        return bits(rnd.choice([float('nan'), float('inf'), float('-inf'), -0.0, 0.0]))
    return bits(centre + rnd.uniform(-ecart, ecart))


def opt(rnd, valeurs, p_null=0.2):
    return None if rnd.random() < p_null else rnd.choice(valeurs)


REPERES = ['ETRF2000', 'etrf 2000', 'ITRF2020', 'IGS20', 'RGF93v2b', 'WGS84', 'GRS80', '', 'é', 'ITRF2014']
POINTS = ['arp', ' ARP ', 'apc_l1', 'L1_PC', 'marker', 'MARKER\t', 'x', '', 'apc l1', '　arp']


def base(rnd):
    # position ECEF sur la Terre (rayon ≈ 6 371 km)
    import math
    lat, lon = math.radians(rnd.uniform(-89, 89)), math.radians(rnd.uniform(-180, 180))
    r = 6371000 + rnd.uniform(-500, 3000)
    x, y, z = r * math.cos(lat) * math.cos(lon), r * math.cos(lat) * math.sin(lon), r * math.sin(lat)
    if rnd.random() < 0.02:
        x, y, z = 0.0, 0.0, 0.0
    return {
        'mountpoint': montage(rnd),
        'origin': rnd.choice(['local'] * 12 + ['remote', 'Remote', '', 'vbs']),
        'identifier': identifiant(rnd),
        'ginan_id': opt(rnd, ['SIM1', 'ABCD', 'é"\\x', '', 'A\tB', alnum(rnd, 4)], 0.04),
        'ref_x': reel(rnd, x, 1), 'ref_y': reel(rnd, y, 1), 'ref_z': reel(rnd, z, 1),
        'ref_frame': opt(rnd, REPERES),
        'ref_point': opt(rnd, POINTS, 0.3),
        'announced_antenna': opt(rnd, ['ADVNULLANTENNA', 'TRM59800.00 NONE', ' none ', '', 'UNKNOWN X',
                                       'advnullantenna　SCIS', 'LEIAR20 LEIM'], 0.2),
        'antenna': None if rnd.random() < 0.04 else antenne_texte(rnd) if rnd.random() < 0.4 else
        rnd.choice(['TRM59800.00 NONE', 'TRM59800.00     SCIS', 'LEIAR20 LEIM', ' HXCGNSS_A ', 'JAVRINGANT_DM',
                    'SEPCHOKE_B3E6 SPKE', 'AAAAAAAAAAAAAAAA', 'TRM57971.00', 'trm59800.00 scis']),
        'antenna_serial': opt(rnd, ['', '12345', 'NONE', ' 12345 '], 0.4),
        'arp_height_m': None if rnd.random() < 0.3 else reel(rnd, 1.5, 1.5),
        'receiver_type': opt(rnd, ['SEPT MOSAIC-X5', 'SEPT "X5"', '  ', 'é' * 25, 'R' * 30, 'a\x01b',
                                   '　TRIMBLE ALLOY　', 'Ü' + 'x' * 19 + 'yz'], 0.3),
    }


def instant_unix(rnd):
    k = rnd.random()
    if k < 0.05:
        return rnd.choice([-8334601228800.0, 8210266876799.0, -8334601228799.5, 8210266876799.9, 0.0, -0.0,
                           float('nan'), -1.0, 951782400.0, 4107542399.0])
    if k < 0.15:
        return rnd.uniform(-8334601228800.0, 8210266876799.0)
    return rnd.uniform(631152000.0, 4102444800.0)  # 1990 à 2100


def cas_station(rnd, n, atx):
    out = []
    for _ in range(n):
        j = {'base': base(rnd), 'atx': None if rnd.random() < 0.3 else rnd.choice(atx),
             'now': bits(instant_unix(rnd)), 'ref_frame': opt(rnd, REPERES, 0.5)}
        out.append('ginan_station ' + hx(json.dumps(j)))
    return out


SORTIE_SSR = 'SSRA00RTK0'   # point de montage proposé d'office (celui du relevé au rejeu : compare_gnss_sim.py)


def reglages(rnd):
    return {
        'ginan_enabled': rnd.random() < 0.9,
        'ginan_mountpoint': rnd.choice(['GINAN0', 'GIN"AN', 'g é', '', alnum(rnd, 6)]),
        'ginan_password': opt(rnd, ['pw', '', 'a"b\\c', 'p\x01w', 'é' * 3], 0.2),
        'ginan_orbit_mountpoint': opt(rnd, ['', ' ', ' SSRA00CNE0 ', SORTIE_SSR, '　X　'], 0.5),
        'enabled': rnd.random() < 0.7,
        'output_mountpoint': rnd.choice([SORTIE_SSR, ' SP ', '', 'é']),
        'eph_enabled': rnd.random() < 0.7,
        'eph_mountpoint': rnd.choice(['EPH', '', ' E P H ', 'é"']),
        'provider_id': rnd.choice([7, 0, -1, 65535, 65536, -2147483648, 2147483647, rnd.randint(0, 70000)]),
        'solution_id': rnd.choice([15, 0, -1, 16, 7, -2147483648, 2147483647, rnd.randint(-3, 20)]),
    }


def cas_rendu(rnd, n, atx):
    out = []
    for _ in range(n):
        j = {'settings': reglages(rnd), 'caster': rnd.choice(['caster:2101', 'c"a\\s', '', 'h:1', 'é:2']),
             'bases': [base(rnd) for _ in range(rnd.randint(0, 8))],
             'atx': None if rnd.random() < 0.3 else rnd.choice(atx),
             'now': bits(instant_unix(rnd)), 'ref_frame': opt(rnd, REPERES, 0.5)}
        out.append('ginan_rendu ' + hx(json.dumps(j)))
    return out


def cas_epoch(rnd, n):
    return ['ginan_epoch ' + bits(instant_unix(rnd)) for _ in range(n)]


def instant(rnd, now):
    k = rnd.random()
    if k < 0.2:
        return None
    s = now[0] - rnd.choice([0, 1, 1799, 1800, 1801, 3600, 86400, -5, rnd.randint(-100, 100000)])
    ns = rnd.choice([0, 999999999, rnd.randint(0, 999999999)])
    return [s, ns]


def cas_silent(rnd, n):
    out = []
    for _ in range(n):
        now = [rnd.randint(0, 4102444800), rnd.choice([0, 999999999, rnd.randint(0, 999999999)])]
        j = {'live': rnd.random() < 0.2, 'last_seen': instant(rnd, now), 'first_written': instant(rnd, now),
             'n': rnd.choice([0, 1, 3, 100]), 'now': now}
        out.append('ginan_silent ' + hx(json.dumps(j)))
    return out


def etat(d):
    """Contenu, droits et nature de chaque entrée du dossier (récursif), trié."""
    r = []
    for root, dirs, files in os.walk(d):
        for n in sorted(dirs + files):
            p = Path(root) / n
            st = p.lstat()
            rel = str(p.relative_to(d))
            if stat.S_ISLNK(st.st_mode):
                r.append((rel, 'lien', os.readlink(p)))
            elif stat.S_ISDIR(st.st_mode):
                r.append((rel, 'dossier', oct(st.st_mode & 0o7777)))
            else:
                r.append((rel, oct(st.st_mode & 0o7777), p.read_bytes()))
    return sorted(r)


def preparer(rnd, d, k):
    """Dossier de départ d'un cas d'écriture (fabriqué à l'identique des deux côtés)."""
    rnd2 = random.Random(k)
    d.mkdir()
    nom = rnd2.choice(['stations.yaml', 'secret.yaml', 'x', '.cache', 'é.yaml'])
    choix = rnd2.random()
    contenu = rnd2.choice(['', 'a', 'texte\n', 'é\n' * 3])
    if choix < 0.25:
        pass
    elif choix < 0.55:
        (d / nom).write_text(contenu)
        os.chmod(d / nom, rnd2.choice([0o644, 0o600, 0o640, 0o755]))
    elif choix < 0.6:
        (d / nom).mkdir()
    elif choix < 0.65:
        (d / 'cible').write_text(contenu)
        os.symlink('cible', d / nom)
    elif choix < 0.7:
        os.symlink('absente', d / nom)
    elif choix < 0.75:
        (d / nom).write_bytes(b'\xff' + contenu.encode())
    elif choix < 0.8:
        (d / f'.{nom}.tmp').write_text('reste')
    elif choix < 0.85:
        (d / f'.{nom}.tmp').mkdir()
    else:
        (d / nom).write_text(contenu)
        os.chmod(d / nom, 0o644)
    sous = rnd2.random() < 0.1
    return (f'absent/{nom}' if sous else nom), contenu


def cas_write(rnd, n, da, dc):
    """(ligne Rust, ligne C, dossier Rust, dossier C) ; chaque cas dans un dossier neuf."""
    out = []
    for k in range(n):
        ra, rc = da / f'w{k}', dc / f'w{k}'
        nom, ancien = preparer(rnd, ra, k)
        preparer(rnd, rc, k)
        contenu = rnd.choice([ancien, ancien, 'nouveau\n', '', 'é"\\\n' * 4, ancien + 'x'])
        mode = rnd.choice(['644', '600', '640', '0', '7777', '1600'])
        repete = rnd.random() < 0.3
        out.append((f'ginan_write {hx(str(ra / nom))} {hx(contenu)} {mode}',
                    f'ginan_write {hx(str(rc / nom))} {hx(contenu)} {mode}', ra, rc, repete))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--cas', type=int, default=20000)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--valgrind', action='store_true', help='lance le programme C sous valgrind')
    args = ap.parse_args()
    d = Path(tempfile.mkdtemp(prefix='ginan-'))
    rnd = random.Random(args.graine)
    atx = fichiers_antex(d, rnd)
    da, dc = d / 'rust', d / 'c'
    da.mkdir()
    dc.mkdir()
    n = args.cas
    familles = {
        'pick_id': cas_pick(rnd, n // 4),
        'sinex_antenna': cas_sinex(rnd, n // 4),
        'station': cas_station(rnd, n, atx),
        'rendu': cas_rendu(rnd, n // 10, atx),
        'apriori_epoch': cas_epoch(rnd, n // 4),
        'silent': cas_silent(rnd, n // 4),
    }
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
        if args.valgrind else []
    o, c = Prog([args.oracle]), Prog(vg + [str(Path(args.c).resolve()), 'oracle'])
    total = ecarts = 0
    for fam, cas in familles.items():
        n_ok = 0
        sortes = {}
        for ligne in cas:
            ra, rc = o.ask(ligne), c.ask(ligne)
            total += 1
            sorte = ra.split(' ')[0]
            if fam == 'station' and sorte == 'err':
                sorte += ' « ' + bytes.fromhex(ra.split(' ')[1]).decode().split('«')[0][:48].strip() + ' »'
            sortes[sorte] = sortes.get(sorte, 0) + 1
            if ra == 'skip' or ra != rc:
                ecarts += 1
                print(f'ÉCART {fam} : {ligne[:200]} : Rust {ra[:300]!r} ≠ C {rc[:300]!r}')
            else:
                n_ok += 1
        print(f'{fam} : {n_ok}/{len(cas)} cas identiques ({", ".join(f"{k} {v}" for k, v in sorted(sortes.items()))})')
    n_ok = 0
    ecr = cas_write(rnd, max(1, n // 50), da, dc)
    sortes_w = {}
    for la, lc, ra_d, rc_d, repete in ecr:
        for _ in range(2 if repete else 1):
            ra, rc = o.ask(la), c.ask(lc)
            k = (ra.split(' ')[0] + ('' if ra.startswith('ok') else ' ' + bytes.fromhex(ra.split(' ')[1]).decode())
                 if ra != 'skip' else 'skip')
            sortes_w[k] = sortes_w.get(k, 0) + 1
            total += 1
            e = []
            if ra == 'skip' or ra != rc:
                e.append(f'réponse : Rust {ra!r} ≠ C {rc!r}')
            if etat(ra_d) != etat(rc_d):
                e.append(f'dossier : Rust {etat(ra_d)!r} ≠ C {etat(rc_d)!r}')
            if e:
                ecarts += 1
                print(f'ÉCART write_if_changed : {la[:120]} : {"; ".join(e)}')
            else:
                n_ok += 1
    print(f'write_if_changed : {n_ok} écritures identiques ({", ".join(f"{k} {v}" for k, v in sorted(sortes_w.items()))})')
    o.close()
    if c.close() != 0:
        ecarts += 1
        print('mh-gnss : arrêt anormal')
    print(f'TOTAL : {total} cas, {ecarts} écarts')
    shutil.rmtree(d)
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
