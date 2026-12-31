#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Inspection RTCM du vrai serveur avec un émetteur synthétique sur boucle locale."""
import argparse
import os
from pathlib import Path
import secrets
from socketserver import BaseRequestHandler, TCPServer
import sys
import tempfile
from threading import Thread

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_comptes_rovers import crc24q  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402


def verifier(ok, titre):
    if not ok:
        raise AssertionError(titre)
    print('ok   ', titre)


def trame(numero, longueur):
    donnees = (numero << 4).to_bytes(2, 'big') + bytes(longueur - 2)
    bloc = bytes([0xd3, 0, longueur]) + donnees
    return bloc + crc24q(bloc).to_bytes(3, 'big')


class Source(BaseRequestHandler):
    def handle(self):
        self.request.settimeout(3)
        entete = b''
        while b'\r\n\r\n' not in entete and len(entete) < 8192:
            suite = self.request.recv(1024)
            if not suite:
                return
            entete += suite
        nom = entete.split(b' ')[1]
        if nom == b'/':
            self.server.tables_lues += 1
            self.request.sendall(b'SOURCETABLE 200 OK\r\nContent-Type: gnss/sourcetable\r\n\r\n'
                                 + self.server.table)
            return
        if nom not in self.server.flux:
            self.server.inattendu = True
            return
        self.request.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\n\r\n' + self.server.flux[nom])


def essai(binaire, racine, emetteur):
    base = os.environ['MH_PUB_DB_URL']
    socle.psql(base, 'postgres', 'CREATE DATABASE inspection_rtcm')
    mdp = secrets.token_hex(18) + 'Az!'
    h = socle.Hub(binaire, base, 'inspection_rtcm', racine / 'hub',
                  {'ADMIN_PASSWORD': mdp, 'CASTER_HOST': '127.0.0.1',
                   'CASTER_PORT': str(emetteur.server_address[1])})
    try:
        verifier(h.attendre(), 'démarrage')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': mdp})
        verifier(st == 200, 'connexion')
        jeton = js['token']

        def lire(mp, options='&timing=true'):
            st, rep = requete(h.port, 'GET', '/api/v1/rtcm/inspect/' + mp + '?seconds=1' + options, jeton=jeton)
            verifier(st == 200 and rep['mountpoint'] == mp, 'inspection de ' + mp)
            return rep

        ancien = lire('SEULE', '')
        verifier(set(ancien) == {'mountpoint', 'seconds', 'crc_errors', 'bytes', 'frames'}
                 and 'received_ms' not in ancien['frames'][0], 'contrat historique sans datation')
        rep = lire('SEULE')
        verifier([x['type'] for x in rep['frames']] == [1006] and rep['frames'][0]['len'] == 27
                 and 0 <= rep['frames'][0]['received_ms'] <= rep['elapsed_ms']
                 and rep['stop'] == 'eof', '1006 seule et fin de flux explicite')
        rep = lire('ENSEMBLE')
        verifier([x['type'] for x in rep['frames']] == [1005, 1006, 1077, 1094]
                 and rep['crc_errors'] >= 1, 'références complètes et rejet du mauvais CRC')
        verifier([x['msm']['level'] for x in rep['frames'][2:]] == [7, 4], 'niveaux des en-têtes MSM décodés')
        rep = lire('VIDE')
        verifier(rep['frames'] == [] and rep['stop'] == 'eof', 'flux vide ne prouve aucune exclusion')
        rep = lire('PLAFOND')
        verifier(len(rep['frames']) == 300 and rep['stop'] == 'limit', 'plafond exact même sur une lecture groupée')
        verifier(emetteur.tables_lues == 0, 'aucune lecture de la table sans demande')
        rep = lire('ENSEMBLE', '&timing=true&compare=true')
        verifier(rep['announced_types'] == [1005, 1077, 1127]
                 and rep['announced_period_ms'] == {'1005': 10000, '1077': 1000, '1127': 250}
                 and rep['base_registered'] is False
                 and [x['type'] for x in rep['frames']] == [1005, 1006, 1077, 1094],
                 'table publique du même caster et entrée du point demandé, pas celle du point suivant')
        rep = lire('SEULE', '&compare=true')
        verifier(rep['announced_types'] is None and rep['announced_period_ms'] is None and [x['type'] for x in rep['frames']] == [1006],
                 'table sans le point demandé, la mesure reste disponible')
        emetteur.table = b'STR;ENSEMBLE;Base;RTCM 3.3;1005;2;GPS;NET;FRA;45;5;0\r\n'
        rep = lire('ENSEMBLE', '&compare=true')
        verifier(rep['announced_types'] is None and rep['announced_period_ms'] is None and len(rep['frames']) == 4,
                 'table incomplète, la mesure reste disponible')
        verifier(emetteur.tables_lues == 3, 'une lecture de la table par demande de comparaison')
        verifier(not emetteur.inattendu, 'uniquement les points prévus')
    finally:
        verifier(h.arreter() == 0, 'arrêt propre')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du Hub')
        verifier(not socle.ECHECS, 'assainisseurs')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as dossier, TCPServer(('127.0.0.1', 0), Source) as serveur:
        a, b = trame(1005, 19), trame(1006, 21)
        faux = a[:-1] + bytes([a[-1] ^ 1])
        serveur.flux = {b'/SEULE': b, b'/ENSEMBLE': faux + a + b + trame(1077, 22) + trame(1094, 22),
                        b'/VIDE': b'', b'/PLAFOND': a * 301}
        serveur.table = (b'STR;ENSEMBLE;Base;RTCM 3.3;1127(0.25),1077(1),1005(10);2;GPS;NET;FRA;45;5;0\r\n'
                         b'STR;ENSEMBLE2;Autre;RTCM 3.3;1097(1);2;GPS;NET;FRA;46;5;0\r\n'
                         b'ENDSOURCETABLE\r\n')
        serveur.tables_lues = 0
        serveur.inattendu = False
        t = Thread(target=serveur.serve_forever)
        t.start()
        try:
            essai(Path(args.c).resolve(), Path(dossier), serveur)
        finally:
            serveur.shutdown()
            t.join()
