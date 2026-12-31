# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vecteurs RTCM locaux. Un satellite, deux signaux GPS, mesures fines nulles."""
from mesure import crc24q


def enveloppe(bits):
    taille = (len(bits) + 7) // 8
    donnees = int(bits.ljust(taille * 8, "0"), 2).to_bytes(taille, "big")
    trame = b"\xd3" + taille.to_bytes(2, "big") + donnees
    return trame + crc24q(trame).to_bytes(3, "big")


def reference(dx=0):
    def axe(n):
        return f"{n % (1 << 38):038b}"

    # Coordonnées annoncées en dixièmes de millimètre.
    bits = f"{1005:012b}{23:012b}" + "0000001000"
    return enveloppe(bits + axe(45113800000 + dx) + "00" + axe(2364310000) + "00" + axe(44875600000))


def observation(tow, numero=1077, suite=False, double=True):
    bits = f"{numero:012b}{23:012b}{tow:030b}{int(suite)}" + "0" * 18
    bits += "1" + "0" * 63 + "01000001" + "0" * 24 + ("11" if double else "10")
    bits += f"{70:08b}" + ("0000" if numero == 1077 else "") + f"{128:010b}"
    bits += "0" * (14 if numero == 1077 else 0)
    return enveloppe(bits + "0" * ((80 if numero == 1077 else 48) * (2 if double else 1)))
