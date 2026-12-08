#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Compare le lecteur de grilles du hub C (src/raster.c) à PROJ sur de VRAIES grilles.

Pour chaque grille du dossier (fichiers de PROJ-data, voir deploy/altimetrie/installer-grilles.py),
tire des points au hasard (graine fixe) dans son emprise, interpole avec
`test-altimetrie --grille` et avec `cct +proj=vgridshift +grids=… +multiplier=1` (PROJ), puis
donne l'écart le plus grand. Un point que PROJ ne sait pas interpoler (valeur absente, hors de la
grille) doit être refusé aussi par le hub : jamais de nombre inventé. Lambert-93 : même chose
contre `cs2cs EPSG:4171 EPSG:2154`.

    python3 -I tools/compare_alti_proj.py build/test-altimetrie-san DOSSIER [points]

Outil local (PROJ et les grilles entières ne sont pas dans la CI) ; résultats dans
docs/hub-c/altimetrie.md.
"""
import random
import struct
import subprocess
import sys
from pathlib import Path

GRILLES = ['fr_ign_RAF20.tif', 'fr_ign_RAC23.tif', 'fr_ign_RAF18b.tif', 'fr_ign_RAGTBT2016.tif',
           'fr_ign_RAMART2016.tif', 'fr_ign_RAR07_bl.tif', 'fr_ign_ggguy15.tif', 'fr_ign_ggm23v2.tif',
           'fr_ign_RASPM2018.tif', 'us_nga_egm08_25.tif', 'us_nga_egm96_15.tif']


def emprise(chemin):
    """(lon_min, lon_max, lat_min, lat_max) des centres des nœuds, d'après gdal-like lecture minimale."""
    b = Path(chemin).read_bytes()[:65536]
    bo = '<' if b[:2] == b'II' else '>'
    off = struct.unpack(bo + 'I', b[4:8])[0]
    n = struct.unpack(bo + 'H', b[off:off + 2])[0]
    tags = {}
    tailles = {1: 1, 2: 1, 3: 2, 4: 4, 11: 4, 12: 8, 16: 8}
    fmts = {1: 'B', 2: 'c', 3: 'H', 4: 'I', 11: 'f', 12: 'd', 16: 'Q'}
    for i in range(n):
        e = off + 2 + 12 * i
        tag, typ, cnt = struct.unpack(bo + 'HHI', b[e:e + 8])
        t = tailles.get(typ, 1) * cnt
        p = e + 8 if t <= 4 else struct.unpack(bo + 'I', b[e + 8:e + 12])[0]
        if typ in fmts and typ != 2 and p + t <= len(b):
            tags[tag] = struct.unpack(bo + fmts[typ] * cnt, b[p:p + t])
    w, h = tags[256][0], tags[257][0]
    sx, sy = tags[33550][0], tags[33550][1]
    x0, y0 = tags[33922][3], tags[33922][4]
    # Les grilles de PROJ-data sont en pixel-is-point : le point d'attache est le centre du nœud.
    return x0, x0 + (w - 1) * sx, y0 - (h - 1) * sy, y0


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    prog, dossier = sys.argv[1], Path(sys.argv[2])
    npts = int(sys.argv[3]) if len(sys.argv) > 3 else 2000
    rnd = random.Random(20261213)
    pire = 0.0
    for nom in GRILLES:
        f = dossier / nom
        if not f.exists():
            print(f'{nom} : absente, sautée')
            continue
        lo0, lo1, la0, la1 = emprise(f)
        global_ = lo1 - lo0 > 359.0
        pts = []
        for _ in range(npts):
            pts.append((rnd.uniform(lo0, lo1 if not global_ else lo0 + 360.0), rnd.uniform(la0, la1)))
        if global_:  # quelques points sur la couture et sur les nœuds
            pts += [(179.99, 10.0), (-179.99, 10.0), (180.0, 0.0), (-180.0, 45.0), (0.0, 90.0), (0.0, -90.0)]
        entree = ''.join(f'{x:.10f} {y:.10f}\n' for x, y in pts)
        nous = subprocess.run([prog, '--grille', str(f)], input=entree, capture_output=True, text=True,
                              check=True).stdout.split('\n')
        proj = subprocess.run(['cct', '-d', '9', '+proj=vgridshift', f'+grids={f}', '+multiplier=1'],
                              input=''.join(f'{x:.10f} {y:.10f} 0\n' for x, y in pts), capture_output=True,
                              text=True, check=True).stdout.split('\n')
        proj = [ligne for ligne in proj if ligne.strip() and not ligne.lstrip().startswith('(')]
        ecart, n_ok, n_refus, desaccords = 0.0, 0, 0, 0
        for i in range(len(pts)):
            a = nous[i].strip()
            c = proj[i].split()
            v = float(c[2]) if len(c) >= 3 and not c[0].startswith('#') else float('inf')
            proj_ok = abs(v) < 1e5
            if a[:1].isdigit() or a[:1] == '-':
                if proj_ok:
                    ecart = max(ecart, abs(float(a) - v))
                    n_ok += 1
                else:
                    desaccords += 1
                    print(f'  {nom} {pts[i]} : hub {a}, PROJ refuse')
            else:
                if proj_ok:
                    desaccords += 1
                    print(f'  {nom} {pts[i]} : hub refuse ({a}), PROJ {v}')
                else:
                    n_refus += 1
        pire = max(pire, ecart)
        print(f'{nom} : {n_ok} points comparés, écart max {ecart:.2e} m ; {n_refus} refusés des deux côtés ; '
              f'{desaccords} désaccord(s)')
    # Lambert-93.
    pts = [(rnd.uniform(41.3, 51.1), rnd.uniform(-5.2, 9.6)) for _ in range(npts)]
    nous = subprocess.run([prog, '--lambert93'], input=''.join(f'{a:.10f} {o:.10f}\n' for a, o in pts),
                          capture_output=True, text=True, check=True).stdout.split('\n')
    proj = subprocess.run(['cs2cs', '-f', '%.6f', 'EPSG:4171', 'EPSG:2154'],
                          input=''.join(f'{a:.10f} {o:.10f}\n' for a, o in pts), capture_output=True, text=True,
                          check=True).stdout.split('\n')
    e = 0.0
    for i in range(len(pts)):
        x, y = map(float, nous[i].split())
        px, py = map(float, proj[i].split()[:2])
        e = max(e, abs(x - px), abs(y - py))
    print(f'Lambert-93 : {len(pts)} points, écart max {e:.2e} m')
    return 0


if __name__ == '__main__':
    sys.exit(main())
