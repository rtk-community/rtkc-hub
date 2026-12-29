#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Page « Assistant IA » (docs/hub-c/assistant-ia.md) de bout en bout : le hub C (assainisseurs) sur une
base jetable, et deux faux serveurs d'IA sur 127.0.0.1 qui parlent les deux formats d'échange. Rien ne
sort de la machine, aucune vraie clé.

Vérifie : éteint et sans choix d'origine ; interrupteur éteint = aucun appel, même avec une clé ; clé
refusée ou réseau absent ; clé retirée au changement de fournisseur ou d'adresse et jamais envoyée
ailleurs ; redirection non suivie ; IA locale sans clé ; prix inconnu et limite de demandes, pour l'IA
locale aussi, même avec des demandes simultanées ; elle ne compte que les demandes faites à l'IA choisie ;
réponse vide : un échec qui dit pourquoi, mais facturé, donc compté (jetons, coût, limite) ; demande partie
sans réponse lisible (coupure, réponse illisible, délai dit par un relais) : comptée aussi, au coût estimé, et
rien de compté quand rien n'est parti ou que le fournisseur a refusé ; double authentification exigée
(HUB_MFA) pour créer un compte IA, changer le budget (PATCH /api/v1/ai/budget) et pour l'essai de connexion
comme pour l'interrupteur ; clé du serveur (variable et
fichier) ; rôles ; la clé absente des réponses, du journal, des métriques, du
rapport technique, des tables et de la copie de la base.

Lancé par « make essai-ia-reglages » sous tools/base_jetable.sh. La page est aussi essayée (sauf --sans-page) dans Chromium (scripts/test-hub-vigie-assistant-ia.cjs).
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
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_castreg import totp  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

RACINE = Path(__file__).resolve().parent.parent.parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
AUTRE_MDP = 'MotDePasseCompteFactice-0002'
BONNE = 'cle-factice-bonne-0123456789-AB12'
BONNE2 = 'cle-factice-bonne-9876543210-CD34'
MAUVAISE = 'cle-factice-perimee-0123456789-EF56'
SERVEUR = 'cle-factice-bonne-du-serveur-GH78'
CLES = [BONNE, BONNE2, MAUVAISE, SERVEUR]
ECHECS = []
REGL = '/api/v1/ai/reglages'
QUESTION = {'question': 'Quelle base surveiller en premier ?'}
MODELES = {'anthropic': ['claude-opus-5-6', 'claude-sonnet-5-6'], 'openai': ['gpt-4.1', 'gpt-4.1-mini', 'whisper-1'],
           'mistral': ['mistral-large-latest', 'mistral-small-latest'], '': ['llama3.2:3b', 'qwen3:8b', 'nomic-embed-text']}


def verifier(cond, quoi):
    print(('ok    ' + quoi) if cond else ('ÉCHEC ' + quoi))
    if not cond:
        ECHECS.append(quoi)


class FauxIA:
    """Deux formats : /anthropic/v1/… et /v1/messages (Messages), le reste compatible OpenAI."""

    def __init__(self):
        self.recus = []
        self.redirection = None  # adresse où renvoyer
        self.sans_cle = False    # vrai : la clé n'est pas exigée (IA locale)
        self.sans_usage = False
        self.vide = False        # vrai : répond (et facture) sans aucun texte
        self.panne = None        # « coupure » (rien n'est répondu), « illisible » (200, corps qui n'est pas du JSON) ou un statut
        self.revoquee = None
        moi = self

        class H(BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def repondre(self, st, corps, entetes=()):
                rep = json.dumps(corps).encode()
                self.send_response(st)
                for k, v in entetes:
                    self.send_header(k, v)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(rep)))
                self.end_headers()
                self.wfile.write(rep)

            def servir(self):
                n = int(self.headers.get('Content-Length') or 0)
                corps = self.rfile.read(n)
                ent = {k.lower(): v for k, v in self.headers.items()}
                moi.recus.append({'methode': self.command, 'chemin': self.path, 'entetes': ent, 'corps': corps})
                if moi.redirection:
                    return self.repondre(307, {}, [('Location', moi.redirection + self.path.replace('\r', '').replace('\n', ''))])
                if moi.panne and self.command == 'POST':
                    if moi.panne == 'coupure':
                        self.close_connection = True
                        return None
                    corps = b'<html>pas du JSON</html>'
                    self.send_response(200 if moi.panne == 'illisible' else moi.panne)
                    self.send_header('Content-Length', str(len(corps)))
                    self.end_headers()
                    self.wfile.write(corps)
                    return None
                p = self.path.split('?')[0]
                messages = p.endswith('/v1/messages') or p.startswith('/anthropic/') or 'x-api-key' in ent
                cle = ent.get('x-api-key') if messages else (ent.get('authorization') or '').removeprefix('Bearer ')
                if ('bonne' not in (cle or '') or cle == moi.revoquee) and not moi.sans_cle:
                    # un fournisseur maladroit répète la clé dans son message
                    return self.repondre(401, {'error': {'message': f'Incorrect API key provided: {cle}'}})
                m = re.match(r'/(anthropic|openai|mistral)/', p)
                quoi = m.group(1) if m else ('anthropic' if messages else '')
                if self.command == 'GET':
                    return self.repondre(200, {'data': [{'id': i} for i in MODELES[quoi]]})
                modele = json.loads(corps)['model']
                if messages:
                    return self.repondre(200, {'content': [] if moi.vide else [{'type': 'text', 'text': 'Avis fictif.'}],
                                               'model': modele, 'stop_reason': 'max_tokens' if moi.vide else 'end_turn',
                                               'usage': {'input_tokens': 1000, 'output_tokens': 100}})
                rep = {'choices': [{'message': {'role': 'assistant', 'content': '' if moi.vide else 'Avis fictif.'},
                                    'finish_reason': 'length' if moi.vide else 'stop'}], 'model': modele}
                if not moi.sans_usage:
                    rep['usage'] = {'prompt_tokens': 1000, 'completion_tokens': 100}
                return self.repondre(200, rep)

            do_GET = do_POST = servir

            def log_message(self, *a):
                pass

        self.srv = ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        self.url = f'http://127.0.0.1:{self.port}'
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


