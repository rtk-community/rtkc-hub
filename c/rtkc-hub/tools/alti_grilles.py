#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Grilles d'essai de l'altimétrie (src/raster.c, src/geoide.c, src/relief.c), sans dépendance.

  python3 -I tools/alti_grilles.py synthetiques DOSSIER
      Grilles SYNTHÉTIQUES, valeurs calculées à la main (fonctions affines : l'interpolation
      bilinéaire les rend exactement) : GeoTIFF de toutes les sortes lues (tuiles ou bandes, sans
      compression, DEFLATE, LZW ; prédicteurs 1, 2, 3 ; petit- ou gros-boutiste ; pixel-is-point ou
      pixel-is-area ; entiers 16 bits, réels 32 et 64 bits ; valeur absente), GTX (dont une grille
      mondiale de 0 à 360°), ASCII Grid (corner et center), dalles Copernicus de part et d'autre de
      50° N (changement du pas en longitude), dalles IGN 5 m et 25 m en Lambert-93. Le fichier
      `attendus.json` du dossier donne, pour chaque point d'essai, la valeur calculée ici.

  python3 -I tools/alti_grilles.py extraits SOURCES SORTIE
      Extraits des VRAIES grilles de PROJ-data (fr_ign_RAF20.tif, us_nga_egm08_25.tif,
      us_nga_egm96_15.tif du dossier SOURCES) autour de Paris, écrits en GeoTIFF et en GTX dans
      SORTIE (tests/donnees/altimetrie). Les valeurs attendues viennent de `cct` (PROJ), voir le
      LISEZMOI.md du dossier.

