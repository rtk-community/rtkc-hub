#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Versions publiées du hub (/api/v1/host/release), de bout en bout.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1 ; les
relevés de l'agent, avec la clé « hub_releases » de l'hôte, sont envoyés par l'essai. Rien n'est
installé. Vérifie : qui voit quoi (administrateur, exploitant, propriétaire d'une base, sans
compte) ; bandeau et étalement avec l'identifiant réel du hub ; recherche (demande, attente, fin,
échec, autre demande en attente) ; installation de la seule version montrée ; version suspendue ;
réglage des versions candidates, éteint d'origine et noté au journal ; aucune annonce de commits.

  tools/base_jetable.sh python3 -I tools/essai_versions_hub.py [--c build/mh-backoffice-san]
"""
import argparse
import datetime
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
JETON = 'jeton-agent-essai-' + secrets.token_hex(8)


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


def releve(port, updates=None, action=None):
    corps = {'cpu_pct': 1.0, 'data': {}, 'demande_v': 1}
    if updates is not None:
        corps['updates'] = updates
    if action:
        corps['last_action'] = action
    req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/host/report', method='POST',
                                 headers={'Content-Type': 'application/json', 'X-Host-Token': JETON},
                                 data=json.dumps(corps).encode())
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.loads(r.read())


def heure(ecart=0):
    return (datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(seconds=ecart)).strftime('%Y-%m-%dT%H:%M:%SZ')


def version(tag, gravite='normale', etat='disponible', **k):
    return {'tag': tag, 'published_at': heure(-3600), 'severity': gravite, 'fr': 'Corrige la carte.', 'en': 'Fixes the map.',
            'rollout': [[0, 10], [3, 50], [7, 100]], 'suspended': False, 'state': etat, **k}


def versions(*items, ok=True, essai=0, lu=0, **k):
    return {'checked_at': heure(), 'hub_revision': 'abc', 'hub_branch': 'main', 'hub_behind': 3, 'apt_count': 0, 'reboot_required': False,
            'hub_releases': {'v': 1, 'tried_at': heure(essai), 'checked_at': heure(lu), 'ok': ok, 'ignored': 0, 'unfinished': False,
                             'installed_tag': 'v1.0.0', 'items': list(items), **k}}


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['HOST_AGENT_TOKEN'] = JETON
    hub = banc.Hub('c-versions', Path(args.c).resolve(), env, port, racine)
    R = '/api/v1/host/release'
    try:
        hub.attendre(120)
        jetons = {}
        s, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})
        admin = v['token']
        id_admin = psql(st['pg_port'], "SELECT id FROM users WHERE username = 'admin'")
        for role in ('operator', 'viewer', 'owner'):
            mdp = secrets.token_urlsafe(18)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-' + role, 'password': mdp, 'role': role})
            s2, v2 = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'essai-' + role, 'password': mdp})
            verifier(f'compte {role}', s2 == 200, f'{s} {v} {s2} {v2}')
            jetons[role] = (v2 or {}).get('token')
        hub_id = psql(st['pg_port'], 'SELECT instance_id FROM hub_instance')
        # Étiquettes dont ce hub est au premier palier, et au dernier (tirage refait ici, à part).
        def tirage(t):
            return int.from_bytes(hashlib.sha256(f'{hub_id}|{t}'.encode()).digest()[:8], 'big') % 10000
        tot = next(t for t in (f'v1.1.{i}' for i in range(9999)) if tirage(t) < 1000)
        tard = next(t for t in (f'v1.2.{i}' for i in range(9999)) if tirage(t) >= 5000)

        def lire(jeton=admin):
            return appel(port, 'GET', R, jeton)[1] or {}

        print('Avant tout relevé, puis aucune version publiée')
        v = lire()
        verifier('sans relevé : non vérifiable, jamais « à jour »', v.get('state') == 'non_verifiable' and v['banner'] is None
                 and v['reason'] == 'no_report' and v['candidates'] is False and v['search'] == {'state': 'none', 'at': None}, json.dumps(v))
        releve(port, versions())
        v = lire()
        verifier('liste vide : aucune version publiée', v['state'] == 'aucune_publiee' and v['checked_at'], json.dumps(v))
        s, h = appel(port, 'GET', '/api/v1/host', admin)
        verifier('le retard en commits reste écrit, sans conseil', h['state']['updates']['hub_behind'] == 3
                 and not any('commit' in x['detail'] for x in h['suggestions']), json.dumps(h['suggestions']))

        print('Code local modifié')
        releve(port, versions(version('v1.0.9', 'securite', 'divergente')))
        v = lire()
        verifier('correction de sécurité à reprendre à la main : bandeau, sans version installable', v['state'] == 'divergente'
                 and v['version'] is None and v['manual']['tag'] == 'v1.0.9' and v['banner']['manual'] is True
                 and v['banner']['severity'] == 'securite', json.dumps(v))
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'hub-update@v1.0.9'})
        verifier('à reprendre à la main : installation refusée', s == 409, f'{s} {v}')
        s, h = appel(port, 'GET', '/api/v1/host', admin)
        verifier('le conseil de retard sur la branche reste donné', any('3 commits en retard' in x['detail'] for x in h['suggestions']),
                 json.dumps(h['suggestions']))

        print('Bandeau : administrateur seulement')
        releve(port, versions(version(tot, 'securite')))
        v = lire()
        verifier('administrateur : version, gravité, résumé', v['state'] == 'disponible' and v['banner'] == {
            'tag': tot, 'severity': 'securite', 'fr': 'Corrige la carte.', 'en': 'Fixes the map.', 'manual': False}, json.dumps(v))
        for role in ('operator', 'viewer'):
            v = lire(jetons[role])
            verifier(f'{role} : état lisible, sans bandeau', v.get('state') == 'disponible' and v['banner'] is None, json.dumps(v))
        verifier("propriétaire d'une base : rien", lire(jetons['owner']) == {'banner': None})
        verifier('sans compte : 401', appel(port, 'GET', R)[0] == 401)
        for methode, chemin, corps in (('POST', R + '/search', None), ('PUT', R, {'candidates': True})):
            verifier(f'{methode} {chemin} : administrateur seulement',
                     [appel(port, methode, chemin, jetons[r], corps)[0] for r in ('operator', 'viewer', 'owner')] == [403] * 3)

        print('Étalement et recherche')
        releve(port, versions(version(tard)))
        v = lire()
        verifier('avant son tour : pas annoncée, et pas « à jour »', v['state'] == 'non_annoncee' and v['banner'] is None
                 and v['version'] is None, json.dumps(v))
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'hub-update@' + tard})
        verifier('version non montrée : installation refusée', s == 409, f'{s} {v}')
        time.sleep(1.1)
        s, v = appel(port, 'POST', R + '/search', admin)
        verifier('recherche demandée', s == 200 and v['search']['state'] == 'pending', f'{s} {v}')
        s, v2 = appel(port, 'POST', R + '/search', admin)
        verifier('deux fois : même recherche', s == 200 and v2['search'] == v['search'], f'{s} {v2}')
        d = releve(port, versions(version(tard), essai=-60))
        verifier("transmise à l'agent, pas close par un relevé d'avant", (d.get('demande') or {}).get('action') == 'hub-check'
                 and lire()['search']['state'] == 'pending', json.dumps(d))
        d = releve(port, versions(version(tard), essai=1))
        v = lire()
        verifier('close par le relevé suivant', d['demande'] is None and v['search']['state'] == 'done', json.dumps(v))
        verifier('version montrée avant son tour, sans bandeau', v['state'] == 'disponible' and v['version']['tag'] == tard
                 and v['version']['announced'] is False and v['version']['due_at'] and v['banner'] is None, json.dumps(v))
        s, v = appel(port, 'POST', R + '/search', admin)
        releve(port, versions(version(tard), ok=False, essai=2, lu=-7000))
        v = lire()
        verifier('recherche ratée : dite ratée, date de la dernière réussite', v['search']['state'] == 'failed'
                 and v['state'] == 'non_verifiable' and v['checked_at'] < heure(-6000), json.dumps(v))
        psql(st['pg_port'], "UPDATE host_state SET updates = '{}'")
        appel(port, 'POST', R + '/search', admin)
        psql(st['pg_port'], "UPDATE host_state SET requested_at = now() - interval '11 minutes'")
        verifier('machine muette : recherche dite sans réponse', lire()['search']['state'] == 'unanswered')

        print('Horloge reculée après la demande')
        for quand, attente in (("+ interval '3 days'", 'unanswered'), ("+ interval '2 minutes'", 'pending')):
            appel(port, 'DELETE', '/api/v1/host/request', admin)
            appel(port, 'POST', R + '/search', admin)
            psql(st['pg_port'], f'UPDATE host_state SET requested_at = now() {quand}')
            verifier(f'demande datée de now() {quand} : {attente}', lire()['search']['state'] == attente, json.dumps(lire()))
        psql(st['pg_port'], "UPDATE host_state SET requested_at = now() + interval '3 days'")
        s, v = appel(port, 'POST', R + '/search', admin)
        verifier('datée du futur : une nouvelle recherche la remplace', s == 200 and v['search']['state'] == 'pending' and psql(
            st['pg_port'], 'SELECT requested_at <= now() FROM host_state') == 't', json.dumps(v))
        psql(st['pg_port'], "UPDATE host_state SET requested_at = now() + interval '3 days'")
        d = releve(port, versions(version(tard)))
        verifier('datée du futur : close par un relevé', d['demande'] is None, json.dumps(d))

        print('Autre demande en attente, installation')
        releve(port, versions(version(tard), version('v1.0.5')))
        appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'prune'})
        s, v = appel(port, 'POST', R + '/search', admin)
        verifier("la recherche ne remplace pas une autre demande", s == 409
                 and appel(port, 'GET', '/api/v1/host', admin)[1]['state']['request'] == 'prune', f'{s} {v}')
        appel(port, 'DELETE', '/api/v1/host/request', admin)
        for a in ('hub-check', 'hub-update@', 'hub-update@main', 'hub-update@v1.0', f'hub-update@{tard};id', f'hub-update@{tard}\u0000'):
            s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': a})
            verifier(f'demande {a!r} refusée', s == 400, f'{s} {v}')
        s, v = appel(port, 'POST', '/api/v1/host/request', jetons['operator'], {'action': 'hub-update@' + tard})
        verifier('installation : administrateur seulement', s == 403, f'{s}')
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'hub-update@' + tard})
        d = releve(port)
        verifier('version montrée : installation transmise', s == 200 and d['demande']['action'] == 'hub-update@' + tard, f'{s} {d}')
        d = releve(port, versions(version(tard, etat='installee')),
                   {'action': 'hub-update@' + tard, 'ok': True, 'started_at': heure(-60), 'finished_at': heure(2), 'output': ''})
        verifier("close par le compte rendu de l'hôte", d['demande'] is None and lire()['state'] == 'a_jour', json.dumps(d))
        s, v = appel(port, 'GET', '/api/v1/host/outage', admin)
        verifier('coupure mesurée comme pour hub-update', s == 200 and tard not in json.dumps(v)
                 and v.get('state') != 'no_update', f'{s} {json.dumps(v)}')

        releve(port, versions(version(tard)))
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'hub-update@' + tard})
        d = releve(port, versions(version(tard, suspended=True)))
        verifier('suspendue entre le clic et le relevé : demande retirée, jamais livrée', s == 200 and d['demande'] is None
                 and d['request'] is None and appel(port, 'GET', '/api/v1/host', admin)[1]['state']['request'] is None, json.dumps(d))

        print('Suspension et versions candidates')
        releve(port, versions(version(tard, 'securite', suspended=True)))
        v = lire()
        verifier('suspendue : annonce arrêtée, même déjà trouvée', v['state'] == 'aucune_proposee' and v['banner'] is None
                 and v['version'] is None, json.dumps(v))
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'hub-update@' + tard})
        verifier('suspendue : installation refusée', s == 409, f'{s}')
        rc = 'v2.0.0-rc.1'
        releve(port, versions(version(rc, 'securite')))
        v = lire()
        verifier('candidate : écartée d\'origine, mais comptée', v['banner'] is None and v['hidden_candidates'] == 1, json.dumps(v))
        for corps in ({}, {'candidates': 1}, {'candidates': True, 'x': 1}, []):
            verifier(f'réglage {corps} refusé', appel(port, 'PUT', R, admin, corps)[0] == 400)
        s, v = appel(port, 'PUT', R, admin, {'candidates': True})
        verifier('candidate : annoncée avec le réglage', s == 200 and v['candidates'] is True and v['banner']['tag'] == rc, json.dumps(v))
        appel(port, 'PUT', R, admin, {'candidates': True})
        s, v = appel(port, 'PUT', R, admin, {'candidates': False})
        verifier('réglage éteint : retirée', v['candidates'] is False and v['banner'] is None, json.dumps(v))
        verifier('réglage et recherche gardés ensemble', psql(st['pg_port'],
                 "SELECT string_agg(k, ',' ORDER BY k) FROM settings, jsonb_object_keys(value) k WHERE key = 'hote:versions'")
                 == 'candidates,searched_at,seen')
        verifier('réglage noté, une fois par changement', psql(st['pg_port'],
                 "SELECT string_agg(action, ',' ORDER BY id) FROM moderation_log WHERE target = 'versions'")
                 == 'hub_candidates_on,hub_candidates_off')
        releve(port, versions(version(rc), installed_tag='v1.0.0-rc.1', essai=1) | {})
        psql(st['pg_port'], "UPDATE host_state SET updates = jsonb_set(updates, '{hub_releases,items,0,rollout}', '[[0,100]]')")
        verifier('hub déjà sur une candidate : annoncée', (lire()['banner'] or {}).get('tag') == rc)
        for faux in ('"x"', '[]', '{"v":1,"items":{}}', '{"v":1,"items":[1,null,{}],"ok":true}'):
            psql(st['pg_port'], f"UPDATE host_state SET updates = jsonb_build_object('hub_releases', '{faux}'::jsonb)")
            verifier(f'relevé abîmé {faux} : non vérifiable', lire().get('state') == 'non_verifiable')
    finally:
        rc_hub = hub.arreter()
    verifier('arrêt propre', rc_hub == 0, f'code {rc_hub}')
    journal = (racine / 'c-versions.log').read_text(errors='replace')
    verifier('journal : auteur de la recherche', f'recherche des versions publiées demandée par le compte n°{id_admin}' in journal)
    verifier('journal : demande retirée', f'(hub-update@{tard}) retirée' in journal)
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans mot de passe ni jeton', st['admin_password'] not in journal and JETON not in journal)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_versions_hub : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-versions-hub.'))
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
    print(f'{Path(sys.argv[0]).stem} : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
