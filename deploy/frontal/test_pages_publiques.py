#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Les pages publiques du hub et leurs fichiers passent par le frontal ; le reste n'y passe pas.

La liste vient des sources du hub (CHEMINS de c/rtkc-hub/src/publiques.c, page d'état des points de
montage, liens et fichiers écrits par les pages), comparée aux « location » du serveur public de
nginx.conf.template. Sans réseau ni nginx.

    python3 -I deploy/frontal/test_pages_publiques.py
"""

import re
import unittest
from pathlib import Path

ICI = Path(__file__).resolve().parent
HUB = ICI.parents[1] / 'c' / 'rtkc-hub'
# Lien vers l'espace des opérateurs (pied de page) : l'administration n'est jamais servie ici.
ADMINISTRATION = {'/vigie/connexion.html'}


def serveur_public():
    texte = (ICI / 'nginx.conf.template').read_text(encoding='utf-8')
    return texte[texte.index('listen 127.0.0.1:${INNER_API_PORT}'):]


def servi(chemin):
    """Vrai si nginx passe ce chemin au back-office (ordre de nginx : exact, expression, préfixe)."""
    bloc = serveur_public()
    lieux = re.findall(r'^\s*location\s+(=|~)?\s*(\S+)\s*\{\s*(.*)$', bloc, re.M)
    for genre, motif, corps in lieux:
        if genre == '=' and motif == chemin:
            return 'return 302' not in corps
    for genre, motif, _ in lieux:
        if genre == '~' and re.search(motif, chemin):
            return True
    return any(not genre and motif != '/' and chemin.startswith(motif) for genre, motif, _ in lieux)


def pages_du_hub():
    source = (HUB / 'src' / 'publiques.c').read_text(encoding='utf-8')
    table = source[source.index('} CHEMINS[] = {'):]
    return re.findall(r'\{"(/[^"]*)", MH_PUB_', table[:table.index('\n};')]) + ['/points-de-montage']


def fichiers_des_pages():
    sources = sorted(HUB.glob('src/publiques*.c')) + [HUB / 'src' / 'routes_etat_public.c', HUB / 'src' / 'etat_public.c']
    liens = set()
    for f in sources:
        liens |= set(re.findall(r'(?:href|src)=\\"(/[^"\\?#%]+)', f.read_text(encoding='utf-8')))
    css = (HUB / 'vigie' / 'publiques.css').read_text(encoding='utf-8')
    liens |= {'/vigie/' + u for u in re.findall(r'url\("([^"]+)"\)', css) if not u.startswith(('data:', '/', '#'))}
    return liens - ADMINISTRATION


class PagesPubliques(unittest.TestCase):
    def test_les_pages_publiques_passent(self):
        pages = pages_du_hub()
        for p in ('/etat', '/couverture', '/couverture.geojson', '/recepteurs', '/bilan', '/rover'):
            self.assertIn(p, pages)
        self.assertEqual([p for p in pages if not servi(p)], [])

    def test_leurs_fichiers_passent(self):
        fichiers = fichiers_des_pages()
        self.assertIn('/vigie/publiques.css', fichiers)
        self.assertTrue(any(f.startswith('/vigie/polices/') for f in fichiers), fichiers)
        self.assertEqual(sorted(f for f in fichiers if not servi(f)), [])

    def test_le_reste_ne_passe_pas(self):
        for p in ('/', '/manuel', '/vigie/', '/vigie/connexion.html', '/vigie/hub.css', '/api/v1/bases',
                  '/api/v1/public-pages/settings', '/api/v1/register', '/metrics', '/etat/x', '/bilanx',
                  '/couverture.geojsonx'):
            self.assertFalse(servi(p), p)


if __name__ == '__main__':
    unittest.main()
