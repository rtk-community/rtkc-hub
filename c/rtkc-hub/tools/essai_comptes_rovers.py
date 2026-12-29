#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de bout en bout des comptes des rovers (hub C : src/routes_rovers_comptes.c,
src/rovers_comptes*.c ; caster C23 : ligne « public » de rover.auth).

Lance, sur 127.0.0.1 seulement : une base PostgreSQL jetable (tools/base_jetable.sh), le VRAI
caster C23 (configuré comme deploy/caster/, avec `rover_auth_file`), le hub C (mh-backoffice, qui
lance mh-poller) branché sur ce caster, trois bases créées par l'API et trois sources NTRIP qui
poussent des trames RTCM factices. Puis vérifie, sur de vraies connexions NTRIP de rovers :

  1. mode ouvert par défaut (comme Centipède) : rover sans identifiant servi, avec des
     identifiants génériques (centipede/centipede) ou quelconques servi ; rover.auth = `public:*` ;
  2. droits de l'API : 401 sans compte, 403 pour un propriétaire de base, lecture pour un lecteur,
     écriture refusée au lecteur ; validations (identifiant, mot de passe, plafond, date passée,
     point de montage illisible, champ inconnu, doublon) ;
  3. comptes allumés base par base : B1 et B2 réservées, B3 ouverte ; un compte qui a droit à B1
     est servi sur B1 et refusé sur B2 ; anonyme refusé sur B1, servi sur B3 ; plafond de
     connexions atteint (403) ;
  4. suspension appliquée sans redémarrage (session ouverte fermée, nouvelle connexion refusée),
     reprise ; changement de mot de passe (ancienne session fermée) ; droit retiré ; suppression ;
  5. date de fin : compte servi, puis refusé et sa session fermée par mh-poller (tour de la
     minute) sans aucune action de l'administrateur ;
  6. « tout réservé » : B3 refusée sans compte ; retour au mode ouvert : tout servi sans compte ;
  7. journal des changements (sans mot de passe ni empreinte), mot de passe tiré rendu une fois
     (Cache-Control: no-store), aucune empreinte rendue par l'API, journaux sans mot de passe ni
     rapport d'assainisseur ;
  9. journal des connexions par compte : sessions relevées par mh-poller (base, durée, octets ;
     ni adresse ni position), 7 jours par défaut, allongé par l'administrateur (8 à 365 jours, noté
     au journal), éteint : ce qui dépasse 7 jours effacé aussitôt ;
 10. usage par compte en CSV (U3) : jour, compte, base, sessions, durée, octets, tiré du journal ;
     fenêtre bornée (days 1 à 365), droits, nom de compte qui ressemble à une formule neutralisé ;
 11. espace libre-service du rover (U1) : éteint par défaut (404), allumé par l'administrateur ;
     voir son compte et ses connexions, changer son mot de passe (appliqué au caster), mêmes
     réponses pour un identifiant inconnu ou un mot de passe faux, essais limités (429) ;
  8. fuzz des entrées de l'API : corps quelconques (champs connus ou non, valeurs de tous types,
     JSON abîmé), jamais de 500 ni de coupure, sous ASan et UBSan.

  tools/base_jetable.sh python3 -I tools/essai_comptes_rovers.py --c build/mh-backoffice-san \
      --poller build/mh-poller-san --caster …/caster
