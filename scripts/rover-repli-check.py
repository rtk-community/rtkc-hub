#!/usr/bin/env python3
"""Rover de contrôle du repli VRS → base la plus proche (essai `scripts/e2e-repli-vrs.sh`).

S'abonne une seule fois au mountpoint VRS du caster (NTRIP 2, GGA toutes les 2 s), lit les
trames RTCM 3 (CRC vérifié) et note chaque seconde qui le sert, d'après la position de la
dernière trame 1005/1006 reçue :

- « VRS » : la station virtuelle, à moins de 1,5 km du rover (il peut avancer) ;
- le nom de la base dont la 1005 est à moins de 5 m (repli « base la plus proche ») ;
- « ? » sinon.

Il ne se reconnecte jamais : une connexion fermée par le caster est une coupure visible pour
l'usager, l'essai la compte comme un échec (code de sortie 3).

Usage : rover-repli-check.py HÔTE PORT MOUNTPOINT LAT LON H JOURNAL ETAT [NOM=LAT,LON,H …]
         [nord=M_PAR_S]
`nord=2` fait avancer le rover vers le nord à 2 m/s (un engin au travail) : le caster ne
recalcule la base la plus proche d'un rover immobile que toutes les deux minutes.
JOURNAL reçoit une ligne par seconde (heure, octets, source, distance en km, âge de la
dernière 1005) ; ETAT, réécrit chaque seconde, la dernière de ces lignes.
"""
import math
import os
import socket
import sys
import time


def ecef(lat, lon, h):
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo),
            (n * (1 - e2) + h) * math.sin(la))


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def bits(buf, pos, n, signe=False):
    v = 0
    for i in range(pos, pos + n):
        v = (v << 1) | ((buf[i // 8] >> (7 - i % 8)) & 1)
    if signe and v & (1 << (n - 1)):
        v -= 1 << n
    return v


def position_1005(charge):
    """(type, identifiant, (X, Y, Z)) d'une 1005/1006, sinon None."""
    if len(charge) < 19:
        return None
    t = bits(charge, 0, 12)
    if t not in (1005, 1006):
        return None
    ident = bits(charge, 12, 12)
    x = bits(charge, 34, 38, True) * 1e-4
    y = bits(charge, 74, 38, True) * 1e-4
    z = bits(charge, 114, 38, True) * 1e-4
    return t, ident, (x, y, z)


def gga(lat, lon, h):
    t = time.gmtime()
    la, lo = abs(lat), abs(lon)
    corps = "GPGGA,%02d%02d%02d.00,%02d%09.6f,%s,%03d%09.6f,%s,1,12,0.8,%.1f,M,0.0,M,," % (
        t.tm_hour, t.tm_min, t.tm_sec, int(la), (la - int(la)) * 60, "N" if lat >= 0 else "S",
        int(lo), (lo - int(lo)) * 60, "E" if lon >= 0 else "W", h)
    cs = 0
    for c in corps:
        cs ^= ord(c)
    return "$%s*%02X" % (corps, cs)


def main():
    hote, port, mp = sys.argv[1], int(sys.argv[2]), sys.argv[3]
    lat, lon, h = float(sys.argv[4]), float(sys.argv[5]), float(sys.argv[6])
    journal, etat = sys.argv[7], sys.argv[8]
    bases = {}
    nord = 0.0
    for arg in sys.argv[9:]:
        nom, pos = arg.split("=", 1)
        if nom == "nord":
            nord = float(pos)
            continue
        bases[nom] = ecef(*(float(v) for v in pos.split(",")))
    lat0, depart = lat, time.time()
    moi = ecef(lat, lon, h)
    s = socket.create_connection((hote, port), timeout=10)
    s.sendall((f"GET /{mp} HTTP/1.1\r\nHost: {hote}\r\nNtrip-Version: Ntrip/2.0\r\n"
               f"User-Agent: NTRIP rover-repli-check\r\nNtrip-GGA: {gga(lat, lon, h)}\r\n"
               "Connection: close\r\n\r\n").encode())
    tampon = b""
    while b"\r\n\r\n" not in tampon:
        c = s.recv(4096)
        if not c:
            print("réponse vide du caster", file=sys.stderr)
            return 2
        tampon += c
    entete, tampon = tampon.split(b"\r\n\r\n", 1)
    if not entete.startswith(b"HTTP/1.1 200") and not entete.startswith(b"ICY 200"):
        print("refusé :", entete.decode(errors="replace"), file=sys.stderr)
        return 2
    chunked = b"transfer-encoding: chunked" in entete.lower()
    s.settimeout(1.0)
    brut = b""        # flux après le découpage HTTP
    octets = 0
    source, dist_km, vu = "-", float("nan"), None
    derniere_gga = 0.0
    derniere_ligne = 0.0
    j = open(journal, "a", buffering=1)
    while True:
        maintenant = time.time()
        if nord:
            # Un degré de latitude : 111,2 km.
            lat = lat0 + nord * (maintenant - depart) / 111200.0
            moi = ecef(lat, lon, h)
        if maintenant - derniere_gga >= 2:
            s.sendall((gga(lat, lon, h) + "\r\n").encode())
            derniere_gga = maintenant
        try:
            c = s.recv(65536)
            if not c:
                j.write(f"{maintenant:.1f},{octets},COUPURE,,\n")
                print("connexion fermée par le caster", file=sys.stderr)
                return 3
            tampon += c
        except socket.timeout:
            pass
        if chunked:
            while True:
                fin = tampon.find(b"\r\n")
                if fin < 0:
                    break
                try:
                    n = int(tampon[:fin].split(b";")[0], 16)
                except ValueError:
                    print("découpage HTTP illisible", file=sys.stderr)
                    return 2
                if len(tampon) < fin + 2 + n + 2:
                    break
                brut += tampon[fin + 2:fin + 2 + n]
                tampon = tampon[fin + 2 + n + 2:]
        else:
            brut += tampon
            tampon = b""
        while True:
            i = brut.find(b"\xd3")
            if i < 0:
                brut = b""
                break
            brut = brut[i:]
            if len(brut) < 3:
                break
            n = ((brut[1] & 3) << 8) | brut[2]
            if len(brut) < n + 6:
                break
            trame = brut[:n + 6]
            if crc24q(trame[:n + 3]) != int.from_bytes(trame[n + 3:n + 6], "big"):
                brut = brut[1:]
                continue
            octets += n + 6
            p = position_1005(trame[3:n + 3])
            if p:
                _, _, xyz = p
                dist_km = math.dist(xyz, moi) / 1000
                vu = maintenant
                source = "VRS" if dist_km < 1.5 else "?"
                for nom, b in bases.items():
                    if math.dist(xyz, b) < 5:
                        source = nom
            brut = brut[n + 6:]
        if maintenant - derniere_ligne >= 1:
            age = maintenant - vu if vu else float("nan")
            ligne = f"{maintenant:.1f},{octets},{source},{dist_km:.3f},{age:.1f}"
            j.write(ligne + "\n")
            with open(etat + ".tmp", "w") as e:
                e.write(ligne + "\n")
            os.replace(etat + ".tmp", etat)
            derniere_ligne = maintenant


if __name__ == "__main__":
    sys.exit(main())
