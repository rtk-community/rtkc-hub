#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de l'éditeur des textes légaux du hub C (src/routes_legal.c, src/legal.c), sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), puis vérifie :

  - droits : 401 sans compte, lecture par le personnel (opérateur), 403 en écriture pour
    l'opérateur, 403 en lecture pour un propriétaire de bases ;
  - cases : refus d'une case inconnue, d'une case du hub, d'un choix hors liste, d'une valeur
    avec « < » ou sur deux lignes ; rien d'écrit après un refus ; valeurs automatiques (durée de
    conservation, nom du hub) ;
  - brouillon : refus du HTML, des liens hors https/http/mailto, d'une image ; enregistrement,
    retour au modèle par null ;
  - publication : 409 tant qu'une case manque (rien publié, page publique en 404), puis 200 ;
    la page publique (sans compte) rend le texte rempli ; un brouillon changé après publication
    ne touche pas la version publiée ;
  - moderation_log : une ligne par changement, avec le numéro du compte ;
  - journal sans nom de compte ni mot de passe, sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_legal.py [--c build/mh-backoffice-san]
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


CASES = {
    'organisation': 'Association Essai',
    'forme_juridique': 'association',
    'siege': '1 rue de l’Essai, 44000 Nantes',
    'identification': 'W000000000',
    'responsable': 'La présidence',
    'contact': 'contact@exemple.invalid',
    'hebergeur': 'Hébergeur Essai, Paris',
    'dpo': 'non désigné',
    'juridiction': 'tribunal judiciaire de Nantes',
    'licence': 'ODbL 1.0',
}


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    hub = banc.Hub('c-legal', Path(args.c).resolve(), env, port, racine)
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
        admin_id = psql(st['pg_port'], "SELECT id FROM users WHERE username = 'admin'")
        # Nom du hub des textes : le réglage de l'administrateur (Système › Serveur), plus HUB_TOTP_ISSUER.
        s, v = appel(port, 'PUT', '/api/v1/branding/name', admin, {'name': 'Hub essai'})
        verifier('nom du hub réglé par l\'API', s == 200, f'{s} {message(v)}')

        print('Droits')
        for methode, chemin, corps in (('GET', '/api/v1/legal', None),
                                       ('GET', '/api/v1/legal/mentions', None),
                                       ('PUT', '/api/v1/legal/fields', {'organisation': 'x'}),
                                       ('PUT', '/api/v1/legal/mentions', {'draft_md': 'x'}),
                                       ('POST', '/api/v1/legal/mentions/publish', None)):
            s, _ = appel(port, methode, chemin, None, corps)
            verifier(f'{methode} {chemin} sans compte : 401', s == 401, f'{s}')
            s, _ = appel(port, methode, chemin, jetons['owner'], corps)
            verifier(f'{methode} {chemin} propriétaire : 403', s == 403, f'{s}')
            s, v = appel(port, methode, chemin, jetons['operator'], corps)
            attendu = 200 if methode == 'GET' else 403
            verifier(f'{methode} {chemin} opérateur : {attendu}', s == attendu, f'{s} {message(v)}')
        s, _ = appel(port, 'GET', '/api/v1/legal/inconnu', admin)
        verifier('document inconnu : 404', s == 404, f'{s}')
        s, _ = appel(port, 'GET', '/api/v1/legal/mentions?lang=de', admin)
        verifier('langue inconnue : 400', s == 400, f'{s}')

        print('Liste et cases')
        s, v = appel(port, 'GET', '/api/v1/legal', admin)
        verifier('liste : 200', s == 200, f'{s} {message(v)}')
        genres = [d['kind'] for d in v['documents']]
        verifier('cinq documents', genres == ['mentions', 'conditions', 'confidentialite', 'licence', 'cookies'],
                 message(genres))
        auto = {c['key']: c['value'] for c in v['fields'] if c['type'] == 'auto'}
        verifier('durée de conservation remplie par le hub', auto.get('conservation_jours', '').isdigit(), message(auto))
        verifier('nom du hub rempli par le hub', auto.get('nom_du_hub') == 'Hub essai', message(auto))
        verifier('tout à remplir au départ', all(d['fr']['state'] == 'a_remplir' for d in v['documents']
                                                 if d['kind'] != 'cookies'), message(v['documents']))
        verifier('cookies prêt (aucune case saisie)', v['documents'][4]['fr']['state'] == 'pret',
                 message(v['documents'][4]))
        for corps, motif in (({'inconnue': 'x'}, 'case inconnue'),
                             ({'nom_du_hub': 'x'}, 'case du hub'),
                             ({'forme_juridique': 'societe-ecran'}, 'choix hors liste'),
                             ({'organisation': '<b>x</b>'}, 'balise'),
                             ({'organisation': 'deux\nlignes'}, 'deux lignes'),
                             ({'organisation': 'x' * 400}, 'trop longue'),
                             ({'organisation': 3}, 'nombre'),
                             ({'organisation': 'ok', 'siege': '{{contact}}'}, 'case dans une case'),
                             ([], 'tableau'), ({}, 'vide')):
            s, v = appel(port, 'PUT', '/api/v1/legal/fields', admin, corps)
            verifier(f'case refusée ({motif}) : 400', s == 400, f'{s} {message(v)}')
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'legal:fields'")
        verifier('rien écrit après les refus', n == '0', n)
        partiel = {k: CASES[k] for k in ('organisation', 'forme_juridique', 'siege')}
        s, v = appel(port, 'PUT', '/api/v1/legal/fields', admin, partiel)
        verifier('cases partielles : 200', s == 200, f'{s} {message(v)}')
        valeurs = {c['key']: c['value'] for c in v['fields']}
        verifier('valeurs rendues', all(valeurs.get(k) == w for k, w in partiel.items()), message(valeurs))

        print('Brouillon')
        for texte, motif in (('<script>alert(1)</script>', 'HTML'),
                             ('[clic](javascript:alert(1))', 'lien javascript'),
                             ('![x](https://exemple.invalid/x.png)', 'image'),
                             ('a\x01b', 'caractère de contrôle'),
                             ('x' * 70000, 'trop long')):
            s, v = appel(port, 'PUT', '/api/v1/legal/mentions', admin, {'draft_md': texte})
            verifier(f'brouillon refusé ({motif}) : 400', s == 400, f'{s} {message(v)}'[:200])
        for corps in ({'draft_md': 3}, {'draft_md': 'x', 'autre': 1}, {}):
            s, v = appel(port, 'PUT', '/api/v1/legal/mentions', admin, corps)
            verifier(f'corps refusé {message(corps)} : 400', s == 400, f'{s}')
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key LIKE 'legal:text:%'")
        verifier('rien écrit après les refus de brouillon', n == '0', n)
        brouillon = ('# Mentions\n\n{{organisation}} ({{forme_juridique}}), {{siege}}. Contact : {{contact}}.'
                     '\n\n[Site](https://exemple.invalid/) {{inconnue}}')
        s, v = appel(port, 'PUT', '/api/v1/legal/mentions', admin, {'draft_md': brouillon})
        verifier('brouillon enregistré : 200', s == 200 and v.get('draft_md') == brouillon, f'{s} {message(v)}')
        verifier('case manquante signalée', v.get('missing') == ['contact'], message(v.get('missing')))
        verifier('case inconnue signalée', v.get('unknown') == ['inconnue'], message(v.get('unknown')))
        verifier('choix rendu en clair', 'association loi 1901' in v.get('filled_md', ''), v.get('filled_md', ''))
        verifier('non publiable', v.get('publishable') is False and v.get('state') == 'a_remplir', message(v))
        verifier('aperçu HTML avec le lien', 'href="https://exemple.invalid/"' in v.get('html', ''), v.get('html', ''))
        s, v = appel(port, 'POST', '/api/v1/legal/mentions/publish', admin)
        verifier('publication avec des cases manquantes : 409', s == 409, f'{s} {message(v)}')
        s, v = appel(port, 'GET', '/api/v1/legal/mentions/public')
        verifier('rien publié : page publique 404', s == 404, f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/legal/mentions', admin, {'draft_md': None})
        verifier('retour au modèle : 200', s == 200 and v.get('draft_md') is None
                 and v.get('text_md') == v.get('template_md'), f'{s} {message(v)}'[:300])

        print('Publication')
        s, v = appel(port, 'PUT', '/api/v1/legal/fields', admin, CASES)
        verifier('toutes les cases : 200', s == 200, f'{s} {message(v)}')
        etats = {d['kind']: d['fr']['state'] for d in v['documents']}
        verifier('tous prêts', all(e == 'pret' for e in etats.values()), message(etats))
        s, v = appel(port, 'POST', '/api/v1/legal/mentions/publish', admin)
        verifier('publication : 200', s == 200 and v.get('state') == 'publie'
                 and isinstance(v.get('published_at'), str), f'{s} {message(v)}'[:300])
        s, v = appel(port, 'POST', '/api/v1/legal/mentions/publish?lang=en', admin)
        verifier('publication anglaise : 200', s == 200 and v.get('lang') == 'en', f'{s}')
        s, pub = appel(port, 'GET', '/api/v1/legal/mentions/public')
        verifier('page publique sans compte : 200', s == 200 and 'Association Essai' in pub.get('html', '')
                 and 'Hub essai' in pub.get('html', '') and '{{' not in pub.get('html', ''), f'{s} {message(pub)}')
        s, v = appel(port, 'GET', '/api/v1/legal/mentions/public?lang=en')
        verifier('page publique anglaise', s == 200 and 'Legal notice' in v.get('html', ''), f'{s}')
        s, v = appel(port, 'GET', '/api/v1/legal/conditions/public')
        verifier('document non publié : 404', s == 404, f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/legal/mentions', admin, {'draft_md': '# Nouveau\n\n{{organisation}}'})
        verifier('brouillon changé : plus « publié »', s == 200 and v.get('state') == 'pret', f'{s} {message(v)}'[:300])
        s, v = appel(port, 'GET', '/api/v1/legal/mentions/public')
        verifier('version publiée inchangée', s == 200 and v.get('html') == pub.get('html'), f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/legal/fields', admin, {'contact': None})
        verifier('case vidée : 200', s == 200, f'{s}')
        etats = {d['kind']: d['fr']['state'] for d in v['documents']}
        verifier('documents qui la citent à remplir', etats.get('conditions') == 'a_remplir', message(etats))

        print('moderation_log')
        lignes = psql(st['pg_port'], "SELECT action || ' ' || target || ' ' || coalesce(actor::text, '-')"
                                     " FROM moderation_log WHERE action LIKE 'legal_%' ORDER BY id")
        lignes = lignes.splitlines()
        verifier('une ligne par changement', lignes == [
            f'legal_fields fields {admin_id}', f'legal_draft mentions:fr {admin_id}',
            f'legal_draft mentions:fr {admin_id}', f'legal_fields fields {admin_id}',
            f'legal_published mentions:fr {admin_id}', f'legal_published mentions:en {admin_id}',
            f'legal_draft mentions:fr {admin_id}', f'legal_fields fields {admin_id}'], message(lignes))

        print('Le modèle « Cookies » décrit le vrai cookie de la connexion')
        req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/auth/login', method='POST',
                                     headers={'Content-Type': 'application/json'},
                                     data=json.dumps({'username': 'admin', 'password': st['admin_password']}).encode())
        with urllib.request.urlopen(req, timeout=30) as r:
            poses = r.headers.get_all('Set-Cookie') or []
        verifier('la connexion pose un cookie', len(poses) == 1, message(poses))
        for langue, duree in (('fr', 'un an au plus'), ('en', 'one year at most')):
            s, v = appel(port, 'GET', f'/api/v1/legal/cookies?lang={langue}', admin)
            texte = v.get('filled_md', '') if s == 200 else ''
            for pose in poses:
                nom = pose.split('=', 1)[0].strip()
                attributs = [a.strip().lower() for a in pose.split(';')[1:]]
                verifier(f'{langue} : le cookie « {nom} » est nommé', f'`{nom}`' in texte, texte[:200])
                verifier(f'{langue} : sa durée (Max-Age=31536000) est dite', 'max-age=31536000' in attributs
                         and duree in texte, message(attributs))
                verifier(f'{langue} : HttpOnly et SameSite=Strict dits', 'httponly' in attributs
                         and 'samesite=strict' in attributs and 'HttpOnly' in texte and 'SameSite=Strict' in texte)

        print('Aperçu du brouillon contrôlé comme la publication')
        s, v = appel(port, 'PUT', '/api/v1/legal/fields', admin, {'contact': 'https://exemple.invalid/contact'})
        verifier('case contact en adresse web : 200', s == 200, f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/legal/conditions', admin, {'draft_md': '# C\n\n[écrire]({{contact}})'})
        verifier('brouillon avec un lien vers une case : 200, aperçu rendu', s == 200 and v.get('html')
                 and v.get('html_refused') is None, f'{s} {message(v)}'[:300])
        s, v = appel(port, 'PUT', '/api/v1/legal/fields', admin, {'contact': 'javascript:alert(1)'})
        verifier('case changée après coup', s == 200, f'{s} {message(v)}'[:200])
        s, v = appel(port, 'PUT', '/api/v1/legal/conditions', admin, {'draft_md': '# C\n\n[écrire]({{contact}})'})
        verifier('le même brouillon, enregistré de nouveau : 400', s == 400, f'{s} {message(v)}'[:200])
        for methode, chemin, corps in (('GET', '/api/v1/legal/conditions', None),):
            s, v = appel(port, methode, chemin, admin, corps)
            verifier(f'{methode} : aperçu refusé, raison donnée, non publiable',
                     s == 200 and v.get('html') is None and isinstance(v.get('html_refused'), str)
                     and v.get('publishable') is False and 'javascript' not in message(v.get('html')),
                     f'{s} {message(v)}'[:300])
        s, v = appel(port, 'POST', '/api/v1/legal/conditions/publish', admin)
        verifier('publication refusée', s in (400, 409), f'{s} {message(v)}'[:200])
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    journal = (racine / 'c-legal.log').read_text(errors='replace')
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
        sys.exit('essai_legal : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-legal-hub.'))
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
    print(f'essai_legal : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
