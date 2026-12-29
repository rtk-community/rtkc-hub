#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Publication SSR combinée du hub (src/ssr_service.c), de bout en bout et sans le Rust : ce qui sort est relu octet
par octet et comparé à des positions et des horloges de satellites calculées à part (tools/ssr_independant.py).

Le vrai service tourne à une heure fixée (tools/conduite_ssr.c) ; un faux caster sur 127.0.0.1 lui donne des sources
fabriquées et reçoit sa publication ; base PostgreSQL jetable. Scénarios : une source seule, bascule et retour,
corrections périmées, source trop lente, silence général, moyenne pondérée de plusieurs groupes, source aberrante écartée, changement
d'éphéméride, publication refusée puis acceptée. Comparaison : la position et l'horloge que tirerait un récepteur du
message publié, contre celles tirées des corrections envoyées, à TOL_ORBITE et TOL_HORLOGE près (arrondi des champs).

  tools/base_jetable.sh python3 -I tools/essai_ssr_combine.py --conduite build/conduite-ssr-san --hubctl build/mh-hubctl-san

--mutants : le service est reconstruit avec une faute volontaire (MUTANTS), l'une après l'autre ; chacune doit être vue.
--compilateur donne la commande de compilation, --objets les objets et bibliothèques de l'édition de liens.
GLONASS et les biais de phase ne sont pas couverts.
"""
import argparse
import math
import os
import random
import shlex
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_premier_mdp as socle  # noqa: E402
import ssr_independant as si  # noqa: E402
from rust_fige import migrer_c  # noqa: E402

T0 = 1793440830                 # 2026-10-31T10:00:30Z
TOL_ORBITE = 6e-4               # m : pas de 0,4 mm le long et en travers, des deux côtés
TOL_HORLOGE = 2e-4              # m
TOL_BIAIS = 5.01e-3             # m : la moitié du pas
FOURNISSEUR, SOLUTION = 4321, 7
# Âges à partir desquels une correction n'est plus combinée : 60 s et 120 s moins les 10 s de l'état calculé d'avance.
AGE_HORLOGE, AGE_ORBITE = 50, 110
GPS = [f'G{n:02d}' for n in (1, 3, 5, 9, 14, 22, 30, 32)]
GAL = [f'E{n:02d}' for n in (2, 4, 11, 25, 36)]
TOUS = GPS + GAL
SORTIE = 'COMBI0'


class Echec(Exception):
    pass


# ------------------------------------------------------------------ faux caster

class Caster:
    """GET : flux gardé ouvert, où l'essai écrit. POST : octets reçus notés (transfert par blocs), ou refus."""

    def __init__(self):
        self.verrou = threading.Condition()
        self.flux, self.recu, self.refuser = {}, bytearray(), False
        self.s = socket.create_server(('127.0.0.1', 0))
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def _servir(self, c):
        try:
            with c, c.makefile('rb') as f:
                methode, chemin = f.readline().decode().split()[:2]
                while f.readline().strip():
                    pass
                mp = chemin.lstrip('/')
                if methode == 'GET':
                    c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n\r\n')
                    with self.verrou:
                        self.flux[mp] = c
                        self.verrou.notify_all()
                    f.read()
                    return
                if mp != SORTIE or self.refuser:
                    c.sendall(b'HTTP/1.1 401 Unauthorized\r\n\r\n')
                    return
                c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n')
                while (n := int(f.readline().strip() or b'0', 16)):
                    d = f.read(n)
                    f.read(2)
                    with self.verrou:
                        self.recu += d
                        self.verrou.notify_all()
        except (OSError, ValueError):
            pass

    def attendre(self, cond, quoi):
        with self.verrou:
            if not self.verrou.wait_for(cond, 20):
                raise Echec(f'faux caster : {quoi} attendu en vain')

    def fermer(self):
        self.s.close()
        with self.verrou:
            for c in self.flux.values():
                try:
                    c.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass


# ------------------------------------------------------------------ monde simulé

def ephemerides(sat, rnd):
    """Deux éphémérides du même satellite : la seconde, 20 minutes plus tard, décrit presque la même orbite."""
    gps = sat[0] == 'G'
    a = 5153.7 if gps else 5440.6
    base = T0 - int(si.gps(T0)[1]) % 240 - 480
    c = {'idot': rnd.randint(-900, 900), 'crs': rnd.randint(-3000, 3000), 'dn': rnd.randint(9000, 15000),
         'm0': rnd.randint(-2 ** 31, 2 ** 31 - 1), 'cuc': rnd.randint(-3000, 3000), 'e': rnd.randint(2 ** 22, 2 ** 26),
         'cus': rnd.randint(-3000, 3000), 'ra': int((a + rnd.uniform(-.5, .5)) * 2 ** 19), 'cic': rnd.randint(-90, 90),
         'om0': rnd.randint(-2 ** 31, 2 ** 31 - 1), 'cis': rnd.randint(-90, 90), 'crc': rnd.randint(5000, 9000),
         'i0': int((0.305 if gps else 0.311) * 2 ** 31), 'w': rnd.randint(-2 ** 31, 2 ** 31 - 1),
         'omdot': rnd.randint(-25000, -20000), 'af0': rnd.randint(-2 ** 20, 2 ** 20), 'af1': rnd.randint(-90, 90), 'af2': 0}
    e1 = si.Ephemeride(sat, base, rnd.randint(1, 100), **c)
    dt, v = 1200, e1._v
    n = (math.sqrt(si.MU[sat[0]] / v('ra') ** 6) + v('dn')) / math.pi
    d = dict(c)
    d['m0'] = (c['m0'] + round(n * dt * 2 ** 31) + rnd.randint(50, 90) + 2 ** 31) % 2 ** 32 - 2 ** 31
    d['om0'] = (c['om0'] + round(c['omdot'] * dt / 2 ** 12) + 2 ** 31) % 2 ** 32 - 2 ** 31
    d['i0'] += round(c['idot'] * dt / 2 ** 12) + 40
    d['af0'] += round(c['af1'] * dt * e1.HORLOGE[sat[0]][1] / e1.HORLOGE[sat[0]][0]) + 12
    d['crc'] += 60
    return e1, si.Ephemeride(sat, base + dt, rnd.randint(101, 255), **d)


