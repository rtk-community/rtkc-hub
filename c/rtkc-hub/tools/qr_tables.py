#!/usr/bin/env python3
"""Tables du QR code (ISO/IEC 18004, versions normales 1 à 40) relevées dans la crate Rust
`qrcode` 0.14.1 (MIT OR Apache-2.0, (c) 2016 kennytm), celle qu'emploie le hub Rust
(mfa::qr_svg). Produit src/qr_tables.h ; à relancer seulement si la version de la crate change.

  python3 -I tools/qr_tables.py ~/.cargo/registry/src/*/qrcode-0.14.1/src > src/qr_tables.h
"""
import re
import sys
from pathlib import Path

src = Path(sys.argv[1])
bits = (src / 'bits.rs').read_text()
ec = (src / 'ec.rs').read_text()
canvas = (src / 'canvas.rs').read_text()


def bloc(texte, nom):
    i = texte.index(f'static {nom}')
    i = texte.index('= [', i) + 2
    prof, j = 0, i
    while True:
        c = texte[j]
        prof += c == '['
        prof -= c == ']'
        j += 1
        if prof == 0:
            return texte[i:j]


def sans_commentaires(t):
    return re.sub(r'//[^\n]*', '', t)


def nombres(t):
    return [int(x, 0) for x in re.findall(r'0x[0-9a-fA-F]+|-?\d+', sans_commentaires(t))]


out = ['/* Produit par tools/qr_tables.py depuis la crate qrcode 0.14.1 (MIT OR Apache-2.0, (c) 2016',
       ' * kennytm) : tables de la norme ISO/IEC 18004, versions normales seulement. Ne pas modifier. */',
       '#ifndef MH_QR_TABLES_H', '#define MH_QR_TABLES_H', '', '#include <stdint.h>', '']
dl = nombres(bloc(bits, 'DATA_LENGTHS'))[:160]
out.append('static const uint16_t QR_DATA_LENGTHS[40][4] = {')
out += ['\t{%s},' % ', '.join(map(str, dl[i:i + 4])) for i in range(0, 160, 4)]
out.append('};')
eb = nombres(bloc(ec, 'EC_BYTES_PER_BLOCK'))[:160]
out.append('static const uint8_t QR_EC_BYTES_PER_BLOCK[40][4] = {')
out += ['\t{%s},' % ', '.join(map(str, eb[i:i + 4])) for i in range(0, 160, 4)]
out.append('};')
db = nombres(bloc(ec, 'DATA_BYTES_PER_BLOCK'))[:640]
out.append('/* (taille du bloc 1, nombre, taille du bloc 2, nombre) */')
out.append('static const uint8_t QR_DATA_BYTES_PER_BLOCK[40][4][4] = {')
for v in range(40):
    q = db[v * 16:(v + 1) * 16]
    out.append('\t{%s},' % ', '.join('{%s}' % ', '.join(map(str, q[k:k + 4])) for k in range(0, 16, 4)))
out.append('};')
ap = bloc(canvas, 'ALIGNMENT_PATTERN_POSITIONS')
rows = re.findall(r'&\[([^\]]*)\]', ap)
out.append('/* versions 7 à 40 ; 0 termine la liste */')
out.append('static const uint8_t QR_ALIGNMENT[34][8] = {')
out += ['\t{%s},' % ', '.join(r.replace(' ', '').split(',')) for r in rows]
out.append('};')
for nom, typ, n in (('VERSION_INFOS', 'uint32_t', 34), ('FORMAT_INFOS_QR', 'uint16_t', 32)):
    v = nombres(bloc(canvas, nom))
    assert len(v) == n, nom
    out.append(f'static const {typ} QR_{nom}[{n}] = {{')
    out += ['\t' + ', '.join(f'0x{x:05x}' for x in v[i:i + 8]) + ',' for i in range(0, n, 8)]
    out.append('};')
for nom, n in (('VERSION_INFO_COORDS_BL', 18), ('VERSION_INFO_COORDS_TR', 18),
               ('FORMAT_INFO_COORDS_QR_MAIN', 15), ('FORMAT_INFO_COORDS_QR_SIDE', 15)):
    v = nombres(bloc(canvas, nom))
    assert len(v) == 2 * n, nom
    out.append(f'static const int8_t QR_{nom}[{n}][2] = {{')
    out.append('\t' + ' '.join('{%d, %d},' % (v[i], v[i + 1]) for i in range(0, 2 * n, 2)))
    out.append('};')
out += ['', '#endif']
print('\n'.join(out))
