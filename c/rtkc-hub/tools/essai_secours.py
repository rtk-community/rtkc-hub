#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de l'assistant de la machine de secours du hub C (src/routes_secours.c, src/secours.c).

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, avec
un rapport de redondance écrit par l'essai (FAILOVER_STATUS_FILE), puis vérifie :

  - droits : 401 sans compte, 403 pour un propriétaire de bases, lecture par l'opérateur, 403
    en écriture pour l'opérateur ;
  - refus (400) d'une question inconnue, d'une adresse avec port ou schéma, d'une durée hors
    30 à 300 s, d'une relecture trop tôt ; rien d'écrit après un refus ;
  - parcours des questions, étape en cours, relecture effacée par un changement ;
  - copie des données lue dans le rapport (absent, puis récent avec un retard de 0,4 s) ;
  - bascule automatique toujours rendue coupée, aucune demande de bascule enregistrée
    (failover_requests vide), aucun fichier écrit à côté du rapport ;
  - essais de bascule : inconnus sans relevé, puis relus dans transitions.json écrit par le vrai
    contrôleur de deploy/failover (services factices, aucune action réelle) ;
  - moderation_log : une ligne par changement réel ; journal sans nom de compte ni mot de passe,
    sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_secours.py [--c build/mh-backoffice-san]
