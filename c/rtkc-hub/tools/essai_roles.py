#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de la page Comptes et droits du hub C (src/routes_roles.c, src/roles.c), sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), avec un faux serveur
de courriel local (banc.FauxSmtp), puis vérifie :

  - GET /roles : servi à tout compte (401 sans compte), le rôle du demandeur rendu ;
  - le tableau dit vrai : pour chaque droit, un compte de chaque rôle appelle la route qui le
    fonde ; « non » doit donner 403, « oui » ou « ses bases » ne doit pas le donner ; « ses bases »
    est vérifié sur une base du propriétaire et sur une base d'un autre ;
  - POST /users/{id}/remind : administrateur seulement, courriel reçu par le seul compte visé, sans
    lien ni nom de compte, noté dans moderation_log, un seul rappel par 24 h, refus pour un compte
    sans adresse, avec la double vérification, désactivé ou inconnu ; sans SMTP_URL, 409 et rien
    d'envoyé ni de noté ;
  - journal sans nom de compte ni adresse de courriel, sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_roles.py [--c build/mh-backoffice-san]
"""
import argparse
import concurrent.futures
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


# Une route par droit : (méthode, chemin, corps). {autre} : base d'un autre compte ; {sienne} : base
# du propriétaire. Un appel permis peut échouer pour une autre raison (404, 400, caster absent) :
# seul le 403 (ou le 401) dit « refusé ».
ROUTES = {
    'voir_reseau': ('GET', '/api/v1/bases', None),
    'voir_caster': ('GET', '/api/v1/sessions', None),
    'valider_appairage': ('GET', '/api/v1/pairing', None),
    'regler_base': ('PATCH', '/api/v1/bases/{autre}', {'identifier': 'essai'}),
    'lancer_maj': ('POST', '/api/v1/updates/rollouts', {'release_id': 999999, 'select': {'all': True}, 'batches': []}),
    'recharger_caster': ('POST', '/api/v1/caster/reload', None),
    'decider_ia': ('POST', '/api/v1/agent/proposals/999999/approve', {}),
    'gerer_comptes': ('GET', '/api/v1/users', None),
    'regler_serveur': ('PUT', '/api/v1/conservation', {'days': 182}),
}


def essais(args, st, racine, smtp):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['SMTP_URL'] = f'smtp://127.0.0.1:{smtp.port}'
    env['SMTP_FROM'] = 'Hub essai <hub@exemple.invalid>'
    env['HUB_TOTP_ISSUER'] = 'Hub essai'
    hub = banc.Hub('c-roles', Path(args.c).resolve(), env, port, racine)
    secrets_vus = [st['admin_password']]
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons, ids = {'admin': admin}, {}
        for role, nom in (('operator', 'essai-operateur'), ('owner', 'essai-proprio'), ('viewer', 'essai-lecteur'),
                          ('owner', 'essai-sans-courriel'), ('operator', 'essai-desactive')):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            corps = {'username': nom, 'password': mdp, 'role': role}
            if nom != 'essai-sans-courriel':
                corps['email'] = f'{nom}@exemple.invalid'
            s, v = appel(port, 'POST', '/api/v1/users', admin, corps)
            verifier(f'compte {nom} créé', s in (200, 201), f'{s} {message(v)}')
            ids[nom] = v['id']
            if nom in ('essai-operateur', 'essai-proprio', 'essai-lecteur'):
                jetons[role] = connexion(port, nom, mdp)
        s, v = appel(port, 'PATCH', f"/api/v1/users/{ids['essai-desactive']}", admin, {'disabled': True})
        verifier('compte désactivé', s == 200, f'{s} {message(v)}')
        for mp, proprio in (('ESSAI_A', ids['essai-proprio']), ('ESSAI_B', None)):
            corps = {'mountpoint': mp, 'lat': 47.0, 'lon': -1.5}
            if proprio:
                corps['owner_id'] = proprio
            s, v = appel(port, 'POST', '/api/v1/bases', admin, corps)
            verifier(f'base {mp} créée', s in (200, 201), f'{s} {message(v)}')

        print('GET /roles')
        s, v = appel(port, 'GET', '/api/v1/roles')
        verifier('sans compte : 401', s == 401, f'{s}')
        tableaux = {}
        for role, jeton in jetons.items():
            s, v = appel(port, 'GET', '/api/v1/roles', jeton)
            verifier(f'{role} : 200 et son rôle rendu', s == 200 and v.get('your_role') == role, f'{s} {message(v)}')
            tableaux[role] = v
        sans_role = {k: v for k, v in tableaux['admin'].items() if k != 'your_role'}
        verifier('même tableau pour tous', all({k: w for k, w in t.items() if k != 'your_role'} == sans_role
                                               for t in tableaux.values()))
        droits = tableaux['admin']['rights']
        verifier('chaque droit a sa route d\'essai', sorted(d['key'] for d in droits) == sorted(ROUTES),
                 message([d['key'] for d in droits]))

        print('Le tableau suit les vraies routes')
        for d in droits:
            methode, chemin, corps = ROUTES[d['key']]
            for role, jeton in jetons.items():
                attendu = d[role]
                s, v = appel(port, methode, chemin.format(autre='ESSAI_B', sienne='ESSAI_A'), jeton, corps)
                refuse = s in (401, 403)
                if attendu == 'own' and d['key'] == 'regler_base':
                    s2, v2 = appel(port, methode, chemin.format(autre='ESSAI_A'), jeton, corps)
                    ok = refuse and s2 == 200
                    verifier(f"{d['key']} / {role} : ses bases seulement", ok, f'autre {s}, sienne {s2} {message(v2)}')
                elif attendu == 'own' and d['key'] == 'voir_reseau':
                    mps = sorted(b.get('mountpoint') for b in (v if isinstance(v, list) else v.get('items', [])))\
                        if s == 200 and v is not None else None
                    verifier(f"{d['key']} / {role} : ses bases seulement", mps == ['ESSAI_A'], f'{s} {mps}')
                else:
                    verifier(f"{d['key']} / {role} : {'permis' if attendu != 'none' else 'refusé'}",
                             refuse == (attendu == 'none'), f'{s} {message(v)}')

        print('POST /users/{id}/remind')
        R = '/api/v1/users/{}/remind'
        cible = ids['essai-proprio']
        s, v = appel(port, 'POST', R.format(cible))
        verifier('sans compte : 401', s == 401, f'{s}')
        s, v = appel(port, 'POST', R.format(cible), jetons['operator'])
        verifier('opérateur : 403', s == 403, f'{s}')
        verifier('rien d\'envoyé', not smtp.messages)
        s, v = appel(port, 'POST', R.format(999999), admin)
        verifier('compte inconnu : 404', s == 404, f'{s}')
        s, v = appel(port, 'POST', R.format(ids['essai-desactive']), admin)
        verifier('compte désactivé : 404', s == 404, f'{s}')
        s, v = appel(port, 'POST', R.format('abc'), admin)
        verifier('identifiant illisible : 400', s == 400, f'{s}')
        s, v = appel(port, 'POST', R.format(ids['essai-sans-courriel']), admin)
        verifier('sans adresse : 409', s == 409 and 'adresse' in message(v), f'{s} {message(v)}')
        s, v = appel(port, 'POST', R.format(cible), admin)
        verifier('administrateur : 200, envoyé', s == 200 and v.get('sent') is True and isinstance(v.get('at'), str),
                 f'{s} {message(v)}')
        time.sleep(0.5)
        verifier('un courriel reçu', len(smtp.messages) == 1, f'{len(smtp.messages)}')
        if smtp.messages:
            m = smtp.messages[0]
            texte = m['data'].decode('utf-8', 'replace')
            verifier('envoyé au seul compte visé', m['a'] == ['<essai-proprio@exemple.invalid>']
                     or m['a'] == ['essai-proprio@exemple.invalid'], message(m['a']))
            verifier('objet du rappel', 'Subject:' in texte, texte[:200])
            verifier('aucun lien dans le courriel', 'http' not in texte.lower())
            verifier('pas le nom du compte dans le courriel', 'essai-proprio' not in texte.split('\r\n\r\n', 1)[-1])
        n = psql(st['pg_port'], f"SELECT count(*) FROM moderation_log WHERE action = 'mfa_reminder' AND target = '{cible}'")
        verifier('noté dans moderation_log', n == '1', n)
        s, v = appel(port, 'POST', R.format(cible), admin)
        verifier('second rappel dans les 24 h : 409', s == 409 and '24 h' in message(v), f'{s} {message(v)}')
        verifier('pas de second courriel', len(smtp.messages) == 1)
        # Rappel vieux de plus de 24 h : de nouveau permis.
        psql(st['pg_port'], f"UPDATE moderation_log SET at = now() - interval '24 hours 1 second'"
                            f" WHERE action = 'mfa_reminder' AND target = '{cible}'")
        s, v = appel(port, 'POST', R.format(cible), admin)
        verifier('après 24 h : de nouveau permis', s == 200, f'{s} {message(v)}')
        # Demandes simultanées (plusieurs fils du hub) : un seul courriel, une seule ligne.
        cible2 = ids['essai-operateur']
        avant = len(smtp.messages)
        # Serveur de courriel lent (1 s avant d'accueillir) : la fenêtre entre la vérification des
        # 24 h et l'envoi est large ; sans verrou, plusieurs courriels partiraient.
        session = smtp._session
        smtp._session = lambda c: (time.sleep(1), session(c))
        try:
            with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
                codes = sorted(ex.map(lambda _: appel(port, 'POST', R.format(cible2), admin)[0], range(8)))
        finally:
            smtp._session = session
        verifier('8 demandes simultanées : une seule acceptée', codes == [200] + [409] * 7, message(codes))
        time.sleep(0.5)
        verifier('un seul courriel pour 8 demandes', len(smtp.messages) == avant + 1, f'{len(smtp.messages) - avant}')
        n = psql(st['pg_port'], f"SELECT count(*) FROM moderation_log WHERE action = 'mfa_reminder' AND target = '{cible2}'")
        verifier('une seule ligne pour 8 demandes', n == '1', n)
        psql(st['pg_port'], f"UPDATE moderation_log SET at = now() - interval '25 hours'"
                            f" WHERE action = 'mfa_reminder' AND target = '{cible2}'")
        psql(st['pg_port'], f"UPDATE users SET totp_secret = 'essai' WHERE id = {ids['essai-lecteur']}")
        s, v = appel(port, 'POST', R.format(ids['essai-lecteur']), admin)
        verifier('double vérification déjà active : 409', s == 409 and 'déjà' in message(v), f'{s} {message(v)}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    print('Sans serveur de courriel (SMTP_URL absent)')
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    hub = banc.Hub('c-roles-sans-smtp', Path(args.c).resolve(), env, port, racine)
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        avant = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'mfa_reminder'")
        s, v = appel(port, 'POST', R.format(ids['essai-operateur']), admin)
        verifier('409, rien d\'envoyé', s == 409 and 'SMTP_URL' in message(v), f'{s} {message(v)}')
        apres = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'mfa_reminder'")
        verifier('rien de noté', avant == apres, f'{avant} {apres}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre (sans courriel)', rc == 0, f'code {rc}')

    for nom in ('c-roles.log', 'c-roles-sans-smtp.log'):
        journal = (racine / nom).read_text(errors='replace')
        verifier(f'{nom} sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
                 and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
        verifier(f'{nom} sans nom de compte ni adresse', 'essai-proprio' not in journal
                 and 'exemple.invalid>' not in journal.replace('Hub essai <hub@exemple.invalid>', '')
                 and '@exemple.invalid' not in journal.replace('hub@exemple.invalid', ''))
        verifier(f'{nom} sans mot de passe', not any(m in journal for m in secrets_vus))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_roles : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-roles-hub.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    smtp = banc.FauxSmtp()
    code = 1
    try:
        essais(args, st, racine, smtp)
        code = 1 if echecs else 0
    finally:
        smtp.fini = True
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_roles : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
