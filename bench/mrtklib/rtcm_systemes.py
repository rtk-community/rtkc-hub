#!/usr/bin/env python3
"""Garde, dans un enregistrement RTCM 3, les messages des seules constellations demandées.

  rtcm_systemes.py ENTRÉE.rtcm SORTIE.rtcm G,E

Retirés : observations (anciens messages et MSM) et éphémérides des constellations non demandées,
ainsi que les biais GLONASS (1230) si GLONASS n'est pas demandé. Gardés tels quels : messages de
station (1005/1006/1007/1008/1033…), messages propriétaires et inconnus. Les trames gardées sont
recopiées octet pour octet (CRC inchangé). Sert au banc de ligne de base nulle : `gnss-ppp ppk`
n'a pas d'option de constellations ; le tri est fait en amont, identique pour les deux moteurs.

Bibliothèque standard seulement.
"""
import sys

from rtcm1005 import bits, crc24q

# Messages propres à chaque constellation (RTCM 3.3) : observations anciennes, MSM1-7, éphémérides.
PAR_SYSTEME = {
    "G": set(range(1001, 1005)) | set(range(1071, 1078)) | {1019},
    "R": set(range(1009, 1013)) | set(range(1081, 1088)) | {1020, 1230},
    "S": set(range(1101, 1108)),
    "E": set(range(1091, 1098)) | {1045, 1046},
    "J": set(range(1111, 1118)) | {1044},
    "C": set(range(1121, 1128)) | {1042},
    "I": set(range(1131, 1138)) | {1041},
}
TOUS = set().union(*PAR_SYSTEME.values())


def trames(data):
    """(numéro de message, trame complète) des trames RTCM 3 valides, dans l'ordre."""
    i = 0
    while i + 6 <= len(data):
        if data[i] != 0xD3:
            i += 1
            continue
        n = ((data[i + 1] & 3) << 8) | data[i + 2]
        end = i + 3 + n + 3
        if end > len(data):
            break
        frame = data[i:end]
        if crc24q(frame[:-3]) != int.from_bytes(frame[-3:], "big"):
            i += 1
            continue
        yield (bits(frame[3:-3], 0, 12) if n >= 2 else 0), frame
        i = end


def systemes(spec):
    lettres = [s.strip().upper() for s in spec.split(",") if s.strip()]
    inconnues = [s for s in lettres if s not in PAR_SYSTEME]
    if not lettres or inconnues:
        raise ValueError("systèmes attendus parmi %s (reçu : %s)" % (",".join(PAR_SYSTEME), spec))
    return lettres


def filtrer(data, lettres):
    garder = set().union(*(PAR_SYSTEME[s] for s in lettres))
    out = bytearray()
    gardees = retirees = 0
    for num, frame in trames(data):
        if num in TOUS and num not in garder:
            retirees += 1
            continue
        out += frame
        gardees += 1
    return bytes(out), gardees, retirees


def main(argv):
    if len(argv) != 4:
        print(__doc__.strip().splitlines()[2].strip(), file=sys.stderr)
        return 2
    try:
        lettres = systemes(argv[3])
    except ValueError as e:
        print(e, file=sys.stderr)
        return 2
    out, gardees, retirees = filtrer(open(argv[1], "rb").read(), lettres)
    open(argv[2], "wb").write(out)
    print("%s : %d trames gardées, %d retirées (%s)" % (argv[2], gardees, retirees, ",".join(lettres)))
    return 0 if gardees else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
