#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Trajet des corrections sur une base jetable."""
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
    db = 'trajet_' + mode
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
        appel('GET', 'corrections', 401)
        for nom, role in [('essai-op', 'operator'), ('essai-lecture', 'viewer'), ('essai-base', 'owner')]:
            appel('POST', 'users', 200, {'username': nom, 'password': mdp, 'role': role}, admin)
        appel('GET', 'corrections', 403, jeton=connexion('essai-base'))
        op, lecteur = connexion('essai-op'), connexion('essai-lecture')
        for token in (admin, op, lecteur):
            resultat = appel('GET', 'corrections', 200, jeton=token)
            verifier(resultat['schema'] == 'rtkc.corrections/1', 'schéma du trajet')
            verifier(resultat['rovers'] is None, 'sans observation, aucune estimation')
        verifier('vbsp' not in str(resultat), 'aucune mention de VBS+ pour le lecteur')
        socle.psql(base, db,
                   "INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, vbs_active,"
                   " ip, user_agent, started_at, last_seen_at, lat, lon, distance_km)"
                   " VALUES (9202, 'client', 'VBS', 'VIRT1', true, '198.51.100.22', 'essai-rover',"
                   " now() - interval '1 minute', now(), 46.5, 2.5, 4.2);"
                   " INSERT INTO rover_sessions (session_id, software, ttff_s, time_fix_s, time_float_s,"
                   " time_dgnss_s, time_single_s, fix_losses, gga_count, class, last_quality, last_nsats, time_vbs_s)"
                   " SELECT id, 'essai-logiciel', 12.5, 40, 10, 0, 0, 1, 50, 'statique', 4, 17, 38"
                   " FROM sessions WHERE caster_id = 9202")
        socle.psql(base, db, """
          INSERT INTO settings(key,value) VALUES ('caster:virtual',jsonb_build_object('state','absent','at',now()))
            ON CONFLICT(key) DO UPDATE SET value=excluded.value;
          INSERT INTO rover_derniere_position SELECT id,now() FROM sessions WHERE caster_id=9202;
        """)
        doc = appel('GET', 'corrections', 200, jeton=admin)
        verifier(doc['rovers']['fixed'] == 1 and doc['rovers']['total'] == 1, 'fixe compté une fois')
        for champ in ('essai-rover', '198.51.100.22', 'essai-logiciel', 'session_id', 'user_agent', 'caster_id'):
            verifier(champ not in str(doc), 'absence de donnée individuelle')
        socle.psql(base, db, "UPDATE rover_derniere_position SET at=now()-interval '61 seconds'")
        verifier(appel('GET', 'corrections', 200, jeton=op)['rovers']['fixed'] == 0, 'résultat périmé')
        socle.psql(base, db, "DELETE FROM sessions WHERE caster_id=9202")
        verifier(socle.psql(base, db, 'SELECT count(*) FROM rover_derniere_position') == '0', 'effacement en cascade')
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
