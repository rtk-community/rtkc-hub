#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Mouvement, milieu et type deviné des rovers (src/routes_rovers_mouvement.c, propre au hub C), de
bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec des sessions de
rovers écrites à la main (Paris en voiture, golfe de Gascogne, drone à Lyon, session sans position,
session finie, point de montage piégé pour un tableur). On vérifie :

  1. éteint par défaut : GET /api/v1/rovers/motion ne rend aucun rover, l'export CSV répond 409
     (aucune session ne sort) ;
  2. droits : personnel pour lire, administrateur pour régler, opérateur pour exporter ; corps
     inconnu ou mal typé refusé, rien d'écrit ;
  3. allumé (journal de modération) : vitesse en km/h, cap des deux derniers points, altitude,
     milieu (terre, mer, air), type deviné par les 8 règles par défaut, agl_m et kind_declared nuls ;
  4. règles : lecture (en vigueur et par défaut), règles refusées avec la raison (400), règles
     enregistrées puis appliquées, changement journalisé ;
  5. export CSV allumé : colonnes du mouvement pour les sessions en cours ; jamais d'adresse IP ni
     de logiciel, position arrondie à 0,1° ; champ texte protégé ; days borné ;
  6. éteint de nouveau : plus rien de calculé ; rien n'a été gardé en base (aucune table nouvelle) ;
     valeur illisible : éteint, signalé ;
  7. journal du hub sans rapport d'assainisseur ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_rovers_mouvement.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import csv
import io
import json
import os
import re
import shutil
import socket
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0004'
ECHECS = []
R = '/api/v1/rovers'


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def brut(port, chemin, jeton):
    """GET sans décodage JSON : (statut, en-têtes en minuscules, corps)."""
    tete = f'GET {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
    if jeton:
        tete += f'Authorization: Bearer {jeton}\r\n'
    with socket.create_connection(('127.0.0.1', port), timeout=30) as s:
        s.sendall(tete.encode() + b'\r\n')
        recu = b''
        while True:
            c = s.recv(65536)
            if not c:
                break
            recu += c
    m = re.match(rb'HTTP/1\.[01] (\d{3})', recu)
    tete, _, corps = recu.partition(b'\r\n\r\n')
    entetes = {}
    for ligne in tete.split(b'\r\n')[1:]:
        k, _, v = ligne.decode('latin-1').partition(':')
        entetes[k.strip().lower()] = v.strip()
    return (int(m.group(1)) if m else 0), entetes, corps


