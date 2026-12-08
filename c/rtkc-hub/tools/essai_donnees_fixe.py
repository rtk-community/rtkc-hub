#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""GET /api/v1/rovers/stats?hours=&max_km= (pages Vigie, propres au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, sans relevé : quatre
sessions de rover écrites à la main (sessions + rover_sessions), maintenant = T :
  S1 MIEN1, de T-3 h à maintenant, 5 km, 2 h fixé + 1 h flottant ;
  S2 MIEN1, de T-30 min à T-10 min, 30 km, 20 min flottant ;
  S3 MIEN2, de T-5 h à T-2 h, 10 km, 3 h fixé ;
  S4 MIEN1, il y a 2 jours, 1 h, distance inconnue, 1 h fixé.

  1. sans hours ni max_km : la route du Rust, inchangée (pas de champ window_hours) ;
  2. hours : sessions actives dans la fenêtre, temps ramenés à la part passée dedans ;
  3. max_km : sessions de distance connue et plus courte ;
  4. droits du propriétaire et paramètres refusés.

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
DB = 'essai_donnees_fixe'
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
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', racine / 'caster-faux', {})
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30', 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
                   'CASTER_ADM_PORT': str(port_fc)})
    try:
        verifier(h.attendre(), 'le hub démarre')
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES"
          " ('MIEN1', 'local', 'active', 'FRA'), ('MIEN2', 'local', 'active', 'FRA')")
        q("INSERT INTO sessions (id, caster_id, kind, mountpoint, ip, started_at, last_seen_at, ended_at, distance_km)"
          " VALUES (1, 101, 'client', 'MIEN1', '192.0.2.1', now() - interval '3 hours', now(), NULL, 5),"
          " (2, 102, 'client', 'MIEN1', '192.0.2.2', now() - interval '30 minutes', now(),"
          " now() - interval '10 minutes', 30),"
          " (3, 103, 'client', 'MIEN2', '192.0.2.3', now() - interval '5 hours', now(), now() - interval '2 hours', 10),"
          " (4, 104, 'client', 'MIEN1', '192.0.2.4', now() - interval '2 days', now(), now() - interval '47 hours', NULL)")
        q("INSERT INTO rover_sessions (session_id, time_fix_s, time_float_s) VALUES"
          " (1, 7200, 3600), (2, 0, 1200), (3, 10800, 0), (4, 3600, 0)")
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

        def stats(qs, jeton=lect):
            st, js = requete(h.port, 'GET', '/api/v1/rovers/stats' + qs, jeton=jeton)
            return st, js or {}

        print('== 1. route du Rust inchangée')
        st, js = stats('')
        verifier(st == 200 and 'window_hours' not in js and 'max_km' not in js and js.get('days') == 7
                 and js.get('sessions') == 4, f'sans hours ni max_km : 7 jours, 4 sessions ({st}, {js.get("sessions")})')
        verifier(js.get('fix_pct') == 81.8, f'7 jours : 6 h fixé sur 7 h 20 = 81,8 % ({js.get("fix_pct")})')

        print('== 2. fenêtre en heures')
        st, js = stats('?hours=1')
        verifier(st == 200 and js.get('window_hours') == 1 and js.get('days') is None and js.get('max_km') is None
                 and js.get('sessions') == 2, f'1 h : S1 et S2 ({st}, {js.get("sessions")})')
        verifier(js.get('fix_pct') == 50.0, f'1 h : 40 min fixé sur 1 h 20 = 50 % ({js.get("fix_pct")})')
        verifier(js.get('hours') == 1.3, f'1 h : 1 h 20 d\'usage dans la fenêtre ({js.get("hours")})')
        qh = js.get('quality_hours') or {}
        verifier(abs(float(qh.get('fix') or 0) - 0.67) <= 0.01 and abs(float(qh.get('float') or 0) - 0.67) <= 0.01,
                 f'1 h : temps par qualité ramenés à la fenêtre ({qh})')
        verifier({b['mountpoint'] for b in js.get('by_base', [])} == {'MIEN1'}, 'par base : MIEN1 seule')
        st, js = stats('?hours=24')
        verifier(st == 200 and js.get('sessions') == 3 and js.get('fix_pct') == 78.9,
                 f'24 h : S1, S2, S3 entières, 5 h fixé sur 6 h 20 = 78,9 % ({js.get("sessions")}, {js.get("fix_pct")})')
        st, js = stats('?hours=99')
        verifier(st == 200 and js.get('window_hours') == 24, 'hours ramené à 24')
        st, js = stats('?hours=1&mountpoint=MIEN2')
        verifier(st == 200 and js.get('sessions') == 0 and js.get('fix_pct') is None, 'MIEN2 sur 1 h : aucune session')

        print('== 3. distance')
        st, js = stats('?max_km=20')
        verifier(st == 200 and js.get('max_km') == 20 and js.get('days') == 7 and js.get('window_hours') is None
                 and js.get('sessions') == 2, f'moins de 20 km, 7 jours : S1 et S3 ({st}, {js.get("sessions")})')
        verifier(js.get('fix_pct') == 83.3, f'moins de 20 km : 5 h fixé sur 6 h = 83,3 % ({js.get("fix_pct")})')
        st, js = stats('?hours=1&max_km=20')
        verifier(st == 200 and js.get('sessions') == 1 and js.get('fix_pct') == 66.7,
                 f'1 h et moins de 20 km : S1, 66,7 % ({js.get("sessions")}, {js.get("fix_pct")})')
        st, js = stats('?max_km=20&mountpoint=MIEN1&days=30')
        verifier(st == 200 and js.get('sessions') == 1 and js.get('days') == 30, 'MIEN1, 30 jours, moins de 20 km : S1')

        print('== 4. droits et paramètres')
        st, _ = stats('?hours=1', jeton='')
        verifier(st == 401, f'sans compte : 401 ({st})')
        st, _ = stats('?hours=1', jeton=prop)
        verifier(st == 400, f'propriétaire sans base : 400, comme la route du Rust ({st})')
        st, _ = stats('?hours=1&mountpoint=MIEN1', jeton=prop)
        verifier(st == 403, f'propriétaire, base d\'un autre : 403 ({st})')
        st, js = stats('?hours=24&max_km=20&mountpoint=MIEN2', jeton=prop)
        verifier(st == 200 and js.get('sessions') == 1 and js.get('fix_pct') == 100.0, f'propriétaire, sa base ({st})')
        for mauvais in ('max_km=0', 'max_km=-2', 'max_km=inf', 'max_km=20001', 'max_km=x', 'hours=x', 'hours=1.5'):
            st, _ = stats('?' + mauvais)
            verifier(st == 400, f'{mauvais} : 400 ({st})')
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
    socle.sans_rapport_assainisseur(journal, 'journal du hub')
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
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-fixe-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_fixe : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