"""
import argparse
import base64
import csv
import http.client
import json
import os
import random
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
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE = ICI.parents[2]
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''), flush=True)
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None, tetes_reponse=False):
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            brut, statut, th = r.read(), r.status, dict(r.headers)
    except urllib.error.HTTPError as e:
        brut, statut, th = e.read(), e.code, dict(e.headers)
    try:
        v = json.loads(brut)
    except ValueError:
        v = None
    return (statut, v, th) if tetes_reponse else (statut, v)


def appel_soi(port, chemin, corps, ip):
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method='POST', data=json.dumps(corps).encode(),
                                 headers={'Content-Type': 'application/json', 'X-Forwarded-For': ip})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            brut, statut, th = r.read(), r.status, dict(r.headers)
    except urllib.error.HTTPError as e:
        brut, statut, th = e.read(), e.code, dict(e.headers)
    try:
        v = json.loads(brut)
    except ValueError:
        v = None
    return statut, v, th, brut.decode(errors='replace')


def appel_texte(port, chemin, jeton):
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', headers={'Authorization': f'Bearer {jeton}'})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.status, r.read().decode(), dict(r.headers)
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(errors='replace'), dict(e.headers)


def appel_brut(port, methode, chemin, jeton, corps):
    """Corps envoyé tel quel (octets) ; statut, ou 0 si la connexion est coupée."""
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, data=corps,
                                 headers={'Content-Type': 'application/json', 'Authorization': f'Bearer {jeton}'})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            r.read()
            return r.status
    except urllib.error.HTTPError as e:
        e.read()
        return e.code
    except (OSError, http.client.HTTPException):
        return 0


CHAMPS = ['username', 'password', 'max_sessions', 'all_mounts', 'mounts', 'expires_at', 'suspended',
          'generate_password', 'reserve_all', 'reserved', 'role', '']


def valeur_au_hasard(alea, prof=0):
    choix = alea.randrange(14 if prof < 2 else 8)
    if choix == 0:
        return None
    if choix == 1:
        return alea.choice([True, False])
    if choix == 2:
        return alea.choice([0, -1, 1, 1000, 1001, -2, 2**31, -2**63, 2**64, 1.5, 1e308])
    if choix == 3:
        return ''.join(alea.choice('abcAZ09._@+-: \t\n\x00\x7fé€😀,!*$') for _ in range(alea.randint(0, 80)))
    if choix == 4:
        return 'x' * alea.choice([63, 64, 65, 127, 128, 129, 5000])
    if choix == 5:
        return alea.choice(['2030-01-01T00:00:00Z', '2020-01-01T00:00:00Z', '2030-13-01T00:00:00Z', 'demain',
                            '9999-12-31T23:59:59Z', '1970-01-01T00:00:00Z', '2030-01-01'])
    if choix == 6:
        return alea.choice(['B1', 'B2', 'B 1', '', 'x' * 101, 'NEAR', '@g', '!B1', '*'])
    if choix == 7:
        return alea.randint(-10**6, 10**6)
    if choix in (8, 9):
        return [valeur_au_hasard(alea, prof + 1) for _ in range(alea.choice([0, 1, 2, 3, 501]))]
    return {alea.choice(CHAMPS): valeur_au_hasard(alea, prof + 1) for _ in range(alea.randint(0, 4))}


def corps_au_hasard(alea):
    """Objet JSON aux champs connus ou non, valeurs de tous types, parfois abîmé (octets)."""
    o = {alea.choice(CHAMPS): valeur_au_hasard(alea) for _ in range(alea.randint(0, 7))}
    if alea.random() < 0.3 and 'username' in o:
        o['username'] = f'fz{alea.randrange(10**6)}'
    if alea.random() < 0.3:
        o['password'] = 'mdp-fuzz-' + str(alea.randrange(10**9))
    b = json.dumps(o, ensure_ascii=alea.random() < 0.5).encode()
    r = alea.random()
    if r < 0.1 and b:
        i = alea.randrange(len(b))
        b = b[:i] + bytes([alea.randrange(256)]) + b[i + 1:]
    elif r < 0.15:
        b = b[:alea.randrange(len(b) + 1)]
    elif r < 0.18:
        b = alea.choice([b'', b'null', b'[]', b'"x"', b'{"username":"a","username":"b"}', b'\xff\xfe', b'{' * 1000])
    return b


def connexion(port, nom, mdp):
    statut, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion refusée ({statut})')
    return v['token']


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60, check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False)[:600] if v is not None else ''


# Trame RTCM 3 factice (message 1005, position d'une station), CRC-24Q calculé.
def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame_rtcm():
    corps = bytes([0x3E, 0xD0]) + bytes(17)  # 1005, 19 octets
    tete = bytes([0xD3, 0x00, len(corps)])
    c = crc24q(tete + corps)
    return tete + corps + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


class Source(threading.Thread):
    """Source NTRIP 1 (comme une base) qui pousse une trame toutes les 100 ms."""

    def __init__(self, port, montage, mdp):
        super().__init__(daemon=True)
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.sendall(f'SOURCE {mdp} /{montage}\r\nSource-Agent: NTRIP essai-comptes\r\n\r\n'.encode())
        self.reponse = self.s.recv(256).decode(errors='replace')
        self.arret = threading.Event()
        self.start()

    def run(self):
        t = trame_rtcm()
        while not self.arret.is_set():
            try:
                self.s.sendall(t)
            except OSError:
                return
            time.sleep(0.1)

    def fermer(self):
        self.arret.set()
        self.s.close()


def b64(nom, mdp):
    return base64.b64encode(f'{nom}:{mdp}'.encode()).decode()


class Rover:
    """Rover NTRIP 2 : rend le statut (« 200 », « 401 », « 403 », « 404 », « EOF »)."""

    def __init__(self, port, montage, nom=None, mdp=None, src='127.0.0.1'):
        self.s = socket.socket()
        self.s.settimeout(10)
        self.s.bind((src, 0))
        self.s.connect(('127.0.0.1', port))
        a = f'Authorization: Basic {b64(nom, mdp)}\r\n' if nom is not None else ''
        self.s.sendall((f'GET /{montage} HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\n'
                        f'User-Agent: NTRIP essai-comptes\r\n{a}\r\n').encode())
        brut = b''
        while b'\r\n\r\n' not in brut:
            try:
                b = self.s.recv(4096)
            except OSError:
                b = b''
            if not b:
                break
            brut += b
        tete, _, self.reste = brut.partition(b'\r\n\r\n')
        m = re.match(rb'(?:HTTP/1\.[01]|ICY) (\d{3})', tete)
        self.statut = m.group(1).decode() if m else 'EOF'

    def recoit(self, n=40, delai=5):
        """Au moins n octets du flux dans le délai."""
        d = len(self.reste)
        fin = time.time() + delai
        while d < n and time.time() < fin:
            try:
                b = self.s.recv(4096)
            except socket.timeout:
                break
            except OSError:
                return False
            if not b:
                return False
            d += len(b)
        return d >= n

    def ferme_dans(self, delai):
        """La session est fermée par le caster dans le délai (lit et jette le flux)."""
        fin = time.time() + delai
        self.s.settimeout(0.5)
        while time.time() < fin:
            try:
                b = self.s.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                return True
            if not b:
                return True
        return False

    def fermer(self):
        self.s.close()


def servi(port, montage, nom=None, mdp=None, src='127.0.0.1'):
    r = Rover(port, montage, nom, mdp, src)
    ok = r.statut == '200' and r.recoit()
    st = r.statut
    r.fermer()
    return ok, st


def statut(port, montage, nom=None, mdp=None, src='127.0.0.1'):
    r = Rover(port, montage, nom, mdp, src)
    st = r.statut
    r.fermer()
    return st


CASTER_YAML = '''---
# Caster de l'essai : deploy/caster/caster.yaml sur la boucle locale, ports tirés, sans mandataire
# ni frontal, avec le contrôle des rovers (rover_auth_file) écrit par le hub.
listen:
  - port:   {ntrip}
    ip:     127.0.0.1
    no_adm: true
  - port:   {adm}
    ip:     127.0.0.1
host_auth_file:   {dossier}/host.auth
blocklist_file:   {gen}/blocklist
source_auth_file: {gen}/source.auth
sourcetable_file: {gen}/sourcetable.dat
rover_auth_file:  {gen}/rover.auth
access_log: {dossier}/access.log
log:        {dossier}/caster.log
log_level:  INFO
admin_user: admin
'''

A = '/api/v1/rover-accounts'


def attendre(cond, delai, pas=0.2):
    fin = time.time() + delai
    while time.time() < fin:
        if cond():
            return True
        time.sleep(pas)
    return cond()


def essais(args, st, racine):
    dep = RACINE / 'deploy' / 'caster'
    port = banc.port_libre()
    ntrip, adm = banc.port_libre(), banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    # Le hub croit X-Forwarded-For venu de 127.0.0.1 : chaque essai du libre-service (U1) a sa
    # propre adresse, pour que ses limites d'essais ne débordent pas sur les autres.
    env['HUB_TRUSTED_PROXIES'] = '127.0.0.1/32'
    # Compte de service des clients internes du hub (QC, inspection, sondes) : rover.auth.
    mdp_service = secrets.token_urlsafe(24)
    env['NTRIP_SERVICE_PASSWORD'] = mdp_service
    env.update({'CASTER_PORT': str(ntrip), 'CASTER_ADM_PORT': str(adm), 'MH_POLLER': str(Path(args.poller).resolve()),
                'SOURCETABLE_HEADER': str(dep / 'sourcetable.header'), 'BLOCKLIST_BASE': str(dep / 'blocklist')})
    gen = Path(env['CASTER_CONFIG_DIR'])
    dc = racine / 'caster-c23'
    dc.mkdir()
    # Premier démarrage comme deploy/caster/entrypoint.sh, avec un rover.auth minimal ouvert.
    (gen / 'sourcetable.dat').write_bytes((dep / 'sourcetable.header').read_bytes())
    (gen / 'source.auth').write_text(f"admin:admin:{st['mapi_password']}\n")
    (gen / 'blocklist').write_bytes((dep / 'blocklist').read_bytes())
    (gen / 'rover.auth').write_text('public:*\n')
    (dc / 'host.auth').write_text('# aucun caster amont dans cet essai\n')
    (dc / 'caster.yaml').write_text(CASTER_YAML.format(ntrip=ntrip, adm=adm, dossier=dc, gen=gen))
    journal_caster = (racine / 'caster.log.out').open('wb')
    caster = subprocess.Popen([args.caster, '-c', str(dc / 'caster.yaml')], cwd=dc, env={'PATH': '/usr/bin:/bin'},
                              stdout=journal_caster, stderr=subprocess.STDOUT)
    if not attendre(lambda: socket.socket().connect_ex(('127.0.0.1', ntrip)) == 0, 20):
        raise RuntimeError('caster injoignable')
    hub = banc.Hub('c-comptes', Path(args.c).resolve(), env, port, racine)
    secrets_vus = [st['admin_password'], st['mapi_password'], mdp_service]
    sources = []
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role in ('owner', 'viewer'):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': f'essai-{role}', 'password': mdp,
                                                                'role': role})
            verifier(f'compte {role} créé', s in (200, 201), f'{s} {message(v)}')
            jetons[role] = connexion(port, f'essai-{role}', mdp)

        print('Bases et sources')
        for i, mp in enumerate(('B1', 'B2', 'B3')):
            s, v = appel(port, 'POST', '/api/v1/bases', admin,
                         {'mountpoint': mp, 'identifier': f'Base {mp}', 'country': 'FRA', 'lat': 45.0 + i / 10,
                          'lon': 3.0 + i / 10, 'state': 'active'})
            verifier(f'base {mp} créée', s in (200, 201), f'{s} {message(v)}')
            mdp = (v or {}).get('source_credentials', {}).get('password') or ''
            secrets_vus.append(mdp)
            verifier(f'{mp} : identifiants de source écrits pour le caster',
                     attendre(lambda: f'{mp}:' in (gen / 'source.auth').read_text(errors='replace'), 30))
            time.sleep(1.0)
            src = Source(ntrip, mp, mdp)
            sources.append(src)
            verifier(f'{mp} : source acceptée par le caster', 'OK' in src.reponse, src.reponse.strip())

        print('1. Mode ouvert par défaut (comme Centipède)')
        ra = (gen / 'rover.auth').read_text()
        lignes_comptes = re.findall(r'^user:.*$', ra, re.M)
        verifier('rover.auth écrit par le hub : public:*, aucun compte de rover, le compte de service',
                 'public:*\n' in ra and 'group:' not in ra and len(lignes_comptes) == 1
                 and re.fullmatch(r'user:hub-services:\$6\$rounds=20000\$[./0-9A-Za-z]{16}\$[./0-9A-Za-z]{86}:-1:\*',
                                  lignes_comptes[0]) is not None, ra)
        verifier('rover.auth : mot de passe de service jamais en clair', mdp_service not in ra)
        ligne_service = lignes_comptes[0] if lignes_comptes else ''
        s, v = appel(port, 'POST', A, admin, {'username': 'hub-services', 'password': 'essai-mdp-service'})
        verifier('API : identifiant « hub-services » réservé (400)', s == 400, f'{s} {message(v)}')
        for mp in ('B1', 'B2', 'B3'):
            ok, stt = servi(ntrip, mp)
            verifier(f'{mp} : rover sans identifiant servi', ok, stt)
        ok, stt = servi(ntrip, 'B1', 'centipede', 'centipede')
        verifier('B1 : identifiants génériques centipede/centipede servis', ok, stt)
        for k in range(6):
            ok, stt = servi(ntrip, 'B2', f'inconnu{k}', 'nimporte-quoi', src='127.0.0.2')
            if not ok:
                break
        verifier('B2 : identifiants quelconques servis (6 de suite, même adresse, pas de bannissement)', ok, stt)
        s, v = appel(port, 'GET', A, admin)
        verifier('liste vide, mode ouvert', s == 200 and v['accounts'] == [] and v['reserved'] == []
                 and v['reserve_all'] is False and v['summary']['total'] == 0, f'{s} {message(v)}')

        print('2. Droits et validations')
        s, _ = appel(port, 'GET', A)
        verifier('sans compte : 401', s == 401, f'{s}')
        s, _ = appel(port, 'GET', A, jetons['owner'])
        verifier('propriétaire de base : 403', s == 403, f'{s}')
        s, _ = appel(port, 'GET', A, jetons['viewer'])
        verifier('lecteur : lecture 200', s == 200, f'{s}')
        s, _ = appel(port, 'POST', A, jetons['viewer'], {'username': 'x', 'password': 'mdp-essai-lecteur'})
        verifier('lecteur : création 403', s == 403, f'{s}')
        s, _ = appel(port, 'PUT', '/api/v1/rover-access', jetons['viewer'], {'reserve_all': True})
        verifier('lecteur : réglage d\'accès 403', s == 403, f'{s}')
        mauvais = [
            ({'username': 'ali ce', 'password': 'mdp-essai-12345'}, 'identifiant avec espace'),
            ({'username': 'a:b', 'password': 'mdp-essai-12345'}, 'identifiant avec « : »'),
            ({'username': 'x' * 65, 'password': 'mdp-essai-12345'}, 'identifiant de 65'),
            ({'username': 'court', 'password': '1234567'}, 'mot de passe de 7'),
            ({'username': 'ctl', 'password': 'mdp-essai\n12345'}, 'mot de passe avec saut de ligne'),
            ({'username': 'ses', 'password': 'mdp-essai-12345', 'max_sessions': 0}, 'plafond 0'),
            ({'username': 'ses2', 'password': 'mdp-essai-12345', 'max_sessions': 1001}, 'plafond 1001'),
            ({'username': 'mp', 'password': 'mdp-essai-12345', 'mounts': ['B 1']}, 'point de montage illisible'),
            ({'username': 'vide', 'password': 'mdp-essai-12345'}, 'aucun droit'),
            ({'username': 'fin', 'password': 'mdp-essai-12345', 'all_mounts': True,
              'expires_at': '2020-01-01T00:00:00Z'}, 'date de fin passée'),
            ({'username': 'inc', 'password': 'mdp-essai-12345', 'all_mounts': True, 'role': 'admin'}, 'champ inconnu'),
        ]
        for corps, nom in mauvais:
            s, v = appel(port, 'POST', A, admin, corps)
            verifier(f'refusé : {nom}', s in (400, 422), f'{s} {message(v)}')
        s, v = appel(port, 'GET', A, admin)
        verifier('rien créé par les refus', v['summary']['total'] == 0, message(v))

        print('3. Comptes allumés base par base')
        mdp_alice = 'mdp-essai-alice-' + secrets.token_hex(4)
        secrets_vus.append(mdp_alice)
        s, v, th = appel(port, 'POST', A, admin, {'username': 'alice', 'password': mdp_alice, 'mounts': ['B1']},
                         tetes_reponse=True)
        verifier('alice créée (B1, 1 session)', s == 201 and v['account']['mounts'] == ['B1']
                 and v['account']['max_sessions'] == 1 and v['account']['state'] == 'active'
                 and 'password' not in v and v['caster_reloaded'] is True, f'{s} {message(v)}')
        verifier('réponse sans empreinte', 'password_hash' not in json.dumps(v) and '$6$' not in json.dumps(v))
        id_alice = v['account']['id']
        s, v, th = appel(port, 'POST', A, admin, {'username': 'bob', 'all_mounts': True, 'max_sessions': 2},
                         tetes_reponse=True)
        mdp_bob = (v or {}).get('password', '')
        secrets_vus.append(mdp_bob)
        verifier('bob créé, mot de passe tiré rendu une fois (20 caractères)', s == 201 and len(mdp_bob) == 20,
                 f'{s} {message(v)}')
        verifier('mot de passe tiré : Cache-Control no-store', 'no-store' in {k.lower(): v for k, v in th.items()}.get('cache-control', ''), str(th))
        id_bob = v['account']['id']
        s, v = appel(port, 'POST', A, admin, {'username': 'alice', 'password': 'mdp-essai-autre', 'all_mounts': True})
        verifier('doublon : 409', s == 409, f'{s} {message(v)}')
        # Comptes créés, rien de réservé : tout reste ouvert.
        ok, stt = servi(ntrip, 'B1')
        verifier('comptes créés sans base réservée : B1 toujours ouverte', ok, stt)
        s, v = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserved': ['B1', 'B2', 'B2']})
        verifier('B1 et B2 réservées', s == 200 and v['reserved'] == ['B1', 'B2'] and v['reserve_all'] is False
                 and v['caster_reloaded'] is True, f'{s} {message(v)}')
        ra = (gen / 'rover.auth').read_text()
        verifier('rover.auth : groupe des réservées, public sauf elles',
                 'group:reservees:B1,B2\n' in ra and 'public:*,!@reservees\n' in ra, ra)
        verifier('rover.auth : aucun mot de passe en clair', mdp_alice not in ra and mdp_bob not in ra)
        stab = (gen / 'sourcetable.dat').read_text(errors='replace')
        verifier('bases réservées marquées no-near dans la sourcetable',
                 all(re.search(rf'^STR;{mp};.*no-near', stab, re.M) for mp in ('B1', 'B2')), stab[-600:])
        verifier('B1 sans identifiant : 401', statut(ntrip, 'B1', src='127.0.0.3') == '401')
        verifier('B1 identifiants génériques : 401', statut(ntrip, 'B1', 'centipede', 'centipede', src='127.0.0.3') == '401')
        ok, stt = servi(ntrip, 'B3')
        verifier('B3 (ouverte) sans identifiant : servie', ok, stt)
        ok, stt = servi(ntrip, 'B3', 'centipede', 'centipede')
        verifier('B3 (ouverte) identifiants génériques : servie', ok, stt)
        a1 = Rover(ntrip, 'B1', 'alice', mdp_alice)
        verifier('alice servie sur B1', a1.statut == '200' and a1.recoit(), a1.statut)
        verifier('alice refusée sur B2 (pas de droit)', statut(ntrip, 'B2', 'alice', mdp_alice, src='127.0.0.4') == '401')
        verifier('alice, mauvais mot de passe : 401', statut(ntrip, 'B1', 'alice', 'mdp-essai-faux', src='127.0.0.5') == '401')
        st2 = statut(ntrip, 'B1', 'alice', mdp_alice, src='127.0.0.6')
        verifier('alice, 2ᵉ connexion simultanée : 403 (plafond 1)', st2 == '403', st2)
        b1 = Rover(ntrip, 'B2', 'bob', mdp_bob)
        b2 = Rover(ntrip, 'B1', 'bob', mdp_bob)
        verifier('bob servi sur B2 et B1 (toutes les bases, 2 sessions)', b1.statut == '200' and b2.statut == '200'
                 and b1.recoit() and b2.recoit(), f'{b1.statut} {b2.statut}')
        st3 = statut(ntrip, 'B2', 'bob', mdp_bob, src='127.0.0.7')
        verifier('bob, 3ᵉ connexion : 403 (plafond 2)', st3 == '403', st3)
        b2.fermer()

        print('4. Suspension, mot de passe, droits, suppression : sans redémarrage')
        s, v = appel(port, 'PATCH', f'{A}/{id_alice}', admin, {'suspended': True})
        verifier('alice suspendue', s == 200 and v['account']['state'] == 'suspended' and v['caster_reloaded'] is True,
                 f'{s} {message(v)}')
        verifier('suspension : session ouverte d\'alice fermée sans redémarrage', a1.ferme_dans(10))
        a1.fermer()
        verifier('alice suspendue : nouvelle connexion 401', statut(ntrip, 'B1', 'alice', mdp_alice, src='127.0.0.8') == '401')
        verifier('bob non touché par la suspension d\'alice', b1.recoit())
        s, v = appel(port, 'GET', f'{A}?state=suspended', jetons['viewer'])
        verifier('recherche par état : suspended', s == 200 and [a['username'] for a in v['accounts']] == ['alice'],
                 message(v))
        s, v = appel(port, 'GET', f'{A}?q=BO', jetons['viewer'])
        verifier('recherche par morceau d\'identifiant (casse ignorée)',
                 s == 200 and [a['username'] for a in v['accounts']] == ['bob'], message(v))
        s, v = appel(port, 'GET', f'{A}?state=nimporte', admin)
        verifier('état inconnu : 400', s == 400, f'{s}')
        s, v = appel(port, 'PATCH', f'{A}/{id_alice}', admin, {'suspended': False})
        verifier('alice reprise', s == 200 and v['account']['state'] == 'active', message(v))
        a1 = Rover(ntrip, 'B1', 'alice', mdp_alice)
        verifier('alice reprise : servie', a1.statut == '200' and a1.recoit(), a1.statut)
        nouveau = 'mdp-essai-alice-nouveau-' + secrets.token_hex(4)
        secrets_vus.append(nouveau)
        s, v = appel(port, 'PATCH', f'{A}/{id_alice}', admin, {'password': nouveau})
        verifier('mot de passe d\'alice changé', s == 200 and 'password' not in v, f'{s} {message(v)}')
        verifier('mot de passe changé : ancienne session fermée', a1.ferme_dans(10))
        a1.fermer()
        verifier('ancien mot de passe : 401', statut(ntrip, 'B1', 'alice', mdp_alice, src='127.0.0.9') == '401')
        a1 = Rover(ntrip, 'B1', 'alice', nouveau)
        verifier('nouveau mot de passe : servi', a1.statut == '200' and a1.recoit(), a1.statut)
        s, v = appel(port, 'PATCH', f'{A}/{id_alice}', admin, {'mounts': ['B2']})
        verifier('droit d\'alice déplacé de B1 à B2', s == 200 and v['account']['mounts'] == ['B2'], message(v))
        verifier('droit retiré : session sur B1 fermée', a1.ferme_dans(10))
        a1.fermer()
        ok, stt = servi(ntrip, 'B2', 'alice', nouveau)
        verifier('alice servie sur B2', ok, stt)
        s, v = appel(port, 'PATCH', f'{A}/{id_alice}', admin, {'generate_password': True, 'password': 'mdp-essai-xx'})
        verifier('password et generate_password ensemble : 400', s == 400, f'{s}')
        s, v = appel(port, 'PATCH', f'{A}/{id_alice}', admin, {'max_sessions': 5000})
        verifier('plafond 5000 : 400', s == 400, f'{s}')
        s, v = appel(port, 'PATCH', f'{A}/999999', admin, {'suspended': True})
        verifier('compte inconnu : 404', s == 404, f'{s}')

        print('5. Date de fin (appliquée par mh-poller, sans action de l\'administrateur)')
        fin = time.time() + 6
        s, v = appel(port, 'PATCH', f'{A}/{id_bob}', admin,
                     {'expires_at': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(fin + 1))})
        verifier('date de fin de bob dans quelques secondes', s == 200 and v['account']['expires_at'] is not None,
                 f'{s} {message(v)}')
        verifier('bob encore servi avant sa date de fin', b1.recoit())
        t0 = time.time()
        fermee = b1.ferme_dans(150)
        verifier('date de fin passée : session de bob fermée par le tour de mh-poller', fermee,
                 f'{time.time() - t0:.0f} s')
        print(f'    (fermée {time.time() - fin:.0f} s après la date de fin)')
        b1.fermer()
        verifier('bob expiré : nouvelle connexion 401', statut(ntrip, 'B2', 'bob', mdp_bob, src='127.0.0.10') == '401')
        s, v = appel(port, 'GET', f'{A}?state=expired', admin)
        verifier('bob vu « expired »', [a['username'] for a in v['accounts']] == ['bob'], message(v))
        s, v = appel(port, 'PATCH', f'{A}/{id_bob}', admin, {'expires_at': None})
        verifier('date de fin retirée (null)', s == 200 and v['account']['expires_at'] is None
                 and v['account']['state'] == 'active', message(v))
        ok, stt = servi(ntrip, 'B2', 'bob', mdp_bob)
        verifier('bob de nouveau servi', ok, stt)

        print('6. Tout réservé, puis retour au mode ouvert')
        s, v = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserve_all': True})
        verifier('tout réservé', s == 200 and v['reserve_all'] is True, message(v))
        ra = (gen / 'rover.auth').read_text()
        verifier('rover.auth : aucune ligne public', not re.search(r'^public:', ra, re.M), ra)
        verifier('tout réservé : B3 sans identifiant 401', statut(ntrip, 'B3', src='127.0.0.11') == '401')
        ok, stt = servi(ntrip, 'B3', 'bob', mdp_bob)
        verifier('tout réservé : bob servi sur B3', ok, stt)
        verifier('tout réservé : ligne du compte de service inchangée (même empreinte à chaque passage)',
                 ligne_service and re.search('^' + re.escape(ligne_service) + '$', ra, re.M) is not None, ra)
        ok, stt = servi(ntrip, 'B3', 'hub-services', mdp_service)
        verifier('tout réservé : compte de service servi sur B3', ok, stt)
        verifier('compte de service, mauvais mot de passe : 401',
                 statut(ntrip, 'B3', 'hub-services', 'mdp-de-service-faux', src='127.0.0.31') == '401')
        s, v = appel(port, 'GET', '/api/v1/rtcm/inspect/B3?seconds=2', admin)
        verifier('tout réservé : inspection RTCM du hub servie (compte de service)',
                 s == 200 and isinstance(v, dict) and 'frames' in v, f'{s} {message(v)}')
        s, v = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserve_all': False, 'reserved': []})
        verifier('retour au mode ouvert', s == 200 and v['reserve_all'] is False and v['reserved'] == [], message(v))
        for mp in ('B1', 'B2', 'B3'):
            ok, stt = servi(ntrip, mp)
            verifier(f'mode ouvert : {mp} sans identifiant servie', ok, stt)
        stab = (gen / 'sourcetable.dat').read_text(errors='replace')
        verifier('plus de marque no-near ajoutée', not re.search(r'^STR;B[12];.*no-near', stab, re.M))

        print('7. Journal et suppression')
        s, v = appel(port, 'GET', f'{A}/{id_alice}', jetons['viewer'])
        actions = [x['action'] for x in (v or {}).get('log', [])]
        verifier('journal d\'alice (du plus récent au plus ancien)',
                 s == 200 and actions[-1] == 'rover_account_create' and 'rover_account_suspend' in actions
                 and 'rover_account_resume' in actions and actions.count('rover_account_update') >= 2
                 and all(x['actor'] == 'admin' for x in v['log']), message(v))
        texte = json.dumps(v)
        verifier('journal sans mot de passe ni empreinte', nouveau not in texte and mdp_alice not in texte
                 and '$6$' not in texte)
        s, v = appel(port, 'DELETE', f'{A}/{id_alice}', jetons['viewer'])
        verifier('lecteur : suppression 403', s == 403, f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserved': ['B2']})
        a1 = Rover(ntrip, 'B2', 'alice', nouveau)
        verifier('alice servie sur B2 réservée', a1.statut == '200' and a1.recoit(), a1.statut)
        s, v = appel(port, 'DELETE', f'{A}/{id_alice}', admin)
        verifier('alice supprimée', s == 200 and v['deleted'] is True and v['caster_reloaded'] is True, message(v))
        verifier('suppression : session d\'alice fermée', a1.ferme_dans(10))
        a1.fermer()
        verifier('alice supprimée : 401', statut(ntrip, 'B2', 'alice', nouveau, src='127.0.0.12') == '401')
        s, v = appel(port, 'DELETE', f'{A}/{id_alice}', admin)
        verifier('suppression d\'un compte déjà supprimé : 404', s == 404, f'{s}')
        s, v = appel(port, 'GET', f'{A}/{id_alice}', admin)
        verifier('détail d\'un compte supprimé : 404', s == 404, f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserved': []})

        print('9. Journal des connexions par compte (U2)')
        b9 = Rover(ntrip, 'B1', 'bob', mdp_bob)
        verifier('bob servi (session à suivre)', b9.statut == '200' and b9.recoit(), b9.statut)

        def connexions():
            return appel(port, 'GET', f'{A}/{id_bob}/connections', jetons['viewer'])[1] or {}
        verifier('journal : la session ouverte de bob apparaît (relevé de mh-poller)',
                 attendre(lambda: any(x['open'] and x['mountpoint'] == 'B1' for x in connexions().get('connections', [])),
                          30, 1.0), message(connexions()))
        j = connexions()
        cx = j.get('connections', [])
        verifier('journal : connexions longues de bob (B1, B2), octets comptés (une session de moins d’un relevé, 5 s, peut manquer)',
                 len(cx) >= 2 and {x['mountpoint'] for x in cx} >= {'B1', 'B2'} and any(x['sent_bytes'] > 0 for x in cx)
                 and all(x['duration_s'] >= 0 for x in cx), message(j))
        verifier('journal : ni adresse ni position', not re.search(r'"(ip|lat|lon|position|user_agent)"', json.dumps(j)))
        verifier('journal : durée par défaut 7 jours', j.get('retention_days') == 7, message(j))
        b9.fermer()
        verifier('journal : propriétaire de base 403',
                 appel(port, 'GET', f'{A}/{id_bob}/connections', jetons['owner'])[0] == 403)
        verifier('journal : compte inconnu 404', appel(port, 'GET', f'{A}/999999/connections', admin)[0] == 404)
        s, v = appel(port, 'GET', '/api/v1/rover-access/journal', jetons['viewer'])
        verifier('réglage du journal : court par défaut (éteint)', s == 200 and v['extended'] is False and v['days'] == 7,
                 message(v))
        s, _ = appel(port, 'PUT', '/api/v1/rover-access/journal', jetons['viewer'], {'extended': True, 'days': 30})
        verifier('réglage du journal : lecteur 403', s == 403, f'{s}')
        for corps, nom in [({'extended': True, 'days': 400}, '400 jours'), ({'extended': True, 'days': 7}, '7 jours allongés'),
                           ({'extended': True}, 'sans durée'), ({'extended': False, 'days': 30}, 'durée sans allonger'),
                           ({'days': 30}, 'sans extended')]:
            s, v = appel(port, 'PUT', '/api/v1/rover-access/journal', admin, corps)
            verifier(f'réglage du journal refusé : {nom}', s in (400, 422), f'{s} {message(v)}')
        s, v = appel(port, 'PUT', '/api/v1/rover-access/journal', admin, {'extended': True, 'days': 90})
        verifier('journal allongé à 90 jours', s == 200 and v['extended'] is True and v['days'] == 90, message(v))
        psql(st['pg_port'], f"INSERT INTO rover_account_connections VALUES (900000001, {id_bob}, 'B1', now() - interval '40 days',"
                            f" now() - interval '30 days', 1234), (900000002, {id_bob}, 'B2', now() - interval '3 days',"
                            f" now() - interval '3 days', 99)")
        verifier('journal allongé : une connexion de 30 jours gardée',
                 psql(st['pg_port'], 'SELECT count(*) FROM rover_account_connections WHERE session_id = 900000001') == '1')
        s, v = appel(port, 'PUT', '/api/v1/rover-access/journal', admin, {'extended': False})
        verifier('journal éteint : ce qui dépasse 7 jours effacé aussitôt', s == 200 and v['days'] == 7
                 and v['erased'] >= 1 and psql(st['pg_port'], 'SELECT count(*) FROM rover_account_connections'
                                                              ' WHERE session_id = 900000001') == '0', message(v))
        verifier('journal éteint : les 7 derniers jours gardés',
                 psql(st['pg_port'], 'SELECT count(*) FROM rover_account_connections WHERE session_id = 900000002') == '1')
        traces = psql(st['pg_port'], "SELECT string_agg(details::text, ' ' ORDER BY id) FROM moderation_log"
                                     " WHERE action = 'rover_journal_settings'")
        verifier('réglage du journal noté au journal de modération (allongé, puis éteint avec effacement)',
                 '"days": 90' in traces and '"extended": false' in traces and '"erased": 1' in traces, traces)

        print('10. Usage par compte en CSV (U3)')
        U = '/api/v1/rover-access/usage.csv'
        s, v = appel(port, 'POST', A, admin, {'username': '-moins', 'all_mounts': True})
        id_moins = (v or {}).get('account', {}).get('id')
        verifier('compte au nom qui commence par « - » créé', s in (200, 201) and id_moins, f'{s} {message(v)}')
        psql(st['pg_port'], f"INSERT INTO rover_account_connections VALUES (900000003, {id_bob}, 'B1', now() - interval '3 days',"
                            f" now() - interval '3 days' + interval '120 seconds', 500), (900000004, {id_moins}, NULL,"
                            f" now() - interval '1 minute', now(), 7)")
        jour3 = psql(st['pg_port'], "SELECT to_char(((now() - interval '3 days') AT TIME ZONE 'UTC')::date, 'YYYY-MM-DD')")
        s, texte, th = appel_texte(port, U, jetons['viewer'])
        lignes = texte.splitlines()
        verifier('usage : lecteur 200, CSV', s == 200 and th.get('content-type', '').startswith('text/csv')
                 and 'attachment' in th.get('content-disposition', ''), f'{s} {th}')
        verifier('usage : en-tête', lignes[:1] == ['jour,compte,base,sessions,duree_s,octets_envoyes'], texte[:200])
        rangs = list(csv.reader(lignes[1:]))
        verifier('usage : six colonnes partout', all(len(x) == 6 for x in rangs), texte[:400])
        b1 = [x for x in rangs if x[0] == jour3 and x[1] == 'bob' and x[2] == 'B1']
        verifier('usage : bob sur B1 il y a 3 jours, durée et octets additionnés',
                 len(b1) == 1 and int(b1[0][3]) >= 1 and int(b1[0][4]) >= 120 and int(b1[0][5]) >= 500, texte[:600])
        b2 = [x for x in rangs if x[0] == jour3 and x[1] == 'bob' and x[2] == 'B2']
        verifier('usage : bob sur B2 il y a 3 jours (99 octets)', len(b2) == 1 and int(b2[0][5]) >= 99, texte[:600])
        verifier('usage : nom en forme de formule précédé d\'une apostrophe, base vide',
                 any(x[1] == "'-moins" and x[2] == '' and x[3] == '1' and x[5] == '7' for x in rangs), texte[:600])
        verifier('usage : ni adresse ni position', not re.search(r'127\.0\.0\.|lat|lon', texte), texte[:300])
        s, texte1, _ = appel_texte(port, U + '?days=1', jetons['viewer'])
        verifier('usage : days=1 laisse de côté les jours plus anciens', s == 200 and jour3 not in texte1
                 and "'-moins" in texte1, texte1[:400])
        for q, nom in [('?days=0', 'days=0'), ('?days=731', 'days=731'), ('?days=abc', 'days non entier'),
                       ('?inconnu=1', 'paramètre inconnu')]:
            s, t, _ = appel_texte(port, U + q, jetons['viewer'])
            verifier(f'usage refusé : {nom}', s == 400, f'{s} {t[:200]}')
        verifier('usage : propriétaire de base 403', appel_texte(port, U, jetons['owner'])[0] == 403)
        s, v = appel(port, 'DELETE', f'{A}/{id_moins}', admin)
        verifier('usage : supprimer le compte efface son usage', s == 200 and "'-moins" not in appel_texte(port, U, admin)[1])

        print('10 bis. Totaux d\'usage par jour (éteints par défaut)')
        UJ = '/api/v1/rover-access/usage-daily'
        def totaux(cond='true'):
            return psql(st['pg_port'], f'SELECT count(*) FROM rover_account_usage_daily WHERE {cond}')
        s, v = appel(port, 'GET', UJ, jetons['viewer'])
        verifier('totaux : éteints par défaut, rien gardé', s == 200 and v['enabled'] is False and v['days'] == 0
                 and v['rows'] == 0 and totaux() == '0', message(v))
        verifier('totaux : le relevé de mh-poller ne garde rien tant que c\'est éteint',
                 not attendre(lambda: totaux() != '0', 65, 2.0), totaux())
        verifier('totaux : lecteur 403', appel(port, 'PUT', UJ, jetons['viewer'], {'enabled': True})[0] == 403)
        for corps, nom in [({'enabled': True, 'days': 29}, '29 jours'), ({'enabled': True, 'days': 731}, '731 jours'),
                           ({'enabled': True, 'days': 0}, '0 jour'), ({'enabled': False, 'days': 60}, 'durée sans allumer'),
                           ({'days': 60}, 'sans enabled'), ({'enabled': 'oui'}, 'enabled non booléen')]:
            s, v = appel(port, 'PUT', UJ, admin, corps)
            verifier(f'totaux refusés : {nom}', s in (400, 422), f'{s} {message(v)}')
        s, v = appel(port, 'PUT', UJ, admin, {'enabled': True})
        verifier('totaux allumés : 365 jours par défaut, jours entiers du journal repris aussitôt',
                 s == 200 and v['enabled'] is True and v['days'] == 365 and v['rows'] >= 2, message(v))
        ligne = psql(st['pg_port'], "SELECT sessions || '/' || (duration_s >= 120) || '/' || sent_bytes"
                                    f" FROM rover_account_usage_daily WHERE account_id = {id_bob} AND mountpoint = 'B1'"
                                    f" AND day = '{jour3}'")
        attendu = psql(st['pg_port'], "SELECT count(*) || '/true/' || sum(sent_bytes) FROM rover_account_connections"
                                      f" WHERE account_id = {id_bob} AND mountpoint = 'B1'"
                                      f" AND (started_at AT TIME ZONE 'UTC')::date = '{jour3}'")
        verifier('totaux : bob sur B1 il y a 3 jours = somme du journal', ligne == attendu, f'{ligne} / {attendu}')
        verifier('totaux : aujourd\'hui pas encore compté (jour pas fini)',
                 totaux("day = (now() AT TIME ZONE 'UTC')::date") == '0')
        # Jours plus anciens que le journal (7 jours) : seulement dans les totaux.
        psql(st['pg_port'], f"INSERT INTO rover_account_usage_daily VALUES ({id_bob}, (now() AT TIME ZONE 'UTC')::date - 100,"
                            f" 'B3', 4, 3600, 5000), ({id_bob}, (now() AT TIME ZONE 'UTC')::date - 400, 'B3', 1, 60, 10)")
        jour100 = psql(st['pg_port'], "SELECT to_char((now() AT TIME ZONE 'UTC')::date - 100, 'YYYY-MM-DD')")
        s, t120, _ = appel_texte(port, U + '?days=120', jetons['viewer'])
        r120 = list(csv.reader(t120.splitlines()[1:]))
        verifier('CSV : un jour plus ancien que le journal vient des totaux',
                 s == 200 and [jour100, 'bob', 'B3', '4', '3600', '5000'] in r120, t120[:600])
        verifier('CSV : un jour encore dans le journal n\'est pas compté deux fois',
                 len([x for x in r120 if x[0] == jour3 and x[1] == 'bob' and x[2] == 'B1']) == 1, t120[:600])
        verifier('CSV : days=7 ne lit pas les totaux anciens', jour100 not in appel_texte(port, U + '?days=7', admin)[1])
        # mh-poller : un jour entier ajouté au journal entre dans les totaux au relevé suivant.
        psql(st['pg_port'], f"INSERT INTO rover_account_connections VALUES (900000006, {id_bob}, 'B2', now() - interval '2 days',"
                            f" now() - interval '2 days' + interval '30 seconds', 777)")
        verifier('totaux : relevé de mh-poller (jour entier ajouté au journal)',
                 attendre(lambda: totaux(f"account_id = {id_bob} AND mountpoint = 'B2' AND sent_bytes >= 777"
                                         " AND day = ((now() - interval '2 days') AT TIME ZONE 'UTC')::date") == '1', 90, 2.0))
        verifier('totaux : mh-poller efface ce qui dépasse 365 jours',
                 attendre(lambda: totaux("day < (now() AT TIME ZONE 'UTC')::date - 364") == '0', 90, 2.0))
        s, v = appel(port, 'PUT', UJ, admin, {'enabled': True, 'days': 30})
        verifier('totaux raccourcis à 30 jours : le jour d\'il y a 100 jours effacé',
                 s == 200 and v['days'] == 30 and v['erased'] >= 1 and totaux(f"day = '{jour100}'") == '0', message(v))
        s, v = appel(port, 'PUT', UJ, admin, {'enabled': False})
        verifier('totaux éteints : tout effacé aussitôt', s == 200 and v['enabled'] is False and v['rows'] == 0
                 and v['erased'] >= 2 and totaux() == '0', message(v))
        traces = psql(st['pg_port'], "SELECT string_agg(details::text, ' ' ORDER BY id) FROM moderation_log"
                                     " WHERE action = 'rover_usage_settings'")
        verifier('réglage des totaux noté au journal de modération (allumé, raccourci, éteint avec effacement)',
                 '"days": 365' in traces and '"days": 30' in traces and '"enabled": false' in traces, traces)
        psql(st['pg_port'], "DELETE FROM rover_account_connections WHERE session_id = 900000006")

        print('11. Espace libre-service du rover (U1)')
        SC, SP, SS = '/api/v1/rover-self/account', '/api/v1/rover-self/password', '/api/v1/rover-access/self-service'
        mdp_carole = 'mdp-carole-depart'
        s, v = appel(port, 'POST', A, admin, {'username': 'carole', 'password': mdp_carole, 'mounts': ['B2']})
        id_carole = (v or {}).get('account', {}).get('id')
        verifier('carole créée (B2)', s in (200, 201) and id_carole, f'{s} {message(v)}')
        s, v, _, _ = appel_soi(port, SC, {'username': 'carole', 'password': mdp_carole}, '10.11.0.1')
        verifier('libre-service éteint par défaut : 404', s == 404, f'{s}')
        s, v = appel(port, 'GET', SS, jetons['viewer'])
        verifier('réglage du libre-service : éteint par défaut', s == 200 and v == {'enabled': False}, f'{s} {v}')
        verifier('réglage du libre-service : lecteur 403', appel(port, 'PUT', SS, jetons['viewer'], {'enabled': True})[0] == 403)
        verifier('réglage du libre-service : corps refusé', appel(port, 'PUT', SS, admin, {'enabled': 'oui'})[0] in (400, 422))
        # Page /rover (allumée pour l'essai) : tant que l'espace est éteint, « Voir mon compte » et
        # « Changer le mot de passe » sont désactivés avec la raison ; allumé, ils sont actifs (la page
        # est recalculée tout de suite, sans attendre son cache).
        s, v = appel(port, 'PUT', '/api/v1/public-pages/settings', admin, {'pages_publiques.rover': True})
        verifier('page /rover allumée pour l\'essai', s == 200, f'{s} {message(v)}')
        s, page, _ = appel_texte(port, '/rover', admin)
        verifier('/rover, espace éteint : boutons du compte désactivés, raison dite', s == 200
                 and re.search(r'id="rv-moi-voir" disabled title="Fonction éteinte', page) is not None
                 and re.search(r'id="rv-moi-changer" disabled title="Fonction éteinte', page) is not None
                 and 'id="rv-moi-eteint"' in page, f'{s} {page[:200]}')
        s, v = appel(port, 'PUT', SS, admin, {'enabled': True})
        verifier('libre-service allumé par l\'administrateur', s == 200 and v == {'enabled': True}, f'{s} {v}')
        s, page, _ = appel_texte(port, '/rover', admin)
        verifier('/rover, espace allumé : boutons du compte actifs, sans raison', s == 200
                 and '<button type="button" class="rbtn" id="rv-moi-voir">' in page
                 and '<button type="button" class="rbtn" id="rv-moi-changer">' in page
                 and 'id="rv-moi-eteint"' not in page, f'{s} {page[:200]}')
        psql(st['pg_port'], f"INSERT INTO rover_account_connections VALUES (900000005, {id_carole}, 'B2', now() - interval '1 hour',"
                            f" now() - interval '50 minutes', 4321)")
        s, v, th, brut = appel_soi(port, SC, {'username': 'carole', 'password': mdp_carole}, '10.11.0.2')
        cpt = (v or {}).get('account') or {}
        verifier('carole voit son compte (bases, état)', s == 200 and cpt.get('username') == 'carole'
                 and cpt.get('mounts') == ['B2'] and cpt.get('state') == 'active', f'{s} {brut[:300]}')
        verifier('carole voit ses connexions', s == 200 and any(x['sent_bytes'] == 4321 and x['mountpoint'] == 'B2'
                                                              for x in (v or {}).get('connections', [])), brut[:300])
        verifier('libre-service : ni empreinte, ni numéro, ni adresse, réponse non gardée en cache',
                 '$6$' not in brut and '"id"' not in brut and 'password' not in brut and '10.11.' not in brut
                 and 'no-store' in th.get('cache-control', '').lower(), f'{th} {brut[:200]}')
        r_faux = appel_soi(port, SC, {'username': 'carole', 'password': 'pas-le-bon-mdp'}, '10.11.0.3')
        r_inconnu = appel_soi(port, SC, {'username': 'personne', 'password': 'pas-le-bon-mdp'}, '10.11.0.4')
        r_forme = appel_soi(port, SC, {'username': 'nom invalide !', 'password': 'x'}, '10.11.0.5')
        verifier('mot de passe faux, identifiant inconnu, nom mal formé : même réponse 401',
                 r_faux[0] == r_inconnu[0] == r_forme[0] == 401
                 and len({json.dumps({k: x for k, x in (r[1] or {}).items() if k != 'request_id'}, sort_keys=True)
                          for r in (r_faux, r_inconnu, r_forme)}) == 1,
                 f'{r_faux[0]} {r_inconnu[0]} {r_forme[0]} {r_faux[3][:120]}')
        verifier('libre-service : champ inconnu refusé',
                 appel_soi(port, SC, {'username': 'carole', 'password': mdp_carole, 'x': 1}, '10.11.0.6')[0] in (400, 422))
        s, v, _, _ = appel_soi(port, SP, {'username': 'carole', 'password': 'pas-le-bon-mdp', 'new_password': 'mdp-carole-neuf'},
                               '10.11.0.7')
        verifier('changement refusé sans le bon mot de passe (401)', s == 401, f'{s}')
        s, v, _, _ = appel_soi(port, SP, {'username': 'carole', 'password': mdp_carole, 'new_password': 'court'}, '10.11.0.8')
        verifier('nouveau mot de passe trop court : 400', s == 400, f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserved': ['B2']})
        verifier('B2 réservée aux comptes', s == 200, f'{s} {message(v)}')
        verifier('carole servie sur B2 avec son mot de passe de départ',
                 attendre(lambda: statut(ntrip, 'B2', 'carole', mdp_carole, src='127.0.0.21') == '200', 10))
        s, v, th, brut = appel_soi(port, SP, {'username': 'carole', 'password': mdp_carole, 'new_password': 'mdp-carole-neuf'},
                                   '10.11.0.9')
        verifier('carole change son mot de passe, caster rechargé', s == 200 and v.get('changed') is True
                 and v.get('caster_reloaded') is True and 'mdp-carole' not in brut, f'{s} {brut[:200]}')
        verifier('nouveau mot de passe servi par le caster',
                 attendre(lambda: statut(ntrip, 'B2', 'carole', 'mdp-carole-neuf', src='127.0.0.22') == '200', 10))
        verifier('ancien mot de passe refusé par le caster', statut(ntrip, 'B2', 'carole', mdp_carole, src='127.0.0.23') == '401')
        trace = psql(st['pg_port'], "SELECT coalesce(actor::text, 'nul') || ' ' || details::text FROM moderation_log"
                                    f" WHERE action = 'rover_account_self_password' AND target = 'rover_account:{id_carole}'")
        verifier('changement noté au journal de modération, sans acteur ni mot de passe',
                 trace.startswith('nul ') and 'account_holder' in trace and 'mdp-carole' not in trace, trace)
        appel(port, 'PATCH', f'{A}/{id_carole}', admin, {'suspended': True})
        s, v, _, _ = appel_soi(port, SP, {'username': 'carole', 'password': 'mdp-carole-neuf', 'new_password': 'mdp-carole-autre'},
                               '10.11.0.10')
        verifier('compte suspendu : changement refusé (403)', s == 403, f'{s}')
        s, v, _, _ = appel_soi(port, SC, {'username': 'carole', 'password': 'mdp-carole-neuf'}, '10.11.0.11')
        verifier('compte suspendu : son état reste lisible', s == 200 and v['account']['state'] == 'suspended', f'{s}')
        codes = [appel_soi(port, SC, {'username': 'carole', 'password': f'faux-{k:02d}-xxxx'}, '10.11.0.12')[0] for k in range(8)]
        verifier('essais répétés depuis une adresse : verrou (429) après 5 échecs', codes[:5] == [401] * 5 and 429 in codes[5:],
                 f'{codes}')
        codes = [appel_soi(port, SC, {'username': 'inconnu.multi', 'password': f'faux-{k:02d}-xxxx'}, f'10.11.1.{k}')[0]
                 for k in range(8)]
        verifier('essais répétés sur un compte depuis plusieurs adresses : verrou du compte (429)', 429 in codes, f'{codes}')
        codes = [appel_soi(port, SC, {'username': 'bob', 'password': mdp_bob}, '10.11.2.1')[0] for _ in range(12)]
        verifier('plus de 10 demandes par minute depuis une adresse, même justes : 429',
                 codes[:10] == [200] * 10 and codes[10:] == [429, 429], f'{codes}')
        s, v = appel(port, 'PUT', SS, admin, {'enabled': False})
        verifier('libre-service éteint de nouveau : 404', s == 200 and appel_soi(port, SC, {'username': 'carole', 'password': 'x'},
                                                                                '10.11.3.1')[0] == 404)
        appel(port, 'DELETE', f'{A}/{id_carole}', admin)
        appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserved': []})

        print('8. Corps quelconques (fuzz des entrées de l\'API, sous assainisseurs)')
        graine = int(os.environ.get('ESSAI_GRAINE', '0')) or secrets.randbits(32)
        print(f'    graine {graine} (ESSAI_GRAINE pour rejouer)')
        alea = random.Random(graine)
        statuts, n, exemples = {}, 0, []
        for k in range(args.fuzz):
            corps = corps_au_hasard(alea)
            meth, chemin = alea.choice([('POST', A), ('PATCH', f'{A}/{id_bob}'), ('PATCH', f'{A}/{alea.randint(-5, 10**12)}'),
                                        ('PUT', '/api/v1/rover-access')])
            st_ = appel_brut(port, meth, chemin, admin, corps)
            # Au-delà de 256 Kio (MH_BODY_LIMIT), le hub répond 413 sans lire le corps et ferme :
            # le client qui écrit encore voit la connexion coupée (0). En deçà : jamais 413 ni 0.
            grand = len(corps) > 256 * 1024
            cle = f'{st_} (>256 Kio)' if grand else st_
            statuts[cle] = statuts.get(cle, 0) + 1
            attendus = (0, 413) if grand else (200, 201, 400, 404, 409, 415, 422)
            if st_ not in attendus and len(exemples) < 4:
                exemples.append((meth, st_, len(corps)))
            n += 1
        print(f'    {n} corps : {statuts}')
        verifier('corps quelconques : jamais 500 ; coupure seulement au-delà de 256 Kio', not exemples,
                 f'{statuts} {exemples}')
        s, v = appel(port, 'GET', A, admin)
        verifier('hub vivant après le fuzz', s == 200, f'{s}')
        for a in (v or {}).get('accounts', []):
            if a['username'] != 'bob':
                appel(port, 'DELETE', f'{A}/{a["id"]}', admin)
        appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserve_all': False, 'reserved': []})
        ok, stt = servi(ntrip, 'B1')
        verifier('après le fuzz : mode ouvert rétabli, B1 servie sans identifiant', ok, stt)
    finally:
        for src in sources:
            src.fermer()
        rc = hub.arreter()
        caster.terminate()
        try:
            caster.wait(20)
        except subprocess.TimeoutExpired:
            caster.kill()
    verifier('arrêt propre du hub', rc == 0, f'code {rc}')

    journal = (racine / 'c-comptes.log').read_text(errors='replace')
    verifier('journal du hub sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    tous = journal + (dc / 'caster.log').read_text(errors='replace') + (dc / 'access.log').read_text(errors='replace')
    vus = [m for m in secrets_vus if m and m in tous]
    verifier('journaux du hub et du caster sans mot de passe', not vus, f'{len(vus)} trouvé(s)')


def main(programmes=()):
    """`programmes` : noms des programmes en plus, un argument obligatoire pour chacun."""
    ap = argparse.ArgumentParser()
    for nom in programmes:
        ap.add_argument(f'--{nom}', required=True, type=lambda p: str(Path(p).resolve()))
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--poller', default=str(ICI.parent / 'build' / 'mh-poller-san'))
    ap.add_argument('--fuzz', type=int, default=400, help='nombre de corps quelconques envoyés à l\'API')
    ap.add_argument('--caster', required=True, help='le caster C23 (scripts/caster-c23.sh donne son chemin)')
    args = ap.parse_args()
    args.caster = str(Path(args.caster).resolve())
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_comptes_rovers : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-comptes-rovers.'))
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
        if os.environ.get('ESSAI_GARDER'):
            print(f'dossier gardé : {racine}')
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'{Path(sys.argv[0]).stem} : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
