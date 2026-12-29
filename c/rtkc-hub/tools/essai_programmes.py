#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""« Programmes utilisés » (updates.programs de GET /api/v1/host), de bout en bout.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, et lui
envoie des relevés de la machine : bon, abîmé, ancien, sans la clé. Vérifie ce que lit chaque rôle.

  tools/base_jetable.sh python3 -I tools/essai_programmes.py [--c build/mh-backoffice-san]
"""
import json
import secrets
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
import banc  # noqa: E402
import essai_versions_hub as outils  # noqa: E402
from essai_versions_hub import appel, heure, releve, verifier  # noqa: E402

BON = {'id': 'postgresql', 'state': 'on', 'version': '19.0', 'source': 'running', 'by': 'hub'}


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['HOST_AGENT_TOKEN'] = outils.JETON
    hub = banc.Hub('c-programmes', Path(args.c).resolve(), env, port, racine)
    try:
        hub.attendre(120)
        admin = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})[1]['token']
        jetons = {}
        for role in ('operator', 'viewer', 'owner'):
            mdp = secrets.token_urlsafe(18)
            appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-' + role, 'password': mdp, 'role': role})
            jetons[role] = (appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'essai-' + role, 'password': mdp})[1] or {}).get('token')
        verifier('comptes créés', all(jetons.values()))

        def lire(jeton=admin, quoi=''):
            return appel(port, 'GET', '/api/v1/host' + quoi, jeton)[1]['state']['updates']

        def envoyer(programmes, at=None):
            releve(port, {'at': at or heure(), 'apt_count': 0, 'reboot_required': False, 'programs': programmes})

        verifier('avant tout relevé : pas de programmes', 'programs' not in (lire() or {}))
        envoyer({'debian_auto': True, 'items': [BON]})
        for role, jeton in (('administrateur', admin), ('exploitant', jetons['operator']), ('lecteur', jetons['viewer'])):
            p = lire(jeton).get('programs') or {}
            verifier(f'{role} : programme lu', (p.get('items') or [None])[0] == BON and len(p['items']) == 8 and p['debian_auto'] is True
                     and p['stale'] is False, json.dumps(p))
        verifier('même réponse avec « detail=c »', lire(quoi='?detail=c') == lire())
        for etat in ('paused', 'restarting'):
            mesure = dict(BON, state=etat, by='image', source='container')
            envoyer({'debian_auto': True, 'items': [mesure]})
            verifier(f'{etat} : état, version du conteneur et origine conservés', lire()['programs']['items'][0] == mesure)
        for nom, jeton, attendu in (('propriétaire d’une base', jetons['owner'], 403), ('sans compte', None, 401)):
            s = appel(port, 'GET', '/api/v1/host', jeton)[0]
            verifier(f'{nom} : refusé', s == attendu, str(s))
        envoyer({'debian_auto': 'oui', 'secret': 'x', 'items': [dict(BON, version='<img src=x>', state='on fire', by=3, env='x')]})
        p = lire()['programs']
        verifier('valeurs abîmées : inconnues, jamais transmises', p['items'][0] == dict.fromkeys(BON, None) | {'id': 'postgresql'}
                 and p['debian_auto'] is None and set(p) == {'debian_auto', 'stale', 'items'}, json.dumps(p))
        envoyer({'debian_auto': True, 'items': [BON]}, heure(-7200))
        verifier('relevé de deux heures : dit ancien', lire()['programs']['stale'] is True)
        for abime in ([1], 'x', None, {'items': 4}):
            envoyer(abime)
            verifier(f'forme inattendue {json.dumps(abime)} : clé retirée, reste gardé', 'programs' not in lire() and lire()['apt_count'] == 0)
    finally:
        code = hub.arreter()
    verifier('arrêt propre', code == 0, f'code {code}')
    journal = (racine / 'c-programmes.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', not any(m in journal for m in ('AddressSanitizer', 'runtime error', 'LeakSanitizer')))


if __name__ == '__main__':
    outils.essais = essais  # base, comptes et bilan : ceux d'essai_versions_hub.py
    outils.main()
