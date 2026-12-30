#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Fond de carte OpenFreeMap de Vigie (src/routes_fond_carte.c, src/fond_carte.c, propre au hub C),
de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, en mode démonstration. L'amont est un faux
serveur local (MH_FOND_CARTE_AMONT_ESSAI, accepté seulement sur 127.0.0.1) qui compte ses requêtes :
rien ne sort de la machine. On vérifie :

  0. d'origine : allumé sans aucun réglage écrit, style servi ; éteindre arrête tout et se journalise ;
  1. MH_FOND_CARTE_DEFAUT=0 (essais, installation fermée) : réglage éteint, /carte-fond/… répond 404 sans aucune requête vers l'amont ;
  2. droits : compte connecté pour lire, administrateur pour changer ; corps refusé ; sans compte 401 ;
  3. allumé (journal de modération) : style réécrit (plus aucune adresse de tiles.openfreemap.org),
     TileJSON, tuile, polices (espaces encodées), servis puis repris du cache sans requête ;
  4. chemins hors de la liste blanche, requête « ? », zoom trop grand : 404 sans requête vers l'amont ;
     réponse trop grosse : 502 ; 404 de l'amont : 404 ; fichiers du cache privés (0600) ;
  5. éteindre : de nouveau 404 sans requête (même pour ce qui est en cache), journalisé ;
  6. MapLibre servi par le hub (/vendor/maplibre/…, octet pour octet), noms refusés ; puis, dans
     Chromium, en mode démonstration (scripts/test-hub-fond-carte.cjs) : éteint d'abord, aucune
     requête du navigateur hors du hub, noms des bases au zoom, fond MapLibre allumé puis éteint ;
  7. pages de Vigie : aucune adresse extérieure (hors espaces de noms XML et les liens que la
     personne suit, déclarés un par un dans EXCEPTIONS), fond-carte.js chargé par les
     quatre pages de carte ;
  8. journal du hub sans rapport d'assainisseur, ni nom de compte, ni mot de passe.

  tools/base_jetable.sh python3 -I tools/essai_fond_carte.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Les mots de passe sont factices.
