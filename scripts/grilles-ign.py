#!/usr/bin/env python3
"""Grilles altimétriques de l'IGN pour le relevé de Rover de RTK Community (crate `releve`).

Lit les GeoTIFF de PROJ-data (`fr_ign_RAF20.tif`, `fr_ign_RAC23.tif` : IGN, Licence Ouverte
Etalab 2.0) et écrit le format compact lu par `espace-rover/releve/src/geoide.rs` :

    b"MGRD", u16 version (1), u16 0, f64 lon0, f64 lat0 (nœud nord-ouest), f64 pas en longitude,
    f64 pas en latitude (rangées vers le sud), u32 colonnes, u32 rangées, puis les valeurs f32
    (ondulation N en mètres, h = H + N), rangée par rangée depuis le nord. Petit-boutiste.

Les valeurs sont recopiées telles quelles (f32 de la grille) : l'interpolation bilinéaire du
crate rend exactement ce que rend PROJ (vgridshift).

    python3 -I scripts/grilles-ign.py fr_ign_RAF20.tif espace-rover/releve/data/raf20.bin
"""
import struct
import sys

from PIL import Image


def convert(src, dst):
    im = Image.open(src)
    if im.mode != "F":
        raise SystemExit(f"{src} : valeurs flottantes 32 bits attendues ({im.mode})")
    tags = im.tag_v2
    sx, sy, _ = tags[33550]
    tie = tags[33922]
    if tie[:3] != (0.0, 0.0, 0.0):
        raise SystemExit(f"{src} : point de calage sur le pixel (0, 0) attendu")
    lon0, lat0 = tie[3], tie[4]
    keys = list(tags[34735])
    raster_type = None
    for i in range(keys[3]):
        kid, _, _, val = keys[4 + 4 * i: 8 + 4 * i]
        if kid == 1025:
            raster_type = val
    if raster_type != 2:
        raise SystemExit(f"{src} : grille aux nœuds (PixelIsPoint) attendue")
    cols, rows = im.size
    vals = im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata()
    vals = list(vals)
    assert len(vals) == cols * rows
    with open(dst, "wb") as f:
        f.write(b"MGRD")
        f.write(struct.pack("<HH", 1, 0))
        f.write(struct.pack("<4d", lon0, lat0, sx, sy))
        f.write(struct.pack("<2I", cols, rows))
        f.write(struct.pack(f"<{len(vals)}f", *vals))
    print(f"{dst} : {cols} × {rows} nœuds, origine {lon0} {lat0}, pas {sx} {sy}, "
          f"N de {min(vals):.3f} à {max(vals):.3f} m")


if __name__ == "__main__":
    convert(sys.argv[1], sys.argv[2])
