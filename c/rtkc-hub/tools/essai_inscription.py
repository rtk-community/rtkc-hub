#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Inscription sans compte (POST /api/v1/register), de bout en bout sur une base jetable.

Fermée d'origine ; ouverte par l'administrateur seulement ; places par adresse et par réseau ; base
dont aucun flux n'est venu effacée après le délai, les autres gardées.

    tools/base_jetable.sh python3 -I tools/essai_inscription.py build/mh-backoffice-san
"""

import os
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import login, requete  # noqa: E402

ADMIN = 'Admin-essai-inscription-2024'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_insc')
    q = lambda sql: socle.psql(base_url, 'essai_insc', sql).strip()  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_insc', racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32'})

    def inscrire(mp, ip):
        return requete(h.port, 'POST', '/api/v1/register', {'mountpoint': mp, 'lat': 45.0, 'lon': 5.0}, ip=ip)

    try:
        verifier(h.attendre(), 'le hub démarre')
        q("INSERT INTO bases (mountpoint, origin, state, created_at) VALUES ('ANCIENNE', 'local', 'validation', "
          "now() - interval '1 year')")
        st, js = inscrire('FERMEE', '198.51.100.1')
        verifier(st == 403 and q("SELECT count(*) FROM bases WHERE mountpoint = 'FERMEE'") == '0',
                 f'fermée d\'origine : 403, aucune base ({st})')
        st, js = login(h.port, 'admin', ADMIN, '192.0.2.10')
        jeton = (js or {}).get('token', '')
        verifier(st == 200 and jeton, 'connexion de « admin »')
        st, _ = requete(h.port, 'PUT', '/api/v1/register/settings', {'enabled': True})
        verifier(st == 401, f'réglage sans compte refusé ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/register/settings', jeton=jeton)
        verifier(st == 200 and js['enabled'] is False and js['delai_jours'] == 7, f'réglage d\'origine ({js})')
        st, js = requete(h.port, 'PUT', '/api/v1/register/settings', {'enabled': True, 'delai_jours': 0}, jeton=jeton)
        verifier(st == 400, f'délai nul refusé ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/register/settings', {'enabled': True, 'delai_jours': 3}, jeton=jeton)
        verifier(st == 200 and js['enabled'] is True and js['delai_jours'] == 3, f'ouverte par l\'administrateur ({st})')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'register_open'") == '1', 'ouverture au journal')

        codes = [inscrire(f'A{i}', '203.0.113.5')[0] for i in range(4)]
        verifier(codes == [200, 200, 200, 429], f'trois places par adresse ({codes})')
        codes = [inscrire(f'B{i}', '203.0.113.6')[0] for i in range(3)]
        verifier(codes == [200, 200, 429], f'un réseau prend au plus la moitié des 10 places ({codes})')
        codes = [inscrire(f'C{i}', '198.51.100.7')[0] for i in range(3)]
        codes += [inscrire(f'D{i}', '192.0.2.80')[0] for i in range(3)]
        verifier(codes == [200] * 5 + [429], f'dix places en tout ({codes})')

        q("UPDATE bases SET state = 'active' WHERE mountpoint = 'A0'")
        q("UPDATE bases SET last_seen_at = now() WHERE mountpoint = 'A1'")
        q("UPDATE base_inscription SET since = now() - interval '4 days' WHERE mountpoint IN ('A0', 'A1', 'A2')")
        limite = time.monotonic() + 60
        while time.monotonic() < limite and q("SELECT count(*) FROM bases WHERE mountpoint = 'A2'") != '0':
            time.sleep(1)
        verifier(q("SELECT count(*) FROM bases WHERE mountpoint = 'A2'") == '0', 'sans flux après le délai : effacée')
        time.sleep(1)
        verifier(q("SELECT string_agg(mountpoint, ',' ORDER BY mountpoint) FROM bases "
                   "WHERE mountpoint IN ('A0', 'A1', 'B0', 'ANCIENNE')") == 'A0,A1,ANCIENNE,B0',
                 'gardées : mise en service, flux reçu, récente, et la base d\'avant ce réglage')
        verifier(q("SELECT count(*) FROM base_inscription WHERE mountpoint = 'A0'") == '0',
                 'base mise en service : sa marque et son adresse partent')
        verifier(q("SELECT count(*) FROM alerts WHERE key = 'base:register:A2'") == '0'
                 and q("SELECT count(*) FROM alerts WHERE key = 'base:register:A1' AND resolved_at IS NULL") == '1',
                 'l\'alerte de la demande effacée part avec elle, les autres restent')
        st, _ = requete(h.port, 'PUT', '/api/v1/register/settings', {'enabled': False}, jeton=jeton)
        st2, _ = inscrire('APRES', '198.51.100.200')
        verifier(st == 200 and st2 == 403, f'refermée ({st}, {st2})')
    finally:
        h.arreter()


def main():
    if len(sys.argv) != 2 or not os.environ.get('MH_PUB_DB_URL'):
        sys.exit('usage (sous tools/base_jetable.sh) : essai_inscription.py MH_BACKOFFICE')
    with tempfile.TemporaryDirectory(prefix='mh-insc-') as d:
        jouer(Path(sys.argv[1]).resolve(), os.environ['MH_PUB_DB_URL'], Path(d))
    print(f'essai de l\'inscription sans compte : {len(ECHECS)} échec(s)' if ECHECS else
          'essai de l\'inscription sans compte : OK')
    sys.exit(1 if ECHECS else 0)


if __name__ == '__main__':
    main()
