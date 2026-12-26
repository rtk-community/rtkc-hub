#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Annonce, identités du serveur et préparation des installations, en boucle locale."""
import hashlib
import os
import runpy
import secrets
import socket
import ssl
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
from essai_noms_montages_http import socle, requete, verifier, login  # noqa: E402


def jouer(d):
    preparer = runpy.run_path(str(ICI.parents[2] / 'deploy/adresse-stations.py'))['preparer']
    lan = preparer("HUB_LAN_ADDR=192.168.10.1\nHUB_TLS_ADMIN=open")
    verifier("HUB_TLS_ADMIN=open" in lan and ",192.168.10.1" in lan, "installation locale")
    vps = preparer(lan + "PUBLIC_API_NAME=hub.example\nHUB_TLS_PUBLISH_LAN=192.0.2.1\n")
    verifier('HUB_TLS_ADMIN=vpn' in vps and 'HUB_TLS_SANS=hub.example,' in vps and
             ',192.0.2.1\n' in vps and preparer(vps) == vps, 'identités conservées à la mise à jour')
    verifier('HUB_TLS_ADMIN=vpn' in preparer('HUB_LAN_ADDR=0.0.0.0'), 'publication sur toutes les interfaces')
    ip = preparer("HUB_TLS_SANS=127.0.0.1,192.168.10.1\nHUB_TLS_PUBLISH_LAN=192.0.2.1")
    verifier(ip.startswith('HUB_TLS_SANS=192.0.2.1,') and 'HUB_TLS_ADMIN=vpn' in ip, 'adresse publiée en tête')
    for invalide in ['hub..example', 'hub.example-', 'hub.123', 'hub:.example']:
        try:
            preparer('PUBLIC_API_NAME=' + invalide)
        except SystemExit:
            continue
        raise AssertionError('nom invalide accepté')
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
                with socket.create_connection(('127.0.0.1', port), 5) as s, ctx.wrap_socket(s, server_hostname=nom):
                    verifier(nom != 'absent.example', f'{nom} accepté')
            except ssl.SSLCertVerificationError as e:
                verifier(nom == 'absent.example' and e.verify_code == 62, 'nom absent refusé')
    finally:
        verifier(h.arreter() == 0, 'arrêt propre')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as dossier:
        jouer(Path(dossier))
