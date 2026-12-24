#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai du DNS dynamique du hub C (src/routes_dns_repartition.c, src/dns_repartition.c,
src/dns_fournisseur.c), propre au hub C. Note de conception : docs/conception/dns-repartition-secours.md.

Lance le hub C sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, avec un FAUX
FOURNISSEUR DNS sur 127.0.0.1 qui imite Cloudflare et OVH (aucun accès à un vrai fournisseur ni à un
vrai DNS, jamais). Les formes d'API imitées viennent de la connaissance de l'auteur : NON VÉRIFIÉES
contre le vrai fournisseur. L'adresse du faux fournisseur n'est réglable que dans le binaire d'essai
(MH_DNS_ESSAI_BASE, compilé avec -DMH_DNS_ESSAI). L'accès du coffre est marqué « vérifié » directement
en base : la vraie vérification en lecture seule appelle le vrai fournisseur et n'est pas jouée ici.

Vérifie :
  - droits (401, 403 propriétaire, lecture par l'opérateur, écriture et cycle réservés à l'administrateur) ;
  - TOUT ÉTEINT PAR DÉFAUT : fonction éteinte, mode « à blanc », aucun groupe ; fonction éteinte = ZÉRO requête ;
  - réglages refusés (champ inconnu, bornes, adresse, nom hors zone, accès ou sonde inconnus) : rien n'est gardé ;
  - MODE À BLANC = ZÉRO requête vers le fournisseur et ZÉRO écriture (prouvé côté faux fournisseur), mais le
    calcul est fait et journalisé (hystérésis, retrait, retour, un changement par intervalle) ;
  - passage à « actif » : confirmation explicite ET accès vérifié, sinon refusé ;
  - actif : état d'origine sauvegardé AVANT le premier changement, ÉCRITURE DE LA DIFFÉRENCE SEULEMENT
    (un retrait = une suppression ; un retour = une création ; rien à faire = aucune requête), TTL réglé ;
  - garde-fous : tous en panne = dernier état gardé, aucune écriture, jamais de liste vide ;
  - erreurs du fournisseur (refus, JSON mal formé, réponse trop grande, jeton refusé, coupure en cours de plan) :
    aucune écriture inventée, journal, reprise au cycle suivant ;
  - retour arrière (état d'origine rétabli à l'identique, groupe suspendu), reprise ;
  - retour au défaut d'un champ, journal (qui, quand, ancienne et nouvelle valeur), purge du journal ;
  - OVH : signature, création, suppression, rafraîchissement de la zone ;
  - aucun secret (jeton du coffre) dans une réponse, la base (réglages, état, journal) ou le journal du hub.
  - corrections du mode actif (D1 à D5, M2 à M7) : origine sauvegardée = nom, accès et fournisseur figés ;
    « blanc » -> « actif » sans éteindre ; partage pondéré interrompu nettoyé ; rafraîchissement OVH refait ;
    échéance (fournisseur lent, serveur DNS muet), verrou jamais attendu (409) ; réserve étrangère ; heure OVH.