class Essai:
    def __init__(self, h, ia, b, base_url, db):
        self.h, self.ia, self.b, self.base_url, self.db = h, ia, b, base_url, db
        self.reponses = []

    def q(self, sql):
        return socle.psql(self.base_url, self.db, sql)

    def ouvrir(self, nom='admin', mdp=ADMIN):
        st, js = login(self.h.port, nom, mdp, None)
        verifier(st == 200, f'connexion de « {nom} » ({st})')
        return (js or {}).get('token', '')

    def __call__(self, methode, chemin, corps=None, jeton=None):
        st, js = requete(self.h.port, methode, chemin, corps, jeton=jeton if jeton is not None else self.admin)
        self.reponses.append(json.dumps(js, ensure_ascii=False))
        return st, js or {}

    def reglages(self):
        return self('GET', REGL)[1]

    def regler(self, **k):
        return self('PUT', REGL, {**k, 'revision': self.reglages()['revision']})

    def modifier(self, **k):
        return self('PATCH', REGL, {**k, 'revision': self.reglages()['revision']})


def parcours(e):
    ia, b = e.ia, e.b
    e.admin = e.ouvrir()
    print('== 1. État d\'origine')
    r = e.reglages()
    verifier(r.get('actif') is False and r.get('fournisseur') is None and r.get('manque') == 'fournisseur',
             'd\'origine : éteint, aucune IA choisie')
    verifier([f['id'] for f in r['fournisseurs']] == ['anthropic', 'mistral', 'openai', 'reseau', 'compatible'],
             'fournisseurs : ordre alphabétique, puis réseau, puis autre')
    st, _ = e.modifier(actif=True)
    verifier(st == 409, f'allumer sans rien choisir : 409 ({st})')
    st, _ = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 409 and not ia.recus, 'question sans réglage : 409, aucun appel')
    st, _ = e('POST', '/api/v1/ai/apercu', QUESTION)
    verifier(st == 409, f'aperçu sans IA choisie : 409 ({st})')

    print('== 2. Rôles')
    for nom, role in [('op.essai', 'operator'), ('lec.essai', 'viewer'), ('prop.essai', 'owner')]:
        st, js = e('POST', '/api/v1/users', {'username': nom, 'password': AUTRE_MDP, 'role': role})
        verifier(st == 200, f'compte {role} créé ({st}, {js})')
    op, lec, prop = (e.ouvrir(n, AUTRE_MDP) for n in ('op.essai', 'lec.essai', 'prop.essai'))
    corps = {'fournisseur': 'openai', 'cle': BONNE, 'revision': 1}
    for nom, j in [('sans compte', ''), ('opérateur', op), ('lecteur', lec), ('propriétaire', prop)]:
        attendu = 401 if not j else 403
        for m, c, k in [('PUT', REGL, corps), ('PATCH', REGL, {'actif': True, 'revision': 1}),
                        ('POST', REGL + '/essai', None), ('DELETE', REGL + '/cle', None)]:
            st, _ = e(m, c, k, jeton=j)
            verifier(st == attendu, f'{nom} : {m} {c} refusé ({st})')
    verifier(e('GET', REGL, jeton='')[0] == 401 and e('GET', REGL, jeton=prop)[0] == 403, 'lecture : 401 sans compte, 403 propriétaire')
    verifier(e('GET', REGL, jeton=op)[0] == 200, 'lecture : opérateur 200')
    st, js = e('POST', '/api/v1/agents', {'name': 'essai-ia', 'days': 1})
    jeton_ia = js.get('token', '')
    verifier(st == 200 and jeton_ia.startswith('ai1.'), f'compte IA créé ({st})')
    verifier(e('GET', REGL, jeton=jeton_ia)[0] == 403, 'un compte IA ne lit pas le réglage')
    verifier(not ia.recus, 'aucun refus n\'a appelé un fournisseur')

    print('== 3. Clé refusée, réseau absent, clé acceptée')
    st, js = e.regler(fournisseur='openai', cle=MAUVAISE)
    verifier(st == 200 and js['essai']['code'] == 'cle_refusee' and js['enregistre'] is False, f'clé refusée dite ({js.get("essai")})')
    verifier(e.reglages()['fournisseur'] is None, 'clé refusée : rien d\'enregistré')
    verifier(e.regler(fournisseur='openai')[0] == 400, 'fournisseur sans clé : 400')
    verifier(e.regler(fournisseur='openai', cle='court')[0] == 400, 'clé trop courte : 400')
    verifier(e.regler(fournisseur='google', cle=BONNE)[0] == 400, 'fournisseur hors liste : 400')
    # La base n'admet que les fournisseurs du hub (migration 0201) : essai sans effet, annulé.
    def base_refuse(f):
        try:
            e.q(f"BEGIN; UPDATE ai_reglages SET fournisseur = '{f}'; ROLLBACK")
            return False
        except RuntimeError as x:
            return 'ai_reglages_fournisseur_check' in str(x)
    du_hub = [f['id'] for f in e.reglages()['fournisseurs']]
    verifier(sorted(du_hub) == ['anthropic', 'compatible', 'mistral', 'openai', 'reseau'], f'cinq fournisseurs proposés ({du_hub})')
    verifier(base_refuse('google'), 'la base refuse « google », que le hub ne propose pas')
    verifier(not any(base_refuse(f) for f in du_hub), 'la base admet chaque fournisseur proposé')
    verifier(e.reglages()['fournisseur'] is None, 'essai de la contrainte : rien d\'enregistré')
    st, js = e.regler(fournisseur='openai', cle=f'  {BONNE}\n')
    r = js.get('reglages', {})
    verifier(st == 200 and js['essai']['code'] == 'ok' and js['enregistre'], f'clé acceptée, blancs retirés ({js.get("essai")})')
    verifier([m['id'] for m in js['essai']['modeles']] == ['gpt-4.1', 'gpt-4.1-mini'] and r['modele'] == 'gpt-4.1-mini',
             f'modèles lus, modèle proposé choisi ({r.get("modele")})')
    verifier(r['cle'] == {'presente': True, 'origine': 'page', 'illisible': False, 'fin': 'AB12', 'saisie_le': r['cle']['saisie_le']},
             f'clé : présence, origine et 4 derniers caractères seulement ({r["cle"]})')
    d = ia.recus[-1]
    verifier(d['methode'] == 'GET' and d['chemin'] == '/openai/v1/models' and d['entetes']['authorization'] == 'Bearer ' + BONNE
             and not d['corps'], 'essai : liste des modèles seulement, aucune donnée du hub')
    ro = e('GET', REGL, jeton=op)[1]
    verifier(ro['cle']['fin'] is None and ro['adresse'] is None and ro['hote'], 'opérateur : ni fin de clé ni adresse entière')
    verifier(e('PUT', REGL, {'fournisseur': 'openai', 'cle': BONNE2, 'revision': 1})[0] == 409, 'réglage périmé : 409')

    print('== 4. Interrupteur éteint : aucun appel même avec une clé')
    n = len(ia.recus)
    verifier(r['actif'] is False and r['pret'] is True, 'clé enregistrée : reste éteint, prêt')
    st, _ = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 409 and len(ia.recus) == n, f'question assistant éteint : 409, aucun appel ({st})')
    st, js = e.modifier(actif=True)
    verifier(st == 200 and js['reglages']['actif'] is True, 'allumé')

    print('== 5. Prix inconnu : demandes et jetons, limite')
    r = js['reglages']
    verifier(r['prix'] == {'connu': False} and r['limite']['type'] == 'demandes' and r['limite']['valeur'] == 100,
             f'prix inconnu : limite de 100 demandes ({r["limite"]})')
    st, ap = e('POST', '/api/v1/ai/apercu', QUESTION, jeton=op)
    verifier(st == 200 and ap['fournisseur'] == 'OpenAI' and ap['entetes'].get('authorization') == '(clé enregistrée, jamais montrée)',
             f'aperçu : fournisseur choisi, clé masquée ({ap.get("entetes")})')
    st, js = e('POST', '/api/v1/ai/ask', QUESTION, jeton=op)
    verifier(st == 200 and js['answer'] == 'Avis fictif.' and js['cost_usd'] is None and 'cost_eur' not in js,
             f'réponse, coût inconnu dit comme tel ({st}, {js})')
    d = json.loads(ia.recus[-1]['corps'])
    verifier(ia.recus[-1]['chemin'] == '/openai/v1/chat/completions' and d['max_completion_tokens'] == 8000
             and [m['role'] for m in d['messages']] == ['system', 'user'], 'format compatible : chemin et corps')
    m = e.reglages()['mois']
    verifier(m['demandes'] == 1 and m['jetons_entree'] == 1000 and m['jetons_sortie'] == 100 and m['demandes_sans_prix'] == 1,
             f'mois : demandes et jetons ({m})')
    e.modifier(limite_demandes=1)
    n = len(ia.recus)
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 409 and 'limite du mois atteinte' in json.dumps(js, ensure_ascii=False) and len(ia.recus) == n,
             f'limite atteinte : 409, aucun appel ({js})')
    verifier(e.modifier(limite_demandes=0)[0] == 400, 'limite nulle : 400')
    e.modifier(limite_demandes=2)
    ia.vide = True
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 200 and js['status'] == 'failed' and 'tout dépensé' in js['error'] and 'answer' not in js,
             f'réponse vide : échec, avec sa raison ({st}, {js})')
    m = e.reglages()['mois']
    verifier(m['demandes'] == 2 and m['jetons_entree'] == 2000 and m['jetons_sortie'] == 200,
             f'réponse vide : comptée dans le mois avec ses jetons, le fournisseur l\'a facturée ({m})')
    n = len(ia.recus)
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 409 and 'limite du mois atteinte : 2 demandes sur 2' in json.dumps(js, ensure_ascii=False) and len(ia.recus) == n,
             f'réponse vide : elle use la limite du mois, aucun appel de plus ({st}, {js})')
    ia.vide = False
    e.modifier(limite_demandes=100)

    print('== 6. Clé devenue mauvaise : message sans la clé')
    st, js = e.regler(fournisseur='openai', cle=BONNE2)
    verifier(js['reglages']['actif'] is True and js['reglages']['cle']['fin'] == 'CD34', 'nouvelle clé du même fournisseur : reste allumé')
    ia.revoquee = BONNE2
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    texte = json.dumps(js, ensure_ascii=False)
    verifier(st == 200 and js['status'] == 'failed' and '[clé]' in texte and BONNE2 not in texte, f'clé révoquée : dit, clé répétée par le fournisseur masquée ({js})')
    st, js = e('POST', REGL + '/essai')
    verifier(js['essai']['code'] == 'cle_refusee', 'essai du réglage enregistré : clé refusée')
    ia.revoquee = None

    print('== 7. Changer de fournisseur retire la clé')
    verifier(e.regler(fournisseur='mistral')[0] == 400, 'autre fournisseur sans nouvelle clé : 400')
    st, js = e.regler(fournisseur='compatible', adresse=ia.url + '/v1', cle=BONNE)
    verifier(js['enregistre'] and js['reglages']['actif'] is False and js['reglages']['modele'] is None,
             'autre fournisseur : éteint, aucun modèle deviné')
    n = len(b.recus)
    st, _ = e.regler(fournisseur='compatible', adresse=b.url + '/v1')
    verifier(st == 400 and len(b.recus) == n, 'autre adresse sans nouvelle clé : 400, l\'ancienne clé n\'y est pas envoyée')
    b.sans_cle = True
    st, js = e.regler(fournisseur='reseau', adresse=b.url)
    r = js['reglages']
    verifier(js['enregistre'] and r['cle']['presente'] is False and r['cle']['origine'] == 'aucune', 'IA du réseau : sans clé, l\'ancienne a disparu')
    verifier(all('authorization' not in x['entetes'] and 'x-api-key' not in x['entetes'] for x in b.recus),
             'la seconde adresse n\'a jamais reçu la clé de la première')
    verifier(e.q('SELECT cle_scellee IS NULL FROM ai_reglages') == 't', 'la clé scellée n\'est plus en base')

    print('== 8. IA du réseau')
    verifier(r['adresse'] == b.url + '/v1' and r['local'] is True and r['en_clair'] is True, f'adresse complétée, réseau local ({r["adresse"]})')
    verifier(r['modele'] is None and [m['id'] for m in js['essai']['modeles']] == ['llama3.2:3b', 'qwen3:8b'],
             'liste lue, aucun modèle deviné')
    verifier(e.modifier(actif=True)[0] == 409, 'allumer sans modèle : 409')
    st, js = e.modifier(modele='llama3.2:3b', actif=True)
    verifier(st == 200 and js['reglages']['limite'] == {'type': 'demandes', 'valeur': 100, 'par_demande': js['reglages']['limite']['par_demande']}
             and js['reglages']['prix'] == {'connu': False}, f'modèle choisi, allumé : sans prix, 100 demandes par mois d\'origine ({js["reglages"]["limite"]})')
    b.sans_usage = True
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 200 and js['cost_usd'] == 0 and b.recus[-1]['chemin'] == '/v1/chat/completions', f'réponse locale, coût nul ({js})')
    # la limite ne compte que les demandes faites à cette IA : celles d'avant, à un autre fournisseur, n'y sont pas
    mois = e.reglages()['mois']
    faites = mois['demandes_ia']
    verifier(faites == 1 and mois['demandes'] > 1, f'mois : 1 demande à l\'IA du réseau, {mois["demandes"]} à toutes les IA ({mois})')
    e.modifier(limite_demandes=2)
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 200 and js.get('status') == 'done', f'limite de 2, {mois["demandes"]} demandes déjà faites ailleurs : la 2e à cette IA passe ({st}, {js})')
    faites = e.reglages()['mois']['demandes_ia']
    st, js = e.modifier(limite_demandes=faites)
    verifier(st == 200 and js['reglages']['limite']['valeur'] == faites, f'IA du réseau : limite réglable ({js["reglages"]["limite"]})')
    n = len(b.recus)
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 409 and f'limite du mois atteinte : {faites} demandes sur {faites}' in json.dumps(js, ensure_ascii=False) and len(b.recus) == n,
             f'IA du réseau : limite atteinte, 409, aucun appel ({st}, {js})')
    e.modifier(limite_demandes=faites + 1)
    rendus = []
    fils = [threading.Thread(target=lambda: rendus.append(e('POST', '/api/v1/ai/ask', QUESTION)[0])) for _ in range(6)]
    for f in fils:
        f.start()
    for f in fils:
        f.join()
    verifier(sorted(rendus) == [200] + [409] * 5 and len(b.recus) == n + 1 and e.reglages()['mois']['demandes_ia'] == faites + 1,
             f'IA du réseau : 6 demandes à la fois, une seule place : une seule part ({rendus}, {len(b.recus) - n} appel)')
    verifier(e.modifier(limite_demandes=0)[0] == 400 and e.modifier(limite_demandes=100)[0] == 200, 'IA du réseau : limite nulle refusée, 100 remise')
    b.sans_usage = False
    sans_issue(e, b)
    b.redirection = ia.url
    n = len(ia.recus)
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(js['status'] == 'failed' and '307' in json.dumps(js) and len(ia.recus) == n, f'redirection : non suivie ({st}, {js})')
    st, js = e('POST', REGL + '/essai')
    verifier(js['essai']['code'] == 'reponse_illisible' and len(ia.recus) == n, 'essai redirigé : non suivi')
    b.redirection = None
    for adr, raison in [('http://169.254.169.254/v1', 'interdite'), ('http://8.8.8.8/v1', 'publique'), ('http://postgres:5432', 'forme'),
                        ('http://localhost:80', 'interdite'), ('', 'vide')]:
        st, js = e.regler(fournisseur='reseau', adresse=adr)
        verifier(js.get('essai', {}).get('code') == 'adresse_refusee' and js['essai']['raison'] == raison and not js['enregistre'],
                 f'adresse refusée : « {adr} » ({js.get("essai")})')
    verifier(e.reglages()['adresse'] == b.url + '/v1', 'adresse refusée : l\'ancien réglage est gardé')
    ferme = socle.port_libre()
    st, js = e.regler(fournisseur='reseau', adresse=f'http://127.0.0.1:{ferme}')
    verifier(js['essai']['code'] == 'injoignable' and js['enregistre'], f'machine éteinte : dit, réglage gardé ({js["essai"]})')

    print('== 9. Format Messages et prix connu')
    st, js = e.regler(fournisseur='anthropic', cle=BONNE)
    verifier(js['essai']['code'] == 'ok' and js['reglages']['modele'] == 'claude-sonnet-5-6', f'modèle proposé ({js["reglages"]["modele"]})')
    r = e.modifier(actif=True)[1]['reglages']
    verifier(r['prix'].get('connu') and r['prix']['devise'] == 'USD' and r['prix']['source'].startswith('https://') and r['limite']['valeur'] == 20,
             f'prix connu avec sa source, plafond 20 $ ({r["prix"]})')
    avant = r['mois']['cout']
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 200 and abs(js['cost_usd'] - 0.003) < 1e-9, f'coût calculé d\'après les jetons : 0,003 $ ({js.get("cost_usd")})')
    x = ia.recus[-1]
    verifier(x['chemin'] == '/anthropic/v1/messages' and x['entetes'].get('x-api-key') == BONNE and 'authorization' not in x['entetes'],
             'format Messages : chemin et en-tête')
    verifier(abs(e.reglages()['mois']['cout'] - avant - 0.003) < 1e-9, 'dépense du mois à jour')
    ia.vide = True
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    ia.vide = False
    verifier(st == 200 and js['status'] == 'failed' and 'tout dépensé' in js['error'] and js.get('input_tokens') == 1000
             and abs((js.get('cost_usd') or 0) - 0.003) < 1e-9, f'réponse vide : échec, avec son coût ({st}, {js})')
    verifier(abs(e.reglages()['mois']['cout'] - avant - 0.006) < 1e-9, 'réponse vide : son coût est dans la dépense du mois')
    # partie sans réponse : le coût estimé au pire (8000 jetons de sortie) reste compté dans la dépense
    ia.panne = 'coupure'
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    ia.panne = None
    d = e.reglages()['mois']['cout'] - avant - 0.006
    ligne = e('GET', '/api/v1/ai/requests')[1]['requests'][0]
    verifier(st == 200 and js.get('counted') is True and 0.05 < d < 1 and abs(ligne['cost_usd'] - d) < 1e-9 and ligne.get('outcome_unknown') is True,
             f'partie sans réponse : le coût estimé reste dans la dépense du mois ({d:.4f} $, {js})')
    e.modifier(plafond=round(e.reglages()['mois']['cout'] + 0.01, 6))
    n = len(ia.recus)
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 409 and 'budget mensuel' in json.dumps(js, ensure_ascii=False) and len(ia.recus) == n, f'… et use le plafond : 409, aucun appel ({st})')
    e.modifier(plafond=0)
    n = len(ia.recus)
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 409 and 'budget mensuel' in json.dumps(js, ensure_ascii=False) and len(ia.recus) == n, 'plafond nul : 409, aucun appel')
    e.modifier(plafond=20)
    st, js = e('GET', '/api/v1/ai/requests')
    verifier(js['requests'][-1].get('provider') is None and any(x.get('provider') == 'reseau' for x in js['requests']),
             'journal : fournisseur de chaque demande')

    print('== 10. Clé illisible, clé retirée')
    scellee = e.q('SELECT cle_scellee FROM ai_reglages')
    e.q("UPDATE ai_reglages SET cle_scellee = 'v1:AAAA'")
    r = e.reglages()
    verifier(r['cle']['illisible'] and r['manque'] == 'cle_illisible', 'autre secret du serveur : clé illisible, dit')
    n = len(ia.recus)
    verifier(e('POST', '/api/v1/ai/ask', QUESTION)[0] == 409 and len(ia.recus) == n, 'clé illisible : aucun appel')
    e.q(f"UPDATE ai_reglages SET cle_scellee = '{scellee}'")
    st, js = e('DELETE', REGL + '/cle')
    verifier(st == 200 and js['reglages']['actif'] is False and js['reglages']['cle']['presente'] is False
             and e.q('SELECT cle_scellee IS NULL FROM ai_reglages') == 't', 'clé retirée : effacée et assistant éteint')
    verifier(e('DELETE', REGL + '/cle')[0] == 409, 'retirer deux fois : 409')
    e.regler(fournisseur='openai', cle=BONNE)

    print('== 11. La clé n\'est nulle part')
    st, met = e('GET', '/metrics')
    st2, rap = e('GET', '/api/v1/host/technical-report')
    e('GET', '/api/v1/moderation-log')
    verifier(st2 == 200, f'rapport technique lu ({st2})')
    copie = socle.copie_base(e.base_url, e.db)
    for cle in CLES:
        verifier(not any(cle in t for t in e.reponses), f'réponses de l\'API : clé …{cle[-4:]} absente ({len(e.reponses)} réponses)')
        verifier(cle not in copie, f'copie de la base : clé …{cle[-4:]} absente')
        verifier(cle not in e.h.texte(), f'journal du hub : clé …{cle[-4:]} absente')