"""
import argparse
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


A = '/api/v1/bascule/assistant'


def rapport(chemin, lag):
    texte = json.dumps({'schema': 1, 'observed_unix_ms': int(time.time() * 1000), 'node': 'hub-site-a',
                        'hub': {'role': 'active', 'generation': 3, 'authority_revoked': False, 'peer_healthy': True,
                                'replication_lag_seconds': lag},
                        'ginan': {'phase': 'idle', 'generation': 1, 'worker': None}})
    tmp = chemin.with_suffix('.tmp')
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, 'w') as f:
        f.write(texte)
    os.replace(tmp, chemin)


def ecrire_essais(dossier):
    """Promotion demandée puis réintégration, jouées par le vrai contrôleur de deploy/failover avec
    des services factices (aucun service, aucune adresse, aucune base touchés) ; son Reporter écrit
    transitions.json à côté du rapport. Horloge murale factice : 35,5 s par promotion."""
    sys.path.insert(0, str(ICI.parent.parent.parent / 'deploy' / 'failover'))
    from controller import Controller  # noqa: E402
    from reporting import Reporter  # noqa: E402

    class Memoire:
        def __init__(self):
            self.etat = dict(schema=1, node='b', peer='a', role='standby', generation=1, events=[])

        def load(self):
            return json.loads(json.dumps(self.etat))

        def save(self, v):
            self.etat = json.loads(json.dumps(v))

    class Faux:
        def fence(self, peer, nonce):
            return dict(peer=peer, nonce=nonce, isolated=True)

        def __getattr__(self, nom):
            return lambda *a: True

    heures = iter([1_800_000_000.0, 1_800_000_035.5, 1_800_000_100.0, 1_800_000_101.0])
    c = Controller('b', 'a', Memoire(), Faux(), lambda: 0, wallclock=lambda: next(heures))
    obs = dict(gateway_ok=True, local_healthy=True, peer_healthy=False, local_recovery=True,
               wal_replay_complete=True, synchronous_history=True, private_files_match=True)
    c.promote(obs)
    c.tick(dict(obs, local_healthy=False))
    c.rejoin(dict(peer_healthy=True, peer_primary=True, local_stopped=True, same_database_system=True))
    with Reporter(str(dossier), lambda: 1) as r:
        r.publish(c, {})
    verifier('transitions.json privé (0600)', (os.stat(dossier / 'transitions.json').st_mode & 0o777) == 0o600)


def etats(v):
    return [e['state'] for e in v['steps']]


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    dossier = racine / 'redondance'
    dossier.mkdir(mode=0o700)
    statut = dossier / 'etat.json'
    env['FAILOVER_STATUS_FILE'] = str(statut)
    hub = banc.Hub('c-secours', Path(args.c).resolve(), env, port, racine)
    secrets_vus = [st['admin_password']]
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role, nom in (('operator', 'essai-operateur'), ('owner', 'essai-proprio')):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            verifier(f'compte {nom} créé', s in (200, 201), f'{s} {message(v)}')
            jetons[role] = connexion(port, nom, mdp)

        print('Droits')
        for methode, corps in (('GET', None), ('PUT', {'location': 'autre_pays'})):
            s, _ = appel(port, methode, A, None, corps)
            verifier(f'{methode} sans compte : 401', s == 401, f'{s}')
            s, _ = appel(port, methode, A, jetons['owner'], corps)
            verifier(f'{methode} propriétaire : 403', s == 403, f'{s}')
            s, v = appel(port, methode, A, jetons['operator'], corps)
            attendu = 200 if methode == 'GET' else 403
            verifier(f'{methode} opérateur : {attendu}', s == attendu, f'{s} {message(v)}')

        print('Départ')
        s, v = appel(port, 'GET', A, admin)
        verifier('vue : 200', s == 200, f'{s} {message(v)}')
        verifier('bascule automatique coupée', v.get('automatic_failover') is False, message(v))
        verifier('étapes de départ', etats(v) == ['current', 'todo', 'todo', 'todo', 'outside', 'todo'], message(etats(v)))
        verifier('copie : rapport absent', v['copy']['state'] == 'unavailable', message(v['copy']))
        verifier('règle par défaut 30 s, observation 7,5 s', v['failure_seconds'] == 30
                 and v['observation_max_seconds'] == 7.5 and v['failure_seconds_min'] == 30
                 and v['failure_seconds_max'] == 300, message(v))
        verifier('proposition fermée', v['controller_proposal'] == {'enabled': False, 'failure_seconds': 30,
                                                                    'fencing_adapter': 'unconfigured'},
                 message(v['controller_proposal']))

        print('Refus')
        for corps, motif in (({'inconnue': 1}, 'question inconnue'),
                             ({'standby_host': 'https://secours.exemple.invalid'}, 'schéma'),
                             ({'standby_host': 'secours.exemple.invalid:8443'}, 'port'),
                             ({'standby_host': 'a b'}, 'espace'),
                             ({'location': 'lune'}, 'lieu'),
                             ({'isolation': 'oui'}, 'isolement'),
                             ({'device_host': 'boitier.exemple.invalid'}, 'boîtier sans isolement par boîtier'),
                             ({'failure_seconds': 29}, 'durée trop courte'),
                             ({'failure_seconds': 301}, 'durée trop longue'),
                             ({'reviewed': True}, 'relecture trop tôt'),
                             ({}, 'vide'), ([], 'tableau')):
            s, v = appel(port, 'PUT', A, admin, corps)
            verifier(f'refusé ({motif}) : 400', s == 400, f'{s} {message(v)}')
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'bascule:assistant'")
        verifier('rien écrit après les refus', n == '0', n)

        print('Parcours')
        s, v = appel(port, 'PUT', A, admin, {'standby_host': 'secours.exemple.invalid', 'location': 'autre_pays'})
        verifier('machine et lieu : 200', s == 200 and v['current_step'] == 3, f'{s} {message(v)}')
        s, v = appel(port, 'PUT', A, admin, {'isolation': 'boitier', 'device_host': '192.0.2.5', 'device_outlet': 2})
        verifier('boîtier : 200, isolement prêt', s == 200 and v['isolation_ready'] is True
                 and v['controller_proposal']['fencing_adapter'] == 'external'
                 and v['controller_proposal']['enabled'] is False, f'{s} {message(v)}')
        verifier('bascule automatique toujours coupée', v.get('automatic_failover') is False)
        s, v = appel(port, 'PUT', A, admin, {'failure_seconds': 45})
        verifier('règle : 200', s == 200 and v['failure_seconds'] == 45 and v['current_step'] == 6, f'{s} {message(v)}')
        s, v = appel(port, 'PUT', A, admin, {'reviewed': True})
        verifier('relecture : 200', s == 200 and isinstance(v.get('reviewed_at'), str) and v['current_step'] == 0,
                 f'{s} {message(v)}')
        s, v = appel(port, 'PUT', A, admin, {'failure_seconds': 45})
        verifier('même réponse : relecture gardée', s == 200 and v.get('reviewed_at') is not None, f'{s}')
        s, v = appel(port, 'PUT', A, admin, {'isolation': 'aucun'})
        verifier('changement : relecture effacée, boîtier oublié', s == 200 and v.get('reviewed_at') is None
                 and v['answers']['device_host'] is None and v['isolation_ready'] is False, f'{s} {message(v)}')
        verifier('copie toujours à faire (rapport absent)', etats(v)[1] == 'todo', message(etats(v)))

        print('Copie des données (rapport du contrôleur)')
        rapport(statut, 0.4)
        s, v = appel(port, 'GET', A, jetons['operator'])
        verifier('rapport récent : copie faite, retard 0,4 s', s == 200 and v['copy'] == {
            'state': 'recent', 'role': 'active', 'peer_healthy': True, 'lag_seconds': 0.4}
                 and etats(v)[1] == 'done', f'{s} {message(v)}')
        rapport(statut, None)
        s, v = appel(port, 'GET', A, admin)
        verifier('retard inconnu : copie à faire', s == 200 and etats(v)[1] == 'todo', f'{s} {message(v)}')
        verifier('rien d\'écrit à côté du rapport', sorted(p.name for p in dossier.iterdir()) == ['etat.json'],
                 message(sorted(p.name for p in dossier.iterdir())))

        print('Essais de bascule (enregistrés par le contrôleur, deploy/failover)')
        s, v = appel(port, 'GET', A, admin)
        verifier('aucun relevé des essais : inconnu, raison donnée', s == 200 and v['tests']['state'] == 'unavailable'
                 and v['tests']['last'] is None and etats(v)[4] == 'outside', f'{s} {message(v.get("tests"))}')
        ecrire_essais(dossier)
        s, v = appel(port, 'GET', A, jetons['operator'])
        t = v.get('tests') or {}
        p = t.get('last_promote') or {}
        verifier('essais écrits par le vrai contrôleur (faux services) relus par le hub', s == 200
                 and t.get('state') == 'recorded' and t.get('count') == 2 and p.get('result') == 'ok'
                 and p.get('origin') == 'operator' and p.get('duration_seconds') == 35.5
                 and p.get('started_at') == '2027-01-15T08:00:00Z' and t['last']['kind'] == 'rejoin',
                 message(t))
        verifier('essai réussi : étape « essai » faite, bascule automatique toujours coupée',
                 etats(v)[4] == 'done' and v.get('automatic_failover') is False, message(etats(v)))

        print('Aucune action')
        n = psql(st['pg_port'], 'SELECT count(*) FROM failover_requests')
        verifier('aucune demande de bascule enregistrée', n == '0', n)
        lignes = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'bascule_assistant'")
        verifier('une ligne de moderation_log par changement réel', lignes == '5', lignes)
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    journal = (racine / 'c-secours.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans nom de compte', 'essai-operateur' not in journal and 'essai-proprio' not in journal)
    verifier('journal sans mot de passe', not any(m in journal for m in secrets_vus))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_secours : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-secours-hub.'))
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
    print(f'essai_secours : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
