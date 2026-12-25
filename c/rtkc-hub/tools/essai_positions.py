#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Position des bases sur une base jetable."""
import argparse
import os
from pathlib import Path
import secrets
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402


def verifier(ok, titre):
    print(('ok    ' if ok else 'ÉCHEC ') + titre)
    if not ok:
        raise AssertionError(titre)


def exercice(binaire, racine, mode):
    base = os.environ['MH_PUB_DB_URL']
    db = 'positions_' + mode
    socle.psql(base, 'postgres', 'CREATE DATABASE ' + db)
    mdp = secrets.token_hex(18) + 'Az!'
    env = {'ADMIN_PASSWORD': mdp, 'MH_MODE_DEMO': '0'}
    if mode != 'absent':
        env['VBS_ADMIN'] = mode
    h = socle.Hub(binaire, base, db, racine / db, env)

    def appel(verbe, cle, code, objet=None, jeton=None):
        st, js = requete(h.port, verbe, '/api/v1/' + cle, objet, jeton=jeton)
        verifier(st == code, f'{mode} · {verbe} {cle} → {st} (attendu {code})')
        return js

    def connexion(nom):
        return appel('POST', 'auth/login', 200, {'username': nom, 'password': mdp})['token']

    try:
        verifier(h.attendre(), 'démarrage du Hub')
        admin = connexion('admin')
        appel('GET', 'positions', 401)
        for nom, role in [('essai-op', 'operator'), ('essai-lecture', 'viewer'), ('essai-base', 'owner')]:
            appel('POST', 'users', 200, {'username': nom, 'password': mdp, 'role': role}, admin)
        appel('GET', 'positions', 403, jeton=connexion('essai-base'))
        op, lecteur = connexion('essai-op'), connexion('essai-lecture')
        for token in (admin, op, lecteur):
            doc = appel('GET', 'positions', 200, jeton=token)
            verifier(doc['totals']['all'] == 0 and doc['points'] == [] and not doc['items'], 'réseau vide')
        for q in ['state=bad', 'q=', 'q='+'x'*101, 'offset=-1', 'offset=100001', 'points=2',
                  'points=-1', 'limit=0', 'limit=201', 'autre=2']:
            appel('GET', 'positions?'+q, 400, jeton=lecteur)
        socle.psql(base, db, """
          INSERT INTO bases(mountpoint,origin,state,country) VALUES ('TEST_A','local','active','FRA'),('TESTAB','local','active','FRA');
        """)
        doc = appel('GET', 'positions?q=test%5F&points=0', 200, jeton=lecteur)
        verifier(doc['items_total'] == 1 and doc['totals']['unchecked'] == 2, 'filtre littéral et totaux globaux')
        verifier(doc['items'][0]['mountpoint'] == 'TEST_A', 'ordre de lecture')
        verifier(doc['items'][0]['horizontal_m'] is None, 'inconnue sans mesure')
    finally:
        rc = h.arreter()
        verifier(rc == 0, 'arrêt propre')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du Hub')
        verifier(not socle.ECHECS, 'assainisseurs')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as dossier:
        exercice(Path(args.c).resolve(), Path(dossier), '0')