def sans_issue(e, b):
    """IA du réseau (limite en nombre) : partie sans réponse lisible, une demande compte ; jamais partie, ou
    refusée par l'autre bout, elle ne compte pas."""
    print('== 8 bis. Demande partie sans réponse lisible')
    demandes = lambda: e.reglages()['mois']['demandes_ia']  # noqa: E731
    for quoi, panne in (('coupure sans réponse', 'coupure'), ('réponse illisible', 'illisible'), ('délai dépassé dit par un relais', 504)):
        faites, n = demandes(), len(b.recus)
        e.modifier(limite_demandes=faites + 1)
        b.panne = panne
        st, js = e('POST', '/api/v1/ai/ask', QUESTION)
        verifier(st == 200 and js.get('status') == 'failed' and js.get('counted') is True and demandes() == faites + 1 and len(b.recus) == n + 1,
                 f'{quoi} : échec, et la demande compte ({st}, {js}, {faites} → {demandes()})')
        st, js = e('POST', '/api/v1/ai/ask', QUESTION)
        verifier(st == 409 and 'limite du mois atteinte' in json.dumps(js, ensure_ascii=False) and len(b.recus) == n + 1,
                 f'{quoi} : la suivante est refusée, aucun appel ({st}, {js})')
    ligne = next(x for x in e('GET', '/api/v1/ai/requests')[1]['requests'] if x['status'] == 'failed')
    verifier(ligne.get('outcome_unknown') is True and ligne['input_tokens'] is None, f'journal : résultat inconnu, dit comme tel ({ligne})')
    e.modifier(limite_demandes=100)
    faites = demandes()
    for quoi, statut in (('erreur dite par l\'IA (500)', 500), ('trop de demandes (429)', 429), ('clé refusée (401)', 401)):
        b.panne = statut
        st, js = e('POST', '/api/v1/ai/ask', QUESTION)
        verifier(st == 200 and js.get('status') == 'failed' and js.get('counted') is False and demandes() == faites, f'{quoi} : ne compte pas ({st}, {js})')
    b.panne = None
    adresse = e.q('SELECT adresse FROM ai_reglages')
    e.q(f"UPDATE ai_reglages SET adresse = 'http://127.0.0.1:{socle.port_libre()}/v1'")
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    e.q(f"UPDATE ai_reglages SET adresse = '{adresse}'")
    verifier(st == 200 and js.get('status') == 'failed' and js.get('counted') is False and demandes() == faites,
             f'machine éteinte, rien n\'est parti : ne compte pas ({st}, {js})')