def ephemerides_beidou(sat, rnd, toe, dt, aode):
    """Deux éphémérides BeiDou, de `toe` et `toe` + `dt` ; `aode` : les deux âges transmis."""
    g, _ = ephemerides('G' + sat[1:], rnd)
    c = {k: v * {'crs': 2, 'cuc': 4, 'cus': 4, 'cic': 4, 'cis': 4, 'crc': 2, 'af0': 4, 'af1': 128}.get(k, 1) for k, v in g.c.items()}
    c['ra'] = int(5282.6 * 2 ** 19) + rnd.randint(-2 ** 18, 2 ** 18)
    e1 = si.Ephemeride(sat, toe, si.iod_beidou(toe), aode[0], **c)
    n = (math.sqrt(si.MU['C'] / e1._v('ra') ** 6) + e1._v('dn')) / math.pi
    d = dict(c)
    d['m0'] = (c['m0'] + round(n * dt * 2 ** 31) + rnd.randint(50, 90) + 2 ** 31) % 2 ** 32 - 2 ** 31
    d['om0'] = (c['om0'] + round(c['omdot'] * dt / 2 ** 12) + 2 ** 31) % 2 ** 32 - 2 ** 31
    d['i0'] += round(c['idot'] * dt / 2 ** 12) + 40
    d['af0'] += round(c['af1'] * dt / 2 ** 17) + 48
    d['crc'] += 120
    return e1, si.Ephemeride(sat, toe + dt, si.iod_beidou(toe + dt), aode[1], **d)


class Monde:
    def __init__(self, graine, t0=T0):
        rnd = random.Random(graine)
        self.t0, self.eph = t0, {s: ephemerides(s, rnd) for s in TOUS}

    def message(self, k):
        return b''.join(e[k].message() for e in self.eph.values())

    def par_iode(self, sat, iode):
        return next((e for e in self.eph[sat] if e.iode == iode), None)

    def precis(self, sat, c, unix, t0):
        """Position (m) et horloge (m) après correction ; `c` : {'iode', 'o', 'c'} en mètres et secondes."""
        e = self.par_iode(sat, c['iode'])
        if not e:
            raise Echec(f'{sat} : éphéméride {c["iode"]} inconnue')
        p, clk = e.position(unix)
        dt, axes = unix - t0, e.repere(unix)
        d = [c['o'][k] + c['o'][k + 3] * dt for k in range(3)]
        return ([p[k] - sum(axes[j][k] * d[j] for j in range(3)) for k in range(3)],
                clk * si.C + c['c'][0] + c['c'][1] * dt + c['c'][2] * dt * dt)