Écrit pour le hub d'après les descriptions publiques des formats (TIFF 6.0, GeoTIFF 1.1, GTX,
ESRI ASCII Grid). Rien n'est téléchargé.
"""
import json
import math
import os
import struct
import sys
import zlib
from pathlib import Path

# ------------------------------------------------------------------ écriture TIFF


def lzw(data):
    """Codage LZW de TIFF (codes de 9 à 12 bits, poids fort d'abord, changement de largeur anticipé)."""
    out, acc, nb = bytearray(), 0, 0

    def emettre(code, largeur):
        nonlocal acc, nb
        acc = (acc << largeur) | code
        nb += largeur
        while nb >= 8:
            nb -= 8
            out.append((acc >> nb) & 0xFF)

    table = {bytes([i]): i for i in range(256)}
    suivant, largeur = 258, 9
    emettre(256, largeur)
    w = b''
    for b in data:
        wc = w + bytes([b])
        if wc in table:
            w = wc
            continue
        emettre(table[w], largeur)
        table[wc] = suivant
        suivant += 1
        # Le décodeur ajoute son entrée un code plus tard et change de largeur à 2^n - 1 :
        # pour le codeur, c'est à 2^n (« early change » de TIFF).
        if suivant == (1 << largeur) and largeur < 12:
            largeur += 1
        if suivant >= 4093:
            emettre(256, largeur)
            table = {bytes([i]): i for i in range(256)}
            suivant, largeur = 258, 9
        w = bytes([b])
    if w:
        emettre(table[w], largeur)
        # Le décodeur ajoute aussi une entrée après ce code : même changement de largeur.
        suivant += 1
        if suivant == (1 << largeur) and largeur < 12:
            largeur += 1
    emettre(257, largeur)
    if nb:
        out.append((acc << (8 - nb)) & 0xFF)
    return bytes(out)


FORMATS = {'f4': (3, 32, 'f'), 'f8': (3, 64, 'd'), 'i2': (2, 16, 'h'), 'u2': (1, 16, 'H'), 'i4': (2, 32, 'i')}


def coder_morceau(vals, w, h, fmt, pred, bo):
    """Octets d'un morceau (w × h valeurs, ligne par ligne) avec le prédicteur `pred`."""
    _, bits, c = FORMATS[fmt]
    k = bits // 8
    out = bytearray()
    for y in range(h):
        ligne = vals[y * w:(y + 1) * w]
        if pred == 3:
            octets = b''.join(struct.pack('>' + c, v) for v in ligne)  # poids fort d'abord
            plans = bytearray()
            for o in range(k):
                plans += bytes(octets[i * k + o] for i in range(w))
            dif = bytearray(len(plans))
            prec = 0
            for i, x in enumerate(plans):
                dif[i] = (x - prec) & 0xFF
                prec = x
            out += dif
        elif pred == 2:
            mask = (1 << bits) - 1
            brut = [v & mask for v in ligne]
            d = [brut[0]] + [(brut[i] - brut[i - 1]) & mask for i in range(1, w)]
            cu = 'H' if bits == 16 else 'I'
            out += b''.join(struct.pack(bo + cu, x) for x in d)
        else:
            out += b''.join(struct.pack(bo + c, v) for v in ligne)
    return bytes(out)


def tiff(path, w, h, vals, fmt='f4', tuile=None, rps=None, comp=8, pred=3, bo='<', attache=(0.0, 0.0),
         pas=(1.0, 1.0), point=True, vide=None, meta=None, planar=1):
    """GeoTIFF à une bande. `vals` : liste de h × w valeurs, ligne 0 au nord. `attache` : (x, y) du
    centre (point) ou du coin (area) du pixel (0, 0)."""
    sorte, bits, _ = FORMATS[fmt]
    morceaux = []
    if tuile:
        tw, th = tuile
        for ty in range(0, h, th):
            for tx in range(0, w, tw):
                m = []
                for y in range(th):
                    for x in range(tw):
                        yy, xx = min(ty + y, h - 1), min(tx + x, w - 1)  # bords complétés
                        m.append(vals[yy * w + xx])
                morceaux.append((m, tw, th))
    else:
        r = rps or h
        for y0 in range(0, h, r):
            hh = min(r, h - y0)
            morceaux.append((vals[y0 * w:(y0 + hh) * w], w, hh))
    donnees = []
    for m, mw, mh in morceaux:
        b = coder_morceau(m, mw, mh, fmt, pred, bo)
        if comp in (8, 32946):
            b = zlib.compress(b)
        elif comp == 5:
            b = lzw(b)
        donnees.append(b)
    tags = {256: (3, [w]), 257: (3, [h]), 258: (3, [bits]), 259: (3, [comp]), 262: (3, [1]), 277: (3, [1]),
            284: (3, [planar]), 317: (3, [pred]), 339: (3, [sorte]),
            33550: (12, [pas[0], pas[1], 0.0]), 33922: (12, [0.0, 0.0, 0.0, attache[0], attache[1], 0.0]),
            34735: (3, [1, 1, 0, 2, 1024, 0, 1, 2, 1025, 0, 1, 2 if point else 1])}
    if tuile:
        tags[322] = (3, [tuile[0]])
        tags[323] = (3, [tuile[1]])
    else:
        tags[278] = (3, [rps or h])
    if vide is not None:
        tags[42113] = (2, (str(vide) + '\0').encode())
    if meta is not None:
        tags[42112] = (2, (meta + '\0').encode())
    # Disposition : en-tête, données, IFD, valeurs longues.
    corps = bytearray(b'II*\0' if bo == '<' else b'MM\0*')
    corps += b'\0\0\0\0'
    offs, tailles = [], []
    for b in donnees:
        offs.append(len(corps))
        tailles.append(len(b))
        corps += b
        if len(corps) % 2:
            corps += b'\0'
    tags[324 if tuile else 273] = (4, offs)
    tags[325 if tuile else 279] = (4, tailles)
    ifd = len(corps)
    struct.pack_into(bo + 'I', corps, 4, ifd)
    cles = sorted(tags)
    taille_ifd = 2 + 12 * len(cles) + 4
    extra = bytearray()
    entrees = bytearray(struct.pack(bo + 'H', len(cles)))
    for t in cles:
        ty, v = tags[t]
        if ty == 2:
            brut, n = bytes(v), len(v)
        else:
            c = {3: 'H', 4: 'I', 12: 'd'}[ty]
            brut, n = b''.join(struct.pack(bo + c, x) for x in v), len(v)
        if len(brut) <= 4:
            val = brut + b'\0' * (4 - len(brut))
        else:
            val = struct.pack(bo + 'I', ifd + taille_ifd + len(extra))
            extra += brut
            if len(extra) % 2:
                extra += b'\0'
        entrees += struct.pack(bo + 'HHI', t, ty, n) + val
    entrees += b'\0\0\0\0'
    corps += entrees + extra
    Path(path).write_bytes(bytes(corps))


def gtx(path, lat0, lon0, dlat, dlon, lignes, colonnes, f):
    """GTX : f(i_ligne_depuis_le_sud, j) donne la valeur ; ligne 0 au sud."""
    b = bytearray(struct.pack('>ddddii', lat0, lon0, dlat, dlon, lignes, colonnes))
    for i in range(lignes):
        for j in range(colonnes):
            b += struct.pack('>f', f(i, j))
    Path(path).write_bytes(bytes(b))


def asc(path, nc, nr, xll, yll, cs, vals, centre=False, vide=None, fin='\n'):
    t = [f'ncols        {nc}', f'nrows        {nr}',
         f'{"xllcenter" if centre else "xllcorner"}    {xll:.6f}',
         f'{"yllcenter" if centre else "yllcorner"}    {yll:.6f}', f'cellsize     {cs:.6f}']
    if vide is not None:
        t.append(f'NODATA_value  {vide:.2f}')
    lignes = [' '.join(f'{v:.2f}' for v in vals[r * nc:(r + 1) * nc]) for r in range(nr)]
    Path(path).write_text(fin.join(t + lignes) + fin)

# ------------------------------------------------------------------ Lambert-93 (même formule que relief.c)


def lambert93(lat, lon):
    a, f = 6378137.0, 1 / 298.257222101
    e = math.sqrt(f * (2 - f))
    r = math.radians

    def m(p):
        return math.cos(p) / math.sqrt(1 - e * e * math.sin(p) ** 2)

    def t(p):
        return math.tan(math.pi / 4 - p / 2) / ((1 - e * math.sin(p)) / (1 + e * math.sin(p))) ** (e / 2)
    p1, p2, p0, l0 = r(49), r(44), r(46.5), r(3)
    n = (math.log(m(p1)) - math.log(m(p2))) / (math.log(t(p1)) - math.log(t(p2)))
    F = m(p1) / (n * t(p1) ** n)
    r0 = a * F * t(p0) ** n
    rr = a * F * t(r(lat)) ** n
    th = n * (r(lon) - l0)
    return 700000 + rr * math.sin(th), 6600000 + r0 - rr * math.cos(th)

# ------------------------------------------------------------------ synthétiques


def synthetiques(d):
    d = Path(d)
    d.mkdir(parents=True, exist_ok=True)
    att = {}

    def aff(x, y):  # fonction affine en (x, y) : exacte par interpolation bilinéaire
        return 100.0 + 2.5 * x - 1.25 * y

    # 1. GeoTIFF : une grille 37 × 29 de pas 0,5 en x et 0,25 en y, centre (0, 0) en (10, 50).
    w, h = 37, 29
    vals = [aff(10 + 0.5 * j, 50 - 0.25 * i) for i in range(h) for j in range(w)]
    variantes = {
        'tuiles_deflate_p3_le.tif': dict(tuile=(16, 16), comp=8, pred=3, bo='<'),
        'tuiles_deflate_p3_be.tif': dict(tuile=(16, 16), comp=8, pred=3, bo='>'),
        'bandes_lzw_p1_le.tif': dict(rps=5, comp=5, pred=1, bo='<'),
        'bandes_lzw_p3_be.tif': dict(rps=7, comp=5, pred=3, bo='>'),
        'bandes_brut_be.tif': dict(rps=4, comp=1, pred=1, bo='>'),
        'bandes_deflate_f8.tif': dict(rps=3, comp=8, pred=1, fmt='f8'),
        'tuiles_32946_p3.tif': dict(tuile=(32, 16), comp=32946, pred=3),
    }
    for nom, kw in variantes.items():
        tiff(d / nom, w, h, vals, attache=(10.0, 50.0), pas=(0.5, 0.25), **kw)
    # Entiers 16 bits, prédicteur 2, valeurs × 10 ; échelle 0,1 et décalage 5 (GDAL_METADATA).
    ivals = [int(round(v * 10)) for v in vals]
    meta = ('<GDALMetadata><Item name="OFFSET" sample="0" role="offset">5</Item>'
            '<Item name="SCALE" sample="0" role="scale">0.1</Item></GDALMetadata>')
    tiff(d / 'entiers_p2_echelle.tif', w, h, ivals, fmt='i2', rps=8, comp=8, pred=2, attache=(10.0, 50.0),
         pas=(0.5, 0.25), meta=meta)
    for nom, texte in (("echelle", meta.replace(">0.1<", ">invalide<")),
                       ("decalage", meta.replace(">5<", "><"))):
        tiff(d / f"{nom}_illisible.tif", w, h, vals, attache=(10.0, 50.0), meta=texte)
    grille = (d / "entiers_p2_echelle.tif").read_bytes()
    ascii_gdal = struct.pack("<HH", 42112, 2)
    assert grille.count(ascii_gdal) == 1
    (d / "meta_illisible.tif").write_bytes(grille.replace(ascii_gdal, struct.pack("<HH", 42112, 1)))
    # Pixel-is-area : le point d'attache est le coin ; mêmes centres que les autres.
    tiff(d / 'area.tif', w, h, vals, attache=(10.0 - 0.25, 50.0 + 0.125), pas=(0.5, 0.25), point=False,
         tuile=(16, 16))
    # Valeur absente en (ligne 3, colonne 4).
    vv = list(vals)
    vv[3 * w + 4] = -9999.0
    tiff(d / 'vide.tif', w, h, vv, attache=(10.0, 50.0), pas=(0.5, 0.25), vide=-9999, tuile=(16, 16))
    pts = [(10.0, 50.0), (12.3, 47.1), (27.9, 43.05), (28.0, 43.0), (19.75, 45.6), (10.2, 49.97)]
    att['grille'] = [[x, y, aff(x, y)] for x, y in pts]
    att['grille_entiers'] = [[x, y, round(aff(x, y), 6)] for x, y in pts]
    att['grille_hors'] = [[9.99, 47.0], [28.01, 47.0], [12.0, 50.01], [12.0, 42.99]]
    att['vide'] = [[11.9, 49.3], [12.0, 49.25]]  # voisins de (ligne 3, colonne 4) = (12.0, 49.25)
    # 2. GTX : (a) grille régionale (même fonction) ; (b) grille mondiale de 0 à 360° (8 × 5 nœuds
    # de 45°, sans colonne répétée) : la colonne 7 (315°) a pour voisine la colonne 0 (0°/360°).
    gtx(d / 'regional.gtx', 43.0, 10.0, 0.25, 0.5, h, w, lambda i, j: aff(10 + 0.5 * j, 43 + 0.25 * i))

    def mond(i, j):
        return float(10 * i + j)
    gtx(d / 'monde.gtx', -90.0, 0.0, 45.0, 45.0, 5, 8, mond)
    # lon = 337,5° (ou -22,5°) entre les colonnes 7 et 0, lat 0 : (mond(2,7) + mond(2,0)) / 2.
    att['monde'] = [[0.0, 0.0, mond(2, 0)], [0.0, -22.5, (mond(2, 7) + mond(2, 0)) / 2],
                    [0.0, 337.5, (mond(2, 7) + mond(2, 0)) / 2], [22.5, 45.0, (mond(2, 1) + mond(3, 1)) / 2],
                    [90.0, 180.0, mond(4, 4)]]
    # 3. ASCII Grid corner et center (mêmes centres) ; valeur absente.
    nc, nr, cs = 6, 5, 25.0
    xc0, yc0 = 1000.0, 2000.0  # centre du pixel sud-ouest
    avals = [aff(xc0 + cs * j, yc0 + cs * (nr - 1 - i)) / 100.0 for i in range(nr) for j in range(nc)]
    asc(d / 'corner.asc', nc, nr, xc0 - cs / 2, yc0 - cs / 2, cs, avals, vide=-99999)
    asc(d / 'center.asc', nc, nr, xc0, yc0, cs, avals, centre=True, fin='\r\n')
    att['asc'] = [[1000.0, 2000.0, aff(1000, 2000) / 100], [1060.0, 2033.0, aff(1060, 2033) / 100],
                  [1125.0, 2100.0, aff(1125, 2100) / 100]]
    # 4. Dalles au nom des Copernicus GLO-30, même disposition (pixel-is-point, nœud nord-ouest au
    # coin entier, ni dernière ligne ni dernière colonne), mais au pas de 100″ pour la taille :
    # 36 lignes ; 36 colonnes sous 50° N, 24 de 50 à 60° N (même rapport 1,5 que les vraies).
    # Fonction affine en (lon, lat). Les vraies dalles (3600 × 3600 et 3600 × 2400) sont essayées à
    # part (ALTI_VRAIES, voir tests/test_altimetrie.c).
    glo = d / 'glo30'
    glo.mkdir(exist_ok=True)

    def g(lon, lat):
        return 300.0 + 40.0 * (lon - 2.0) - 25.0 * (lat - 49.0)
    for lat0, lon0 in ((49, 2), (49, 3), (50, 2), (50, 3)):
        cols = 36 if lat0 < 50 else 24
        dlon = 1.0 / cols
        vals = [g(lon0 + j * dlon, lat0 + 1 - i / 36.0) for i in range(36) for j in range(cols)]
        nom = f'Copernicus_DSM_COG_10_N{lat0:02d}_00_E{lon0:03d}_00_DEM.tif'
        tiff(glo / nom, cols, 36, vals, tuile=(16, 16), comp=8, pred=3, attache=(float(lon0), float(lat0 + 1)),
             pas=(dlon, 1.0 / 36.0))
    att['glo30'] = [[lon, lat, g(lon, lat)] for lon, lat in (
        (2.5, 49.5), (2.9999, 49.5), (3.0, 49.4), (2.99995, 49.99995), (2.5, 50.0), (2.5, 50.00001),
        (3.5, 50.5), (2.0001, 49.03))]
    # Absente : la dalle N49 E004 n'existe pas ; sous 49° N + 1/36°, il faut la ligne 49° N, qui est
    # dans la dalle N48 (absente).
    att['glo30_absent'] = [[4.5, 49.5], [3.99999, 49.5], [2.5, 49.01]]
    # 5. Dalles IGN en Lambert-93 : 5 m (100 × 100 pour la taille, 500 m de côté) et 25 m.
    ign = d / 'ign'
    (ign / 'D075' / 'sous').mkdir(parents=True, exist_ok=True)

    def z(x, y):
        return 50.0 + 0.001 * (x - 650000.0) + 0.0005 * (y - 6860000.0)
    n5, c5 = 100, 5.0
    for tj in (1302, 1303):
        for ti in (13721, 13722):
            x0, y0 = tj * n5 * c5, ti * n5 * c5  # centre du pixel sud-ouest
            v = [z(x0 + c5 * j, y0 + c5 * (n5 - 1 - i)) for i in range(n5) for j in range(n5)]
            sous = ign / 'D075' / ('sous' if tj == 1303 else '')
            asc(sous / f'RGEALTI_FXX_{int(x0 - c5 / 2):07d}_{int(y0 + (n5 - 0.5) * c5):07d}_MNT_LAMB93_IGN69.asc', n5, n5,
                x0 - c5 / 2, y0 - c5 / 2, c5, v, vide=-99999)
    # 25 m : une dalle loin des précédentes (Lyon), 40 × 40.
    n25, c25 = 40, 25.0
    tj, ti = 842, 6519
    x0, y0 = tj * n25 * c25, ti * n25 * c25
    v = [z(x0 + c25 * j, y0 + c25 * (n25 - 1 - i)) for i in range(n25) for j in range(n25)]
    asc(ign / 'BDALTIV2_25M_lyon.asc', n25, n25, x0 - c25 / 2, y0 - c25 / 2, c25, v)
    (ign / 'pas-une-dalle.asc').write_text('ceci n est pas une grille\n')
    # Points : on choisit des positions Lambert-93 puis la latitude/longitude par inversion numérique.
    def inverse(x, y):
        lat, lon = 46.5, 3.0
        for _ in range(60):
            fx, fy = lambert93(lat, lon)
            e = 1e-7
            ax, ay = lambert93(lat + e, lon)
            bx, by = lambert93(lat, lon + e)
            j11, j12, j21, j22 = (ax - fx) / e, (bx - fx) / e, (ay - fy) / e, (by - fy) / e
            det = j11 * j22 - j12 * j21
            dx, dy = x - fx, y - fy
            lat += (j22 * dx - j12 * dy) / det
            lon += (-j21 * dx + j11 * dy) / det
        return lat, lon
    pts = []
    for x, y in ((651200.0, 6860800.0), (651498.0, 6861003.0), (651499.9, 6860999.9), (651000.0, 6861000.0),
                 (651750.3, 6861234.6)):
        lat, lon = inverse(x, y)
        pts.append([lat, lon, z(x, y), x, y])
    att['ign5'] = pts
    lat, lon = inverse(x0 + 333.3, y0 + 444.4)
    att['ign25'] = [[lat, lon, z(x0 + 333.3, y0 + 444.4), x0 + 333.3, y0 + 444.4]]
    lat, lon = inverse(652500.0, 6861000.0)
    att['ign_absent'] = [[lat, lon]]
    # Lambert-93 : quelques points pour la formule (valeurs de référence : cs2cs, dans l'essai C).
    (d / 'attendus.json').write_text(json.dumps(att, indent=1))

# ------------------------------------------------------------------ extraits de vraies grilles


def fenetre(path, l0, c0, nl, nc):
    """Valeurs de la fenêtre (l0, c0, nl, nc) d'une grille de PROJ (une bande, réels de 32 bits,
    DEFLATE, prédicteur 3) : seuls les morceaux qui la touchent sont décompressés."""
    b = Path(path).read_bytes()
    bo = '<' if b[:2] == b'II' else '>'
    off = struct.unpack(bo + 'I', b[4:8])[0]
    n = struct.unpack(bo + 'H', b[off:off + 2])[0]
    tags = {}
    for i in range(n):
        t, ty, c, v = struct.unpack(bo + 'HHI4s', b[off + 2 + 12 * i:off + 14 + 12 * i])
        k = {1: 1, 2: 1, 3: 2, 4: 4, 12: 8}[ty] * c
        raw = v[:k] if k <= 4 else b[struct.unpack(bo + 'I', v)[0]:struct.unpack(bo + 'I', v)[0] + k]
        if ty in (3, 4, 12):
            tags[t] = list(struct.unpack(bo + {3: 'H', 4: 'I', 12: 'd'}[ty] * c, raw))
        else:
            tags[t] = raw
    w, h = tags[256][0], tags[257][0]
    assert tags[258][0] == 32 and tags[339][0] == 3 and tags[259][0] in (8, 32946) and tags[317][0] == 3
    tuiles = 322 in tags
    tw, th = (tags[322][0], tags[323][0]) if tuiles else (w, tags.get(278, [h])[0])
    offs, cnts = (tags[324], tags[325]) if tuiles else (tags[273], tags[279])
    parx = (w + tw - 1) // tw
    out = {}
    for k, (o, c) in enumerate(zip(offs, cnts)):
        ty0, tx0 = (k // parx) * th, (k % parx) * tw
        if ty0 > l0 + nl - 1 or ty0 + th <= l0 or tx0 > c0 + nc - 1 or tx0 + tw <= c0:
            continue
        mh = th if tuiles else min(th, h - ty0)
        brut = zlib.decompress(b[o:o + c])
        for y in range(mh):
            if not l0 <= ty0 + y < l0 + nl:
                continue
            ligne = bytearray(brut[y * tw * 4:(y + 1) * tw * 4])
            for i in range(1, len(ligne)):
                ligne[i] = (ligne[i] + ligne[i - 1]) & 0xFF
            for x in range(tw):
                if c0 <= tx0 + x < c0 + nc:
                    oct_ = bytes(ligne[o_ * tw + x] for o_ in range(4))
                    out[(ty0 + y, tx0 + x)] = struct.unpack('>f', oct_)[0]
    sx, sy = tags[33550][0], tags[33550][1]
    tie = tags[33922]
    return [out[(l0 + i, c0 + j)] for i in range(nl) for j in range(nc)], tie[3], tie[4], sx, sy


def extraits(sources, sortie):
    sources, sortie = Path(sources), Path(sortie)
    sortie.mkdir(parents=True, exist_ok=True)
    # (fichier, ligne et colonne de départ, lignes, colonnes, nom de l'extrait, forme d'écriture)
    for src, l0, c0, nl, nc, nom, kw in (
            ('fr_ign_RAF20.tif', 100, 225, 18, 20, 'fr_ign_RAF20_paris', dict(tuile=(16, 16), comp=8, pred=3)),
            ('us_nga_egm08_25.tif', 982, 4370, 12, 14, 'us_nga_egm08_25_paris', dict(rps=5, comp=5, pred=1)),
            ('us_nga_egm96_15.tif', 162, 726, 6, 8, 'us_nga_egm96_15_paris', dict(rps=6, comp=1, pred=1, bo='>'))):
        sous, x0, y0, sx, sy = fenetre(sources / src, l0, c0, nl, nc)
        xa, ya = x0 + c0 * sx, y0 - l0 * sy
        tiff(sortie / (nom + '.tif'), nc, nl, sous, attache=(xa, ya), pas=(sx, sy), **kw)
        # Même extrait en GTX : ligne 0 au sud.
        gtx(sortie / (nom + '.gtx'), ya - (nl - 1) * sy, xa, sy, sx, nl, nc,
            lambda i, j, s=sous, nl=nl, nc=nc: s[(nl - 1 - i) * nc + j])
        print(f'{nom} : lon {xa:.6f} à {xa + (nc - 1) * sx:.6f}, lat {ya - (nl - 1) * sy:.6f} à {ya:.6f}')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == 'synthetiques':
        synthetiques(sys.argv[2])
    elif len(sys.argv) == 4 and sys.argv[1] == 'extraits':
        extraits(sys.argv[2], sys.argv[3])
    else:
        print(__doc__)
        sys.exit(2)
