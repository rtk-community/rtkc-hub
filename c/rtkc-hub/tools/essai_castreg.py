#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai des réglages du caster vus du hub (hub C : GET /api/v1/caster/settings,
src/routes_castreg.c, src/castreg.c).

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1,
avec CASTER_AUTH_HASH=off et une adresse publique d'essai (aucun caster joint). Vérifie :

  - droits : 401 sans compte, 403 pour un propriétaire de base, 200 pour un lecteur ;
  - ports et réglages rendus depuis la configuration du hub, différence avec le choix
    recommandé (CASTER_AUTH_HASH), source « env », aucune modification par l'API (PUT : 405) ;
  - heure de la sourcetable = date de modification de sourcetable.dat ; fichier absent : null ;
  - rien écrit en base ; journal sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_castreg.py [--c build/mh-backoffice-san]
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


P = '/api/v1/caster/settings'


def iso_ms(chemin):
    ns = os.stat(chemin).st_mtime_ns
    return time.strftime('%Y-%m-%dT%H:%M:%S', time.gmtime(ns // 10**9)) + f'.{(ns // 10**6) % 1000:03d}Z'


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['CASTER_AUTH_HASH'] = 'off'
    env['HUB_PUBLIC_CASTER_HOST'] = 'rtk.example.org'
    env['HUB_PUBLIC_CASTER_PORT'] = '443'
    hub = banc.Hub('c-castreg', Path(args.c).resolve(), env, port, racine)
    dossier = Path(env['CASTER_CONFIG_DIR'])
    secrets_vus = [st['admin_password']]
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role in ('owner', 'viewer'):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': f'essai-{role}', 'password': mdp,
                                                                'role': role})
            verifier(f'compte {role} créé', s in (200, 201), f'{s} {message(v)}')
            jetons[role] = connexion(port, f'essai-{role}', mdp)

        n0 = psql(st['pg_port'], 'SELECT count(*) FROM settings')
        print('Droits')
        s, _ = appel(port, 'GET', P)
        verifier('sans compte : 401', s == 401, f'{s}')
        s, _ = appel(port, 'GET', P, jetons['owner'])
        verifier('propriétaire de base : 403', s == 403, f'{s}')
        s, _ = appel(port, 'GET', P, jetons['viewer'])
        verifier('lecteur : 200', s == 200, f'{s}')
        for methode in ('PUT', 'POST', 'DELETE'):
            s, _ = appel(port, methode, P, admin, {} if methode != 'DELETE' else None)
            verifier(f'{methode} : refusé (lecture seule)', s in (404, 405), f'{s}')

        print('Réglages et ports')
        s, v = appel(port, 'GET', P, admin)
        verifier('vue rendue', s == 200 and v['editable'] is False, f'{s} {message(v)}')
        verifier('réglage : CASTER_AUTH_HASH off, fixé par la variable',
                 v['settings'] == [{'key': 'auth_hash', 'variable': 'CASTER_AUTH_HASH', 'current': 'off',
                                    'recommended': 'sha512', 'source': 'env', 'editable': False}], message(v))
        verifier('différence : passer CASTER_AUTH_HASH à sha512',
                 v['diff'] == [{'key': 'auth_hash', 'variable': 'CASTER_AUTH_HASH', 'current': 'off',
                                'recommended': 'sha512'}], message(v))
        verifier('current / recommended', v['current'] == {'auth_hash': 'off', 'public_host': 'rtk.example.org'}
                 and v['recommended'] == {'auth_hash': 'sha512'}, message(v))
        ferme = int(env['CASTER_PORT'])
        verifier('ports', v['ports'] == [
            {'role': 'ntrip', 'host': '127.0.0.1', 'port': ferme, 'setting': 'CASTER_PORT', 'tls': False},
            {'role': 'admin', 'host': '127.0.0.1', 'port': ferme, 'setting': 'CASTER_ADM_PORT', 'tls': False},
            {'role': 'public', 'host': 'rtk.example.org', 'port': 443, 'setting': 'HUB_PUBLIC_CASTER_PORT',
             'tls': None}], message(v['ports']))

        print('Heure de la sourcetable')
        st_dat = dossier / 'sourcetable.dat'
        if st_dat.exists():
            verifier('heure = date du fichier écrit par le hub', v['sourcetable_at'] == iso_ms(st_dat), message(v))
            st_dat.unlink()
        s, v = appel(port, 'GET', P, admin)
        verifier('fichier absent : null', v['sourcetable_at'] is None and v['files'][0]['present'] is False,
                 message(v))
        st_dat.write_bytes(b'STR;ESSAI;\r\nENDSOURCETABLE\r\n')
        os.utime(st_dat, ns=(1796385600_123_000_000, 1796385600_123_000_000))
        s, v = appel(port, 'GET', P, admin)
        verifier('heure = date de modification', v['sourcetable_at'] == '2026-12-04T12:00:00.123Z', message(v))
        verifier('taille du fichier', v['files'][0] == {'name': 'sourcetable.dat', 'present': True,
                                                         'updated_at': '2026-12-04T12:00:00.123Z',
                                                         'bytes': 28}, message(v['files']))
        n = psql(st['pg_port'], 'SELECT count(*) FROM settings')
        verifier('rien écrit en base (settings)', n == n0, f'{n0} -> {n}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    journal = (racine / 'c-castreg.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans mot de passe', not any(m in journal for m in secrets_vus))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_castreg : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-castreg-hub.'))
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
    print(f'essai_castreg : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