class Source:
    """Corrections d'une source : tirées une fois, puis renvoyées à chaque époque avec les mêmes valeurs."""

    def __init__(self, sid, monde, graine, sats=TOUS, igs=False, udi=10, amplitude=8000):
        rnd = random.Random(graine)
        self.id, self.mp, self.monde, self.igs, self.udi = sid, f'SRC{sid}', monde, igs, udi
        self.n, self.iod = 0, 3 + sid
        self.corr = {s: {'iode': monde.eph[s][0].iode, 'o': self._tirer(rnd, amplitude), 'c': self._tirer(rnd, amplitude)[:3],
                         'b': {b: rnd.randint(-900, 900) for b in (si.SIGNAUX_RTCM['G'] if s[0] == 'G' else si.SIGNAUX_IGS[s[0]])}} for s in sats}
        self.epoque = {}

    def biais(self, sat):
        """Biais de code publiables (m) : 1M et 2X existent en RTCM, pas dans la norme IGS SSR."""
        return {g: v * .01 for g, v in self.corr[sat]['b'].items() if g in si.SIGNAUX_IGS[sat[0]]}

    @staticmethod
    def _tirer(rnd, a):
        def v(m):
            return rnd.choice((-1, 1)) * rnd.randint(m // 3, m)
        return [v(a), v(a), v(a), v(3000), v(900), v(900)]

    def message(self, unix, sats=None, parties=(0, 1, 2)):
        """Messages à l'époque `unix` ; `parties` : 0 orbites, 1 horloges, 2 biais."""
        corr = {s: c for s, c in self.corr.items() if sats is None or s in sats}
        d = si.ecrire_ssr(self.igs, unix, self.udi, self.iod, 1000 + self.id, self.id, corr)
        t = si.trames(d)
        for s in corr:
            for p in parties:
                self.epoque[s, p] = unix
        return b''.join(b'\xd3' + len(x).to_bytes(2, 'big') + x + si.crc24q(b'\xd3' + len(x).to_bytes(2, 'big') + x).to_bytes(3, 'big')
                        for i, x in enumerate(t) if i % 3 in parties)

    def precis(self, sat, unix):
        """Valeur attendue : orbite et horloge peuvent dater d'époques différentes."""
        c = self.corr[sat]
        to, tc = (self.epoque[sat, p] + si.reference(self.udi) for p in (0, 1))
        o = [v * l for v, l in zip(c['o'], si.LSB_ORBITE)]
        h = [v * l for v, l in zip(c['c'], si.LSB_HORLOGE)]
        nul = {'iode': c['iode'], 'o': [0.0] * 6, 'c': [0.0] * 3}
        return (self.monde.precis(sat, nul | {'o': o}, unix, to)[0], self.monde.precis(sat, nul | {'c': h}, unix, tc)[1])


# ------------------------------------------------------------------ banc

class Banc:
    """Un service neuf, sa base et son faux caster. Chaque tour avance l'heure de 10 s."""

    def __init__(self, a, monde, sources, eph=0, cadence=5.0, refuser=False):
        self.a, self.monde, self.sources, self.cadence = a, monde, {s.id: s for s in sources}, cadence
        self.caster = Caster()
        self.caster.refuser = refuser
        self.t, self.lu, self.vu = monde.t0, {}, 0
        q = self.sql
        q('TRUNCATE ssr_sources, ssr_source_state, ssr_source_daily, ssr_state, alerts CASCADE; DELETE FROM ssr_config;'
          "INSERT INTO ssr_state (id, status) VALUES (1, 'init');"
          'INSERT INTO ssr_config (id, enabled, output_mountpoint, output_password, update_interval_s, provider_id, solution_id)'
          f" VALUES (1, true, '{SORTIE}', 'essai', {cadence}, {FOURNISSEUR}, {SOLUTION});"
          "INSERT INTO ssr_sources (id, name, kind, mountpoint, weight, failover_group, priority) VALUES (90, 'eph', 'eph',"
          " 'EPH', 1, NULL, 1);" +
          ''.join(f"INSERT INTO ssr_sources (id, name, kind, mountpoint, weight, failover_group, priority) VALUES ({s.id},"
                  f" 'S{s.id}', 'ssr', '{s.mp}', {s.poids}, '{s.groupe}', {s.priorite});" for s in sources))
        env = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'DATABASE_URL': a.url, 'JWT_SECRET': 'x' * 40,
               'MAPI_PASSWORD': 'essai', 'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(self.caster.port), 'MH_LOG': 'error',
               'ASAN_OPTIONS': 'detect_leaks=1', 'UBSAN_OPTIONS': 'print_stacktrace=1'}
        self.p = subprocess.Popen(shlex.split(a.lanceur) + [a.conduite], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  env=env, text=True)
        try:
            self.dire(f'heure {self.t * 1000}')
            self.dire('pas')
            attendus = {'EPH'} | {s.mp for s in sources}
            self.caster.attendre(lambda: attendus <= set(self.caster.flux), 'connexion des sources')
            self.livrer(90, 'EPH', monde.message(eph))
        except BaseException:
            self.abandonner()
            raise

    def sql(self, texte):
        return socle.psql(self.a.base, 'ssr_combine', texte)

    def dire(self, ligne):
        self.p.stdin.write(ligne + '\n')
        self.p.stdin.flush()
        r = self.p.stdout.readline().split()
        if not r or r[0] != 'ok':
            raise Echec(f'« {ligne} » : {" ".join(r) or "le service est tombé"}')
        return r[1:]

    def livrer(self, sid, mp, d):
        self.caster.flux[mp].sendall(d)
        self.lu[sid] = self.lu.get(sid, 0) + len(d)
        self.dire(f'attendre {sid} {self.lu[sid]}')

    def tour(self, envois):
        """Dix secondes plus tard : `envois` {source: octets, ou None pour toutes ses corrections du moment}, puis un
        tour du service. Rend (publication relue ou None, sources combinées)."""
        self.t += 10
        self.dire(f'heure {self.t * 1000}')
        for sid, d in envois.items():
            s = self.sources[sid]
            self.livrer(sid, s.mp, s.message(self.t - 3) if d is None else d)
        octets, self.iod, actives = self.dire('pas')
        octets, self.iod = int(octets), int(self.iod)
        self.caster.attendre(lambda: len(self.caster.recu) >= octets, f'{octets} octets publiés')
        d, self.vu = bytes(self.caster.recu[self.vu:]), octets
        if d and self.a.garder:
            Path(self.a.garder, f'{time.monotonic_ns()}-{self.t}.rtcm3').write_bytes(d)
        try:
            pub = si.lire_ssr(d) if d else None
        except ValueError as e:
            raise Echec(f'publication illisible : {e}') from None
        return pub, [] if actives == '-' else [int(x) for x in actives.split(',')]

    def abandonner(self):
        self.p.kill()
        self.p.wait()
        self.caster.fermer()

    def finir(self):
        self.p.stdin.close()
        try:
            rc = self.p.wait(timeout=120)
        except subprocess.TimeoutExpired:
            self.abandonner()
            raise Echec('le service ne s\'arrête pas') from None
        self.caster.fermer()
        if rc:
            raise Echec(f'le service finit avec le code {rc}')


def exiger(cond, quoi):
    if not cond:
        raise Echec(quoi)


ECARTS = {'orbite': 0.0, 'horloge': 0.0, 'biais': 0.0, 'satellites': 0}


