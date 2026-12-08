#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Oracle indépendant de src/srtm.c pour tests/test_srtm.c : découpe l'extrait commité et calcule
les altitudes attendues depuis la tuile ENTIÈRE (pas depuis l'extrait), par une autre écriture du
calcul (numpy.interp le long de la longitude sur les deux lignes encadrantes, puis le long de la
latitude).

  python3 -I oracle.py N31W008.hgt   # tuile skadi décompressée (voir LISEZMOI.md)

Écrit N31W008_toubkal_r3368_c290_32x32.bin (à côté de ce fichier) et imprime les points attendus.
"""
import sys
from pathlib import Path

import numpy as np

R0, C0, N = 3368, 290, 32
COTE = 3601
LAT0, LON0 = 31, -8

POINTS = [
    # (latitude, longitude, nom)
    (31.0596, -7.9156, 'sommet du Toubkal (coordonnées publiées, arrondies)'),
    (32 - 3383 / 3600, -8 + 305 / 3600, 'point le plus haut de la tuile, sur un nœud'),
    (31.0630, -7.9115, 'versant nord-est'),
    (31.0562, -7.9112, 'versant sud-est'),
    (31.0640, -7.9190, 'nord-ouest de l’extrait'),
    (31.0575, -7.9150, 'milieu sud'),
]


def main():
    a = np.fromfile(sys.argv[1], dtype='>i2')
    assert a.size == COTE * COTE
    a = a.reshape(COTE, COTE)
    out = Path(__file__).resolve().parent / f'N31W008_toubkal_r{R0}_c{C0}_{N}x{N}.bin'
    out.write_bytes(a[R0:R0 + N, C0:C0 + N].astype('>i2').tobytes())
    for lat, lon, nom in POINTS:
        y = (LAT0 + 1 - lat) * (COTE - 1)
        x = (lon - LON0) * (COTE - 1)
        r = int(np.floor(y))
        cols = np.arange(COTE, dtype=float)
        haut = np.interp(x, cols, a[r].astype(float))
        bas = np.interp(x, cols, a[r + 1].astype(float))
        h = np.interp(y, [r, r + 1], [haut, bas])
        assert R0 <= r and r + 1 < R0 + N and C0 <= int(np.floor(x)) < C0 + N - 1, nom
        print(f'\t{{{lat!r}, {lon!r}, {h:.6f}}}, /* {nom} */')


if __name__ == '__main__':
    main()
