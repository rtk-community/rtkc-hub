#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Fond des mers du hub C : crates/hub/static/geo/mers.json, à partir de Natural Earth.

Entrée : ne_10m_geography_marine_polys.geojson de Natural Earth 5.1.2 (dépôt
nvkelso/natural-earth-vector, étiquette v5.1.2), domaine public. Son empreinte SHA-256 est vérifiée :
un autre fichier est refusé.

Sortie, réduite au strict nécessaire pour dire « dans quelle mer » est un rover :
  - propriétés `id` (« NE » + ne_id), `nom` (name_fr, sinon name), `en` (name_en, sinon name) ;
  - géométrie simplifiée (Douglas-Peucker, tolérance TOLERANCE degrés, environ 5 km : le fichier servi reste sous 400 000 octets, limite des fonds chargés à la demande), coordonnées
    arrondies à 3 décimales, anneaux trop petits retirés ;
  - entités rangées de la plus petite à la plus grande (surface approchée) : un point dans deux
    entités emboîtées (un golfe dans un océan) prend la plus précise, la première trouvée.
Puis geo/index.json (taille et empreinte de mers.json) et la ligne « const GEO = … » de
crates/hub/static/index.html, comme le fait tools/fonds_carte.sh (l'ancienne page vérifie l'index par
son empreinte).

  python3 -I c/rtkc-hub/tools/fond_mers.py CHEMIN/ne_10m_geography_marine_polys.geojson