Le hub joint le faux fournisseur par son NOM (« fournisseur.invalid »), résolu par un FAUX serveur DNS UDP sur
127.0.0.1 (MH_DNS_ESSAI_RESOLVEUR, binaire d'essai seulement) ; --sans-resolveur garde l'adresse IP (anciens
binaires).

  tools/base_jetable.sh python3 -I tools/essai_dns_repartition.py --c build/mh-backoffice-san
"""
import argparse
import hashlib
import http.server
import json
import os
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0
# FAUX jetons d'essai, inventés : jamais de vrais.
FAUX_JETON = 'essai-jeton-dns-9Kd3Qw8LzR2mX7vB'
OVH_AVANCE = 86400 * 365 + 1234     # le faux OVH a son horloge en avance d'un an (M4)
FAUX_OVH = {'application_key': 'essai-ak-3dQ9', 'application_secret': 'essai-as-Pq7Lm2Xv', 'consumer_key': 'essai-ck-8Zr4'}


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


sorties = []


def appel(port, methode, chemin, jeton=None, corps=None):
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            donnees, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        donnees, statut = e.read(), e.code
    sorties.append(donnees.decode('utf-8', 'replace'))
    try:
        return statut, json.loads(donnees)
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
    return json.dumps(v, ensure_ascii=False)[:600] if v is not None else ''


class Faux:
    """Faux fournisseur DNS (Cloudflare et OVH) sur 127.0.0.1 seulement."""

    def __init__(self):
        self.verrou = threading.Lock()
        self.requetes = []   # (méthode, chemin avec requête)
        self.cf = {'zid': 'a1b2c3d4e5f60718293a4b5c6d7e8f90', 'zone': 'exemple.org', 'recs': {}, 'n': 0,
                   'aid': 'acc0123456789abcdef0123456789abc', 'pools': {}, 'lbs': {}, 'np': 0, 'conflit_lb': False}
        self.ovh = {'zone': 'exemple.net', 'recs': {}, 'n': 100, 'refresh': 0, 'refresh_echecs': 0}
        self.mode = None         # None, 'http500', 'json', 'enorme', 'jeton'
        self.ecritures_permises = None   # nombre d'écritures acceptées avant de répondre 500
        self.signatures_fausses = 0
        self.tenir = None        # threading.Event : écriture faite, réponse retenue jusqu'à set() (essai_dns_verite.py)
        self.ecrit = threading.Event()   # une écriture vient d'être faite avec `tenir`
        self.perdre_reponses = 0 # écritures appliquées dont la réponse est perdue (essai_dns_verite.py)
        self.lenteur = 0.0       # secondes d'attente avant chaque réponse (fournisseur lent)
        self.hote = '127.0.0.1'  # nom sous lequel le hub joint le faux fournisseur (signature OVH)

    def ecritures(self):
        return [r for r in self.requetes if r[0] != 'GET']

    def demarrer(self):
        srv = self

        class H(http.server.BaseHTTPRequestHandler):
            def rendre(self, statut, corps):
                if srv.tenir is not None and self.command != 'GET':
                    srv.ecrit.set()
                    srv.tenir.wait(60)
                if srv.perdre_reponses > 0 and self.command != 'GET':   # écriture faite, réponse jamais rendue
                    srv.perdre_reponses -= 1
                    self.close_connection = True
                    return
                data = corps if isinstance(corps, bytes) else json.dumps(corps).encode()
                self.send_response(statut)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def traiter(self):
                n = int(self.headers.get('Content-Length') or 0)
                brut = self.rfile.read(n) if n else b''
                try:
                    corps = json.loads(brut) if brut else None
                except ValueError:
                    corps = None
                u = urllib.parse.urlsplit(self.path)
                q = urllib.parse.parse_qs(u.query)
                self.arrivee = time.time()      # heure de réception (avant l'attente du fournisseur lent)
                if srv.lenteur:
                    time.sleep(srv.lenteur)
                with srv.verrou:
                    srv.requetes.append((self.command, self.path))
                    try:
                        self.router(u.path, q, corps, brut)
                    except (BrokenPipeError, ConnectionResetError):
                        pass

            do_GET = do_POST = do_PUT = do_PATCH = do_DELETE = traiter  # noqa: N815

            def ecriture_permise(self):
                if srv.ecritures_permises is None:
                    return True
                if srv.ecritures_permises <= 0:
                    return False
                srv.ecritures_permises -= 1
                return True

            def router(self, chemin, q, corps, brut):
                p = chemin.strip('/').split('/')
                if p[0] in ('zones', 'accounts'):
                    if self.headers.get('Authorization') != f'Bearer {FAUX_JETON}' or srv.mode == 'jeton':
                        return self.rendre(403, {'success': False})
                    return self.cloudflare(p, q, corps)
                return self.ovh_route(p, q, corps, brut)

            def anormal(self):
                """Réponses hostiles : renvoie True si la requête est traitée ici."""
                if srv.mode == 'http500':
                    self.rendre(500, {'success': False, 'errors': ['secret du fournisseur : ne doit jamais être rendu']})
                    return True
                if srv.mode == 'json':
                    self.rendre(200, b'{"success": tru')
                    return True
                if srv.mode == 'enorme':
                    self.rendre(200, b'{"success":true,"result":[],"pad":"' + b'x' * 200000 + b'"}')
                    return True
                return False

            def cloudflare(self, p, q, corps):
                cf = srv.cf
                if len(p) == 1:      # GET /zones?name=
                    if self.command == 'GET' and q.get('name') == [cf['zone']]:
                        return self.rendre(200, {'success': True, 'result': [{'id': cf['zid'], 'name': cf['zone'],
                                                                              'status': 'active',
                                                                              'account': {'id': cf['aid'], 'name': 'essai'}}],
                                                 'result_info': {'total_count': 1, 'page': 1}})
                    return self.rendre(200, {'success': True, 'result': [], 'result_info': {'total_count': 0}})
                if p[0] == 'accounts' or (len(p) >= 3 and p[2] == 'load_balancers'):
                    return self.cloudflare_lb(p, q, corps)
                if p[1] != cf['zid'] or p[2] != 'dns_records':
                    return self.rendre(404, {'success': False})
                if self.anormal():
                    return
                if self.command == 'GET':
                    nom = q.get('name', [''])[0]
                    rows = [dict(r) for r in cf['recs'].values() if r['name'] == nom]
                    return self.rendre(200, {'success': True, 'result': rows, 'result_info': {'total_pages': 1}})
                if not self.ecriture_permise():
                    return self.rendre(500, {'success': False})
                if self.command == 'POST' and len(p) == 3:
                    cf['n'] += 1
                    rid = f'rec{cf["n"]:04d}'
                    cf['recs'][rid] = {'id': rid, 'type': corps['type'], 'name': corps['name'],
                                       'content': corps['content'], 'ttl': corps['ttl'], 'proxied': corps.get('proxied', False)}
                    return self.rendre(200, {'success': True, 'result': cf['recs'][rid]})
                if len(p) == 4 and p[3] in cf['recs']:
                    if self.command == 'PATCH':
                        cf['recs'][p[3]].update({k: v for k, v in corps.items() if k == 'ttl'})
                        return self.rendre(200, {'success': True, 'result': cf['recs'][p[3]]})
                    if self.command == 'DELETE':
                        del cf['recs'][p[3]]
                        return self.rendre(200, {'success': True, 'result': {'id': p[3]}})
                return self.rendre(404, {'success': False})

            def cloudflare_lb(self, p, q, corps):
                """Réserves (pools) du compte et équilibreurs de la zone : forme inventée, NON vérifiée."""
                cf = srv.cf
                if self.anormal():
                    return
                if p[0] == 'accounts':
                    if len(p) < 4 or p[1] != cf['aid'] or p[2:4] != ['load_balancers', 'pools']:
                        return self.rendre(404, {'success': False})
                    table, pid = cf['pools'], (p[4] if len(p) == 5 else None)
                else:
                    if p[1] != cf['zid'] or len(p) > 4:
                        return self.rendre(404, {'success': False})
                    table, pid = cf['lbs'], (p[3] if len(p) == 4 else None)
                if self.command == 'GET' and pid is None:
                    return self.rendre(200, {'success': True, 'result': [dict(x) for x in table.values()],
                                             'result_info': {'total_pages': 1}})
                if not self.ecriture_permise():
                    return self.rendre(500, {'success': False})

                def poids_ok(origins):
                    return (isinstance(origins, list) and origins and all(isinstance(o.get('weight'), (int, float)) for o in origins)
                            and abs(sum(o['weight'] for o in origins) - 1.0) < 0.011)

                if self.command == 'POST' and pid is None:
                    nom = corps.get('name')
                    if any(x['name'] == nom for x in table.values()):
                        return self.rendre(400, {'success': False, 'errors': ['nom déjà pris']})
                    if p[0] == 'accounts':
                        if not poids_ok(corps.get('origins')):
                            return self.rendre(400, {'success': False, 'errors': ['poids']})
                        cf['np'] += 1
                        nouveau = {'id': f'pool{cf["np"]:04d}', 'name': nom, 'enabled': True, 'origins': corps['origins'],
                                   'minimum_origins': corps.get('minimum_origins')}
                        if 'description' in corps:
                            nouveau['description'] = corps['description']
                    else:
                        if cf['conflit_lb'] and any(r['name'] == nom for r in cf['recs'].values()):
                            return self.rendre(409, {'success': False, 'errors': ['un enregistrement DNS existe déjà']})
                        if not corps.get('default_pools') or corps['default_pools'][0] not in cf['pools']:
                            return self.rendre(400, {'success': False, 'errors': ['réserve inconnue']})
                        cf['np'] += 1
                        nouveau = {'id': f'lb{cf["np"]:04d}', 'name': nom, 'default_pools': corps['default_pools'],
                                   'fallback_pool': corps.get('fallback_pool'), 'ttl': corps.get('ttl'),
                                   'proxied': corps.get('proxied')}
                    table[nouveau['id']] = nouveau
                    return self.rendre(200, {'success': True, 'result': dict(nouveau)})
                if pid in table:
                    if self.command == 'PATCH':
                        if p[0] == 'accounts' and 'origins' in corps:
                            if not poids_ok(corps['origins']):
                                return self.rendre(400, {'success': False, 'errors': ['poids']})
                            table[pid]['origins'] = corps['origins']
                        if 'ttl' in corps:
                            table[pid]['ttl'] = corps['ttl']
                        return self.rendre(200, {'success': True, 'result': dict(table[pid])})
                    if self.command == 'DELETE':
                        if p[0] == 'accounts' and any(pid in lb['default_pools'] for lb in cf['lbs'].values()):
                            return self.rendre(400, {'success': False, 'errors': ['réserve utilisée']})
                        del table[pid]
                        return self.rendre(200, {'success': True, 'result': {'id': pid}})
                return self.rendre(404, {'success': False})

            def ovh_route(self, p, q, corps, brut):
                ov = srv.ovh
                # horloge du faux OVH : très en avance sur celle du hub ; l'horodatage signé doit suivre cette horloge
                # (écart lu sur /auth/time puis ajouté à l'heure locale à CHAQUE requête), à une seconde près
                maintenant = int(self.arrivee) + OVH_AVANCE
                if p == ['auth', 'time']:
                    return self.rendre(200, maintenant)
                # signature : $1$ + sha1(secret+ck+méthode+url complète+corps+horodatage)
                url = f'http://{srv.hote}:{srv.port}{self.path}'
                ts = self.headers.get('X-Ovh-Timestamp') or ''
                att = '$1$' + hashlib.sha1('+'.join([FAUX_OVH['application_secret'], FAUX_OVH['consumer_key'], self.command,
                                                      url, brut.decode(), ts]).encode()).hexdigest()
                if (self.headers.get('X-Ovh-Signature') != att or self.headers.get('X-Ovh-Application') != FAUX_OVH['application_key']
                        or self.headers.get('X-Ovh-Consumer') != FAUX_OVH['consumer_key']
                        or not ts.isdigit() or abs(int(ts) - maintenant) > 1):
                    srv.signatures_fausses += 1
                    return self.rendre(403, {'message': 'signature'})
                if p[:3] != ['domain', 'zone', ov['zone']]:
                    return self.rendre(404, {})
                if p[3:] == ['refresh']:
                    if ov['refresh_echecs'] > 0:      # rafraîchissement refusé (essai D4)
                        ov['refresh_echecs'] -= 1
                        return self.rendre(500, {})
                    ov['refresh'] += 1
                    return self.rendre(200, b'')
                if p[3:] == ['record'] and self.command == 'GET':
                    if self.anormal():
                        return
                    ft, sd = q.get('fieldType', [''])[0], q.get('subDomain', [''])[0]
                    return self.rendre(200, [r['id'] for r in ov['recs'].values() if r['fieldType'] == ft and r['subDomain'] == sd])
                if not self.ecriture_permise() and self.command != 'GET':
                    return self.rendre(500, {})
                if p[3:] == ['record'] and self.command == 'POST':
                    ov['n'] += 1
                    ov['recs'][ov['n']] = {'id': ov['n'], 'fieldType': corps['fieldType'], 'subDomain': corps['subDomain'],
                                           'target': corps['target'], 'ttl': corps['ttl'], 'zone': ov['zone']}
                    return self.rendre(200, ov['recs'][ov['n']])
                if len(p) == 5 and p[3] == 'record' and int(p[4]) in ov['recs']:
                    rid = int(p[4])
                    if self.command == 'GET':
                        return self.rendre(200, ov['recs'][rid])
                    if self.command == 'PUT':
                        ov['recs'][rid].update({k: v for k, v in corps.items() if k == 'ttl'})
                        return self.rendre(200, b'')
                    if self.command == 'DELETE':
                        del ov['recs'][rid]
                        return self.rendre(200, b'')
                return self.rendre(404, {})

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()

    def cf_contenus(self):
        return sorted((r['content'], r['ttl']) for r in self.cf['recs'].values())

    def cf_parts(self):
        """Parts du poids de chaque origine de la réserve du hub, en pourcents (adresse -> part)."""
        out = {}
        for pl in self.cf['pools'].values():
            for o in pl['origins']:
                out[o['address']] = round(o['weight'] * 100)
        return out

    def ovh_contenus(self):
        return sorted((r['target'], r['ttl']) for r in self.ovh['recs'].values())

    def cf_ajouter(self, contenu, ttl, nom='ntrip.exemple.org'):
        self.cf['n'] += 1
        rid = f'orig{self.cf["n"]:04d}'
        self.cf['recs'][rid] = {'id': rid, 'type': 'A', 'name': nom, 'content': contenu, 'ttl': ttl, 'proxied': False}


class FauxDns:
    """Faux serveur DNS (UDP, 127.0.0.1) : « fournisseur.invalid » -> 127.0.0.1 (A), rien en AAAA, NXDOMAIN pour le
    reste. `muet` : ne répond plus (la résolution du nom du fournisseur doit alors tomber sous l'échéance)."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(('127.0.0.1', 0))
        self.port = self.sock.getsockname()[1]
        self.muet = False
        self.questions = 0
        threading.Thread(target=self.boucle, daemon=True).start()

    def boucle(self):
        while True:
            try:
                data, adr = self.sock.recvfrom(512)
            except OSError:
                return
            self.questions += 1
            if self.muet or len(data) < 12:
                continue
            i, labels = 12, []
            while i < len(data) and data[i] != 0:
                n = data[i]
                labels.append(data[i + 1:i + 1 + n].decode('ascii', 'replace').lower())
                i += 1 + n
            if i + 5 > len(data):
                continue
            qtype = int.from_bytes(data[i + 1:i + 3], 'big')
            ok = '.'.join(labels) == 'fournisseur.invalid'
            an = b''
            if ok and qtype == 1:
                an = b'\xc0\x0c' + bytes([0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 127, 0, 0, 1])
            tete = data[:2] + bytes([0x81, 0x80 | (0 if ok else 3), 0, 1, 0, 1 if an else 0, 0, 0, 0, 0])
            try:
                self.sock.sendto(tete + data[12:i + 5] + an, adr)
            except OSError:
                return

    def arreter(self):
        self.sock.close()


def essais(args, st, racine):
    faux = Faux()
    faux.demarrer()
    faux_dns = None
    if args.sans_resolveur:
        # binaires d'avant l'échéance (évaluation rouge/vert) : adresse IP directe, pas de résolution
        st['env_extra'] = {'MH_DNS_ESSAI_BASE': f'http://127.0.0.1:{faux.port}'}
    else:
        # le hub joint le faux fournisseur PAR SON NOM, résolu par un faux serveur DNS local (jamais un vrai DNS)
        faux_dns = FauxDns()
        faux.hote = 'fournisseur.invalid'
        st['env_extra'] = {'MH_DNS_ESSAI_BASE': f'http://fournisseur.invalid:{faux.port}',
                           'MH_DNS_ESSAI_RESOLVEUR': f'127.0.0.1:{faux_dns.port}'}
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    hub = banc.Hub('c-dns-repartition', Path(args.c).resolve(), env, port, racine)
    pg = st['pg_port']
    secrets_vus = [st['admin_password'], FAUX_JETON] + list(FAUX_OVH.values())
    R = '/api/v1/dns/repartition/settings'
    S = '/api/v1/dns/repartition/status'
    C = '/api/v1/dns/repartition/cycle'
    J = '/api/v1/dns/repartition/journal'
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role, nom in (('operator', 'essai-operateur'), ('owner', 'essai-proprio')):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            jetons[nom] = connexion(port, nom, mdp)
        op, proprio = jetons['essai-operateur'], jetons['essai-proprio']
        debut_sorties = len(sorties)    # la création des comptes d'essai rend leur mot de passe : hors sujet
        admin_id = int(psql(pg, "SELECT id FROM users WHERE username = 'admin'"))

        # accès du coffre (créés par la vraie route, scellés), puis marqués « vérifiés » directement en base
        s, v = appel(port, 'POST', '/api/v1/dns-credentials', admin,
                     {'provider': 'cloudflare', 'zone': 'exemple.org', 'credentials': {'api_token': FAUX_JETON}})
        acces_cf = v['id'] if s == 200 else ''
        s2, v2 = appel(port, 'POST', '/api/v1/dns-credentials', admin,
                       {'provider': 'ovh', 'zone': 'exemple.net', 'credentials': FAUX_OVH})
        acces_ovh = v2['id'] if s2 == 200 else ''
        verifier('accès du coffre créés (jeton scellé)', s == 200 and s2 == 200, f'{s} {s2}')
        s3, v3 = appel(port, 'POST', '/api/v1/dns-credentials', admin,
                       {'provider': 'cloudflare', 'zone': 'autre.org', 'credentials': {'api_token': FAUX_JETON}})
        acces_non_verifie = v3['id'] if s3 == 200 else ''
        # un accès de plus sur la même zone que le groupe, chez un autre fournisseur (un seul accès par fournisseur et
        # par zone) : changement de fournisseur refusé plus bas
        s5, v5 = appel(port, 'POST', '/api/v1/dns-credentials', admin,
                       {'provider': 'ovh', 'zone': 'exemple.org', 'credentials': FAUX_OVH})
        acces_ovh_org = v5['id'] if s5 == 200 else ''
        verifier('accès OVH sur la zone Cloudflare créé', s5 == 200, f'{s5}')

        def verifier_acces(*ids):
            for i in ids:
                psql(pg, f"UPDATE dns_credentials SET check_result = 'read_access_verified', checked_at = now() WHERE id = '{i}'")

        for i, nom in enumerate(('s1', 's2', 's3', 'o1', 'o2')):
            psql(pg, f"INSERT INTO service_probes (name, mountpoint, state, state_since, last_at, interval_s)"
                     f" VALUES ('sonde-{nom}', 'MP{i}', 'ok', now(), now(), 60)")

        def sonde(nom, etat):
            psql(pg, f"UPDATE service_probes SET state = '{etat}', last_at = now() WHERE name = 'sonde-{nom}'")

        def libre(groupe='ntrip'):
            """Fait « passer » l'intervalle minimal : le dernier changement est reculé (essai seulement)."""
            psql(pg, f"UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{{dernier_changement}}', '1') WHERE groupe = '{groupe}'")

        def recent(groupe='ntrip'):
            """Le dernier changement date de maintenant : l'intervalle minimal court (essai seulement)."""
            psql(pg, "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{dernier_changement}',"
                     f" to_jsonb(floor(extract(epoch FROM now()))::bigint)) WHERE groupe = '{groupe}'")

        def cycle(groupe=None):
            return appel(port, 'POST', C, admin, {'groupe': groupe} if groupe else {})

        def cycles(n, groupe='ntrip'):
            r = None
            for _ in range(n):
                s, r = cycle(groupe)
            return r

        def g(r, groupe='ntrip'):
            return next((x for x in (r or {}).get('groupes', []) if x.get('groupe') == groupe), {})

        def regler(corps):
            return appel(port, 'PUT', R, admin, corps)

        def groupe_cf(**kw):
            d = {'id': 'ntrip', 'acces': acces_cf, 'nom': 'ntrip.exemple.org', 'serveurs': [
                {'nom': 'a', 'adresse': '192.0.2.1', 'sonde': 'sonde-s1', 'poids': 100},
                {'nom': 'b', 'adresse': '192.0.2.2', 'sonde': 'sonde-s2', 'poids': 100},
                {'nom': 'c', 'adresse': '192.0.2.3', 'sonde': 'sonde-s3', 'poids': 100}],
                 'intervalle_s': 30, 'cycles_retrait': 3, 'cycles_retour': 2}
            d.update(kw)
            return d

        def n_journal(genre, groupe=None):
            w = f" AND groupe = '{groupe}'" if groupe else ''
            return int(psql(pg, f"SELECT count(*) FROM dns_repartition_journal WHERE genre = '{genre}'{w}"))

        print('Droits')
        for methode, chemin, corps in (('GET', R, None), ('PUT', R, {'allume': False}), ('GET', S, None), ('POST', C, {}),
                                       ('GET', J, None)):
            s, _ = appel(port, methode, chemin, None, corps)
            verifier(f'{methode} {chemin} sans compte : 401', s == 401, str(s))
        for methode, chemin, corps in (('GET', R, None), ('GET', S, None), ('PUT', R, {'allume': False}), ('POST', C, {}),
                                       ('GET', J, None)):
            s, _ = appel(port, methode, chemin, proprio, corps)
            verifier(f'{methode} {chemin} propriétaire de bases : 403', s == 403, str(s))
        s, _ = appel(port, 'PUT', R, op, {'allume': True})
        verifier("PUT réglages par l'opérateur : 403", s == 403, str(s))
        s, _ = appel(port, 'POST', C, op, {})
        verifier("cycle par l'opérateur : 403", s == 403, str(s))
        s, _ = appel(port, 'GET', J, op)
        verifier("journal par l'opérateur : 403", s == 403, str(s))
        s, _ = appel(port, 'GET', R, op)
        verifier("lecture des réglages par l'opérateur : 200", s == 200, str(s))
        s, _ = appel(port, 'GET', S, op)
        verifier("lecture de l'état par l'opérateur : 200", s == 200, str(s))

        print('Tout éteint par défaut')
        s, v = appel(port, 'GET', R, admin)
        verifier('éteint, à blanc, aucun groupe', s == 200 and v['settings']['allume'] is False
                 and v['settings']['mode'] == 'blanc' and v['settings']['groupes'] == [] and v['unreadable'] is False,
                 message(v))
        verifier('bornes, défauts et aide rendus (rien de figé dans la page)',
                 s == 200 and v['bounds']['ttl_s'] == [30, 86400] and v['defaults']['intervalle_s'] == 120
                 and v['defaults']['degrade_pct'] == 25 and 'mode' in v['help']
                 and {c['id'] for c in v['credentials']} >= {acces_cf, acces_ovh}
                 and all(c['read_access_verified'] is False for c in v['credentials']), message(v))
        s, v = cycle()
        verifier('fonction éteinte : le cycle ne fait rien', s == 200 and v['allume'] is False and v['groupes'] == [], message(v))
        verifier('fonction éteinte : ZÉRO requête au fournisseur', len(faux.requetes) == 0, str(faux.requetes))
        verifier('aucun journal, aucun état', int(psql(pg, 'SELECT count(*) FROM dns_repartition_journal')) == 0
                 and int(psql(pg, 'SELECT count(*) FROM dns_repartition_etat')) == 0)

        print('Réglages refusés')
        mauvais = [
            ('champ inconnu', {'x': 1}), ('mode inconnu', {'mode': 'autre'}), ('journal_jours 0', {'journal_jours': 0}),
            ('journal_jours 183', {'journal_jours': 183}),
            ('ttl 29', {'groupes': [groupe_cf(ttl_s=29)]}), ('ttl 86401', {'groupes': [groupe_cf(ttl_s=86401)]}),
            ('intervalle 29', {'groupes': [groupe_cf(intervalle_s=29)]}),
            ('sains_min 4 > 3 serveurs', {'groupes': [groupe_cf(sains_min=4)]}),
            ('degrade_pct 101', {'groupes': [groupe_cf(degrade_pct=101)]}),
            ('adresse illisible', {'groupes': [groupe_cf(serveurs=[{'nom': 'a', 'adresse': 'pas-une-ip', 'sonde': 'sonde-s1'}])]}),
            ('adresse 0.0.0.0', {'groupes': [groupe_cf(serveurs=[{'nom': 'a', 'adresse': '0.0.0.0', 'sonde': 'sonde-s1'}])]}),
            ('serveurs en double', {'groupes': [groupe_cf(serveurs=[
                {'nom': 'a', 'adresse': '192.0.2.1', 'sonde': 'sonde-s1'}, {'nom': 'a', 'adresse': '192.0.2.2', 'sonde': 'sonde-s2'}])]}),
            ('accès inconnu', {'groupes': [groupe_cf(acces='dns_nexistepas')]}),
            ('nom hors zone', {'groupes': [groupe_cf(nom='ntrip.autre.net')]}),
            ('sonde inconnue', {'groupes': [groupe_cf(serveurs=[{'nom': 'a', 'adresse': '192.0.2.1', 'sonde': 'sonde-inconnue'}])]}),
            ('9 groupes', {'groupes': [{'id': f'g{i}'} for i in range(9)]}),
            ('défaut sur champ inconnu', {'defauts': [{'champ': 'nimportequoi'}]}),
            ('défaut de groupe sans groupe', {'defauts': [{'champ': 'ttl_s'}]}),
        ]
        for nom, corps in mauvais:
            s, v = regler(corps)
            verifier(f'refusé : {nom}', s == 400, f'{s} {message(v)}')
        verifier('rien de gardé ni journalisé après les refus', int(psql(pg, "SELECT count(*) FROM settings WHERE key = 'dns:repartition'")) == 0
                 and int(psql(pg, 'SELECT count(*) FROM dns_repartition_journal')) == 0)
        verifier('mode « actif » sans groupe : refusé', regler({'mode': 'actif', 'confirmation': 'ecrire chez le fournisseur'})[0] == 409)

        print('Mode à blanc : calcule, journalise, ne contacte jamais le fournisseur')
        s, v = regler({'groupes': [groupe_cf()]})
        verifier('groupe réglé (fonction toujours éteinte)', s == 200 and v['settings']['allume'] is False
                 and len(v['settings']['groupes']) == 1 and v['settings']['groupes'][0]['ttl_s'] == 60
                 and v['settings']['groupes'][0]['degrade_pct'] == 25, message(v))
        verifier('journal des réglages : qui, quand, nouvelle valeur',
                 int(psql(pg, f"SELECT count(*) FROM dns_repartition_journal WHERE genre = 'reglage' AND acteur = {admin_id}"
                              " AND at > now() - interval '1 minute'")) >= 1)
        s, v = cycle()
        verifier('toujours éteint : cycle sans effet, zéro requête', v['groupes'] == [] and len(faux.requetes) == 0)
        s, v = regler({'allume': True})
        verifier('allumé en mode à blanc', s == 200 and v['settings']['allume'] is True and v['settings']['mode'] == 'blanc', message(v))
        r = cycle()[1]
        verifier('premier cycle à blanc : « écrire » décidé, liste complète, rien d\'écrit',
                 g(r)['decision'] == 'ecrire' and g(r)['mode'] == 'blanc' and len(g(r)['voulue']) == 3 and g(r)['ecrit'] is False,
                 message(r))
        verifier('journal « blanc »', n_journal('blanc') == 1)
        r = cycle()[1]
        verifier('deuxième cycle : rien à changer', g(r)['decision'] == 'rien', message(r))
        sonde('s2', 'down')
        r1 = cycle()[1]
        r2 = cycle()[1]
        verifier('hystérésis : 2 cycles en panne ne retirent pas le serveur', g(r1)['decision'] == 'rien' and g(r2)['decision'] == 'rien')
        sonde('s2', 'ok')
        cycle()
        sonde('s2', 'down')
        cycle()
        verifier('un cycle bon entre deux remet le décompte à zéro', g(cycle()[1])['decision'] == 'rien')
        libre()
        r = cycle()[1]
        verifier('3 cycles concordants + intervalle : retrait décidé (à blanc), 2 serveurs restent',
                 g(r)['decision'] == 'ecrire' and [x['serveur'] for x in g(r)['voulue']] == ['a', 'c'], message(r))
        sonde('s1', 'down')
        recent()
        cycles(3)
        r = cycle()[1]
        verifier('un changement par intervalle : le retrait suivant attend', g(r)['decision'] == 'attente' and g(r)['reste_s'] > 0, message(r))
        verifier('alerte de retrait au journal', n_journal('alerte') >= 2)
        s, v = appel(port, 'GET', S, op)
        gs = v['groupes'][0]
        verifier("état : serveurs, publié, attente, pas d'origine", s == 200 and gs['origine_sauvegardee'] is False
                 and {x['nom']: x['retenu'] for x in gs['serveurs']} == {'a': 'panne', 'b': 'panne', 'c': 'ok'}
                 and [x['serveur'] for x in gs['publie']] == ['a', 'c'], message(v))
        # tous en panne : on garde, on n'écrit rien
        sonde('s3', 'down')
        cycles(4)
        r = cycle()[1]
        verifier('tous en panne : dernier état gardé, jamais de liste vide', g(r)['decision'] == 'garde' and g(r)['tous_en_panne'] is True
                 and g(r)['voulue'] == [], message(r))
        verifier('alerte « tous en panne » ouverte', int(psql(pg, "SELECT count(*) FROM alerts WHERE key = 'dns-repartition:ntrip:tous-en-panne'")) >= 1)
        verifier('MODE À BLANC : ZÉRO requête et ZÉRO écriture chez le fournisseur', len(faux.requetes) == 0 and len(faux.ecritures()) == 0,
                 str(faux.requetes[:5]))
        for n in ('s1', 's2', 's3'):
            sonde(n, 'ok')

        print('Retours au défaut et journal')
        s, v = regler({'groupes': [groupe_cf(ttl_s=120)]})
        verifier('ttl réglé à 120', s == 200 and v['settings']['groupes'][0]['ttl_s'] == 120, message(v))
        s, v = regler({'defauts': [{'groupe': 'ntrip', 'champ': 'ttl_s'}]})
        verifier('« revenir au défaut » : ttl 60', s == 200 and v['settings']['groupes'][0]['ttl_s'] == 60, message(v))
        j = appel(port, 'GET', J + '?limit=50', admin)[1]['journal']
        d = [x for x in j if x['genre'] == 'defaut']
        verifier('journal du retour au défaut : qui, quand, ancienne et nouvelle valeur',
                 len(d) == 1 and d[0]['acteur'] == admin_id and d[0]['at'] and d[0]['ancien'] == {'ttl_s': 120}
                 and d[0]['nouveau'] == {'ttl_s': 60} and d[0]['groupe'] == 'ntrip', message(d))
        r = [x for x in j if x['genre'] == 'reglage' and x['nouveau'] == {'ttl_s': 120}]
        verifier('journal du réglage : ancienne valeur 60, nouvelle 120', len(r) == 1 and r[0]['ancien'] == {'ttl_s': 60}, message(r))
        verifier('journal : limit hors bornes refusé', appel(port, 'GET', J + '?limit=0', admin)[0] == 400
                 and appel(port, 'GET', J + '?limit=501', admin)[0] == 400)
        s, v = regler({'journal_jours': 1})
        psql(pg, "INSERT INTO dns_repartition_journal (at, genre, detail) VALUES (now() - interval '3 days', 'cycle', 'ancien')")
        regler({'journal_jours': 1})
        verifier('purge : une ligne plus vieille que la durée réglée disparaît',
                 int(psql(pg, "SELECT count(*) FROM dns_repartition_journal WHERE detail = 'ancien'")) == 0)
        regler({'journal_jours': 90})
        n_blanc = n_journal('blanc')

        print('Passage à « actif »')
        regler({'allume': False})
        psql(pg, 'DELETE FROM dns_repartition_etat')     # départ à neuf : aucune mesure retenue
        s, v = regler({'mode': 'actif'})
        verifier('actif sans confirmation : 400', s == 400, f'{s} {message(v)}')
        s, v = regler({'mode': 'actif', 'confirmation': 'oui'})
        verifier('actif avec une mauvaise confirmation : 400', s == 400)
        s, v = regler({'mode': 'actif', 'confirmation': 'ecrire chez le fournisseur'})
        verifier('actif sans accès vérifié en lecture seule : 409', s == 409, f'{s} {message(v)}')
        verifier('toujours à blanc après les refus', appel(port, 'GET', R, admin)[1]['settings']['mode'] == 'blanc')
        verifier_acces(acces_cf, acces_ovh)
        s, v = regler({'groupes': [groupe_cf(acces=acces_non_verifie, nom='ntrip.autre.org')]})
        verifier('groupe sur un accès non vérifié accepté en blanc', s == 200, message(v))
        s, v = regler({'mode': 'actif', 'confirmation': 'ecrire chez le fournisseur'})
        verifier("actif refusé tant qu'un groupe a un accès non vérifié : 409", s == 409, f'{s} {message(v)}')
        regler({'groupes': [groupe_cf()]})
        # état de départ chez le faux fournisseur : un enregistrement étranger, TTL 300
        faux.cf_ajouter('192.0.2.99', 300)
        faux.cf_ajouter('2001:db8::99', 300)
        faux.cf['recs'][list(faux.cf['recs'])[1]]['type'] = 'AAAA'
        faux.cf_ajouter('198.51.100.7', 120, nom='autre.exemple.org')     # un autre nom : à ne jamais toucher
        origine = faux.cf_contenus()
        s, v = regler({'mode': 'actif', 'confirmation': 'ecrire chez le fournisseur', 'allume': True})
        verifier('actif, accès vérifié, confirmation : accepté', s == 200 and v['settings']['mode'] == 'actif'
                 and v['settings']['allume'] is True, f'{s} {message(v)}')
        verifier("passage à actif journalisé (ancienne valeur « blanc »)",
                 int(psql(pg, "SELECT count(*) FROM dns_repartition_journal WHERE genre = 'reglage' AND nouveau = '{\"mode\": \"actif\"}'::jsonb"
                              " AND ancien = '{\"mode\": \"blanc\"}'::jsonb")) == 1)
        verifier('toujours zéro requête : aucun cycle lancé', len(faux.requetes) == 0)

        print('Actif : différence seulement, origine sauvegardée avant tout changement')
        avant = len(faux.requetes)
        r = cycle()[1]
        verifier('premier cycle actif : écrit', g(r)['decision'] == 'ecrire' and g(r)['ecrit'] is True and 'erreur' not in g(r), message(r))
        ops = g(r).get('operations', [])
        verifier('plan : 3 créations puis 2 suppressions (créer avant de supprimer)',
                 [o['op'] for o in ops] == ['creer'] * 3 + ['supprimer'] * 2, message(ops))
        verifier('enregistrements chez le fournisseur : les 3 adresses, TTL 60, rien d\'autre',
                 faux.cf_contenus() == sorted([('192.0.2.1', 60), ('192.0.2.2', 60), ('192.0.2.3', 60), ('198.51.100.7', 120)]),
                 str(faux.cf_contenus()))
        verifier("l'autre nom du fournisseur n'a jamais été touché",
                 any(r_['content'] == '198.51.100.7' and r_['ttl'] == 120 for r_ in faux.cf['recs'].values()))
        orig_db = json.loads(psql(pg, "SELECT original::text FROM dns_repartition_etat WHERE groupe = 'ntrip'"))
        verifier("état d'origine sauvegardé (type, adresse, TTL), sans identifiant ni secret",
                 sorted((o['contenu'], o['ttl']) for o in orig_db) == [('192.0.2.99', 300), ('2001:db8::99', 300)]
                 and all(set(o) == {'type', 'contenu', 'ttl'} for o in orig_db), message(orig_db))
        verifier('journal « ecriture » avec ancienne et nouvelle valeur', n_journal('ecriture') == 1)
        n = len(faux.requetes)
        r = cycle()[1]
        verifier('deuxième cycle : rien à changer, ZÉRO requête au fournisseur', g(r)['decision'] == 'rien' and len(faux.requetes) == n,
                 message(r))
        # un retrait = une suppression
        sonde('s2', 'down')
        cycles(3)
        libre()
        n = len(faux.requetes)
        r = cycle()[1]
        nouvelles = faux.requetes[n:]
        verifier("retrait d'un serveur : UNE suppression, aucune création",
                 g(r)['decision'] == 'ecrire' and [o['op'] for o in g(r)['operations']] == ['supprimer']
                 and [m for m, _ in nouvelles if m != 'GET'] == ['DELETE'], message(nouvelles))
        verifier('chez le fournisseur : 2 adresses', sorted(c for c, _ in faux.cf_contenus() if c != '198.51.100.7') == ['192.0.2.1', '192.0.2.3'])
        # retour : une création
        sonde('s2', 'ok')
        cycles(2)
        libre()
        n = len(faux.requetes)
        r = cycle()[1]
        nouvelles = faux.requetes[n:]
        verifier("retour d'un serveur : UNE création, aucune suppression", [m for m, _ in nouvelles if m != 'GET'] == ['POST']
                 and g(r)['decision'] == 'ecrire', message(nouvelles))
        # TTL réglé : la différence est un changement de TTL seulement
        libre()
        regler({'groupes': [groupe_cf(ttl_s=90)]})
        libre()
        n = len(faux.requetes)
        r = cycle()[1]
        verifier('ttl changé dans les réglages : seulement des changements de TTL chez le fournisseur',
                 [o['op'] for o in g(r)['operations']] == ['ttl'] * 3 and all(t == 90 for c, t in faux.cf_contenus() if c != '198.51.100.7')
                 and sorted(m for m, _ in faux.requetes[n:] if m != 'GET') == ['PATCH'] * 3, message(r))
        # intervalle
        sonde('s3', 'down')
        recent()
        w = len(faux.ecritures())
        cycles(3)
        r = cycle()[1]
        n = len(faux.requetes)
        verifier("un changement par intervalle : le retrait suivant n'écrit rien", g(r)['decision'] == 'attente'
                 and len(faux.ecritures()) == w, message(r))
        verifier('… et ne fait aucune requête', len(faux.requetes) == n)
        sonde('s3', 'ok')
        cycles(3)

        print("Garde-fous : jamais de liste vide ; tous en panne = garder")
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'down')
        libre()
        cycles(3)
        n = len(faux.requetes)
        w = len(faux.ecritures())
        r = cycle()[1]
        verifier('tous en panne : décision « garde », aucune requête, aucune écriture', g(r)['decision'] == 'garde'
                 and len(faux.requetes) == n and len(faux.ecritures()) == w, message(r))
        verifier("l'enregistrement n'est jamais vide chez le fournisseur", len([1 for c, _ in faux.cf_contenus() if c != '198.51.100.7']) >= 1)
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'ok')
        cycles(3)

        print('Erreurs et réponses hostiles du fournisseur')
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'ok')
        for _ in range(4):               # retour de tous les serveurs : liste complète publiée
            libre()
            cycles(3)
        r = cycle()[1]
        verifier('départ propre : 3 adresses publiées', len([1 for c, _ in faux.cf_contenus() if c != '198.51.100.7']) == 3,
                 f'{faux.cf_contenus()} {message(r)}')
        sonde('s1', 'down')
        recent()
        cycles(3)

        def essai_mode(mode, attendu, nom):
            libre()
            faux.mode = mode
            w = len(faux.ecritures())
            r = cycle()[1]
            faux.mode = None
            ok = g(r).get('erreur') == attendu and len(faux.ecritures()) == w and g(r)['ecrit'] is False
            verifier(f'{nom} : erreur « {attendu} », aucune écriture, rien d\'inventé', ok, message(r))
            return r

        essai_mode('http500', 'provider_refused', 'fournisseur en erreur 500')
        verifier("le texte d'erreur du fournisseur n'est rendu nulle part", not any('secret du fournisseur' in x for x in sorties))
        essai_mode('json', 'invalid_response', 'JSON mal formé')
        essai_mode('enorme', 'response_too_large', 'réponse de 200 Kio')
        essai_mode('jeton', 'provider_refused', 'jeton refusé')
        verifier('échecs journalisés', n_journal('ecriture') >= 5 and int(psql(pg, "SELECT count(*) FROM dns_repartition_journal"
                                                                                  " WHERE genre = 'ecriture' AND detail LIKE 'échec : %'")) >= 4)
        verifier('alerte d\'échec d\'écriture ouverte', int(psql(pg, "SELECT count(*) FROM alerts WHERE key = 'dns-repartition:ntrip:ecriture'")) >= 1)
        # coupure en cours de plan : une opération passe, la suivante échoue, le cycle suivant termine
        sonde('s1', 'ok')
        cycles(2)
        sonde('s2', 'down')
        sonde('s3', 'down')
        recent()
        cycles(3)
        libre()
        faux.ecritures_permises = 1
        r = cycle()[1]
        faux.ecritures_permises = None
        dernier = psql(pg, "SELECT detail FROM dns_repartition_journal WHERE genre = 'ecriture' ORDER BY id DESC LIMIT 1")
        verifier('coupure en cours de plan : erreur signalée, une seule opération faite sur deux',
                 g(r).get('erreur') == 'provider_refused' and '(1/2 opération(s) faites)' in dernier, f'{message(r)} {dernier}')
        r = cycle()[1]
        verifier("pendant l'attente après un échec : aucune écriture", g(r)['decision'] == 'attente', message(r))
        libre()
        r = cycle()[1]
        verifier('cycle suivant : le plan est repris et terminé (différence seulement)', g(r).get('erreur') is None
                 and sorted(c for c, _ in faux.cf_contenus() if c != '198.51.100.7') == ['192.0.2.1'], f'{message(r)} {faux.cf_contenus()}')
        sonde('s2', 'ok')
        sonde('s3', 'ok')
        cycles(2)
        libre()
        cycle()

        print("Retour arrière : l'enregistrement d'origine est rétabli, le groupe est suspendu")
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/revert', admin, {'confirmation': 'oui'})
        verifier('retour arrière sans confirmation : 400', s == 400)
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/revert', op, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier("retour arrière par l'opérateur : 403", s == 403)
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/inconnu/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier('retour arrière d\'un groupe inconnu : 404', s == 404)
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier('retour arrière fait', s == 200 and v['reverted'] is True and v['suspended'] is True, f'{s} {message(v)}')
        verifier("état chez le fournisseur = origine, à l'identique (adresses et TTL)",
                 sorted(x for x in faux.cf_contenus() if x[0] != '198.51.100.7') == sorted([('192.0.2.99', 300), ('2001:db8::99', 300)]),
                 str(faux.cf_contenus()))
        verifier('journal « retour »', n_journal('retour') == 1)
        verifier("l'origine n'est plus gardée une fois rétablie", psql(pg, "SELECT original IS NULL FROM dns_repartition_etat WHERE groupe = 'ntrip'") == 't')
        w = len(faux.ecritures())
        libre()
        r = cycle()[1]
        verifier('groupe suspendu : décision « suspendu », aucune écriture', g(r)['decision'] == 'suspendu' and len(faux.ecritures()) == w, message(r))
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier("retour arrière sans origine sauvegardée : 409", s == 409, f'{s} {message(v)}')
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/resume', admin, {})
        verifier('reprise : suspension levée', s == 200 and v['suspended'] is False and n_journal('reprise') == 1, message(v))
        r = cycle()[1]
        verifier("après la reprise le cycle réécrit (l'origine est ressauvegardée d'abord)", g(r)['decision'] == 'ecrire' and g(r).get('erreur') is None
                 and psql(pg, "SELECT original IS NOT NULL FROM dns_repartition_etat WHERE groupe = 'ntrip'") == 't', message(r))
        verifier("la suppression d'un groupe qui a une origine sauvegardée est refusée", regler({'groupes': []})[0] == 409)
        # D1 : changer le nom, l'accès ou le fournisseur d'un groupe dont l'origine est sauvegardée casserait le retour
        # arrière (l'origine d'un nom remise sur un autre) : refusé par 409, rien n'est gardé
        verifier_acces(acces_ovh_org)
        avant_reglage = psql(pg, "SELECT value::text FROM settings WHERE key = 'dns:repartition'")
        for quoi, gr in (('nom', groupe_cf(nom='ntrip2.exemple.org')), ('nom et accès', groupe_cf(acces=acces_ovh, nom='ntrip.exemple.net')),
                         ('fournisseur', groupe_cf(acces=acces_ovh_org)), ('accès vidé', groupe_cf(acces=''))):
            s, v = regler({'groupes': [gr]})
            verifier(f'origine sauvegardée : changement de {quoi} refusé (409, retour arrière d\'abord)',
                     s == 409 and 'retour arrière' in message(v), f'{s} {message(v)}')
        verifier('… et le réglage gardé est inchangé',
                 psql(pg, "SELECT value::text FROM settings WHERE key = 'dns:repartition'") == avant_reglage)
        s, v = regler({'groupes': [groupe_cf(ttl_s=60)]})
        verifier('origine sauvegardée : un autre réglage du groupe reste permis', s == 200, f'{s} {message(v)}')

        print('OVH : signature, création, suppression, rafraîchissement')
        faux.ovh['recs'][1] = {'id': 1, 'fieldType': 'A', 'subDomain': 'ntrip', 'target': '203.0.113.50', 'ttl': 600, 'zone': 'exemple.net'}
        og = {'id': 'ovhgroupe', 'acces': acces_ovh, 'nom': 'ntrip.exemple.net', 'intervalle_s': 30, 'cycles_retrait': 1,
              'cycles_retour': 1, 'serveurs': [{'nom': 'x', 'adresse': '192.0.2.11', 'sonde': 'sonde-o1'},
                                              {'nom': 'y', 'adresse': '192.0.2.12', 'sonde': 'sonde-o2'}]}
        s, v = regler({'groupes': [groupe_cf(), og]})
        verifier('groupe OVH réglé', s == 200 and len(v['settings']['groupes']) == 2, message(v))
        r = cycle('ovhgroupe')[1]
        verifier('OVH : premier cycle écrit', g(r, 'ovhgroupe')['decision'] == 'ecrire' and 'erreur' not in g(r, 'ovhgroupe'), message(r))
        verifier('OVH : 2 adresses TTL 60, étranger supprimé, zone rafraîchie, signatures toutes bonnes',
                 faux.ovh_contenus() == [('192.0.2.11', 60), ('192.0.2.12', 60)] and faux.ovh['refresh'] == 1 and faux.signatures_fausses == 0,
                 f'{faux.ovh_contenus()} {faux.ovh["refresh"]} {faux.signatures_fausses}')
        sonde('o2', 'down')
        libre('ovhgroupe')
        cycle('ovhgroupe')
        libre('ovhgroupe')
        r = cycle('ovhgroupe')[1]
        verifier('OVH : retrait de y : une suppression, rafraîchissement', faux.ovh_contenus() == [('192.0.2.11', 60)] and faux.ovh['refresh'] == 2,
                 f'{message(r)} {faux.ovh_contenus()}')
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ovhgroupe/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier("OVH : retour arrière rétablit l'enregistrement d'origine", s == 200 and faux.ovh_contenus() == [('203.0.113.50', 600)], f'{s} {message(v)} {faux.ovh_contenus()}')
        # D4 : rafraîchissement refusé APRÈS des opérations réussies : il est refait au cycle suivant (plan vide) et au
        # retour arrière suivant, tant qu'il n'a pas réussi
        appel(port, 'POST', '/api/v1/dns/repartition/groups/ovhgroupe/resume', admin, {})
        libre('ovhgroupe')
        rf = faux.ovh['refresh']
        faux.ovh['refresh_echecs'] = 1
        r = cycle('ovhgroupe')[1]
        verifier('OVH : rafraîchissement refusé après les opérations : erreur, enregistrements écrits mais zone non rafraîchie',
                 g(r, 'ovhgroupe').get('erreur') in ('refresh_failed', 'provider_refused') and faux.ovh_contenus() == [('192.0.2.11', 60)]
                 and faux.ovh['refresh'] == rf, f'{message(r)} {faux.ovh_contenus()}')
        libre('ovhgroupe')
        r = cycle('ovhgroupe')[1]
        verifier('OVH : cycle suivant (plus rien à changer) : le rafraîchissement est refait',
                 'erreur' not in g(r, 'ovhgroupe') and faux.ovh['refresh'] == rf + 1, f'{message(r)} {faux.ovh["refresh"]}')
        libre('ovhgroupe')
        r = cycle('ovhgroupe')[1]
        verifier('OVH : puis plus de rafraîchissement sans changement', faux.ovh['refresh'] == rf + 1, f'{message(r)} {faux.ovh["refresh"]}')
        faux.ovh['refresh_echecs'] = 1
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ovhgroupe/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier('OVH : retour arrière, rafraîchissement refusé : 502, non rétabli', s == 502 and v['reverted'] is False
                 and faux.ovh['refresh'] == rf + 1, f'{s} {message(v)}')
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ovhgroupe/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier('OVH : retour arrière redemandé : le rafraîchissement est refait',
                 s == 200 and faux.ovh_contenus() == [('203.0.113.50', 600)] and faux.ovh['refresh'] == rf + 2, f'{s} {message(v)} {faux.ovh["refresh"]}')
        # M4 : l'heure signée suit l'horloge d'OVH pendant toute la session, même lente (pas figée à /auth/time)
        appel(port, 'POST', '/api/v1/dns/repartition/groups/ovhgroupe/resume', admin, {})
        libre('ovhgroupe')
        sf = faux.signatures_fausses
        faux.lenteur = 1.9
        r = cycle('ovhgroupe')[1]
        faux.lenteur = 0.0
        verifier('OVH lent (1,9 s par requête) : horodatage signé à jour à chaque requête, aucune signature refusée',
                 'erreur' not in g(r, 'ovhgroupe') and faux.signatures_fausses == sf and faux.ovh_contenus() == [('192.0.2.11', 60)],
                 f'{message(r)} {faux.signatures_fausses - sf} signature(s) refusée(s)')
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ovhgroupe/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier('OVH : retour arrière après l\'essai lent', s == 200 and faux.ovh_contenus() == [('203.0.113.50', 600)], f'{s} {message(v)}')
        # M3 : OVH à la racine de la zone (subDomain vide) : forme de requête non vérifiée, refusée proprement
        s, v = regler({'groupes': [groupe_cf(), dict(og, nom='exemple.net')]})
        verifier('OVH : nom égal à la zone refusé à la saisie (400, message clair)', s == 400 and 'racine' in message(v), f'{s} {message(v)}')
        verifier('OVH : aucune signature refusée', faux.signatures_fausses == 0)
        s, v = cycle('inconnu')
        verifier('cycle d\'un groupe inconnu : 404', s == 404)

        print('Deux façons de répartir, au choix : liste simple (défaut) ou partage pondéré')
        s, v = appel(port, 'GET', R, admin)
        verifier('défaut « liste_simple » rendu, les deux modes décrits avec leurs limites',
                 s == 200 and v['defaults']['mode_repartition'] == 'liste_simple'
                 and [m['valeur'] for m in v['bounds']['modes_repartition']] == ['liste_simple', 'pondere']
                 and 'mode_repartition' in v['help'] and all(gr['mode_repartition'] == 'liste_simple' for gr in v['settings']['groupes'])
                 and 'OVH' in json.dumps(v['bounds']['modes_repartition'], ensure_ascii=False), message(v)[:300])
        s, v = regler({'groupes': [groupe_cf(mode_repartition='autre')]})
        verifier('mode de répartition inconnu : 400', s == 400, f'{s} {message(v)}')
        s, v = regler({'groupes': [groupe_cf(mode_repartition=1)]})
        verifier('mode de répartition de travers : 400', s == 400, f'{s} {message(v)}')
        # OVH n'a pas de poids sur A/AAAA : refusé proprement, jamais simulé
        s, v = regler({'groupes': [groupe_cf(), dict(og, mode_repartition='pondere')]})
        verifier('OVH + partage pondéré refusé à la saisie, message clair', s == 400 and 'pris en charge par ce fournisseur' in message(v),
                 f'{s} {message(v)}')
        verifier('… et rien n\'est gardé de ce refus', all(gr.get('mode_repartition') != 'pondere'
                                                         for gr in appel(port, 'GET', R, admin)[1]['settings']['groupes']))
        # défense en plus : un réglage déjà gardé en base ne peut pas écrire chez OVH en pondéré
        psql(pg, "UPDATE settings SET value = jsonb_set(value, '{groupes,1,mode_repartition}', '\"pondere\"') WHERE key = 'dns:repartition'")
        n = len(faux.requetes)
        e0 = len(faux.ecritures())
        r = cycle('ovhgroupe')[1]
        verifier('cycle OVH en pondéré (réglage forcé en base) : erreur claire, ZÉRO requête, ZÉRO écriture',
                 g(r, 'ovhgroupe').get('erreur') == 'weighted_unsupported' and len(faux.requetes) == n and len(faux.ecritures()) == e0,
                 message(r))
        psql(pg, "UPDATE settings SET value = jsonb_set(value, '{groupes,1,mode_repartition}', '\"liste_simple\"') WHERE key = 'dns:repartition'")

        # Cloudflare : pools pondérés de l'équilibreur de charge
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'ok')
        cycles(3)
        faux.cf_ajouter('198.51.100.7', 120, nom='autre.exemple.org')   # déjà là : un autre nom, jamais touché
        avant_autre = [r_ for r_ in faux.cf['recs'].values() if r_['name'] == 'autre.exemple.org']

        def groupe_pondere(poids=(70, 30, 100), **kw):
            d = groupe_cf(mode_repartition='pondere', **kw)
            for srv_, w in zip(d['serveurs'], poids):
                srv_['poids'] = w
            return d

        def nom_a_a_enregistrements():
            return sorted(c_ for c_, _ in faux.cf_contenus()
                          if any(r_['name'] == 'ntrip.exemple.org' and r_['content'] == c_ for r_ in faux.cf['recs'].values()))

        # un équilibreur étranger de ce nom : refus net, aucune écriture
        faux.cf['lbs']['etranger'] = {'id': 'etranger', 'name': 'ntrip.exemple.org', 'default_pools': ['autre-pool'], 'ttl': 1}
        s, v = regler({'groupes': [groupe_pondere(), og]})
        verifier('partage pondéré Cloudflare accepté, accès vérifié', s == 200 and v['settings']['groupes'][0]['mode_repartition'] == 'pondere',
                 f'{s} {message(v)}')
        libre()
        e0 = len(faux.ecritures())
        r = cycle('ntrip')[1]
        verifier('équilibreur étranger de ce nom : refus « foreign_load_balancer », message, ZÉRO écriture',
                 g(r).get('erreur') == 'foreign_load_balancer' and 'équilibreur' in g(r).get('message', '') and len(faux.ecritures()) == e0,
                 message(r))
        del faux.cf['lbs']['etranger']
        verifier('… les enregistrements simples sont intacts', len(nom_a_a_enregistrements()) == 3, str(nom_a_a_enregistrements()))

        # l'équilibreur ne peut pas coexister avec des enregistrements (hypothèse du fournisseur) : rien n'est supprimé
        faux.cf['conflit_lb'] = True
        libre()
        r = cycle('ntrip')[1]
        verifier("équilibreur refusé par le fournisseur : erreur, enregistrements simples JAMAIS supprimés",
                 g(r).get('erreur') == 'provider_refused' and len(nom_a_a_enregistrements()) == 3
                 and not any(m == 'DELETE' and '/dns_records/' in ch for m, ch in faux.requetes[-6:]), message(r))
        faux.cf['conflit_lb'] = False
        n_pools = len(faux.cf['pools'])
        libre()
        r = cycle('ntrip')[1]
        ops = [o['op'] for o in g(r).get('operations', [])]
        verifier('premier partage pondéré : (réserve déjà là) équilibreur créé PUIS enregistrements simples supprimés',
                 g(r)['decision'] == 'ecrire' and 'erreur' not in g(r) and ops == ['equilibreur_creer', 'supprimer', 'supprimer', 'supprimer']
                 and len(faux.cf['pools']) == n_pools, message(r))
        verifier('parts 35 / 15 / 50 (poids 70 / 30 / 100), somme 100, adresses des serveurs',
                 faux.cf_parts() == {'192.0.2.1': 35, '192.0.2.2': 15, '192.0.2.3': 50}, str(faux.cf_parts()))
        lb = next(iter(faux.cf['lbs'].values()))
        pl = next(iter(faux.cf['pools'].values()))
        verifier("l'équilibreur porte le nom, la réserve du hub, le TTL réglé, sans proxy ; plus d'enregistrement simple au nom",
                 lb['name'] == 'ntrip.exemple.org' and lb['default_pools'] == [pl['id']] and lb['ttl'] == 60 and lb['proxied'] is False
                 and pl['name'] == 'mh-ntrip-exemple-org' and nom_a_a_enregistrements() == [], f'{lb} {pl["name"]}')
        verifier("un autre nom du fournisseur n'a jamais été touché",
                 [r_ for r_ in faux.cf['recs'].values() if r_['name'] == 'autre.exemple.org'] == avant_autre)
        n = len(faux.requetes)
        r = cycle('ntrip')[1]
        verifier('cycle suivant : rien à changer, ZÉRO requête', g(r)['decision'] == 'rien' and len(faux.requetes) == n, message(r))
        # un serveur en panne : il passe à 0 %, les autres gardent leur rapport 70 / 30
        sonde('s3', 'down')
        cycles(3)
        libre()
        n = len(faux.requetes)
        r = cycle('ntrip')[1]
        verifier('serveur en panne : réserve mise à jour SEULEMENT (une requête d\'écriture), 70 % / 30 %',
                 [o['op'] for o in g(r)['operations']] == ['reserve_maj'] and [m for m, _ in faux.requetes[n:] if m != 'GET'] == ['PATCH']
                 and faux.cf_parts() == {'192.0.2.1': 70, '192.0.2.2': 30}, f'{message(r)} {faux.cf_parts()}')
        s, v = appel(port, 'GET', S, admin)
        gs = next(x for x in v['groupes'] if x['id'] == 'ntrip')
        verifier("l'état rend la part publiée de chaque serveur (70 / 30 / 0) et le mode",
                 gs['mode_repartition'] == 'pondere' and gs['pondere_publie'] is True
                 and [x['pct'] for x in gs['serveurs']] == [70, 30, 0] and all(o['pct'] for o in gs['publie']), message(gs)[:400])
        # un seul serveur sain : 100 %
        sonde('s1', 'down')
        sonde('s2', 'down')
        sonde('s3', 'ok')
        cycles(3)
        libre()
        r = cycle('ntrip')[1]
        verifier('un seul serveur sain : 100 % sur lui, la liste n\'est jamais vide', faux.cf_parts() == {'192.0.2.3': 100}, f'{message(r)} {faux.cf_parts()}')
        # tous en panne : on garde le dernier état, aucune écriture
        sonde('s3', 'down')
        cycles(3)
        n = len(faux.requetes)
        r = cycle('ntrip')[1]
        verifier('tous en panne : décision « garde », ZÉRO requête, répartition inchangée',
                 g(r)['decision'] == 'garde' and len(faux.requetes) == n and faux.cf_parts() == {'192.0.2.3': 100}, message(r))
        # minimum de serveurs sains respecté
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'ok')
        cycles(3)
        libre()
        r = cycle('ntrip')[1]
        sonde('s1', 'down')
        sonde('s2', 'down')
        cycles(3)
        libre()
        regler({'groupes': [groupe_pondere(sains_min=2), og]})
        libre()
        r = cycle('ntrip')[1]
        verifier('sains_min 2 avec un seul serveur sain : un serveur en panne reste dans le partage (jamais moins que le minimum), somme 100',
                 len(faux.cf_parts()) == 2 and sum(faux.cf_parts().values()) == 100 and all(x >= 1 for x in faux.cf_parts().values()),
                 f'{message(r)} {faux.cf_parts()}')
        regler({'groupes': [groupe_pondere(), og]})
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'ok')
        cycles(3)
        libre()
        r = cycle('ntrip')[1]
        verifier('tous revenus : 35 / 15 / 50', faux.cf_parts() == {'192.0.2.1': 35, '192.0.2.2': 15, '192.0.2.3': 50}, f'{message(r)} {faux.cf_parts()}')
        # retour à la liste simple : enregistrements recréés, PUIS équilibreur et réserve supprimés
        s, v = regler({'groupes': [groupe_cf(), og]})
        verifier('retour à la liste simple accepté', s == 200 and v['settings']['groupes'][0]['mode_repartition'] == 'liste_simple', f'{s} {message(v)}')
        libre()
        r = cycle('ntrip')[1]
        ops = [o['op'] for o in g(r).get('operations', [])]
        verifier("retour à la liste simple : 3 créations, PUIS suppression de l'équilibreur et de la réserve",
                 g(r)['decision'] == 'ecrire' and 'erreur' not in g(r) and ops == ['creer'] * 3 + ['equilibreur_supprimer', 'reserve_supprimer']
                 and faux.cf['lbs'] == {} and faux.cf['pools'] == {} and len(nom_a_a_enregistrements()) == 3, message(r))
        n = len(faux.requetes)
        r = cycle('ntrip')[1]
        verifier('liste simple rétablie : cycle suivant sans requête', g(r)['decision'] == 'rien' and len(faux.requetes) == n, message(r))
        # retour arrière depuis un partage pondéré : l'enregistrement d'origine, et plus d'équilibreur
        regler({'groupes': [groupe_pondere(), og]})
        libre()
        r = cycle('ntrip')[1]
        verifier('de nouveau en pondéré', len(faux.cf['lbs']) == 1 and len(faux.cf['pools']) == 1 and 'erreur' not in g(r), message(r))
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier("retour arrière : enregistrements d'origine rétablis, équilibreur et réserve supprimés, groupe suspendu",
                 s == 200 and v['reverted'] is True and faux.cf['lbs'] == {} and faux.cf['pools'] == {}
                 and nom_a_a_enregistrements() == ['192.0.2.99', '2001:db8::99'], f'{s} {message(v)} {faux.cf_contenus()}')
        appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/resume', admin, {})
        # le mode pondéré et son journal
        verifier('journal : changements de mode_repartition (ancienne et nouvelle valeur)',
                 int(psql(pg, "SELECT count(*) FROM dns_repartition_journal WHERE genre = 'reglage' AND groupe = 'ntrip'"
                              " AND ancien = '{\"mode_repartition\": \"liste_simple\"}'::jsonb AND nouveau = '{\"mode_repartition\": \"pondere\"}'::jsonb")) >= 2)
        s, v = regler({'groupes': [groupe_pondere(), og]})
        s, v = regler({'defauts': [{'champ': 'mode_repartition', 'groupe': 'ntrip'}]})
        verifier('retour au défaut de mode_repartition (liste simple), journalisé',
                 s == 200 and v['settings']['groupes'][0]['mode_repartition'] == 'liste_simple'
                 and int(psql(pg, "SELECT count(*) FROM dns_repartition_journal WHERE genre = 'defaut' AND groupe = 'ntrip'"
                                  " AND nouveau = '{\"mode_repartition\": \"liste_simple\"}'::jsonb")) == 1, f'{s} {message(v)}')
        regler({'groupes': [groupe_cf(), og]})

        print('Passage de « blanc » à « actif » sans éteindre (D2)')
        # la liste simulée à blanc n'a jamais été publiée : au passage à « actif », le cycle suivant doit contacter le
        # fournisseur, sauvegarder l'origine et écrire (l'ancien essai éteignait et vidait l'état pour le contourner)
        gb = {'id': 'bascule', 'acces': acces_cf, 'nom': 'bascule.exemple.org', 'intervalle_s': 30, 'cycles_retrait': 1,
              'cycles_retour': 1, 'serveurs': [{'nom': 'p', 'adresse': '192.0.2.21', 'sonde': 'sonde-s1'},
                                              {'nom': 'q', 'adresse': '192.0.2.22', 'sonde': 'sonde-s2'}]}
        for nom in ('s1', 's2'):
            sonde(nom, 'ok')
        faux.cf_ajouter('203.0.113.9', 300, nom='bascule.exemple.org')
        s, v = regler({'mode': 'blanc', 'groupes': [groupe_cf(), og, gb]})
        verifier('retour à blanc, fonction allumée', s == 200 and v['settings']['mode'] == 'blanc' and v['settings']['allume'] is True,
                 f'{s} {message(v)}')
        n = len(faux.requetes)
        r = cycle('bascule')[1]
        verifier('à blanc : liste simulée, ZÉRO requête', g(r, 'bascule')['decision'] == 'ecrire' and g(r, 'bascule')['ecrit'] is False
                 and len(faux.requetes) == n, message(r))
        etat_b = json.loads(psql(pg, "SELECT etat::text FROM dns_repartition_etat WHERE groupe = 'bascule'"))
        verifier('à blanc : la liste simulée est retenue (a_publie)', etat_b['a_publie'] is True, message(etat_b))
        s, v = regler({'mode': 'actif', 'confirmation': 'ecrire chez le fournisseur'})
        verifier('passage à actif SANS éteindre : accepté', s == 200 and v['settings']['mode'] == 'actif' and v['settings']['allume'] is True,
                 f'{s} {message(v)}')
        etats = json.loads(psql(pg, "SELECT coalesce(json_agg(etat), '[]') FROM dns_repartition_etat"))
        verifier('changement de mode : plus aucune liste publiée retenue, dans aucun groupe',
                 etats and all(e_['a_publie'] is False and not any(x['publie'] or x.get('pct') for x in e_['serveurs'])
                               for e_ in etats), message(etats))
        libre('bascule')
        r = cycle('bascule')[1]
        orig_b = psql(pg, "SELECT coalesce(original::text, '') FROM dns_repartition_etat WHERE groupe = 'bascule'")
        enr_b = sorted(r_['content'] for r_ in faux.cf['recs'].values() if r_['name'] == 'bascule.exemple.org')
        verifier('premier cycle actif après blanc : fournisseur contacté, origine sauvegardée, liste écrite',
                 g(r, 'bascule')['decision'] == 'ecrire' and g(r, 'bascule')['ecrit'] is True and 'erreur' not in g(r, 'bascule')
                 and '203.0.113.9' in orig_b and enr_b == ['192.0.2.21', '192.0.2.22'], f'{message(r)} {orig_b} {enr_b}')
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/bascule/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        verifier('bascule : retour arrière', s == 200 and sorted(r_['content'] for r_ in faux.cf['recs'].values()
                                                                if r_['name'] == 'bascule.exemple.org') == ['203.0.113.9'], f'{s} {message(v)}')
        s, v = regler({'groupes': [groupe_cf(), og]})
        verifier('groupe « bascule » retiré après son retour arrière', s == 200, f'{s} {message(v)}')

        print("Réserve d'origines étrangère : jamais reprise (M2)")
        faux.cf['lbs'].clear()
        faux.cf['pools'].clear()
        faux.cf['pools']['etrangere'] = {'id': 'etrangere', 'name': 'mh-ntrip-exemple-org', 'enabled': True,
                                         'origins': [{'name': 'x', 'address': '198.51.100.1', 'enabled': True, 'weight': 1.0}]}
        regler({'groupes': [groupe_pondere(), og]})
        libre()
        e0 = len(faux.ecritures())
        r = cycle('ntrip')[1]
        verifier('réserve de même nom sans la marque du hub : refus « foreign_pool », message, ZÉRO écriture',
                 g(r).get('erreur') == 'foreign_pool' and 'réserve' in g(r).get('message', '') and len(faux.ecritures()) == e0
                 and faux.cf['pools']['etrangere']['origins'][0]['address'] == '198.51.100.1', message(r))
        del faux.cf['pools']['etrangere']
        libre()
        r = cycle('ntrip')[1]
        pl = list(faux.cf['pools'].values())
        verifier('réserve créée par le hub : marquée dans sa description', 'erreur' not in g(r) and len(pl) == 1
                 and pl[0].get('description') == 'cree par rtkc-hub (DNS dynamique)', f'{message(r)} {pl}')
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/revert', admin, {'confirmation': "revenir a l'enregistrement d'origine"})
        appel(port, 'POST', '/api/v1/dns/repartition/groups/ntrip/resume', admin, {})
        verifier('retour arrière : réserve marquée supprimée', s == 200 and faux.cf['pools'] == {} and faux.cf['lbs'] == {}, f'{s} {message(v)}')

        print('Partage pondéré interrompu : le retour arrière et la liste simple nettoient (D3)')
        REVERT = '/api/v1/dns/repartition/groups/ntrip/revert'
        RESUME = '/api/v1/dns/repartition/groups/ntrip/resume'
        conf_retour = {'confirmation': "revenir a l'enregistrement d'origine"}
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'ok')
        origine_ntrip = nom_a_a_enregistrements()
        for coupure, apres in ((1, 'reserve_creer'), (2, 'equilibreur_creer')):
            faux.cf['lbs'].clear()      # chaque essai part d'un fournisseur sans équilibreur ni réserve
            faux.cf['pools'].clear()
            regler({'groupes': [groupe_pondere(), og]})
            libre()
            faux.ecritures_permises = coupure
            r = cycle('ntrip')[1]
            faux.ecritures_permises = None
            verifier(f'coupure après {apres} : erreur, la réserve{" et l équilibreur" if coupure == 2 else ""} restent chez le fournisseur',
                     g(r).get('erreur') == 'provider_refused' and len(faux.cf['pools']) == 1 and len(faux.cf['lbs']) == coupure - 1,
                     f'{message(r)} {faux.cf["pools"]} {faux.cf["lbs"]}')
            s, v = appel(port, 'POST', REVERT, admin, conf_retour)
            verifier(f'coupure après {apres} puis retour arrière : réserve et équilibreur du hub supprimés, origine rétablie',
                     s == 200 and v['reverted'] is True and faux.cf['pools'] == {} and faux.cf['lbs'] == {}
                     and nom_a_a_enregistrements() == origine_ntrip, f'{s} {message(v)} {faux.cf["pools"]} {faux.cf["lbs"]}')
            appel(port, 'POST', RESUME, admin, {})
        # même trou au retour à la liste simple : partage pondéré interrompu, puis l'administrateur revient en liste simple
        faux.cf['lbs'].clear()
        faux.cf['pools'].clear()
        regler({'groupes': [groupe_pondere(), og]})
        libre()
        faux.ecritures_permises = 2
        r = cycle('ntrip')[1]
        faux.ecritures_permises = None
        verifier('coupure après equilibreur_creer (avant le retour à la liste simple)',
                 g(r).get('erreur') == 'provider_refused' and len(faux.cf['lbs']) == 1, message(r))
        regler({'groupes': [groupe_cf(), og]})
        libre()
        r = cycle('ntrip')[1]
        ops = [o['op'] for o in g(r).get('operations', [])]
        verifier("retour à la liste simple après un partage pondéré interrompu : équilibreur et réserve supprimés",
                 'erreur' not in g(r) and faux.cf['lbs'] == {} and faux.cf['pools'] == {} and 'equilibreur_supprimer' in ops
                 and len(nom_a_a_enregistrements()) == 3, f'{message(r)} {faux.cf["pools"]} {faux.cf["lbs"]}')
        n = len(faux.requetes)
        sonde('s2', 'down')
        cycles(1)
        libre()
        r = cycle('ntrip')[1]
        verifier('liste simple ordinaire ensuite : aucune lecture des équilibreurs ni des réserves',
                 not any('load_balancers' in ch for _, ch in faux.requetes[n:]), str(faux.requetes[n:]))
        sonde('s2', 'ok')
        s, v = appel(port, 'POST', REVERT, admin, conf_retour)
        appel(port, 'POST', RESUME, admin, {})
        verifier('retour arrière final du groupe ntrip', s == 200 and nom_a_a_enregistrements() == origine_ntrip, f'{s} {message(v)}')

        print("Échéance et verrou : jamais d'attente (D5)")
        for nom in ('s1', 's2', 's3'):
            sonde(nom, 'ok')
        s, v = regler({'groupes': [groupe_cf(echeance_s=5), og]})
        verifier('échéance réglable par groupe (5 s ; défaut 60 s, bornes 5 à 600)',
                 s == 200 and v['settings']['groupes'][0].get('echeance_s') == 5 and v['settings']['groupes'][1].get('echeance_s') == 60
                 and v['defaults'].get('echeance_s') == 60 and v['bounds'].get('echeance_s') == [5, 600] and 'echeance_s' in v['help'],
                 f'{s} {message(v)}')
        verifier('échéance hors bornes refusée', regler({'groupes': [groupe_cf(echeance_s=4), og]})[0] == 400
                 and regler({'groupes': [groupe_cf(echeance_s=601), og]})[0] == 400)
        libre()
        faux.lenteur = 2.0
        t0 = time.monotonic()
        r = cycle('ntrip')[1]
        duree = time.monotonic() - t0
        faux.lenteur = 0.0
        verifier("fournisseur lent (2 s par requête) : le cycle s'arrête à l'échéance (5 s) sur « deadline_exceeded »",
                 g(r).get('erreur') == 'deadline_exceeded' and 4.0 <= duree < 7.5, f'{duree:.1f} s {message(r)}')
        verifier('échéance dépassée journalisée', 'deadline_exceeded' in psql(
            pg, "SELECT detail FROM dns_repartition_journal WHERE genre = 'ecriture' ORDER BY id DESC LIMIT 1"))
        time.sleep(2.5)                 # la dernière requête lente se termine chez le faux fournisseur
        # le cycle suivant doit contacter le fournisseur (lent) : la liste publiée est oubliée (essai seulement)
        psql(pg, "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{a_publie}', 'false') WHERE groupe = 'ntrip'")
        libre()
        faux.lenteur = 1.5
        premier = {}
        fil = threading.Thread(target=lambda: premier.setdefault('r', cycle('ntrip')))
        fil.start()
        time.sleep(0.8)
        t0 = time.monotonic()
        s2, v2 = cycle()
        d2 = time.monotonic() - t0
        s3, v3 = regler({'groupes': [groupe_cf(echeance_s=6), og]})
        s4, _ = appel(port, 'POST', REVERT, admin, conf_retour)
        s5, _ = appel(port, 'POST', RESUME, admin, {})
        t1 = time.monotonic()
        s6, _ = appel(port, 'GET', S, op)
        d6 = time.monotonic() - t1
        fil.join(60)
        faux.lenteur = 0.0
        verifier('deux cycles simultanés : le second reçoit 409 « cycle en cours » tout de suite',
                 s2 == 409 and 'cycle en cours' in message(v2) and d2 < 1.0, f'{s2} {d2:.2f} s {message(v2)}')
        verifier('pendant un cycle : réglage, retour arrière et reprise reçoivent 409 tout de suite', (s3, s4, s5) == (409, 409, 409),
                 f'{s3} {s4} {s5}')
        verifier("pendant un cycle : l'état reste lisible sans attendre", s6 == 200 and d6 < 1.0, f'{s6} {d6:.2f} s')
        verifier('le premier cycle se termine (échéance)', premier.get('r', (0, None))[0] == 200
                 and g(premier['r'][1]).get('erreur') == 'deadline_exceeded', message(premier.get('r')))
        if faux_dns:
            time.sleep(2)
            faux_dns.muet = True
            q0 = faux_dns.questions
            libre()
            t0 = time.monotonic()
            r = cycle('ntrip')[1]
            duree = time.monotonic() - t0
            faux_dns.muet = False
            verifier("serveur DNS muet : la résolution du nom du fournisseur tombe sous l'échéance (5 s)",
                     g(r).get('erreur') == 'deadline_exceeded' and 4.0 <= duree < 7.5 and faux_dns.questions > q0,
                     f'{duree:.1f} s {faux_dns.questions - q0} question(s) {message(r)}')
        time.sleep(2)
        s, v = regler({'groupes': [groupe_cf(), og]})
        verifier('échéance remise au défaut', s == 200 and v['settings']['groupes'][0].get('echeance_s') == 60, f'{s} {message(v)}')

        print('État : compteurs rendus sans signe (M7)')
        psql(pg, "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{serveurs,0,pire}', '4000000000') WHERE groupe = 'ntrip'")
        s, v = appel(port, 'GET', S, op)
        gs = next((x for x in v.get('groupes', []) if x['id'] == 'ntrip'), {})
        verifier('compteur « pire » au-delà de 2^31 rendu tel quel (jamais négatif)',
                 s == 200 and gs.get('serveurs', [{}])[0].get('pire') == 4000000000, message(gs)[:300])
        psql(pg, "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{serveurs,0,pire}', '0') WHERE groupe = 'ntrip'")

        print('Fonction éteinte : zéro requête')
        regler({'allume': False})
        n = len(faux.requetes)
        s, v = cycle()
        verifier('éteint : cycle sans effet, aucune requête', v['allume'] is False and len(faux.requetes) == n)

        print('Secrets')
        coffre = psql(pg, "SELECT string_agg(value::text, ' ') FROM settings WHERE key = 'dns:repartition'") + ' ' \
            + psql(pg, "SELECT string_agg(etat::text || coalesce(original::text, ''), ' ') FROM dns_repartition_etat") + ' ' \
            + psql(pg, "SELECT string_agg(coalesce(ancien::text, '') || coalesce(nouveau::text, '') || coalesce(detail, ''), ' ') FROM dns_repartition_journal") \
            + ' ' + psql(pg, "SELECT string_agg(message, ' ') FROM alerts WHERE key LIKE 'dns-repartition:%'")
        verifier('aucun jeton ni mot de passe dans les réglages, l\'état, le journal ni les alertes',
                 not any(m in coffre for m in secrets_vus), '')
        verifier("aucun jeton ni mot de passe dans aucune réponse de l'API", not any(m in ''.join(sorties[debut_sorties:]) for m in secrets_vus),
                 str([(i, x[:200]) for i, x in enumerate(sorties) if i >= debut_sorties and any(m in x for m in secrets_vus)][:3]))
    finally:
        rc = hub.arreter()
        faux.arreter()
        if faux_dns:
            faux_dns.arreter()
    verifier('arrêt propre du hub', rc == 0, f'code {rc}')
    journal_hub = (racine / 'c-dns-repartition.log').read_text(errors='replace')
    verifier("journal du hub sans rapport d'assainisseur", 'ERROR: AddressSanitizer' not in journal_hub
             and 'runtime error' not in journal_hub and 'LeakSanitizer' not in journal_hub, journal_hub[-2000:])
    verifier('journal du hub : ni jeton, ni mot de passe, ni adresse du fournisseur, ni nom DNS',
             not any(m in journal_hub for m in secrets_vus) and f'127.0.0.1:{faux.port}' not in journal_hub
             and 'fournisseur.invalid' not in journal_hub
             and 'exemple.org' not in journal_hub and '192.0.2.' not in journal_hub, '')


def main(essais=essais, titre='essai_dns_repartition'):
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--sans-resolveur', action='store_true',
                    help="joindre le faux fournisseur par son adresse IP (binaires d'avant la résolution par evdns)")
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit(titre + ' : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-dns-repartition.'))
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
        if code and os.environ.get('GARDER'):
            print(f'journaux gardés dans {racine}')
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'{titre} : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
