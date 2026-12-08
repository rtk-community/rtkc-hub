#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Rovers distincts et heures servies (pages Vigie, propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et
un faux caster (tools/faux_caster.c) qui annonce trois sessions de rover : deux du même rover
(même adresse) sur MIEN1, une d'un autre rover sur MIEN2.

  1. collecte « rovers_distincts » éteinte par défaut : aucune empreinte, heures servies rendues ;
  2. allumage par un administrateur : sel tiré, jamais rendu par l'API ;
  3. empreintes : une par rover, jour et base, SHA-256 du sel, du compte d'appareil et de
     l'adresse, rien en clair ; route (30 jours, une base, heures servies dans la fenêtre) ;
  4. droits du propriétaire et paramètres refusés ;
  5. purge horaire (mh-hubctl purge) au plafond de 182 jours puis à 60 jours, à 5 s près ;
  6. extinction : tout effacé, sel changé, plus aucune empreinte ; rallumée, nouveau sel.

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
DB = 'essai_donnees_distincts'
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
    import datetime as dt
    import hashlib
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    debut = (dt.datetime.now(dt.timezone.utc) - dt.timedelta(minutes=10)).strftime('%Y-%m-%dT%H:%M:%SZ')
    rover = lambda i, ip, mp: {'id': i, 'type': 'client', 'mountpoint': mp, 'ip': ip,  # noqa: E731
                               'user': 'alice.essai', 'user_agent': 'NTRIP essai/1.0', 'received_bytes': 0,
                               'sent_bytes': 100, 'start': debut}
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', racine / 'caster-faux', {
        '41': {'id': 41, 'type': 'source', 'mountpoint': 'MIEN1', 'ip': '192.0.2.1', 'received_bytes': 10,
               'start': debut},
        # 51 et 52 : le même rover (même adresse) reconnecté ; 53 : un autre rover, sur MIEN2.
        '51': rover(51, '192.0.2.51', 'MIEN1'), '52': rover(52, '192.0.2.51', 'MIEN1'),
        '53': rover(53, '192.0.2.53', 'MIEN2')})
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
        for nom, role in (('operateur.essai', 'operator'), ('proprio.essai', 'owner')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
        oper = (login(h.port, 'operateur.essai', MDP, '198.51.100.41')[1] or {}).get('token', '')
        prop = (login(h.port, 'proprio.essai', MDP, '198.51.100.42')[1] or {}).get('token', '')
        q("UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'proprio.essai')"
          " WHERE mountpoint = 'MIEN2'")
        id_admin = q("SELECT id FROM users WHERE username = 'admin'")
        v = attendre_lignes(q, "SELECT count(*) FROM sessions WHERE kind = 'client' AND ended_at IS NULL",
                            lambda v: v == '3', 30)
        verifier(v == '3', f'le poller enregistre les trois sessions de rover ({v})')

        def route(qs='', jeton=oper):
            st, js = requete(h.port, 'GET', '/api/v1/stats/rovers/distinct' + qs, jeton=jeton)
            return st, js or {}

        def attendu_h(jours, mps):
            """Heures servies attendues, calculées ici depuis les dates de la base."""
            now = float(q("SELECT extract(epoch FROM now())"))
            de = float(q(f"SELECT extract(epoch FROM date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC'"
                         f" - interval '{jours - 1} days')"))
            tot = 0.0
            for ligne in q("SELECT extract(epoch FROM started_at) || ',' || COALESCE(extract(epoch FROM ended_at)::text,"
                           " '') FROM sessions WHERE kind = 'client' AND COALESCE(virtual_mountpoint, mountpoint)"
                           f" IN ({mps})").splitlines():
                a, _, b = ligne.partition(',')
                fin = min(float(b) if b else now, now)
                tot += max(0.0, fin - max(float(a), de))
            return tot / 3600

        print('== 1. éteinte par défaut')
        st, js = requete(h.port, 'GET', '/api/v1/collectes', jeton=oper)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'rovers_distincts'), {})
        verifier(st == 200 and d.get('enabled') is False and d.get('personal') is True and d.get('retention_days') == 182,
                 f'collecte listée, personnelle, éteinte ({d})')
        time.sleep(65)  # au moins une tâche de la minute avec les sessions en place
        verifier(q('SELECT count(*) FROM rover_ids_daily') == '0', 'éteinte : aucune empreinte gardée')
        st, js = route('?days=1')
        verifier(st == 200 and js.get('enabled') is False and js.get('distinct_rovers') is None
                 and js.get('sessions') == 3 and abs(js.get('served_hours', -1) - attendu_h(1, "'MIEN1', 'MIEN2'")) <= 0.11,
                 f'éteinte : pas de rovers distincts, heures servies calculées de l\'existant ({js})')

        print('== 2. allumage')
        st, _ = requete(h.port, 'PUT', '/api/v1/collectes/rovers_distincts', {'enabled': True}, jeton=oper)
        verifier(st == 403, f'allumage par un opérateur refusé ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/rovers_distincts', {'enabled': True}, jeton=admin)
        sel1 = q("SELECT value->>'sel' FROM settings WHERE key = 'collecte:rovers_distincts'")
        verifier(st == 200 and len(sel1) == 64 and all(c in '0123456789abcdef' for c in sel1),
                 f'allumée ; sel de 64 chiffres hexadécimaux tiré ({st})')
        verifier(sel1 not in json.dumps(js) and sel1 not in json.dumps(requete(h.port, 'GET', '/api/v1/collectes', jeton=oper)[1]),
                 'le sel n\'est jamais rendu par l\'API')

        print('== 3. empreintes')
        v = attendre_lignes(q, 'SELECT count(*) FROM rover_ids_daily', lambda v: v == '2', 75)
        verifier(v == '2', f'deux empreintes : le rover reconnecté compte une fois ({v})')
        lignes = q("SELECT mountpoint || ',' || ident || ',' || to_char(day AT TIME ZONE 'UTC', 'HH24:MI:SS')"
                   " FROM rover_ids_daily ORDER BY mountpoint").splitlines()
        uh = q("SELECT COALESCE(user_hash, '') FROM sessions WHERE caster_id = 51")
        attendu = [f'MIEN1,{hashlib.sha256(f"{sel1}|{uh}|192.0.2.51".encode()).hexdigest()},00:00:00',
                   f'MIEN2,{hashlib.sha256(f"{sel1}|{uh}|192.0.2.53".encode()).hexdigest()},00:00:00']
        verifier(lignes == attendu, f'empreinte = SHA-256(sel | compte | adresse), jour UTC ({lignes})')
        tout = q("SELECT string_agg(mountpoint || ident, '') FROM rover_ids_daily")
        verifier('192.0.2' not in tout and 'alice' not in tout, 'ni adresse ni compte en clair')
        st, js = route()
        verifier(st == 200 and js.get('enabled') is True and js.get('distinct_rovers') == 2 and js.get('days') == 30
                 and js.get('from', '').endswith('T00:00:00Z'), f'30 jours : 2 rovers distincts ({js})')
        st, js = route('?mountpoint=MIEN1&days=7')
        verifier(st == 200 and js.get('distinct_rovers') == 1 and js.get('sessions') == 2
                 and abs(js.get('served_hours', -1) - attendu_h(7, "'MIEN1'")) <= 0.11, f'MIEN1 : 1 rover, 2 sessions ({js})')
        q("INSERT INTO sessions (caster_id, kind, mountpoint, ip, started_at, last_seen_at, ended_at) VALUES"
          " (900, 'client', 'MIEN2', '192.0.2.90', now() - interval '3 days', now() - interval '3 days',"
          " now() - interval '3 days' + interval '2 hours')")
        st, js = route('?mountpoint=MIEN2&days=7')
        verifier(st == 200 and js.get('sessions') == 2 and abs(js.get('served_hours', -1) - attendu_h(7, "'MIEN2'")) <= 0.11
                 and js.get('served_hours', 0) >= 2.0, f'MIEN2 sur 7 jours : session close de 2 h comptée ({js})')
        st, js = route('?mountpoint=MIEN2&days=1')
        verifier(st == 200 and js.get('sessions') == 1, 'MIEN2 sur 1 jour : la session d\'il y a 3 jours est hors fenêtre')

        print('== 4. droits et paramètres')
        st, _ = route('', jeton='')
        verifier(st == 401, f'sans compte : 401 ({st})')
        st, _ = route('', jeton=prop)
        verifier(st == 403, f'propriétaire sans base : 403 ({st})')
        st, _ = route('?mountpoint=MIEN1', jeton=prop)
        verifier(st == 403, f'propriétaire, base d\'un autre : 403 ({st})')
        st, js = route('?mountpoint=MIEN2', jeton=prop)
        verifier(st == 200 and js.get('distinct_rovers') == 1, f'propriétaire, sa base ({st})')
        for mauvais in ('days=x', 'mountpoint=a%2Fb', 'mountpoint='):
            st, _ = route('?' + mauvais)
            verifier(st == 400, f'{mauvais} : 400 ({st})')
        st, js = route('?days=999')
        verifier(st == 200 and js.get('days') == 182, 'days ramené à 182')

        print('== 5. purge au plafond')
        env = dict(h.env_hubctl)
        for reglage, jours in ((None, 182), (60, 60)):
            if reglage:
                q("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": %d}')"
                  " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value" % reglage)
            q(f"INSERT INTO rover_ids_daily VALUES (clock_timestamp() - make_interval(secs => {jours * 86400 + 5}), 'VIEILLE', 'x'),"
              f" (clock_timestamp() - make_interval(secs => {jours * 86400 - 5}), 'JEUNE', 'x')")
            r = subprocess.run([str(Path(args.hubctl).resolve()), 'purge'], env=env, capture_output=True, timeout=120,
                               stdin=subprocess.DEVNULL)
            verifier(r.returncode == 0 and q("SELECT string_agg(mountpoint, ',' ORDER BY mountpoint) FROM rover_ids_daily"
                                              " WHERE mountpoint IN ('VIEILLE', 'JEUNE')") == 'JEUNE',
                     f'plafond {jours} jours : + 5 s effacée, − 5 s gardée')
            q("DELETE FROM rover_ids_daily WHERE mountpoint IN ('VIEILLE', 'JEUNE')")
        q("DELETE FROM settings WHERE key = 'conservation:jours'")

        print('== 6. extinction')
        avant = int(q('SELECT count(*) FROM rover_ids_daily'))
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/rovers_distincts', {'enabled': False}, jeton=admin)
        sel2 = q("SELECT value->>'sel' FROM settings WHERE key = 'collecte:rovers_distincts'")
        verifier(st == 200 and (js or {}).get('erased') == avant == 2, f'éteinte : {avant} empreintes effacées ({js})')
        verifier(q('SELECT count(*) FROM rover_ids_daily') == '0' and len(sel2) == 64 and sel2 != sel1,
                 'éteinte : table vide, sel changé')
        time.sleep(65)
        verifier(q('SELECT count(*) FROM rover_ids_daily') == '0', 'éteinte : plus aucune empreinte ensuite')
        st, js = route()
        verifier(st == 200 and js.get('enabled') is False and js.get('distinct_rovers') is None, 'éteinte : route sans compte')
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/rovers_distincts', {'enabled': True}, jeton=admin)
        sel3 = q("SELECT value->>'sel' FROM settings WHERE key = 'collecte:rovers_distincts'")
        verifier(st == 200 and sel3 not in (sel1, sel2), 'rallumée : nouveau sel')
        v = attendre_lignes(q, 'SELECT count(*) FROM rover_ids_daily', lambda v: v == '2', 75)
        nouv = q("SELECT ident FROM rover_ids_daily WHERE mountpoint = 'MIEN1'")
        verifier(v == '2' and nouv != attendu[0].split(',')[1], 'rallumée : empreintes reprises, impossibles à rapprocher des anciennes')
        requete(h.port, 'PUT', '/api/v1/collectes/rovers_distincts', {'enabled': False}, jeton=admin)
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
    verifier(f'collecte rovers_distincts allumée dans le back-office par le compte n° {id_admin}' in journal,
             'journal : allumage noté avec le numéro du compte')
    verifier('collecte rovers_distincts éteinte dans le back-office par le compte n° ' in journal,
             'journal : extinction notée')
    for m in ('operateur.essai', 'proprio.essai', 'alice.essai', sel1):
        verifier(m not in journal, f'journal : « {m[:12]} » absent')
    verifier('rovers distincts :' not in journal, 'journal : aucun échec de relevé')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-distincts-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_distincts : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
