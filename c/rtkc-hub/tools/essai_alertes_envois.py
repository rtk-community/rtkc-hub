#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Historique des envois des notifications d'alerte (hub C seulement ; décision du propriétaire du
16/12/2026 : « oui garde l'historique avec purge auto au bout d'un certain moment configurable »).

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et un
faux webhook local (ALERT_WEBHOOK_URL) qui répond 200 puis 500 à la demande. Rien ne sort de la
machine. L'essai vérifie :
  - un envoi réussi est noté (alerte, canal « webhook », réseau, ouverture, réussi), puis la
    résolution ; un échec est noté une seule fois dans l'heure malgré les nouveaux essais ;
  - la table ne porte que le nom du canal : ni adresse, ni jeton, ni contenu (colonnes fermées) ;
  - GET /api/v1/alert-deliveries (personnel), GET et PUT /api/v1/alert-deliveries/settings
    (1 à 182 jours, 90 par défaut ; 403 pour un opérateur, 400 hors bornes), journal de modération ;
  - la purge (mh-hubctl purge, même code que la purge horaire de mh-poller) efface à la seconde
    près au-delà de la durée réglée, réduite ensuite à 1 jour, et jamais au-delà du plafond de
    conservation ;
  - la veille du hub par la machine (vrai deploy/host/veille-hub.py) : GET /api/v1/me/channels?watch=true dit si
    elle tourne et par quel canal elle prévient ; hub arrêté, elle envoie un message par ce canal.
