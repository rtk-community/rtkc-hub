#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Pied des pages publiques : pas de lien « Espace des opérateurs » quand la visite vient du frontal public.

Le hub reconnaît le frontal à son adresse (HUB_FRONTAL_CHECK), qui doit aussi être un mandataire de
confiance qui annonce le visiteur. En accès direct, derrière un autre mandataire ou sans ce réglage, le
lien reste.

    tools/base_jetable.sh python3 -I tools/essai_pied_frontal.py build/mh-backoffice-san
"""

import http.client
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import login, requete  # noqa: E402

ADMIN = 'Admin-essai-pied-2024'
LIEN = 'href="/vigie/connexion.html"'
VISITE = {'X-Forwarded-For': '203.0.113.9'}
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def page(port, chemin, entetes):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=30)
    try:
        c.request('GET', chemin, headers=entetes)
        r = c.getresponse()
        return r.status, r.read().decode('utf-8', 'replace')
    finally:
        c.close()


def jouer(binaire, base_url, racine, nom, env, caches):
    """`caches` : le lien est-il caché à la visite annoncée par le mandataire ?"""
    socle.psql(base_url, 'postgres', f'CREATE DATABASE essai_pied_{nom}')
    h = socle.Hub(binaire, base_url, f'essai_pied_{nom}', racine / nom, {'ADMIN_PASSWORD': ADMIN, **env})
    try:
        verifier(h.attendre(), f'{nom} : le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        jeton = (js or {}).get('token', '')
        st, _ = requete(h.port, 'PUT', '/api/v1/public-pages/settings',
                        {'pages_publiques.etat': 'on', 'pages_publiques.vie_privee': 'on'}, jeton=jeton)
        verifier(st == 200, f'{nom} : pages « état » et « vie privée » publiées ({st})')
        # Page publiée, page éteinte, application du rover éteinte ; direct, mandataire, direct (cache).
        for chemin, attendu in (('/etat', 200), ('/vie-privee', 200), ('/bilan', 404), ('/rover', 404),
                                ('/etat?lang=en', 200)):
            for tour, entetes in (('direct', {}), ('annoncée', VISITE), ('direct encore', {})):
                st, corps = page(h.port, chemin, entetes)
                voulu = not (caches and entetes)
                verifier(st == attendu and '<footer class="pf">' in corps and (LIEN in corps) == voulu,
                         f'{nom} : {chemin}, visite {tour} : {st}, lien {"écrit" if voulu else "absent"}')
                if not voulu and chemin == '/etat':
                    verifier('href="/vie-privee?lang=fr#mentions"' in corps and '</a> · </span>' not in corps,
                             f'{nom} : les autres liens du pied restent, sans point orphelin')
    finally:
        h.arreter()


def main():
    binaire, base_url = Path(sys.argv[1]).resolve(), __import__('os').environ['MH_PUB_DB_URL']
    with tempfile.TemporaryDirectory(prefix='essai-pied-') as d:
        racine = Path(d)
        mandataire = {'HUB_TRUSTED_PROXIES': '127.0.0.1'}
        jouer(binaire, base_url, racine, 'frontal', {**mandataire, 'HUB_FRONTAL_CHECK': '127.0.0.1:443'}, True)
        jouer(binaire, base_url, racine, 'autre_mandataire', {**mandataire, 'HUB_FRONTAL_CHECK': '127.0.0.2:443'}, False)
        jouer(binaire, base_url, racine, 'sans_frontal', mandataire, False)
        jouer(binaire, base_url, racine, 'pas_de_confiance', {'HUB_FRONTAL_CHECK': '127.0.0.1:443'}, False)
    echecs = ECHECS + socle.ECHECS
    print('essai_pied_frontal : ' + ('OK' if not echecs else f'{len(echecs)} échec(s)'))
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
