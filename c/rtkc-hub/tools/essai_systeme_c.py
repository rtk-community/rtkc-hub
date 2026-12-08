#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai des données Système propres au hub C (src/routes_systeme_c.c).

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, puis :

  - invitations de comptes : droits (401, 403 opérateur), refus (400 identifiant, rôle, durée ; 409
    compte existant), jeton montré une fois et absent de la base (seule l'empreinte SHA-256),
    acceptation (compte créé, connexion avec le mot de passe choisi), jeton à usage unique,
    révocation (le jeton ne sert plus), moderation_log ;
  - dernière venue : jour UTC des sessions (arrondi au jour), rien de plus précis dans la réponse ;
  - coupure de la mise à jour du hub : sans mise à jour (inconnue et raison), puis mesurée sur des
    relevés host_metrics écrits par l'essai autour d'une action « hub-update », mesure gardée ;
  - journal sans jeton, sans mot de passe, sans nom de compte, sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_systeme_c.py [--c build/mh-backoffice-san]
"""
import argparse
import hashlib
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None):
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            brut, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        brut, statut = e.read(), e.code
    try:
        return statut, json.loads(brut)
    except ValueError:
        return statut, None


def connexion(port, nom, mdp):
    statut, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion refusée ({statut})')
    return v['token']


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False) if v is not None else ''



I = '/api/v1/account-invitations'


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    hub = banc.Hub('c-systeme', Path(args.c).resolve(), env, port, racine)
    secrets_vus = [st['admin_password']]
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        mdp_op = secrets.token_urlsafe(18)
        secrets_vus.append(mdp_op)
        s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-operateur', 'password': mdp_op,
                                                             'role': 'operator'})
        verifier('opérateur créé', s == 200, f'{s} {message(v)}')
        op = connexion(port, 'essai-operateur', mdp_op)

        print('Invitations : droits et refus')
        s, _ = appel(port, 'GET', I)
        verifier('liste sans compte : 401', s == 401, f'{s}')
        s, _ = appel(port, 'GET', I, op)
        verifier('liste opérateur : 403', s == 403, f'{s}')
        s, _ = appel(port, 'POST', I, op, {'username': 'x', 'role': 'viewer'})
        verifier('création opérateur : 403', s == 403, f'{s}')
        for corps, motif in (({'username': '', 'role': 'viewer'}, 'identifiant vide'),
                             ({'username': 'a', 'role': 'root'}, 'rôle'),
                             ({'username': 'a', 'role': 'viewer', 'days': 31}, 'durée'),
                             ({'username': 'a', 'role': 'viewer', 'email': 'a@b'}, 'champ inconnu')):
            s, v = appel(port, 'POST', I, admin, corps)
            verifier(f'refusé ({motif}) : 400', s == 400, f'{s} {message(v)}')
        s, v = appel(port, 'POST', I, admin, {'username': 'essai-operateur', 'role': 'viewer'})
        verifier('compte existant : 409', s == 409, f'{s} {message(v)}')
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'comptes:invitations'")
        verifier('rien écrit après les refus', n == '0', n)

        print('Invitations : création, acceptation')
        s, v = appel(port, 'POST', I, admin, {'username': 'essai-invitee', 'role': 'viewer', 'days': 2})
        verifier('invitation créée : 200', s == 200 and len(v.get('token', '')) == 40
                 and v['path'].endswith('#jeton=' + v['token']) and v['invitation']['state'] == 'pending',
                 f'{s} {message(v)}')
        jeton = v['token']
        secrets_vus.append(jeton)
        base = psql(st['pg_port'], "SELECT value::text FROM settings WHERE key = 'comptes:invitations'")
        verifier('jeton absent de la base', jeton not in base)
        verifier('empreinte SHA-256 en base', hashlib.sha256(jeton.encode()).hexdigest() in base)
        s, v = appel(port, 'GET', I, admin)
        verifier('liste : jeton ni empreinte', s == 200 and len(v['items']) == 1 and jeton not in message(v)
                 and 'token_sha256' not in message(v), f'{s} {message(v)}')
        s, v = appel(port, 'POST', I, admin, {'username': 'essai-invitee', 'role': 'viewer'})
        verifier('déjà invité : 400', s == 400, f'{s} {message(v)}')
        s, v = appel(port, 'POST', I + '/accept', None, {'token': 'A' * 40, 'password': 'x' * 12})
        verifier('jeton inconnu : 404', s == 404, f'{s}')
        s, v = appel(port, 'POST', I + '/accept', None, {'token': jeton, 'password': 'court'})
        verifier('mot de passe court : 400', s == 400, f'{s}')
        mdp_inv = secrets.token_urlsafe(18)
        secrets_vus.append(mdp_inv)
        s, v = appel(port, 'POST', I + '/accept', None, {'token': jeton, 'password': mdp_inv})
        verifier('acceptation : compte créé', s == 200 and v['role'] == 'viewer' and v['id'] > 0, f'{s} {message(v)}')
        try:
            invitee = connexion(port, 'essai-invitee', mdp_inv)
            verifier('connexion avec le mot de passe choisi', bool(invitee))
        except RuntimeError as e:
            verifier('connexion avec le mot de passe choisi', False, str(e))
        s, v = appel(port, 'POST', I + '/accept', None, {'token': jeton, 'password': mdp_inv})
        verifier('jeton à usage unique : 404', s == 404, f'{s}')
        s, v = appel(port, 'GET', I, admin)
        verifier('invitation utilisée', s == 200 and v['items'][0]['state'] == 'used'
                 and isinstance(v['items'][0]['user_id'], int), f'{s} {message(v)}')

        print('Invitations : révocation')
        s, v = appel(port, 'POST', I, admin, {'username': 'essai-revoquee', 'role': 'owner'})
        verifier('deuxième invitation', s == 200, f'{s}')
        jeton2, id2 = v['token'], v['invitation']['id']
        secrets_vus.append(jeton2)
        s, v = appel(port, 'POST', f'{I}/{id2}/revoke', op)
        verifier('révocation opérateur : 403', s == 403, f'{s}')
        s, v = appel(port, 'POST', f'{I}/{id2}/revoke', admin)
        verifier('révocation : 200', s == 200 and any(x['id'] == id2 and x['state'] == 'revoked' for x in v['items']),
                 f'{s} {message(v)}')
        s, v = appel(port, 'POST', f'{I}/{id2}/revoke', admin)
        verifier('deuxième révocation : 409', s == 409, f'{s}')
        s, v = appel(port, 'POST', f'{I}/ZZZZZZZZZZZZ/revoke', admin)
        verifier('invitation inconnue : 404', s == 404, f'{s}')
        s, v = appel(port, 'POST', I + '/accept', None, {'token': jeton2, 'password': 'y' * 12})
        verifier('jeton révoqué : 404', s == 404, f'{s}')
        n = psql(st['pg_port'], "SELECT count(*) FROM users WHERE username = 'essai-revoquee'")
        verifier('aucun compte pour l\'invitation révoquée', n == '0', n)
        lignes = psql(st['pg_port'], "SELECT string_agg(action, ',' ORDER BY id) FROM moderation_log"
                                     " WHERE action LIKE 'invitation_%'")
        verifier('moderation_log', lignes == 'invitation_created,invitation_used,invitation_created,'
                 'invitation_revoked', lignes)

        print('Dernière venue')
        s, v = appel(port, 'GET', '/api/v1/users/last-seen', op)
        verifier('opérateur : 403', s == 403, f'{s}')
        s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-ancien', 'role': 'viewer'})
        verifier('compte sans connexion créé', s == 200, f'{s}')
        uid = str(v['id'])
        s, v = appel(port, 'GET', '/api/v1/users/last-seen', admin)
        verifier('jamais venu : inconnu', s == 200 and uid not in v['days'], f'{s} {message(v)}')
        psql(st['pg_port'], "INSERT INTO user_sessions (id, user_id, token_hash, last_seen) VALUES"
             f" ('essai-1', {uid}, 'essai-h1', '2026-03-04 23:59:58+00'),"
             f" ('essai-2', {uid}, 'essai-h2', '2026-02-01 08:00:00+00')")
        s, v = appel(port, 'GET', '/api/v1/users/last-seen', admin)
        verifier('jour UTC, arrondi au jour', s == 200 and v['days'].get(uid) == '2026-03-04'
                 and v['rounding'] == 'day_utc' and isinstance(v['kept_days'], int), f'{s} {message(v)}')
        verifier('rien de plus précis que le jour', '23:59' not in message(v) and 'T' not in v['days'].get(uid, 'T'))

        print('Coupure de la mise à jour du hub')
        s, v = appel(port, 'GET', '/api/v1/host/outage', op)
        verifier('sans mise à jour : inconnue et raison', s == 200 and v['last'] is None
                 and v['reason'] == 'no_hub_update_recorded', f'{s} {message(v)}')
        psql(st['pg_port'], "INSERT INTO host_metrics (at) SELECT timestamptz '2026-01-01 10:00:00+00'"
             " + make_interval(secs => x) FROM unnest(ARRAY[0, 30, 60, 155, 185, 215, 245]) AS x")
        psql(st['pg_port'], "UPDATE host_state SET last_action = jsonb_build_object('action', 'hub-update',"
             " 'started_at', '2026-01-01T10:00:50Z', 'finished_at', '2026-01-01T10:02:30Z', 'ok', true)")
        s, v = appel(port, 'GET', '/api/v1/host/outage', op)
        verifier('mesurée : 95 s au plus, 65 s au moins', s == 200 and v['source'] == 'host_metrics'
                 and v['last']['gap_s'] == 95 and v['last']['lower_s'] == 65 and v['last']['ok'] is True,
                 f'{s} {message(v)}')
        psql(st['pg_port'], "UPDATE host_state SET last_action = jsonb_build_object('action', 'prune',"
             " 'started_at', '2026-01-02T10:00:00Z', 'finished_at', '2026-01-02T10:00:05Z', 'ok', true)")
        s, v = appel(port, 'GET', '/api/v1/host/outage', admin)
        verifier('mesure gardée après une autre action', s == 200 and v['source'] == 'kept'
                 and v['last']['gap_s'] == 95, f'{s} {message(v)}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    journal = (racine / 'c-systeme.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans nom de compte', 'essai-invitee' not in journal and 'essai-revoquee' not in journal)
    verifier('journal sans jeton ni mot de passe', not any(m in journal for m in secrets_vus))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_systeme_c : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-systeme-c.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_systeme_c : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
