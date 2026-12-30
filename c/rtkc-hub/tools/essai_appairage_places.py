#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Partage des places de l'appairage : un réseau d'adresses n'occupe pas tout, les Stations déjà reliées et les invitations
gardent un accès, les plafonds se règlent. Stations simulées sur 127.0.0.0/8, base jetable.

  tools/base_jetable.sh python3 -I tools/essai_appairage_places.py build/mh-backoffice-san
"""
import base64
import datetime
import hashlib
import http.client
import json
import os
import secrets
import ssl
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
import banc  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402

ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def main():
    url, mdp, port = os.environ['MH_PUB_DB_URL'], secrets.token_urlsafe(24), socle.port_libre()
    socle.psql(url, 'postgres', 'CREATE DATABASE places')

    def sql(texte):
        return socle.psql(url, 'places', texte)

    with tempfile.TemporaryDirectory() as dossier:
        d = Path(dossier)
        h = socle.Hub(Path(sys.argv[1]).resolve(), url, 'places', d,
                      {'ADMIN_PASSWORD': mdp, 'HUB_TLS_BIND': f'127.0.0.1:{port}', 'HUB_TLS_SANS': '127.0.0.1,hub.exemple.fr',
                       'HUB_TLS_ADMIN': 'vpn', 'HUB_TLS_PORT': '9443'})
        try:
            verifier(h.attendre(), 'le hub démarre')
            ctx = ssl.create_default_context(cafile=str(d / 'tls' / 'ca.pem'))
            admin = login(h.port, 'admin', mdp, '127.0.0.1')[1]['token']
            configuration = Path(h.env_hubctl['CASTER_CONFIG_DIR'])
            (configuration / 'caster.yaml').write_text(f'rover_auth_file: {configuration}/rover.auth\n')

            def gestion(chemin, corps=None, methode=None):
                return requete(h.port, methode or ('GET' if corps is None else 'POST'), '/api/v1/' + chemin, corps, jeton=admin)

            def station(nom, chemin, objet, ip):
                """Requête signée de la Station `nom`, venue de l'adresse `ip`. Rend (statut, réponse, Retry-After)."""
                contenu = b'' if objet is None else json.dumps(objet).encode()
                methode, t = 'GET' if objet is None else 'POST', str(int(time.time()))
                entetes = {'Content-Type': 'application/json'}
                if chemin != '/api/v1/pairing':
                    message = f'rtkc-pairing-v1 {methode} {chemin} {t} {hashlib.sha256(contenu).hexdigest()}'
                    entetes.update({'X-Pairing-Time': t, 'X-Pairing-Signature': banc.signer_station(nom, message.encode())})
                client = http.client.HTTPSConnection('127.0.0.1', port, context=ctx, timeout=60, source_address=(ip, 0))
                try:
                    client.request(methode, chemin, body=contenu, headers=entetes)
                    r = client.getresponse()
                    return r.status, json.loads(r.read() or b'null'), r.getheader('Retry-After')
                finally:
                    client.close()

            def ouvrir(nom, mp, ip):
                nonce = secrets.token_bytes(16)
                return (*station(nom, '/api/v1/pairing', {
                    'name': nom, 'station_pub': banc.cle_station(nom)[1], 'mountpoints': [mp], 'pipelines': ['R1'], 'wait': True,
                    'commit': hashlib.sha256(nonce).hexdigest()}, ip), base64.b64encode(nonce).decode())

            def demander(nom, mp, ip):
                """Ouverture et révélation ; rend (statut, état, identifiant)."""
                s, v, _, nonce = ouvrir(nom, mp, ip)
                if s != 201:
                    return s, v.get('error'), None
                s, w, _ = station(nom, f"/api/v1/pairing/{v['id']}/reveal", {'station_nonce': nonce}, ip)
                return s, w.get('state') or w.get('error'), v['id']

            def remplir(etat, n, reseau, debut=1):
                """`n` demandes d'autres Stations, une par adresse du réseau /24 `reseau`."""
                sql(f"""INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,peer_ip,expires_at,reveal_before)
                    SELECT 'z-{etat}-{reseau}-'||n,'{etat}','pub-{reseau}-'||n,'e','e','e','{reseau}.'||n, now()+interval '1 hour',
                    now()+interval '30 minutes' FROM generate_series({debut},{debut + n - 1}) n""")

            def vider():
                sql("UPDATE pairing_requests SET state='cancelled' WHERE state IN ('opened','pending')")

            def regler(**r):
                actuel = gestion('pairing/auto')[1]['policy']
                return gestion('pairing/auto', dict(actuel, **r), 'PUT')

            # Stations reliées avant l'affluence.
            for nom in ('Ancienne', 'Reliee'):
                s, etat, ident = demander(nom, nom.upper(), '127.0.9.1')
                verifier((s, etat) == (200, 'pending'), f'{nom}, première demande : en attente')
                verifier(gestion(f'pairing/{ident}/accept', {'mountpoint': nom.upper(), 'create': True})[0] == 200, f'{nom} : accord donné')
                verifier(station(nom, f'/api/v1/pairing/{ident}/confirm', {}, '127.0.9.1')[0] == 200, f'{nom} : Station reliée')

            # Les ouvertures d'un seul réseau n'empêchent plus les autres.
            remplir('opened', 10, '192.0.2')
            verifier(ouvrir('Nouvelle', 'NOUV', '127.0.1.1')[0] == 201, 'dix demandes d\'un même réseau : une autre Station passe')
            remplir('opened', 50, '127.0.2')
            s, _, delai, _ = ouvrir('Voisine', 'VOIS', '127.0.2.200')
            verifier(s == 429 and int(delai) > 0, 'un réseau à la moitié des places : ses demandes suivantes attendent')
            verifier(ouvrir('Ailleurs', 'AILL', '127.0.3.1')[0] == 201, 'les autres réseaux ont encore de la place')
            vider()
            for i in range(3):
                verifier(ouvrir(f'Meme{i}', 'MEME', '127.0.4.1')[0] == 201, f'demande {i + 1} de la même adresse')
            verifier(ouvrir('Meme3', 'MEME', '127.0.4.1')[0] == 429, 'quatrième demande de la même adresse : refusée')
            vider()

            # Station déjà reliée : ni l'adresse ni le réseau ne comptent, mais sa clé a sa propre limite.
            remplir('opened', 50, '127.0.16')
            for i in range(3):
                verifier(ouvrir('Ancienne', 'ANCIENNE', '127.0.16.210')[0] == 201, f'Station reliée : demande ouverte {i + 1} sur 3')
            s, _, delai, _ = ouvrir('Ancienne', 'ANCIENNE', '127.0.16.210')
            verifier(s == 429 and int(delai) > 0, 'Station reliée : la quatrième de la même adresse attend')
            verifier(ouvrir('Ancienne', 'ANCIENNE', '127.0.16.211')[0] == 429, 'au-delà de trois, son réseau compte aussi')
            for i in range(3):
                verifier(ouvrir('Ancienne', 'ANCIENNE', '127.0.14.1')[0] == 201, f'la même Station passe d\'une autre adresse ({i + 1} sur 3)')
            verifier(ouvrir('Ancienne', 'ANCIENNE', '127.0.14.1')[0] == 429, 'limitée ensuite par cette adresse aussi')
            verifier(ouvrir('Reliee', 'RELIEE', '127.0.16.210')[0] == 201, 'une autre Station reliée passe encore')
            verifier(ouvrir('Inconnue', 'INCO', '127.0.15.1')[0] == 201, 'une Station inconnue passe encore')
            sql("UPDATE pairing_requests SET reveal_before=now() WHERE state='opened'")
            verifier(ouvrir('Ancienne', 'ANCIENNE', '127.0.16.210')[0] == 201, 'demandes échues : la Station reliée repasse')
            vider()

            # Même partage pour les demandes révélées, qui attendent un accord.
            remplir('pending', 50, '127.0.2')
            verifier(demander('Voisine2', 'VOIS2', '127.0.2.200')[0] == 429, 'file d\'attente : même part pour un réseau')
            verifier(demander('Ailleurs2', 'AILL2', '127.0.3.2')[:2] == (200, 'pending'), 'file d\'attente : les autres passent')
            remplir('pending', 49, '198.51.100')
            verifier(demander('Pleine', 'PLEINE', '127.0.5.1')[0] == 429, 'file pleine : une Station inconnue attend')
            remplir('opened', 100, '203.0.113')

            # File pleine des deux côtés : Stations déjà reliées et invitations gardent un accès.
            verifier(demander('Ancienne', 'ANCIENNE', '127.0.2.201')[:2] == (200, 'accepted'), 'Station déjà reliée : elle revient')
            sql("INSERT INTO bases (mountpoint,origin,state) VALUES ('INVITEE','local','active')")
            valeur = secrets.token_bytes(32)
            fin = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(days=1)
            s, v = gestion('station-invitations', {'id': 'lot', 'entries': [{
                'id': 'inv1', 'station_id': 'invitee-1', 'mountpoint': 'INVITEE', 'scopes': ['status:read'],
                'secret_sha256': hashlib.sha256(valeur).hexdigest(), 'expires_at': fin.isoformat()}]})
            verifier(s == 200, f'invitation créée ({s})')
            s, v, _ = station('Invitee', '/api/v1/station-enrollment/inv1', {
                'secret': base64.b64encode(valeur).decode(), 'station_pub': banc.cle_station('Invitee')[1]}, '127.0.2.202')
            verifier(s == 200, f'Station invitée : enrôlée malgré la file pleine ({s})')
            sql("UPDATE station_cles SET revoked_at=now() WHERE mountpoint='ANCIENNE'")
            verifier(demander('Ancienne', 'ANCIENNE', '127.0.6.1')[0] == 429, 'accès retiré : plus de place gardée')
            vider()

            # Réglages.
            p = gestion('pairing/auto')[1]['policy']
            verifier((p['max_pending'], p['max_pending_per_ip'], p['max_observed'], p['max_per_day'], p['max_per_ip_per_day']) ==
                     (100, 3, 10, 10, 3), 'réglages d\'origine')
            for mal in ({'max_pending': 9}, {'max_pending': 1001}, {'max_pending_per_ip': 0}, {'max_pending_per_ip': 51}, {'max_observed': 0},
                        {'max_observed': 501}, {'max_per_day': 501}, {'max_per_ip_per_day': 11}):
                verifier(regler(**mal)[0] == 400, f'réglage hors bornes refusé : {mal}')
            verifier(regler(max_pending=10, max_pending_per_ip=1)[0] == 200, 'dix places, une par adresse')
            verifier(gestion('pairing/auto', {'enabled': False, 'max_per_day': 4, 'max_per_ip_per_day': 2, 'zone': None, 'exclusions': []},
                             'PUT')[0] == 200, 'réglage envoyé par une page d\'avant')
            p = gestion('pairing/auto')[1]['policy']
            verifier((p['max_pending'], p['max_pending_per_ip'], p['max_per_day']) == (10, 1, 4), 'le nombre de places est gardé')
            for i in range(5):
                verifier(ouvrir(f'R{i}', 'RRR', f'127.0.7.{i + 1}')[0] == 201, f'réseau, demande {i + 1} sur 5')
            verifier(ouvrir('R5', 'RRR', '127.0.7.6')[0] == 429, 'sixième du même réseau : refusée')
            verifier(ouvrir('R6', 'RRR', '127.0.8.1')[0] == 201 and ouvrir('R7', 'RRR', '127.0.8.1')[0] == 429, 'une demande par adresse')
            vider()

            # Validation automatique : ancien plafond haut non repris seul, part d'un réseau, plafond choisi.
            sql("""UPDATE settings SET value='{"enabled": true, "max_per_day": 40, "max_per_ip_per_day": 9, "exclusions": []}'
                WHERE key='pairing:auto'""")
            p = gestion('pairing/auto')[1]['policy']
            verifier((p['max_per_day'], p['max_per_ip_per_day']) == (10, 3), 'ancien réglage plus haut : toujours ramené à 10 et 3')
            verifier(regler(enabled=True, max_per_day=6, max_per_ip_per_day=3, max_pending=100, max_pending_per_ip=3)[0] == 200, 'six par jour')
            etats = [demander(f'J{i}', f'JOUR{i}', f'127.0.10.{i + 1}')[1] for i in range(4)]
            verifier(etats == ['accepted'] * 3 + ['pending'], f'un réseau : la moitié du jour, puis un accord humain ({etats})')
            motifs = sql("SELECT auto_checks->>'reasons' FROM pairing_requests WHERE name='J3'")
            verifier('réseau' in motifs, f'le motif est dit ({motifs})')
            verifier(demander('J9', 'JOUR9', '127.0.11.1')[1] == 'accepted', 'un autre réseau est encore accepté')
            verifier(regler(max_per_day=200, max_per_ip_per_day=10, max_observed=4)[0] == 200, 'plafonds plus hauts choisis')
            p = gestion('pairing/auto')[1]['policy']
            verifier((p['max_per_day'], p['max_per_ip_per_day'], p['max_observed']) == (200, 10, 4), 'plafonds choisis gardés')
            verifier(demander('J10', 'JOUR10', '127.0.12.1')[1] == 'pending', 'places d\'observation prises : accord humain')
            verifier(regler(max_observed=20)[0] == 200, 'vingt places d\'observation')
            etats = [demander(f'K{i}', f'KILO{i}', '127.0.13.1')[1] for i in range(5)]
            verifier(etats == ['accepted'] * 5, f'plafond par adresse choisi : cinq acceptées ({etats})')
        finally:
            banc.oublier_station()
            verifier(h.arreter() == 0, 'arrêt propre')
            socle.sans_rapport_assainisseur(h.texte(), 'hub')
    ECHECS.extend(socle.ECHECS)
    print(f'essai_appairage_places : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
