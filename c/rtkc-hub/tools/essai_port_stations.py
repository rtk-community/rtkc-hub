#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Ce que sert le port des Stations (8443) à internet, HUB_TLS_ADMIN=vpn, sur la boucle locale.

Le pare-feu d'un serveur loué ouvre ce port à internet (deploy/pare-feu, PARE_FEU_TLS_INTERNET) : cet
essai tient la condition. Hub C seul, base jetable. Le client se présente depuis l'adresse de la
machine (ni boucle locale, ni tunnel), avec un vrai jeton d'administrateur, puis sans jeton, sur TOUTES
les routes de src/routes_table.c :

  - une route répond 403 ou 401, ou elle est dans OUVERTES ci-dessous ; une route nouvelle, servie sans
    compte, fait donc échouer l'essai tant qu'on ne l'a pas ajoutée ici, exprès ;
  - la connexion des comptes et /metrics sont refusées ;
  - témoins : par la boucle locale, qui vaut le tunnel, les mêmes demandes répondent.

Puis les places : quand cette adresse a pris sa part, le port d'administration et le tunnel répondent
toujours, les places sont rendues au bout du délai, le refus est au journal ; et de même avec peu de
descripteurs de fichier.

  tools/base_jetable.sh python3 -I tools/essai_port_stations.py [--c build/mh-backoffice-san]
"""
import argparse
import http.client
import json
import os
import re
import resource
import secrets
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

# Seules routes servies sans compte à une adresse quelconque.
OUVERTES = {
    # Stations et Decipede : appairage, invitation ; ensuite, jeton de station (401 sans lui).
    'POST /api/v1/pairing', 'GET /api/v1/pairing/{id}', 'POST /api/v1/pairing/{id}/reveal',
    'POST /api/v1/pairing/{id}/confirm', 'POST /api/v1/pairing/{id}/withdraw', 'POST /api/v1/station-enrollment/{id}',
    'GET /api/v1/decipede/{token}/config.json', 'POST /api/v1/decipede/{token}/telemetry',
    'GET /api/v1/decipede/{token}/firmware.json', 'GET /api/v1/decipede/{token}/firmware/{name}',
    'POST /api/v1/reports',
    # Rovers et inscription d'une base : routes publiques, limitées par adresse.
    'POST /api/v1/register', 'GET /api/v1/rover/bases', 'GET /api/v1/rover/bases/{mp}', 'GET /api/v1/rover/advice',
    'POST /api/v1/rover/advice', 'GET /api/v1/rover/ntrip/{mount}', 'POST /api/v1/rover/ws-ticket',
    'POST /api/v1/rover-self/account', 'POST /api/v1/rover-self/password',
    # Identité du hub, sonde, rapports du navigateur.
    'GET /health', 'GET /.well-known/rtkc-hub', 'GET /api/v1/meta', 'GET /api/v1/branding', 'GET /api/v1/branding/name',
    'GET /api/v1/legal/{kind}/public', 'POST /api/v1/security/csp-reports',
    # Code source de la version servie (AGPL-3.0, article 13) : renvoi vers une adresse fixe, sans lecture.
    'GET /source',
    # Pages et fichiers livrés avec le hub, sans donnée ; pages publiques, éteintes par défaut.
    'GET /', 'GET /help', 'GET /manuel', 'GET /aide', 'GET /vie-privee', 'GET /rover', 'GET /rover-app.js', 'GET /rover-links.js',
    'GET /rover.webmanifest', 'GET /rover-icon.svg', 'GET /rover-sw.js', 'GET /rover-vigie.webmanifest',
    'GET /rover-vigie-icone.svg', 'GET /rover-vigie-sw.js', 'GET /charte.css', 'GET /i18n/{name}', 'GET /geo/{*name}',
    'GET /polices/{*name}', 'GET /vigie/{*name}', 'GET /vendor/leaflet/{*name}', 'GET /vendor/echarts/{*name}',
    'GET /vendor/maplibre/{*name}', 'GET /points-de-montage', 'GET /etat', 'GET /couverture', 'GET /couverture.geojson',
    'GET /recepteurs', 'GET /bilan', 'GET /manuel/incidents/{fiche}',
}

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def psql(pg, base, sql):
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg), '-U', 'postgres', '-d', base,
                    '-v', 'ON_ERROR_STOP=1', '-c', sql], check=True, capture_output=True, timeout=60)


def adresse_machine():
    """L'adresse de la machine sur son réseau (route par défaut) ; « connect » en UDP n'envoie rien."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect(('192.0.2.1', 9))
        return s.getsockname()[0]


