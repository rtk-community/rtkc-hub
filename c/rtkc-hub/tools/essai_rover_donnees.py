#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Données des pages Rovers de Vigie (src/routes_rover_donnees.c, propre au hub C), de bout en bout.

Données ajoutées au hub C seulement.

  1. propriétaire d'un appareil : un administrateur enregistre un appareil au nom d'un autre compte
     (« owner ») ; un opérateur ne le peut pas (403) ; compte inconnu 422 ; une application ne le peut
     pas (400) ; GET /rover/devices/details montre le nom du compte au personnel et au compte
     lui-même, jamais à une application ; la réponse partagée avec le Rust (GET /rover/devices) est
     inchangée ;
  2. type deviné seulement : /rover/kind n'existe plus (404), aucune colonne de type sur les
     appareils, /rovers/motion rend le type deviné sans champ de type déclaré ;
  3. description d'une application : à la création et par PUT /rover-apps/{id}/description
     (opérateur ; lecteur 403 ; 120 caractères au plus ; caractère de commande refusé ; espaces
     retirés ; balisage gardé tel quel, l'affichage l'échappe ; null l'efface ; inconnue 404 ;
     journalisée) ; GET /rover-apps/details la rend ;
  4. noms des mers : avec un fond geo/mers.json d'essai (copie du dossier static), puis avec le fond
     embarqué (Natural Earth 5.1.2), /rovers/motion donne « sea » pour un rover en mer, null à terre ;
  5. interrupteurs des contrôles automatiques (GET/PUT /moderation/controls, migration 0159) :
     tous allumés par défaut ; opérateur seulement pour régler (lecteur 403) ; code inconnu 404 ;
     corps invalide 400 ; coupé, ses signalements ouverts sont fermés et le réglage est journalisé
     (le relevé qui le respecte : tools/essai_donnees_controles_rovers.py) ;
  6. journal du hub : aucun rapport d'assainisseur (ou valgrind : aucune erreur).

  tools/base_jetable.sh python3 -I tools/essai_rover_donnees.py --c build/mh-backoffice-san
  (--valgrind : le hub sans assainisseurs, build/mh-backoffice, tourne sous valgrind)

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import base64
import hashlib
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0002'
MDP = 'MotDePasseFactice-Rovers-0003'
ECHECS = []
DEPOT = Path(__file__).resolve().parents[3]

# Mer d'essai (pas un vrai fond) : un carré au large de Brest, un autre en Méditerranée.
MERS = {'type': 'FeatureCollection', 'features': [
    {'type': 'Feature', 'properties': {'id': 'ESSAI1', 'nom': 'Mer d\'Iroise (essai)', 'en': 'Iroise Sea (test)'},
     'geometry': {'type': 'Polygon', 'coordinates': [[[-6, 47], [-4.9, 47], [-4.9, 49], [-6, 49], [-6, 47]]]}},
    {'type': 'Feature', 'properties': {'id': 'ESSAI2', 'nom': 'Méditerranée (essai)', 'en': 'Mediterranean (test)'},
     'geometry': {'type': 'Polygon', 'coordinates': [[[3, 41], [8, 41], [8, 43], [3, 43], [3, 41]]]}}]}


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def lanceur(binaire, racine, valgrind):
    if not valgrind:
        return binaire
    s = racine / 'hub-valgrind.sh'
    s.write_text('#!/bin/sh\nexec valgrind --leak-check=full --errors-for-leak-kinds=definite '
                 f'--suppressions={Path(__file__).resolve().parent}/fil_detache.supp '
                 f'--error-exitcode=99 -q --log-file={racine}/valgrind.log {binaire}\n')
    s.chmod(0o755)
    return s


def statiques_avec_mers(racine):
    """Copie du dossier static du hub, avec geo/mers.json d'essai inscrit à geo/index.json."""
    d = racine / 'static'
    shutil.copytree(socle.donnees_hub.statique(), d)
    brut = json.dumps(MERS).encode()
    (d / 'geo' / 'mers.json').write_bytes(brut)
    idx = json.loads((d / 'geo' / 'index.json').read_text())
    idx['files']['mers.json'] = {'bytes': len(brut),
                                 'sha256': base64.b64encode(hashlib.sha256(brut).digest()).decode()}
    (d / 'geo' / 'index.json').write_text(json.dumps(idx))
    return d


def connexion(h, nom, mdp):
    st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': mdp})
    return js['token'] if st == 200 and js else ''


def motion(h, jeton):
    st, js = requete(h.port, 'GET', '/api/v1/rovers/motion', jeton=jeton)
    return st, {str(r['session_id']): r for r in (js or {}).get('rovers', [])}


