#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Ce qui part chez le fournisseur d'IA (« Demander à l'assistant », docs/hub-c/assistant-ia.md), de
bout en bout : le hub C (assainisseurs) sur une base vide jetable, sur 127.0.0.1, avec un faux
fournisseur d'IA local qui garde chaque requête reçue ; rien ne sort de la machine.

Une base pleine de données personnelles (propriétaire, adresse IP et port de la source, adresse du
VPN, position précise, coordonnées ECEF, ligne de table des sources, identifiant matériel, état RTK
avec coordonnées) et une alerte dont le message porte une adresse IP et un courriel. Puis :

  1. POST /api/v1/ai/apercu : refus sans compte (401), pour un lecteur (403), base invalide (400) ;
     pour un opérateur, l'aperçu montre le corps exact de la requête : aucune donnée personnelle,
     positions arrondies à 0,1°, remplacements comptés, clé d'API jamais montrée ; rien n'est
     envoyé au fournisseur ni écrit au journal ai_requests ;
  2. POST /api/v1/ai/ask : le fournisseur reçoit exactement le corps de l'aperçu (heures et âges du
     résumé mis à part), sans aucune donnée personnelle ; le journal garde la question tapée ;
  3. la page Agents IA dans Chromium (scripts/test-hub-vigie-ia-apercu.cjs), en français et en
     anglais : l'avertissement, le bouton « Voir ce qui sera envoyé », l'aperçu affiché ; le
     fournisseur n'a rien reçu de plus.

Lancé par « make essai-ia-apercu » sous tools/base_jetable.sh.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

RACINE = Path(__file__).resolve().parent.parent.parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
LECTEUR_MDP = 'MotDePasseLecteurFactice-0002'
CLE = 'cle-essai-factice-0123456789'
ECHECS = []
QUESTION = 'Pourquoi PRIV1 coupe-t-elle ? Le relais 192.0.2.44 ne répond plus, écrire à paul@exemple.net'
# Ce qui ne doit jamais partir (ni paraître dans l'aperçu).
INTERDITS = ['203.0.113.9', '10.8.0.5', '198.51.100.23', '192.0.2.44', '192.168.0.12', 'jean.dupont@exemple.fr',
             'paul@exemple.net', 'exemple.fr', 'exemple.net', '47.123456', '-1.654321', '4300000.12', '-120000.34',
             '4600000.56', '4300001', 'cpu-0123abcd', 'STR;PRIV1', CLE]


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


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_ia')
    q = lambda sql: socle.psql(base_url, 'essai_ia', sql)  # noqa: E731
    ff = FauxFournisseur()
    h = socle.Hub(binaire, base_url, 'essai_ia', racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'ANTHROPIC_API_KEY': CLE, 'ANTHROPIC_API_URL': f'http://127.0.0.1:{ff.port}/'})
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
        q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('essai:ia', 'warning', 'caster', 'PRIV1', "
          "'Source refusée depuis 198.51.100.23 ; prévenir jean.dupont@exemple.fr')")
        q("INSERT INTO vpn_peers (mountpoint, address, public_key) VALUES ('PRIV1', '10.8.0.5', 'cle-publique-factice')")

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
        verifier((b.get('decipede') or {}) == {'lan': '[adresse IP]', 'contact': '[courriel]'}, f'aperçu : decipede ({b.get("decipede")})')
        verifier(b.get('identifier') == 'Base de essai' and b.get('mountpoint') == 'PRIV1' and b.get('state') == 'active',
                 'aperçu : nom, état et point de montage gardés')
        al = [a for a in ctx.get('alerts_open') or [] if a.get('key') == 'essai:ia']
        verifier(al and al[0].get('message') == 'Source refusée depuis [adresse IP] ; prévenir [courriel]',
                 f'aperçu : message d\'alerte protégé ({al})')
        r = ap.get('retraits') or {}
        verifier(r.get('positions_arrondies') == 2 and r.get('adresses_ip') == 3 and r.get('courriels') == 3
                 and r.get('champs_vides', 0) >= 11, f'aperçu : retraits comptés ({r})')
        verifier(ap.get('contexte_caracteres') == len(json.dumps(ctx, ensure_ascii=False, separators=(',', ':')).encode()),
                 'aperçu : taille du contexte')
        verifier(len(ff.recus) == 0, f'aperçu : rien envoyé au fournisseur ({len(ff.recus)})')
        verifier(q('SELECT count(*) FROM ai_requests') == '0', 'aperçu : rien au journal ai_requests')
        st, ap2 = requete(h.port, 'POST', '/api/v1/ai/apercu', {}, jeton=admin)
        verifier(st == 200 and 'base' not in json.loads(((ap2 or {}).get('corps') or {}).get('messages', [{}])[0].get('content', '')
                                                        .split('\n\n', 1)[1].rsplit('\n\nQuestion', 1)[0]),
                 f'aperçu sans question ni base : résumé seul ({st})')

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
        verifier(q("SELECT question FROM ai_requests") == QUESTION, 'journal : la question tapée est gardée telle quelle (au hub)')

        print('== 4. Page Agents IA dans Chromium')
        code = node('test-hub-vigie-ia-apercu.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN)
        verifier(code == 0, f'page Agents IA : avertissement et aperçu, français et anglais (code {code})')
        verifier(len(ff.recus) == 1, f'page Agents IA : l\'aperçu n\'a rien envoyé au fournisseur ({len(ff.recus)})')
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
