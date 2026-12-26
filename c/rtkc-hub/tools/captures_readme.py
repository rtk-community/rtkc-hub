#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Refait les captures d'écran du README (docs/captures/hub-*.png) : un vrai hub C, neuf, en mode
démonstration (bases et rovers fictifs), sur 127.0.0.1 et sur une base PostgreSQL jetable, photographié
dans Chromium par scripts/captures-readme.cjs (la liste des pages et leur cadrage y sont).

  make captures-readme        (depuis c/rtkc-hub)

Demande Node avec Playwright (NODE_PATH), ou playwright-core et le navigateur dans CSP_CHROME, et le
module Python Pillow. Seule sortie vers l'extérieur : le fond de carte (tiles.openfreemap.org), demandé
par le hub. Le hub ne sait pas passer par un mandataire : si HTTPS_PROXY est posé, un relais local le
fait pour lui, vers ce seul hôte. Un faux caster, joignable et sans aucune source, évite l'avis « Le
caster ne répond pas », qui n'a pas de sens ici. Les mots de passe sont factices et le hub est effacé à la fin.
"""
import argparse
import http.server
import os
import subprocess
import sys
import tempfile
import threading
import urllib.error
import urllib.request
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_bases_vigie import FauxCaster  # noqa: E402  (API d'administration du caster, réduite)

AMONT = 'https://tiles.openfreemap.org'
TOTAL_MAX = 2_000_000  # octets, toutes les images du README


class Relais(http.server.BaseHTTPRequestHandler):
    """127.0.0.1 → AMONT, par le mandataire de la machine."""

    def log_message(self, *a):
        pass

    def do_GET(self):  # noqa: N802
        try:
            with urllib.request.urlopen(urllib.request.Request(AMONT + self.path, headers={'User-Agent': 'rtkc-hub'}),
                                        timeout=20) as r:
                statut, corps, genre = r.status, r.read(), r.headers.get('Content-Type', '')
        except urllib.error.HTTPError as e:
            statut, corps, genre = e.code, b'', ''
        except OSError:
            statut, corps, genre = 502, b'', ''
        try:
            self.send_response(statut)
            self.send_header('Content-Type', genre or 'application/octet-stream')
            self.send_header('Content-Length', str(len(corps)))
            self.end_headers()
            self.wfile.write(corps)
        except OSError:
            pass


def alleger(source, cible):
    """PNG à palette de 96 couleurs, sans métadonnées. 40 places sont gardées aux couleurs vives les
    plus fréquentes : sinon le fond de carte les prend toutes et les repères (vert, rouge) virent au gris."""
    with Image.open(source) as im:
        im = im.convert('RGB')
        vives = sorted((c for c in im.getcolors(im.width * im.height) if max(c[1]) - min(c[1]) > 80), reverse=True)[:40]
        fonds = im.quantize(96 - len(vives)).getpalette()[:3 * (96 - len(vives))]
        palette = Image.new('P', (1, 1))
        palette.putpalette(fonds + [v for _, c in vives for v in c])
        im.quantize(palette=palette, dither=Image.Dither.NONE).save(cible, optimize=True)
    return cible.stat().st_size


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--c', required=True, help='programme du hub (build/mh-backoffice)')
    ap.add_argument('--sortie', type=Path, default=socle.DEPOT / 'docs' / 'captures')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer par tools/base_jetable.sh (make captures-readme)')
    caster = FauxCaster()
    caster.docs['livesources'] = {'LOCAL': {'hostname': 'caster', 'livesources': {}}}
    reglages = {'ADMIN_PASSWORD': socle.ADMIN_FACTICE, 'MH_MODE_DEMO': '1', 'MH_FOND_CARTE_DEFAUT': '1',
                'MH_LOG': 'info', 'CASTER_ADM_PORT': str(caster.port)}
    if os.environ.get('HTTPS_PROXY') or os.environ.get('https_proxy'):
        srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Relais)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        reglages['MH_FOND_CARTE_AMONT_ESSAI'] = f'http://127.0.0.1:{srv.server_address[1]}'
    socle.psql(base_url, 'postgres', 'CREATE DATABASE captures_readme')
    with tempfile.TemporaryDirectory(prefix='captures-readme.') as d:
        brutes = Path(d) / 'brutes'
        brutes.mkdir()
        reglages['MH_FOND_CARTE_DIR'] = str(Path(d) / 'fond')
        hub = socle.Hub(Path(a.c).resolve(), base_url, 'captures_readme', Path(d) / 'hub', reglages)
        try:
            if not hub.attendre():
                sys.exit('le hub ne démarre pas :\n' + hub.texte()[-2000:])
            r = subprocess.run(['node', str(socle.DEPOT / 'scripts' / 'captures-readme.cjs'), '--hub', f'http://127.0.0.1:{hub.port}',
                                '--mdp', socle.ADMIN_FACTICE, '--sortie', str(brutes)], timeout=900)
        finally:
            hub.arreter()
        if r.returncode != 0:
            sys.exit('captures refusées : rien n\'est remplacé dans ' + str(a.sortie))
        total = 0
        for f in sorted(brutes.glob('*.png')):
            n = alleger(f, a.sortie / f.name)
            total += n
            print(f'{n / 1000:6.0f} Ko  {a.sortie / f.name}')
    print(f'{total / 1000:6.0f} Ko  en tout')
    if total > TOTAL_MAX:
        sys.exit(f'images trop lourdes : {TOTAL_MAX / 1000:.0f} Ko au plus')


if __name__ == '__main__':
    main()
