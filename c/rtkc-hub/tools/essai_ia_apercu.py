#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Ce qui part chez le fournisseur d'IA (« Demander à l'assistant », docs/hub-c/assistant-ia.md), de
bout en bout : le hub C (assainisseurs) sur une base vide jetable, sur 127.0.0.1, avec un faux
fournisseur d'IA local qui garde chaque requête reçue ; rien ne sort de la machine.

Une base pleine de données personnelles (propriétaire, adresse IP et port de la source, adresse du
VPN, position précise, coordonnées ECEF, dernier contrôle du flux avec la position reçue, ligne de table des
sources, identifiant matériel, état RTK avec coordonnées) et une alerte dont le message porte une adresse IP et un courriel. Puis :

  1. POST /api/v1/ai/apercu : refus sans compte (401), pour un lecteur (403), base invalide (400) ;
     pour un opérateur, l'aperçu montre le corps exact de la requête : aucune donnée personnelle,
     positions arrondies à 0,1°, remplacements comptés, clé d'API jamais montrée ; rien n'est
     envoyé au fournisseur ni écrit au journal ai_requests ; toute colonne de coordonnées de la base du
     hub est dans la liste des champs vidés ; une question trop longue est protégée en entier, puis
     coupée : une adresse à cheval sur la coupe ne part pas, ni dans l'aperçu, ni à l'envoi ;
  2. POST /api/v1/ai/ask : le fournisseur reçoit exactement le corps de l'aperçu (heures et âges du
     résumé mis à part), sans aucune donnée personnelle ; le journal garde la question protégée,
     celle qui est partie, jamais celle qui a été tapée (tools/essai_ia_conservation.py) ;
  3. la page Assistant IA dans Chromium (scripts/test-hub-vigie-ia-apercu.cjs), en français et en
     anglais : l'avertissement (des rapports d'erreur, seuls le code et le nombre partent ; les
     textes venus de l'extérieur sont rangés et coupés), le bouton « Voir ce qui sera envoyé »,
     l'aperçu affiché (textes sous « texte_exterieur ») ; le
     fournisseur n'a rien reçu de plus.

  4. avec le numéro de l'aperçu, le fournisseur reçoit les octets montrés, même après quelques secondes et une
     alerte de plus ; refus (inconnu, déjà servi, autre compte, périmé, question, base ou réglage changés, éteint,
     limite) : rien ne part ; huit envois à la fois : un seul part ; la page n'envoie que ce qu'elle a affiché.

Avant l'aperçu, une question part avec des positions écrites dans une alerte, un rapport d'erreur et la question
elle-même : le fournisseur n'en reçoit aucune.

Lancé par « make essai-ia-apercu » sous tools/base_jetable.sh.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402
import essai_portee_ia as portee  # noqa: E402  (recherche d'une position dans une réponse)

RACINE = Path(__file__).resolve().parent.parent.parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
LECTEUR_MDP = 'MotDePasseLecteurFactice-0002'
CLE = 'cle-essai-factice-0123456789'
ECHECS = []
QUESTION = 'Pourquoi PRIV1 coupe-t-elle ? Le relais 192.0.2.44 ne répond plus, écrire à paul@exemple.net'
# Ce qui ne doit jamais partir (ni paraître dans l'aperçu).
INTERDITS = ['203.0.113.9', '10.8.0.5', '198.51.100.23', '192.0.2.44', '192.168.0.12', 'jean.dupont@exemple.fr',
             'paul@exemple.net', 'exemple.fr', 'exemple.net', '47.123456', '-1.654321', '4300000.12', '-120000.34',
             '4600000.56', '4300001', '4300000.7', '-120000.8', '4600000.9', 'cpu-0123abcd', 'STR;PRIV1', CLE]


def verifier(cond, quoi):
    print(('ok    ' + quoi) if cond else ('ÉCHEC ' + quoi))
    if not cond:
        ECHECS.append(quoi)