"""
import argparse
import hashlib
import struct
import subprocess
import zlib
import http.server
import json
import os
import re
import shutil
import socket
import stat
import sys
import tempfile
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ICI = Path(__file__).resolve().parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0006'
ECHECS = []
R = '/api/v1/fond-carte/settings'
VERSION = '20261214_190122_pt'
TUILE = bytes(range(256)) * 40  # 10 240 octets, tous les octets possibles
STYLE = {
    'version': 8, 'name': 'Liberty',
    'sprite': 'https://tiles.openfreemap.org/sprites/ofm_f384/ofm',
    'glyphs': 'https://tiles.openfreemap.org/fonts/{fontstack}/{range}.pbf',
    'sources': {'openmaptiles': {'type': 'vector', 'url': 'https://tiles.openfreemap.org/planet'},
                'ne2_shaded': {'type': 'raster', 'maxzoom': 6, 'tileSize': 256,
                               'tiles': ['https://tiles.openfreemap.org/natural_earth/ne2sr/{z}/{x}/{y}.png']}},
    # Un fond uni, et une couche qui lit la source vectorielle : le worker de MapLibre demande alors des
    # tuiles au hub (404 sauf une, factice) ; rien ne sort de la machine.
    'layers': [{'id': 'fond', 'type': 'background', 'paint': {'background-color': '#d8e4cc'}},
               {'id': 'eau', 'type': 'fill', 'source': 'openmaptiles', 'source-layer': 'water', 'paint': {'fill-color': '#9cc0e0'}}],
}
TILEJSON = {'tilejson': '3.0.0', 'maxzoom': 14,
            'tiles': [f'https://tiles.openfreemap.org/planet/{VERSION}/{{z}}/{{x}}/{{y}}.pbf']}


def png_1x1():
    """Image PNG d'un pixel (pictogrammes factices du style)."""
    def bloc(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return (b'\x89PNG\r\n\x1a\n' + bloc(b'IHDR', struct.pack('>IIBBBBB', 1, 1, 8, 6, 0, 0, 0))
            + bloc(b'IDAT', zlib.compress(b'\0\0\0\0\0')) + bloc(b'IEND', b''))


# Mention d'origine des valeurs Open-Meteo (licence CC BY 4.0 : la source et la licence se citent avec
# leur adresse) : deux liens que la personne suit, jamais une ressource que la page charge. Même
# exception, et seulement celle-là, que tests/test_vigie_fichiers.c : dans coquille.js, chacun de
# ces deux appels écrit une fois est mis de côté ; toute autre adresse reste refusée.
MENTION_METEO = ('lien("https://open-meteo.com/"', 'lien("https://creativecommons.org/licenses/by/4.0/"')
# Lien présenté après confirmation, sans charger de ressource dans la page.
SIGNALEMENT = 'var url = new URL("https://github.com/rtk-community/rtkc-hub/issues/new");'
# Lien vers le guide de la sauvegarde, que la personne suit. Même exception que tests/test_vigie_fichiers.c.
GUIDE_SAUVEGARDE = 'var DOC = "https://github.com/rtk-community/rtkc-hub/blob/main/docs/exploitation.md#'
# Page « Assistant IA » : adresses d'exemple, écrites en toutes lettres dans l'aide de saisie et dans le
# refus, en français et en anglais. Ni lien, ni ressource. Même exception que tests/test_vigie_fichiers.c.
EXEMPLES_IA = ('Exemple : https://api.exemple.fr/v1"', 'Example: https://api.example.com/v1"',
               'ou https://api.exemple.fr/v1"', 'or https://api.example.com/v1"')
# Écran « Programmes utilisés » : le site officiel de chaque programme, un lien que l'administrateur suit,
# jamais une ressource. Même exception que tests/test_vigie_fichiers.c.
SITES_PROGRAMMES = ('["PostgreSQL", "https://www.postgresql.org/", ', '["MongoDB", "https://www.mongodb.com/", ',
                    '["Ginan", "https://github.com/GeoscienceAustralia/ginan", ', '["Open-Meteo", "https://open-meteo.com/", ',
                    '["nginx", "https://nginx.org/", ', '["Certbot", "https://certbot.eff.org/", ',
                    '["vbsd", "https://github.com/philippebourcier/millipede-vbs-service", ',
                    '["MRTKLIB", "https://github.com/h-shiono/MRTKLIB", ')
EXCEPTIONS = {'agents.js': EXEMPLES_IA, 'coquille.js': MENTION_METEO, 'serveur.js': (SIGNALEMENT,),
              'sauvegarde.js': (GUIDE_SAUVEGARDE,), 'mises-a-jour.js': SITES_PROGRAMMES}


def adresses_exterieures(dossier):
    """Adresses extérieures écrites dans les pages, scripts et styles de `dossier` (liste vide : aucune)."""
    externes = []
    for f in sorted(dossier.iterdir()):
        if f.suffix not in ('.html', '.js', '.css'):
            continue
        texte = f.read_text(errors='replace')
        for permis in EXCEPTIONS.get(f.name, ()):
            if texte.count(permis) != 1:
                externes.append(f'{f.name}: texte attendu une fois, vu {texte.count(permis)} fois : {permis}')
            texte = texte.replace(permis, ' ' * len(permis), 1)
        for m in re.finditer(r'(?:https?:)?//([a-z0-9.-]+\.[a-z]{2,})', texte):
            # Hôte comparé en entier : « www.w3.org.exemple.com » n'est pas un espace de noms XML.
            if m.group(1) in ('www.w3.org', 'www.opengis.net'):
                continue
            externes.append(f'{f.name}: {m.group(0)}')
    return externes


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


class Amont:
    """Faux tiles.openfreemap.org sur 127.0.0.1 : compte et note chaque chemin demandé."""

    def __init__(self):
        self.chemins = []
        amont = self

        class Gestion(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):  # noqa: N802
                amont.chemins.append(self.path)
                corps, mime, st = None, 'application/json', 200
                if self.path in ('/styles/liberty', '/styles/dark'):
                    corps = json.dumps(STYLE).encode()
                elif self.path == '/planet':
                    corps = json.dumps(TILEJSON).encode()
                elif self.path == f'/planet/{VERSION}/5/16/11.pbf':
                    corps, mime = TUILE, 'application/vnd.mapbox-vector-tile'
                elif self.path == '/fonts/Noto%20Sans%20Regular/0-255.pbf':
                    corps, mime = b'glyphes-factices', 'application/x-protobuf'
                elif self.path in ('/sprites/ofm_f384/ofm.json', '/sprites/ofm_f384/ofm@2x.json'):
                    corps = b'{}'
                elif self.path in ('/sprites/ofm_f384/ofm.png', '/sprites/ofm_f384/ofm@2x.png'):
                    corps, mime = png_1x1(), 'image/png'
                elif self.path == '/natural_earth/ne2sr/2/1/1.png':
                    corps, mime = b'\x89PNG' + b'\0' * (5 * 1024 * 1024), 'image/png'  # au-delà de 4 Mio
                else:
                    corps, mime, st = b'absent', 'text/plain', 404
                try:
                    self.send_response(st)
                    self.send_header('Content-Type', mime)
                    self.send_header('Content-Length', str(len(corps)))
                    self.end_headers()
                    self.wfile.write(corps)
                except (BrokenPipeError, ConnectionResetError):
                    pass  # réponse trop grosse : le hub coupe la connexion, c'est attendu

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Gestion)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def fermer(self):
        self.srv.shutdown()
        self.srv.server_close()


