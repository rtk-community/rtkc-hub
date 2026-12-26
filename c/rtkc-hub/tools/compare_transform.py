#!/usr/bin/env python3
"""Relais transformateur du hub C (src/transform.c) comparé à l'oracle Rust (oracle-transform),
octet pour octet.

Les mêmes commandes partent vers l'oracle (le VRAI code du hub Rust : transform::Rules lu par
serde_json::from_value comme le relais relit le jsonb, Rules::validate, Transformer::new,
with_transformation, apply, transformation_frames ; ppp::frame_of ; Framer de gnss-codec ;
GrilleReguliere::charger) et vers `mh-transform-cli` (le C). Réponses comparées à l'octet près :
trames émises après chaque morceau reçu, erreurs, compteurs, écart de la grille du 1023 (bits du
f64), message d'erreur de serde, texte des règles réécrites.

Cas tirés au hasard (graine) :
  - règles : chaque champ, valeurs valables et refusées (types faux, champs inconnus, clés de
    min_interval_s « 01 », « -1 », « 1.5 », « 1 », « », « abc », 70000, tableaux trop courts ou trop
    longs, structure en liste, null…) ;
  - flux : trames de tous types (RTCM courants, SSR 1057–1068 et 1240–1270, IGS 4076, types
    propriétaires 4001–4095, type 0), 1005/1006 réécrits, CRC faux, octets parasites, trames
    coupées entre deux morceaux, morceaux vides ;
  - décimation : instants au milliseconde près autour des intervalles ;
  - messages de transformation : sans grille, grille texte couvrant la base ou non, grille
    illisible, repères ITRF2020/ETRF2000/inconnus, toutes les options d'essai.

    python3 -I tools/compare_transform.py --oracle …/hub-transform-oracle --c build/mh-transform-cli [--n 20000]
"""
import argparse
import json
import random
import subprocess
import sys
import tempfile
from pathlib import Path