class FauxFournisseur:
    """Faux serveur de l'API Messages sur 127.0.0.1 : garde chaque POST (chemin, en-têtes, corps brut)."""

    def __init__(self):
        self.recus = []
        moi = self

        class H(BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def do_POST(self):
                n = int(self.headers.get('Content-Length') or 0)
                corps = self.rfile.read(n)
                moi.recus.append({'chemin': self.path, 'entetes': {k.lower(): v for k, v in self.headers.items()},
                                  'corps': corps})
                rep = json.dumps({'content': [{'type': 'text', 'text': 'Avis : vérifier l’alimentation.'}],
                                  'usage': {'input_tokens': 900, 'output_tokens': 20}, 'model': 'modele-essai'}).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(rep)))
                self.end_headers()
                self.wfile.write(rep)

            def log_message(self, *a):
                pass

        self.srv = ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        self.fil = threading.Thread(target=self.srv.serve_forever, daemon=True)
        self.fil.start()

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


def masquer(texte):
    """Heures et âges du résumé (relu à chaque appel) mis à part, comme le banc."""
    return re.sub(r'("[a-z_]*(?:_at_utc|_at|_age_s)":)("[^"]*"|[-0-9.e]+|null)', r'\1"<masque>"', texte)


def sans_interdit(texte, quoi):
    vus = [x for x in INTERDITS if x in texte]
    verifier(not vus, f'{quoi} : aucune donnée personnelle ({vus})')


def node(script, *args):
    if not shutil.which('node'):
        verifier(False, f'{script} : node absent')
        return 1
    r = subprocess.run(['node', str(RACINE / 'scripts' / script), *args], cwd=RACINE, timeout=1800,
                       env={**os.environ, 'TZ': 'UTC'})
    return r.returncode


# Position de PRIV1, avec celles de tools/essai_portee_ia.py : à ne trouver nulle part, nombre ou texte.
VALEURS = portee.VALEURS + [(f'{axe} ECEF, PRIV1', v, 1000.0) for axe, v in zip('XYZ', (4300000.12, -120000.34, 4600000.56))] \
    + [('latitude, PRIV1', 47.123456, 0.009), ('longitude, PRIV1', -1.654321, 0.009)]


def positions_dans_les_textes(port, q, ff, admin):
    """Une question dont le contexte et le texte portent des positions ; ce qu'elle a écrit est ensuite retiré."""
    print('== Positions écrites dans un texte')
    valeurs = VALEURS
    lue = '(%.4f ; %.4f ; %.4f)' % portee.BASE_ECEF
    ici = '%.6f, %.6f' % portee.BASE_GEO[:2]
    temoin = f'flux PRIV1 : la 1005 lue {lue} ; vue en {ici}'
    verifier(len(portee.positions(temoin, valeurs)) == 5, 'témoin : la recherche voit une position dans un texte')
    q(f"INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('essai:position', 'warning', 'adoption', 'PRIV1', '{temoin}')")
    q("INSERT INTO error_reports (origin, reporter, software, version, level, code, message, context, fingerprint, hour, first_at, last_at) "
      f"VALUES ('station', 'station:PRIV1', 'essai', '1', 'error', 'essai', 'base en {ici}', '{{}}', 'aaaaaaaaaaaaaaaaaaaaaaaa', "
      "date_trunc('hour', now()), now(), now())")
    avant = len(ff.recus)
    st, _ = requete(port, 'POST', '/api/v1/ai/ask', {'question': f'Que vaut la base en {ici} ?', 'mountpoint': 'PRIV1'}, jeton=admin)
    texte = ff.recus[-1]['corps'].decode() if len(ff.recus) == avant + 1 else ''
    verifier(st == 200 and 'la 1005 lue ([position])' in texte and 'Que vaut la base en [position] ?' in texte,
             f'envoi : positions des textes remplacées ({st})')
    verifier(texte and not portee.positions(texte, valeurs), f'envoi : aucune position précise ({portee.positions(texte, valeurs)})')
    # copiée d'une page du hub (vigie/base.js, vigie/appairages.js) en français puis en anglais, ou d'un autre logiciel
    copies = ['48,8547° N · 2,3491° E', '48.8547° N · 2.3491° E', '48,854745°, 2,349106°', '48.854745°, 2.349106°',
              '4 201 234,567 172 345,678 4 780 123,456', '4 201 234.567 172 345.678 4 780 123.456', '48,854745 ; 2,349106',
              'X 4201234,567 Y 172345,678 Z 4780123,456', '48°51\'17.08"N 2°20\'56.78"E']
    verifier(all(portee.positions(x, valeurs) for x in copies[:-1]), 'témoin : la recherche voit une position copiée d\'une page')
    avant = len(ff.recus)
    st, _ = requete(port, 'POST', '/api/v1/ai/ask', {'question': 'Que vaut ' + ', puis '.join(copies) + ' ?'}, jeton=admin)
    texte = json.loads(ff.recus[-1]['corps'])['messages'][0]['content'].split('opérateur : ')[-1] if len(ff.recus) == avant + 1 else ''
    verifier(st == 200 and texte.count('[position]') == len(copies) and not portee.positions(texte, valeurs) and "17.08" not in texte,
             f'envoi : positions copiées d\'une page retirées de la question ({st}, {texte})')
    ff.recus.clear()
    q("DELETE FROM ai_requests; DELETE FROM alerts WHERE key = 'essai:position'; DELETE FROM error_reports WHERE reporter = 'station:PRIV1'")