def brut(port, chemin, jeton=None):
    """GET : statut, en-têtes (minuscules), corps en octets."""
    tete = f'GET {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
    if jeton:
        tete += f'Authorization: Bearer {jeton}\r\n'
    with socket.create_connection(('127.0.0.1', port), timeout=60) as s:
        s.sendall(tete.encode() + b'\r\n')
        recu = b''
        while True:
            c = s.recv(65536)
            if not c:
                break
            recu += c
    tetes, _, corps = recu.partition(b'\r\n\r\n')
    lignes = tetes.decode('latin-1').split('\r\n')
    m = re.match(r'HTTP/1\.[01] (\d{3})', lignes[0])
    h = {}
    for ligne in lignes[1:]:
        k, _, v = ligne.partition(':')
        h[k.strip().lower()] = v.strip()
    if h.get('transfer-encoding', '').lower() == 'chunked':
        sortie, reste = b'', corps
        while reste:
            taille, _, reste = reste.partition(b'\r\n')
            n = int(taille.split(b';')[0], 16)
            if n == 0:
                break
            sortie += reste[:n]
            reste = reste[n + 2:]
        corps = sortie
    return (int(m.group(1)) if m else 0), h, corps


def origine(binaire, base_url, racine):
    """Hub neuf sans MH_FOND_CARTE_DEFAUT : fond allumé sans réglage écrit, puis éteint par l'administrateur."""
    print("== 0. allumé d'origine")
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_fond_origine')
    q = lambda sql: socle.psql(base_url, 'essai_fond_origine', sql)  # noqa: E731
    amont = Amont()
    h = socle.Hub(binaire, base_url, 'essai_fond_origine', racine / 'hub-origine',
                  {'ADMIN_PASSWORD': ADMIN, 'MH_FOND_CARTE_DIR': str(racine / 'cache-origine'), 'MH_FOND_CARTE_DEFAUT': '',
                   'MH_FOND_CARTE_AMONT_ESSAI': f'http://127.0.0.1:{amont.port}'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        _, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js == {'enabled': True, 'origin': 'defaut', 'default_enabled': True,
                                      'setting_unreadable': False, 'host': 'tiles.openfreemap.org'},
                 "réglage : allumé d'origine", json.dumps(js))
        verifier(amont.chemins == [], "allumé : aucune requête tant qu'aucune carte n'est ouverte", repr(amont.chemins))
        st, _, _ = brut(h.port, '/carte-fond/styles/liberty', admin)
        verifier(st == 200 and len(amont.chemins) == 1, "d'origine : style servi", f'{st}')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and q("SELECT count(*) FROM moderation_log WHERE action LIKE 'fond_carte%'") == '0',
                 "confirmer l'état d'origine : aucun changement journalisé", f'{st}')
        q("DELETE FROM settings WHERE key = 'vigie:fond_carte'")
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['origin'] == 'reglage' and js['default_enabled'] is True,
                 "éteint par l'administrateur", json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'fond_carte_off'") == '1', 'extinction journalisée')
        n0 = len(amont.chemins)
        st, _, _ = brut(h.port, '/carte-fond/styles/liberty', admin)
        verifier(st == 404 and len(amont.chemins) == n0, 'éteint : 404 sans requête', f'{st}')
    finally:
        rc = h.arreter()
        amont.fermer()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')