Lancé par « make essai-alertes-envois » sous tools/base_jetable.sh.
"""
import argparse
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0005'
MARGE = 5
ECHECS = []
ETAT = {'statut': 200, 'recus': 0}


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


class Crochet(http.server.BaseHTTPRequestHandler):
    def do_POST(self):  # noqa: N802
        n = int(self.headers.get('Content-Length') or 0)
        ETAT['dernier'] = self.rfile.read(n)
        ETAT['recus'] += 1
        self.send_response(ETAT['statut'])
        self.send_header('Content-Length', '0')
        self.end_headers()

    def log_message(self, *a):
        pass


def tour_veille(machine):
    r = subprocess.run([sys.executable, '-I', str(machine / 'deploy/host/veille-hub.py')], capture_output=True, text=True,
                       timeout=60, env={'PATH': os.environ['PATH'], 'HUB_DIR': str(machine), 'STATE_DIRECTORY': str(machine),
                                         'RUNTIME_DIRECTORY': str(machine / 'run')})
    return r.returncode == 0 and 'crochet-secret' not in r.stderr


def veille(machine, port, crochet, lire):
    outils = Path(__file__).resolve().parents[3] / 'deploy' / 'host'
    shutil.copytree(outils, machine / 'deploy' / 'host')

    def vue(etat, canaux):
        st, js = lire()
        return st == 200 and js.get('watch') == {'etat': etat, 'canaux': canaux, 'envoi_ok': None, 'envoi_at': None}

    verifier(vue('absente', []), 'veille : pas installée, le hub le dit')
    (machine / '.env').write_text(f'HUB_HTTP_BIND=127.0.0.1:{port}\n')
    verifier(tour_veille(machine) and vue('eteinte', []), 'veille : aucun canal réglé, le hub le dit')
    with open(machine / '.env', 'a') as f:
        f.write(f'ALERT_WEBHOOK_URL=http://127.0.0.1:{crochet}/crochet-secret\n')
    verifier(tour_veille(machine) and vue('active', ['webhook']), 'veille : active, par le webhook')
    etat = json.loads((machine / 'etat.json').read_text())
    verifier((etat['echecs'], etat['bons']) == (0, 1), 'veille : le vrai hub répond à la sonde')


def attendre(q, sql, attendu, delai=40):
    fin = time.time() + delai
    v = None
    while time.time() < fin:
        v = q(sql)
        if v == attendu:
            return v
        time.sleep(1)
    return v


def jouer(binaire, poller, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_envois')
    q = lambda sql: socle.psql(base_url, 'essai_envois', sql)  # noqa: E731
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Crochet)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    machine = racine / 'machine'
    (machine / 'data' / 'host').mkdir(parents=True)
    h = socle.Hub(binaire, base_url, 'essai_envois', racine / 'a',
                  {'HUB_HOST_DIR': str(machine / 'data' / 'host'), 'ADMIN_PASSWORD': ADMIN, 'MH_POLLER': str(poller), 'RETENTION_DAYS': '30',
                   'ALERT_WEBHOOK_URL': f'http://127.0.0.1:{srv.server_address[1]}/crochet-secret'})
    try:
        verifier(h.attendre(), 'le hub démarre (avec mh-poller)')
        cols = q("SELECT string_agg(column_name, ',' ORDER BY ordinal_position) FROM information_schema.columns"
                 " WHERE table_name = 'alert_deliveries'")
        verifier(cols == 'id,alert_id,channel,owner,resolution,ok,at',
                 f'table : seulement alerte, canal, destinataire (réseau ou propriétaire), ouverture ou résolution, réussite, date ({cols})')
        # 1. Envoi réussi, puis résolution.
        a = q("INSERT INTO alerts (key, level, source, message) VALUES ('essai:envoi:ok', 'warning', 'server', 'essai')"
              " RETURNING id")
        v = attendre(q, f"SELECT count(*) FROM alert_deliveries WHERE alert_id = {a} AND channel = 'webhook'"
                        " AND ok AND NOT owner AND NOT resolution", '1')
        verifier(v == '1', f'envoi réussi noté : webhook, réseau, ouverture ({v})')
        verifier(ETAT['recus'] >= 1, 'le faux webhook a bien reçu la notification')
        q(f"UPDATE alerts SET resolved_at = now() WHERE id = {a}")
        v = attendre(q, f"SELECT count(*) FROM alert_deliveries WHERE alert_id = {a} AND resolution AND ok", '1')
        verifier(v == '1', f'résolution notée ({v})')
        # 2. Échec : noté une fois, malgré les nouveaux essais toutes les 10 s.
        ETAT['statut'] = 500
        b = q("INSERT INTO alerts (key, level, source, message) VALUES ('essai:envoi:ko', 'critical', 'server', 'essai')"
              " RETURNING id")
        v = attendre(q, f"SELECT count(*) FROM alert_deliveries WHERE alert_id = {b} AND NOT ok", '1')
        verifier(v == '1', f'échec noté ({v})')
        r0 = ETAT['recus']
        fin = time.time() + 40
        while ETAT['recus'] < r0 + 2 and time.time() < fin:
            time.sleep(1)
        verifier(ETAT['recus'] >= r0 + 2, f'nouveaux essais du hub ({ETAT["recus"] - r0})')
        v = q(f"SELECT count(*) FROM alert_deliveries WHERE alert_id = {b}")
        verifier(v == '1', f'échec répété noté une seule fois dans l\'heure ({v})')
        ETAT['statut'] = 200
        v = attendre(q, f"SELECT count(*) FROM alert_deliveries WHERE alert_id = {b} AND ok", '1')
        verifier(v == '1', f'envoi réussi après l\'échec, noté ({v})')
        tout = q("SELECT string_agg(row_to_json(d)::text, ' ') FROM alert_deliveries d")
        verifier('crochet-secret' not in tout and '127.0.0.1' not in tout and 'essai:envoi' not in tout,
                 'aucune adresse ni contenu dans l\'historique')

        # 3. Routes.
        st, _ = requete(h.port, 'GET', '/api/v1/alert-deliveries')
        verifier(st == 401, f'liste sans compte refusée ({st})')
        st, js = login(h.port, 'admin', ADMIN, None)
        admin = js['token'] if st == 200 and js else ''
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'operateur.envois', 'password': MDP, 'role': 'operator'},
                        jeton=admin)
        verifier(st == 200, f'compte opérateur créé ({st})')
        st, js = login(h.port, 'operateur.envois', MDP, None)
        oper = js['token'] if st == 200 and js else ''
        st, js = requete(h.port, 'GET', '/api/v1/alert-deliveries', jeton=oper)
        js = js if isinstance(js, list) else []
        miens = [x for x in js if x.get('alert_id') in (int(a), int(b))]
        verifier(st == 200 and len(miens) == 4 and [x['ok'] for x in miens if x['alert_id'] == int(b)] == [False, True]
                 and all(set(x) == {'alert_id', 'channel', 'owner', 'resolution', 'ok', 'at'} for x in js),
                 f'liste pour le personnel : 4 envois des deux alertes, échec puis réussite, champs fermés ({st}, {miens})')
        canaux = lambda: requete(h.port, 'GET', '/api/v1/me/channels?watch=true', jeton=oper)  # noqa: E731
        veille(machine, h.port, srv.server_address[1], canaux)
        st, js = requete(h.port, 'GET', '/api/v1/me/channels', jeton=oper)
        verifier(st == 200 and 'watch' not in js, 'veille : absente de la réponse sans le paramètre')
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'proprio.envois', 'password': MDP, 'role': 'owner'}, jeton=admin)
        proprio = login(h.port, 'proprio.envois', MDP, None)[1]['token']
        st, js = requete(h.port, 'GET', '/api/v1/me/channels?watch=true', jeton=proprio)
        verifier(st == 200 and 'watch' not in js, 'veille : pas montrée à un propriétaire de base')
        st, js = requete(h.port, 'GET', '/api/v1/alert-deliveries/settings', jeton=oper)
        js = js or {}
        verifier(st == 200 and js.get('days') == 90 and js.get('origin') == 'defaut' and js.get('max_days') == 182
                 and js.get('min_days') == 1 and js.get('setting_days') is None, f'sans réglage : 90 jours ({js})')
        st, _ = requete(h.port, 'PUT', '/api/v1/alert-deliveries/settings', {'days': 30}, jeton=oper)
        verifier(st == 403, f'réglage par un opérateur refusé ({st})')
        for mauvais in (183, 0, -1, 365, '30', 30.5, None):
            st, _ = requete(h.port, 'PUT', '/api/v1/alert-deliveries/settings', {'days': mauvais}, jeton=admin)
            verifier(st == 400, f'durée {mauvais!r} refusée ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/alert-deliveries/settings', {'days': 183}, jeton=admin)
        verifier(st == 400 and js and '182' in str(js.get('error')), f'183 : refus qui dit 182 ({js})')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'alertes:envois_jours'") == '0', 'aucun refus gardé')
        st, js = requete(h.port, 'PUT', '/api/v1/alert-deliveries/settings', {'days': 30}, jeton=admin)
        verifier(st == 200 and js and js.get('days') == 30 and js.get('origin') == 'reglage', f'30 accepté ({st}, {js})')
        det = q("SELECT details::text FROM moderation_log WHERE action = 'alert_deliveries_settings' ORDER BY id DESC LIMIT 1")
        verifier('"days": 30' in det and '"previous_days": null' in det, f'journal de modération : 30 jours ({det})')

        # 4. Purge à la seconde près, durée réduite, plafond.
        def passe(titre, borne):
            jeune = q(f"INSERT INTO alert_deliveries (alert_id, channel, ok, at) VALUES ({a}, 'email', true,"
                      f" clock_timestamp() - make_interval(secs => {borne * 86400 - MARGE})) RETURNING id")
            vieille = q(f"INSERT INTO alert_deliveries (alert_id, channel, ok, at) VALUES ({a}, 'telegram', true,"
                        f" clock_timestamp() - make_interval(secs => {borne * 86400 + MARGE})) RETURNING id")
            e = dict(h.env_hubctl)
            r = subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
            verifier(r.returncode == 0, f'{titre} : mh-hubctl purge réussit')
            verifier(q(f"SELECT count(*) FROM alert_deliveries WHERE id = {vieille}") == '0', f'{titre} : {borne} j + {MARGE} s effacé')
            verifier(q(f"SELECT count(*) FROM alert_deliveries WHERE id = {jeune}") == '1', f'{titre} : {borne} j − {MARGE} s gardé')
        passe('réglage 30 jours', 30)
        st, js = requete(h.port, 'PUT', '/api/v1/alert-deliveries/settings', {'days': 1}, jeton=admin)
        verifier(st == 200 and js and js.get('days') == 1, f'réduit à 1 jour ({st})')
        passe('réduit à 1 jour', 1)
        q("DELETE FROM settings WHERE key = 'alertes:envois_jours'")
        passe('sans réglage (90 jours)', 90)
        q("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": 10}')")
        st, js = requete(h.port, 'GET', '/api/v1/alert-deliveries/settings', jeton=oper)
        verifier(st == 200 and js and js.get('days') == 10 and js.get('capped') is True, f'plafond de 10 jours : il l\'emporte ({js})')
        passe('plafond de conservation 10 jours', 10)
        q("DELETE FROM settings WHERE key = 'conservation:jours'")
    finally:
        code = h.arreter()
        if (machine / 'etat.json').exists():
            avant = ETAT['recus']
            verifier(all([tour_veille(machine) for _ in range(5)]) and ETAT['recus'] == avant + 1
                     and 'le back-office ne répond plus' in json.loads(ETAT['dernier'])['text'],
                     'veille : hub arrêté, un seul message part par le webhook')
        srv.shutdown()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    journal = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(journal, 'journal')
    ECHECS.extend(socle.ECHECS)
    verifier('historique des envois d\'alerte : durée réglée à 30 jours' in journal, 'journal : réglage noté')
    verifier('operateur.envois' not in journal, 'journal : aucun compte')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--poller', required=True)
    ap.add_argument('--hubctl', required=True)
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-envois-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.poller).resolve(), Path(args.hubctl).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_alertes_envois : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
