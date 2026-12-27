#!/usr/bin/env python3
"""Contrôle qualité du hub C (src/qc.c) comparé à l'oracle Rust (oracle-qc), octet pour octet.

Les mêmes commandes partent vers l'oracle (le VRAI code du hub Rust : qc::Analyzer::new, push,
close_window, set_reference ; qc::compare_bench) et vers `mh-qc-cli` (le C). Chaque fenêtre est
comparée en entier, telle que serde_json l'écrit (QcWindow : compteurs, msg_counts,
last_by_type, satellites et bandes par constellation, latences, 1005/1006, 1033, score et son
détail), ainsi que le nombre de trames rendues par chaque push.

Flux tirés au hasard (graine) : MSM (GPS, GLONASS, Galileo, BeiDou, QZSS, SBAS,
NavIC ; niveaux 1 à 7 ; en-tête seul ou suivi de ses mesures, sans satellite, sans signal, sans
cellule, partiels, tronqués, mesures réservées, bourrage ; époques autour de l'instant de réception,
GLONASS avec jour et heure, latences dans et hors des bornes, époques répétées), 1005/1006 (positions près de la
référence, à 1 cm, 3 cm, 10 cm), 1033 (chaînes, octets non UTF-8, espaces), 1230,
éphémérides (1019, 1020, 1042, 1044, 1045, 1046), SSR, propriétaires, trames tronquées, CRC
faux, octets parasites, morceaux coupés au milieu des trames ; fenêtres de 1 à 60 s, fenêtres
vides, référence changée en cours. Bancs : 0 à 6 membres, positions et hauteurs d'antenne
présentes ou non.

Écart voulu (docs/hub-c/architecture.md, section 7 ; commit c964e275) : le Rust compte un MSM dès que
son en-tête se lit. Le C n'y voit une observation que si les mesures sont là, et ne retient que les
satellites et les signaux mesurés. Rien n'est mis de côté : le C reçoit le flux d'origine, le Rust le
même flux où chaque MSM concerné n'annonce plus que ce que le C doit retenir (`retenus`, écrit
d'après la norme), et les réponses doivent être identiques octet pour octet. La réponse du Rust au
flux d'origine ne doit s'en écarter que par CHAMPS_ECART. Cas exacts à part : `cas_declares`.

Lot B (sky.rs) : commandes « ciel » (SkyAnalyzer : deux analyseurs, magasin d'éphémérides commun
ou non, station connue ou non, changée en cours ; flux réels simulés par `mh-gnss archive`, port C
du simulateur de gnss-engine : MSM7 et éphémérides, découpés en morceaux à des instants de
réception proches des époques ; json!(sats) et to_value(&suite) comparés) et « doublons »
(DuplicateWatch : copies exactes, à peine modifiées, C/N0 grossiers au demi-dB, bancs, âges).
Seul cas toléré, et compté à part : deux motifs de salves à égalité de fréquence (le Rust choisit
dans l'ordre d'un HashMap), ou deux flux également identiques (idem) ; le banc reconstruit les
salves lui-même pour le vérifier.

    python3 -I tools/compare_qc.py --oracle …/hub-qc-oracle --c build/mh-qc-cli [--n 20000]
        [--mh-gnss build/mh-gnss --ciel 300 --doublons 3000]
"""
import argparse
import json
import math
import os
import random
import re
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
    if not corrupt:
        reduit = reduire(payload)
        if reduit != payload:
            REDUITES[trame(payload)] = trame(reduit)
    n = len(payload)
    h = bytes([0xD3, (n >> 8) & 0x03, n & 0xFF]) + payload
    c = crc24q(h)
    if corrupt:
        c ^= 1 << random.randrange(24)
    return h + bytes([(c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF])


class Bits:
    def __init__(self):
        self.v, self.n = 0, 0

    def u(self, x, k):
        self.v = (self.v << k) | (x & ((1 << k) - 1))
        self.n += k

    def s(self, x, k):
        self.u(x & ((1 << k) - 1), k)

    def octets(self, extra=0):
        pad = (-self.n) % 8
        v = self.v << pad
        b = v.to_bytes((self.n + pad) // 8, 'big') if self.n else b''
        return b + bytes(random.getrandbits(8) for _ in range(extra))


# Écart voulu : champs d'une fenêtre ou d'une mesure qui dépendent des observations comptées.
CHAMPS_ECART = {'epochs', 'latency_ms_avg', 'latency_ms_max', 'latency_ms', 'sats', 'bands', 'score', 'score_detail'}
REDUITES = {}  # trame envoyée au C → trame de même longueur envoyée au Rust (commande en cours)
# Bits par satellite, puis par cellule, des MSM de niveau 1 à 7.
BITS_SAT = (0, 10, 10, 10, 18, 36, 18, 36)
BITS_CELLULE = (0, 15, 27, 42, 48, 63, 65, 80)


def fines(niveau):
    """Largeurs des mesures fines d'une cellule : pseudodistance, puis phase (0 : absente)."""
    return (0 if niveau == 2 else 20 if niveau >= 6 else 15), (0 if niveau == 1 else 24 if niveau >= 6 else 22)


def retenus(p):
    """Satellites et signaux qui ont au moins une mesure valide dans un MSM ; None s'il n'y en a pas,
    si une partie des mesures manque ou si l'heure est hors bornes."""
    v, n = int.from_bytes(p, 'big'), len(p) * 8

    def lire(i, k):
        return (v >> (n - i - k)) & ((1 << k) - 1)
    if n < 169:
        return None
    t, niveau = lire(0, 12), lire(0, 12) % 10
    if (lire(27, 27) >= 86400000) if t // 10 == 108 else (lire(24, 30) >= 604800000):
        return None
    sats = [i + 1 for i in range(64) if lire(73 + i, 1)]
    sigs = [i + 1 for i in range(32) if lire(137 + i, 1)]
    nc = len(sats) * len(sigs)
    if nc > 64 or 169 + nc > n:
        return None
    cellules = [(s, g) for k, (s, g) in enumerate((s, g) for s in sats for g in sigs) if lire(169 + k, 1)]
    i = 169 + nc
    if i + len(sats) * BITS_SAT[niveau] + len(cellules) * BITS_CELLULE[niveau] > n:
        return None
    # DF397, distance entière en ms : 255 veut dire « inconnue ». Une mesure fine réservée vaut -2^(k-1).
    valides = {s for k, s in enumerate(sats) if niveau < 4 or lire(i + 8 * k, 8) != 255}
    i += len(sats) * BITS_SAT[niveau]
    mesurees = set()
    for largeur in fines(niveau):
        for c in cellules if largeur else ():
            if lire(i, largeur) != 1 << (largeur - 1) and c[0] in valides:
                mesurees.add(c)
            i += largeur
    return ({s for s, _ in mesurees}, {g for _, g in mesurees}) if mesurees else None


def reduire(p):
    """MSM de même longueur dont l'en-tête n'annonce que ce que le C retient (sinon p tel quel).
    Sans observation, tous les satellites et signaux sont annoncés : plus de 64 cellules, refusé."""
    n = len(p) * 8
    t = int.from_bytes(p[:2], 'big') >> 4
    if n < 169 or not 1071 <= t <= 1137 or not 1 <= t % 10 <= 7:
        return p
    v = int.from_bytes(p, 'big')
    sm, gm = (v >> (n - 137)) & (2 ** 64 - 1), (v >> (n - 169)) & (2 ** 32 - 1)
    nc = sm.bit_count() * gm.bit_count()
    if nc > 64 or 169 + nc > n:
        return p  # en-tête illisible : refusé des deux côtés
    r = retenus(p)
    rs, rg = (sum(1 << (64 - s) for s in r[0]), sum(1 << (32 - g) for g in r[1])) if r else (2 ** 64 - 1, 2 ** 32 - 1)
    if (rs, rg) == (sm, gm):
        return p
    return (v ^ (((sm ^ rs) << 32 | (gm ^ rg)) << (n - 169))).to_bytes(len(p), 'big')


def pour_le_rust(morceaux):
    """Mêmes morceaux d'octets, chaque trame concernée remplacée par sa réduction."""
    tout = b''.join(morceaux)
    for vraie, reduite in REDUITES.items():
        tout = tout.replace(vraie, reduite)
    fin = 0
    out = []
    for m in morceaux:
        out.append(tout[fin:fin + len(m)])
        fin += len(m)
    return out


def ligne_pour_le_rust(ligne):
    """Commande « flux », « collecte » ou « vbs » réduite ; la même ligne si l'écart n'y joue pas."""
    if not REDUITES:
        return ligne
    tete, corps = ligne.rsplit(' ', 1)
    if tete == 'vbs':
        v = json.loads(bytes.fromhex(corps))
        octets = pour_le_rust([bytes.fromhex(h) if h != '-' else b'' for _, h in v['chunks']])
        v['chunks'] = [[t, b.hex() or '-'] for (t, _), b in zip(v['chunks'], octets)]
        return 'vbs ' + hexj(v)
    ev = [e.rsplit(':', 1) if e.startswith('p:') else [e] for e in corps.split(',')]
    p = [e for e in ev if len(e) == 2]
    for e, b in zip(p, pour_le_rust([bytes.fromhex(e[1]) if e[1] != '-' else b'' for e in p])):
        e[1] = b.hex() or '-'
    return tete + ' ' + ','.join(':'.join(e) for e in ev)


def champs_differents(x, y):
    """Champs qui diffèrent entre deux réponses (textes JSON en hexadécimal, ou valeurs nues)."""
    out = set()
    xs, ys = (re.split('[ ,]', r) for r in (x, y))
    if len(xs) != len(ys):
        return {'nombre de réponses'}
    for a, b in zip(xs, ys):
        if a == b:
            continue
        if (a, b) == ('1', '0'):  # « assez d'époques » (collecte)
            out.add('epochs')
            continue
        try:
            ja, jb = json.loads(bytes.fromhex(a)), json.loads(bytes.fromhex(b))
            out |= {k for k in ja.keys() | jb.keys() if k not in ja or k not in jb or ja[k] != jb[k]}
        except (ValueError, AttributeError):
            out.add(f'{a[:40]} / {b[:40]}')
    return out


def repondre(o, c, ligne, vus):
    """Réponses du Rust et du C à comparer. Le C reçoit la commande d'origine, le Rust la commande
    réduite ; ses deux réponses, elles, ne diffèrent que par les champs déclarés."""
    x, y, reduite = o.ask(ligne), c.ask(ligne), ligne_pour_le_rust(ligne)
    if reduite == ligne:
        return x, y
    r = o.ask(reduite)
    hors = champs_differents(x, r) - CHAMPS_ECART
    vus[0] += 1
    vus[1] += x != r
    return (f'hors de l\'écart déclaré : {sorted(hors)}' if hors else r), y


GPS_EPOCH_UNIX = 315964800
LEAP = 18
MSM_BASE = {'G': 1070, 'R': 1080, 'E': 1090, 'S': 1100, 'J': 1110, 'C': 1120, 'I': 1130}


def msm(now_ms, lat=None, cons=None):
    c = random.choice(cons or 'GGGRREECJSI')
    level = random.choice([1, 2, 3, 4, 5, 6, 7, 7, 7])
    t = MSM_BASE[c] + level
    if lat is None:
        lat = random.choice([0, 100, 400, 900, 1500, 3000, 8000, -2000, -6000, 700000, random.randrange(-10000, 20000)])
    b = Bits()
    b.u(t, 12)
    b.u(random.randrange(4096), 12)
    ep_ms = now_ms - lat
    if c == 'R':
        tod = (ep_ms + 3 * 3600 * 1000) % 86400000
        day = random.randrange(7)
        b.u(day, 3)
        b.u(tod, 27)
    else:
        gps_ms = ep_ms - GPS_EPOCH_UNIX * 1000 + LEAP * 1000
        tow = gps_ms % (604800 * 1000)
        if c == 'C':
            tow = (tow - 14000) % (604800 * 1000)
        b.u(tow, 30)
    b.u(random.randrange(2), 1)
    b.u(random.randrange(8), 3)
    b.u(random.randrange(128), 7)
    b.u(random.randrange(4), 2)
    b.u(random.randrange(4), 2)
    b.u(random.randrange(2), 1)
    b.u(random.randrange(8), 3)
    sats = random.sample(range(1, 65), random.randrange(0, 14))
    sigs = random.sample(range(1, 33), random.randrange(0, 5))
    ncell = len(sats) * len(sigs)
    masque = (1 << ncell) - 1 if random.random() < 0.3 else random.getrandbits(ncell) if ncell else 0
    cellules(b, sats, sigs, masque)
    if random.random() < 0.7:  # sinon l'en-tête seul, suivi de quelques octets au plus
        mesures(b, level, len(sats), masque.bit_count(), 0.1)
    return b.octets(extra=random.randrange(0, 60) if random.random() < 0.9 else 0)


def cellules(b, sats, sigs, masque):
    """Masques d'un MSM : satellites, signaux, cellules."""
    b.u(sum(1 << (64 - s) for s in sats), 64)
    b.u(sum(1 << (32 - s) for s in sigs), 32)
    b.u(masque, len(sats) * len(sigs))


def mesures(b, niveau, ns, nc, reservees):
    """Mesures d'un MSM au hasard ; `reservees` : part des valeurs qui veulent dire « absente »."""
    if niveau >= 4:
        for _ in range(ns):
            b.u(255 if random.random() < reservees else random.randrange(255), 8)
    b.u(random.getrandbits(1024), ns * (BITS_SAT[niveau] - (8 if niveau >= 4 else 0)))
    for largeur in fines(niveau):
        for _ in range(nc if largeur else 0):
            v = random.randrange(-(1 << (largeur - 1)) + 1, 1 << (largeur - 1))
            b.s(-(1 << (largeur - 1)) if random.random() < reservees else v, largeur)
    b.u(random.getrandbits(4096), nc * (BITS_CELLULE[niveau] - sum(fines(niveau))))


def cas_declares(o, c):
    """L'écart voulu, cas par cas : ce que le Rust compte, ce que le C retient. Un MSM7 GPS à l'heure,
    satellites 3 et 9, signaux L1 et L2. Rend le nombre d'écarts."""
    now = 1793437200000
    tow = (now - GPS_EPOCH_UNIX * 1000 + LEAP * 1000) % 604800000
    tout, rien = ({'G': 2}, {'G': ['L1', 'L2']}, 1), ({}, {}, 0)
    cas = (  # nom, satellites, signaux, masque, octets retirés ou ajoutés, réserves, Rust, C
        ('complet', (3, 9), (2, 8), 15, 0, (), tout, tout),
        ('bourrage', (3, 9), (2, 8), 15, 40, (), tout, tout),
        ('sans satellite', (), (2, 8), 0, 0, (), ({'G': 0}, {'G': ['L1', 'L2']}, 1), rien),
        ('sans signal', (3, 9), (), 0, 0, (), ({'G': 2}, {'G': []}, 1), rien),
        ('aucune cellule', (3, 9), (2, 8), 0, 0, (), tout, rien),
        ('un octet manque', (3, 9), (2, 8), 15, -1, (), tout, rien),
        ('en-tête seul', (3, 9), (2, 8), 15, -99, (), tout, rien),
        ('un satellite sans cellule', (3, 9), (2, 8), 12, 0, (), tout, ({'G': 1}, {'G': ['L1', 'L2']}, 1)),
        ('un signal sans cellule', (3, 9), (2, 8), 10, 0, (), tout, ({'G': 2}, {'G': ['L1']}, 1)),
        ('distance inconnue', (3, 9), (2, 8), 15, 0, ('sat',), tout, ({'G': 1}, {'G': ['L1', 'L2']}, 1)),
        ('mesures toutes réservées', (3, 9), (2, 8), 15, 0, ('fines',), tout, rien))
    ecarts = 0
    for nom, sats, sigs, masque, reste, reserves, rust, attendu in cas:
        b = Bits()
        b.u(1077, 12)
        b.u(23, 12)
        b.u(tow, 30)
        b.u(0, 19)
        cellules(b, sats, sigs, masque)
        nc = masque.bit_count()
        for i in range(len(sats)):
            b.u(255 if 'sat' in reserves and i == 0 else 70, 8)
        b.u(0, 28 * len(sats))
        for largeur in fines(7):
            for _ in range(nc):
                b.u(1 << (largeur - 1) if 'fines' in reserves else 5, largeur)
        b.u(0, nc * 36)
        p = b.octets(extra=max(reste, 0))
        p = p[:max(len(p) + min(reste, 0), 22)]
        ligne = f'flux {b"CAS".hex()} - p:{now}:{frame(p).hex()},w:{now}:10'
        lus = []
        for prog in (o, c):
            w = json.loads(bytes.fromhex(prog.ask(ligne).split(' ')[1]))
            lus.append((w['sats'], w['bands'], w['epochs']))
            if w['frames'] != 1 or w['msg_counts'] != {'1077': 1} or w['bytes'] != len(p) + 6:
                lus[-1] = w
        if lus != [rust, attendu]:
            ecarts += 1
            print(f'ÉCART déclaré, cas « {nom} » : Rust {lus[0]}, C {lus[1]}\n  attendu {rust}, {attendu}')
    print(f'écart voulu (MSM sans toutes ses mesures) : {len(cas)} cas exacts, {ecarts} écart(s)')
    REDUITES.clear()
    return ecarts


def pos1005(ref):
    t = random.choice([1005, 1006])
    b = Bits()
    b.u(t, 12)
    b.u(random.randrange(4096), 12)
    b.u(random.randrange(64), 6)
    for _ in range(4):
        b.u(random.randrange(2), 1)
    d = random.choice([0.0, 0.0, 0.01, 0.03, 0.1, 5.0])
    x, y, z = ref if ref else (4627851.0, 119640.0, 4372993.0)
    b.s(round((x + d) * 10000), 38)
    b.u(random.randrange(2), 1)
    b.u(0, 1)
    b.s(round(y * 10000), 38)
    b.u(random.randrange(4), 2)
    b.s(round(z * 10000), 38)
    if t == 1006:
        b.u(random.randrange(65536), 16)
    return b.octets()


def chaine(b):
    s = random.choice([b'', b'TRM115000.00     NONE', b'SEPT MOSAIC-X5', b'  espaces  ', b'\xff\xfe abc',
                       bytes(random.getrandbits(8) for _ in range(random.randrange(0, 31)))])
    b.u(len(s), 8)
    for x in s:
        b.u(x, 8)


def r1033():
    b = Bits()
    b.u(1033, 12)
    b.u(random.randrange(4096), 12)
    chaine(b)
    b.u(random.randrange(256), 8)
    for _ in range(4):
        chaine(b)
    return b.octets()


def autre():
    t = random.choice([1230, 1019, 1020, 1042, 1044, 1045, 1046, 1060, 1243, 4076, 4095, 1004, 1012, 1029, 0,
                       random.randrange(4096)])
    n = random.randrange(2, 80)
    p = bytearray(random.getrandbits(8) for _ in range(n))
    p[0] = t >> 4
    p[1] = ((t & 15) << 4) | (p[1] & 15)
    return bytes(p)


def flux(ref):
    """Événements « p », « w », « r » d'un passage."""
    now = random.choice([1793437200000, 1800000000000, random.randrange(1700000000000, 1900000000000)])
    ev = []
    for _ in range(random.randrange(1, 8)):
        octets = bytearray()
        for _ in range(random.randrange(0, 25)):
            r = random.random()
            p = msm(now) if r < 0.55 else pos1005(ref) if r < 0.65 else r1033() if r < 0.7 else autre()
            octets += frame(p, corrupt=random.random() < 0.03)
            if random.random() < 0.03:
                octets += bytes(random.getrandbits(8) for _ in range(random.randrange(1, 6)))
        i = 0
        while i < len(octets) or not ev:
            k = random.randrange(0, 400)
            ev.append(f'p:{now}:{octets[i:i + k].hex() or "-"}')
            i += k
            now += random.choice([0, 1, 100, 900, 2000])
            if len(ev) > 60:
                break
        if random.random() < 0.15:
            ev.append('r:' + random.choice(['-', '/'.join(repr(v + random.uniform(-0.05, 0.05)) for v in (ref or (4627851.0, 119640.0, 4372993.0)))]))
        now += random.choice([0, 1000, 10000, 59999, 60000, 60001, 299999, 300000, 300001])
        ev.append(f'w:{now}:{random.choice([10, 10, 1, 60])}')
    return ev


def banc():
    m = []
    for i in range(random.randrange(0, 7)):
        pos = None
        if random.random() < 0.7:
            pos = {'msg_type': random.choice([1005, 1006]), 'station_id': 1, 'itrf_year': 0, 'gps': True,
                   'glonass': True, 'galileo': True, 'non_physical': False, 'single_oscillator': False,
                   'quarter_cycle': 0, 'x': 4627851.0 + random.uniform(-0.1, 0.1),
                   'y': 119640.0 + random.uniform(-0.1, 0.1), 'z': 4372993.0 + random.uniform(-0.1, 0.1),
                   'antenna_height': random.choice([None, 0.0, 1.5, random.uniform(0, 6)])}
        m.append([f'B{i}', random.choice([None, 0, 50, 100]), random.randrange(0, 40), pos,
                  random.choice([None, 'SEPT MOSAIC-X5', 'é"\\'])])
    return json.dumps(m)


# ----------------------------------------------------------------------------- lot B

def trames(b):
    """Découpe en trames RTCM (octets d'un fichier d'archive valide)."""
    out = []
    i = 0
    while i + 6 <= len(b):
        if b[i] != 0xD3:
            i += 1
            continue
        n = ((b[i + 1] & 3) << 8) | b[i + 2]
        out.append(b[i:i + n + 6])
        i += n + 6
    return out


def archives(mh_gnss, d, n=6):
    """Flux simulés (mh-gnss archive) : [(début Unix, latitude, longitude, h, trames)]."""
    res = []
    for k in range(n):
        lat, lon, h = random.uniform(43, 50), random.uniform(-2, 7), random.uniform(0, 1500)
        t0 = 1793437200 + random.randrange(0, 3) * 3600
        sub = Path(d) / f'a{k}'
        r = subprocess.run([mh_gnss, 'archive', str(sub), 'B', str(t0), '240', '1', str(k + 3), str(k + 1),
                            f'{lat}', f'{lon}', f'{h}', '0', str(t0 - 86400)],
                           capture_output=True, env={'ASAN_OPTIONS': 'detect_leaks=0'}, timeout=600)
        fs = sorted(sub.rglob('*.rtcm3'))
        b = b''.join(f.read_bytes() for f in fs)
        res.append((t0, lat, lon, h, trames(b)))
    return res


def ecef_of(lat, lon, h):
    a, f = 6378137.0, 1 / 298.257222101
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo),
            (n * (1 - e2) + h) * math.sin(la))


