#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Débits par lien (pages Vigie, propre au hub C), de bout en bout : GET /api/v1/stats/flows.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, sans relevé (rien de
nouveau n'est collecté : tout vient de la table traffic). Minutes de trafic écrites à la main pour
des points de montage de chaque genre : bases, sorties SSR et Ginan, cible d'un relais
transformateur, point virtuel du caster (relevé caster:virtual), station virtuelle VBS et son
amont, et un inconnu.

  1. genre de chaque point de montage, octets et débits moyens, regroupement par genre, total ;
  2. fenêtre (minutes) et ses bornes, réponse vide sans trafic ;
  3. droits (personnel seulement) et paramètres refusés.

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
DB = 'essai_donnees_flux'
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
                   'CASTER_ADM_PORT': str(port_fc), 'VBS_MOUNTPOINT': 'VBSX'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES"
          " ('MIEN1', 'local', 'active', 'FRA'), ('MIEN2', 'local', 'active', 'FRA')")
        q("INSERT INTO ssr_config (id, output_password, output_mountpoint, ginan_mountpoint, eph_mountpoint) VALUES"
          " (1, 'factice', 'SSRX', 'GINX', 'EPHX') ON CONFLICT (id) DO UPDATE SET output_mountpoint = 'SSRX',"
          " ginan_mountpoint = 'GINX', eph_mountpoint = 'EPHX'")
        q("INSERT INTO transform_rules (name, source_mount, target_mount, rules, target_password)"
          " VALUES ('essai', 'MIEN1', 'MIEN1_T', '[]', 'factice')")
        q("INSERT INTO settings (key, value) VALUES ('caster:virtual',"
          " '{\"state\": \"ok\", \"mountpoints\": [{\"name\": \"NEAR\", \"type\": \"near\"}, 7]}')"
          " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value")
        # Deux minutes dans la fenêtre de 5 min, une hors fenêtre (il y a 20 min).
        rows = []
        for mp, rx, tx, cl in (('MIEN1', 60000, 30000, 2), ('MIEN2', 15000, 0, 0), ('SSRX', 0, 7500, 3),
                               ('GINX', 0, 1500, 1), ('MIEN1_T', 0, 3000, 1), ('NEAR', 0, 4500, 2),
                               ('VBSX', 0, 6000, 1), ('VBSX:vbsd', 9000, 0, 0), ('INCONNU', 300, 300, 1)):
            rows.append(f"(date_trunc('minute', now()) - interval '1 minute', '{mp}', {rx // 2}, {tx // 2}, {cl})")
            rows.append(f"(date_trunc('minute', now()) - interval '2 minutes', '{mp}', {rx // 2}, {tx // 2}, {cl - 1 if cl else 0})")
        rows.append("(date_trunc('minute', now()) - interval '20 minutes', 'MIEN1', 999999, 999999, 9)")
        q('INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max) VALUES ' + ', '.join(rows))
        # Salves analysées par mh-qc (stream_sky) : deux bases dans la fenêtre, une ligne hors fenêtre.
        q("INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite) VALUES"
          " ('MIEN1', now() - interval '1 minute', 60, '[]', '{\"bursts\": 60, \"pattern_share\": 1.0}'),"
          " ('MIEN2', now() - interval '2 minutes', 60, '[]', '{\"bursts\": 40, \"pattern_share\": 0.5}'),"
          " ('MIEN2', now() - interval '20 minutes', 60, '[]', '{\"bursts\": 1000, \"pattern_share\": 0}')")
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.40')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        for nom, role in (('lecteur.essai', 'viewer'), ('proprio.essai', 'owner')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
        lect = (login(h.port, 'lecteur.essai', MDP, '198.51.100.41')[1] or {}).get('token', '')
        prop = (login(h.port, 'proprio.essai', MDP, '198.51.100.42')[1] or {}).get('token', '')

        print('== 1. genres et débits sur 5 minutes')
        st, js = requete(h.port, 'GET', '/api/v1/stats/flows', jeton=lect)
        js = js or {}
        verifier(st == 200 and js.get('minutes') == 5, f'5 minutes par défaut ({st})')
        f = {x['mountpoint']: x for x in js.get('flows', [])}
        genres = {k: v['kind'] for k, v in f.items()}
        verifier(genres == {'MIEN1': 'base', 'MIEN2': 'base', 'SSRX': 'ssr', 'GINX': 'ssr', 'MIEN1_T': 'transformation',
                            'NEAR': 'virtual', 'VBSX': 'virtual', 'VBSX:vbsd': 'virtual', 'INCONNU': 'other'},
                 f'genres ({genres})')
        m1 = f.get('MIEN1', {})
        verifier(m1.get('rx_bytes') == 60000 and m1.get('tx_bytes') == 30000 and m1.get('rx_bps') == 1600
                 and m1.get('tx_bps') == 800 and m1.get('clients_max') == 2,
                 f'MIEN1 : 60 000 o en 300 s = 1 600 bit/s ; la minute d\'il y a 20 min est hors fenêtre ({m1})')
        verifier([x['mountpoint'] for x in js.get('flows', [])][:2] == ['MIEN1', 'MIEN2'],
                 'trié par genre puis par nom')
        g = {x['kind']: x for x in js.get('by_kind', [])}
        verifier(g.get('ssr', {}).get('mountpoints') == 2 and g['ssr'].get('tx_bytes') == 9000
                 and g['ssr'].get('tx_bps') == 240, f'par genre : SSR ({g.get("ssr")})')
        verifier(g.get('virtual', {}).get('mountpoints') == 3 and g['virtual'].get('rx_bytes') == 9000,
                 f'par genre : virtuels, amont de la VBS compris ({g.get("virtual")})')
        tot = js.get('total') or {}
        verifier(tot.get('rx_bytes') == 84300 and tot.get('tx_bytes') == 52800 and tot.get('rx_bps') == 2248,
                 f'total ({tot})')

        sky = js.get('sky') or {}
        verifier(sky == {'bases': 2, 'bursts': 100, 'conform_pct': 80.0},
                 f'salves sur 5 min : (60 × 100 % + 40 × 50 %) / 100 = 80 %, la ligne d\'il y a 20 min hors fenêtre ({sky})')

        print('== 2. fenêtre')
        st, js = requete(h.port, 'GET', '/api/v1/stats/flows?minutes=30', jeton=lect)
        m1 = next((x for x in (js or {}).get('flows', []) if x['mountpoint'] == 'MIEN1'), {})
        verifier(st == 200 and js.get('minutes') == 30 and m1.get('rx_bytes') == 60000 + 999999
                 and m1.get('clients_max') == 9, f'30 minutes : la minute d\'il y a 20 min comptée ({m1})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/flows?minutes=0', jeton=lect)
        verifier(st == 200 and js.get('minutes') == 1, 'minutes=0 ramené à 1')
        st, js = requete(h.port, 'GET', '/api/v1/stats/flows?minutes=99999', jeton=lect)
        verifier(st == 200 and js.get('minutes') == 1440, 'minutes ramené à 1 440')
        verifier((js.get('sky') or {}).get('bursts') == 1100 and js['sky'].get('conform_pct') == 7.3,
                 f'salves sur 30 min : 80 conformes sur 1 100 ({js.get("sky")})')
        q("DELETE FROM traffic")
        q("DELETE FROM stream_sky")
        st, js = requete(h.port, 'GET', '/api/v1/stats/flows', jeton=lect)
        verifier(st == 200 and js.get('flows') == [] and js.get('by_kind') == []
                 and js.get('total') == {'rx_bytes': 0, 'tx_bytes': 0, 'rx_bps': 0, 'tx_bps': 0}
                 and js.get('sky') == {'bases': 0, 'bursts': 0, 'conform_pct': None}, f'sans trafic ni salve ({js})')

        print('== 3. droits et paramètres')
        st, _ = requete(h.port, 'GET', '/api/v1/stats/flows')
        verifier(st == 401, f'sans compte : 401 ({st})')
        st, _ = requete(h.port, 'GET', '/api/v1/stats/flows', jeton=prop)
        verifier(st == 403, f'propriétaire : 403 ({st})')
        for mauvais in ('minutes=x', 'minutes=1.5', 'minutes='):
            st, _ = requete(h.port, 'GET', '/api/v1/stats/flows?' + mauvais, jeton=lect)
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
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-flux-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_flux : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