def juger(banc, pub, attendu, biais, iod, quoi, k_eph=0):
    """`attendu` {sat: (position, horloge en m)} ; `biais` {sat: {signal: m}}, aussi pour les
    satellites dont seuls les biais sont publiés ; `k_eph` : éphéméride de référence."""
    exiger(pub is not None, f'{quoi} : rien de publié')
    tow = int(si.gps(banc.t)[1])
    # Intervalle annoncé : le plus proche dans la table de la norme.
    annonce = min(si.PAS_UDI, key=lambda x: abs(x - banc.cadence))
    types = [e['type'] for e in pub['entetes']]
    voulus = [t for s, t in (('G', 23), ('G', 25), ('E', 63), ('E', 65), ('C', 103), ('C', 105)) if any(x[0] == s for x in attendu)]
    exiger(sorted(types) == sorted(voulus), f'{quoi} : messages {types}, attendus {voulus}')
    for i, e in enumerate(pub['entetes']):
        vu = (e['tow'], e['udi'], e['iod'], e['fournisseur'], e['solution'], e.get('crs', 0))
        exiger(vu == (tow, annonce, iod, FOURNISSEUR, SOLUTION, 0), f'{quoi} : en-tête {e}, IOD {iod} et heure {tow} attendus')
    for genre, champ, voulu in (('corrections', 'c', attendu), ('biais', 'b', biais)):
        vus = {s for s, c in pub['sats'].items() if champ in c}
        exiger(vus == set(voulu), f'{quoi} : {genre}, satellites en trop {sorted(vus - set(voulu))}, absents {sorted(set(voulu) - vus)}')
    eb = 0.0
    for s, voulu in biais.items():
        b = pub['sats'][s]['b']
        exiger(set(b) == set(voulu), f'{quoi} : {s}, signaux des biais {sorted(b)}')
        eb = max(eb, *(abs(b[g] - v) for g, v in voulu.items()))
        exiger(eb <= TOL_BIAIS, f'{quoi} : {s}, biais de code à {eb:.3f} m de l\'attendu')
    for s, (pos, clk) in attendu.items():
        c = pub['sats'][s]
        exiger(c['iode'] == banc.monde.eph[s][k_eph].iode, f'{quoi} : {s}, éphéméride {c["iode"]} de référence')
        p, h = banc.monde.precis(s, c, banc.t, banc.t + si.reference(annonce))
        eo, eh = math.dist(p, pos), abs(h - clk)
        exiger(eo < TOL_ORBITE and eh < TOL_HORLOGE, f'{quoi} : {s} à {eo:.4f} m en orbite et {eh:.4f} m en horloge de l\'attendu')
        for n, v in (('orbite', eo), ('horloge', eh), ('biais', eb)):
            ECARTS[n] = max(ECARTS[n], v)
        ECARTS['satellites'] += 1


def seule(src, t, sats=None):
    """Attendu quand une seule source est combinée."""
    sats = sats or list(src.corr)
    return ({s: src.precis(s, t) for s in sats}, {s: src.biais(s) for s in sats})


def source(sid, monde, groupe, priorite=1, poids=1.0, **k):
    s = Source(sid, monde, 100 + sid, **k)
    s.groupe, s.priorite, s.poids = groupe, priorite, poids
    return s


def etat(b):
    return b.sql('SELECT status FROM ssr_state WHERE id = 1')


# ------------------------------------------------------------------ scénarios

def sc_bascule(a):
    """Une source seule, silence de la première, retour, puis silence des deux."""
    m = Monde(1)
    s1 = source(1, m, 'igs', 1)
    s2 = source(2, m, 'igs', 2, sats=[s for s in TOUS if s != 'E04'], igs=True, udi=5)
    b = Banc(a, m, [s1, s2])
    alerte = "SELECT count(*) FROM alerts WHERE key = 'ssr:failover:igs' AND resolved_at IS NULL"
    try:
        def voir(envois, src, iod, quoi):
            pub, act = b.tour(envois)
            exiger(act == [src.id], f'{quoi} : sources combinées {act}, attendue {src.id}')
            juger(b, pub, *seule(src, b.t), iod, quoi)
        voir({1: None, 2: None}, s1, 2, 'deux sources, la première est prise')
        voir({1: None, 2: None}, s1, 2, 'tour suivant')
        voir({2: None}, s1, 2, 'première muette depuis 10 s')
        voir({2: None}, s1, 2, 'première muette depuis 20 s')
        voir({2: None}, s2, 3, 'première muette depuis 30 s : bascule')
        exiger(b.sql(alerte) == '0', 'alerte de bascule dès le premier relevé')
        voir({2: None}, s2, 3, 'première muette depuis 40 s')
        exiger(b.sql(alerte) == '1', 'pas d\'alerte de bascule au second relevé')
        voir({1: None, 2: None}, s1, 4, 'retour de la première')
        exiger(b.sql(alerte) == '0', 'alerte de bascule restée ouverte après le retour')
        exiger(etat(b) == 'publishing', f'état « {etat(b)} » pendant la publication')
        for k in (10, 20):
            voir({}, s1, 4, f'tout est muet depuis {k} s')
        pub, act = b.tour({})
        exiger(pub is None and not act, 'publication alors que tout est muet depuis 30 s')
        exiger(etat(b) == 'waiting', f'état « {etat(b)} » quand tout est muet')
        b.finir()
    except BaseException:
        b.abandonner()
        raise


