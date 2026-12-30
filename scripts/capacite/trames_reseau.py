# SPDX-License-Identifier: AGPL-3.0-or-later
"""Trames de transport synthétiques. Ne pas employer pour un calcul de position."""
from functools import lru_cache
import math


def entree(i):
    n = i << 16
    for _ in range(8):
        n = (n << 1) ^ (0x1864cfb if n & 0x800000 else 0)
    return n


TABLE = tuple(map(entree, range(256)))


def crc24q(d):
    r = 0
    for x in d:
        r = ((r << 8) & 0xffffff) ^ TABLE[(r >> 16) ^ x]
    return r


def bits(*champs):
    v = taille = 0
    for n, x in champs:
        if not -(1 << (n-1)) <= x < (1 << n):
            raise ValueError('champ hors limites')
        v = (v << n) | (x & ((1 << n)-1))
        taille += n
    return (v << (-taille % 8)).to_bytes((taille+7)//8, 'big')


def rtcm(corps):
    if not 2 <= len(corps) <= 1023:
        raise ValueError('longueur RTCM')
    trame = b'\xd3'+len(corps).to_bytes(2, 'big')+corps
    return trame+crc24q(trame).to_bytes(3, 'big')


def reference(i, lat, lon):
    phi, lam = math.radians(lat), math.radians(lon)
    e2 = 6.6943799901413165e-3
    n = 6378137/math.sqrt(1-e2*math.sin(phi)**2)
    r = (n+100)*math.cos(phi)
    x, y, z = [round(a*10000) for a in (r*math.cos(lam), r*math.sin(lam),
                                        (n*(1-e2)+100)*math.sin(phi))]
    return rtcm(bits((12,1005), (12,i%4096), (6,0), (4,8), (38,x), (2,0), (38,y), (2,0), (38,z)))


@lru_cache(maxsize=2)
def signaux(msm):
    # Douze satellites GPS avec un signal L1 chacun. Les champs sont groupés
    # par grandeur, puis par satellite. Même charge utile à chaque répétition.
    if msm not in (4,7):
        raise ValueError('MSM attendu')
    ext = msm == 7
    largeurs = (20,24,10,1,10,15) if ext else (15,22,4,1,6)
    mesures = (0,0,1,0,640,0) if ext else (0,0,1,0,40)
    sats = [(8,70+j) for j in range(12)]
    if ext:
        sats += [(4,0)]*12
    sats += [(10,100)]*12
    if ext:
        sats += [(14,0)]*12
    return tuple(sats + [champ for champ in zip(largeurs, mesures) for _ in range(12)])


def observation(i, msm, gps_ms):
    return rtcm(bits((12,1070+msm), (12,i%4096), (30,gps_ms%604800000),
                     (19,0), (64,4095 << 52), (32,1 << 30), (12,4095), *signaux(msm)))


def texte(i, utc, numero, taille):
    # Message 1029. Le texte ASCII donne le numéro complet même après
    # bouclage de l'identifiant RTCM à 12 bits. Aucun octet de bourrage hors RTCM.
    n = taille-15
    s = f'B{i:05d}/{utc:010d}/{numero:02d}'.encode('ascii')
    if not len(s) <= n <= 127:
        raise ValueError('taille du texte')
    return rtcm(bits((12,1029), (12,i%4096), (16,40587+utc//86400),
                     (17,utc%86400), (7,n), (8,n))+s.ljust(n,b' '))


def seconde(base, utc):
    """Un lot par seconde GPS, découpé en trames complètes, débit exact."""
    i = int(base['mp'][1:])
    if not 1 <= i <= 10000 or base['octets_s'] not in (500,1000,1500):
        raise ValueError('source du banc')
    ref = reference(i,base['lat'],base['lon'])
    msm = observation(i,base['msm'],(utc+18-315964800)*1000)
    reste = base['octets_s']-len(msm)-len(ref)
    nombre = math.ceil(reste/142)
    q,r = divmod(reste,nombre)
    remplissage = [texte(i,utc,j,q+(j < r)) for j in range(nombre)]
    return [ref,msm,*remplissage]


class Lecteur:
    def __init__(self):
        self.attente = bytearray()

    def lire(self, data):
        self.attente.extend(data)
        while len(self.attente) >= 3:
            if self.attente[0] != 211 or self.attente[1] & 252:
                raise ValueError('en-tête RTCM')
            n = int.from_bytes(self.attente[1:3],'big')+6
            if len(self.attente) < n:
                return
            trame = bytes(self.attente[:n])
            del self.attente[:n]
            if n < 8 or crc24q(trame):
                raise ValueError('CRC RTCM')
            yield trame


def pause(debut, fin, coupures):
    """Ne retirer que les portions imposées à la source effectivement suivie."""
    if fin < debut:
        raise ValueError('horloge revenue en arrière')
    n = fin-debut
    borne = debut
    for a,b in sorted(coupures):
        if b < a:
            raise ValueError('bornes de coupure')
        n -= max(0, min(b, fin)-max(borne, a))
        borne = max(borne,b)
    return n