def ciel_cas(arch):
    """Événements « pK/wK/sK » ; rend aussi, par fenêtre, les salves attendues (motifs à égalité)."""
    nb = random.choice([1, 1, 2])
    src = [random.choice(arch) for _ in range(nb)]
    st = []
    for (t0, lat, lon, h, fr) in src:
        st.append(random.choice(['/'.join(repr(v) for v in ecef_of(lat, lon, h))] * 3 + ['-', '0/0/0']))
    ev = []
    egalites = []  # par fenêtre de l'analyseur : ensemble des motifs à égalité (ou None)
    for k, (t0, lat, lon, h, fr) in enumerate(src):
        n = len(fr)
        debut = random.randrange(0, max(1, n - 400))
        fin = min(n, debut + random.randrange(50, 900))
        tms = t0 * 1000 + int((debut / max(n, 1)) * 240000)
        # salves reconstruites (trame complète au morceau de son dernier octet)
        bursts, burst, last = {}, [], 0
        i = debut
        while i < fin:
            m = random.randrange(1, 12)
            chunk = fr[i:i + m]
            octets = b''.join(chunk)
            cut = random.random() < 0.2 and len(octets) > 4
            quand = [tms] * len(chunk)  # instant du morceau qui porte le dernier octet de la trame
            if cut:  # morceau coupé : la fin des trames suivantes arrive au morceau suivant
                c = random.randrange(1, len(octets))
                ev.append(f'p{k}:{tms}:{octets[:c].hex()}')
                t2 = tms + random.choice([0, 5, 50, 400])
                ev.append(f'p{k}:{t2}:{octets[c:].hex()}')
                fin_t = 0
                for j, f in enumerate(chunk):
                    fin_t += len(f)
                    quand[j] = tms if fin_t <= c else t2
                tms = t2
            else:
                ev.append(f'p{k}:{tms}:{octets.hex()}')
            for f, tq in zip(chunk, quand):
                t = ((f[3] << 4) | (f[4] >> 4))
                if last > 0 and tq - last > 150 and burst:
                    key = ' '.join(map(str, burst))
                    bursts[key] = bursts.get(key, 0) + 1
                    burst = []
                burst.append(t)
                last = tq
            i += m
            tms += random.choice([10, 20, 40, 200, 300, 600, 1000, 1000, 1000])
            if random.random() < 0.02:
                ev.append(f's{k}:' + random.choice(['-', st[k]]))
            if random.random() < 0.03 or i >= fin:
                if burst:
                    key = ' '.join(map(str, burst))
                    bursts[key] = bursts.get(key, 0) + 1
                    burst = []
                ev.append(f'w{k}:{tms}')
                best = max(bursts.values()) if bursts else 0
                tied = {x for x, c in bursts.items() if c == best} if best else set()
                egalites.append((k, tied if len(tied) > 1 else None))
                bursts = {}
    # les fenêtres des deux analyseurs sont rendues dans l'ordre des événements « w »
    ordre = [e for e in ev if e[0] == 'w']
    eg = []
    it = {0: iter([x for k, x in egalites if k == 0]), 1: iter([x for k, x in egalites if k == 1])}
    for e in ordre:
        eg.append(next(it[int(e[1])]))
    partage = random.choice(['0', '1'])
    return f'ciel {partage} {st[0]} {st[1] if nb > 1 else "-"} ' + ','.join(ev), eg