def sc_perimees(a):
    """Horloges figées pendant que les orbites arrivent encore : un satellite, puis une source, puis tout."""
    m = Monde(2)
    s1, s2 = source(1, m, 'igs', 1), source(2, m, 'igs', 2)
    b = Banc(a, m, [s1, s2])
    try:
        pub, act = b.tour({1: None, 2: None})
        juger(b, pub, *seule(s1, b.t), 2, 'départ')
        reste = [s for s in TOUS if s not in ('G05', 'E11')]

        def bonne(k):
            return 10 * k + 3 <= AGE_HORLOGE    # âge au tour k d'une horloge figée au départ
        for k in range(1, 8):
            t = b.t + 7
            pub, act = b.tour({1: s1.message(t, parties=(0, 2)) + s1.message(t, reste, (1,)), 2: None})
            sats, iod = (TOUS, 2) if bonne(k) else (reste, 3)
            exiger(act == [1], f'horloge de deux satellites figée, tour {k} : sources {act}')
            juger(b, pub, *biais_de(s1, b.t, sats, TOUS), iod, f'horloge de deux satellites figée, tour {k}')
        # Une source dont les horloges se figent est quittée sans un seul envoi manqué.
        for k in range(1, 8):
            pub, act = b.tour({1: s1.message(b.t + 7, parties=(0, 2)), 2: None})
            quoi = f'horloges de la première figées, tour {k}'
            exiger(act == [1 if bonne(k) else 2], f'{quoi} : sources {act}')
            if bonne(k):
                juger(b, pub, *biais_de(s1, b.t, reste, TOUS), 3, quoi)
            else:
                juger(b, pub, *seule(s2, b.t), 4, quoi)
        for k in range(1, 8):
            pub, act = b.tour({1: s1.message(b.t + 7, parties=(0, 2)), 2: s2.message(b.t + 7, parties=(0, 2))})
            exiger((pub is not None) == bonne(k), f'toutes les horloges figées, tour {k} : publié {pub is not None}')
        exiger(not act and etat(b) == 'waiting', f'horloges toutes périmées : sources {act}, état « {etat(b)} »')
        pub, act = b.tour({1: None, 2: None})
        exiger(act == [1], f'reprise après une vraie péremption : sources {act}')
        # Les orbites se figent, les horloges arrivent encore.
        for k in range(1, 13):
            pub, act = b.tour({1: s1.message(b.t + 7, parties=(1, 2)), 2: None})
            src = s1 if 10 * k + 3 <= AGE_ORBITE else s2
            exiger(act == [src.id], f'orbites de la première figées, tour {k} : sources {act}')
            juger(b, pub, *seule(src, b.t), 4, f'orbites de la première figées, tour {k}')
        b.finir()
    except BaseException:
        b.abandonner()
        raise


def sc_lente(a):
    """Une source dont les horloges n'arrivent qu'une fois par minute : quittée une fois, pas d'aller-retour, puis
    reprise après une minute de bonne cadence. Aucun envoi ne manque."""
    m = Monde(6)
    s1, s2 = source(1, m, 'igs', 1), source(2, m, 'igs', 2)
    b = Banc(a, m, [s1, s2])
    try:
        vues = []
        for k in range(32):
            lente = 0 < k < 24 and k % 6    # horloge envoyée aux tours 0, 6, 12, 18, puis à chaque tour
            pub, act = b.tour({1: s1.message(b.t + 7, parties=(0, 2)) if lente else None, 2: None})
            exiger(len(act) == 1, f'source lente, tour {k} : sources {act}')
            juger(b, pub, *seule(b.sources[act[0]], b.t), 2, f'source lente, tour {k}')
            vues.append(act[0])
        # Dernière horloge trop vieille au tour 23 : une minute plus tard, tour 29.
        exiger(vues == [1] * 5 + [2] * 24 + [1] * 3, f'source lente : sources {vues}')
        b.finir()
    except BaseException:
        b.abandonner()
        raise


def biais_de(src, t, sats, sats_biais):
    att, _ = seule(src, t, sats)
    return att, {s: src.biais(s) for s in sats_biais}


def moyenne(sources, t, decal, sats, ecartees=()):
    """Moyenne pondérée calculée à part ; `decal` {source: {constellation: m}} : décalage d'horloge que l'essai a mis."""
    pos, bia = {}, {}
    for s in sats:
        v = [(x.poids, x, *x.precis(s, t)) for x in sources if s in x.corr and x.poids > 0 and (x.id, s) not in ecartees]
        w = sum(x[0] for x in v)
        tot = sum(x.poids for x in sources)
        moyen = sum(x.poids * decal[x.id][s[0]] for x in sources) / tot
        pos[s] = ([sum(p * q[k] for p, _, q, _ in v) / w for k in range(3)],
                  sum(p * (h - decal[x.id][s[0]] + moyen) for p, x, _, h in v) / w)
        vb = [x for x in sources if s in x.corr and x.poids > 0]
        bia[s] = {g: sum(x.poids * x.biais(s)[g] for x in vb) / sum(x.poids for x in vb) for g in vb[0].biais(s)}
    return pos, bia


def copier(cible, modele, rnd, decal, ecart=300):
    """Corrections de `cible` proches de celles de `modele`, horloge décalée d'une constante par constellation."""
    for s, c in cible.corr.items():
        r = modele.corr[s]
        c['o'] = [r['o'][k] + rnd.randint(-ecart, ecart) for k in range(3)] + r['o'][3:]
        c['c'] = [r['c'][0] + round(decal[s[0]] / 1e-4)] + r['c'][1:]
        c['b'] = {g: v + rnd.randint(-40, 40) for g, v in r['b'].items()}