Deux exécutions donnent des fichiers identiques à l'octet près. Rien ne sort de la machine.
"""
import base64
import hashlib
import json
import re
import sys
from pathlib import Path

SHA256 = '53f865e8ffa966cdd402145c82c5cd14ee7ce974cd0eb9a3f59f03a4cfd2d66c'
TOLERANCE = 0.05
SURFACE_MIN = 0.0004  # degrés carrés : anneaux plus petits (environ 2 km de côté) retirés
DEPOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import donnees_hub  # noqa: E402  (fichiers servis : crates/hub/static, puis c/rtkc-hub/static)
GEO = donnees_hub.statique() / 'geo'
PAGE = donnees_hub.statique() / 'index.html'


def dp(pts, tol):
    """Douglas-Peucker itératif sur une ligne ouverte (premier et dernier points gardés)."""
    if len(pts) < 3:
        return pts
    garde = [False] * len(pts)
    garde[0] = garde[-1] = True
    pile = [(0, len(pts) - 1)]
    while pile:
        a, b = pile.pop()
        (x1, y1), (x2, y2) = pts[a], pts[b]
        dx, dy = x2 - x1, y2 - y1
        n2 = dx * dx + dy * dy
        imax, dmax = -1, -1.0
        for i in range(a + 1, b):
            x, y = pts[i]
            if n2 == 0:
                d = (x - x1) ** 2 + (y - y1) ** 2
            else:
                t = max(0.0, min(1.0, ((x - x1) * dx + (y - y1) * dy) / n2))
                d = (x - x1 - t * dx) ** 2 + (y - y1 - t * dy) ** 2
            if d > dmax:
                imax, dmax = i, d
        if imax >= 0 and dmax > tol * tol:
            garde[imax] = True
            pile.append((a, imax))
            pile.append((imax, b))
    return [p for p, g in zip(pts, garde) if g]


def surface(anneau):
    s = 0.0
    for i in range(len(anneau) - 1):
        s += anneau[i][0] * anneau[i + 1][1] - anneau[i + 1][0] * anneau[i][1]
    return abs(s) / 2


def anneau(r):
    pts = [(round(x, 3), round(y, 3)) for x, y in dp([(float(p[0]), float(p[1])) for p in r], TOLERANCE)]
    net = [pts[0]]
    for p in pts[1:]:
        if p != net[-1]:
            net.append(p)
    if net[0] != net[-1]:
        net.append(net[0])
    if len(net) < 4 or surface(net) < SURFACE_MIN:
        return None
    return [[x, y] for x, y in net]


def polygone(rings):
    ext = anneau(rings[0])
    if ext is None:
        return None
    return [ext] + [t for t in (anneau(r) for r in rings[1:]) if t]


def nom(v):
    v = (v or '').strip()
    return v if 0 < len(v.encode()) < 64 and not any(ord(c) < 32 or ord(c) == 127 for c in v) else ''


def main():
    if len(sys.argv) != 2:
        sys.exit('usage : fond_mers.py ne_10m_geography_marine_polys.geojson')
    brut = Path(sys.argv[1]).read_bytes()
    if hashlib.sha256(brut).hexdigest() != SHA256:
        sys.exit('empreinte inattendue : ce n\'est pas ne_10m_geography_marine_polys de Natural Earth 5.1.2')
    entree = json.loads(brut)
    sortie = []
    for f in entree['features']:
        p, g = f['properties'], f['geometry']
        fr, en = nom(p.get('name_fr')) or nom(p.get('name')), nom(p.get('name_en')) or nom(p.get('name'))
        if not fr or not en:
            continue
        polys = [g['coordinates']] if g['type'] == 'Polygon' else g['coordinates']
        polys = [q for q in (polygone(r) for r in polys) if q]
        if not polys:
            continue
        geom = {'type': 'Polygon', 'coordinates': polys[0]} if len(polys) == 1 else {'type': 'MultiPolygon', 'coordinates': polys}
        aire = sum(surface(q[0]) - sum(surface(t) for t in q[1:]) for q in polys)
        sortie.append((aire, 'NE%d' % int(p['ne_id']), fr, en, geom))
    sortie.sort(key=lambda e: (e[0], e[1]))
    doc = {'type': 'FeatureCollection', 'source': 'Natural Earth 5.1.2, ne_10m_geography_marine_polys (domaine public)',
           'features': [{'type': 'Feature', 'properties': {'id': i, 'nom': fr, 'en': en}, 'geometry': g}
                        for _, i, fr, en, g in sortie]}
    texte = json.dumps(doc, ensure_ascii=False, separators=(',', ':')).encode() + b'\n'
    (GEO / 'mers.json').write_bytes(texte)
    # Index : même forme que tools/fonds_carte.sh (indentation 1, clés triées comme les fichiers).
    idx = json.loads((GEO / 'index.json').read_text())
    idx['files']['mers.json'] = {'bytes': len(texte), 'sha256': base64.b64encode(hashlib.sha256(texte).digest()).decode()}
    idx['files'] = dict(sorted(idx['files'].items()))
    src = [s for s in idx['sources'] if 'marine' not in s.get('layers', '')]
    src.insert(1, {'name': 'Natural Earth 5.1.2', 'url': 'https://www.naturalearthdata.com', 'licence': 'domaine public',
                   'layers': 'ne_10m_geography_marine_polys (mers.json)'})
    idx['sources'] = src
    ib = (json.dumps(idx, ensure_ascii=False, indent=1) + '\n').encode()
    (GEO / 'index.json').write_bytes(ib)
    hexa, sri = hashlib.sha256(ib).hexdigest(), 'sha256-' + base64.b64encode(hashlib.sha256(ib).digest()).decode()
    html = PAGE.read_text()
    motif = re.compile(r"const GEO = \{ version: '[^']*', index: 'geo/index\.json\?v=[^']*', indexSri: '[^']*' \};")
    if not motif.search(html):
        sys.exit('ligne « const GEO = … » introuvable dans index.html')
    PAGE.write_text(motif.sub(f"const GEO = {{ version: '{hexa[:12]}', index: 'geo/index.json?v={hexa[:12]}', indexSri: '{sri}' }};", html))
    print(f'mers.json : {len(sortie)} entités, {len(texte)} octets')


if __name__ == '__main__':
    main()