def jouer(binaire, base_url, racine):
    origine(binaire, base_url, racine)
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_fond')
    q = lambda sql: socle.psql(base_url, 'essai_fond', sql)  # noqa: E731
    amont = Amont()
    cache = racine / 'cache'
    h = socle.Hub(binaire, base_url, 'essai_fond', racine / 'hub',
                  # Politique de sécurité en mode bloquant (comme le dit test-hub-fond-carte.cjs) : un refus
                  # empêche alors vraiment le chargement, au lieu d'un simple rapport.
                  {'ADMIN_PASSWORD': ADMIN, 'MH_FOND_CARTE_DIR': str(cache), 'MH_MODE_DEMO': '1', 'MH_CSP_MODE': 'bloquant',
                   'MH_FOND_CARTE_AMONT_ESSAI': f'http://127.0.0.1:{amont.port}'})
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

        print('== 1. éteint par MH_FOND_CARTE_DEFAUT=0')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'setting_unreadable': False, 'host': 'tiles.openfreemap.org'},
                 'réglage : éteint, valeur par défaut, hôte annoncé', json.dumps(js))
        for chemin in ('/carte-fond/styles/liberty', '/carte-fond/planet', f'/carte-fond/planet/{VERSION}/5/16/11.pbf'):
            st, _, _ = brut(h.port, chemin, admin)
            verifier(st == 404, f'éteint : {chemin} → 404', f'{st}')
        verifier(amont.chemins == [], 'éteint : aucune requête vers l\'amont', repr(amont.chemins))
        verifier(not cache.exists() or not any(cache.iterdir()), 'éteint : cache vide')

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'réglage sans compte : 401', f'{st}')
        st, _, _ = brut(h.port, '/carte-fond/styles/liberty')
        verifier(st == 401, 'fond de carte sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=lect)
        verifier(st == 403, 'lecteur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True, 'host': 'ailleurs.example'}, jeton=admin)
        verifier(st == 400, 'champ inconnu refusé (400)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': 1}, jeton=admin)
        verifier(st == 400, 'mauvais type refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'vigie:fond_carte'") == '0',
                 'aucun réglage écrit par les refus')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'fond_carte_on'") == '1',
                 'allumage journalisé (journal de modération)')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js['enabled'] is True, 'lecteur : lit le réglage allumé')
        st, hd, corps = brut(h.port, '/carte-fond/styles/liberty', lect)
        txt = corps.decode(errors='replace')
        verifier(st == 200 and hd.get('content-type', '').startswith('application/json'), 'style : 200, JSON',
                 f'{st} {hd.get("content-type")}')
        verifier('tiles.openfreemap.org' not in txt and '"/carte-fond/sprites/ofm_f384/ofm"' in txt
                 and '"/carte-fond/planet"' in txt and '/carte-fond/fonts/{fontstack}/{range}.pbf' in txt,
                 'style réécrit : adresses du hub seulement', txt[:300])
        verifier(hd.get('x-fond-carte') == 'amont' and hd.get('cache-control') == 'private, max-age=86400',
                 'style : venu de l\'amont, cache privé du navigateur', json.dumps(hd))
        n0 = len(amont.chemins)
        st, hd, corps2 = brut(h.port, '/carte-fond/styles/liberty', lect)
        verifier(st == 200 and corps2 == corps and hd.get('x-fond-carte') == 'cache' and len(amont.chemins) == n0,
                 'style : deuxième lecture servie du cache, sans requête', f'{st} {hd.get("x-fond-carte")}')
        st, hd, corps = brut(h.port, '/carte-fond/planet', lect)
        txt = corps.decode(errors='replace')
        verifier(st == 200 and f'/carte-fond/planet/{VERSION}/{{z}}/{{x}}/{{y}}.pbf' in txt and 'openfreemap' not in txt,
                 'TileJSON réécrit', txt[:200])
        st, hd, corps = brut(h.port, f'/carte-fond/planet/{VERSION}/5/16/11.pbf', lect)
        verifier(st == 200 and corps == TUILE and hd.get('content-type') == 'application/vnd.mapbox-vector-tile',
                 'tuile : octet pour octet, type des tuiles vectorielles', f'{st} {len(corps)} {hd.get("content-type")}')
        n0 = len(amont.chemins)
        st, hd, corps = brut(h.port, f'/carte-fond/planet/{VERSION}/5/16/11.pbf', admin)
        verifier(st == 200 and corps == TUILE and hd.get('x-fond-carte') == 'cache' and len(amont.chemins) == n0,
                 'tuile : reprise du cache sans requête')
        st, hd, corps = brut(h.port, '/carte-fond/fonts/Noto%20Sans%20Regular/0-255.pbf', lect)
        verifier(st == 200 and corps == b'glyphes-factices', 'polices : espaces encodées vers l\'amont', f'{st}')
        verifier('/fonts/Noto%20Sans%20Regular/0-255.pbf' in amont.chemins, 'amont : chemin des polices encodé',
                 repr(amont.chemins))

        print('== 4. chemins refusés, réponses refusées')
        n0 = len(amont.chemins)
        refuses = ['/carte-fond/styles/autre', '/carte-fond/styles/liberty/', '/carte-fond/..%2fetc%2fpasswd',
                   '/carte-fond/%2e%2e/%2e%2e/etc/passwd', '/carte-fond/planet/x/1/0/0.pbf',
                   f'/carte-fond/planet/{VERSION}/15/0/0.pbf', f'/carte-fond/planet/{VERSION}/2/4/0.pbf',
                   f'/carte-fond/planet/{VERSION}/05/1/1.pbf', '/carte-fond/natural_earth/ne2sr/7/0/0.png',
                   '/carte-fond/fonts/Arial/0-255.pbf', '/carte-fond/fonts/Noto%20Sans%20Regular/1-256.pbf',
                   '/carte-fond/sprites/OFM/ofm.json', '/carte-fond/http:%2f%2f169.254.169.254%2flatest',
                   '/carte-fond/styles/liberty?x=1', '/carte-fond/planet%3Fa', '/carte-fond/styles%5cliberty',
                   '/carte-fond/']
        for chemin in refuses:
            st, _, _ = brut(h.port, chemin, admin)
            verifier(st == 404, f'refusé : {chemin} → 404', f'{st}')
        verifier(len(amont.chemins) == n0, 'chemins refusés : aucune requête vers l\'amont',
                 repr(amont.chemins[n0:]))
        st, _, corps = brut(h.port, '/carte-fond/natural_earth/ne2sr/2/1/1.png', lect)
        verifier(st == 502 and len(corps) < 4096, 'réponse de plus de 4 Mio : 502, rien de relayé', f'{st} {len(corps)}')
        st, _, _ = brut(h.port, '/carte-fond/sprites/autre/ofm.json', lect)
        verifier(st == 404, '404 de l\'amont : 404', f'{st}')
        fichiers = sorted(cache.iterdir()) if cache.exists() else []
        verifier(len(fichiers) == 4 and all(re.fullmatch(r'[0-9a-f]{64}\.bin', f.name) for f in fichiers),
                 'cache : 4 fichiers nommés par empreinte (ni trop gros ni 404 gardés)', repr([f.name for f in fichiers]))
        verifier(all(stat.S_IMODE(f.stat().st_mode) == 0o600 for f in fichiers), 'cache : fichiers privés (0600)')
        verifier(all(b'tiles.openfreemap.org' not in f.read_bytes() for f in fichiers),
                 'cache : JSON rangé déjà réécrit')

        print('== 5. éteindre')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False, 'réglage éteint', json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'fond_carte_off'") == '1',
                 'extinction journalisée')
        n0 = len(amont.chemins)
        for chemin in ('/carte-fond/styles/liberty', f'/carte-fond/planet/{VERSION}/5/16/11.pbf'):
            st, _, _ = brut(h.port, chemin, admin)
            verifier(st == 404, f'éteint de nouveau : {chemin} → 404 (même en cache)', f'{st}')
        verifier(len(amont.chemins) == n0, 'éteint : aucune requête vers l\'amont')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'vigie:fond_carte'")
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteint, signalé', json.dumps(js))
        st, _, _ = brut(h.port, '/carte-fond/styles/liberty', admin)
        verifier(st == 404 and len(amont.chemins) == n0, 'valeur illisible : 404 sans requête', f'{st}')

        print('== 6. MapLibre servi par le hub')
        dossier = Path(socle.donnees_hub.statique()) / 'vendor' / 'maplibre'
        for nom, mime in (('maplibre-gl.mjs', 'text/javascript'), ('maplibre-gl-worker.mjs', 'text/javascript'),
                          ('maplibre-gl.css', 'text/css'), ('LICENSE.txt', 'text/plain')):
            st, hd, corps = brut(h.port, f'/vendor/maplibre/{nom}')
            verifier(st == 200 and corps == (dossier / nom).read_bytes() and hd.get('content-type', '').startswith(mime),
                     f'/vendor/maplibre/{nom} : octet pour octet ({mime})', f'{st} {hd.get("content-type")}')
        # Le worker de MapLibre prend la politique de sa propre réponse : il doit pouvoir lire les tuiles
        # sur le hub (connect-src 'self'), et rien d'autre ; les autres fichiers gardent la politique par défaut.
        politique = lambda hd: hd.get('content-security-policy') or hd.get('content-security-policy-report-only') or ''
        _, hd, _ = brut(h.port, '/vendor/maplibre/maplibre-gl-worker.mjs')
        pw = politique(hd)
        verifier("connect-src 'self'" in pw and pw.startswith("default-src 'none'") and 'http' not in pw and "'unsafe" not in pw,
                 'worker de MapLibre : lecture des tuiles sur le hub seulement', pw)
        _, hd, _ = brut(h.port, '/vendor/maplibre/maplibre-gl.mjs')
        verifier('connect-src' not in politique(hd), 'maplibre-gl.mjs : politique par défaut des fichiers', politique(hd))
        for nom in ('README.md', '..%2fecharts%2fecharts.min.js', 'maplibre-gl.js', 'maplibre-gl.mjs.map'):
            st, _, _ = brut(h.port, f'/vendor/maplibre/{nom}')
            verifier(st == 404, f'/vendor/maplibre/{nom} : 404', f'{st}')
        sha = hashlib.sha256((dossier / 'maplibre-gl.mjs').read_bytes()).hexdigest()
        verifier(sha == '1ce86186e195e19e7c85ca7245183b3d939bd41d393b2345ba77361ddee72361',
                 'maplibre-gl.mjs : empreinte de la version 6.23.0 livrée', sha)

        print('== 6 bis. dans Chromium (mode démonstration ; scripts/test-hub-fond-carte.cjs)')
        pbf0 = {c for c in amont.chemins if c.endswith('.pbf') and c.startswith('/planet/')}
        q("DELETE FROM settings WHERE key = 'vigie:fond_carte'")
        if shutil.which('node'):
            r = subprocess.run(['node', str(ICI.parent.parent / 'scripts' / 'test-hub-fond-carte.cjs'), '--hub',
                                f'http://127.0.0.1:{h.port}', '--mdp', ADMIN], cwd=ICI.parent.parent, timeout=900,
                               env={**os.environ, 'TZ': 'UTC'})
            verifier(r.returncode == 0, f'Vigie dans Chromium : éteint d\'abord, noms au zoom, fond allumé (code {r.returncode})')
            # Tuiles vectorielles demandées par le worker de MapLibre (le navigateur, par le hub) : sans elles,
            # le fond reste vide (politique du worker, routes_static.c).
            pbf = {c for c in amont.chemins if c.endswith('.pbf') and c.startswith('/planet/')} - pbf0
            verifier(len(pbf) > 0, f'Chromium : tuiles vectorielles du fond lues par le hub ({len(pbf)})', repr(sorted(pbf)[:3]))
        else:
            verifier(False, 'node absent : essai dans Chromium impossible')
        verifier(all(p.startswith(('/styles/', '/planet', '/sprites/', '/fonts/', '/natural_earth/')) for p in amont.chemins),
                 'amont : seulement des chemins de la liste blanche', repr(sorted(set(amont.chemins))[:10]))
    finally:
        rc = h.arreter()
        amont.fermer()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')

    print('== 7. pages de Vigie sans adresse extérieure')
    vigie = ICI / 'vigie'
    externes = adresses_exterieures(vigie)
    verifier(not externes, 'vigie/ : aucune adresse extérieure (hors espaces de noms XML, mention météo, liens de signalement, du guide et des programmes utilisés)',
             '; '.join(externes[:8]))
    # Contre-épreuve des exceptions de coquille.js, serveur.js et sauvegarde.js (meteo.js n'en a aucune), sur des copies
    # fautives : une adresse de plus, un texte permis écrit deux fois, un texte permis ailleurs que dans son fichier. La copie
    # sans faute passe : chaque refus vient donc bien de la faute ajoutée.
    coquille = (vigie / 'coquille.js').read_text(errors='replace')
    maitre = (vigie / 'meteo.js').read_text(errors='replace')
    rapport = (vigie / 'serveur.js').read_text(errors='replace')
    guide = (vigie / 'sauvegarde.js').read_text(errors='replace')
    verifier('<a href="\' + DOC + \'" target="_blank" rel="noopener noreferrer">' in guide and guide.count('DOC') == 2,
             'sauvegarde.js : l\'adresse du guide ne sert qu\'au lien')
    programmes = (vigie / 'mises-a-jour.js').read_text(errors='replace')
    agents = (vigie / 'agents.js').read_text(errors='replace')
    verifier(not adresses_exterieures(vigie) and all(agents.count(x) == 1 for x in EXEMPLES_IA), 'agents.js : chaque exemple écrit une fois')
    with tempfile.TemporaryDirectory() as d:
        (Path(d) / 'coquille.js').write_text(coquille)
        (Path(d) / 'meteo.js').write_text(maitre)
        (Path(d) / 'serveur.js').write_text(rapport)
        (Path(d) / 'sauvegarde.js').write_text(guide)
        (Path(d) / 'agents.js').write_text(agents)
        vues = adresses_exterieures(Path(d))
        verifier(not vues, 'contre-épreuve : les cinq fichiers sans faute passent', repr(vues))
    for quoi, nom, texte in (
            ('une autre adresse dans agents.js', 'agents.js', agents + '\nfetch("https://api.exemple.fr/v1/x");'),
            ('un exemple écrit deux fois', 'agents.js', agents + '\nvar x = "' + EXEMPLES_IA[0] + ';'),
            ('un exemple dans un autre fichier', 'meteo.js', maitre + '\nvar x = "' + EXEMPLES_IA[1] + ';'),
            ('un autre site dans mises-a-jour.js', 'mises-a-jour.js', programmes + '\nvar x = "https://nginx.org/autre";\n'),
            ('le site d\'un programme changé', 'mises-a-jour.js', programmes.replace('https://nginx.org/', 'https://nginx.example.org/')),
            ('le site d\'un programme dans un autre fichier', 'meteo.js', maitre + '\nvar x = ' + SITES_PROGRAMMES[4] + '1];\n'),
            ('un second lien de signalement', 'serveur.js', rapport + '\n' + SIGNALEMENT),
            ('une destination différente', 'serveur.js', rapport.replace('github.com/', 'example.org/')),
            ('le lien dans un autre fichier', 'coquille.js', coquille + '\n' + SIGNALEMENT),
            ('une ressource en plus', 'serveur.js', rapport + '\nfetch("https://example.org/");'),
            ('un second lien vers le guide', 'sauvegarde.js', guide + '\n' + GUIDE_SAUVEGARDE + '";\n'),
            ('un guide sur un autre site', 'sauvegarde.js', guide.replace('github.com/', 'example.org/')),
            ('un guide sur une autre page', 'sauvegarde.js', guide.replace('/docs/exploitation.md', '/docs/autre.md')),
            ('le lien du guide dans un autre fichier', 'serveur.js', rapport + '\n' + GUIDE_SAUVEGARDE + '";\n'),
            ('une ressource en plus dans sauvegarde.js', 'sauvegarde.js', guide + '\nfetch("https://github.com/x");\n'),
            ('un exemple d\'adresse écrit deux fois', 'agents.js', agents + '\nvar x = { ' + EXEMPLES_IA[1] + ' };\n'),
            ('un exemple d\'adresse dans un autre fichier', 'serveur.js', rapport + '\nvar x = { ' + EXEMPLES_IA[1] + ' };\n'),
            ('une ressource à l\'adresse d\'un exemple', 'agents.js', agents + '\nfetch("https://api.exemple.fr/v1");\n'),
            ('une autre adresse dans agents.js', 'agents.js', agents.replace('api.exemple.fr', 'api.exemple.org')),
            ('une autre adresse dans coquille.js', 'coquille.js', coquille + '\nvar x = "https://exemple.org/";\n'),
            ('un lien de la mention écrit deux fois', 'coquille.js', coquille + '\nvar y = ' + MENTION_METEO[0] + ', "x");\n'),
            ('un lien de la mention dans un autre fichier', 'meteo.js', maitre + '\nvar z = ' + MENTION_METEO[1] + ', "x");\n'),
            ('une autre adresse dans meteo.js', 'meteo.js', maitre + '\nvar x = "https://exemple.org/";\n'),
            ('une adresse de service météo posée par la page', 'meteo.js',
             maitre + '\nvar ADRESSE_EN_LIGNE = "https://api.open-meteo.com/v1/forecast?";\n'),
            ('la même adresse hors de la mention', 'coquille.js', coquille + '\nvar w = "https://open-meteo.com/";\n')):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / 'coquille.js').write_text(coquille)
            (Path(d) / 'meteo.js').write_text(maitre)
            (Path(d) / 'serveur.js').write_text(rapport)
            (Path(d) / 'sauvegarde.js').write_text(guide)
            (Path(d) / 'agents.js').write_text(agents)
            (Path(d) / nom).write_text(texte)
            vues = adresses_exterieures(Path(d))
            verifier(bool(vues), f'contre-épreuve : {quoi} reste refusé', repr(vues))
    for page in ('bases.html', 'accueil.html', 'rovers-carte.html', 'vbs.html'):
        verifier('<script src="fond-carte.js" defer></script>' in (vigie / page).read_text(),
                 f'{page} charge fond-carte.js')
    fc = (vigie / 'fond-carte.js').read_text()
    verifier('"/carte-fond/styles/"' in fc and '/vendor/maplibre/maplibre-gl.mjs' in fc and 'openfreemap.org' not in fc,
             'fond-carte.js : style et MapLibre lus sur le hub seulement')

    print('== 8. journal du hub')
    texte = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('fond de carte OpenFreeMap : réglage allumé' in texte, 'journal : allumage noté')
    verifier('fond de carte OpenFreeMap : réglage éteint' in texte, 'journal : extinction notée')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-fond-carte-'))
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_fond_carte : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