def cle_du_serveur(e, ia, fichier):
    quoi = 'fichier' if fichier else 'variable'
    print(f'== 12. Clé déjà posée sur le serveur ({quoi})')
    e.admin = e.ouvrir()
    r = e.reglages()
    verifier(r['actif'] and r['pret'] and r['fournisseur'] == 'anthropic' and r['cle']['origine'] == 'serveur' and r['cle']['fin'] is None,
             f'elle marche sans rien régler, son origine est dite ({r["cle"]})')
    st, js = e('POST', '/api/v1/ai/ask', QUESTION)
    verifier(st == 200 and ia.recus[-1]['chemin'] == '/v1/messages' and ia.recus[-1]['entetes']['x-api-key'] == SERVEUR,
             f'question avec la clé du serveur ({st})')
    verifier(json.loads(ia.recus[-1]['corps'])['max_tokens'] == 2000, 'plafond de sortie inchangé')
    if fichier:
        verifier(r['limite']['type'] == 'montant' and r['prix']['devise'] == 'EUR' and abs(js['cost_eur'] - 0.0045) < 1e-9,
                 f'prix du serveur : euros ({js})')
        bu, rapports = e('GET', '/api/v1/ai/budget')[1], "SELECT COALESCE(sum(count), 0) FROM error_reports WHERE origin = 'hub'"
        avant = e.q(rapports)
        ia.vide = True
        st, js = e('POST', '/api/v1/ai/ask', QUESTION)
        ia.vide = False
        verifier(st == 200 and js['status'] == 'failed' and 'tout dépensé' in js['error'] and abs(js.get('cost_eur', 0) - 0.0045) < 1e-9,
                 f'réponse vide avec la clé du serveur : échec, raison et coût ({st}, {js})')
        b2 = e('GET', '/api/v1/ai/budget')[1]
        verifier(b2['requests_month'] == bu['requests_month'] + 1 and abs(b2['spent_month_eur'] - bu['spent_month_eur'] - 0.0045) < 1e-9,
                 f'réponse vide : comptée par GET /api/v1/ai/budget ({bu["requests_month"]} → {b2["requests_month"]})')
        # budget en euros : chaque valeur changée est inscrite au journal de modération
        st, js = e('PATCH', '/api/v1/ai/budget', {'monthly_eur': 30, 'model': 'claude-sonnet-5-6'})
        lignes = e.q("SELECT string_agg(target || '=' || (details->>'value'), ',' ORDER BY id) FROM moderation_log WHERE action = 'ai_budget'")
        verifier(st == 200 and js['budget']['monthly_eur'] == 30 and lignes == 'monthly_eur=30,model=claude-sonnet-5-6',
                 f'budget changé : inscrit au journal de modération ({st}, {lignes!r})')
        time.sleep(1)
        verifier(e.q(rapports) == avant, 'réponse vide : pas une erreur du hub (aucun rapport d\'erreur de plus)')
    else:
        verifier(r['prix'].get('devise') == 'USD' and js['cost_usd'] == 0.003, f'aucun prix sur le serveur : prix public connu ({js})')
        st, bu = e('GET', '/api/v1/ai/budget')
        verifier(bu['price_in_eur_per_mtok'] is None, 'budget : aucun prix de repli inventé')
    verifier(e('DELETE', REGL + '/cle')[0] == 409, 'la clé du serveur ne se retire pas ici')
    st, js = e.modifier(actif=False)
    n = len(ia.recus)
    verifier(st == 200 and not js['reglages']['actif'] and e('POST', '/api/v1/ai/ask', QUESTION)[0] == 409 and len(ia.recus) == n,
             'éteinte sur la page : aucun appel, malgré la clé du serveur')
    st, js = e.regler(fournisseur='anthropic', modele='claude-opus-5-6')
    verifier(js['enregistre'] and js['reglages']['cle']['origine'] == 'serveur' and js['reglages']['modele'] == 'claude-opus-5-6',
             'modèle changé avec la clé du serveur')
    st, js = e.regler(fournisseur='anthropic', cle=BONNE)
    verifier(js['reglages']['cle']['origine'] == 'page' and ia.recus[-1]['chemin'].startswith('/anthropic/v1/models')
             and ia.recus[-1]['entetes']['x-api-key'] == BONNE, 'clé de la page : passe avant, vers l\'adresse figée')
    st, js = e('DELETE', REGL + '/cle')
    verifier(js['reglages']['cle']['origine'] == 'serveur' and not js['reglages']['actif'], 'clé de la page retirée : retour à celle du serveur, éteint')
    n = len(ia.recus)
    e.regler(fournisseur='openai', cle=BONNE2)
    verifier(all(x['entetes'].get('authorization') != 'Bearer ' + SERVEUR for x in ia.recus[n:]), 'la clé du serveur ne part jamais ailleurs')
    for cle in CLES:
        verifier(cle not in e.h.texte() and not any(cle in t for t in e.reponses), f'clé …{cle[-4:]} : ni journal ni réponse')


