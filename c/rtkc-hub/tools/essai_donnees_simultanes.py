#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Rovers simultanés (pages Vigie, propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et
un faux caster (tools/faux_caster.c) qui annonce la source MIEN1, deux rovers sur MIEN1 et un sur
MIEN2. Rien de nouveau n'est collecté : tout vient de la table traffic (clients_max par minute).

  1. le poller écrit les clients de la minute ; la route les rend (3 rovers) ;
  2. minutes écrites à la main (jours UTC J-2, J-1 et aujourd'hui) : somme des points de montage,
     pic de la fenêtre et du jour (première minute en cas d'égalité), tranches de 7 min sur 168 h,
     filtre par point de montage ;
  3. GET /api/v1/stats/network/peaks : un pic par jour UTC, bornes de days ;
  4. droits (personnel ; propriétaire : ses bases seulement) et paramètres refusés.

Lancé par « make essai-donnees » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0003'
DB = 'essai_donnees_simultanes'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def faux_caster(binaire, dossier, sessions):
    dossier.mkdir(parents=True, exist_ok=True)
    (dossier / 'net').write_text(json.dumps(sessions))
    (dossier / 'mem').write_text(json.dumps({'heap': 1}))
    port = socle.port_libre()
    log = (dossier.parent / 'faux-caster.log').open('wb')
    p = subprocess.Popen([str(binaire), str(port), str(dossier), str(dossier.parent / 'faux-caster.journal')],
                         env={'MAPI_PASSWORD': 'mapi-factice', 'MAPI_USER': 'admin',
                              'ASAN_OPTIONS': 'detect_leaks=1'}, stdout=log, stderr=subprocess.STDOUT)
    fin = time.time() + 10
    while time.time() < fin:
        try:
            socket.create_connection(('127.0.0.1', port), timeout=1).close()
            break
        except OSError:
            time.sleep(0.05)
    return p, port, log


def attendre_lignes(q, sql, cond, delai=30):
    fin = time.time() + delai
    v = q(sql)
    while time.time() < fin and not cond(v):
        time.sleep(0.5)
        v = q(sql)
    return v


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    rover = lambda i, mp: {'id': i, 'type': 'client', 'mountpoint': mp, 'ip': f'192.0.2.{i}',  # noqa: E731
                           'user_agent': 'NTRIP essai/1.0', 'received_bytes': 0, 'sent_bytes': 100,
                           'start': '2026-11-20T01:00:00Z'}
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', racine / 'caster-faux', {
        '41': {'id': 41, 'type': 'source', 'mountpoint': 'MIEN1', 'ip': '192.0.2.1', 'received_bytes': 10,
               'start': '2026-11-20T01:00:00Z'},
        '51': rover(51, 'MIEN1'), '52': rover(52, 'MIEN1'), '53': rover(53, 'MIEN2')})
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30', 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
                   'CASTER_ADM_PORT': str(port_fc), 'MH_POLLER': str(Path(args.poller).resolve())})
    try:
        verifier(h.attendre(), 'le hub démarre')
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES"
          " ('MIEN1', 'local', 'active', 'FRA'), ('MIEN2', 'local', 'active', 'FRA')")
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.40')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        for nom, role in (('lecteur.essai', 'viewer'), ('proprio.essai', 'owner')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
        lect = (login(h.port, 'lecteur.essai', MDP, '198.51.100.41')[1] or {}).get('token', '')
        prop = (login(h.port, 'proprio.essai', MDP, '198.51.100.42')[1] or {}).get('token', '')
        q("UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'proprio.essai')"
          " WHERE mountpoint = 'MIEN2'")

        print('== 1. minute en cours, relevée par le poller')
        v = attendre_lignes(q, "SELECT string_agg(mountpoint || ':' || clients_max, ',' ORDER BY mountpoint)"
                               " FROM traffic WHERE minute > now() - interval '2 minutes'",
                            lambda v: v == 'MIEN1:2,MIEN2:1', 30)
        verifier(v == 'MIEN1:2,MIEN2:1', f'traffic : 2 rovers sur MIEN1, 1 sur MIEN2 ({v})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/concurrent?hours=1', jeton=lect)
        js = js or {}
        pts = js.get('clients_by_minute') or []
        verifier(st == 200 and js.get('hours') == 1 and js.get('step_min') == 1 and js.get('mountpoint') is None
                 and pts and pts[-1].get('clients') == 3 and pts[-1]['at'].endswith(':00Z'),
                 f'1 h : 3 rovers à la dernière minute ({st}, {pts[-1:]})')
        verifier((js.get('peak') or {}).get('clients') == 3, f'1 h : pic de 3 ({js.get("peak")})')

        print('== 2. minutes écrites à la main')
        j0 = "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC')"
        jour = lambda k: q(f"SELECT to_char({j0} - interval '{k} days', 'YYYY-MM-DD')")  # noqa: E731
        q(f"INSERT INTO traffic (minute, mountpoint, clients_max) VALUES"
          f" ({j0} - interval '2 days' + interval '10 hours', 'MIEN1', 7),"
          f" ({j0} - interval '2 days' + interval '10 hours', 'MIEN2', 5),"
          f" ({j0} - interval '2 days' + interval '11 hours', 'MIEN1', 8),"
          f" ({j0} - interval '1 days' + interval '3 hours', 'MIEN1', 6),"
          f" ({j0} - interval '1 days' + interval '4 hours', 'MIEN1', 6),"
          f" ({j0} - interval '9 days', 'MIEN1', 50),"
          f" ({j0}, 'MIEN1', 20)"
          " ON CONFLICT (minute, mountpoint) DO UPDATE SET clients_max = EXCLUDED.clients_max")
        j2, j1, j = jour(2), jour(1), jour(0)
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/concurrent', jeton=lect)
        js = js or {}
        verifier(st == 200 and js.get('hours') == 24 and js.get('step_min') == 1, f'24 h par défaut ({st})')
        verifier(js.get('peak') == {'at': j + 'T00:00:00Z', 'clients': 20}, f'pic de la fenêtre ({js.get("peak")})')
        verifier(js.get('peak_today') == {'at': j + 'T00:00:00Z', 'clients': 20},
                 f'pic du jour UTC ({js.get("peak_today")})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/concurrent?hours=168', jeton=lect)
        js = js or {}
        pts = js.get('clients_by_minute') or []
        import datetime as dt
        p = lambda s: dt.datetime.strptime(s, '%Y-%m-%dT%H:%M:%SZ').replace(tzinfo=dt.timezone.utc)  # noqa: E731
        verifier(st == 200 and js.get('step_min') == 7 and 0 < len(pts) <= 1440
                 and all(int(p(x['at']).timestamp()) % 420 == 0 for x in pts),
                 f'168 h : tranches de 7 min ({len(pts)} points)')
        cible = p(j2 + 'T10:00:00Z').timestamp()
        tr = [x for x in pts if p(x['at']).timestamp() <= cible < p(x['at']).timestamp() + 420]
        verifier(len(tr) == 1 and tr[0]['clients'] == 12, f'J-2 10 h : 7 + 5 = 12 rovers dans sa tranche ({tr})')
        verifier(js.get('peak') == {'at': j + 'T00:00:00Z', 'clients': 20}, 'la minute de J-9 est hors fenêtre')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/concurrent?hours=168&mountpoint=MIEN2', jeton=lect)
        js = js or {}
        verifier(st == 200 and js.get('mountpoint') == 'MIEN2'
                 and js.get('peak') == {'at': j2 + 'T10:00:00Z', 'clients': 5}, f'MIEN2 seule : pic de 5 ({js.get("peak")})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/concurrent?hours=0', jeton=lect)
        verifier(st == 200 and (js or {}).get('hours') == 1, 'hours=0 ramené à 1')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/concurrent?hours=100000', jeton=lect)
        verifier(st == 200 and (js or {}).get('hours') == 168 and js.get('step_min') == 7, 'hours ramené à 168')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/concurrent?mountpoint=INCONNUE', jeton=lect)
        verifier(st == 200 and js.get('clients_by_minute') == [] and js.get('peak') is None
                 and js.get('peak_today') is None, f'base sans trafic : vide ({js})')

        print('== 3. pics par jour')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/peaks?days=7', jeton=lect)
        js = js or {}
        verifier(st == 200 and js.get('days') == 7 and js.get('peaks') == [
            {'day': j2, 'rovers_max': 12, 'at': j2 + 'T10:00:00Z'},
            {'day': j1, 'rovers_max': 6, 'at': j1 + 'T03:00:00Z'},
            {'day': j, 'rovers_max': 20, 'at': j + 'T00:00:00Z'}],
            f'7 jours : J-2 12, J-1 6 (première minute des deux égales), aujourd\'hui 20 ({js.get("peaks")})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/peaks?days=7&mountpoint=MIEN1', jeton=lect)
        verifier(st == 200 and [(x['day'], x['rovers_max'], x['at'][11:16]) for x in (js or {}).get('peaks', [])]
                 == [(j2, 8, '11:00'), (j1, 6, '03:00'), (j, 20, '00:00')], f'MIEN1 seule ({js and js.get("peaks")})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/peaks', jeton=lect)
        verifier(st == 200 and js.get('days') == 30 and len(js.get('peaks', [])) == 4
                 and js['peaks'][0]['rovers_max'] == 50, '30 jours par défaut : J-9 compris')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/peaks?days=0', jeton=lect)
        verifier(st == 200 and js.get('days') == 1 and [x['day'] for x in js.get('peaks', [])] == [j],
                 'days=0 ramené à 1 : aujourd\'hui seulement')
        st, js = requete(h.port, 'GET', '/api/v1/stats/network/peaks?days=999', jeton=lect)
        verifier(st == 200 and js.get('days') == 182, 'days ramené à 182')

        print('== 4. droits et paramètres')
        for route in ('concurrent', 'peaks'):
            st, _ = requete(h.port, 'GET', f'/api/v1/stats/network/{route}')
            verifier(st == 401, f'{route} : sans compte, 401 ({st})')
            st, _ = requete(h.port, 'GET', f'/api/v1/stats/network/{route}', jeton=prop)
            verifier(st == 403, f'{route} : propriétaire sans base précisée, 403 ({st})')
            st, _ = requete(h.port, 'GET', f'/api/v1/stats/network/{route}?mountpoint=MIEN1', jeton=prop)
            verifier(st == 403, f'{route} : propriétaire, base d\'un autre, 403 ({st})')
            st, js = requete(h.port, 'GET', f'/api/v1/stats/network/{route}?mountpoint=MIEN2', jeton=prop)
            verifier(st == 200 and (js or {}).get('mountpoint') == 'MIEN2', f'{route} : propriétaire, sa base, 200 ({st})')
            for mauvais in ('mountpoint=a%2Fb', 'mountpoint=', 'hours=x', 'days=1e3'):
                st, _ = requete(h.port, 'GET', f'/api/v1/stats/network/{route}?' + mauvais, jeton=lect)
                attendu = 400 if (mauvais.startswith('mountpoint') or (route == 'concurrent') == mauvais.startswith('hours')) else 200
                verifier(st == attendu, f'{route} : {mauvais} → {attendu} ({st})')
    finally:
        code = h.arreter()
        fc.send_signal(signal.SIGTERM)
        try:
            fc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            fc.kill()
        log_fc.close()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    journal = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(journal, 'journal du hub et du poller')
    ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-simultanes-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_simultanes : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