def crc24q(b):
    crc = 0
    for x in b:
        crc ^= x << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def frame(payload, corrupt=False):
    n = len(payload)
    h = bytes([0xD3, (n >> 8) & 0x03, n & 0xFF]) + payload
    c = crc24q(h)
    if corrupt:
        c ^= 1 << random.randrange(24)
    return h + bytes([(c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF])


def payload_of(t, n):
    n = max(n, 2)
    b = bytearray(random.getrandbits(8) for _ in range(n))
    b[0] = (t >> 4) & 0xFF
    b[1] = ((t & 0xF) << 4) | (b[1] & 0x0F)
    return bytes(b)


TYPES_COURANTS = [1004, 1012, 1019, 1020, 1033, 1042, 1044, 1045, 1046, 1074, 1077, 1084, 1087, 1094,
                  1097, 1117, 1124, 1127, 1230, 1008, 1013, 1029]
SSR = list(range(1057, 1069)) + list(range(1240, 1271)) + [4076]


def un_type():
    r = random.random()
    if r < 0.3:
        return random.choice([1005, 1006])
    if r < 0.6:
        return random.choice(TYPES_COURANTS)
    if r < 0.8:
        return random.choice(SSR)
    if r < 0.9:
        return random.randrange(4001, 4096)
    return random.choice([0, 1, 1021, 1023, 1026, random.randrange(4096)])


def flux_octets(types_regles):
    """Octets d'un flux : trames (dont les types cités par les règles), CRC faux, parasites."""
    out = bytearray()
    for _ in range(random.randrange(0, 12)):
        if random.random() < 0.1:
            out += bytes(random.getrandbits(8) for _ in range(random.randrange(1, 9)))
            if random.random() < 0.3:
                out += b'\xd3'
        t = random.choice(types_regles) if types_regles and random.random() < 0.4 else un_type()
        if t == 1005:
            n = random.choice([19, 19, 19, 21, 18, 20])
        elif t == 1006:
            n = random.choice([21, 21, 21, 19, 22])
        else:
            n = random.choice([2, 3, 8, 20, 60, 200, random.randrange(2, 1024)])
        out += frame(payload_of(t, n), corrupt=random.random() < 0.05)
    return bytes(out)


def morceaux(types_regles, intervalle_ms):
    """Flux découpé en morceaux reçus à des instants croissants (ms)."""
    t = random.choice([1_794_268_800_000, 1_800_000_000_000, 1_735_689_600_000 - 5000,
                       random.randrange(1_700_000_000_000, 1_900_000_000_000)])
    tout = b''.join(flux_octets(types_regles) for _ in range(random.randrange(1, 6)))
    res = []
    i = 0
    while i < len(tout) or (not res and random.random() < 0.5):
        k = random.randrange(0, 300) if random.random() < 0.8 else random.randrange(0, 3)
        res.append((t, tout[i:i + k]))
        i += k
        # pas : souvent juste autour des intervalles de décimation
        iv = random.choice(intervalle_ms) if intervalle_ms else 1000
        t += random.choice([0, 1, 999, 1000, 1001, iv - 1, iv, iv + 1, random.randrange(0, 60000)])
        if len(res) > 40:
            break
    return res


def ecef_france():
    import math
    lat = math.radians(random.uniform(41.0, 51.5))
    lon = math.radians(random.uniform(-5.5, 9.8))
    h = random.uniform(-50, 3000)
    a, f = 6378137.0, 1 / 298.257222101
    e2 = f * (2 - f)
    n = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
    return ((n + h) * math.cos(lat) * math.cos(lon), (n + h) * math.cos(lat) * math.sin(lon),
            (n * (1 - e2) + h) * math.sin(lat))


def regle_ct():
    c = {}
    if random.random() < 0.5:
        c['interval_s'] = random.choice([5, 30, 600, 4, 601, 0, 7, 'x', 1.5, -1, 4294967296])
    if random.random() < 0.6:
        c['projection'] = random.choice(['lambert93', 'L-93', '2154', 'CC46', 'cc42', 'cc50', '3946', 'cc41',
                                         'cc51', 'utm31', '', 'CC 4 6', 'cc0046', 'cc' + '0' * 70 + '45', 5])
    if random.random() < 0.5:
        c['ngf_heights'] = random.choice([True, False, True, 'oui', None])
    if random.random() < 0.3:
        c['rotation_convention'] = random.choice(['coordinate_frame', 'position_vector', 'autre', None, 3])
    if random.random() < 0.3:
        c['system_id'] = random.choice([0, 1, 7, 255, 256, -1, 2.0])
    if random.random() < 0.3:
        c['grid_extent_deg'] = random.choice([0.02, 0.05, 0.5, 0.01, 0.6, 1, None, 0.123456789])
    if random.random() < 0.3:
        c['height_indicator'] = random.choice([0, 1, 2, 3, None, 256])
    if random.random() < 0.3:
        c['geoid_sign_reversed'] = random.choice([True, False, 0])
    if random.random() < 0.05:
        c['inconnu'] = 1
    return c


def regles():
    """Règles en texte JSON (valables le plus souvent ; refusées parfois)."""
    r = {}
    types = []
    if random.random() < 0.3:
        r['rewrite_position'] = random.choice([list(ecef_france()), list(ecef_france()),
                                               [1, 2, 3], [4627851, 119640, 4372993], [1, 2],
                                               [1, 2, 3, 4], None, 'x', [1, 'a', 3]])
    if random.random() < 0.3:
        r['position_from_reference'] = random.choice([True, False, True, None, 1])
    if random.random() < 0.35:
        ks = random.sample(TYPES_COURANTS + SSR + [1005, 1006, 1021, 1023, 1026], random.randrange(0, 5))
        r['keep_types'] = ks if random.random() < 0.95 else random.choice([[70000], [-1], [1.5], 'x', None])
        types += [k for k in ks if isinstance(k, int)]
    if random.random() < 0.35:
        ks = random.sample(TYPES_COURANTS + SSR + [1005, 1006, 1021], random.randrange(0, 5))
        r['drop_types'] = ks
        types += ks
    if random.random() < 0.5:
        m = {}
        for _ in range(random.randrange(0, 4)):
            t = random.choice(TYPES_COURANTS + SSR + [1005, 1006])
            types.append(t)
            k = str(t)
            if random.random() < 0.05:
                k = random.choice(['01', '-1', '1.5', ' 1', '1 ', '', 'abc', '70000', '-0', '1e3', '+1'])
            m[k] = random.choice([0, 1, 2, 5, 30, 60]) if random.random() < 0.95 else random.choice(
                [-1, 1.5, 'x', 4294967296])
        r['min_interval_s'] = m if random.random() < 0.97 else random.choice([[], 'x', None])
    if random.random() < 0.5:
        r['coordinate_transformation'] = regle_ct() if random.random() < 0.95 else random.choice(
            [None, [], [30, 'cc46'], 'x'])
    if random.random() < 0.03:
        r['inconnu'] = True
    if random.random() < 0.02:
        return json.dumps(random.choice([[], [None, False], 'x', 5, None])), types
    return json.dumps(r, ensure_ascii=False), types


class Prog:
    def __init__(self, argv):
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding='utf-8',
                                  env={'ASAN_OPTIONS': 'detect_leaks=1', 'LANG': 'C.UTF-8'})

    def ask(self, line):
        self.p.stdin.write(line + '\n')
        self.p.stdin.flush()
        r = self.p.stdout.readline()
        if not r:
            raise RuntimeError('programme arrêté')
        return r.rstrip('\n')

    def fin(self):
        self.p.stdin.close()
        return self.p.wait(timeout=60)