def sc_moyenne(a):
    """Trois groupes de poids 1, 3 et 2, et un quatrième de poids nul, comparé seulement."""
    m, rnd = Monde(3), random.Random(33)
    decal = {1: {'G': 0.0, 'E': 0.0}, 2: {'G': 5.0, 'E': -3.0}, 3: {'G': -1.5, 'E': 2.25}, 4: {'G': 30.0, 'E': 8.0}}
    s1 = source(1, m, 'a', sats=[s for s in TOUS if s != 'G22'])
    s2 = source(2, m, 'b', poids=3.0, igs=True)
    s3 = source(3, m, 'c', poids=2.0, sats=[s for s in TOUS if s not in ('G22', 'E36')])
    s4 = source(4, m, 'd', poids=0.0)
    copier(s1, s2, rnd, {k: -v for k, v in decal[2].items()})
    copier(s3, s2, rnd, {k: v - decal[2][k] for k, v in decal[3].items()})
    copier(s4, s2, rnd, {k: v - decal[2][k] for k, v in decal[4].items()}, 9000)
    poids = [s1, s2, s3]
    b = Banc(a, m, [s1, s2, s3, s4])
    tous = {1: None, 2: None, 3: None, 4: None}
    try:
        pub, act = b.tour(tous)
        exiger(act == [1, 2, 3, 4], f'quatre groupes : sources {act}')
        juger(b, pub, *moyenne(poids, b.t, decal, TOUS), 2, 'moyenne pondérée')
        # Une source s'écarte pour trois satellites : orbite de l'un, horloge d'un autre, orbite d'un Galileo.
        s1.corr['G03']['o'][1] += 7500
        s3.corr['G09']['c'][0] += 9000
        s1.corr['E25']['o'][0] -= 25000
        pub, act = b.tour(tous)
        juger(b, pub, *moyenne(poids, b.t, decal, TOUS, {(1, 'G03'), (3, 'G09'), (1, 'E25')}), 2, 'source aberrante écartée')
        rejets = b.sql("SELECT string_agg(n_rejected::text, ',' ORDER BY source_id) FROM ssr_source_state WHERE source_id < 5")
        exiger(rejets == '2,0,1,0', f'rejets relevés par source : {rejets}')
        # Une source d'un groupe se tait : les autres continuent sans elle.
        for _ in range(3):
            pub, act = b.tour({1: None, 3: None, 4: None})
        exiger(act == [1, 3, 4], f'un groupe muet : sources {act}')
        s1.corr['G03']['o'][1] -= 7500
        s1.corr['E25']['o'][0] += 25000
        s3.corr['G09']['c'][0] -= 9000
        pub, act = b.tour({1: None, 3: None, 4: None})
        # G22 n'était suivi que par la source muette, et celle de poids nul ne suffit pas.
        juger(b, pub, *moyenne([s1, s3], b.t, decal, [s for s in TOUS if s != 'G22']), 3, 'un groupe muet')
        b.finir()
    except BaseException:
        b.abandonner()
        raise


def sc_ephemeride(a):
    """La source garde l'ancienne éphéméride, le hub publie sur la nouvelle : même satellite au même endroit."""
    m = Monde(4)
    s1 = source(1, m, 'igs')
    s1.corr['G30']['iode'] = 0     # éphéméride que personne n'a envoyée
    vus = [s for s in TOUS if s != 'G30']
    b = Banc(a, m, [s1], cadence=10.0)
    try:
        pub, act = b.tour({1: None})
        juger(b, pub, *biais_de(s1, b.t, vus, TOUS), 2, 'première éphéméride')
        b.livrer(90, 'EPH', m.message(1))
        b.t += 600
        pub, act = b.tour({1: None})
        juger(b, pub, *biais_de(s1, b.t, vus, TOUS), 2, 'nouvelle éphéméride, source encore sur l\'ancienne', 1)
        for s in vus:
            s1.corr[s]['iode'] = m.eph[s][1].iode
        pub, act = b.tour({1: None})
        juger(b, pub, *biais_de(s1, b.t, vus, TOUS), 2, 'source passée à la nouvelle éphéméride', 1)
        b.finir()
    except BaseException:
        b.abandonner()
        raise


def sc_beidou(a):
    """BeiDou : la norme désigne l'éphéméride par son heure de référence. L'âge transmis par le satellite est le même d'une
    heure à l'autre, et peut valoir par hasard le numéro d'une autre éphéméride."""
    heure = T0 - 7 * 3600 - 30 - 4        # 03:00:00 BDT, numéro 15
    m, rnd = Monde(8, heure + 600), random.Random(88)
    exiger(si.iod_beidou(heure) == 15, f'heure mal choisie : numéro {si.iod_beidou(heure)}')
    m.eph = {'C21': ephemerides_beidou('C21', rnd, heure, 3600, (1, 1)),
             'C34': ephemerides_beidou('C34', rnd, heure, 3600, (1, 15)),
             # Heure de référence que le numéro de la norme ne sait pas dire.
             'C40': ephemerides_beidou('C40', rnd, heure, 3600 + 368, (1, 1))}
    sats = list(m.eph)
    s1 = source(1, m, 'igs', sats=sats)
    b = Banc(a, m, [s1])
    try:
        for k in range(2):
            pub, act = b.tour({1: None})
            juger(b, pub, *seule(s1, b.t), 2, f'BeiDou, première éphéméride, tour {k}')
        b.livrer(90, 'EPH', m.message(1))
        b.t += 2600
        pub, act = b.tour({1: None})
        att, bia = seule(s1, b.t)
        att.pop('C40')
        juger(b, pub, att, bia, 2, 'BeiDou, nouvelle éphéméride, source encore sur l\'ancienne', 1)
        for s in ('C21', 'C34'):
            s1.corr[s]['iode'] = m.eph[s][1].iode
        pub, act = b.tour({1: None})
        att, bia = seule(s1, b.t)
        att.pop('C40')
        juger(b, pub, att, bia, 2, 'BeiDou, source passée à la nouvelle éphéméride', 1)
        # Un numéro qui ne désigne aucune éphéméride reçue : le satellite n'est pas publié, même si l'âge transmis a cette valeur.
        s1.corr['C21']['iode'] = 1
        pub, act = b.tour({1: None})
        juger(b, pub, *biais_de(s1, b.t, ['C34'], sats), 3, 'BeiDou, numéro inconnu', 1)
        b.finir()
    except BaseException:
        b.abandonner()
        raise