def page(e, b, captures, *options):
    if not shutil.which('node'):
        verifier(False, 'node absent')
        return
    # alerte à acquitter, proposée puis approuvée sur la page
    e.q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES "
        "('essai:acquitter', 'critical', 'surveillance', 'ESSAIIA', 'ESSAIIA : plus de données') ON CONFLICT DO NOTHING")
    r = subprocess.run(['node', str(RACINE / 'scripts' / 'test-hub-vigie-assistant-ia.cjs'), '--hub', f'http://127.0.0.1:{e.h.port}',
                        '--mdp', ADMIN, '--local', b.url, '--base', 'ESSAIIA', *(['--captures', captures] if captures else []), *options],
                       cwd=RACINE, timeout=900, env={**os.environ, 'TZ': 'UTC'})
    verifier(r.returncode == 0, f'page dans Chromium (code {r.returncode})')


def double_authentification(e, b, avec_page, captures):
    """HUB_MFA=required : créer un compte IA et essayer la connexion demandent la double authentification,
    comme l'interrupteur. Le réglage est posé en base : l'administrateur ne peut pas encore l'enregistrer."""
    print('== 13. Double authentification exigée')
    e.admin = e.ouvrir()
    b.sans_cle = True
    e.q(f"UPDATE ai_reglages SET fournisseur = 'reseau', adresse = '{b.url}/v1', modele = 'llama3.2:3b'")
    r = e.reglages()
    verifier(r['pret'] is True and r['actif'] is False, f'IA du réseau réglée, éteinte ({r["manque"]})')
    essai = ('POST', REGL + '/essai', None)
    compte = ('POST', '/api/v1/agents', {'name': 'agent-essai', 'expires_days': 1})
    comptes = lambda: int(e.q('SELECT (SELECT count(*) FROM ai_agents) + (SELECT count(*) FROM users)'))  # la fiche et son compte
    avant, budget = comptes(), e.q('SELECT row_to_json(b)::text FROM ai_budget b')
    for nom, (m, c, k) in [('interrupteur (témoin)', ('PATCH', REGL, {'actif': True, 'revision': r['revision']})), ('essai de connexion', essai),
                           ('création d\'un compte IA', compte),
                           ('modèle et plafonds par le budget', ('PATCH', '/api/v1/ai/budget', {'monthly_eur': 10000, 'per_request_max_eur': 100, 'model': 'modele-inconnu'}))]:
        st, js = e(m, c, k)
        verifier(st == 403 and js.get('code') == 'mfa_enrolment_required' and 'double authentification' in json.dumps(js, ensure_ascii=False),
                 f'{nom} sans double authentification : 403 mfa_enrolment_required ({st}, {js})')
    verifier(not b.recus, f'essai refusé : le fournisseur n\'a rien reçu ({len(b.recus)} appel)')
    verifier(e.q('SELECT row_to_json(b)::text FROM ai_budget b') == budget and e.q("SELECT count(*) FROM moderation_log WHERE action = 'ai_budget'") == '0',
             'budget refusé : rien n\'a changé en base')
    verifier(comptes() == avant and not any('"ai1.' in x for x in e.reponses), 'compte IA refusé : aucun compte en base, aucun jeton rendu')
    if avec_page:
        page(e, b, captures, '--sans-2fa', '1')
        verifier(not b.recus and comptes() == avant and e.reglages()['actif'] is False, 'depuis la page non plus : aucun appel, aucun compte, assistant éteint')
    st, js = e('POST', '/api/v1/auth/totp/setup', {'password': ADMIN})
    st2, js2 = e('POST', '/api/v1/auth/totp/enable', {'code': totp(js.get('secret', ''))})
    verifier(st == 200 and st2 == 200, f'double authentification activée ({st}, {st2})')
    if js2.get('token'):
        e.admin = js2['token']
    st, js = e(*essai)
    verifier(st == 200 and js['essai']['code'] == 'ok' and len(b.recus) == 1, f'essai de connexion avec double authentification : 200 ({st}, {js})')
    st, js = e(*compte)
    verifier(st == 200 and js.get('token', '').startswith('ai1.') and comptes() == avant + 2, f'compte IA créé avec double authentification ({st})')
    st, js = e('PATCH', '/api/v1/ai/budget', {'monthly_eur': 25})
    verifier(st == 200 and js['budget']['monthly_eur'] == 25, f'budget changé avec double authentification ({st})')
    st, js = e.modifier(actif=True)
    verifier(st == 200 and js['reglages']['actif'] is True, f'interrupteur avec double authentification : allumé ({st})')