def jouer(binaire, base_url, racine, valgrind, statiques, db):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {db}')
    q = lambda sql: socle.psql(base_url, db, sql)  # noqa: E731
    extra = {'ADMIN_PASSWORD': ADMIN}
    if statiques:
        extra['MH_STATIC_DIR'] = str(statiques)
    h = socle.Hub(lanceur(binaire, racine, valgrind), base_url, db, racine / db, extra)
    try:
        verifier(h.attendre(600 if valgrind else 120), 'le hub démarre')
        admin = connexion(h, 'admin', ADMIN)
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            jetons[role] = connexion(h, nom, MDP)
        op, lect = jetons['operator'], jetons['viewer']

        print('== 1 : propriétaire d\'un appareil')
        D = '/api/v1/rover/devices'
        st, d1 = requete(h.port, 'POST', D, {'name': 'Tracteur', 'owner': 'essai-lecteur'}, jeton=admin)
        d1 = d1 or {}
        verifier(st == 201 and d1.get('token', '').startswith('rv1.'), f'appareil au nom d\'un autre compte ({st})')
        st, d2 = requete(h.port, 'POST', D, {'name': 'Mobile admin'}, jeton=admin)
        d2 = d2 or {}
        verifier(st == 201, f'appareil de l\'administrateur ({st})')
        st, _ = requete(h.port, 'POST', D, {'name': 'x', 'owner': 'essai-lecteur'}, jeton=op)
        verifier(st == 403, f'opérateur : au nom d\'un autre compte refusé ({st})')
        st, d3 = requete(h.port, 'POST', D, {'name': 'Mobile op', 'owner': 'essai-operateur'}, jeton=op)
        verifier(st == 201, f'opérateur : à son propre nom accepté ({st})')
        st, _ = requete(h.port, 'POST', D, {'name': 'x', 'owner': 'personne'}, jeton=admin)
        verifier(st == 422, f'compte inconnu : 422 ({st})')
        st, _ = requete(h.port, 'POST', D, {'name': 'x', 'owner': 'a\u0000b'}, jeton=admin)
        verifier(st == 422, f'nom avec octet nul : 422 ({st})')
        n = q('SELECT count(*) FROM rover_devices')
        verifier(n == '3', 'refus : aucun appareil de plus', n)
        proprio = q(f"SELECT u.username FROM rover_devices d JOIN users u ON u.id = d.owner_id WHERE d.id = '{d1.get('id')}'")
        verifier(proprio == 'essai-lecteur', 'appareil rangé au nom du compte choisi', proprio)

        st, js = requete(h.port, 'GET', D + '/details', jeton=admin)
        det = {x['id']: x for x in (js or {}).get('devices', [])}
        verifier(st == 200 and len(det) == 3 and det.get(d1.get('id'), {}).get('owner') == 'essai-lecteur'
                 and det.get(d2.get('id'), {}).get('owner') == 'admin', 'administrateur : propriétaires montrés',
                 json.dumps(js)[:300])
        st, js = requete(h.port, 'GET', D + '/details', jeton=lect)
        det = {x['id']: x for x in (js or {}).get('devices', [])}
        verifier(st == 200 and list(det) == [d1.get('id')] and det[d1['id']]['owner'] == 'essai-lecteur',
                 'lecteur : ses seuls appareils, son nom', json.dumps(js)[:300])
        st, js = requete(h.port, 'GET', D, jeton=lect)
        verifier(st == 200 and all('owner' not in x for x in (js or {}).get('devices', js if isinstance(js, list) else [])),
                 'liste partagée avec le Rust inchangée (pas de champ owner)', json.dumps(js)[:300])
        st, _ = requete(h.port, 'GET', D + '/details')
        verifier(st == 401, f'sans jeton : 401 ({st})')

        print('== 3 : description d\'une application')
        A = '/api/v1/rover-apps'
        st, a1 = requete(h.port, 'POST', A, {'name': 'Flotte essai', 'description': '  Tracteurs <b>GPS</b>  '},
                         jeton=op)
        a1 = a1 or {}
        verifier(st == 201 and a1.get('description') == 'Tracteurs <b>GPS</b>',
                 f'création avec description nettoyée, balisage gardé ({st})', json.dumps(a1)[:300])
        st, a2 = requete(h.port, 'POST', A, {'name': 'Sans description'}, jeton=op)
        a2 = a2 or {}
        verifier(st == 201 and 'description' not in a2, f'création sans description : réponse du Rust ({st})')
        st, _ = requete(h.port, 'POST', A, {'name': 'Trop', 'description': 'x' * 121}, jeton=op)
        verifier(st == 400, f'121 caractères refusés à la création ({st})')
        st, _ = requete(h.port, 'POST', A, {'name': 'Ligne', 'description': 'a\nb'}, jeton=op)
        verifier(st == 400, f'saut de ligne refusé ({st})')
        verifier(q('SELECT count(*) FROM rover_apps') == '2', 'refus : aucune application de plus')
        st, js = requete(h.port, 'PUT', f"{A}/{a2['id']}/description", {'description': 'é' * 120}, jeton=op)
        verifier(st == 200 and (js or {}).get('description') == 'é' * 120, f'modification : 120 caractères ({st})')
        st, _ = requete(h.port, 'PUT', f"{A}/{a2['id']}/description", {'description': 'é' * 121}, jeton=op)
        verifier(st == 400, f'modification : 121 caractères refusés ({st})')
        st, _ = requete(h.port, 'PUT', f"{A}/{a2['id']}/description", {'description': 'x'}, jeton=lect)
        verifier(st == 403, f'lecteur : 403 ({st})')
        st, _ = requete(h.port, 'PUT', f"{A}/inconnue000/description", {'description': 'x'}, jeton=op)
        verifier(st == 404, f'application inconnue : 404 ({st})')
        st, _ = requete(h.port, 'PUT', f"{A}/{a2['id']}/description", {'description': 3}, jeton=op)
        verifier(st == 400, f'corps invalide : 400 ({st})')
        st, js = requete(h.port, 'PUT', f"{A}/{a1['id']}/description", {'description': None}, jeton=op)
        verifier(st == 200 and (js or {}).get('description') is None, f'null efface ({st})')
        st, js = requete(h.port, 'GET', A + '/details', jeton=op)
        det = {x['id']: x['description'] for x in (js or {}).get('apps', [])}
        verifier(st == 200 and det == {a1['id']: None, a2['id']: 'é' * 120}, 'GET details', json.dumps(js)[:300])
        st, _ = requete(h.port, 'GET', A + '/details', jeton=lect)
        verifier(st == 403, f'details : lecteur 403 ({st})')
        nj = q("SELECT count(*) FROM moderation_log WHERE action = 'rover_app_description'")
        verifier(nj == '2', 'modifications journalisées (2)', nj)
        # Une application ne voit pas le nom des comptes.
        st, d4 = requete(h.port, 'POST', D, {'name': 'Engin app'}, jeton=a1.get('token'))
        verifier(st == 201, f'appareil créé par l\'application ({st})')
        st, _ = requete(h.port, 'POST', D, {'name': 'x', 'owner': 'admin'}, jeton=a1.get('token'))
        verifier(st == 400, f'application : « owner » refusé ({st})')
        st, js = requete(h.port, 'GET', D + '/details', jeton=a1.get('token'))
        det = (js or {}).get('devices', [])
        verifier(st == 200 and [x['id'] for x in det] == [(d4 or {}).get('id')] and det[0]['owner'] is None,
                 'application : ses appareils, sans nom de compte', json.dumps(js)[:300])

        print('== 2 : type deviné seulement')
        tok = d1.get('token', '')
        for methode in ('GET', 'PUT'):
            st, _ = requete(h.port, methode, '/api/v1/rover/kind', {'kind': 'agricole'} if methode == 'PUT' else None,
                            jeton=tok)
            verifier(st == 404, f'{methode} /rover/kind : plus de route ({st})')
        verifier(q("SELECT count(*) FROM information_schema.columns WHERE table_name = 'rover_devices'"
                   " AND column_name LIKE 'kind%'") == '0', 'aucune colonne de type sur les appareils')

        # Sessions : celle de l'appareil (rv-…), une autre à côté ; mouvement allumé.
        uh = hashlib.sha256(d1['ntrip']['user'].encode()).hexdigest()
        q("INSERT INTO sessions (caster_id, kind, mountpoint, ip, user_agent, started_at, last_seen_at, lat, lon,"
          f" user_hash) VALUES (9201, 'client', 'PARIS', '203.0.113.7', 'NTRIP Essai/1', now(), now(), 48.86, 2.35,"
          f" '{uh}'), (9202, 'client', 'PARIS', '203.0.113.8', 'NTRIP Essai/1', now(), now(), 48.5, -5.5, null),"
          " (9203, 'client', 'PARIS', '203.0.113.9', 'NTRIP Essai/1', now(), now(), 47.5, 2.5, null)")
        ids = dict(l.split('|') for l in q("SELECT caster_id || '|' || id FROM sessions").splitlines())
        s1, s2, s3 = ids['9201'], ids['9202'], ids['9203']
        q(f"INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, speed_ms) VALUES"
          f" ({s1}, 'vehicule', 'vehicule', 4, 20.0), ({s3}, 'vehicule', 'vehicule', 4, 20.0)")
        st, _ = requete(h.port, 'PUT', '/api/v1/rovers/motion/settings', {'enabled': True}, jeton=admin)
        verifier(st == 200, f'mouvement allumé ({st})')
        st, m = motion(h, op)
        r1, r3 = m.get(s1, {}), m.get(s3, {})
        verifier(st == 200 and r1.get('kind') == 'voiture' and r1.get('kind_rule') and 'kind_declared' not in r1,
                 'motion : type deviné, sans champ de type déclaré', json.dumps(r1)[:300])
        verifier(r3.get('kind') == 'voiture' and r3.get('kind_rule'),
                 'motion : autre session, type deviné', json.dumps(r3)[:300])
        st, csv = requete(h.port, 'GET', '/api/v1/rovers/export.csv', jeton=op)
        verifier(st == 200, f'export CSV ({st})')
        st, _ = requete(h.port, 'DELETE', f"{D}/{d1['id']}", jeton=admin)
        verifier(st in (200, 204), f'appareil révoqué ({st})')
        st, m = motion(h, op)
        verifier(m.get(s1, {}).get('kind') == 'voiture', 'appareil révoqué : type deviné inchangé')

        print('== 4 : noms des mers')
        r2, r3 = m.get(s2, {}), m.get(s3, {})
        if statiques:
            verifier(r2.get('medium') == 'mer' and r2.get('sea') == {'name': 'Mer d\'Iroise (essai)',
                                                                     'name_en': 'Iroise Sea (test)'},
                     'rover en mer : nom de la mer', json.dumps(r2)[:400])
        else:
            verifier(r2.get('medium') == 'mer' and r2.get('sea') == {'name': 'Manche', 'name_en': 'English Channel'},
                     'fond embarqué (Natural Earth) : rover au large d\'Ouessant dans la Manche', json.dumps(r2)[:300])
        verifier('sea' in r3 and r3.get('sea') is None, 'rover à terre : sea nul', json.dumps(r3)[:300])

        print('== 5 : interrupteurs des contrôles automatiques')
        C = '/api/v1/moderation/controls'
        st, js = requete(h.port, 'GET', C, jeton=lect)
        ctl = (js or {}).get('controls') or []
        verifier(st == 200 and len(ctl) == 8 and all(c.get('enabled') is True for c in ctl),
                 'par défaut : 8 contrôles allumés', json.dumps(js)[:300])
        st, _ = requete(h.port, 'PUT', C + '/reconnexions', {'enabled': False}, jeton=lect)
        verifier(st == 403, f'lecteur : 403 ({st})')
        st, _ = requete(h.port, 'PUT', C + '/inconnu', {'enabled': False}, jeton=op)
        verifier(st == 404, f'code inconnu : 404 ({st})')
        st, _ = requete(h.port, 'PUT', C + '/reconnexions', {'enabled': 'non'}, jeton=op)
        verifier(st == 400, f'corps invalide : 400 ({st})')
        q("INSERT INTO rover_flags (session_id, ip, code, level, message)"
          " VALUES (NULL, '203.0.113.7', 'reconnexions', 'warning', 'essai')")
        st, js = requete(h.port, 'PUT', C + '/reconnexions', {'enabled': False}, jeton=op)
        verifier(st == 200 and js == {'code': 'reconnexions', 'enabled': False, 'closed_flags': 1},
                 'coupé : un signalement fermé', json.dumps(js))
        st, js = requete(h.port, 'GET', C, jeton=lect)
        verifier(st == 200 and [c['code'] for c in js['controls'] if not c['enabled']] == ['reconnexions'],
                 'relu : reconnexions seul coupé', json.dumps(js)[:300])
        st, js = requete(h.port, 'PUT', C + '/reconnexions', {'enabled': True}, jeton=op)
        verifier(st == 200 and js.get('enabled') is True, f'rallumé ({st})')
        j = q("SELECT string_agg(action, ',' ORDER BY id) FROM moderation_log WHERE target = 'reconnexions'")
        verifier(j == 'controle_off,controle_on', f'journal : {j}')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    if valgrind:
        vg = (racine / 'valgrind.log').read_text() if (racine / 'valgrind.log').exists() else ''
        verifier(vg.strip() == '', 'valgrind : aucune erreur ni fuite certaine', vg[:2000])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--valgrind', help='mh-backoffice sans assainisseurs, lancé sous valgrind')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-rover-donnees-'))
    try:
        st = statiques_avec_mers(racine)
        if args.valgrind:
            jouer(Path(args.valgrind).resolve(), base_url, racine, True, st, 'essai_rdon_vg')
        else:
            jouer(Path(args.c).resolve(), base_url, racine, False, st, 'essai_rdon')
            print('== fond des mers embarqué (Natural Earth 5.1.2)')
            jouer(Path(args.c).resolve(), base_url, racine, False, None, 'essai_rdon2')
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_rover_donnees : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
