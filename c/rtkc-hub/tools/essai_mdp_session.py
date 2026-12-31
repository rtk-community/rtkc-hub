#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Mot de passe redemandé dans une session ouverte : essais limités par session, de bout en bout.

La session qui se trompe cinq fois est suspendue, le bon mot de passe compris ; la connexion et les
autres sessions du même compte ne sont pas touchées ; une ligne au journal du hub.

    tools/base_jetable.sh python3 -I tools/essai_mdp_session.py build/mh-backoffice-san
"""

import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import login, requete  # noqa: E402

ADMIN = 'Admin-essai-session-2024'
NEUF = 'Nouveau-mot-de-passe-2024'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_mdps')
    h = socle.Hub(binaire, base_url, 'essai_mdps', racine / 'a', {'ADMIN_PASSWORD': ADMIN})

    def changer(jeton, actuel):
        return requete(h.port, 'POST', '/api/v1/me/password', {'current': actuel, 'new': NEUF}, jeton=jeton)[0]

    try:
        verifier(h.attendre(), 'le hub démarre')
        jetons = []
        for _ in range(2):
            st, js = login(h.port, 'admin', ADMIN, None)
            jetons.append((js or {}).get('token', ''))
            verifier(st == 200 and jetons[-1], f'connexion ({st})')
        ailleurs, mienne = jetons
        codes = [changer(ailleurs, f'faux-mot-de-passe-{i}') for i in range(5)]
        verifier(codes == [400] * 5, f'cinq essais faux ({codes})')
        st = changer(ailleurs, ADMIN)
        verifier(st == 429, f'sixième essai, même bon : suspendu dans cette session ({st})')
        journal = h.chemin_journal.read_text(errors='replace')
        verifier('mots de passe faux dans une session ouverte' in journal, 'ligne au journal du hub')
        st, _ = login(h.port, 'admin', ADMIN, None)
        verifier(st == 200, f'le compte se connecte toujours ({st})')
        st = changer(mienne, ADMIN)
        verifier(st == 200, f'une autre session du même compte change le mot de passe ({st})')
        st, _ = requete(h.port, 'GET', '/api/v1/me', jeton=ailleurs)
        verifier(st == 401, f'la session suspendue est alors fermée ({st})')
    finally:
        h.arreter()


def main():
    if len(sys.argv) != 2 or not os.environ.get('MH_PUB_DB_URL'):
        sys.exit('usage (sous tools/base_jetable.sh) : essai_mdp_session.py MH_BACKOFFICE')
    with tempfile.TemporaryDirectory(prefix='mh-mdps-') as d:
        jouer(Path(sys.argv[1]).resolve(), os.environ['MH_PUB_DB_URL'], Path(d))
    print(f'essai des mots de passe en session : {len(ECHECS)} échec(s)' if ECHECS else
          'essai des mots de passe en session : OK')
    sys.exit(1 if ECHECS else 0)


if __name__ == '__main__':
    main()
