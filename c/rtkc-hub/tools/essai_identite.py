#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Annonce, identités du serveur et préparation des installations, en boucle locale."""
import hashlib
import http.client
import json
import os
import runpy
import secrets
import socket
import ssl
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
from essai_noms_montages_http import socle, requete, verifier, login  # noqa: E402
import banc  # noqa: E402


def jouer(d):
    adresse = ICI.parents[2] / 'deploy/adresse-stations.py'
    preparer = runpy.run_path(str(adresse))['preparer']
    lan = preparer("HUB_LAN_ADDR=192.168.10.1\nHUB_TLS_ADMIN=open")
    verifier("HUB_TLS_ADMIN=open" in lan and "HUB_TLS_SANS=192.168.10.1," in lan, "installation locale")
    vps = preparer(lan + "PUBLIC_API_NAME=hub.example\nHUB_TLS_PUBLISH_LAN=192.0.2.1\n")
    verifier('HUB_TLS_ADMIN=open' in vps and 'HUB_TLS_SANS=hub.example,' in vps and
             ',192.0.2.1\n' in vps and preparer(vps) == vps, 'identités et choix explicite conservés')
    verifier('HUB_TLS_ADMIN=vpn' in preparer('HUB_LAN_ADDR=0.0.0.0'), 'publication sur toutes les interfaces')
    ip = preparer("HUB_TLS_SANS=127.0.0.1,192.168.10.1\nHUB_TLS_PUBLISH_LAN=192.0.2.1")
    verifier(ip.startswith('HUB_TLS_SANS=192.0.2.1,') and 'HUB_TLS_ADMIN=vpn' in ip, 'adresse publiée en tête')
    maison = preparer(lan + 'PUBLIC_API_NAME=hub.example.\t# commentaire\n')
    verifier('HUB_TLS_SANS=192.168.10.1,' in maison and ',hub.example\n' in maison and
             'HUB_TLS_ADMIN=open' in maison and preparer(maison) == maison, 'nom public et adresse locale')
    for local in ('localhost', 'poste.home.arpa', 'poste.fritz.box', '100.70.1.1'):
        verifier('HUB_TLS_ADMIN=' not in preparer('HUB_LAN_ADDR=' + local), 'adresse locale ' + local)
    double = preparer('HUB_TLS_SANS=ancien.example\nHUB_TLS_SANS=dernier.example\nHUB_TLS_PUBLISH_LAN=[2001:db8::1]')
    verifier('HUB_TLS_SANS=2001:db8::1,dernier.example' in double, 'IPv6 et dernière définition')
    for invalide in ['hub..example', 'hub.example-', 'hub.123', 'hub:.example']:
        try:
            preparer('PUBLIC_API_NAME=' + invalide)
        except SystemExit as erreur:
            verifier(invalide in str(erreur) and 'PUBLIC_API_NAME' in str(erreur), 'nom expliqué')
            continue
        raise AssertionError('nom invalide accepté')
    with tempfile.TemporaryDirectory() as test:
        fichier = Path(test) / '.env'
        fichier.write_text('PUBLIC_API_NAME=hub..example\n')
        r = subprocess.run([sys.executable, '-I', str(adresse), '--mise-a-jour'], cwd=test, capture_output=True)
        verifier(not r.returncode and b'PUBLIC_API_NAME' in r.stderr and
                 fichier.read_text() == 'PUBLIC_API_NAME=hub..example\n', 'mise à jour sans modification')
        fichier.write_text('HUB_TLS_ADMIN=open\nHUB_TLS_PUBLISH_LAN=192.0.2.1\n')
        r = subprocess.run([sys.executable, '-I', str(adresse), '--mise-a-jour'], cwd=test, capture_output=True)
        verifier(not r.returncode and b'HUB_TLS_ADMIN=open' in r.stderr and b'.env' in r.stdout and
                 'HUB_TLS_ADMIN=open' in fichier.read_text(), 'choix conservé et changement signalé')
    url, db = os.environ['MH_PUB_DB_URL'], 'essai_identite'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')
    port = socle.port_libre()
    mdp = secrets.token_urlsafe(24)
    h = socle.Hub(Path(sys.argv[1]).resolve(), url, db, d,
                  {'ADMIN_PASSWORD': mdp, 'HUB_TLS_BIND': f'127.0.0.1:{port}',
                   'HUB_TLS_SANS': 'hub.example,127.0.0.1', 'HUB_TLS_ADMIN': 'vpn'})
    try:
        verifier(h.attendre(), 'hub démarré')
        ca = d / 'tls' / 'ca.pem'
        empreinte = hashlib.sha256(ssl.PEM_cert_to_DER_cert(ca.read_text())).digest().hex(':').upper()
        code, annonce = requete(h.port, 'GET', '/.well-known/rtkc-hub')
        verifier(code == 200 and annonce.get('ca_fingerprint_sha256') == empreinte, 'empreinte de la même autorité')
        s, auth = login(h.port, 'admin', mdp, '127.0.0.1')
        verifier(s == 200, 'accès local')
        code, liste = requete(h.port, 'GET', '/api/v1/pairing', jeton=auth['token'])
        verifier(code == 200 and liste['station_url'] == f'https://hub.example:{port}', 'adresse à saisir')
        ctx = ssl.create_default_context(cafile=str(ca))
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        for nom in ('127.0.0.1', 'hub.example', 'absent.example'):
            try:
                with socket.create_connection(('127.0.0.1', port), 5) as s, ctx.wrap_socket(s, server_hostname=nom) as tls:
                    verifier(nom != 'absent.example', f'{nom} accepté')
                    if nom == 'hub.example':
                        contenu = json.dumps({'station_pub': banc.cle_station('Adresse')[1],
                                              'commit': hashlib.sha256(secrets.token_bytes(16)).hexdigest()}).encode()
                        ligne = (f'POST /api/v1/pairing HTTP/1.1\r\nHost: {nom}:{port}\r\n'
                                 f'Content-Type: application/json\r\nContent-Length: {len(contenu)}\r\n\r\n')
                        tls.sendall(ligne.encode() + contenu)
                        with http.client.HTTPResponse(tls) as reponse:
                            reponse.begin()
                            verifier(reponse.status == 201, f'demande au nom annoncé : {reponse.status}')
                            reponse.read()
            except ssl.SSLCertVerificationError as e:
                verifier(nom == 'absent.example' and e.verify_code == 62, 'nom absent refusé')
    finally:
        verifier(h.arreter() == 0, 'arrêt propre')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as dossier:
        jouer(Path(dossier))