def tables(q):
    return q("SELECT string_agg(tablename, ',' ORDER BY tablename) FROM pg_tables WHERE schemaname = 'public'")


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_rmv')
    q = lambda sql: socle.psql(base_url, 'essai_rmv', sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_rmv', racine / 'hub', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': MDP})
            jetons[role] = js['token'] if js else ''
        op, lect = jetons['operator'], jetons['viewer']
        # Sessions : 9101 Paris en voiture (72 km/h, vers le nord), 9102 golfe de Gascogne, 9103 drone
        # à Lyon, 9104 sans position ni résumé, 9105 finie il y a deux jours, 9106 point de montage
        # piégé pour un tableur.
        q("INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, ip, user_agent, started_at,"
          " last_seen_at, ended_at, lat, lon, distance_km) VALUES"
          " (9101, 'client', 'NEAR', 'PARIS', '203.0.113.7', 'NTRIP EssaiRover/1', now() - interval '1 hour', now(),"
          "  null, 48.86, 2.35, 3.14159),"
          " (9102, 'client', 'BREST', null, '203.0.113.8', 'NTRIP EssaiRover/1', now() - interval '2 hours', now(),"
          "  null, 45.5, -3.0, 210),"
          " (9103, 'client', 'LYON', null, '203.0.113.9', 'NTRIP EssaiRover/1', now() - interval '3 hours', now(),"
          "  null, 45.764, 4.8357, 2),"
          " (9104, 'client', 'LYON', null, '203.0.113.10', 'NTRIP EssaiRover/1', now() - interval '4 hours', now(),"
          "  null, null, null, null),"
          " (9105, 'client', 'PARIS', null, '203.0.113.11', 'NTRIP EssaiRover/1', now() - interval '2 days',"
          "  now() - interval '2 days', now() - interval '47 hours', 48.85123, -2.34567, 5),"
          " (9106, 'client', '=HYPERLINK(1)', null, '203.0.113.12', 'NTRIP EssaiRover/1',"
          "  now() - interval '5 hours', now(), null, 43.6, 1.44, 1),"
          " (9107, 'source', 'PARIS', null, '203.0.113.13', 'NTRIP Base', now() - interval '6 hours', now(), null,"
          "  48.8, 2.3, null)")
        ids = dict(l.split('|') for l in q("SELECT caster_id || '|' || id FROM sessions").splitlines())
        s1, s2, s3, s4, s5, s6 = (ids[str(9100 + k)] for k in range(1, 7))
        q(f"INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, last_alt, speed_ms) VALUES"
          f" ({s1}, 'vehicule', 'vehicule', 4, 35.27, 20.0),"
          f" ({s2}, 'statique', 'statique', 1, 2.0, 0.1),"
          f" ({s3}, 'drone', 'drone', 4, 312.4, 8.0),"
          f" ({s6}, 'pieton', 'pieton', 5, 150.0, 1.2);"
          f" INSERT INTO gga_points (session_id, at, lat, lon) VALUES"
          f" ({s1}, now() - interval '70 seconds', 48.85, 2.35), ({s1}, now() - interval '10 seconds', 48.86, 2.35),"
          f" ({s3}, now() - interval '20 minutes', 45.70, 4.80), ({s3}, now() - interval '19 minutes', 45.76, 4.83),"
          f" ({s6}, now() - interval '30 seconds', 43.6, 1.44), ({s6}, now() - interval '5 seconds', 43.6, 1.44)")
        avant = tables(q)

        print('== 1. éteint par défaut')
        st, js = requete(h.port, 'GET', R + '/motion/settings', jeton=lect)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'setting_unreadable': False, 'kept_days': 0},
                 'réglage : éteint, valeur par défaut, rien de gardé', json.dumps(js))
        st, js = requete(h.port, 'GET', R + '/motion', jeton=lect)
        verifier(st == 200 and js is not None and js['enabled'] is False and js['rovers'] == []
                 and js['default_enabled'] is False, 'mouvement : aucun rover', json.dumps(js))
        # Export CSV : nouvelle sortie de données liées à une personne, éteinte avec le réglage.
        st, ent, corps = brut(h.port, R + '/export.csv?days=7', op)
        verifier(st == 409 and 'Système › Serveur › Conservation' in corps.decode()
                 and 'session_id' not in corps.decode(), 'export éteint : 409, aucune session sortie',
                 f'{st} {corps[:200]!r}')
        st, _, _ = brut(h.port, R + '/export.csv?days=7', admin)
        verifier(st == 409, 'export éteint : 409 même pour un administrateur', f'{st}')

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R + '/motion')
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/motion/settings', {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/kinds/rules', json.loads('{"rules":[{"kind":"x","label":"X"}]}'),
                        jeton=op)
        verifier(st == 403, 'opérateur : règles refusées (403)', f'{st}')
        st, _, _ = brut(h.port, R + '/export.csv', lect)
        verifier(st == 403, 'lecteur : export refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/motion/settings', {'enabled': True, 'autre': 1}, jeton=admin)
        verifier(st == 400, 'champ inconnu refusé (400)', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/motion/settings', {'enabled': 'oui'}, jeton=admin)
        verifier(st == 400, 'mauvais type refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key LIKE 'rovers:%'") == '0', 'aucun réglage écrit par les refus')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R + '/motion/settings', {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'rovers_mouvement_on'") == '1',
                 'allumage journalisé (journal de modération)')
        st, js = requete(h.port, 'PUT', R + '/motion/settings', {'enabled': True}, jeton=admin)
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'rovers_mouvement_on'") == '1',
                 'allumer deux fois : journalisé une fois')
        st, js = requete(h.port, 'GET', R + '/motion', jeton=lect)
        rv = {str(x['session_id']): x for x in (js or {}).get('rovers', [])}
        verifier(st == 200 and js['enabled'] is True and js['geo'] is True and js['rules_origin'] == 'defaut'
                 and len(rv) == 5, '5 rovers en cours (ni la session finie ni la source)', json.dumps(js))
        a = rv.get(s1, {})
        verifier(a.get('served') == 'PARIS' and a.get('speed_kmh') == 72.0 and a.get('heading_deg') == 0
                 and a.get('alt_m') == 35.3 and a.get('medium') == 'terre' and a.get('kind') == 'voiture'
                 and a.get('kind_label') == 'Voiture' and a.get('kind_rule') == 7 and a.get('agl_m') is None
                 and a.get('kind_declared') is None and 'agl_m' in a and 'kind_declared' in a,
                 'Paris : 72 km/h, cap 0, 35,3 m, terre, voiture', json.dumps(a))
        b = rv.get(s2, {})
        verifier(b.get('medium') == 'mer' and b.get('kind') == 'bateau' and b.get('heading_deg') is None
                 and b.get('speed_kmh') == 0.4, 'golfe de Gascogne : mer, bateau, sans cap', json.dumps(b))
        c = rv.get(s3, {})
        verifier(c.get('medium') == 'air' and c.get('medium_source') == 'classe' and c.get('kind') == 'drone'
                 and c.get('heading_deg') is None, 'drone : air, drone ; points trop vieux : sans cap', json.dumps(c))
        d = rv.get(s4, {})
        verifier(d.get('medium') == 'inconnu' and d.get('kind') == 'inconnu' and d.get('kind_rule') is None
                 and d.get('speed_kmh') is None and d.get('alt_m') is None, 'sans position ni résumé : inconnu',
                 json.dumps(d))
        e = rv.get(s6, {})
        verifier(e.get('kind') == 'a_pied' and e.get('heading_deg') is None and e.get('medium') == 'terre',
                 'à pied à Toulouse ; immobile : sans cap', json.dumps(e))

        print('== 4. règles')
        st, js = requete(h.port, 'GET', R + '/kinds/rules', jeton=lect)
        verifier(st == 200 and js['origin'] == 'defaut' and len(js['rules']) == 8 and js['rules'] == js['default_rules']
                 and js['max_rules'] == 16 and js['rules'][0]['kind'] == 'bateau', 'règles par défaut (8)',
                 json.dumps(js)[:300])
        defaut = js['default_rules'] if js else []
        for corps, raison in (({'rules': []}, 'de 1 à 16'),
                              ({'rules': [{'kind': 'inconnu', 'label': 'X'}]}, 'réservé'),
                              ({'rules': [{'kind': 'x', 'label': 'X', 'when': {'class': ['avion']}}]}, 'when.class'),
                              ({'rules': [{'kind': 'x', 'label': 'X'}], 'autre': 1}, 'rules')):
            st, js = requete(h.port, 'PUT', R + '/kinds/rules', corps, jeton=admin)
            verifier(st == 400 and raison in json.dumps(js, ensure_ascii=False), f'règles refusées : {raison}',
                     f'{st} {js}')
        verifier(q(f"SELECT count(*) FROM settings WHERE key = 'rovers:types:regles'") == '0', 'refus : rien d\'écrit')
        regles = [{'kind': 'camion', 'label': 'Camion rapide',
                   'when': {'class': ['vehicule'], 'speed_min_kmh': 50}}] + defaut
        st, js = requete(h.port, 'PUT', R + '/kinds/rules', {'rules': regles[:16]}, jeton=admin)
        verifier(st == 200 and js['origin'] == 'reglage' and len(js['rules']) == 9
                 and js['rules'][0]['when'] == {'class': ['vehicule'], 'speed_min_kmh': 50.0},
                 'règles enregistrées (9)', f'{st} {json.dumps(js)[:300]}')
        verifier(q("SELECT details->>'rules' FROM moderation_log WHERE action = 'rovers_types_regles'") == '9',
                 'changement des règles journalisé')
        st, js = requete(h.port, 'GET', R + '/motion', jeton=lect)
        a = {str(x['session_id']): x for x in js['rovers']}.get(s1, {})
        verifier(js['rules_origin'] == 'reglage' and a.get('kind') == 'camion' and a.get('kind_rule') == 1,
                 'règle appliquée : camion', json.dumps(a))

        print('== 5. export allumé')
        st, ent, corps = brut(h.port, R + '/export.csv?days=7', op)
        texte = corps.decode()
        lignes = list(csv.reader(io.StringIO(texte)))
        verifier(st == 200 and ent.get('content-type', '').startswith('text/csv')
                 and 'attachment' in ent.get('content-disposition', ''), 'export : CSV en pièce jointe', f'{st} {ent}')
        verifier(lignes and lignes[0] == ['session_id', 'started_at_utc', 'ended_at_utc', 'requested', 'served',
                                          'duration_s', 'lat_0_1', 'lon_0_1', 'distance_km', 'class',
                                          'dominant_class', 'quality', 'fix_pct', 'speed_kmh', 'heading_deg',
                                          'alt_m', 'medium', 'kind'],
                 'export allumé : colonnes des sessions et du mouvement', repr(lignes[:1]))
        verifier(len(lignes) == 7, 'export : 6 sessions de rovers (la source exclue)', str(len(lignes)))
        verifier('203.0.113' not in texte and 'EssaiRover' not in texte, 'export : ni adresse IP ni logiciel')
        fini = [l for l in lignes if l and l[0] == s5]
        verifier(fini and fini[0][6:8] == ['48.9', '-2.3'] and fini[0][2] != '' and fini[0][8] == '5.0',
                 'export : session finie, position arrondie à 0,1°', repr(fini))
        p = [l for l in lignes if l and l[0] == s1]
        verifier(p and p[0][3:5] == ['NEAR', 'PARIS'] and p[0][6:9] == ['48.9', '2.4', '3.1'] and p[0][9] == 'vehicule',
                 'export : session en cours (point demandé, servi, classe)', repr(p))
        verifier("\"'=HYPERLINK(1)\"" in texte, 'export : point de montage protégé contre les formules')
        st, ent, corps = brut(h.port, R + '/export.csv?days=1', op)
        verifier(st == 200 and len(list(csv.reader(io.StringIO(corps.decode())))) == 6,
                 'export : days=1 exclut la session d\'il y a deux jours')
        for d in ('0', '183', 'x'):
            st, _, _ = brut(h.port, R + f'/export.csv?days={d}', op)
            verifier(st == 400, f'export : days={d} refusé (400)', f'{st}')
        p = [l for l in lignes if l and l[0] == s1]
        verifier(p and p[0][-5:] == ['72.0', '0', '35.3', 'terre', 'camion'], 'export : mouvement de Paris', repr(p))
        f = [l for l in lignes if l and l[0] == s5]
        verifier(f and f[0][-5:] == ['', '', '', '', ''], 'export : session finie sans mouvement', repr(f))
        verifier('203.0.113' not in corps.decode(), 'export allumé : toujours sans adresse IP')

        print('== 6. éteint de nouveau')
        st, js = requete(h.port, 'PUT', R + '/motion/settings', {'enabled': False}, jeton=admin)
        verifier(st == 200 and js['enabled'] is False, 'réglage éteint')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'rovers_mouvement_off'") == '1',
                 'extinction journalisée')
        st, js = requete(h.port, 'GET', R + '/motion', jeton=lect)
        verifier(st == 200 and js['enabled'] is False and js['rovers'] == [], 'éteint : plus aucun rover')
        st, _, _ = brut(h.port, R + '/export.csv', op)
        verifier(st == 409, 'éteint : export de nouveau refusé (409)', f'{st}')
        verifier(tables(q) == avant, 'aucune table nouvelle : rien n\'est gardé')
        verifier(q("SELECT string_agg(key, ',' ORDER BY key) FROM settings WHERE key LIKE 'rovers:%'")
                 == 'rovers:mouvement,rovers:types:regles', 'en base : les deux réglages seulement')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'rovers:mouvement'")
        st, js = requete(h.port, 'GET', R + '/motion/settings', jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteint, signalé', json.dumps(js))
        st, js = requete(h.port, 'GET', R + '/motion', jeton=lect)
        verifier(st == 200 and js['rovers'] == [], 'valeur illisible : aucun rover')
        st, _, _ = brut(h.port, R + '/export.csv', op)
        verifier(st == 409, 'valeur illisible : export refusé (409)', f'{st}')
        q("UPDATE settings SET value = '{\"rules\": 3}' WHERE key = 'rovers:types:regles'")
        st, js = requete(h.port, 'GET', R + '/kinds/rules', jeton=lect)
        verifier(st == 200 and js['origin'] == 'illisible' and js['rules'] == js['default_rules'],
                 'règles illisibles : règles par défaut, signalé', json.dumps(js)[:200])
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('mouvement et type des rovers : réglage allumé' in texte, 'journal : allumage noté')
    verifier('type des rovers : 9 règle(s) enregistrée(s)' in texte, 'journal : règles notées')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-rovers-mouvement-'))
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_rovers_mouvement : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