def egalites_de(ligne):
    """Rejoue les événements p/w d'une ligne « ciel » : trames complètes à l'instant du morceau
    qui porte leur dernier octet, salves séparées par > 150 ms ; par fenêtre (ordre des « w »),
    l'ensemble des motifs à égalité de fréquence maximale, ou None s'il n'y en a qu'un."""
    ev = ligne.split(' ', 4)[4].split(',')
    st = {}
    out = []
    for e in ev:
        k = int(e[1])
        a = st.setdefault(k, {'buf': b'', 'last': 0, 'burst': [], 'bursts': {}})

        def clore():
            if a['burst']:
                key = ' '.join(map(str, a['burst']))
                a['bursts'][key] = a['bursts'].get(key, 0) + 1
                a['burst'] = []
        if e[0] == 'p':
            _, tms, hx = e[1:].split(':')
            tms = int(tms)
            a['buf'] += bytes.fromhex(hx)
            while len(a['buf']) >= 3:
                n = ((a['buf'][1] & 3) << 8) | a['buf'][2]
                if len(a['buf']) < n + 6:
                    break
                f, a['buf'] = a['buf'][:n + 6], a['buf'][n + 6:]
                if a['last'] > 0 and tms - a['last'] > 150:
                    clore()
                a['burst'].append((f[3] << 4) | (f[4] >> 4))
                a['last'] = tms
        elif e[0] == 'w':
            clore()
            b = a['bursts']
            best = max(b.values()) if b else 0
            tied = {x for x, c in b.items() if c == best} if best else set()
            out.append(tied if len(tied) > 1 else None)
            a['bursts'] = {}
    return out


def doublons_cas():
    base = []
    for i in range(random.randrange(8, 40)):
        sat = random.choice('GREC') + f'{i + 1:02d}'
        base.append([sat, {s: round(random.uniform(30, 52), 1) for s in random.sample(['1C', '2W', '5Q', '1X', '7Q'], random.randrange(1, 5))}])
    obs = []
    t = 0
    long = 'VBS:' + 'x' * 300  # noms longs de même préfixe : aucune troncature
    mps = random.choice([['M1', 'M2'], ['M1', 'M2', 'M3'], ['M1', 'M2', 'M3', 'M4'], [long + 'a', long + 'b', 'é']])
    for _ in range(random.randrange(2, 16)):
        mp = random.choice(mps)
        k = random.choice([0, 0, 0, 1, 3, 10, 100])
        ss = json.loads(json.dumps(base))
        if random.random() < 0.15:
            for s in ss:
                for g in s[1]:
                    s[1][g] = round(s[1][g] * 2) / 2
        for _ in range(k):
            s = random.choice(ss)
            g = random.choice(list(s[1]))
            s[1][g] = round(s[1][g] + random.choice([-0.3, 0.1, 0.2, 0.7]), 1)
        if random.random() < 0.1 and ss:
            ss.pop()
        obs.append([mp, t, random.choice([None, None, 'BANC1', 'B' * 280 + '1', 'B' * 280 + '2']), ss])
        t += random.choice([0, 10000, 60000, 120000])
    age = random.choice([90000, 30000, 200000])
    return f'doublons {age} ' + json.dumps(obs).encode().hex(), (age, obs)


