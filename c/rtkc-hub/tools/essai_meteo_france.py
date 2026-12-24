#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai du module Météo-France du hub C (src/meteo_france.c) contre un FAUX serveur sur 127.0.0.1.
Aucun appel réel, aucun compte, aucune vraie clé. Le faux serveur imite, d'après la documentation du
portail (format NON VÉRIFIÉ à l'usage réel), la réponse « paquet d'observations » : un tableau JSON
(ou un CSV) de TOUTES les stations, avec des valeurs nulles et des stations sans pression.

Le pilote (tests/pilote_meteo_france.c) refait la suite d'un appel du hub avec les fonctions du socle
(limites, clé lue dans un fichier, GET avec l'en-tête apikey, analyse, état), sans base de données.
Vérifie : l'en-tête apikey reçu est la fausse clé et rien d'autre (pas de clé dans l'adresse) ; l'adresse
contient la date (multiple de 6 minutes, jamais dans le futur) et aucune position ; choix de la station
voisine avec pression, valeurs en hPa et °C ; CSV ; mention « Météo-France » ; débit, quota du jour,
arrêt au premier 401 puis au premier 403 (plus aucune requête), 429 avec Retry-After respecté, attente
après 503 ; réponse illisible = rien de gardé ; clé illisible = rien n'est envoyé.

  python3 -I tools/essai_meteo_france.py --pilote build/pilote-meteo-france
"""
import argparse
import http.server
import json
import os
import subprocess
import sys
import tempfile
import threading
from datetime import datetime, timedelta, timezone
from urllib.parse import urlparse, parse_qs

# FAUSSE clé d'essai, inventée : jamais une vraie (même valeur que tools/essai_meteo_sources.py).
FAUSSE_CLE = 'essai-cle-meteo-7Gq2Xz9LmP4vT1bN'
echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def iso(t):
    return t.strftime('%Y-%m-%dT%H:%M:00.000Z')


def station(id_, lat, lon, pres, t=281.35, u=87, alt=None, age_min=10):
    quand = datetime.now(timezone.utc) - timedelta(minutes=age_min)
    s = {'geo_id_insee': id_, 'lat': lat, 'lon': lon, 'validity_time': iso(quand), 'pres': pres, 't': t, 'u': u,
         'td': None, 'pmer': 101700}
    if alt is not None:
        s['altitude'] = alt
    return s


PAQUET = [station('78000001', 48.81, 2.31, None),
          station('78000002', 48.90, 2.40, 100950, alt=115),
          station('78000003', 49.30, 2.90, 101200, t=None)]


class Etat:
    def __init__(self):
        self.requetes = []   # (chemin, requête, en-têtes)
        self.reponses = []   # file : (statut, corps, en-têtes, type)

    def prochaine(self):
        if self.reponses:
            return self.reponses.pop(0)
        return (200, json.dumps(PAQUET).encode(), {}, 'application/json')


ETAT = Etat()


class Gestionnaire(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        ETAT.requetes.append((self.path, dict(self.headers)))
        statut, corps, tetes, typ = ETAT.prochaine()
        self.send_response(statut)
        self.send_header('Content-Type', typ)
        self.send_header('Content-Length', str(len(corps)))
        for k, v in tetes.items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(corps)


class Pilote:
    def __init__(self, chemin):
        self.p = subprocess.Popen([chemin], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

    def cmd(self, ligne):
        self.p.stdin.write(ligne + '\n')
        self.p.stdin.flush()
        return self.p.stdout.readline().strip()

    def lignes(self, ligne, n=1):
        self.p.stdin.write(ligne + '\n')
        self.p.stdin.flush()
        return [self.p.stdout.readline().strip() for _ in range(n)]

    def fin(self):
        self.p.stdin.close()
        self.p.wait(timeout=10)


def champ(ligne, nom):
    for m in ligne.split():
        if m.startswith(nom + '='):
            return m.split('=', 1)[1]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--pilote', required=True)
    args = ap.parse_args()
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Gestionnaire)
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory() as d:
        cle = os.path.join(d, 'meteofrance.cle')
        with open(cle, 'w') as f:
            f.write(FAUSSE_CLE + '\n')
        os.chmod(cle, 0o600)
        inconnue = os.path.join(d, 'absente.cle')
        pi = Pilote(args.pilote)

        vals_ = ['']

        def appel(dec=0, fmt='json', fichier=cle):
            r_ = pi.lignes(f'appel {dec} {port} {fichier} {fmt}', 1)[0]
            vals_[0] = pi.p.stdout.readline().strip() if champ(r_, 'res') == 'ok' else ''
            return r_

        print('Météo-France : faux serveur sur 127.0.0.1 (aucun appel réel)')
        pi.cmd('reglage 1 1000')

        # 1. appel normal : station voisine avec pression, valeurs converties
        r = appel(0)
        verifier('200 : valeurs acceptées', champ(r, 'res') == 'ok' and champ(r, 'p') == '1', r)
        verifier('mention Météo-France dans la licence du module', champ(r, 'licence') == '1', r)
        vals = vals_[0]
        verifier('pression 1009,5 hPa (Pa en hPa) ; t 8,2 °C (K en °C) ; humidité 87 ; hauteur 115',
                 vals == 'valeurs p=1009.5000 t=8.2000 rh=87.00 h=115.0', vals)
        verifier('un seul appel reçu', len(ETAT.requetes) == 1)
        chemin, tetes = ETAT.requetes[0]
        u = urlparse(chemin)
        q = parse_qs(u.query)
        verifier('adresse : paquet de TOUTES les stations, format json',
                 u.path == '/public/DPPaquetObs/v2/paquet/stations/infrahoraire-6m' and q.get('format') == ['json'], chemin)
        date = q.get('date', [''])[0]
        try:
            dt = datetime.strptime(date, '%Y-%m-%dT%H:%M:00Z').replace(tzinfo=timezone.utc)
            ok_date = dt.minute % 6 == 0 and dt <= datetime.now(timezone.utc) - timedelta(minutes=10)
        except ValueError:
            ok_date = False
        verifier('date : multiple de 6 minutes, secondes à 00, déjà publiée', ok_date, date)
        verifier("aucune position ni nom dans l'adresse (rien de la base n'est envoyé)",
                 set(q) == {'date', 'format'} and '48.' not in chemin and '2.3' not in chemin, chemin)
        verifier("clé en en-tête apikey (la fausse clé), jamais dans l'adresse",
                 tetes.get('apikey') == FAUSSE_CLE and FAUSSE_CLE not in chemin, str(tetes))
        verifier("aucun autre en-tête d'identification (ni Authorization ni Cookie)",
                 'Authorization' not in tetes and 'Cookie' not in tetes, str(tetes))

        # 2. débit : un deuxième appel tout de suite est refusé sans rien envoyer
        n = len(ETAT.requetes)
        r = appel(5)
        verifier('débit : deuxième appel trop proche refusé, rien envoyé',
                 champ(r, 'decision') == 'debit' and len(ETAT.requetes) == n, r)

        # 3. CSV
        pi.cmd('reset')
        csv = ('geo_id_insee;lat;lon;validity_time;t;u;pres\n'
               '78000001;48.81;2.31;' + iso(datetime.now(timezone.utc) - timedelta(minutes=10)) + ';281.35;87;\n'
               '78000002;48.90;2.40;' + iso(datetime.now(timezone.utc) - timedelta(minutes=10)) + ';;;100950\n')
        ETAT.reponses.append((200, csv.encode(), {}, 'text/csv'))
        r = appel(0, 'csv')
        vals = vals_[0]
        verifier('CSV : station sans pression passée, valeurs nulles restent absentes',
                 champ(r, 'res') == 'ok' and champ(r, 't') == '-' and champ(r, 'rh') == '-' and vals.startswith('valeurs p=1009.5000'),
                 r + ' | ' + vals)
        verifier('CSV : le format demandé est csv', 'format=csv' in ETAT.requetes[-1][0])

        # 4. réponses invalides : rien de gardé
        for nom, corps in (('illisible', b'<html>erreur</html>'), ('hors bornes', json.dumps([station('x', 48.8, 2.3, 1009.5)]).encode())):
            pi.cmd('reset')
            ETAT.reponses.append((200, corps, {}, 'application/json'))
            r = appel(0)
            verifier(f'réponse {nom} : rejetée, aucune valeur', champ(r, 'res') == 'rejetee' and champ(r, 'p') == '-', r)
        pi.cmd('reset')
        ETAT.reponses.append((200, json.dumps([station('x', 48.8, 2.3, None)]).encode(), {}, 'application/json'))
        r = appel(0)
        verifier('stations sans pression : pas de donnée, jamais de valeur inventée',
                 champ(r, 'res') == 'sans_donnee' and champ(r, 'p') == '-', r)
        pi.cmd('reset')
        ETAT.reponses.append((200, b'[]', {}, 'application/json'))
        r = appel(0)
        verifier('liste vide (200) : pas de donnée', champ(r, 'res') == 'sans_donnee', r)

        # 5. quota du jour : 3 appels permis, le 4e refusé
        pi.cmd('reset')
        pi.cmd('reglage 600 3')
        n = len(ETAT.requetes)
        res = [champ(appel(i * 7), 'res') or '' for i in range(3)]
        verifier('quota 3/jour : trois appels envoyés', len(ETAT.requetes) == n + 3 and res == ['ok'] * 3, str(res))
        r = appel(30)
        verifier('quota atteint : le 4e appel est refusé sans rien envoyer',
                 champ(r, 'decision') == 'quota' and len(ETAT.requetes) == n + 3, r)

        # 6. 429 avec Retry-After : respecté
        pi.cmd('reset')
        pi.cmd('reglage 1 1000')
        ETAT.reponses.append((429, b'{"error":"Throttling limit"}', {'Retry-After': '120'}, 'application/json'))
        r = appel(0)
        verifier('429 : échec, attente de 120 s (Retry-After)', champ(r, 'res') == 'echec' and champ(r, 'http') == '429'
                 and champ(r, 'attente') == '120' and champ(r, 'suspendue') == '0', r)
        n = len(ETAT.requetes)
        r = appel(60)
        verifier("pendant l'attente : rien n'est envoyé (pause demandée par la source)",
                 champ(r, 'decision') == 'limite' and len(ETAT.requetes) == n, r)
        r = appel(130)
        verifier("l'attente écoulée : un nouvel appel part", champ(r, 'res') == 'ok' and len(ETAT.requetes) == n + 1, r)

        # 7. 503 : attente croissante (60 s)
        pi.cmd('reset')
        ETAT.reponses.append((503, b'', {}, 'text/plain'))
        r = appel(0)
        verifier('503 : échec, attente de 60 s', champ(r, 'res') == 'echec' and champ(r, 'attente') == '60', r)

        # 8. 401 puis 403 : arrêt au premier refus, plus aucune requête
        for code in (401, 403):
            pi.cmd('reset')
            ETAT.reponses.append((code, b'{"error":"Invalid token"}', {}, 'application/json'))
            r = appel(0)
            verifier(f'{code} : refus, source suspendue', champ(r, 'res') == 'refus' and champ(r, 'suspendue') == '1', r)
            n = len(ETAT.requetes)
            r1, r2 = appel(1000), appel(100000)
            verifier(f'après {code} : plus aucune requête partie (arrêt jusqu\'à l\'administrateur)',
                     champ(r1, 'decision') == 'suspendue' and champ(r2, 'decision') == 'suspendue' and len(ETAT.requetes) == n,
                     r1 + ' | ' + r2)

        # 9. clé illisible : rien n'est envoyé
        pi.cmd('reset')
        n = len(ETAT.requetes)
        r = appel(0, 'json', inconnue)
        verifier("clé illisible : rien n'est envoyé", champ(r, 'res') == 'cle_illisible' and len(ETAT.requetes) == n, r)

        pi.fin()
    srv.shutdown()
    print(f'essai_meteo_france : {passes} vérifications, {len(echecs)} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
