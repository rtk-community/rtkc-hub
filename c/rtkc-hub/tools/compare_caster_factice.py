#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""`gnss-sim caster-factice` (Rust : crates/hub/src/sim_flotte/faux_caster.rs, lancé par le vrai
main de gnss_sim.rs dans oracle-gnss) contre src/gnss_sim_net.c (C, mh-gnss-sim), sur 127.0.0.1
seulement, graine fixe. Même banc que tools/compare_gnss_sim_net.py : les deux programmes sous
tools/horloge_pas.c (même heure de départ, secondes entières), un faux client par côté.

Chaque cas lance le caster factice, puis un faux client joue une suite de connexions tirées, une
à la fois : sourcetable (NTRIP 1 et 2), mot de passe juste, faux ou absent, montages BASE11…33,
NEAR et VBS (GGA dans l'en-tête Ntrip-GGA, dans le même envoi que l'en-tête, plus tard, fautive,
pas en UTF-8), montage inconnu, en-tête sans fin (plus de 8 192 octets), coupé avant sa fin, mal
formé, octets non UTF-8, longue ligne sans fin. Comparés : réponse (en-tête), trames RTCM reçues
(1005 et MSM4 datée de la seconde ; préfixe commun d'au moins 2 trames), suite des stations
servies quand une GGA change la base en cours de flux, octets reçus sans réponse ; messages
(adresse, puis compteurs à 10 s : actives, connexions, refus, GGA ; le nombre d'octets envoyés
dépend de l'instant où le client coupe, il n'est comparé qu'au total reçu par le client, à une
seconde près) ; arrêt par SIGTERM. Adresses fautives : message et code de sortie.

    python3 -I tools/compare_caster_factice.py --oracle …/hub-gnss-oracle --c build/mh-gnss-sim-san \\
      --horloge build/horloge_pas.so

Sortie du Rust (étape 7) : --gel, comme tools/compare_gnss_sim_net.py (même banc, même forme).
"""
import argparse
import concurrent.futures
import random
import re
import socket
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_gnss_sim_net as net  # noqa: E402

AUTH = 'Authorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==\r\n'


def nmea(corps):
    x = 0
    for c in corps.encode():
        x ^= c
    return f'${corps}*{x:02X}'


def gga(lat, lon):
    la, lo = abs(lat), abs(lon)
    return nmea(f'GPGGA,101500.00,{int(la):02d}{(la - int(la)) * 60:08.5f},{"N" if lat >= 0 else "S"},'
                f'{int(lo):03d}{(lo - int(lo)) * 60:08.5f},{"E" if lon >= 0 else "W"},1,12,1.0,100.0,M,0.0,M,,')


def trames(b):
    """Trames RTCM 3 d'un flux (octets hors trame comptés à part)."""
    out, i, hors = [], 0, 0
    while i < len(b):
        if b[i] != 0xD3 or i + 3 > len(b):
            i += 1
            hors += 1
            continue
        n = ((b[i + 1] & 3) << 8) | b[i + 2]
        if i + 3 + n + 3 > len(b):
            break
        out.append(bytes(b[i:i + 3 + n + 3]))
        i += 3 + n + 3
    return out, hors


def station(t):
    return ((t[3] << 8 | t[4]) >> 4, ((t[4] & 0xF) << 8) | t[5])


def tirer_connexion(rng):
    """(nom, octets envoyés d'abord, [(délai s, octets)], durée de lecture s)."""
    v2 = rng.random() < 0.5
    ligne_v = 'Ntrip-Version: Ntrip/2.0\r\n' if v2 else ''
    k = rng.random()
    lat, lon = rng.uniform(43.5, 44.4), rng.uniform(4.2, 5.4)
    if k < 0.1:
        chemin = rng.choice(['/', '', '//', '/ ', ' '])
        req = f'GET {chemin} HTTP/1.1\r\n{ligne_v}\r\n' if chemin.strip() else f'GET{chemin}\r\n{ligne_v}\r\n'
        return 'sourcetable', req.encode(), [], 1
    if k < 0.2:
        auth = rng.choice(['', 'Authorization: Basic eDp5\r\n', 'Authorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ\r\n',
                           'authorization:  Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==x\r\n'])
        return '401', f'GET /BASE22 HTTP/1.1\r\n{ligne_v}{auth}\r\n'.encode(), [], 1
    if k < 0.27:
        m = rng.choice(['/INCONNU', '/base11', '/BASE44', '/NEARX', '/VBS/x', '/BASE1é'])
        return '404', f'GET {m} HTTP/1.1\r\n{ligne_v}{AUTH}\r\n'.encode(), [], 1
    if k < 0.33:
        quoi = rng.choice(['long', 'coupe', 'vide', 'nonutf8', 'casse'])
        if quoi == 'long':
            return 'en-tête sans fin', b'GET /NEAR HTTP/1.1\r\nX: ' + b'a' * 8300, [], 1
        if quoi == 'coupe':
            return 'en-tête coupé', b'GET /BASE11 HTTP/1.1\r\n' + AUTH.encode(), [], 0
        if quoi == 'vide':
            return 'en-tête vide', b'\r\n\r\n', [], 1
        if quoi == 'nonutf8':
            return 'non UTF-8', b'GET /\xff\xfeBASE HTTP/1.1\r\n' + AUTH.encode() + b'\r\n', [], 1
        return 'en-tête mal formé', ('GET /BASE33\r\nsans deux-points\r\n  AUTHORIZATION :Basic '
                                     'Y2VudGlwZWRlOmNlbnRpcGVkZQ==  \r\n\r\n').encode(), [], 2
    if k < 0.55:
        m = f'BASE{rng.randint(1, 3)}{rng.randint(1, 3)}'
        return 'base ' + m, f'GET /{m} HTTP/1.1\r\n{ligne_v}{AUTH}\r\n'.encode(), [], rng.choice([2, 3])
    m = rng.choice(['NEAR', 'VBS'])
    g = gga(lat, lon)
    k = rng.random()
    if k < 0.3:
        return m + ' Ntrip-GGA', f'GET /{m} HTTP/1.1\r\n{ligne_v}{AUTH}Ntrip-GGA: {g}\r\n\r\n'.encode(), [], 2
    if k < 0.55:
        return m + ' GGA jointe', f'GET /{m} HTTP/1.1\r\n{ligne_v}{AUTH}\r\n{g}\r\n'.encode(), [], 2
    if k < 0.7:
        return m + ' Ntrip-GGA fautive', (f'GET /{m} HTTP/1.1\r\n{ligne_v}{AUTH}Ntrip-GGA: $GPGGA,faux*00\r\n'
                                          f'\r\n').encode(), [(0.5, b'\xff\xfe pas une GGA\r\n')], 2
    # GGA plus tard : la base change en cours de flux
    lat2, lon2 = rng.uniform(43.5, 44.4), rng.uniform(4.2, 5.4)
    suite = [(0.5, (gga(lat2, lon2) + '\r\n').encode())]
    if rng.random() < 0.3:
        suite.append((0.3, b'x' * 1100))
    if rng.random() < 0.3:
        suite.append((0.3, b'$GPGGA,' + b'\xe9' * 3 + b'\r\n'))
    return m + ' GGA plus tard', f'GET /{m} HTTP/1.1\r\n{ligne_v}{AUTH}\r\n{g}\r\n'.encode(), suite, 3


def tirer(n, graine):
    rng = random.Random(graine)
    cas = [{'type': 'simple', 'args': a, 'nom': 'arguments'} for a in (
        ['caster-factice'], ['caster-factice', 'x'], ['caster-factice', '127.0.0.1:99999'],
        ['caster-factice', '256.0.0.1:1'], ['caster-factice', ':1'], ['caster-factice', '[::1:1'],
        ['caster-factice', '127.0.0.1:+0x'])]
    while len(cas) < n:
        # connexions finies bien avant le relevé des compteurs à 10 s (7 s au plus)
        cnx, total = [], 0.0
        for _ in range(rng.randint(1, 4)):
            c = tirer_connexion(rng)
            d = max(c[3], 1) + sum(x[0] for x in c[2]) + 0.5
            if total + d > 7:
                break
            cnx.append(c)
            total += d
        cas.append({'type': 'factice', 'nom': 'caster factice', 'connexions': cnx,
                    'active': rng.random() < 0.3})
    return cas[:n]


def lire(c, duree):
    c.settimeout(0.2)
    d = bytearray()
    fin = time.monotonic() + duree
    while time.monotonic() < fin:
        try:
            x = c.recv(65536)
        except socket.timeout:
            continue
        except OSError:
            break
        if not x:
            return bytes(d), True
        d.extend(x)
    return bytes(d), False


def cas_factice(banc, cas, cote, dossier):
    port = net.port_libre(cas, cote)
    p = banc.lancer(cote, ['caster-factice', f'127.0.0.1:{port}'], None, dossier)
    debut = time.monotonic()
    obs = {}
    recu_total = 0
    for i, (nom, envoi, suite, duree) in enumerate(cas['connexions']):
        c = None
        while c is None and time.monotonic() - debut < 30 * banc.lent:
            try:
                c = socket.create_connection(('127.0.0.1', port), timeout=1)
            except OSError:
                time.sleep(0.1)
        if c is None:
            obs[f'c{i}'] = 'pas de connexion'
            continue
        c.sendall(envoi)
        if duree == 0:
            c.shutdown(socket.SHUT_WR)
        tete = net.lire_entete(c) if duree else b''
        corps = bytearray()
        for attente, x in suite:
            b, _ = lire(c, attente)
            corps.extend(b)
            try:
                c.sendall(x)
            except OSError:
                pass
        # durée réelle, même sous valgrind : tout doit finir avant les compteurs à 10 s
        b, ferme = lire(c, max(duree, 1))
        corps.extend(b)
        c.close()
        corps = bytes(corps)
        o = {'nom': nom, 'tête': tete, 'fermé': ferme}
        if b'chunked' in tete:
            morceaux = net.dechunk(corps)
            corps = b''.join(m for m in morceaux if isinstance(m, bytes))
            o['tailles des morceaux'] = sorted({len(m) for m in morceaux if isinstance(m, bytes)})
        if tete.startswith((b'ICY 200', b'HTTP/1.1 200')):
            t, hors = trames(corps)
            recu_total += sum(len(x) for x in t)
            o['hors trame'] = hors
            st = [station(x)[1] for x in t]
            o['stations'] = [s for j, s in enumerate(st) if j == 0 or s != st[j - 1]]
            o['types'] = sorted({station(x)[0] for x in t})
            o['trames'] = net.Prefixe(t, 2 if not suite else 0) if not suite else net.Prefixe(t[:1], 0)
        else:
            o['corps'] = corps
        for k, v in o.items():
            obs[f'c{i} {k}'] = v
    # Une connexion encore active pendant le relevé des compteurs à 10 s.
    active = None
    if cas.get('active'):
        active = socket.create_connection(('127.0.0.1', port), timeout=1)
        active.sendall(f'GET /BASE22 HTTP/1.1\r\n{AUTH}\r\n'.encode())
    net.attendre(lambda: p.poll() is not None or b'actives' in Path(dossier, f'{cote}.err').read_bytes(),
                 25 * banc.lent)
    if active:
        active.close()
    code, out, err = banc.finir(p)
    m = net.lignes_err(err, banc.vg, (port,))
    # octets envoyés : comparés au total reçu par le client (une seconde de flux près)
    octets = []
    for k, x in enumerate(m):
        r = re.match(r'(caster factice : .* GGA), (\d+) octets$', x)
        if r:
            octets.append(int(r.group(2)))
            m[k] = r.group(1) + ', N octets'
    obs['messages'] = net.Prefixe(m, 2)
    obs['code'] = code
    obs['out'] = out
    # envoyé ≥ reçu, et au plus deux secondes de flux de plus par connexion (non lu à la coupure)
    n = len(cas['connexions'])
    obs['octets envoyés'] = (not octets or active is not None
                             or recu_total <= octets[0] <= recu_total + 120 * n)
    return obs


net.FONCTIONS['factice'] = cas_factice


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--horloge', required=True)
    ap.add_argument('--cas', type=int, default=60)
    ap.add_argument('--graine', type=int, default=20261215)
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    a = ap.parse_args()
    gel = net.Gel(a.gel) if a.gel else None
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] if a.valgrind else []
    cas = tirer(a.cas, a.graine)
    with tempfile.TemporaryDirectory(prefix='cmp-factice-') as t:
        racine = Path(t)
        (racine / 'gnss-sim').symlink_to(Path(a.oracle).resolve())
        banc = net.Banc(racine, str(Path(a.c).resolve()), str(Path(a.horloge).resolve()), vg, gel)
        banc.lent = 3 if vg else 1
        echecs, cnx, trames_n = 0, 0, 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
            futs = [ex.submit(net.un_cas, banc, i, c, t) for i, c in enumerate(cas)]
            for i, f in enumerate(futs):
                diffs, res = f.result()
                if cas[i]['type'] == 'factice' and res[0]:
                    for k, o in res[0].items():
                        if k.endswith(' nom'):
                            cnx += 1
                        if k.endswith(' trames') and isinstance(res[1].get(k), net.Prefixe):
                            trames_n += min(len(o.v), len(res[1][k].v))
                if diffs:
                    echecs += 1
                    print(f'ÉCART cas {i} ({cas[i]["nom"]}) : {cas[i].get("args") or [x[0] for x in cas[i]["connexions"]]}')
                    for d in diffs[:6]:
                        print('   ', d[:600])
                    sys.stdout.flush()
        print(f'caster factice : {len(cas)} cas, {cnx} connexions, {trames_n} trames comparées, {echecs} écart(s)')
        defauts = gel.fin() if gel else []
        for x in defauts:
            print('DÉFAUT ' + x)
        return 1 if echecs or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