def sc_cadence(a):
    """Corrections qui varient vite, à des cadences que la norme traite à part (1 s) ou n'a pas dans sa table (7 s) : le
    récepteur, qui ne connaît que l'intervalle annoncé, doit retomber sur la bonne valeur."""
    m = Monde(7)
    for cadence, udi in ((1.0, 1), (7.0, 10), (10.0, 1)):
        s1 = source(1, m, 'igs', udi=udi)
        b = Banc(a, m, [s1], cadence=cadence)
        try:
            for _ in range(2):
                pub, act = b.tour({1: None})
                juger(b, pub, *seule(s1, b.t), 2, f'cadence de {cadence:.0f} s, source à {udi} s')
            b.finir()
        except BaseException:
            b.abandonner()
            raise


def sc_refus(a):
    """Le caster refuse la publication, puis l'accepte."""
    m = Monde(5)
    s1 = source(1, m, 'igs')
    b = Banc(a, m, [s1], refuser=True)
    alerte = "SELECT count(*) FROM alerts WHERE key = 'ssr:publish' AND resolved_at IS NULL"
    try:
        pub, _ = b.tour({1: None})
        exiger(pub is None and etat(b) == 'error' and b.sql(alerte) == '1', f'publication refusée : état « {etat(b)} »')
        b.caster.refuser = False
        pub, _ = b.tour({1: None})
        juger(b, pub, *seule(s1, b.t), 2, 'publication acceptée après un refus')
        exiger(etat(b) == 'publishing' and b.sql(alerte) == '0', f'alerte ou état « {etat(b)} » restés après le refus')
        b.finir()
    except BaseException:
        b.abandonner()
        raise


SCENARIOS = {'bascule': sc_bascule, 'perimees': sc_perimees, 'lente': sc_lente, 'moyenne': sc_moyenne, 'ephemeride': sc_ephemeride, 'beidou': sc_beidou, 'cadence': sc_cadence, 'refus': sc_refus}


# ------------------------------------------------------------------ fautes volontaires

CB, SS, SV = '../../c_port/engine/src/ge_combine.c', '../../c_port/engine/src/ge_ssr.c', 'src/ssr_service.c'
CX = 'src/choix_ssr.h'
SIGNE_LU = (SS, 'st.pos[k] -= er[k]', 'st.pos[k] += er[k]')
SIGNE_ECRIT = (CB, 'ge_sub(brdc->pos, precise->pos, dd);', 'ge_sub(precise->pos, brdc->pos, dd);')
MUTANTS = {
    'signe des orbites lues inversé': [SIGNE_LU],
    'signe des orbites publiées inversé': [SIGNE_ECRIT],
    'les deux signes d\'orbite inversés': [SIGNE_LU, SIGNE_ECRIT],
    'les deux signes d\'horloge inversés': [(SS, 'st.clk += dclk / GC_C;', 'st.clk -= dclk / GC_C;'),
                                             (CB, '(precise->clk - brdc->clk) * GC_C', '(brdc->clk - precise->clk) * GC_C')],
    'numéro de satellite décalé': [(CB, 'oc[n].orbit = (gc_orbit_corr){s->sat.prn,', 'oc[n].orbit = (gc_orbit_corr){(uint8_t)(s->sat.prn % 32 + 1),')],
    'âge BeiDou publié comme numéro d\'éphéméride': [(CB, '.orbit = (gc_orbit_corr){s->sat.prn, iod[0],', '.orbit = (gc_orbit_corr){s->sat.prn, s->iode & 0xff,')],
    'âge BeiDou accepté comme numéro d\'éphéméride': [(SS, 'igs ? ge_ssr_igs_iod(e, c) : ge_ssr_iod_candidates(e, c)', 'ge_ssr_iod_candidates(e, c)')],
    'horloge du satellite voisin': [(CB, 'oc[n].clock = (gc_clock_corr){s->sat.prn, dcc,', 'oc[n].clock = (gc_clock_corr){s->sat.prn, n ? oc[n - 1].clock.c0 : dcc,')],
    'source muette gardée': [(CX, 'now_ms - s->last_rx_ms < 30000;', 'now_ms - s->last_rx_ms < 3000000;')],
    'première source jamais reprise': [(SV, 'if (lt != lb ? lb : t->src.priority < b->src.priority || (t->src.priority == b->src.priority && t->src.id < b->src.id))\n\t\t\tord[k] = t;',
                                         'if (t->src.priority > b->src.priority)\n\t\t\tord[k] = t;')],
    'source aux horloges périmées gardée': [(CX, 's->has_age_clock && fabs(s->age_clock_s) <= maximum', 's->has_age_clock && maximum > 0.0')],
    'source quittée après le moteur': [(CX, 's->n_sats > 0 && horloge_recente(s, ge_combine_max_age(o->max_age_clock_s))', 's->n_sats > 0 && horloge_recente(s, o->max_age_clock_s)'),
                                       (CX, '!horloge_recente(s, ge_combine_max_age(o->max_age_clock_s))', 'false')],
    'source aux orbites périmées gardée': [(CX, 'ge_combine_max_age(o->max_age_orbit_s)', '1e9')],
    'source lente reprise aussitôt': [(SV, 'now_ms - t->lente_ms < 60000', 'false')],
    'horloge périmée d\'un satellite gardée': [(SS, 'fabs(ge_epoch_diff(t, clock->s.epoch)) > s->opts.max_age_clock_s', 'false')],
    'milieu de l\'intervalle oublié à la lecture': [(SS, 'o->half_interval = true;', 'o->half_interval = false;')],
    'milieu de l\'intervalle oublié à la publication': [(CB, 'double half = gc_ssr_reference_offset_s(gc_update_interval_index(cfg->update_interval_s));', 'double half = 0.0;')],
    'demi-intervalle à la cadence de 1 s': [(SS, 'gc_ssr_reference_offset_s(h->update_interval)', 'udi / 2.0')],
    'intervalle réglé au lieu de l\'intervalle annoncé': [(CB, 'gc_ssr_reference_offset_s(gc_update_interval_index(cfg->update_interval_s))', 'cfg->update_interval_s / 2.0')],
    'poids ignorés': [(CB, 'o->st.clk * GC_C - of, in[p].weight};', 'o->st.clk * GC_C - of, in[p].weight > 0.0 ? 1.0 : 0.0};')],
    'source aberrante gardée': [(CB, 'if (wv > 1.0) {', 'if (wv > 1e9) {')],
    'décalage d\'horloge des sources ignoré': [(CB, 'OFF(p, sy) += devs[nd / 2];', 'OFF(p, sy) += 0.0;')],
    'signe des biais de code inversé': [(CB, 'na, b->v, in[p].weight};', 'na, -b->v, in[p].weight};')],
    'IOD SSR figé': [(SV, 'iod->iod = (uint8_t)(iod->iod % 15 + 1);', 'iod->iod = 2;')],
}


