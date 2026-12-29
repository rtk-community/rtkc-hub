# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Trames SSR et éphémérides écrites, relues et calculées SANS le codec ni le moteur du hub, pour juger ce qu'il
publie (tools/essai_ssr_combine.py). Écrit d'après les formats publics : RTCM 10403.3 (1019, 1042, 1046, 1057, 1058, 1059),
IGS SSR v1.00 (message 4076), IS-GPS-200 § 20.3.3.4.3 et BDS-SIS-ICD-2.1 § 5.2.4 (position d'un satellite d'après son éphéméride).
"""
import math

C = 299792458.0
OMEGA_TERRE = {'G': 7.2921151467e-5, 'E': 7.2921151467e-5, 'C': 7.2921150e-5}
SAUTS = 18                      # secondes intercalaires entre UTC et le temps GPS
EPOQUE_GPS = 315964800
PAS_UDI = (1, 2, 5, 10, 15, 30, 60, 120, 240, 300, 600, 900, 1800, 3600, 7200, 10800)
MU = {'G': 3.986005e14, 'E': 3.986004418e14, 'C': 3.986004418e14}
F_REL = {s: -2.0 * math.sqrt(mu) / C ** 2 for s, mu in MU.items()}
# Unités des champs SSR : radial, le long, en travers (m), leurs vitesses (m/s), horloge C0, C1, C2.
LSB_ORBITE = (1e-4, 4e-4, 4e-4, 1e-6, 4e-6, 4e-6)
LSB_HORLOGE = (1e-4, 1e-6, 2e-8)
BITS_ORBITE = (22, 20, 20, 21, 19, 19)
BITS_HORLOGE = (22, 21, 27)


def gps(unix):
    """Semaine et secondes de la semaine GPS."""
    s = unix - EPOQUE_GPS + SAUTS
    return int(s // 604800), s % 604800


def bdt(unix):
    """Semaine et secondes de la semaine BeiDou."""
    s, t = gps(unix - 14)
    return s - 1356, t


def iod_beidou(unix_toe):
    """Numéro d'éphéméride BeiDou de la norme IGS SSR v1.00, IDF012 : toe/720 modulo 240, toe en temps BeiDou."""
    return int(bdt(unix_toe)[1]) // 720 % 240


# Indices des signaux dans les biais (RTCM DF380, IGS SSR IDF024) : ceux que l'essai emploie.
SIGNAUX_RTCM = {'G': {'1C': 0, '1M': 4, '1W': 2, '2C': 5, '2W': 11, '2X': 9}}
SIGNAUX_IGS = {'G': {'1C': 0, '1W': 2, '2C': 5, '2W': 11}, 'E': {'1C': 2, '5Q': 6}, 'C': {'2I': 0, '6I': 3}}


def reference(udi):
    """Instant de référence des corrections, en secondes après l'époque du message : la moitié de l'intervalle annoncé,
    et l'époque elle-même pour l'indice 0, 1 s (RTCM DF391, IGS SSR IDF013)."""
    return 0.0 if PAS_UDI.index(udi) == 0 else udi / 2


# ------------------------------------------------------------------ bits et trames