def hx(s):
    if isinstance(s, str):
        s = s.encode()
    return s.hex() if s else '-'


def grilles(d):
    """Grilles texte : couvrant la France (N variant), petite (hors grille), illisible."""
    out = {}
    lignes = []
    for i in range(0, 61):
        for j in range(0, 81):
            lat = 52.0 - 0.2 * i
            lon = -6.0 + 0.2 * j
            lignes.append(f'{lat:.1f} {lon:.1f} {45 + 0.3 * (lat - 46) + 0.1 * (lon - 2):.4f}')
    (d / 'france.txt').write_text('# grille synthétique (aucune valeur réelle)\n' + '\n'.join(lignes) + '\n', encoding='utf-8')
    out['france'] = d / 'france.txt'
    (d / 'petite.txt').write_text('47.0 4.0 48.0\n47.0 4.2 48.1\n46.8 4.0 48.2\n46.8 4.2 48.3\n', encoding='utf-8')
    out['petite'] = d / 'petite.txt'
    (d / 'illisible.txt').write_text('47.0 4.0\n', encoding='utf-8')
    out['illisible'] = d / 'illisible.txt'
    out['absente'] = d / 'absente.txt'
    return out


def espacer_ephemerides(temoin, temps, limites, par_satellite):
    """Rejouer les six intervalles sur les seules sorties de référence sans leur filtre."""
    debut, reste = temoin.split(' sorties ')
    sorties, compteurs = reste.split(' compteurs ')
    nombres = [int(x) for x in compteurs.split(',')]
    ticks = {}
    controle = []
    for t, bloc in zip(temps, sorties.split(','), strict=True):
        hexa, erreur = bloc.split(';')
        brut = bytes.fromhex(hexa) if hexa != '-' else b''
        retenu = bytearray()
        while brut:
            n = 6 + ((brut[1] & 3) << 8) + brut[2]
            if brut[0] != 0xd3 or n > len(brut):
                raise ValueError('trame de référence incomplète')
            trame, brut = brut[:n], brut[n:]
            ty = int.from_bytes(trame[3:5], 'big') >> 4
            if ty in limites:
                sv = 0
                if par_satellite:
                    if ty == 1044 and n >= 8:
                        sv = trame[4] & 15
                    elif n >= 9:
                        sv = (int.from_bytes(trame[4:6], 'big') >> 6) & 63
                cle = ty, sv
                if cle in ticks and t - ticks[cle] < limites[ty] * 1000:
                    nombres[0] -= 1
                    nombres[1] += 1
                    continue
                ticks[cle] = t
            retenu.extend(trame)
        controle.append((retenu.hex() or '-') + ';' + erreur)
    return debut + ' sorties ' + ','.join(controle) + ' compteurs ' + ','.join(map(str, nombres))