def fabriquer(a, dossier, fautes):
    """Service lié avec les fichiers fautifs à la place des vrais."""
    par_fichier = {}
    for f, avant, apres in fautes:
        t = par_fichier.get(f) or Path(f).read_text()
        exiger(t.count(avant) == 1, f'faute impossible à placer dans {f} : « {avant} »')
        par_fichier[f] = t.replace(avant, apres)
    shutil.rmtree(dossier, ignore_errors=True)
    dossier.mkdir()
    for f, t in par_fichier.items():
        (dossier / Path(f).name).write_text(t)
    # Un en-tête fautif : relire ssr_service.c, copié à côté de lui, donc servi par lui.
    if CX in par_fichier and SV not in par_fichier:
        shutil.copy(SV, dossier)
    objets = []
    for c in sorted(dossier.glob('*.c')):
        objets.append(str(c.with_suffix('.o')))
        subprocess.run(shlex.split(a.compilateur) + ['-I../../c_port/engine/src', '-c', str(c), '-o', objets[-1]], check=True)
    noms = {Path(o).name for o in objets}
    prog = str(dossier / 'conduite')
    reste = [o for o in shlex.split(a.objets) if Path(o).name not in noms]
    subprocess.run(shlex.split(a.compilateur) + objets + reste + ['-o', prog], check=True)
    return prog


def jouer(a):
    for nom, f in SCENARIOS.items():
        try:
            f(a)
        except Echec as e:
            return f'{nom} : {e}'
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--conduite', required=True)
    ap.add_argument('--hubctl', required=True)
    ap.add_argument('--lanceur', default='', help='programme qui lance le service (valgrind…)')
    ap.add_argument('--garder', help='dossier où garder chaque envoi publié (tools/controle_rtklib_ssr.py)')
    ap.add_argument('--mutants', action='store_true')
    ap.add_argument('--compilateur', default='')
    ap.add_argument('--objets', default='')
    a = ap.parse_args()
    a.base = os.environ['MH_PUB_DB_URL']
    a.url = a.base.replace('/postgres?', '/ssr_combine?')
    socle.psql(a.base, 'postgres', 'CREATE DATABASE ssr_combine')
    migrer_c(a.url, a.hubctl)
    t = time.monotonic()
    e = jouer(a)
    if e:
        print(f'ÉCHEC {e}')
        return 1
    print(f'essai_ssr_combine : {len(SCENARIOS)} scénarios, {ECARTS["satellites"]} satellites publiés relus ; écarts au plus '
          f'{ECARTS["orbite"] * 1e3:.2f} mm en orbite, {ECARTS["horloge"] * 1e3:.2f} mm en horloge, {ECARTS["biais"] * 1e3:.1f} mm '
          f'en biais de code ({time.monotonic() - t:.0f} s)', flush=True)
    if not a.mutants:
        return 0
    rates = 0
    with tempfile.TemporaryDirectory(prefix='ssr-mutants-') as d:
        # Témoin : le service reconstruit sans faute réussit, sinon une faute serait « vue » pour une autre raison.
        a.conduite = fabriquer(a, Path(d) / 'm', [(f, x, x) for f, x, _ in (SIGNE_LU, SIGNE_ECRIT)])
        e = jouer(a)
        if e:
            print(f'ÉCHEC du témoin sans faute : {e}')
            return 1
        for nom, fautes in MUTANTS.items():
            a.conduite = fabriquer(a, Path(d) / 'm', fautes)
            e = jouer(a)
            rates += e is None
            print(f'{"vue   " if e else "RATÉE "}{nom}{" → " + e if e else ""}', flush=True)
    print(f'fautes volontaires : {len(MUTANTS) - rates}/{len(MUTANTS)} vues')
    return 1 if rates else 0


if __name__ == '__main__':
    sys.exit(main())