def _rround(x):
    return math.copysign(math.floor(abs(x) + 0.5), x)


def _coarse(sats):
    n = 0
    for _, cnr in sats:
        for v in cnr.values():
            n += 1
            if abs(_rround(v * 2.0) - v * 2.0) > 1e-6:
                return False
    return n > 0


def _overlap(a, b):
    idx = {sat: cnr for sat, cnr in b}
    c = e = 0
    for sat, cnr in a:
        if sat not in idx:
            continue
        for sig, va in cnr.items():
            if sig in idx[sat]:
                c += 1
                e += _rround(va * 10.0) == _rround(idx[sat][sig] * 10.0)
    return c, e


def doublons_possibles(age, obs):
    """Toutes les suites de verdicts de DuplicateWatch selon le choix fait à égalité de « best »
    (ordre d'un HashMap en Rust). Rend un ensemble de tuples de verdicts au format de l'oracle."""
    res = set()

    def pas(i, last, streak, alerted, out):
        if i == len(obs):
            res.add(tuple(out))
            return
        mp, at, group, sats = obs[i]
        fp = ','.join(sorted(sat for sat, _ in sats))
        coarse = _coarse(sats)
        cands = []
        for other, (t, ofp, osats, og) in last.items():
            if other == mp or ofp != fp or abs(at - t) > age:
                continue
            strict = (group is not None and group == og) or coarse or _coarse(osats)
            c, e = _overlap(sats, osats)
            ok = c >= 30 and (e == c if strict else e >= 0.8 * c)
            if ok:
                cands.append((other, c, e))
        last2 = dict(last)
        last2[mp] = (at, fp, sats, group)
        if not cands:
            st = dict(streak)
            st.pop(mp, None)
            al = set(alerted)
            v = 'cleared' if mp in al else 'distinct'
            al.discard(mp)
            pas(i + 1, last2, st, al, out + [v])
            return
        # parcours dans un ordre quelconque, remplacement si e > meilleur : le choix final est l'un
        # des candidats d'égal maximum de e
        m = max(e for _, _, e in cands)
        for other, c, e in cands:
            if e != m:
                continue
            st = dict(streak)
            o, n = st.get(mp, (other, 0))
            if o != other:
                o, n = other, 0
            n += 1
            st[mp] = (o, n)
            al = set(alerted)
            if n >= 3:
                al.add(mp)
                v = f'duplicate:{other.encode().hex()}:{c}:{e}'
            else:
                v = 'pending'
            pas(i + 1, last2, st, al, out + [v])

    pas(0, {}, {}, set(), [])
    return res


def comparer_ciel(x, y, eg):
    """0 : identique ; 1 : égalité de motifs acceptée ; 2 : écart."""
    if x == y:
        return 0
    xs, ys = x.split(' ', 1)[1].split(','), y.split(' ', 1)[1].split(',')
    if len(xs) != len(ys) or len(xs) != len(eg):
        return 2
    tol = False
    for a, b, e in zip(xs, ys, eg):
        if a == b:
            continue
        sa, ua = a.split('/')
        sb, ub = b.split('/')
        if sa != sb:
            return 2
        ja, jb = json.loads(bytes.fromhex(ua)), json.loads(bytes.fromhex(ub))
        pa, pb = ja.pop('pattern'), jb.pop('pattern')
        if ja != jb or not e or pa not in e or pb not in e:
            return 2
        tol = True
    return 1 if tol else 2


# ----------------------------------------------------------------------------- lot C

def crc24q(b):
    c = 0
    for x in b:
        c ^= x << 16
        for _ in range(8):
            c <<= 1
            if c & 0x1000000:
                c ^= 0x1864CFB
    return c & 0xFFFFFF


def trame(payload):
    h = bytes([0xD3, (len(payload) >> 8) & 3, len(payload) & 0xFF]) + payload
    c = crc24q(h)
    return h + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def bits_to_bytes(bits, nbytes):
    v = 0
    for b, n in bits:
        v = (v << n) | (b & ((1 << n) - 1))
    tot = sum(n for _, n in bits)
    pad = nbytes * 8 - tot
    if pad < 0:
        return (v >> -pad).to_bytes(nbytes, 'big')
    v = (v << pad) | random.getrandbits(pad) if pad else v
    return v.to_bytes(nbytes, 'big')


# (type, bits du prn, bits sautés, bits du numéro, longueur réelle en octets)
EPH = {1019: (6, 30, 8, 61), 1020: (6, 23, 7, 45), 1041: (6, 98, 8, 61), 1044: (4, 62, 8, 61),
       1045: (6, 12, 10, 62), 1046: (6, 12, 10, 63)}


def eph_payload(t, prn, issue):
    if t == 1042:
        aode, toe = issue & 31, issue >> 5
        bits = [(t, 12), (prn, 6), (random.getrandbits(31), 31), (aode, 5), (0, 1),
                (random.getrandbits(244), 244), (toe, 17)]
        n = random.choice([64, 64, 30, 39])
    else:
        pb, skip, ib, n = EPH[t]
        bits = [(t, 12), (prn, pb), (random.getrandbits(skip), skip), (issue, ib)]
        n = random.choice([n, n, n, 2, 5, 9])  # parfois trop court : pas d'identité
    return bits_to_bytes(bits, n)


def eph_cas():
    pool = []
    for _ in range(random.randrange(1, 25)):
        t = random.choice([1019, 1020, 1041, 1042, 1044, 1045, 1046])
        pool.append((t, random.randrange(1, 16), random.randrange(0, 300)))
    ev = []
    ms = random.choice([0, 1000, 1793437200000, -5000, 2 ** 63 - 100000])
    reste = b''
    for _ in range(random.randrange(1, 60)):
        r = random.random()
        if r < 0.55:
            t, prn, iss = random.choice(pool)
            if random.random() < 0.3:
                iss += 1
            f = trame(eph_payload(t, prn, iss))
            if random.random() < 0.05:
                f = f[:-1] + bytes([f[-1] ^ 1])  # CRC faux
            octets = reste + f
            reste = b''
            if random.random() < 0.2:  # coupé : la fin au prochain événement
                c = random.randrange(1, len(octets))
                octets, reste = octets[:c], octets[c:]
            if random.random() < 0.1:
                octets = bytes([random.randrange(256)]) + octets
            ev.append(f'p:{ms}:{octets.hex() or "-"}')
        elif r < 0.65:
            ev.append(f'p:{ms}:{trame(bytes([0x3e, 0xd0]) + os.urandom(random.randrange(0, 20))).hex()}')
        else:
            ev.append(f'd:{ms}')
        ms += random.choice([0, 1, 100, 5000, 29999, 30000, 30001, 600000, 1800001, 4 * 3600 * 1000 + 1,
                             -100, 2 ** 62])
        ms = (ms + 2 ** 63) % 2 ** 64 - 2 ** 63
    return 'eph ' + ','.join(ev)


JOURS_ETRANGES = ['2026112', '+2026112', ' 20261102', '　20261102', '20260230', '20240229', '2026111',
                  '20261102x', '２０２６1102', '-00011231', '+0202611', '99991231', '00000101', '2026 11 02',
                  '20261', '2026-11-02', '+2621421231', '+262142 1231', '+262142 1230', '-262143 0101',
                  '-262144 1231', '+262143 0101', '+0002026 11 02', ' +2026\t11\u00a002', '262142123']
HEURES = ['05', '5', '+5', '005', '23', '24', '-1', '+', '', '00', '0', '４', '99999999999', '01']


def arbre(racine, now):
    """Arbre d'archive au hasard sous `racine` (relatif au dossier courant de chaque programme)."""
    import shutil
    ops = []
    bases = [random.choice(['CT01', 'STN2', 'b-1']) for _ in range(random.randrange(1, 4))]
    for b in bases:
        ops.append(('d', f'{racine}/{b}'))
        for _ in range(random.randrange(1, 6)):
            r = random.random()
            if r < 0.6:
                t = now - random.randrange(-3 * 86400, 60 * 86400)
                import datetime
                day = datetime.datetime.fromtimestamp(t, datetime.timezone.utc).strftime('%Y%m%d')
            else:
                day = random.choice(JOURS_ETRANGES)
            dd = f'{racine}/{b}/{day}'
            ops.append(('d', dd))
            for _ in range(random.randrange(0, 6)):
                h = random.choice(HEURES[:6] + [f'{random.randrange(24):02d}'] * 6)
                nom = f'{h}.rtcm3'
                q = random.random()
                taille = random.choice([0, 10, 3000, 40000])
                data = bytes((i * 7 + random.randrange(3)) % 97 for i in range(taille))
                if q < 0.75:
                    ops.append(('f', f'{dd}/{nom}', data))
                elif q < 0.82:
                    ops.append(('f', f'{dd}/{nom}', data))
                    ops.append(('f', f'{dd}/{nom}.gz', b'deja'))
                elif q < 0.87:
                    ops.append(('f', f'{dd}/{nom}.gz.tmp', b'vieux'))
                    ops.append(('f', f'{dd}/{nom}', data))
                elif q < 0.92:
                    ops.append(('d', f'{dd}/{nom}'))
                elif q < 0.96:
                    ops.append(('l', f'{dd}/{nom}', 'nulle-part'))
                else:
                    ops.append(('d', f'{dd}/sous'))
                    ops.append(('f', f'{dd}/sous/x', b'x'))
                    ops.append(('l', f'{dd}/lien', '../../..'))
    if random.random() < 0.2:
        ops.append(('f', f'{racine}/fichier', b'pas un dossier'))
    if random.random() < 0.2:
        ops.append(('d', f'{racine}/CT01/20200101'))
        ops.append(('l', f'{racine}/CT01/20200102', '20200101'))
        ops.append(('f', f'{racine}/CT01/20200103', b'fichier'))
    if random.random() < 0.1:
        ops.append(('d', f'{racine}/' + 'é\udcff'.encode('utf-8', 'surrogateescape').decode('utf-8', 'surrogateescape')))
    return ops


