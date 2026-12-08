#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Vecteurs bzip2 de référence pour tests/test_grib2.c (décodeur src/grib2_bz2.c).

Emploi : grib2_bz2_vecteurs.py DOSSIER

Fabrique dans DOSSIER des fichiers SYNTHÉTIQUES (aucune donnée réelle, aucun réseau) et compresse
chacun, ainsi que les messages « *.grib2 » que l'essai y a déjà écrits, avec le module bz2 de Python
(libbz2) : une référence indépendante de notre décodeur. Pour chaque fichier X, l'essai décompresse
X.bz2 et compare à X. Tout est déterministe (générateur à graine fixe).
"""
import bz2
import os
import random
import sys


def synthetiques():
    g = random.Random(20261216)
    oui = bytes(g.getrandbits(8) for _ in range(20000))
    yield "vide.bin", b"", 9
    yield "un-octet.bin", b"\x00", 9
    yield "aleatoire.bin", oui, 9
    yield "zeros.bin", bytes(300000), 9
    # suites de 1 à 600 octets égaux : toutes les longueurs du codage des répétitions (4, 5, 255, 259...)
    yield "suites.bin", b"".join(bytes([i % 251]) * i for i in range(1, 600)), 9
    yield "suites-bornes.bin", b"a" * 3 + b"b" * 4 + b"c" * 5 + b"d" * 258 + b"e" * 259 + b"f" * 260 + b"a" * 4, 9
    yield "texte.bin", b"".join(b"ligne %d : pression %d Pa\n" % (i, 90000 + i * 7 % 5000) for i in range(4000)), 6
    # un seul octet présent, puis les 256 : tables des octets présents
    yield "un-symbole.bin", b"\xff" * 5000, 1
    yield "256-symboles.bin", bytes(range(256)) * 40, 9
    # plusieurs blocs : niveau 1 (blocs de 100 000 octets) sur 450 000 octets peu compressibles
    yield "blocs-niveau1.bin", bytes(g.getrandbits(8) & 0x3F for _ in range(450000)), 1
    # plus d'un bloc au niveau 9
    yield "blocs-niveau9.bin", bytes((i * i >> 7) & 0xFF for i in range(1200000)), 9
    # champ lisse sur 16 bits, comme une section de données
    yield "champ16.bin", b"".join(int(30000 + 2000 * ((i % 400) / 400.0) + (i // 400)).to_bytes(2, "big") for i in range(160000)), 9


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    dossier = sys.argv[1]
    os.makedirs(dossier, exist_ok=True)
    n = 0
    for nom, donnees, niveau in synthetiques():
        with open(os.path.join(dossier, nom), "wb") as f:
            f.write(donnees)
        with open(os.path.join(dossier, nom + ".bz2"), "wb") as f:
            f.write(bz2.compress(donnees, niveau))
        n += 1
    # deux flux collés (comme le fait « cat a.bz2 b.bz2 » ou pbzip2)
    a, b = b"premier flux\n" * 100, bytes(range(256)) * 3
    with open(os.path.join(dossier, "deux-flux.bin"), "wb") as f:
        f.write(a + b)
    with open(os.path.join(dossier, "deux-flux.bin.bz2"), "wb") as f:
        f.write(bz2.compress(a, 9) + bz2.compress(b, 1))
    n += 1
    for nom in sorted(os.listdir(dossier)):
        if nom.endswith(".grib2"):
            with open(os.path.join(dossier, nom), "rb") as f:
                donnees = f.read()
            with open(os.path.join(dossier, nom + ".bz2"), "wb") as f:
                f.write(bz2.compress(donnees, 9))
            n += 1
    print("grib2_bz2_vecteurs : %d fichiers compressés par libbz2 dans %s" % (n, dossier))


if __name__ == "__main__":
    main()
