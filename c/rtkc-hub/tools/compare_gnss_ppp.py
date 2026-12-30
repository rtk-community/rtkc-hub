#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""`gnss-ppp convert`, `record` et `ppk` (Rust, oracle-gnss) contre src/ppp_outils.c (C, mh-ppp),
au bit près. Graine fixe.

1. Jeux simulés : le vrai gnss-sim (`files`, deux appels de même graine) écrit une paire base /
   rover (RINEX d'observations et de navigation, enregistrements RTCM) pour des lieux, distances,
   durées, cadences et hauteurs d'antenne tirés. L'en-tête RINEX reçoit des antennes tirées (avec
   ou sans radôme connu de l'ANTEX tiré), et l'enregistrement RTCM de la base une trame 1005 tirée
   ou aucune.
   - `convert` : enregistrements entiers, tronqués, abîmés ou vides, repères tirés (UTF-8
     compris), options fausses ; RINEX d'observations et de navigation comparés, seule la ligne
     « PGM / RUN BY / DATE » retirée (date du système, des deux côtés).
   - `ppk` : RTCM (avec ou sans --base-pos, --near, --q) et RINEX (--nav, --atx, --systems,
     --elev, --start/--end, --base-pos), options fausses et fichiers absents ; sortie, erreurs,
     --json et --csv comparés octet par octet.
2. `record` contre un faux caster NTRIP sur 127.0.0.1:18574 : ICY 200, HTTP/1.1 « chunked »,
   fin de flux, refus 401 et 404, table des sources, port fermé, identifiants ; requêtes reçues,
   messages et fichiers écrits comparés.

    python3 -I tools/compare_gnss_ppp.py --oracle …/hub-gnss-oracle --c build/mh-ppp-san

Sortie du Rust (étape 6) : avec --gel, les jeux viennent de mh-gnss-sim (--gnss-sim, port C de
gnss-sim au bit près) et le côté Rust de chaque lancement (code, sorties, fichiers écrits,
requêtes reçues par le faux caster) vient du gel (tools/rust_fige.py) : enregistré avec l'oracle
(RUST_FIGE_ENREGISTRER=1), rejoué sans lui. Le dossier du passage devient « <racine> » des deux
côtés.
"""
import argparse
import calendar
import random
import re
import shutil
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_survey as cs  # noqa: E402
from compare_gnss_sim import agent_du_releve, entrees_du_releve, nom_du_releve  # noqa: E402
from rust_fige import Gel, cle_cas, forme, sans_racine  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'c_port' / 'tools'))
import corpus_igs_norme as igs  # noqa: E402

PORT = 18574
DATE_PGM = re.compile(rb'^.{60}PGM / RUN BY / DATE *$', re.M)
# 2026-10-31 10:00:00 UTC (jeux de gnss-sim files)
T0_UNIX = calendar.timegm((2026, 10, 31, 10, 0, 0))
T0_GPS = T0_UNIX - 315964800 + 18
# « convert » lit un RTCM sans repère de semaine : il prend la semaine la plus proche du jour où il tourne.
SEMAINE_SUPPOSEE = re.compile("^attention : sans --near, la semaine est la plus proche d'aujourd'hui ; premières mesures datées du "
                              "\\d{4}-\\d\\d-\\d\\d\\. Pour un enregistrement de plus de trois jours, donner sa date : --near AAAA-MM-JJ\n".encode(), re.M)
JOUR_DU_GEL_MS = calendar.timegm((2026, 12, 17, 12, 0, 0)) * 1000


def masque(b):
    return DATE_PGM.sub(b'<date>', b)


class Banc(cs.Banc):
    def __init__(self, *a, caster=None, gel=None, horloge=None):
        super().__init__(*a)
        self.horloge = horloge
        self.caster = caster
        self.gel = gel

    def lancer(self, args, env, sorties=(), prep=None, timeout=1200):
        self.cas += 1

        def un(k, prog):
            d = self.racine / f'travail{k}'
            shutil.rmtree(d, ignore_errors=True)
            d.mkdir()
            if prep:
                prep(d)
            if self.caster:
                self.caster.requetes.clear()
            propre = dict(env)
            if k and args[:1] == ['convert'] and self.gel and not self.gel.enregistrer:
                propre.update(LD_PRELOAD=self.horloge, MH_HORLOGE_DEPART_MS=str(JOUR_DU_GEL_MS))
            p = subprocess.run(prog + args, cwd=d, env=propre, capture_output=True, timeout=timeout)
            fichiers = []
            for s in sorties:
                f = d / s
                fichiers.append(masque(f.read_bytes()) if f.exists() else None)
            req = list(self.caster.requetes) if self.caster else []
            dit = p.stderr
            if k and args[:1] == ['convert']:
                # Écart voulu, propre au C : la semaine supposée est annoncée, une fois, dès qu'une époque est lue.
                dit, n = SEMAINE_SUPPOSEE.subn(b'', dit)
                if n > 1 or n == 0 and p.returncode == 0:
                    self.ecart('semaine supposée de « convert »', '1 annonce', f'{n} annonce(s)')
            return sans_racine([p.returncode, p.stdout, dit, fichiers, req], self.racine)
        rust = lambda: un(0, [self.oracle])  # noqa: E731
        if self.gel:
            cle = cle_cas(self.cas, args, env, self.racine, list(sorties), prep.__name__ if prep else None,
                          self.caster.scenario if self.caster else None)
            # Relevé d'avant le changement de nom du logiciel : le nom écrit par le C y est ramené, rien d'autre.
            code, so, eo, fichiers, req = un(1, self.vg + [self.c])
            fichiers = [v if v is None else nom_du_releve({'': v})[''] for v in fichiers]
            res = [self.gel.rust(cle, rust), forme([code, so, eo, fichiers, [agent_du_releve(r) for r in req]])]
        else:
            res = [rust(), un(1, self.vg + [self.c])]
        (ro, so, eo, fo, qo), (rc, sc, ec, fc, qc) = res
        quoi = ' '.join(args)[:300]
        if ro != rc:
            self.ecart(f'code de sortie ({quoi})', str(ro), str(rc))
            print(f'  erreurs Rust : {eo[-400:]!r}\n  erreurs C    : {ec[-400:]!r}')
        elif so != sc:
            self.ecart(f'sortie ({quoi})', so, sc)
        elif eo != ec:
            self.ecart(f'erreurs ({quoi})', eo, ec)
        elif qo != qc:
            self.ecart(f'requêtes ({quoi})', repr(qo).encode(), repr(qc).encode())
        else:
            for s, a, b in zip(sorties, fo, fc):
                if a != b:
                    self.ecart(f'fichier {s} ({quoi})', a or b'<absent>', b or b'<absent>')
                    break
        return ro


# ------------------------------------------------------------------ RTCM

def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


class Bits:
    def __init__(self):
        self.v, self.n = 0, 0

    def put(self, x, n):
        self.v = (self.v << n) | (x & ((1 << n) - 1))
        self.n += n

    def octets(self):
        pad = (-self.n) % 8
        return (self.v << pad).to_bytes((self.n + pad) // 8, 'big')


def trame(payload):
    t = bytes([0xD3, (len(payload) >> 8) & 3, len(payload) & 0xFF]) + payload
    return t + crc24q(t).to_bytes(3, 'big')


def msg_1005(xyz, sta=7, typ=1005):
    b = Bits()
    b.put(typ, 12)
    b.put(sta, 12)
    b.put(0, 6)
    b.put(1, 1)
    b.put(0, 1)
    b.put(1, 1)
    b.put(0, 1)
    b.put(round(xyz[0] * 1e4), 38)
    b.put(0, 1)
    b.put(0, 1)
    b.put(round(xyz[1] * 1e4), 38)
    b.put(0, 2)
    b.put(round(xyz[2] * 1e4), 38)
    if typ == 1006:
        b.put(15000, 16)
    return trame(b.octets())


def abime(rnd, data):
    k = rnd.random()
    d = bytearray(data)
    if k < 0.25 and d:
        return bytes(d[:rnd.randint(0, len(d))])
    if k < 0.5 and d:
        for _ in range(rnd.randint(1, 20)):
            d[rnd.randrange(len(d))] ^= 1 << rnd.randrange(8)
        return bytes(d)
    if k < 0.65:
        return bytes(rnd.getrandbits(8) for _ in range(rnd.randint(0, 3000)))
    if k < 0.75:
        return b''
    if k < 0.9 and d:
        a = rnd.randrange(len(d))
        return bytes(d[a:])
    return bytes(d) + bytes(rnd.getrandbits(8) for _ in range(100))


# ------------------------------------------------------------------ RINEX

def antenne_entete(txt, nom, serie='', hen=None):
    """En-tête RINEX : ligne « ANT # / TYPE » remplacée (ou ajoutée), hauteur facultative."""
    lignes = txt.split('\n')
    out = []
    mis = False
    for ligne in lignes:
        if ligne[60:].startswith('ANT # / TYPE'):
            ligne = f'{serie:<20}{nom:<20}{"":<20}ANT # / TYPE'
            mis = True
        if hen is not None and ligne[60:].startswith('ANTENNA: DELTA H/E/N'):
            ligne = f'{hen[0]:14.4f}{hen[1]:14.4f}{hen[2]:14.4f}{"":<18}ANTENNA: DELTA H/E/N'
        if ligne[60:].startswith('END OF HEADER') and not mis:
            out.append(f'{serie:<20}{nom:<20}{"":<20}ANT # / TYPE')
            mis = True
        out.append(ligne)
    return '\n'.join(out)


def paire(sim, racine, rnd, k):
    """Jeu base / rover : deux appels de `files` de même graine."""
    duree = rnd.choice([600, 1200, 1800, 3600]) if k else 1200
    pas = rnd.choice([5, 10, 15, 30])
    graine = rnd.randint(1, 10 ** 6)
    lat, lon = rnd.uniform(-60, 65), rnd.uniform(-180, 180)
    h = rnd.uniform(0, 1500)
    km = rnd.choice([0.0, 0.5, 2.0, 8.0, 25.0])
    dlat = km / 111.0 * rnd.choice([-1, 1]) * rnd.random()
    dlon = (km / 111.0) * rnd.random()
    base, rover = racine / f'base{k}', racine / f'rover{k}'
    for d, opts in [(base, [f'lat={lat:.5f}', f'lon={lon:.5f}', f'h={h:.1f}', 'marker=BASE']),
                    (rover, [f'lat={lat + dlat:.5f}', f'lon={lon + dlon:.5f}', f'h={h + rnd.uniform(-20, 20):.1f}',
                             f'rcv_seed={rnd.randint(1, 10 ** 6)}', 'marker=ROVR'])]:
        if rnd.random() < 0.5:
            opts.append(f'arp_h={rnd.uniform(0, 2):.4f}')
        subprocess.run([str(sim), 'files', str(d), str(duree), str(pas), str(graine)] + opts,
                       check=True, capture_output=True, env=cs.env_propre(), timeout=600)
    return base, rover, duree


# ------------------------------------------------------------------ faux caster

class Caster:
    def __init__(self):
        self.scenario = ('icy', b'')
        self.requetes = []
        caster = self

        class H(socketserver.BaseRequestHandler):
            def handle(self):
                s = self.request
                s.settimeout(30)
                req = b''
                try:
                    while b'\r\n\r\n' not in req and len(req) < 65536:
                        x = s.recv(4096)
                        if not x:
                            break
                        req += x
                except OSError:
                    return
                caster.requetes.append(req)
                nom, data = caster.scenario
                try:
                    caster.servir(s, nom, data)
                except OSError:
                    pass

        class S(socketserver.ThreadingTCPServer):
            allow_reuse_address = True
            daemon_threads = True

        self.srv = S(('127.0.0.1', PORT), H)
        self.t = threading.Thread(target=self.srv.serve_forever, daemon=True)
        self.t.start()

    def envoyer(self, s, data, chunked):
        r = random.Random(len(data))
        i = 0
        while i < len(data):
            n = r.randint(1, 3000)
            bloc = data[i:i + n]
            i += n
            s.sendall(b'%x\r\n%s\r\n' % (len(bloc), bloc) if chunked else bloc)
            time.sleep(0.002)

    def attendre(self, s):
        """Connexion gardée ouverte, muette, jusqu'à ce que le client la ferme."""
        s.settimeout(60)
        try:
            while s.recv(4096):
                pass
        except OSError:
            pass

    def servir(self, s, nom, data):
        if nom == 'icy':
            s.sendall(b'ICY 200 OK\r\n\r\n')
            self.envoyer(s, data, False)
            self.attendre(s)
        elif nom == 'icy_fin':
            s.sendall(b'ICY 200 OK\r\n\r\n')
            self.envoyer(s, data, False)
        elif nom == 'v2':
            s.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n'
                      b'Transfer-Encoding: chunked\r\n\r\n')
            self.envoyer(s, data, True)
            self.attendre(s)
        elif nom == 'v2_fin':
            s.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\nTransfer-Encoding: chunked\r\n\r\n')
            self.envoyer(s, data, True)
            s.sendall(b'0\r\n\r\n')
        elif nom == 'brut':
            s.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\n\r\n')
            self.envoyer(s, data, False)
            self.attendre(s)
        elif nom == '401':
            s.sendall(b'HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm="x"\r\n\r\n')
        elif nom == '404':
            s.sendall(b'HTTP/1.1 404 Not Found\r\n\r\n')
        elif nom == 'table':
            s.sendall(b'SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\n'
                      b'STR;AUTRE;x;RTCM 3.3;;2;GPS;NET;FRA;0;0;0;0;none;N;N;0;\r\nENDSOURCETABLE\r\n')
        elif nom == 'n1':
            s.sendall(b'ERROR - Bad Password\r\n')
        elif nom == 'coupe':
            pass

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()


# ------------------------------------------------------------------ cas

def cas_convert(banc, rnd, rtcm, d):
    env = cs.env_propre()
    for v in range(6):
        src = rtcm
        if v >= 3:
            f = d / f'abime{v}.rtcm'
            f.write_bytes(abime(rnd, rtcm.read_bytes()))
            src = f
        a = ['convert', '--rtcm', str(src)]
        sorties = []
        if rnd.random() < 0.85:
            a += ['--obs', 'sortie.obs']
            sorties.append('sortie.obs')
        if rnd.random() < 0.6:
            a += ['--nav', 'sortie.nav']
            sorties.append('sortie.nav')
        if rnd.random() < 0.5:
            a += ['--marker', rnd.choice(['B1', 'ABCDEFG', 'été2026', '', ' X ', 'ÀÉÎÕÜ', 'Métro'])]
        if rnd.random() < 0.05:
            a += [rnd.choice(['--inconnue', '--obs'])]
        rnd.shuffle(sorties)
        banc.lancer(a, env, sorties)
    banc.lancer(['convert'], env)
    banc.lancer(['convert', '--rtcm', 'absent.rtcm', '--obs', 'x.obs'], env)
    banc.lancer(['convert', '--rtcm', str(rtcm), '--obs', '/inexistant/x.obs'], env)
    banc.lancer(['convert', '--obs', 'x.obs', '--rtcm'], env)


def cas_ppk(banc, rnd, base, rover, duree, atx):
    env = cs.env_propre()
    near = str(T0_UNIX + rnd.choice([0, 3600, -86400, 3 * 86400]))
    # base RTCM avec ou sans 1005
    truth = __import__('json').loads((base / 'truth.json').read_text())
    xyz = truth.get('ecef') or truth.get('marker_ecef') or [4583281.3, 385314.2, 4404099.5]
    if isinstance(xyz, dict):
        xyz = [xyz['x'], xyz['y'], xyz['z']]
    brtcm = (base / 'sim.rtcm').read_bytes()
    choix = rnd.random()
    if choix < 0.4:
        brtcm = msg_1005(xyz) + brtcm
    elif choix < 0.6:
        brtcm = brtcm + msg_1005([x + 0.1 for x in xyz], typ=1006)
    elif choix < 0.7:
        brtcm = msg_1005(xyz) + brtcm + msg_1005([x + 5 for x in xyz])
    fb = base / 'base_pos.rtcm'
    fb.write_bytes(brtcm)
    rr = str(rover / 'sim.rtcm')
    pos = f'{xyz[0]:.4f},{xyz[1]:.4f},{xyz[2]:.4f}'
    for v in range(3):
        a = ['ppk', '--base', str(fb), '--rover', rr]
        if rnd.random() < 0.8:
            a += ['--near', near]
        if rnd.random() < 0.4:
            a += ['--base-pos', pos]
        if rnd.random() < 0.3:
            a += ['--q', rnd.choice(['1500', '0', '50', '1e6'])]
        sorties = []
        if rnd.random() < 0.5:
            a += ['--csv', 'ppk.csv']
            sorties.append('ppk.csv')
        if rnd.random() < 0.4:
            a += ['--json', 'ppk.json']
            sorties.append('ppk.json')
        banc.lancer(a, env, sorties)
    # RINEX
    bo, ro = base / 'sim.obs', rover / 'sim.obs'
    noms = cs.ANTENNES + ['TRM59800.00     XXXX', 'LEIAR20         NONE', 'INCONNUE', '']
    for v in range(4):
        bt, rt = bo.read_text(), ro.read_text()
        if rnd.random() < 0.7:
            bt = antenne_entete(bt, rnd.choice(noms), rnd.choice(['', '12345']),
                                [rnd.uniform(0, 2), 0.0, 0.0] if rnd.random() < 0.3 else None)
            rt = antenne_entete(rt, rnd.choice(noms), rnd.choice(['', '777']))
        fbo, fro = base / f'b{v}.obs', rover / f'r{v}.obs'
        fbo.write_text(bt)
        fro.write_text(rt)
        a = ['ppk', '--base-obs', str(fbo), '--rover-obs', str(fro), '--nav', str(base / 'sim.nav')]
        if rnd.random() < 0.3:
            a += ['--nav', str(rover / 'sim.nav')]
        if rnd.random() < 0.6:
            a += ['--atx', rnd.choice(atx)]
        if rnd.random() < 0.4:
            a += ['--base-pos', pos]
        if rnd.random() < 0.4:
            a += ['--systems', rnd.choice(['G', 'E', 'G,E', 'G,E,R', 'g'])]
        if rnd.random() < 0.3:
            a += ['--elev', rnd.choice(['10', '25', '0'])]
        if rnd.random() < 0.3:
            s = T0_GPS + rnd.randint(-100, duree // 2)
            a += ['--start', str(s)]
            if rnd.random() < 0.7:
                a += ['--end', str(s + rnd.choice([0, 300, duree, -10]))]
        if rnd.random() < 0.2:
            a += ['--q', rnd.choice(['100', '1e4'])]
        sorties = []
        if rnd.random() < 0.5:
            a += ['--csv', 'ppk.csv']
            sorties.append('ppk.csv')
        if rnd.random() < 0.5:
            a += ['--json', 'ppk.json']
            sorties.append('ppk.json')
        banc.lancer(a, env, sorties)
    erreurs = [
        ['ppk'],
        ['ppk', '--base', str(fb)],
        ['ppk', '--rover', rr],
        ['ppk', '--base', str(fb), '--rover', rr, '--base-obs', str(bo)],
        ['ppk', '--base-obs', str(bo)],
        ['ppk', '--base-obs', str(bo), '--rover-obs', str(ro)],
        ['ppk', '--base', str(fb), '--rover', rr, '--nav', 'x'],
        ['ppk', '--base', str(fb), '--rover', rr, '--elev', '5'],
        ['ppk', '--base', str(fb), '--rover', rr, '--base-pos', '1,2'],
        ['ppk', '--base', str(fb), '--rover', rr, '--near', 'demain'],
        ['ppk', '--base', str(fb), '--rover', rr, '--q'],
        ['ppk', '--base', 'absent', '--rover', rr],
        ['ppk', '--base', str(fb), '--rover', 'absent'],
        ['ppk', '--base', str(rover / 'sim.rtcm'), '--rover', rr, '--near', near],
        ['ppk', '--base-obs', 'absent.obs', '--rover-obs', str(ro), '--nav', str(base / 'sim.nav')],
        ['ppk', '--base-obs', str(bo), '--rover-obs', str(ro), '--nav', 'absent.nav'],
        ['ppk', '--base-obs', str(bo), '--rover-obs', str(ro), '--nav', str(base / 'sim.nav'), '--atx', 'absent'],
        ['ppk', '--base-obs', str(bo), '--rover-obs', str(ro), '--nav', str(base / 'sim.nav'), '--systems', 'X'],
        ['ppk', '--base-obs', str(bo), '--rover-obs', str(ro), '--nav', str(base / 'sim.nav'), '--start', '1'],
        ['ppk', '--base-obs', str(bo), '--rover-obs', str(base / 'sim.nav'), '--nav', str(base / 'sim.nav')],
        ['ppk', '--base-obs', str(bo), '--rover-obs', str(ro), '--nav', str(bo)],
        ['ppk', '--base', str(fb), '--rover', rr, '--inconnue', '1'],
        ['ppk', '--base', str(fb), '--rover', rr, '--csv', '/inexistant/x.csv'],
    ]
    for a in rnd.sample(erreurs, 6):
        banc.lancer(a, env)


def cas_record(banc, rnd, caster, rtcm):
    env = cs.env_propre()
    data = rtcm.read_bytes()[:rnd.randint(0, 60000)]
    scen = rnd.choice(['icy', 'icy', 'v2', 'brut', 'icy_fin', 'v2_fin', '401', '404', 'table', 'n1', 'coupe'])
    if rnd.random() < 0.2:
        data = abime(rnd, data)
    caster.scenario = (scen, data)
    a = ['record', '127.0.0.1', str(PORT), rnd.choice(['MP1', 'BASE_X', 'é']),
         rnd.choice(['0.02', '0.03', '2e-2']), 'flux.rtcm']
    if rnd.random() < 0.4:
        a += [rnd.choice(['user', 'é:x']), rnd.choice(['mdp', '', 'p:ss'])]
    elif rnd.random() < 0.1:
        a += ['seul']
    banc.lancer(a, env, ['flux.rtcm'], timeout=120)


def cas_record_erreurs(banc, caster):
    env = cs.env_propre()
    caster.scenario = ('icy', b'')
    for a in [['record'], ['record', '127.0.0.1', '70000', 'MP', '1', 'f'],
              ['record', '127.0.0.1', 'x', 'MP', '1', 'f'], ['record', '127.0.0.1', str(PORT), 'MP', 'abc', 'f'],
              ['record', '127.0.0.1', '1', 'MP', '0.01', 'f'],
              ['record', '127.0.0.1', str(PORT), 'MP', '0.01', '/inexistant/f'],
              ['record', '127.0.0.1', str(PORT), 'MP', '0', 'f']]:
        banc.lancer(a, env, ['f'], timeout=120)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--jeux', type=int, default=8)
    ap.add_argument('--records', type=int, default=60)
    ap.add_argument('--graine', type=int, default=20261215)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gnss-sim', help='générateur des jeux (défaut : l\'oracle, sous le nom gnss-sim)')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    ap.add_argument('--horloge', help='horloge_pas.so, demandée avec --gel : « convert » rejoué au jour du gel')
    args = ap.parse_args()
    if args.gel and not args.horloge:
        ap.error('--horloge est demandé avec --gel')
    gel = Gel(args.gel) if args.gel else None
    rnd = random.Random(args.graine)
    racine = Path(tempfile.mkdtemp(prefix='gnss-ppp-'))
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
        if args.valgrind else []
    caster = Caster()
    try:
        oracle = str(Path(args.oracle).resolve())
        sim = racine / 'gnss-sim'
        sim.symlink_to(str(Path(args.gnss_sim).resolve()) if args.gnss_sim else oracle)
        banc = Banc(oracle, str(Path(args.c).resolve()), vg, racine, caster=caster, gel=gel,
                    horloge=args.horloge and str(Path(args.horloge).resolve()))
        rtcm_record = None
        for k in range(args.jeux):
            base, rover, duree = paire(sim, racine, rnd, k)
            if gel and not gel.enregistrer:
                entrees_du_releve([base, rover])
                for j in (base, rover):     # orbites IGS SSR dans la disposition du Rust, que ces commandes ne lisent pas
                    (j / 'sim.rtcm').write_bytes(igs.trames((j / 'sim.rtcm').read_bytes(), retour=True))
            atx = cs.antex(racine / f'atx{k}', rnd)
            cas_convert(banc, rnd, base / 'sim.rtcm', racine)
            cas_ppk(banc, rnd, base, rover, duree, atx)
            if rtcm_record is None:
                rtcm_record = racine / 'record.rtcm'
                shutil.copy(base / 'sim.rtcm', rtcm_record)
            shutil.rmtree(base, ignore_errors=True)
            shutil.rmtree(rover, ignore_errors=True)
            print(f'jeu {k} : {banc.cas} cas, {banc.ecarts} écarts', flush=True)
        n0 = banc.cas
        if rtcm_record is not None:
            for _ in range(args.records):
                cas_record(banc, rnd, caster, rtcm_record)
            cas_record_erreurs(banc, caster)
        print(f'record : {banc.cas - n0} cas, {banc.ecarts} écarts au total', flush=True)
        defauts = gel.fin() if gel else []
        for x in defauts:
            print('DÉFAUT ' + x)
        print(f'TOTAL : {args.jeux} jeux, {banc.cas} lancements de mh-ppp, {banc.ecarts} écarts')
        sys.exit(1 if banc.ecarts or defauts else 0)
    finally:
        caster.close()
        shutil.rmtree(racine, ignore_errors=True)


if __name__ == '__main__':
    socket.setdefaulttimeout(None)
    main()