def construire(base, ops):
    for op in ops:
        chemin = os.path.join(base, op[1])
        try:
            if op[0] == 'd':
                os.makedirs(chemin, exist_ok=True)
            elif op[0] == 'f':
                os.makedirs(os.path.dirname(chemin), exist_ok=True)
                if os.path.isdir(chemin) and not os.path.islink(chemin):
                    continue
                Path(chemin).write_bytes(op[2])
            else:
                os.makedirs(os.path.dirname(chemin), exist_ok=True)
                if not os.path.lexists(chemin):
                    os.symlink(op[2], chemin)
        except (FileExistsError, NotADirectoryError, IsADirectoryError):
            pass


def etat(base):
    """Arbre sous `base` : chemin relatif → type et contenu (liens non suivis)."""
    out = {}
    for d, ds, fs in os.walk(base, followlinks=False):
        for n in ds + fs:
            p = os.path.join(d, n)
            r = os.path.relpath(p, base)
            if os.path.islink(p):
                out[r] = ('l', os.readlink(p))
            elif os.path.isdir(p):
                out[r] = ('d',)
            else:
                out[r] = ('f', Path(p).read_bytes())
    return out


def archive_cas(rd, cd):
    """Un cas de fichiers : même arbre sous rd (Rust) et cd (C), même commande ; rend la ligne."""
    now = random.choice([1793437200, 1793437200 + random.randrange(0, 86400 * 3), 1796029200])
    racine = random.choice(['a', 'a/', 'a/b/../b', 'x/y/z'])
    ops = arbre(racine.rstrip('/'), now)
    for b in (rd, cd):
        construire(b, ops)
    k = random.random()
    hx = lambda t: t.encode('utf-8', 'surrogateescape').hex()
    if k < 0.4:
        if random.random() < 0.02:
            return f'compresse {hx(racine)} {random.choice([-8334601228800 + 7199, -8334601228800 + 7200])} 0'
        return f'compresse {hx(racine)} {now + random.choice([0, 3600, 7200, 7199, 7201, -3600])} {random.choice([0, 1, 999999999])}'
    if k < 0.7:
        days = random.choice([1, 2, 30, 30, 365, 0, -1, -400, 10 ** 12, 10 ** 15, 2 ** 62, 96_000_000,
                              (now - -8334601228800) // 86400, (now - -8334601228800) // 86400 + 1,
                              -((8210266876799 - now) // 86400), -((8210266876799 - now) // 86400) - 1])
        return f'purge {hx(racine)} {days} {now}'
    mp = random.choice(['CT01', 'CT01', 'STN2', '../etc', '', 'a' * 64, 'a' * 65, 'é', 'x y'])
    d = random.choice([racine, racine + '/neuf/plus/loin', 'a/fichier', 'a/CT01/20200103'])
    if random.random() < 0.15:
        d = 'a/fichier'
        construire(rd, [('f', 'a/fichier', b'x')])
        construire(cd, [('f', 'a/fichier', b'x')])
    ev = []
    t = now
    for _ in range(random.randrange(1, 12)):
        t += random.choice([0, 1, 600, 3600, 3599, 86400, -3600])
        ev.append(f'{t}:{os.urandom(random.randrange(0, 50)).hex() or "-"}')
    return f'arch {hx(d)} {mp.encode().hex() or "-"} {",".join(ev)}'


# ----------------------------------------------------------------------------- lot D

CLES = ['SERVICE_PROBE_CONNECT_TIMEOUT_S', 'SERVICE_PROBE_MEASURE_S', 'SERVICE_PROBE_EPOCHS',
        'SERVICE_PROBE_FIRST_FRAME_MS', 'SERVICE_PROBE_LATENCY_MS', 'SERVICE_PROBE_MIN_SATS',
        'SERVICE_PROBE_RAISE_AFTER', 'SERVICE_PROBE_RESOLVE_AFTER']
VALEURS = ['0', '1', '5', ' 7 ', '+3', '-1', '1e3', '', '   ', '99999999999999999999', '18446744073709551615',
           '\u00a012\u3000', '2.5', 'huit', '200', '601', '120000', '10000', '٣']


def hexj(v):
    return json.dumps(v, ensure_ascii=False).encode().hex()


def env_cas(p_err=0.08):
    env = {}
    for k in CLES:
        if random.random() < 0.4:
            v = random.choice(VALEURS)
            if random.random() > p_err and v in ('-1', '1e3', 'huit', '2.5', '٣', '99999999999999999999'):
                v = str(random.randrange(0, 1000))
            env[k] = v
    if random.random() < 0.4:
        env['SERVICE_PROBE_TLS'] = random.choice(['auto', 'ON', ' Off ', 'yes', 'TRUE', '0', 'No', '', '  ',
                                                  'peut-être' if random.random() < p_err else 'on', 'ÉCRAN'])
    if random.random() < 0.3:
        env['SERVICE_PROBE_USER'] = random.choice(['controle', ' x ', '', 'é'])
    if random.random() < 0.3:
        env['SERVICE_PROBE_PASSWORD'] = random.choice(['secret', '  ', 'a b', ':'])
    return env


def chemin_cas():
    v = {'caster_host': random.choice(['caster', '127.0.0.1', 'é', '']),
         'caster_port': random.choice([2101, 443, 80]),
         'via_public': random.random() < 0.7, 'env': env_cas(0.02)}
    pu = random.choice([None, 'https://hub.exemple.fr:8443/x', 'http://[2001:db8::1]:8080', 'pas une adresse',
                        'a://b://c', 'https://', 'https://[::1', 'ftp://x/y', '  https:// h ', 'https://h', 'x://:9',
                        'https://\u00a0hub\u3000/'])
    if pu is not None:
        v['public_url'] = pu
    ph = random.choice([None, None, '', '  ', ' caster.x ', 'é', 'caster.exemple.fr'])
    if ph is not None:
        v['public_caster_host'] = ph
    pp = random.choice([None, None, 443, 2101, 0])
    if pp is not None:
        v['public_caster_port'] = pp
    return 'chemin ' + hexj(v)


def collecte_cas():
    ref = None if random.random() < 0.5 else (4627851.0, 119640.0, 4372993.0)
    env = {'SERVICE_PROBE_EPOCHS': str(random.choice([1, 2, 5, 10]))}
    ev = []
    now = random.choice([1793437200000, 1800000000000])
    el = 0
    octets = bytearray()
    for _ in range(random.randrange(0, 30)):
        r = random.random()
        pl = msm(now) if r < 0.65 else pos1005(ref or (4627851.0, 119640.0, 4372993.0)) if r < 0.8 else autre()
        octets += frame(pl, corrupt=random.random() < 0.05)
        if random.random() < 0.03:
            octets += os.urandom(3)
    i = 0
    while i < len(octets):
        k = random.randrange(1, 300)
        ev.append(f'p:{el}:{now}:{octets[i:i + k].hex()}')
        i += k
        el += random.choice([0, 10, 100, 1000])
        now += random.choice([0, 100, 1000])
        if random.random() < 0.3:
            ev.append('e')
    ev.append('e')
    err = random.choice([None, None, 'le caster a fermé le flux', 'flux interrompu : x'])
    ev.append(f'f:{random.randrange(0, 5000)}:{random.choice([0, 1, 999, 1000, 1001, 20000, random.randrange(0, 60000)])}:{now}:'
              + (err.encode().hex() if err else '-'))
    return 'collecte ' + hexj(env) + ' ' + ','.join(ev)


def measurement_alea():
    m = {'connect_ms': random.choice([None, 0, 40, 3000]), 'first_frame_ms': random.choice([None, 0, 300, 5000, 5001, 6000]),
         'frames': random.choice([0, 0, 1, 60]), 'bytes': random.randrange(0, 20000),
         'crc_errors': random.choice([0, 0, 1, 3, 100]), 'epochs': random.choice([0, 1, 10]),
         'sats': {k: random.randrange(0, 12) for k in random.sample(['G', 'R', 'E', 'C', 'J'], random.randrange(0, 4))},
         'has_1005': random.random() < 0.7, 'station_id': random.choice([None, 42, 0]),
         'duration_ms': random.choice([0, 499, 500, 1500, 2500, 4000, 20000, 19500, 20500]),
         'error': random.choice([None, None, 'le caster a fermé le flux', 'connexion impossible : refusée',
                                 'pas de réponse du caster en 10 s'])}
    la = random.choice([None, 350.0, 2000.0, 2000.5, 2500.0, 1999.5, 2.5, 0.5])
    m['latency_ms_avg'] = la
    m['latency_ms_max'] = None if la is None else la * 2
    return m


def classe_cas():
    return 'classe ' + hexj({'m': measurement_alea(), 'env': env_cas(0)})


def hyst_cas():
    env = {}
    if random.random() < 0.5:
        env['SERVICE_PROBE_RAISE_AFTER'] = str(random.randrange(1, 5))
        env['SERVICE_PROBE_RESOLVE_AFTER'] = str(random.randrange(1, 5))
    etats = ''.join(random.choice('ogd') for _ in range(random.randrange(1, 40)))
    return f'hyst {hexj(env)} {random.choice(["0", "1"])} {etats}'


def route_alea():
    r = {'host': random.choice(['caster', 'caster.exemple.fr', '127.0.0.1']), 'port': random.choice([2101, 443]),
         'tls': random.random() < 0.4, 'public': random.random() < 0.5}
    if random.random() < 0.3:
        r['password'] = 's'
        if random.random() < 0.5:
            r['user'] = 'u'
    return r


def alerte_cas():
    v = {'state': random.choice('ogd'), 'reasons': random.sample(['aucune trame RTCM valide en 20 s', 'CRC', 'é ; x', ''],
                                                                 random.randrange(0, 3)),
         'route': route_alea(), 'mountpoint': random.choice(['NEAR', 'VBS', 'é']), 'via_public': random.random() < 0.5,
         'name': random.choice(['sonde-1', 'é'])}
    return 'alerte ' + hexj(v)


def gga_cas():
    return 'gga {} {} {} {}'.format(repr(random.uniform(-90, 90)), repr(random.uniform(-180, 180)),
                                    repr(random.uniform(-100, 5000)),
                                    random.choice([0, 1793437200, 1793437199, 1793480399, random.randrange(0, 2 ** 33)]))


def vbs_cas():
    ref = random.choice([(4627851.0, 119640.0, 4372993.0), (4627851.0 + random.uniform(-0.05, 0.05), 119640.0, 4372993.0),
                         (4600000.0, 120000.0, 4400000.0)])
    now = 1793437200000
    chunks = []
    if random.random() < 0.85:
        oct_ = bytearray()
        for _ in range(random.randrange(1, 20)):
            r = random.random()
            oct_ += frame(msm(now) if r < 0.7 else pos1005(ref) if r < 0.85 else autre())
        chunks.append([now, oct_.hex() or '-'])
    bases = []
    for k in range(random.randrange(0, 5)):
        b = random.choice([(4627851.0, 119640.0, 4372993.0), (4627851.0 + 30, 119640.0, 4372993.0),
                           (4627851.0 + 60, 119640.0, 4372993.0), (4627851.0, 119640.0, 4372993.0)])
        bases.append([f'B{k}', *b])
    n = random.choice(bases)[1:] if bases else (4627851.0, 119640.0, 4372993.0)
    v = {'chunks': chunks, 'now': now + 10000, 'lat': random.uniform(43, 48), 'lon': random.uniform(0, 5),
         'bases': bases, 'probe': random.choice(['p1', 'é']), 'vbs_mountpoint': 'VBS',
         'nx': n[0] + random.choice([0, 10, 1e6]), 'ny': n[1], 'nz': n[2]}
    return 'vbs ' + hexj(v)


def sonde_cas():
    r = random.random()
    if r < 0.15:
        return 'reglages ' + hexj(env_cas())
    if r < 0.3:
        return chemin_cas()
    if r < 0.4:
        return gga_cas()
    if r < 0.6:
        return collecte_cas()
    if r < 0.75:
        return classe_cas()
    if r < 0.85:
        return hyst_cas()
    if r < 0.93:
        return alerte_cas()
    return vbs_cas()


# --- faux caster (127.0.0.1) pour « mesure » ---

import socket
import ssl
import threading
import time as _time


class FauxCaster:
    """Un scénario par connexion ; garde les octets reçus de chaque client."""

    def __init__(self, scenario, cert=None):
        self.sc = scenario
        self.recus = []
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(('127.0.0.1', 0))
        self.srv.listen(4)
        self.port = self.srv.getsockname()[1]
        self.cert = cert
        self.fin = False
        self.t = threading.Thread(target=self.boucle, daemon=True)
        self.t.start()

    def boucle(self):
        while not self.fin:
            try:
                self.srv.settimeout(0.2)
                c, _ = self.srv.accept()
            except (socket.timeout, OSError):
                continue
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def lire_requete(self, c):
        b = b''
        c.settimeout(3)
        try:
            while b'\r\n\r\n' not in b:
                x = c.recv(4096)
                if not x:
                    break
                b += x
            c.settimeout(0.3)
            try:
                while True:  # GGA éventuelle après l'en-tête
                    x = c.recv(4096)
                    if not x:
                        break
                    b += x
            except (socket.timeout, OSError):
                pass
        except (socket.timeout, OSError):
            pass
        return b

    def client(self, c):
        sc = self.sc
        k = sc['kind']
        try:
            if k == 'silent':
                _time.sleep(sc.get('wait', 3))
                return
            if k == 'close':
                return
            if k.startswith('tls_'):
                c.settimeout(3)
                try:
                    hello = c.recv(4096)
                except OSError:
                    hello = b''
                rep = {'tls_plain': b'HTTP/1.1 400 Bad Request\r\n\r\n', 'tls_close': b'',
                       'tls_alert': bytes.fromhex('15030300020228'), 'tls_badver': bytes.fromhex('1602000005') + b'xxxxx',
                       'tls_appdata': bytes.fromhex('1703030005') + b'xxxxx', 'tls_empty': bytes.fromhex('1603030000'),
                       'tls_big': bytes.fromhex('1603034800')}.get(k)
                if rep:
                    c.sendall(rep)
                _time.sleep(0.3)
                return
            req = self.lire_requete(c)
            self.recus.append(req)
            head = {'icy': b'ICY 200 OK\r\n\r\n',
                    'http': b'HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\nTransfer-Encoding: chunked\r\n\r\n',
                    '401': b'HTTP/1.1 401 Unauthorized\r\n\r\n',
                    'st': b'SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nENDSOURCETABLE\r\n',
                    'garbage': b'XYZ 999\r\n\r\n'}[k]
            c.sendall(head)
            if k in ('icy', 'http'):
                for ch, pause in sc['chunks']:
                    _time.sleep(pause)
                    data = bytes.fromhex(ch)
                    if k == 'http':
                        data = f'{len(data):x}\r\n'.encode() + data + b'\r\n'
                    c.sendall(data)
                if sc.get('end') == 'close':
                    return
                _time.sleep(sc.get('hold', 3))
        except OSError:
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def stop(self):
        self.fin = True
        self.srv.close()


class FauxCasterTls(FauxCaster):
    """Caster NTRIP sur TLS (certificat donné)."""

    def client(self, c):
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(self.cert[0], self.cert[1])
        try:
            s = ctx.wrap_socket(c, server_side=True)
        except (ssl.SSLError, OSError):
            c.close()
            return
        sc = dict(self.sc)
        sc['kind'] = sc['inner']
        try:
            req = self.lire_requete(s)
            self.recus.append(req)
            s.sendall(b'ICY 200 OK\r\n\r\n')
            for ch, pause in sc['chunks']:
                _time.sleep(pause)
                s.sendall(bytes.fromhex(ch))
            if sc.get('end') == 'close':
                try:
                    s.unwrap() if sc.get('notify', True) else None
                except (ssl.SSLError, OSError):
                    pass
                return
            _time.sleep(sc.get('hold', 3))
        except (ssl.SSLError, OSError):
            pass
        finally:
            try:
                s.close()
            except OSError:
                pass


def certificats(d):
    """AC privée et certificat de 127.0.0.1 / localhost signé par elle ; certificat auto-signé."""
    def run(*a):
        subprocess.run(['openssl', *a], check=True, capture_output=True)
    run('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-days', '30',
        '-subj', '/CN=essai-ac', '-keyout', f'{d}/ac.key', '-out', f'{d}/ac.pem')
    Path(f'{d}/ext').write_text('subjectAltName=IP:127.0.0.1,DNS:localhost\n')
    run('req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-subj', '/CN=localhost',
        '-keyout', f'{d}/srv.key', '-out', f'{d}/srv.csr')
    run('x509', '-req', '-in', f'{d}/srv.csr', '-CA', f'{d}/ac.pem', '-CAkey', f'{d}/ac.key', '-CAcreateserial',
        '-days', '30', '-extfile', f'{d}/ext', '-out', f'{d}/srv.pem')
    run('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-days', '30',
        '-subj', '/CN=localhost', '-addext', 'subjectAltName=IP:127.0.0.1', '-keyout', f'{d}/auto.key',
        '-out', f'{d}/auto.pem')
    # auto-signé sans drapeau d'autorité : la chaîne échoue (UnknownIssuer)
    run('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-days', '30',
        '-subj', '/CN=localhost', '-addext', 'subjectAltName=IP:127.0.0.1', '-addext',
        'basicConstraints=critical,CA:FALSE', '-keyout', f'{d}/feuille.key', '-out', f'{d}/feuille.pem')
    # périmé, et pas encore valide : dates données par « openssl ca » (signés par l'AC d'essai, la
    # validité est vérifiée avant la chaîne)
    Path(f'{d}/index.txt').write_text('')
    Path(f'{d}/serial').write_text('1000\n')
    Path(f'{d}/ca.cnf').write_text(f"""[ca]
default_ca = d
[d]
dir = {d}
database = {d}/index.txt
new_certs_dir = {d}
certificate = {d}/ac.pem
private_key = {d}/ac.key
serial = {d}/serial
default_md = sha256
policy = p
unique_subject = no
copy_extensions = none
x509_extensions = e
[e]
subjectAltName = IP:127.0.0.1
[p]
commonName = supplied
""")
    for nom, debut, fin, ext in (('vieux', '20200101000000Z', '20200201000000Z', 'e'),
                                 ('futur', '20400101000000Z', '20400201000000Z', 'e'),
                                 ('v1', '20200101000000Z', '20400201000000Z', None)):
        a = ['ca', '-batch', '-config', f'{d}/ca.cnf', '-in', f'{d}/srv.csr', '-out', f'{d}/{nom}.pem', '-notext',
             '-startdate', debut, '-enddate', fin]
        if ext is None:  # sans extension : certificat X.509 v1
            Path(f'{d}/ca1.cnf').write_text(Path(f'{d}/ca.cnf').read_text().replace('x509_extensions = e\n', ''))
            a[3] = f'{d}/ca1.cnf'
        run(*a)
        Path(f'{d}/{nom}.key').write_bytes(Path(f'{d}/srv.key').read_bytes())
    # signé par l'AC d'essai, valide, mais pour un autre nom : le nom du caster doit être vérifié
    Path(f'{d}/ext-autre').write_text('subjectAltName=DNS:autre.example\n')
    run('x509', '-req', '-in', f'{d}/srv.csr', '-CA', f'{d}/ac.pem', '-CAkey', f'{d}/ac.key', '-CAcreateserial',
        '-days', '30', '-extfile', f'{d}/ext-autre', '-out', f'{d}/autre.pem')
    Path(f'{d}/autre.key').write_bytes(Path(f'{d}/srv.key').read_bytes())
    return {'autre': (f'{d}/autre.pem', f'{d}/autre.key'),
            'ac': f'{d}/ac.pem', 'srv': (f'{d}/srv.pem', f'{d}/srv.key'), 'auto': (f'{d}/auto.pem', f'{d}/auto.key'),
            'feuille': (f'{d}/feuille.pem', f'{d}/feuille.key'), 'vieux': (f'{d}/vieux.pem', f'{d}/vieux.key'),
            'futur': (f'{d}/futur.pem', f'{d}/futur.key'), 'v1': (f'{d}/v1.pem', f'{d}/v1.key')}


def flux_sonde(now_ms, n_epochs, sats_ok=True, corrupt=0.0):
    out = bytearray(frame(pos1005((4627851.0, 119640.0, 4372993.0))))
    # époques datées de l'heure réelle (GPS, Galileo) : latence de quelques centaines de ms pour les
    # deux programmes, lancés à quelques secondes d'écart
    for i in range(n_epochs):
        out += frame(msm(now_ms - (n_epochs - 1 - i) * 1000, lat=0, cons='GE'), corrupt=random.random() < corrupt)
    return bytes(out)


def mesure_scenario():
    k = random.choice(['icy', 'icy', 'http', '401', 'st', 'garbage', 'close', 'silent', 'refused', 'tls_plain',
                       'tls_close', 'tls_alert', 'tls_badver', 'tls_appdata', 'tls_empty', 'tls_big', 'tls_selfsigned',
                       'tls_feuille', 'tls_vieux', 'tls_futur', 'tls_v1',
                       'icy_cut', 'icy_short'])
    sc = {'kind': k}
    now = int(_time.time() * 1000)
    if k.startswith('icy') or k == 'http':
        data = flux_sonde(now, random.choice([0, 1, 3, 12]), corrupt=random.choice([0, 0, 0.3]))
        cuts = sorted(random.sample(range(1, max(2, len(data))), min(len(data) - 1, random.randrange(0, 4)))) if len(data) > 1 else []
        parts, last = [], 0
        for c in cuts + [len(data)]:
            if c > last:
                parts.append([data[last:c].hex(), random.choice([0.15, 0.3])])
            last = c
        sc['chunks'] = parts
        if k == 'icy_cut':
            sc['kind'] = 'icy'
            sc['end'] = 'close'
        if k == 'icy_short':
            sc['kind'] = 'icy'
            sc['hold'] = 0.2
            sc['end'] = 'close'
    return sc


def comparable(j):
    """Champs d'une Measurement qui ne dépendent pas des horloges."""
    import re
    m = json.loads(j)
    for k in ('connect_ms', 'first_frame_ms', 'duration_ms', 'latency_ms_avg', 'latency_ms_max'):
        m[k] = m[k] is not None
    if m.get('error'):  # heure de la vérification d'un certificat : celle de chaque lancement
        m['error'] = re.sub(r'verification time \d+ \(UNIX\)', 'verification time T (UNIX)', m['error'])
        m['error'] = re.sub(r'\(\d+ seconds (ago|in future)\)', r'(N seconds \1)', m['error'])
    return m


class Prog:
    def __init__(self, argv, cwd=None):
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, cwd=cwd,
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=20000)
    ap.add_argument('--graine', type=int, default=2026)
    ap.add_argument('--mh-gnss', default=None)
    ap.add_argument('--ciel', type=int, default=0)
    ap.add_argument('--doublons', type=int, default=0)
    ap.add_argument('--eph', type=int, default=0)
    ap.add_argument('--archive', type=int, default=0)
    ap.add_argument('--sonde', type=int, default=0)
    ap.add_argument('--mesure', type=int, default=0)
    ap.add_argument('--tmp', default=None, help='dossier des arbres de fichiers (sur disque)')
    a = ap.parse_args()
    a.oracle, a.c = os.path.abspath(a.oracle), os.path.abspath(a.c)
    random.seed(a.graine)
    o, c = Prog([a.oracle]), Prog([a.c])
    ecarts = cas_declares(o, c) if a.n else 0
    fenetres = bancs = 0
    lat = sats = scores100 = 0
    vus = [0, 0]  # commandes où l'écart voulu joue, et réponses du Rust qu'il change
    for i in range(a.n):
        REDUITES.clear()
        if random.random() < 0.1:
            ligne = 'banc ' + banc().encode().hex()
            bancs += 1
        else:
            ref = None if random.random() < 0.3 else (4627851.0 + random.uniform(-1, 1), 119640.0, 4372993.0)
            mp = random.choice(['STN', 'BASE01', 'VBS:sonde 1', 'é'])
            ligne = (f'flux {mp.encode().hex()} {",".join(repr(v) for v in ref) if ref else "-"} '
                     + ','.join(flux(ref)))
        x, y = repondre(o, c, ligne, vus)
        if x.startswith('fenetres ') and x.split(' ')[1] != '-':
            for h in x.split(' ')[1].split(','):
                fenetres += 1
                w = json.loads(bytes.fromhex(h))
                lat += w['latency_ms_avg'] is not None
                sats += sum(w['sats'].values())
                scores100 += w['score'] == 100
        if x != y:
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART cas {i} : {ligne[:200]}')
                xs, ys = x.split(' '), y.split(' ')
                for h1, h2 in zip(xs[1].split(',') if len(xs) > 1 else [x], ys[1].split(',') if len(ys) > 1 else [y]):
                    if h1 != h2:
                        try:
                            print('  Rust', bytes.fromhex(h1).decode()[:900])
                            print('  C   ', bytes.fromhex(h2).decode()[:900])
                        except ValueError:
                            print('  Rust', h1[:300], '\n  C   ', h2[:300])
                        break
                else:
                    print('  Rust', x[:300], '\n  C   ', y[:300])
    # lot B
    n_ciel = n_fen_ciel = tol_ciel = n_dbl = n_dup = tol_dbl = sats_el = 0
    if a.ciel and a.mh_gnss:
        with tempfile.TemporaryDirectory(prefix='hubc-ciel-') as d:
            arch = archives(a.mh_gnss, d)
            for i in range(a.ciel):
                ligne, eg = ciel_cas(arch)
                x, y = o.ask(ligne), c.ask(ligne)
                n_ciel += 1
                if x.startswith('fenetres ') and x.split(' ')[1] != '-':
                    for w in x.split(' ')[1].split(','):
                        n_fen_ciel += 1
                        sats_el += sum(1 for s in json.loads(bytes.fromhex(w.split('/')[0])) if s['el'] is not None)
                r = comparer_ciel(x, y, egalites_de(ligne))
                tol_ciel += r == 1
                if r == 2:
                    ecarts += 1
                    if ecarts <= 10:
                        print(f'ÉCART ciel {i} : {ligne[:160]}')
                        if os.environ.get('COMPARE_QC_DUMP'):
                            Path(os.environ['COMPARE_QC_DUMP'], f'ciel-{i}.txt').write_text(ligne + '\n')
                        for w1, w2 in zip(x.split(' ')[1].split(','), y.split(' ')[1].split(',')):
                            if w1 != w2:
                                for h1, h2 in zip(w1.split('/'), w2.split('/')):
                                    if h1 != h2:
                                        print('  Rust', bytes.fromhex(h1).decode()[:700])
                                        print('  C   ', bytes.fromhex(h2).decode()[:700])
                                        break
                                break
    for i in range(a.doublons):
        ligne, obs = doublons_cas()
        x, y = o.ask(ligne), c.ask(ligne)
        n_dbl += 1
        n_dup += x.count('duplicate')
        poss = doublons_possibles(*obs)
        tx, ty = tuple(x.split(',')), tuple(y.split(','))
        if len(poss) == 1:
            # pas d'égalité : le modèle, l'oracle et le C doivent coïncider exactement
            bon = x == y and tx in poss
        else:
            bon = tx in poss and ty in poss
            tol_dbl += bon and x != y
        if not bon:
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART doublons {i} ({len(poss)} suites possibles)\n  Rust {x}\n  C    {y}')
    # lot C
    n_eph = n_eph_pub = 0
    for i in range(a.eph):
        ligne = eph_cas()
        x, y = o.ask(ligne), c.ask(ligne)
        n_eph += 1
        n_eph_pub += int(x.split(' | ')[1].split(' ')[2]) if ' | ' in x else 0
        if x != y:
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART eph {i} : {ligne[:200]}\n  Rust {x[:600]}\n  C    {y[:600]}')
    n_arch = 0
    resume = {}
    if a.archive:
        with tempfile.TemporaryDirectory(prefix='hubc-arch-', dir=a.tmp) as d:
            for i in range(a.archive):
                rd, cd = os.path.join(d, f'r{i}'), os.path.join(d, f'c{i}')
                os.makedirs(rd)
                os.makedirs(cd)
                ligne = archive_cas(rd, cd)
                avant = etat(rd)
                po, pc = Prog([a.oracle], cwd=rd), Prog([a.c], cwd=cd)
                x, y = po.ask(ligne), pc.ask(ligne)
                po.fin()
                pc.fin()
                er, ec = etat(rd), etat(cd)
                n_arch += 1
                k = ligne.split(' ')[0]
                resume.setdefault(k, [0, 0, 0])
                resume[k][0] += 1
                resume[k][1] += er != avant
                resume.setdefault(k + ' ' + (x.split(' ')[0] if x.split(' ')[0] in ('none', 'panique') else 'ok'), [0, 0, 0])[0] += 1
                resume[k][2] += ' avert ' in x and 'avert -' not in x
                if os.environ.get('COMPARE_QC_VOIR'):
                    print('  ', ligne[:90], '→', x[:60], (bytes.fromhex(x.split('avert ')[1]).decode(errors='replace')[:300] if ' avert ' in x and 'avert -' not in x else ''))
                if x != y or er != ec:
                    ecarts += 1
                    if ecarts <= 10:
                        print(f'ÉCART archive {i} : {ligne[:300]}\n  Rust {x[:400]}\n  C    {y[:400]}')
                        for kk in sorted(set(er) | set(ec)):
                            if er.get(kk) != ec.get(kk):
                                print(f'  {kk!r} : Rust {str(er.get(kk))[:80]} / C {str(ec.get(kk))[:80]}')
                import shutil
                shutil.rmtree(rd)
                shutil.rmtree(cd)
    # lot D
    n_sonde = 0
    genres = {}
    for i in range(a.sonde):
        REDUITES.clear()
        ligne = sonde_cas()
        x, y = repondre(o, c, ligne, vus)
        n_sonde += 1
        g = ligne.split(' ')[0]
        genres[g] = genres.get(g, 0) + 1
        if x != y:
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART {g} {i} : {ligne[:200]}\n  Rust {x[:300]}\n  C    {y[:300]}')
                for h1, h2 in zip(x.split(' '), y.split(' ')):
                    if h1 != h2:
                        try:
                            print('  Rust', bytes.fromhex(h1).decode()[:500], '\n  C   ', bytes.fromhex(h2).decode()[:500])
                        except ValueError:
                            pass
    n_mes = 0
    mes_genres = {}
    if a.mesure:
        with tempfile.TemporaryDirectory(prefix='hubc-tls-', dir=a.tmp) as d:
            certs = certificats(d)
            for i in range(a.mesure + 1):
                REDUITES.clear()
                c_seul = i == a.mesure  # dernier cas : TLS réussi, C seul contre le Rust en clair
                sc = mesure_scenario() if not c_seul else {'kind': 'icy', 'chunks': [[flux_sonde(int(_time.time() * 1000), 12).hex(), 0.15]]}
                k = sc['kind']
                env = {'SERVICE_PROBE_CONNECT_TIMEOUT_S': '1', 'SERVICE_PROBE_MEASURE_S': '2',
                       'SERVICE_PROBE_EPOCHS': random.choice(['3', '5', '100'])}
                if c_seul:
                    env['SERVICE_PROBE_EPOCHS'] = '5'
                route = {'host': '127.0.0.1', 'tls': k.startswith('tls_'), 'public': False}
                if random.random() < 0.3:
                    route['password'] = 'secret'
                    route['user'] = random.choice(['controle', ''])
                gga = None
                if random.random() < 0.5:
                    gga = '$GPGGA,120000.00,4500.0000,N,00300.0000,E,1,12,1.0,100.0,M,0.0,M,,*00' + random.choice(['', '\r\n', ' '])
                mp = random.choice(['NEAR', 'VBS', 'é'])
                tls_cert = {'tls_selfsigned': 'auto', 'tls_feuille': 'feuille', 'tls_vieux': 'vieux', 'tls_futur': 'futur',
                            'tls_v1': 'v1'}
                if k in tls_cert:
                    f = FauxCasterTls({'inner': 'icy', 'chunks': [], 'hold': 0.5}, cert=certs[tls_cert[k]])
                else:
                    # Le Rust reçoit le flux réduit par l'écart voulu ; le C, plus bas, le flux d'origine.
                    ch = sc.get('chunks', [])
                    octets = pour_le_rust([bytes.fromhex(h) for h, _ in ch])
                    f = FauxCaster({**sc, 'chunks': [[b.hex(), t] for b, (_, t) in zip(octets, ch)]})
                route['port'] = f.port
                if k == 'refused':  # port lié mais jamais à l'écoute : connexion refusée
                    f.stop()
                    trou = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                    trou.bind(('127.0.0.1', 0))
                    route['port'] = trou.getsockname()[1]
                v = {'route': route, 'mountpoint': mp, 'env': env}
                if gga:
                    v['gga'] = gga
                x = o.ask('mesure ' + hexj(v))
                rx = list(f.recus)
                f.recus.clear()
                if k not in tls_cert:
                    f.sc = sc
                if c_seul:  # même flux, en TLS (AC privée) pour le C
                    f.stop()
                    f = FauxCasterTls({'inner': 'icy', 'chunks': sc['chunks']}, cert=certs['srv'])
                    route['port'] = f.port
                    route['tls'] = True
                    v['ca_file'] = certs['ac']
                y = c.ask('mesure ' + hexj(v))
                ry = list(f.recus)
                f.stop()
                if k == 'refused':
                    trou.close()
                n_mes += 1
                mes_genres[k if not c_seul else 'tls_ok(C)'] = mes_genres.get(k if not c_seul else 'tls_ok(C)', 0) + 1
                try:
                    cx, cy = comparable(bytes.fromhex(x)), comparable(bytes.fromhex(y))
                except ValueError:
                    cx, cy = x, y
                if cx != cy or rx != ry:
                    ecarts += 1
                    if ecarts <= 10:
                        print(f'ÉCART mesure {i} {k} : {json.dumps(v)[:300]}')
                        print('  Rust', bytes.fromhex(x).decode()[:600] if x and x[0] in '0123456789abcdef' else x)
                        print('  C   ', bytes.fromhex(y).decode()[:600] if y and y[0] in '0123456789abcdef' else y)
                        if rx != ry:
                            print('  requêtes', rx, ry)
            # Nom du caster vérifié (C seul) : un certificat valide de l'AC, mais pour un autre nom,
            # doit être refusé. Sans vérification du nom, la mesure se connecterait.
            f = FauxCasterTls({'inner': 'icy', 'chunks': []}, cert=certs['autre'])
            v = {'route': {'host': '127.0.0.1', 'tls': True, 'public': False, 'port': f.port},
                 'mountpoint': 'NEAR', 'env': {'SERVICE_PROBE_EPOCHS': '3'}, 'ca_file': certs['ac']}
            y = c.ask('mesure ' + hexj(v))
            f.stop()
            try:
                texte = bytes.fromhex(y).decode()
            except ValueError:
                texte = y
            if 'not valid for name' not in texte or '"has_connect":true' in texte.replace(' ', ''):
                ecarts += 1
                print('ÉCART nom du caster non vérifié (certificat pour autre.example accepté) :', texte[:400])
            else:
                mes_genres['tls_autre_nom(C)'] = 1
    if a.sonde or a.mesure:
        print(f'lot D : {n_sonde} cas purs (' + ', '.join(f'{k} {v}' for k, v in sorted(genres.items())) + f'), {n_mes} mesures ('
              + ', '.join(f'{k} {v}' for k, v in sorted(mes_genres.items())) + ')')
    if a.eph or a.archive:
        print(f'lot C : {n_eph} cas « eph » ({n_eph_pub} trames publiées), {n_arch} cas de fichiers '
              + ', '.join(f'{k} {v[0]} ({v[1]} arbres changés, {v[2]} avec avertissement ; '
                          + ', '.join(f'{kk.split(" ")[1]} {vv[0]}' for kk, vv in sorted(resume.items()) if kk.startswith(k + ' '))
                          + ')' for k, v in sorted(resume.items()) if ' ' not in k))
    if a.ciel or a.doublons:
        print(f'lot B : {n_ciel} cas « ciel » ({n_fen_ciel} fenêtres, {sats_el} satellites avec élévation, '
              f'{tol_ciel} égalités de motifs acceptées), {n_dbl} cas « doublons » ({n_dup} verdicts « duplicate », '
              f'{tol_dbl} égalités acceptées)')
    print(f'écart voulu (MSM sans toutes ses mesures) : joue dans {vus[0]} commandes, change {vus[1]} réponses du Rust')
    if a.n >= 1000 and not vus[1]:
        ecarts += 1
        print('ÉCART voulu jamais vu : la déclaration ne sert plus, ou le tirage ne la couvre plus')
    code = c.fin()
    o.fin()
    print(f'compare_qc : {a.n} cas (graine {a.graine}) : {fenetres} fenêtres ({lat} avec latence, '
          f'{sats} satellites comptés, {scores100} à 100), {bancs} bancs, {ecarts} écart(s)')
    if code != 0:
        print(f'mh-qc-cli : code de sortie {code}')
        return 1
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