class Ecrire:
    def __init__(self):
        self.v, self.n = 0, 0

    def u(self, x, n):
        assert 0 <= x < 1 << n, (x, n)
        self.v, self.n = self.v << n | x, self.n + n
        return self

    def s(self, x, n):
        assert -(1 << n - 1) <= x < 1 << n - 1, (x, n)
        return self.u(x & (1 << n) - 1, n)

    def trame(self):
        reste = -self.n % 8
        corps = (self.v << reste).to_bytes((self.n + reste) // 8, 'big')
        d = b'\xd3' + len(corps).to_bytes(2, 'big') + corps
        return d + crc24q(d).to_bytes(3, 'big')


class Lire:
    def __init__(self, corps):
        self.v, self.total, self.i = int.from_bytes(corps, 'big'), 8 * len(corps), 0

    def u(self, n):
        self.i += n
        if self.i > self.total:
            raise ValueError('message trop court')
        return self.v >> self.total - self.i & (1 << n) - 1

    def s(self, n):
        x = self.u(n)
        return x - (1 << n) if x >> n - 1 else x


def crc24q(d):
    r = 0
    for o in d:
        r ^= o << 16
        for _ in range(8):
            r <<= 1
            if r & 0x1000000:
                r ^= 0x1864CFB
    return r


def trames(d):
    """Corps des trames RTCM d'un flux qui ne doit contenir que des trames entières et justes."""
    out, i = [], 0
    while i < len(d):
        if d[i] != 0xD3 or d[i + 1] & 0xFC:
            raise ValueError(f'octet {i} : pas un début de trame')
        n = int.from_bytes(d[i + 1:i + 3], 'big')
        if len(d) < i + n + 6 or crc24q(d[i:i + n + 3]) != int.from_bytes(d[i + n + 3:i + n + 6], 'big'):
            raise ValueError(f'octet {i} : trame coupée ou contrôle faux')
        out.append(d[i + 3:i + 3 + n])
        i += n + 6
    return out


# ------------------------------------------------------------------ éphémérides

# Champs d'une éphéméride : nom, échelle en puissance de deux (les angles sont en demi-cercles).
E31, E43 = 2.0 ** -31, 2.0 ** -43
ANGLES = {'idot', 'dn', 'm0', 'om0', 'i0', 'w', 'omdot'}


class Ephemeride:
    """Éphéméride GPS, Galileo ou BeiDou (satellite en orbite moyenne ou inclinée), gardée en entiers comme dans le message : la position vient de ces entiers."""

    ECHELLE = {'idot': E43, 'crs': 2.0 ** -5, 'dn': E43, 'm0': E31, 'cuc': 2.0 ** -29, 'e': 2.0 ** -33, 'cus': 2.0 ** -29,
               'ra': 2.0 ** -19, 'cic': 2.0 ** -29, 'om0': E31, 'cis': 2.0 ** -29, 'i0': E31, 'crc': 2.0 ** -5, 'w': E31, 'omdot': E43}
    HORLOGE = {'G': (E31, E43, 2.0 ** -55), 'E': (2.0 ** -34, 2.0 ** -46, 2.0 ** -59),
               'C': (2.0 ** -33, 2.0 ** -50, 2.0 ** -66)}
    ECHELLE_C = {'crs': 2.0 ** -6, 'cuc': E31, 'cus': E31, 'cic': E31, 'cis': E31, 'crc': 2.0 ** -6}

    def __init__(self, sat, unix_toe, iode, aode=0, **champs):
        """`iode` : numéro que portent les corrections SSR ; `aode` : âge transmis par BeiDou, qui n'identifie rien."""
        self.sat, self.sys, self.iode, self.aode, self.c = sat, sat[0], iode, aode, champs
        self.semaine, self.toe = (bdt if self.sys == 'C' else gps)(unix_toe)
        self.unix_toe = unix_toe

    def message(self):
        c, m, prn = self.c, Ecrire(), int(self.sat[1:])
        if self.sys == 'C':
            toe = int(self.toe) // 8
            m.u(1042, 12).u(prn, 6).u(self.semaine, 13).u(0, 4).s(c['idot'], 14).u(self.aode, 5).u(toe, 17)
            m.s(c['af2'], 11).s(c['af1'], 22).s(c['af0'], 24).u(0, 5).s(c['crs'], 18).s(c['dn'], 16).s(c['m0'], 32)
            m.s(c['cuc'], 18).u(c['e'], 32).s(c['cus'], 18).u(c['ra'], 32).u(toe, 17).s(c['cic'], 18).s(c['om0'], 32)
            m.s(c['cis'], 18).s(c['i0'], 32).s(c['crc'], 18).s(c['w'], 32).s(c['omdot'], 24).s(0, 10).s(0, 10).u(0, 1)
            return m.trame()
        if self.sys == 'G':
            m.u(1019, 12).u(prn, 6).u(self.semaine % 1024, 10).u(0, 4).u(1, 2).s(c['idot'], 14).u(self.iode, 8)
            m.u(int(self.toe) // 16, 16).s(c['af2'], 8).s(c['af1'], 16).s(c['af0'], 22).u(self.iode, 10)
            t_toe = (int(self.toe) // 16, 16)
        else:
            m.u(1046, 12).u(prn, 6).u(self.semaine - 1024, 12).u(self.iode, 10).u(100, 8).s(c['idot'], 14)
            m.u(int(self.toe) // 60, 14).s(c['af2'], 6).s(c['af1'], 21).s(c['af0'], 31)
            t_toe = (int(self.toe) // 60, 14)
        m.s(c['crs'], 16).s(c['dn'], 16).s(c['m0'], 32).s(c['cuc'], 16).u(c['e'], 32).s(c['cus'], 16).u(c['ra'], 32)
        m.u(*t_toe).s(c['cic'], 16).s(c['om0'], 32).s(c['cis'], 16).s(c['i0'], 32).s(c['crc'], 16).s(c['w'], 32)
        m.s(c['omdot'], 24)
        if self.sys == 'G':
            m.s(0, 8).u(0, 6).u(0, 1).u(0, 1)
        else:
            m.s(0, 10).s(0, 10).u(0, 2).u(0, 1).u(0, 2).u(0, 1).u(0, 2)
        return m.trame()

    def _v(self, k):
        e = self.ECHELLE_C.get(k, self.ECHELLE[k]) if self.sys == 'C' else self.ECHELLE[k]
        return self.c[k] * e * (math.pi if k in ANGLES else 1.0)

    def position(self, unix):
        """Position ECEF (m) et horloge du satellite (s, avec le terme relativiste)."""
        v, tk = self._v, unix - self.unix_toe
        a, mu = v('ra') ** 2, MU[self.sys]
        m = v('m0') + (math.sqrt(mu / a ** 3) + v('dn')) * tk
        ea = m
        for _ in range(30):
            ea = m + v('e') * math.sin(ea)
        nu = math.atan2(math.sqrt(1 - v('e') ** 2) * math.sin(ea), math.cos(ea) - v('e'))
        phi = nu + v('w')
        s2, c2 = math.sin(2 * phi), math.cos(2 * phi)
        u = phi + v('cus') * s2 + v('cuc') * c2
        r = a * (1 - v('e') * math.cos(ea)) + v('crs') * s2 + v('crc') * c2
        i = v('i0') + v('idot') * tk + v('cis') * s2 + v('cic') * c2
        om = v('om0') + (v('omdot') - OMEGA_TERRE[self.sys]) * tk - OMEGA_TERRE[self.sys] * self.toe
        x, y = r * math.cos(u), r * math.sin(u)
        p = (x * math.cos(om) - y * math.cos(i) * math.sin(om), x * math.sin(om) + y * math.cos(i) * math.cos(om),
             y * math.sin(i))
        ech = self.HORLOGE[self.sys]
        clk = sum(self.c[k] * e * tk ** n for n, (k, e) in enumerate(zip(('af0', 'af1', 'af2'), ech)))
        return p, clk + F_REL[self.sys] * v('e') * v('ra') * math.sin(ea)

    def repere(self, unix):
        """Axes radial, le long de la trajectoire, en travers (vitesse dans le repère terrestre)."""
        a, b = self.position(unix - 0.05)[0], self.position(unix + 0.05)[0]
        p = self.position(unix)[0]
        along = unitaire([(y - x) / 0.1 for x, y in zip(a, b)])
        cross = unitaire(vectoriel(p, along))
        return vectoriel(along, cross), along, cross


def unitaire(v):
    n = math.sqrt(sum(x * x for x in v))
    return [x / n for x in v]


def vectoriel(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


# ------------------------------------------------------------------ messages SSR

def tri(sats):
    return sorted(sats, key=lambda s: ('GREC'.index(s[0]), int(s[1:])))


def _entete(m, igs, sous_type, unix, udi, iod, fournisseur, solution, crs, n):
    m.u(4076, 12).u(1, 3).u(sous_type, 8) if igs else m.u(sous_type, 12)
    m.u(int(gps(unix)[1]), 20).u(PAS_UDI.index(udi), 4).u(0, 1)
    if crs and not igs:
        m.u(0, 1)
    m.u(iod, 4).u(fournisseur, 16).u(solution, 4)
    if crs and igs:
        m.u(0, 1)
    m.u(n, 6)


def ecrire_ssr(igs, unix, udi, iod, fournisseur, solution, corr):
    """Orbites, horloges et biais de code de `corr` : {sat: {'iode', 'o': 6 entiers, 'c': 3 entiers, 'b': {signal: entier}}},
    les entiers en unités des champs ; un signal sans indice dans le format est omis. GPS en messages RTCM ou IGS selon `igs`, Galileo et BeiDou toujours en IGS."""
    d = b''
    for s in 'GEC':
        sats = [x for x in tri(corr) if x[0] == s]
        g, base = igs or s != 'G', {'G': 20, 'E': 60, 'C': 100}[s]
        if not sats:
            continue
        m = Ecrire()
        _entete(m, g, base + 1 if g else 1057, unix, udi, iod, fournisseur, solution, True, len(sats))
        for x in sats:
            m.u(int(x[1:]), 6).u(corr[x]['iode'], 8)
            for v, n in zip(corr[x]['o'], BITS_ORBITE):
                m.s(v, n)
        d += m.trame()
        m = Ecrire()
        _entete(m, g, base + 2 if g else 1058, unix, udi, iod, fournisseur, solution, False, len(sats))
        for x in sats:
            m.u(int(x[1:]), 6)
            for v, n in zip(corr[x]['c'], BITS_HORLOGE):
                m.s(v, n)
        d += m.trame()
        m = Ecrire()
        _entete(m, g, base + 5 if g else 1059, unix, udi, iod, fournisseur, solution, False, len(sats))
        for x in sats:
            ind = (SIGNAUX_IGS if g else SIGNAUX_RTCM)[s]
            b = sorted((ind[sig], v) for sig, v in corr[x]['b'].items() if sig in ind)
            m.u(int(x[1:]), 6).u(len(b), 5)
            for i, v in b:
                m.u(i, 5).s(v, 14)
        d += m.trame()
    return d


def lire_ssr(d):
    """Flux publié (IGS SSR) : {'entetes': […], 'sats': {sat: {'iode', 'o' (m, m/s), 'c' (m…), 'b' {signal: m}}}}."""
    entetes, sats = [], {}
    for corps in trames(d):
        r = Lire(corps)
        if r.u(12) != 4076:
            raise ValueError('message qui n\'est pas IGS SSR')
        version, sous_type = r.u(3), r.u(8)
        s, genre = {20: 'G', 40: 'R', 60: 'E', 100: 'C'}.get(sous_type // 20 * 20), sous_type % 20
        if version != 1 or s is None or genre not in (1, 2, 3, 5):
            raise ValueError(f'message IGS SSR {sous_type} (version {version}) inattendu')
        e = {'type': sous_type, 'tow': r.u(20), 'udi': PAS_UDI[r.u(4)], 'suite': r.u(1)}
        e |= {'iod': r.u(4), 'fournisseur': r.u(16), 'solution': r.u(4)}
        if genre in (1, 3):    # après l'identifiant de solution, au contraire du RTCM
            e['crs'] = r.u(1)
        entetes.append(e)
        for _ in range(r.u(6)):
            nom = f'{s}{r.u(6):02d}'
            x = sats.setdefault(nom, {})
            if genre in (1, 3):
                nouveau = {'iode': r.u(8), 'o': [r.s(n) * l for n, l in zip(BITS_ORBITE, LSB_ORBITE)]}
            else:
                nouveau = {}
            if genre in (2, 3):
                nouveau['c'] = [r.s(n) * l for n, l in zip(BITS_HORLOGE, LSB_HORLOGE)]
            if genre == 5:
                nouveau['b'], noms = {}, {i: n for n, i in SIGNAUX_IGS[s].items()}
                for _ in range(r.u(5)):
                    sig = r.u(5)
                    sig = noms.get(sig, f'indice {sig}')
                    if sig in nouveau['b']:
                        raise ValueError(f'{nom} : signal {sig} deux fois')
                    nouveau['b'][sig] = r.s(14) * 0.01
            if set(nouveau) & set(x):
                raise ValueError(f'{nom} : deux corrections du même genre dans un envoi')
            x.update(nouveau)
        if r.total - r.i >= 8:
            raise ValueError(f'{r.total - r.i} bits de trop')
    return {'entetes': entetes, 'sats': sats}
