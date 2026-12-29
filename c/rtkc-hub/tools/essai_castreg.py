#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai des réglages du caster (hub C : GET et PUT /api/v1/caster/settings, POST
/api/v1/caster/hot-reload ; src/routes_castreg.c, src/castreg.c, src/castreg_reglages.c,
src/castreg_db.c).

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1,
avec CASTER_AUTH_HASH=off, une adresse publique d'essai (aucun caster joint), HUB_CASTER_YAML sur
une copie de deploy/caster/caster.yaml et HUB_CASTER_TLS_DIR sur un dossier jetable. Vérifie :

  - droits : 401 sans compte, 403 pour un propriétaire de base, 200 pour un lecteur ; PUT réservé
    à l'administrateur (403 lecteur et opérateur) ; « Recharger sans couper » à l'opérateur ;
  - vue : réglages, choix recommandés, différence, « to_apply », réglages éteints et leur raison ;
  - PUT : 400 au format des erreurs (corps vide, valeur ou clé inconnue), 403 feature_disabled
    (certificat automatique, versions NTRIP), 409 sur 443 sans fichiers du certificat ; ports
    écrits dans le seul bloc balisé (reste du fichier à l'octet près, copie .precedent), lus
    ensuite ; date d'expiration d'un certificat fabriqué pendant l'essai ; journal de modération
    et onglet « Journal » ; double authentification « demandée aux opérateurs » appliquée aux
    actions sensibles ; mots de passe faux : 15 min de verrou au 10e essai ;
  - seuil de la source muette : requête de mh-poller jouée sur la base, réglage pris ; coupure
    automatique : tools/essai_castreg_coupure.py ;
  - journal détaillé du caster (adresses et positions des rovers) : éteint d'origine, 24 h au plus ou en
    permanence, ni prolongé ni allumé sans la place prévue dans caster.yaml, inscrit au journal, éteint
    sur une valeur inconnue ; ce que le hub en écrit pour le caster : tools/essai_publication_caster.py ;
  - heure de la sourcetable = date de modification de sourcetable.dat ; fichier absent : null ;
  - journal sans rapport d'assainisseur ni mot de passe.

  tools/base_jetable.sh python3 -I tools/essai_castreg.py [--c build/mh-backoffice-san]
"""
import argparse
import calendar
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


def totp(b32):
    """Code TOTP (RFC 6238 : SHA-1, 6 chiffres, 30 s) d'un secret en base 32."""
    import base64
    import hashlib
    import hmac
    import struct
    cle = base64.b32decode(b32 + '=' * (-len(b32) % 8))
    h = hmac.new(cle, struct.pack('>Q', int(time.time()) // 30), hashlib.sha1).digest()
    o = h[-1] & 15
    return f"{(struct.unpack('>I', h[o:o + 4])[0] & 0x7fffffff) % 1000000:06d}"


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
    yaml = racine / 'caster-conf' / 'caster.yaml'
    yaml.parent.mkdir(parents=True)
    yaml_orig = (ICI.parent.parent.parent / 'deploy' / 'caster' / 'caster.yaml').read_bytes()
    yaml.write_bytes(yaml_orig)
    tls = racine / 'caster-tls'
    tls.mkdir()
    env['HUB_CASTER_YAML'] = str(yaml)
    env['HUB_CASTER_TLS_DIR'] = str(tls)
    hub = banc.Hub('c-castreg', Path(args.c).resolve(), env, port, racine)
    dossier = Path(env['CASTER_CONFIG_DIR'])
    secrets_vus = [st['admin_password']]
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role in ('owner', 'viewer', 'operator'):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': f'essai-{role}', 'password': mdp,
                                                                'role': role})
            verifier(f'compte {role} créé', s in (200, 201), f'{s} {message(v)}')
            jetons[role] = connexion(port, f'essai-{role}', mdp)
        # Second administrateur, sans double authentification : sert à vérifier la règle « demandée
        # aux opérateurs » une fois posée (connecté avant le verrou des mots de passe faux).
        mdp2 = secrets.token_urlsafe(18)
        secrets_vus.append(mdp2)
        s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-admin2', 'password': mdp2, 'role': 'admin'})
        verifier('second administrateur créé', s in (200, 201), f'{s} {message(v)}')
        admin2 = connexion(port, 'essai-admin2', mdp2)

        print('Droits')
        s, _ = appel(port, 'GET', P)
        verifier('sans compte : 401', s == 401, f'{s}')
        s, _ = appel(port, 'GET', P, jetons['owner'])
        verifier('propriétaire de base : 403', s == 403, f'{s}')
        s, _ = appel(port, 'GET', P, jetons['viewer'])
        verifier('lecteur : 200', s == 200, f'{s}')
        for role in ('viewer', 'operator'):
            s, v = appel(port, 'PUT', P, jetons[role], {'silent_source_s': 30})
            verifier(f'PUT par un {role} : 403', s == 403, f'{s} {message(v)}')
        s, _ = appel(port, 'PUT', P, None, {'silent_source_s': 30})
        verifier('PUT sans compte : 401', s == 401, f'{s}')
        s, _ = appel(port, 'DELETE', P, admin)
        verifier('DELETE : 405', s == 405, f'{s}')
        s, v = appel(port, 'POST', '/api/v1/caster/hot-reload', jetons['viewer'])
        verifier('recharger sans couper, lecteur : 403', s == 403, f'{s}')
        s, v = appel(port, 'POST', '/api/v1/caster/hot-reload', jetons['operator'])
        verifier('recharger sans couper, opérateur, caster absent : 502 caster_unavailable',
                 s == 502 and v and v.get('code') == 'caster_unavailable', f'{s} {message(v)}')

        print('Vue')
        s, v = appel(port, 'GET', P, admin)
        verifier('vue rendue, modifiable', s == 200 and v['editable'] is True, f'{s} {message(v)}')
        regs = {r['key']: r for r in v['settings']}
        verifier('réglages dans l\'ordre des onglets',
                 [r['key'] for r in v['settings']] == ['auth_hash', 'ports', 'certificate', 'ntrip_versions',
                                                       'wrong_passwords', 'mfa', 'silent_source_s', 'silent_source_action',
                                                       'log_detail', 'gps_l2_correction'],
                 message(v['settings']))
        a = regs['auth_hash']
        verifier('CASTER_AUTH_HASH off, fixé par la variable', a['current'] == 'off' and a['source'] == 'env'
                 and a['editable'] is False and a['variable'] == 'CASTER_AUTH_HASH' and a['reason'] == 'env_variable',
                 message(a))
        r = regs['ports']
        verifier('ports lus dans le bloc balisé : 2101 (fichier du dépôt)', r['current'] == '2101' and r['editable']
                 and r['source'] == 'caster_yaml' and r['applies'] == 'caster_restart' and r['written_at'] is None,
                 message(r))
        verifier('443 et « both » éteints sans fichiers du certificat',
                 [(c['value'], c['available'], c['reason']) for c in r['choices']] ==
                 [('2101', True, None), ('443', False, 'tls_files_missing'), ('both', False, 'tls_files_missing')],
                 message(r['choices']))
        r = regs['certificate']
        verifier('certificat : automatique éteint (production), fichier absent',
                 r['choices'][0] == {'value': 'auto', 'available': False, 'reason': 'production_certificate_off'}
                 and r['file']['present'] is False and r['file']['error'] == 'tls_files_missing', message(r))
        r = regs['ntrip_versions']
        verifier('versions NTRIP : 1.0 et 2.0, sans clé du caster', r['current'] == 'all' and r['editable'] is False
                 and r['reason'] == 'no_caster_key', message(r))
        verifier('défauts : verrou progressif, HUB_MFA optional, ALERT_SILENT_AFTER_S',
                 regs['wrong_passwords']['current'] == 'progressive' and regs['mfa']['current'] == 'optional'
                 and regs['mfa']['source'] == 'env' and regs['silent_source_s']['current'] == 60
                 and regs['silent_source_s']['action'] == 'signal', message(v['settings']))
        verifier('to_apply : mots de passe, double authentification, source muette',
                 [d['key'] for d in v['to_apply']] == ['wrong_passwords', 'mfa', 'silent_source_s'], message(v['to_apply']))
        verifier('diff : + mots de passe des sources (variable)',
                 [d['key'] for d in v['diff']] == ['auth_hash', 'wrong_passwords', 'mfa', 'silent_source_s'],
                 message(v['diff']))
        verifier('pas encore de rechargement ni de journal', v['reloaded_at'] is None and v['journal'] == [],
                 message(v))
        verifier('current / recommended (compatibles)', v['current'] == {'auth_hash': 'off', 'public_host': 'rtk.example.org'}
                 and v['recommended'] == {'auth_hash': 'sha512'}, message(v))
        ferme = int(env['CASTER_PORT'])
        verifier('ports', v['ports'] == [
            {'role': 'ntrip', 'host': '127.0.0.1', 'port': ferme, 'setting': 'CASTER_PORT', 'tls': False},
            {'role': 'admin', 'host': '127.0.0.1', 'port': ferme, 'setting': 'CASTER_ADM_PORT', 'tls': False},
            {'role': 'public', 'host': 'rtk.example.org', 'port': 443, 'setting': 'HUB_PUBLIC_CASTER_PORT',
             'tls': None}], message(v['ports']))

        print('PUT : refus')
        for corps, code, quoi in [({}, 400, 'corps vide'), ([], 400, 'pas un objet'), ({'ports': '8080'}, 400, 'valeur'),
                                  ({'silent_source_s': 45}, 400, '45 s'), ({'log_detail': '7d'}, 400, 'sept jours'),
                                  ({'log_detail': '24h'}, 409, 'journal détaillé, caster pas encore redémarré'),
                                  ({'gps_l2_correction': 'on'}, 409, 'retrait GPS L2 P(Y), caster pas encore redémarré'),
                                  ({'log_detail': 'always'}, 409, 'journal en permanence, caster pas encore redémarré'),
                                  ({'auth_hash': 'sha512'}, 400, 'variable'),
                                  ({'inconnu': 1}, 400, 'clé inconnue'),
                                  ({'certificate': 'auto'}, 403, 'certificat automatique'),
                                  ({'ntrip_versions': '2.0'}, 403, 'versions NTRIP'),
                                  ({'ports': 'both'}, 409, '443 sans fichiers du certificat')]:
            s, v = appel(port, 'PUT', P, admin, corps)
            forme = isinstance(v, dict) and set(v) >= {'error', 'code', 'retryable', 'retry_after_s', 'request_id'}
            verifier(f'{quoi} : {code}, erreur au format du hub', s == code and forme, f'{s} {message(v)}')
            if code == 403:
                verifier(f'{quoi} : feature_disabled', v.get('code') == 'feature_disabled', message(v))
        verifier('rien gardé après les refus', psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'caster:reglages'") == '0')
        verifier('caster.yaml intact', yaml.read_bytes() == yaml_orig)

        print('PUT : ports d\'écoute (bloc balisé)')
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
                        '-keyout', str(tls / 'privkey.pem'), '-out', str(tls / 'fullchain.pem'), '-days', '70',
                        '-subj', '/CN=essai'], check=True, capture_output=True, timeout=60)
        fin = subprocess.run(['openssl', 'x509', '-in', str(tls / 'fullchain.pem'), '-noout', '-enddate'],
                             check=True, capture_output=True, timeout=60).stdout.decode().strip().split('=', 1)[1]
        attendu = time.strftime('%Y-%m-%dT%H:%M:%S.000Z', time.strptime(fin, '%b %d %H:%M:%S %Y %Z'))
        s, v = appel(port, 'GET', P, admin)
        c = {r['key']: r for r in v['settings']}['certificate']['file']
        verifier('certificat fourni : date d\'expiration lue', c['present'] and c['not_after'] == attendu and c['error'] is None,
                 f'{message(c)} attendu {attendu}')
        s, v = appel(port, 'PUT', P, admin, {'ports': 'both'})
        regs = {r['key']: r for r in v['settings']} if s == 200 else {}
        verifier('PUT ports both : 200, relu « both »', s == 200 and regs['ports']['current'] == 'both'
                 and regs['ports']['written_at'] is not None, f'{s} {message(v)}')
        neuf = yaml.read_bytes()
        debut, fin_b = '# début : géré par le hub\n'.encode(), '# fin : géré par le hub\n'.encode()
        a0, b0 = yaml_orig.index(debut) + len(debut), yaml_orig.index(fin_b)
        a1, b1 = neuf.index(debut) + len(debut), neuf.index(fin_b)
        verifier('reste du fichier à l\'octet près', neuf[:a1] == yaml_orig[:a0] and neuf[b1:] == yaml_orig[b0:])
        bloc = neuf[a1:b1].decode()
        verifier('bloc : 2101, 2103, 2104 et 2102 chiffré avec les fichiers du dossier',
                 'port:   2101' in bloc and 'port:   2103' in bloc and 'port:   2104' in bloc and 'tls:    true' in bloc
                 and f'tls_full_certificate_chain: {tls}/fullchain.pem' in bloc, bloc)
        verifier('copie .precedent = fichier d\'avant', Path(str(yaml) + '.precedent').read_bytes() == yaml_orig)
        verifier('aucun fichier temporaire laissé', not [f for f in yaml.parent.iterdir() if '.tmp-' in f.name])
        s, v = appel(port, 'PUT', P, admin, {'ports': 'both'})
        verifier('même choix : rien de réécrit', s == 200 and yaml.read_bytes() == neuf)
        s, v = appel(port, 'PUT', P, admin, {'ports': '2101'})
        verifier('retour à 2101 : relu, plus d\'écouteur chiffré', s == 200
                 and {r['key']: r for r in v['settings']}['ports']['current'] == '2101'
                 and 'tls:    true' not in yaml.read_text().split('# début : géré par le hub')[1].split('# fin')[0])

        print('PUT : réglages appliqués par le hub')
        s, v = appel(port, 'PUT', P, admin, {'wrong_passwords': 'block_15min_10', 'silent_source_s': 30})
        regs = {r['key']: r for r in v['settings']} if s == 200 else {}
        verifier('mots de passe faux et source muette : 200, relus', s == 200
                 and regs['wrong_passwords']['current'] == 'block_15min_10' and regs['silent_source_s']['current'] == 30
                 and regs['silent_source_s']['source'] == 'setting', f'{s} {message(v)}')
        g = json.loads(psql(st['pg_port'], "SELECT value::text FROM settings WHERE key = 'caster:reglages'"))
        verifier('gardé en base (settings caster:reglages)', g.get('wrong_passwords') == 'block_15min_10'
                 and g.get('silent_source_s') == 30 and 'ports_written_at' in g, message(g))
        n = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'caster_setting'")
        verifier('journal de modération : 4 changements (ports ×2, mots de passe, source muette)', n == '4', n)
        verifier('onglet Journal : du plus récent au plus ancien, avec le compte',
                 [(j['key'], j['from'], j['to'], j['actor']) for j in v['journal']] ==
                 [('silent_source_s', 60, 30, 'admin'), ('wrong_passwords', 'progressive', 'block_15min_10', 'admin'),
                  ('ports', 'both', '2101', 'admin'), ('ports', '2101', 'both', 'admin')], message(v['journal']))
        # Requête de mh-poller (check_local_silence), jouée telle quelle : base muette depuis 45 s.
        psql(st['pg_port'], "INSERT INTO bases (mountpoint, origin, state, last_seen_at) VALUES "
                            "('MUETTE45', 'local', 'active', now() - interval '45 seconds')")
        req = ("SELECT (last_seen_at IS NULL OR last_seen_at < now() - make_interval(secs => coalesce("
               "(SELECT (value->>'silent_source_s')::float8 FROM settings WHERE key = 'caster:reglages' "
               "AND jsonb_typeof(value) = 'object' AND value->>'silent_source_s' IN ('30', '60')), 60::float8))) "
               "FROM bases WHERE mountpoint = 'MUETTE45'")
        source = (ICI.parent / 'src' / 'poller.c').read_text()
        verifier('requête de l\'essai = requête de mh-poller', "value->>'silent_source_s' IN ('30', '60')" in source
                 and 'make_interval(secs => coalesce(' in source)
        verifier('45 s sans source, seuil 30 s : signalée', psql(st['pg_port'], req) == 't')
        appel(port, 'PUT', P, admin, {'silent_source_s': 60})
        verifier('45 s sans source, seuil 60 s : pas encore', psql(st['pg_port'], req) == 'f')

        print('Journal détaillé du caster : éteint d\'origine, 24 h au plus ou en permanence, journalisé')
        en_service = dossier / 'caster.yaml'
        en_service.write_bytes(yaml_orig)

        def detail(corps=None):
            s, v = appel(port, 'PUT' if corps else 'GET', P, admin, corps)
            r = {r['key']: r for r in v['settings']}['log_detail'] if s == 200 else {}
            return r.get('current'), r.get('until'), [j for j in v.get('journal', []) if j['key'] == 'log_detail']
        verifier('éteint d\'origine', detail() == ('off', None, []), str(detail()))
        c, fin_d, j = detail({'log_detail': '24h'})
        reste = calendar.timegm(time.strptime(fin_d[:19], '%Y-%m-%dT%H:%M:%S')) - time.time() if fin_d else 0
        verifier('allumé pour 24 h', c == '24h' and 24 * 3600 - 60 < reste <= 24 * 3600, f'{c} {fin_d}')
        verifier('changement au journal, avec le compte', [(x['from'], x['to'], x['actor']) for x in j] == [('off', '24h', 'admin')],
                 message(j))
        verifier('demandé encore : ni prolongé ni inscrit', detail({'log_detail': '24h'}) == (c, fin_d, j))
        c, fin_d, j = detail({'log_detail': 'off'})
        verifier('éteint', c == 'off' and fin_d is None and [x['to'] for x in j] == ['off', '24h'], f'{c} {fin_d} {message(j)}')
        psql(st['pg_port'], "UPDATE settings SET value = value || '{\"log_detail_until\": \"2026-01-01T00:00:00.000Z\"}'"
                            " WHERE key = 'caster:reglages'")
        verifier('date passée : éteint', detail()[:2] == ('off', None))
        c, fin_d, j = detail({'log_detail': 'always'})
        verifier('allumé en permanence, sans date de fin, au journal avec le compte',
                 (c, fin_d) == ('always', None) and (j[0]['from'], j[0]['to'], j[0]['actor']) == ('off', 'always', 'admin'),
                 f'{c} {fin_d} {message(j)}')
        verifier('demandé encore : rien d\'inscrit', detail({'log_detail': 'always'}) == (c, fin_d, j))
        garde = "SELECT (value - 'log_detail' - 'log_detail_until')::text = value::text, value->>'log_detail', " \
                "value->>'log_detail_until' IS NULL FROM settings WHERE key = 'caster:reglages'"
        verifier('gardé en base : « always », sans date', psql(st['pg_port'], garde) == 'f|always|t', psql(st['pg_port'], garde))
        c, fin_d, j = detail({'log_detail': '24h'})
        verifier('de la permanence aux 24 h : une date de fin, au journal', c == '24h' and fin_d is not None
                 and (j[0]['from'], j[0]['to']) == ('always', '24h') and psql(st['pg_port'], garde) == 'f||f', message(j))
        c, fin_d, j = detail({'log_detail': 'always'})
        verifier('et retour', (c, fin_d) == ('always', None) and (j[0]['from'], j[0]['to']) == ('24h', 'always'), message(j))
        for inconnu in ('"7d"', 'true', '7'):
            psql(st['pg_port'], f"UPDATE settings SET value = value || '{{\"log_detail\": {inconnu}}}' WHERE key = 'caster:reglages'")
            verifier(f'valeur inconnue en base ({inconnu}) : éteint', detail()[:2] == ('off', None))
        detail({'log_detail': 'always'})
        c, fin_d, j = detail({'log_detail': 'off'})
        verifier('éteint : au journal, plus rien en base', (c, fin_d) == ('off', None) and (j[0]['from'], j[0]['to']) == ('always', 'off')
                 and psql(st['pg_port'], garde) == 't||t', f'{message(j)} {psql(st["pg_port"], garde)}')

        print('Option de retrait GPS L2 P(Y) : éteinte d\'origine, écrite dans le caster.yaml en service, journalisée')

        def l2(corps=None):
            s, v = appel(port, 'PUT' if corps else 'GET', P, admin, corps)
            r = {r['key']: r for r in v['settings']}['gps_l2_correction'] if s == 200 else {}
            return (r.get('current'), b'\ngps_l2py_correction: true\n' in en_service.read_bytes(),
                    [(j['from'], j['to'], j['actor']) for j in v.get('journal', []) if j['key'] == 'gps_l2_correction'])
        avant = en_service.read_bytes()
        verifier('éteinte d\'origine', l2() == ('off', False, []), str(l2()))
        x = l2({'gps_l2_correction': 'on'})
        verifier('allumée : écrite dans la configuration du caster, au journal', x == ('on', True, [('off', 'on', 'admin')]), str(x))
        verifier('demandée encore : rien d\'inscrit', l2({'gps_l2_correction': 'on'}) == x)
        x = l2({'gps_l2_correction': 'off'})
        verifier('éteinte : configuration d\'avant à l\'octet près', x == ('off', False, [('on', 'off', 'admin'), ('off', 'on', 'admin')])
                 and en_service.read_bytes() == avant, str(x))
        en_service.unlink()

        print('Mots de passe faux : 15 min au 10e essai')
        codes = []
        for _ in range(11):
            while True:
                s, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'essai-viewer', 'password': 'faux'})
                if s == 429 and (v or {}).get('retry_after_s', 0) < 60:
                    time.sleep((v or {}).get('retry_after_s', 1) + 0.3)  # frein de 10 essais par minute
                    continue
                break
            codes.append((s, (v or {}).get('retry_after_s')))
        verifier('10 essais refusés (401), puis verrou de 15 min', [c for c, _ in codes[:10]] == [401] * 10
                 and codes[10][0] == 429 and codes[10][1] >= 890, message(codes))

        print('Comptes sans 2e facteur : demandé aux administrateurs')
        # L'administrateur qui clique n'a pas de double authentification : refusé (il se fermerait
        # lui-même toute action sensible, y compris le retour en arrière), rien ne change.
        s, v = appel(port, 'PUT', P, admin, {'mfa': 'staff'})
        verifier('PUT mfa staff sans double authentification du compte : 403 mfa_self_required',
                 s == 403 and v.get('code') == 'mfa_self_required', f'{s} {message(v)}')
        s, v = appel(port, 'PUT', P, admin, {'mfa': 'staff', 'wrong_passwords': 'never'})
        verifier('refus entier : aucun réglage du même PUT gardé', s == 403, f'{s} {message(v)}')
        s, v = appel(port, 'GET', P, admin)
        regs = {r['key']: r for r in v['settings']}
        verifier('après le refus : double authentification et mots de passe faux inchangés',
                 regs['mfa']['current'] == 'optional' and regs['wrong_passwords']['current'] == 'block_15min_10',
                 message(v['settings']))
        # L'administrateur active sa double authentification (Mon compte), puis demande la règle.
        s, v = appel(port, 'POST', '/api/v1/auth/totp/setup', admin, {'password': st['admin_password']})
        cle = v.get('secret', '') if isinstance(v, dict) else ''
        verifier('double authentification : secret donné', s == 200 and len(cle) >= 16, f'{s}')
        s, v = appel(port, 'POST', '/api/v1/auth/totp/enable', admin, {'code': totp(cle)})
        verifier('double authentification activée', s == 200, f'{s} {message(v)}')
        s, v = appel(port, 'PUT', P, admin, {'mfa': 'staff'})
        verifier('PUT mfa staff par un compte qui l\'a activée : 200',
                 s == 200 and {r['key']: r for r in v['settings']}['mfa']['current'] == 'staff', f'{s} {message(v)}')
        s, v = appel(port, 'GET', '/api/v1/auth/totp', admin)
        verifier('règle vue par un administrateur : required', s == 200 and v['policy'] == 'required', message(v))
        s, v = appel(port, 'GET', '/api/v1/auth/totp', jetons['viewer'])
        verifier('règle vue par un lecteur : optional', s == 200 and v['policy'] == 'optional', message(v))
        s, v = appel(port, 'PUT', P, admin2, {'silent_source_s': 30})
        verifier('action sensible sans double authentification : 403 mfa_enrolment_required',
                 s == 403 and v.get('code') == 'mfa_enrolment_required', f'{s} {message(v)}')
        # Travail courant : jamais bloqué, même pour un administrateur sans double authentification.
        for qui, jeton in (('administrateur', admin2), ('opérateur', jetons['operator'])):
            s, v = appel(port, 'POST', '/api/v1/bases/ESSAI_INCONNUE/station-tokens', jeton, {'scopes': ['telemetry']})
            verifier(f'travail courant ({qui}) : pas de double authentification demandée',
                     s != 500 and v.get('code') != 'mfa_enrolment_required', f'{s} {message(v)}')
        s, v = appel(port, 'GET', '/api/v1/auth/totp', jetons['operator'])
        verifier('règle vue par un opérateur : optional', s == 200 and v['policy'] == 'optional', message(v))
        s, v = appel(port, 'POST', '/api/v1/users', admin2,
                     {'username': 'essai-critique', 'role': 'viewer', 'password': secrets.token_urlsafe(18)})
        verifier('action critique (créer un compte) : 403 mfa_enrolment_required',
                 s == 403 and v.get('code') == 'mfa_enrolment_required', f'{s} {message(v)}')
        choix = {'mfa': 'optional', 'current_password': mdp2}
        s, _ = appel(port, 'PUT', P, admin2, dict(choix, current_password=secrets.token_urlsafe(18)))
        verifier('retour à la règle facultative : mot de passe incorrect refusé', s == 400)
        s, _ = appel(port, 'PUT', P, admin2, dict(choix, silent_source_s=75))
        verifier('changement joint refusé', s == 403)
        s, v = appel(port, 'PUT', P, admin2, choix)
        verifier('retour seul avec mot de passe et journal', s == 200 and
                 {r['key']: r for r in v['settings']}['mfa']['current'] == 'optional' and
                 v['journal'][0]['actor'] == 'essai-admin2' and v['journal'][0]['from'] == 'staff' and
                 v['journal'][0]['to'] == 'optional' and mdp2 not in str(v))
        psql(st['pg_port'], "UPDATE settings SET value = value - 'mfa' WHERE key = 'caster:reglages'")
        s, v = appel(port, 'PUT', P, admin, {'silent_source_s': 30})
        verifier('réglage retiré : HUB_MFA reprend (optional)', s == 200, f'{s} {message(v)}')

        n0 = psql(st['pg_port'], 'SELECT count(*) FROM settings')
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
        verifier('heure de la sourcetable : rien écrit en base (settings)', n == n0, f'{n0} -> {n}')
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