def ephemerides_sorties(reponse, limites):
    blocs = reponse.split(' sorties ')[1].split(' compteurs ')[0]
    for bloc in blocs.split(','):
        hexa = bloc.split(';')[0]
        brut = bytes.fromhex(hexa) if hexa != '-' else b''
        while brut:
            n = 6 + ((brut[1] & 3) << 8) + brut[2]
            if brut[0] != 0xd3 or n > len(brut):
                raise ValueError('sortie RTCM incomplète')
            if int.from_bytes(brut[3:5], 'big') >> 4 in limites:
                yield brut[:n]
            brut = brut[n:]


def ecart_ephemerides(ligne, rust, c, programme_c):
    if not ligne.startswith('flux '):
        return False
    mots = ligne.split()
    try:
        regle = json.loads(bytes.fromhex(mots[1]))
        intervalles = regle['min_interval_s']
        limites = {int(k): v for k, v in intervalles.items()
                   if k in ('1019', '1020', '1042', '1044', '1045', '1046') and type(v) is int and v > 0}
        if not limites:
            return False
        for ty in limites:
            del intervalles[str(ty)]
        mots[1] = hx(json.dumps(regle, separators=(',', ':')))
        temps = [int(s.split(':')[0]) for s in mots[5].split(',')]
        temoin = programme_c.ask(' '.join(mots))
        # Les blocs peuvent découper une trame. Compter aussi les occurrences répétées.
        from collections import Counter
        entree = b''.join(bytes.fromhex(b) for _, b in
                          (s.split(':') for s in mots[5].split(',')) if b != '-')
        plus = Counter(ephemerides_sorties(c, limites)) - Counter(ephemerides_sorties(rust, limites))
        if any(entree.count(t) < n for t, n in plus.items()):
            return False
        return (espacer_ephemerides(temoin, temps, limites, False) == rust and
                espacer_ephemerides(temoin, temps, limites, True) == c)
    except (ValueError, KeyError, TypeError, IndexError, AttributeError):
        return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=20000)
    ap.add_argument('--graine', type=int, default=2026)
    a = ap.parse_args()
    random.seed(a.graine)
    o, c = Prog([a.oracle]), Prog([a.c])
    ecarts = 0
    stats = {'regles': 0, 'regles_ok': 0, 'flux': 0, 'trames_emises': 0, 'transfo': 0, 'grille': 0,
             'ssr_passees': 0, 'ephemerides': 0}
    with tempfile.TemporaryDirectory(prefix='hubc-transform-') as dt:
        g = grilles(Path(dt))
        # Cas fixes : ceux des essais Rust de transform.rs (relevés tels quels).
        fixes = [
            'regles ' + hx('{"rewrite_position":[4627851.1,119640.2,4372993.3],"drop_types":[1230],"min_interval_s":{"1033":30}}'),
            'regles ' + hx('{"coordinate_transformation":{"interval_s":30,"projection":"CC46","ngf_heights":true}}'),
            'regles ' + hx('{"inconnu":1}'), 'regles ' + hx('{"rewrite_position":[1,2,3]}'),
            'regles ' + hx('{"keep_types":[1005],"drop_types":[1006]}'),
            'regles ' + hx('{"drop_types":[1021],"coordinate_transformation":{}}'),
            'regles ' + hx('{"coordinate_transformation":{"inconnu":1}}'),
        ]
        for ligne in fixes:
            x, y = o.ask(ligne), c.ask(ligne)
            if x != y:
                ecarts += 1
                print(f'ÉCART (fixe) {ligne[:200]}\n  Rust {x[:400]}\n  C    {y[:400]}')
        # Trames SSR (1057–1068, 1240–1270), IGS 4076 et propriétaires (4001–4095) : rendues
        # intactes par le Rust quand aucune règle ne les cite (demande du propriétaire), et par le C.
        ssr = b''.join(frame(payload_of(t, random.randrange(8, 300))) for t in SSR + list(range(4001, 4096)))
        for texte in ('{}', '{"drop_types":[1230],"min_interval_s":{"1033":30}}',
                      '{"rewrite_position":[4627851.1,119640.2,4372993.3]}'):
            ligne = f'flux {hx(texte)} - - - 1794268800000:{hx(ssr)}'
            x, y = o.ask(ligne), c.ask(ligne)
            sortie = x.split(' sorties ')[1].split(';')[0] if ' sorties ' in x else ''
            if sortie != ssr.hex():
                ecarts += 1
                print(f'ÉCART : le Rust ne rend pas intactes les trames SSR et propriétaires ({texte}) : {x[:300]}')
            if x != y:
                ecarts += 1
                print(f'ÉCART (SSR) {texte}\n  Rust {x[:300]}\n  C    {y[:300]}')
            else:
                stats['ssr_passees'] += len(SSR) + 95
        for i in range(a.n):
            texte, types = regles()
            if random.random() < 0.3:
                ligne = 'regles ' + hx(texte)
                stats['regles'] += 1
            else:
                stats['flux'] += 1
                ref = '-' if random.random() < 0.15 else ','.join(repr(v) for v in ecef_france())
                rep = random.choice(['-', '-', hx('ITRF2020'), hx('ETRF2000'), hx('RGF93'), hx('itrf2020'),
                                     hx('inconnu')])
                gr = random.choice(['-', '-', 'france', 'france', 'petite', 'illisible', 'absente'])
                gr = '-' if gr == '-' else hx(str(g[gr]))
                iv = []
                try:
                    d = json.loads(texte)
                    if isinstance(d, dict) and isinstance(d.get('min_interval_s'), dict):
                        iv = [v * 1000 for v in d['min_interval_s'].values() if isinstance(v, int) and 0 < v < 100]
                    if isinstance(d, dict) and isinstance(d.get('coordinate_transformation'), dict):
                        v = d['coordinate_transformation'].get('interval_s', 30)
                        if isinstance(v, int) and 0 < v < 1000:
                            iv.append(v * 1000)
                except ValueError:
                    pass
                ms = morceaux(types, iv)
                ligne = f'flux {hx(texte)} {ref} {rep} {gr} ' + (','.join(f'{t}:{hx(b)}' for t, b in ms) or '-')
            x, y = o.ask(ligne), c.ask(ligne)
            if x.startswith('ok '):
                stats['regles_ok'] += 1
            if ' sorties ' in x:
                so = x.split(' sorties ')[1].split(' compteurs ')[0]
                for s in so.split(','):
                    h = s.split(';')[0]
                    if h != '-':
                        b = bytes.fromhex(h)
                        stats['trames_emises'] += b.count(b'\xd3')
                if 'ecart ' in x and x.split('ecart ')[1].split(' ')[0] != '-':
                    stats['grille'] += 1
                if x.split(' compteurs ')[1].split(',')[3] != '0':
                    stats['transfo'] += 1
            if x != y and ecart_ephemerides(ligne, x, y, c):
                stats['ephemerides'] += 1
                continue
            if x != y:
                ecarts += 1
                if ecarts <= 20:
                    print(f'ÉCART cas {i} : {ligne[:300]}\n  Rust {x[:600]}\n  C    {y[:600]}')
        code_c = c.fin()
        o.fin()
    print(f"Intervalles vérifiés par type et par satellite : {stats['ephemerides']}")
    print(f'compare_transform : {a.n} cas (graine {a.graine}) : {stats["regles"]} lectures de règles '
          f'({stats["regles_ok"]} admises), {stats["flux"]} flux, {stats["trames_emises"]} trames émises '
          f'environ, {stats["transfo"]} flux avec messages de transformation ({stats["grille"]} avec 1023), '
          f'{stats["ssr_passees"]} trames SSR, 4076 et propriétaires rendues intactes par les deux, {ecarts} écart(s)')
    if code_c != 0:
        print(f'mh-transform-cli : code de sortie {code_c} (assainisseurs ?)')
        return 1
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