def arreter(hub):
    """Une seule fois par hub."""
    if hub.journal.closed:
        return
    rc = hub.arreter()
    journal = Path(hub.journal.name).read_text(errors='replace')
    m = re.search('AddressSanitizer|runtime error|LeakSanitizer', journal)
    verifier('arrêt propre, journal sans rapport d\'assainisseur', rc == 0 and not m,
             f'code {rc} {journal[m.start():m.start() + 1500] if m else journal[-300:]}')


def en_attente(ip, tls, n):
    """n connexions TCP depuis `ip`, sans un octet ; moins si le port ne répond plus (trois de suite)."""
    prises, sourd = [], 0
    for _ in range(n):
        if sourd == 3:
            break
        s = socket.socket()
        s.settimeout(3)
        try:
            s.bind((ip, 0))
            s.connect(('127.0.0.1', tls))
            prises.append(s)
            sourd = 0
        except OSError:
            s.close()
            sourd += 1
    return prises


def ouvertes(prises):
    n = 0
    for s in prises:
        s.setblocking(False)
        try:
            s.recv(1)
        except BlockingIOError:
            n += 1
        except OSError:
            pass
    return n


def places(repond, ip, tls, ctx, hub):
    """Part de l'adresse, délai de la première requête, et connexion qui a déjà servi."""
    servie = http.client.HTTPSConnection('127.0.0.1', tls, context=ctx, timeout=30, source_address=(ip, 0))
    servie.request('GET', '/health')
    servie.getresponse().read()
    lente = ctx.wrap_socket(socket.create_connection(('127.0.0.1', tls), 10, (ip, 0)), server_hostname='127.0.0.1')
    lente.sendall(b'GET /health HTTP/1.1\r\n')
    debut = time.monotonic()
    prises = en_attente(ip, tls, 4200)
    time.sleep(1)
    print(f'  {len(prises)} connexions en attente depuis une adresse, {ouvertes(prises)} tenues par le hub')
    verifier('le port d\'administration répond toujours', repond(None) == 200, str(repond(None)))
    verifier('le tunnel (ici la boucle locale) aussi', repond('127.0.0.1') == 200, str(repond('127.0.0.1')))
    verifier('128 connexions au plus pour une adresse', ouvertes(prises) <= 128, str(ouvertes(prises)))
    ferme = None
    while ferme is None and time.monotonic() - debut < 40:
        try:
            lente.sendall(b'X-A: b\r\n')
            time.sleep(1)
        except OSError:
            ferme = time.monotonic() - debut
    verifier('première requête incomplète : fermée au bout du délai', ferme is not None and ferme < 25, str(ferme))
    verifier('connexions en attente : places rendues', ouvertes(prises) == 0, str(ouvertes(prises)))
    verifier('cette adresse est de nouveau servie', repond(ip) == 200, str(repond(ip)))
    try:
        servie.request('GET', '/health')
        encore = servie.getresponse().status
    except (OSError, http.client.HTTPException) as e:
        encore = type(e).__name__
    verifier('une connexion qui a déjà servi reste ouverte', encore == 200, str(encore))
    refus = [x for x in Path(hub.journal.name).read_text(errors='replace').split('\n') if 'refusée : trop de connexions' in x]
    verifier('refus au journal, une seule fois, adresse abrégée', len(refus) == 1 and ip not in refus[0], str(refus[:3]))
    for s in (*prises, lente, servie):
        s.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_port_stations : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    ip = adresse_machine()
    if ip.startswith(('127.', '10.88.0.')):
        sys.exit(f'essai_port_stations : il faut une adresse hors de la boucle locale et du tunnel ({ip})')
    racine = Path(tempfile.mkdtemp(prefix='essai-port-stations.'))
    st = {'pg_port': int(m.group(1)), 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    psql(st['pg_port'], 'postgres', 'CREATE ROLE hub LOGIN')
    psql(st['pg_port'], 'postgres', 'CREATE DATABASE hub_essai OWNER hub')
    port, tls = banc.port_libre(), banc.port_libre()
    env = banc.env_hub(st, 'hub_essai', port, racine)
    env.update(HUB_TLS_BIND=f'127.0.0.1:{tls}', HUB_TLS_SANS='127.0.0.1', HUB_TLS_ADMIN='vpn')
    def repond(source):
        try:
            return appel('GET', '/health', source=source)[0]
        except (OSError, http.client.HTTPException) as e:
            return type(e).__name__

    resource.setrlimit(resource.RLIMIT_NOFILE, (resource.getrlimit(resource.RLIMIT_NOFILE)[1],) * 2)

    def lancer(nom, limite):
        """Le hub avec une limite de descripteurs : « -S -n 1024 », celle d'un Docker récent."""
        lanceur = racine / 'lancer.sh'
        lanceur.write_text(f'#!/bin/sh\nulimit {limite}\nexec "{Path(args.c).resolve()}"\n')
        lanceur.chmod(0o700)
        return banc.Hub(nom, lanceur, env, port, racine)
    hub = lancer('c-port-stations', '-S -n 1024')

    def appel(methode, chemin, jeton=None, source=ip, corps=b'{}'):
        """Par l'HTTPS des Stations, depuis `source` ; None : par le port d'administration."""
        if source:
            c = http.client.HTTPSConnection('127.0.0.1', tls, context=ctx, timeout=30, source_address=(source, 0))
        else:
            c = http.client.HTTPConnection('127.0.0.1', port, timeout=30)
        t = {'Content-Type': 'application/json'}
        if jeton:
            t['Authorization'] = f'Bearer {jeton}'
        try:
            c.request(methode, chemin, body=None if methode == 'GET' else corps, headers=t)
            r = c.getresponse()
            return r.status, r.read()
        finally:
            c.close()

    try:
        hub.attendre(120)
        ctx = ssl.create_default_context(cafile=str(next(racine.rglob('ca.pem'))))
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        identite = json.dumps({'username': 'admin', 'password': st['admin_password']}).encode()
        s, v = appel('POST', '/api/v1/auth/login', corps=identite)
        verifier('connexion avec le bon mot de passe : refusée', s == 403, str(s))
        s, v = appel('POST', '/api/v1/auth/login', source='127.0.0.1', corps=identite)
        verifier('témoin : la même connexion par la boucle locale réussit', s == 200, str(s))
        admin = json.loads(v)['token']
        verifier('témoin : ce jeton lit les bases par la boucle locale', appel('GET', '/api/v1/bases', admin, '127.0.0.1')[0] == 200)
        for jeton in (admin, None):
            verifier(f'/metrics {"avec" if jeton else "sans"} jeton : refusé', appel('GET', '/metrics', jeton)[0] == 403)
        verifier('témoins : /metrics par la boucle locale et par le port d\'administration',
                 [appel('GET', '/metrics', source=x)[0] for x in ('127.0.0.1', None)] == [200, 200])
        # La fiche est une page du manuel, identique avec ou sans compte.
        fiche = '/manuel/incidents/base-muette'
        statut, texte = appel('GET', fiche, source=None)
        verifier('fiche du manuel présente', statut == 200 and b'base-muette' in texte, str(statut))
        for compte in (None, admin):
            verifier('même fiche statique pour tous', appel('GET', fiche, compte) == (200, texte))
            verifier('fiche absente du manuel', appel('GET', '/manuel/incidents/1', compte)[0] == 404)
        table = (ICI.parent / 'src' / 'routes_table.c').read_text()
        routes = re.findall(r'^\t\{"([A-Z]+)", "([^"]+)", mh_h_', table, re.M)
        verifier('table des routes lue en entier', len(routes) > 500 and OUVERTES <= {f'{a} {b}' for a, b in routes},
                 f'{len(routes)} routes ; absentes : {sorted(OUVERTES - {f"{a} {b}" for a, b in routes})}')
        fautes, refusees = [], 0
        for methode, motif in routes:
            chemin = re.sub(r'\{\*?\w+\}', '1', motif)
            codes = [appel(methode, chemin, j)[0] for j in (admin, None)]
            refusees += codes == [403, 403]
            if f'{methode} {motif}' not in OUVERTES and not set(codes) <= {401, 403}:
                fautes.append(f'{methode} {motif} {codes}')
        verifier(f'{len(routes)} routes : aucune ne répond hors du tunnel, sauf les {len(OUVERTES)} déclarées', not fautes, ' ; '.join(fautes))
        verifier('témoin : les routes des comptes sont refusées par la garde', refusees > 400, str(refusees))
        places(repond, ip, tls, ctx, hub)
        arreter(hub)
        print('Hub limité à 600 descripteurs de fichier')
        env['HUB_MAX_CONNECTIONS_PER_IP'] = '0'  # ici, une seule adresse prend toute la part du port
        hub = lancer('c-peu-de-descripteurs', '-n 600')
        hub.attendre(120)
        prises = en_attente(ip, tls, 700)
        time.sleep(1)
        verifier('le port d\'administration répond toujours', repond(None) == 200, str(repond(None)))
        journal = Path(hub.journal.name).read_text(errors='replace')
        verifier('dit au journal, sans écoute suspendue', '600 descripteurs de fichier au plus' in journal
                 and 'HTTPS des Stations plein' in journal and 'écoute suspendue' not in journal, journal[-600:])
        for s in prises:
            s.close()
    finally:
        arreter(hub)
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_port_stations : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