def montre_est_parti(h, q, ff, admin, lecteur, avance):
    """L'envoi donne le numéro de l'aperçu : les octets montrés partent, une fois ; sinon rien ne part."""
    print('== 4. Ce qui est montré est ce qui part')
    post = lambda route, corps, jeton=admin: requete(h.port, 'POST', f'/api/v1/ai/{route}', corps, jeton=jeton)  # noqa: E731
    regler = lambda **k: requete(h.port, 'PATCH', '/api/v1/ai/reglages', {**k, 'revision': requete(  # noqa: E731
        h.port, 'GET', '/api/v1/ai/reglages', jeton=admin)[1]['revision']}, jeton=admin)
    ici = '%.6f, %.6f' % portee.BASE_GEO[:2]
    corps = {'question': f'Que vaut PRIV1, vue en {ici} ? « guillemets », é, 中,\nretour à la ligne', 'mountpoint': 'PRIV1'}
    ff.recus.clear()

    def apercu(c=corps, jeton=admin):
        st, x = post('apercu', c, jeton)
        verifier(st == 200 and isinstance((x or {}).get('numero'), str) and len(x['numero']) == 32, f'aperçu : numéro donné ({st})')
        return x or {}

    def refus(quoi, code, c, jeton=admin):
        n, lignes = len(ff.recus), q('SELECT count(*) FROM ai_requests')
        st, x = post('ask', c, jeton)
        verifier(st == 409 and (x or {}).get('code') == code and 'rien n\'est parti' in x.get('error', ''), f'{quoi} : 409 {code} ({st}, {x})')
        verifier(len(ff.recus) == n and q('SELECT count(*) FROM ai_requests') == lignes, f'{quoi} : rien envoyé, rien au journal')
        return {k: v for k, v in (x or {}).items() if k != 'request_id'}

    # le temps passe et une alerte s'ouvre : un aperçu fait maintenant serait différent
    a = apercu()
    verifier(json.loads(a['corps_texte']) == a['corps'] and '[position]' in a['corps_texte'] and '[adresse IP]' in a['corps_texte']
             and CLE not in json.dumps(a), 'aperçu : octets montrés, positions masquées, clé absente')
    q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('essai:entre', 'critical', 'caster', 'PRIV1', 'ouverte entre-temps')")
    time.sleep(3)
    b = apercu()
    verifier('ouverte entre-temps' in b['corps_texte'] and a['corps_texte'] != b['corps_texte'], 'témoin : le résumé a changé depuis l\'aperçu')
    st, x = post('ask', {**corps, 'apercu': a['numero']})
    recu = ff.recus[-1]['corps'] if ff.recus else b''
    verifier(st == 200 and x.get('status') == 'done' and len(ff.recus) == 1, f'envoi avec le numéro : répondu ({st}, {x})')
    verifier(recu == a['corps_texte'].encode(), f'envoi : octets identiques à l\'aperçu ({len(recu)} octets)')
    verifier(int(ff.recus[-1]['entetes'].get('content-length', 0)) == len(recu) and ff.recus[-1]['entetes'].get('x-api-key') == CLE, 'envoi : longueur et clé')
    sans_interdit(recu.decode(), 'octets envoyés')
    verifier(not portee.positions(recu.decode(), VALEURS), f'envoi : aucune position précise ({portee.positions(recu.decode(), VALEURS)})')
    resume = json.loads(recu)['messages'][0]['content'].split('\n\n', 1)[1].rsplit('\n\nQuestion de l\'opérateur : ', 1)[0]
    ligne = q('SELECT context_sha256 || \' \' || context_chars FROM ai_requests ORDER BY id DESC LIMIT 1')
    verifier(ligne == f'{hashlib.sha256(resume.encode()).hexdigest()} {len(resume.encode())}', f'journal : empreinte et taille du résumé parti ({ligne})')
    gardee = q('SELECT question FROM ai_requests ORDER BY id DESC LIMIT 1')
    st, dem = requete(h.port, 'GET', '/api/v1/ai/requests', jeton=admin)
    rendue = json.dumps(dem, ensure_ascii=False)
    verifier('vue en [position] ?' in gardee and not portee.positions(gardee, VALEURS) and st == 200 and 'vue en [position] ?' in rendue
             and not portee.positions(rendue, VALEURS), 'demande gardée, puis rendue : position masquée')

    deja = refus('numéro déjà servi', 'apercu_inconnu', {**corps, 'apercu': a['numero']})
    verifier(refus('numéro inventé', 'apercu_inconnu', {**corps, 'apercu': 'A' * 32}) == deja, 'inventé et déjà servi : même réponse')
    refus('numéro vide', 'apercu_inconnu', {**corps, 'apercu': ''})
    st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'op.essai', 'password': LECTEUR_MDP, 'role': 'operator'}, jeton=admin)
    op = (login(h.port, 'op.essai', LECTEUR_MDP, None)[1] or {}).get('token', '')
    verifier(refus('aperçu d\'un autre compte', 'apercu_inconnu', {**corps, 'apercu': b['numero']}, op) == deja, 'autre compte et inconnu : même réponse')
    verifier(post('ask', {**corps, 'apercu': b['numero']}, lecteur)[0] == 403 and post('ask', {**corps, 'apercu': b['numero']}, None)[0] == 401
             and len(ff.recus) == 1, 'lecteur 403, sans compte 401 : rien envoyé')
    st, _ = post('ask', {**corps, 'apercu': b['numero']})
    verifier(st == 200 and len(ff.recus) == 2 and ff.recus[-1]['corps'] == b['corps_texte'].encode(), 'son compte, lui, peut encore l\'envoyer')

    refus('question changée', 'apercu_autre_demande', {**corps, 'question': corps['question'] + ' !', 'apercu': apercu()['numero']})
    refus('base changée', 'apercu_autre_demande', {'question': corps['question'], 'apercu': apercu()['numero']})
    n = apercu()['numero']
    avance.write_text('301')
    refus('aperçu de plus de 5 minutes', 'apercu_perime', {**corps, 'apercu': n})
    avance.write_text('0')
    verifier(apercu()['valable_s'] == 300, 'aperçu : durée dite')
    st, x = post('apercu', {'question': 'abc'})
    verifier(st == 200 and x['numero'] is None, 'aperçu d\'une question trop courte : montré, sans numéro')

    # réglage changé par le hub (aperçus effacés), puis dans la base sans passer par lui (empreinte)
    n = apercu()['numero']
    verifier(regler(limite_demandes=99)[0] == 200, 'réglage changé')
    refus('réglage changé', 'apercu_inconnu', {**corps, 'apercu': n})
    n = apercu()['numero']
    st, _ = requete(h.port, 'PATCH', '/api/v1/ai/budget', {'model': 'claude-opus-5-6'}, jeton=admin)
    verifier(st == 200, f'modèle changé ({st})')
    refus('modèle changé', 'apercu_inconnu', {**corps, 'apercu': n})
    n = apercu()['numero']
    q("UPDATE ai_budget SET model = 'claude-sonnet-5-6'")
    refus('modèle changé dans la base', 'apercu_reglage', {**corps, 'apercu': n})
    n = apercu()['numero']
    verifier(regler(actif=False)[0] == 200, 'assistant éteint')
    avant = len(ff.recus)
    st, x = post('ask', {**corps, 'apercu': n})
    verifier(st == 409 and 'éteint' in x.get('error', '') and len(ff.recus) == avant, f'assistant éteint : refusé, rien envoyé ({st}, {x})')
    st, x = post('apercu', corps)
    verifier(st == 200 and x['numero'] is None, 'assistant éteint : aperçu montré, sans numéro')
    verifier(regler(actif=True)[0] == 200, 'assistant rallumé')
    refus('aperçu d\'avant l\'extinction', 'apercu_inconnu', {**corps, 'apercu': n})

    # limite du mois : contrôlée à l'envoi, pas à l'aperçu
    n = apercu()['numero']
    q('UPDATE ai_reglages SET plafond_usd = 0')
    avant = len(ff.recus)
    st, x = post('ask', {**corps, 'apercu': n})
    verifier(st == 409 and 'budget mensuel' in x.get('error', '') and len(ff.recus) == avant, f'limite atteinte depuis l\'aperçu : refusé, rien envoyé ({st}, {x})')
    q('UPDATE ai_reglages SET plafond_usd = 20')

    # au plus 3 aperçus par compte : le plus ancien part
    ns = [apercu()['numero'] for _ in range(4)]
    refus('quatrième aperçu : le premier n\'est plus gardé', 'apercu_inconnu', {**corps, 'apercu': ns[0]})
    # huit envois simultanés du même aperçu : un seul part
    avant, rendus, seul = len(ff.recus), [], apercu()
    fils = [threading.Thread(target=lambda: rendus.append(post('ask', {**corps, 'apercu': seul['numero']})[0])) for _ in range(8)]
    for f in fils:
        f.start()
    for f in fils:
        f.join()
    verifier(sorted(rendus) == [200] + [409] * 7 and len(ff.recus) == avant + 1 and ff.recus[-1]['corps'] == seul['corps_texte'].encode(),
             f'huit envois à la fois du même aperçu : un seul part ({rendus})')
    verifier(all(x['numero'] not in h.texte() for x in (a, b, seul)), 'journal du hub : aucun numéro d\'aperçu')
    q("DELETE FROM alerts WHERE key = 'essai:entre'")


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_ia')
    q = lambda sql: socle.psql(base_url, 'essai_ia', sql)  # noqa: E731
    ff = FauxFournisseur()
    h = socle.Hub(binaire, base_url, 'essai_ia', racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'MH_APERCU_ESSAI_AVANCE': str(racine / 'avance'), 'ANTHROPIC_API_KEY': CLE, 'ANTHROPIC_API_URL': f'http://127.0.0.1:{ff.port}/'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        verifier(st == 200 and js and 'token' in js, 'connexion de « admin »')
        admin = (js or {}).get('token', '')
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'lecteur.essai', 'password': LECTEUR_MDP, 'role': 'viewer'},
                        jeton=admin)
        verifier(st == 200, f'compte lecteur créé ({st})')
        st, js = login(h.port, 'lecteur.essai', LECTEUR_MDP, None)
        lecteur = (js or {}).get('token', '')
        uid = q("SELECT id FROM users WHERE username = 'admin'")
        q("INSERT INTO bases (mountpoint, origin, state, identifier, country, lat, lon, owner_id, ref_x, ref_y, ref_z, "
          "remote_host, remote_port, str_line, decipede_id, decipede, qc_enabled) VALUES ('PRIV1', 'local', 'active', 'Base de essai', "
          f"'FRA', 47.123456, -1.654321, {uid}, 4300000.12, -120000.34, 4600000.56, '203.0.113.9', 2101, "
          "'STR;PRIV1;Essai;RTCM 3.3;;2;GPS;NET;FRA;47.12;-1.65;0;0;sNTRIP;none;B;N;9600;', 'cpu-0123abcd', "
          "'{\"lan\": \"192.168.0.12\", \"contact\": \"jean.dupont@exemple.fr\"}'::jsonb, true)")
        q("INSERT INTO base_rtk_state (mountpoint, status, x, y, z, de) VALUES ('PRIV1', 'fixed', 4300001.5, -120001.5, 4600001.5, 0.002)")
        q("INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status, de, dn, du) "
          "VALUES ('PRIV1', 'VOIS1', true, 12.3456, 'fixed', 0.011, 0.012, 0.013)")
        # un rover et sa trace : rien n'en part
        q("INSERT INTO sessions (id, caster_id, kind, mountpoint, ip, port, user_agent, started_at, last_seen_at, lat, lon) "
          "VALUES (901, 1, 'client', 'PRIV1', '198.51.100.23', 4000, 'NTRIP essai', now(), now(), 41.2345, 73.4567)")
        q("INSERT INTO gga_points (session_id, at, lat, lon, mountpoint, alt, quality, nsats) VALUES (901, now(), 41.2345, 73.4567, 'PRIV1', 312.47, 4, 20)")
        # dernier contrôle du flux, comme mh-qc l'écrit : la position reçue y est au dixième de millimètre
        q("INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats, bands, has_1005, has_1033, "
          "has_1230, has_eph, pos_x, pos_y, pos_z, pos_dev_m, score) VALUES ('PRIV1', 60, 1000, 60, 0, 60, '{}', '{}', '{}', true, true, "
          "true, true, 4300000.7123, -120000.8123, 4600000.9123, 0.0125, 93)")
        q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('essai:ia', 'warning', 'caster', 'PRIV1', "
          "'Source refusée depuis 198.51.100.23 ; prévenir jean.dupont@exemple.fr')")
        q("INSERT INTO vpn_peers (mountpoint, address, public_key) VALUES ('PRIV1', '10.8.0.5', 'cle-publique-factice')")

        positions_dans_les_textes(h.port, q, ff, admin)

        print('== 1. Aperçu : refus')
        corps = {'question': QUESTION, 'mountpoint': 'PRIV1'}
        st, _ = requete(h.port, 'POST', '/api/v1/ai/apercu', corps)
        verifier(st == 401, f'aperçu sans compte : 401 ({st})')
        st, _ = requete(h.port, 'POST', '/api/v1/ai/apercu', corps, jeton=lecteur)
        verifier(st == 403, f'aperçu pour un lecteur : 403 ({st})')
        st, _ = requete(h.port, 'POST', '/api/v1/ai/apercu', {'mountpoint': 'pas une base!'}, jeton=admin)
        verifier(st == 400, f'aperçu, base invalide : 400 ({st})')

        print('== 2. Aperçu pour un opérateur')
        st, ap = requete(h.port, 'POST', '/api/v1/ai/apercu', corps, jeton=admin)
        verifier(st == 200 and isinstance(ap, dict), f'aperçu : 200 ({st})')
        ap = ap or {}
        brut = json.dumps(ap, ensure_ascii=False)
        sans_interdit(brut, 'aperçu (réponse entière)')
        verifier(not portee.positions(brut, VALEURS), f'aperçu : aucune position précise ({portee.positions(brut, VALEURS)})')
        verifier(ap.get('fournisseur') == 'Anthropic (API Messages)', f'aperçu : fournisseur ({ap.get("fournisseur")})')
        verifier(ap.get('adresse') == f'http://127.0.0.1:{ff.port}/v1/messages', f'aperçu : adresse ({ap.get("adresse")})')
        verifier(ap.get('configure') is True, 'aperçu : clé réglée')
        ent = ap.get('entetes') or {}
        verifier(ent.get('x-api-key') == '(clé du serveur, jamais montrée)' and ent.get('anthropic-version') == '2023-06-01',
                 f'aperçu : en-têtes, clé jamais montrée ({ent})')
        c = ap.get('corps') or {}
        contenu = ((c.get('messages') or [{}])[0]).get('content') or ''
        verifier(contenu.startswith('Résumé de situation du hub (JSON) :\n\n{'), 'aperçu : message (début)')
        verifier(contenu.endswith('Question de l\'opérateur : Pourquoi PRIV1 coupe-t-elle ? Le relais [adresse IP] ne répond plus, '
                                  'écrire à [courriel]'), 'aperçu : question protégée à la fin du message')
        ctx = json.loads(contenu.split('\n\n', 1)[1].rsplit('\n\nQuestion de l\'opérateur : ', 1)[0])
        b = ctx.get('base') or {}
        verifier(b.get('lat') == 47.1 and b.get('lon') == -1.7, f'aperçu : position arrondie à 0,1° ({b.get("lat")}, {b.get("lon")})')
        vides = ['owner_id', 'remote_host', 'remote_port', 'vpn_address', 'ref_x', 'ref_y', 'ref_z', 'str_line', 'decipede_id']
        verifier(all(k in b and b[k] is None for k in vides), f'aperçu : champs vidés ({[k for k in vides if b.get(k) is not None]})')
        verifier((b.get('rtk') or {}).get('x', 'absent') is None and (b.get('rtk') or {}).get('de') == 0.002,
                 'aperçu : coordonnées RTK vidées, écart gardé')
        lqc = b.get('last_qc') or {}
        verifier(all(k in lqc and lqc[k] is None for k in ('pos_x', 'pos_y', 'pos_z')) and lqc.get('score') == 93 and lqc.get('pos_dev_m') == 0.0125,
                 f'aperçu : position reçue dans le flux vidée, score et écart gardés ({ {k: lqc.get(k) for k in ("pos_x", "score", "pos_dev_m")} })')
        # ce que la page annonce (distance aux bases voisines à 10 km près, écarts en mètres) : c'est vrai, et c'est tout
        lien = (b.get('rtk_links') or [{}])[0]
        verifier(lien.get('reference') == 'VOIS1' and lien.get('baseline_km') == 10.0 and '12.3456' not in contenu and lien.get('de') == 0.011,
                 f'aperçu : distance et écarts à la base voisine, comme la page le dit ({lien})')
        # une colonne de coordonnées ajoutée plus tard à la base doit rejoindre la liste
        cols = set(q("SELECT DISTINCT column_name FROM information_schema.columns WHERE table_schema = 'public' AND data_type IN "
                     "('double precision', 'real', 'numeric') AND column_name ~ '(^|_)[xyz]$'").split())
        verifier({'x', 'ref_x', 'pos_x', 'pos_y', 'pos_z'} <= cols and cols <= set(ap.get('champs_retires') or []),
                 f'toute colonne de coordonnées de la base est dans les champs vidés ({sorted(cols - set(ap.get("champs_retires") or []))})')
        # textes venus de l'extérieur : rangés sous « texte_exterieur » (essai_ia_injection.py), toujours protégés
        bx = b.get('texte_exterieur') or {}
        verifier((bx.get('decipede') or {}) == {'lan': '[adresse IP]', 'contact': '[courriel]'} and 'decipede' not in b,
                 f'aperçu : decipede ({bx.get("decipede")})')
        verifier(bx.get('identifier') == 'Base de essai' and 'identifier' not in b and b.get('mountpoint') == 'PRIV1'
                 and b.get('state') == 'active', 'aperçu : nom, état et point de montage gardés')
        al = [a for a in ctx.get('alerts_open') or [] if a.get('key') == 'essai:ia']
        verifier(al and (al[0].get('texte_exterieur') or {}).get('message') == 'Source refusée depuis [adresse IP] ; prévenir [courriel]'
                 and 'message' not in al[0], f'aperçu : message d\'alerte protégé ({al})')
        r = ap.get('retraits') or {}
        verifier(r.get('positions_arrondies') == 3 and r.get('adresses_ip') == 3 and r.get('courriels') == 3
                 and r.get('champs_vides', 0) >= 11, f'aperçu : retraits comptés ({r})')
        verifier(ap.get('contexte_caracteres') == len(json.dumps(ctx, ensure_ascii=False, separators=(',', ':')).encode()),
                 'aperçu : taille du contexte')
        verifier(len(ff.recus) == 0, f'aperçu : rien envoyé au fournisseur ({len(ff.recus)})')
        verifier(q('SELECT count(*) FROM ai_requests') == '0', 'aperçu : rien au journal ai_requests')
        st, ap2 = requete(h.port, 'POST', '/api/v1/ai/apercu', {}, jeton=admin)
        verifier(st == 200 and 'base' not in json.loads(((ap2 or {}).get('corps') or {}).get('messages', [{}])[0].get('content', '')
                                                        .split('\n\n', 1)[1].rsplit('\n\nQuestion', 1)[0]),
                 f'aperçu sans question ni base : résumé seul ({st})')

        print('== 2 bis. Question à la limite de longueur, et adresses accentuées')
        demander = lambda texte, route='apercu': requete(h.port, 'POST', f'/api/v1/ai/{route}', {'question': texte}, jeton=admin)  # noqa: E731
        fin = lambda x: (((x or {}).get('corps') or {}).get('messages') or [{'content': ''}])[0]['content'].rsplit('Question de l\'opérateur : ', 1)[-1]  # noqa: E731
        # l'adresse commence avant le 2000e caractère et finit après : elle est masquée, et la coupe ne tranche pas le masque
        LONGUES = [('a' * 1980 + ' ' + adresse + ' ' * 5 + 'fin', debut) for adresse, debut in
                   (('jean.dupont@exemple.fr', 'jean'), ('192.168.0.12', '192'), ('47.123456, -1.654321', '47.1'))]
        for (texte, debut), masque in zip(LONGUES, ('[courriel]', '[adresse IP]', '[position]')):
            st, x = demander(texte)
            entiere = 'a' * 1980 + f' {masque}     fin'
            verifier(st == 200 and fin(x) == entiere[:2000] and x.get('question_coupee') is (len(entiere) > 2000) and debut not in fin(x),
                     f'aperçu : adresse à cheval sur le 2000e caractère, masquée ({st}, …{fin(x)[1975:]!r})')
            st, x = demander(texte.replace('a' * 1980, 'a' * 1995))
            verifier(st == 200 and fin(x) == 'a' * 1995, f'aperçu : la coupe ne tranche pas un masque ({st}, …{fin(x)[1990:]!r})')
        st, x = demander('hélène.dubois@exemple.fr ou paul@société.fr ?')
        verifier(fin(x) == '[courriel] ou [courriel] ?', f'aperçu : courriels accentués masqués en entier ({fin(x)!r})')
        verifier(len(ff.recus) == 0 and q('SELECT count(*) FROM ai_requests') == '0', 'aperçus : rien envoyé, rien au journal')
        # l'envoi passe par le même code : la même question part et est gardée ainsi
        for texte, debut in LONGUES:
            st, x = demander(texte, 'ask')
            partie = json.loads(ff.recus[-1]['corps'].decode())['messages'][0]['content'].rsplit('Question de l\'opérateur : ', 1)[-1] if ff.recus else ''
            gardee = q('SELECT question FROM ai_requests ORDER BY id DESC LIMIT 1')
            verifier(st == 200 and partie and debut not in partie and len(partie) <= 2000 and gardee == partie.strip(),
                     f'envoi : adresse à cheval sur le 2000e caractère, masquée à l\'envoi et au journal ({st}, …{partie[1975:]!r}, …{gardee[1975:]!r})')
        ff.recus.clear()
        q('DELETE FROM ai_requests')

        print('== 3. Envoi : le fournisseur reçoit ce que montrait l\'aperçu')
        st, rep = requete(h.port, 'POST', '/api/v1/ai/ask', corps, jeton=admin)
        verifier(st == 200 and (rep or {}).get('status') == 'done', f'envoi : 200, répondu ({st}, {rep})')
        verifier(len(ff.recus) == 1, f'envoi : une requête reçue par le fournisseur ({len(ff.recus)})')
        if ff.recus:
            x = ff.recus[0]
            texte = x['corps'].decode()
            sans_interdit(texte, 'requête reçue par le fournisseur')
            verifier(x['chemin'] == '/v1/messages' and x['entetes'].get('x-api-key') == CLE, 'envoi : chemin et clé')
            recu = json.loads(texte)
            verifier(set(recu) == set(c) and recu['model'] == c['model'] and recu['system'] == c['system']
                     and recu['max_tokens'] == c['max_tokens'], 'envoi : modèle, consigne et plafond de l\'aperçu')
            verifier(masquer(recu['messages'][0]['content']) == masquer(contenu),
                     'envoi : message identique à l\'aperçu (heures et âges mis à part)')
        gardee = q("SELECT question FROM ai_requests")
        verifier(gardee == 'Pourquoi PRIV1 coupe-t-elle ? Le relais [adresse IP] ne répond plus, écrire à [courriel]',
                 f'journal : la question gardée est la question protégée, celle qui est partie ({gardee!r})')
        sans_interdit(q("SELECT row_to_json(r)::text FROM ai_requests r"), 'journal ai_requests (ligne entière)')

        montre_est_parti(h, q, ff, admin, lecteur, racine / 'avance')
        q("DELETE FROM users WHERE username = 'op.essai'")

        print('== 5. Page Assistant IA dans Chromium')
        avant = len(ff.recus)
        vus = racine / 'montres.json'
        code = node('test-hub-vigie-ia-apercu.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN, '--montres', str(vus),
                    '--avance', str(racine / 'avance'))
        verifier(code == 0, f'page Assistant IA : avertissement et aperçu, français et anglais (code {code})')
        # la page dit elle-même, pour chaque envoi, le texte qui était à l'écran : c'est ce que le fournisseur a reçu
        montres = json.loads(vus.read_text()) if vus.exists() else []
        recus = [x['corps'].decode() for x in ff.recus[avant:]]
        verifier(len(montres) >= 4 and recus == montres, f'page Assistant IA : reçu, dans l\'ordre, exactement ce qui était affiché ({len(recus)} envois, {len(montres)} affichés)')
    finally:
        code = h.arreter()
        ff.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-ia-') as d:
        jouer(Path(a.c).resolve(), base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai de l\'aperçu de l\'assistant IA : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