def navigateur(captures):
    def jouer(e, ia, b):
        print('== Page « Assistant IA » dans Chromium')
        b.sans_cle = True
        e.q("INSERT INTO bases (mountpoint, origin, state) VALUES ('ESSAIIA', 'local', 'active')")
        page(e, b, captures)
        for cle in CLES:
            verifier(cle not in e.h.texte(), f'journal après la page : clé …{cle[-4:]} absente')
    return jouer


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--sans-page', action='store_true')
    ap.add_argument('--captures', help='dossier où écrire les captures')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    debut = time.time()
    with tempfile.TemporaryDirectory(prefix='essai-ia-regl-') as d:
        d = Path(d)
        (d / 'cle').write_text(SERVEUR + '\n')
        cas = [('essai_ia_regl', {}, lambda e, ia: parcours(e)),
               ('essai_ia_srv', {'ANTHROPIC_API_KEY': SERVEUR}, lambda e, ia: cle_du_serveur(e, ia, False)),
               ('essai_ia_fic', {'ANTHROPIC_API_KEY_FILE': str(d / 'cle'), 'AI_PRICE_IN_EUR_PER_MTOK': '3',
                                 'AI_PRICE_OUT_EUR_PER_MTOK': '15'}, lambda e, ia: cle_du_serveur(e, ia, True)),
               ('essai_ia_mfa', {'HUB_MFA': 'required'}, lambda e, ia: double_authentification(e, e.b, not a.sans_page, a.captures))]
        if not a.sans_page:
            cas.append(('essai_ia_page', {}, lambda e, ia: navigateur(a.captures)(e, ia, e.b)))
        for db, extra, suite in cas:
            ia, b = FauxIA(), FauxIA()
            socle.psql(base_url, 'postgres', f'CREATE DATABASE {db}')
            h = socle.Hub(Path(a.c).resolve(), base_url, db, d / db,
                          {'ADMIN_PASSWORD': ADMIN, 'MH_IA_ESSAI_BASE': ia.url, 'ANTHROPIC_API_URL': ia.url, **extra})
            try:
                verifier(h.attendre(), 'le hub démarre')
                e = Essai(h, ia, b, base_url, db)
                suite(e, ia)
            finally:
                code = h.arreter()
                ia.arreter()
                b.arreter()
            verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
            socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    echecs = ECHECS + socle.ECHECS
    print(f'essai de la page Assistant IA : {"OK" if not echecs else str(len(echecs)) + " échec(s)"} en {time.time() - debut:.0f} s')
    for x in echecs:
        print('  - ' + x)
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
