#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Historique des écarts des sources SSR (page SSR, propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et
un faux caster (tools/faux_caster.c) sans session. L'état des sources SSR (écrit d'ordinaire par
gnss-ssr) est posé à la main : SRC1 comparée à l'instant, SRC2 comparée il y a 5 minutes, SRC3
coupée, SRC4 sans écart chiffré.

  1. collecte « ssr_ecarts » éteinte par défaut : rien de gardé, route vide ;
  2. allumage par un administrateur (un opérateur est refusé) ;
  3. relevé de la minute : SRC1 seule, valeurs recopiées ; route (pas de 60 s, moyennes par pas
     au-delà de 24 h recalculées hors du C, filtre par source) ;
  4. droits (personnel seulement) et paramètres refusés ;
  5. purge horaire (mh-hubctl purge) au plafond de 182 jours puis à 60 jours, à 5 s près ;
  6. extinction : tout effacé, plus rien de gardé ensuite.

Lancé par « make essai-donnees » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import math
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
DB = 'essai_donnees_ssr'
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
                   'CASTER_ADM_PORT': str(port_fc), 'MH_POLLER': str(Path(args.poller).resolve())})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.40')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        for nom, role in (('operateur.essai', 'operator'), ('lecteur.essai', 'viewer'), ('proprio.essai', 'owner')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
        oper = (login(h.port, 'operateur.essai', MDP, '198.51.100.41')[1] or {}).get('token', '')
        lect = (login(h.port, 'lecteur.essai', MDP, '198.51.100.43')[1] or {}).get('token', '')
        prop = (login(h.port, 'proprio.essai', MDP, '198.51.100.42')[1] or {}).get('token', '')
        ids = {}
        for nom in ('SRC1', 'SRC2', 'SRC3', 'SRC4'):
            ids[nom] = int(q(f"INSERT INTO ssr_sources (name, mountpoint) VALUES ('{nom}', '{nom}MP') RETURNING id"))
        etat = {'SRC1': ("'up'", "'[0.0123, 0.0456, -0.0789, 0.1011]'", "now()"),
                'SRC2': ("'up'", "'[0.5, 0.5, 0.5, 0.5]'", "now() - interval '5 minutes'"),
                'SRC3': ("'down'", "'[0.7, 0.7, 0.7, 0.7]'", "now()"),
                'SRC4': ("'up'", "'[0.1, null, 0.1, 0.1]'", "now()")}
        for nom, (statut, rms, quand) in etat.items():
            q(f"INSERT INTO ssr_source_state (source_id, status, rms) VALUES ({ids[nom]}, {statut}, {rms}::jsonb)")
            q(f"INSERT INTO ssr_source_daily (source_id, day, samples, updated_at)"
              f" VALUES ({ids[nom]}, (now() AT TIME ZONE 'UTC')::date, 1, {quand})")

        def route(qs='', jeton=oper):
            st, js = requete(h.port, 'GET', '/api/v1/ssr/history' + qs, jeton=jeton)
            return st, js or {}

        def frais():
            """SRC1 reste « comparée à l'instant » pendant tout l'essai."""
            q(f"UPDATE ssr_source_daily SET updated_at = now() WHERE source_id IN ({ids['SRC1']}, {ids['SRC3']},"
              f" {ids['SRC4']})")

        print('== 1. éteinte par défaut')
        st, js = requete(h.port, 'GET', '/api/v1/collectes', jeton=oper)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'ssr_ecarts'), {})
        verifier(st == 200 and d.get('enabled') is False and d.get('personal') is False
                 and d.get('retention_days') == 182, f'collecte listée, non personnelle, éteinte ({d})')
        for _ in range(13):
            frais()
            time.sleep(5)
        verifier(q('SELECT count(*) FROM ssr_deviation') == '0', 'éteinte : rien de gardé après une minute')
        st, js = route()
        verifier(st == 200 and js.get('enabled') is False and js.get('sources') == [] and js.get('since') is None
                 and js.get('hours') == 24 and js.get('step_s') == 60 and js.get('source_id') is None,
                 f'éteinte : route vide ({js})')

        print('== 2. allumage')
        st, _ = requete(h.port, 'PUT', '/api/v1/collectes/ssr_ecarts', {'enabled': True}, jeton=oper)
        verifier(st == 403, f'allumage par un opérateur refusé ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/ssr_ecarts', {'enabled': True}, jeton=admin)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'ssr_ecarts'), {})
        verifier(st == 200 and d.get('enabled') is True and d.get('since'), f'allumée ({st})')

        print('== 3. relevé et route')
        fin = time.time() + 75
        while time.time() < fin and q('SELECT count(*) FROM ssr_deviation') == '0':
            frais()
            time.sleep(1)
        lignes = q("SELECT source_id || ',' || radial || ',' || along || ',' || cross_track || ',' || clock"
                   " || ',' || (minute = date_trunc('minute', minute)) FROM ssr_deviation").splitlines()
        verifier(lignes == [f"{ids['SRC1']},0.0123,0.0456,-0.0789,0.1011,true"],
                 f'SRC1 seule relevée, valeurs recopiées, à la minute ({lignes})')
        # Historique posé à la main sur 3 jours, minutes au hasard, pour les moyennes par pas.
        q(f"INSERT INTO ssr_deviation SELECT date_trunc('minute', now()) - make_interval(mins => m), {ids['SRC1']},"
          f" m / 1000.0, -m / 2000.0, 0.01, (m % 7) / 100.0 FROM generate_series(3, 4300, 37) m")
        q(f"INSERT INTO ssr_deviation SELECT date_trunc('minute', now()) - make_interval(mins => m), {ids['SRC2']},"
          f" 0.2, 0.2, 0.2, 0.2 FROM generate_series(5, 50, 5) m")
        brut = [tuple(x.split(',')) for x in q(
            "SELECT source_id || ',' || extract(epoch FROM minute)::bigint || ',' || radial || ',' || along || ','"
            " || cross_track || ',' || clock || ',' || (minute > date_trunc('minute', now()) - interval '48 hours')"
            " || ',' || (minute > date_trunc('minute', now()) - interval '1 hour') FROM ssr_deviation").splitlines()]

        def attendu(sid, pas, col):
            pts = {}
            for s, e, r, a, x, k, in48, in1 in brut:
                if int(s) != sid or (col == 48 and in48 != 'true') or (col == 1 and in1 != 'true'):
                    continue
                b = int(e) // pas * pas
                pts.setdefault(b, []).append((float(r), float(a), float(x), float(k)))
            return {b: (len(v), [round(sum(c) / len(v), 4) for c in zip(*v)]) for b, v in pts.items()}

        st, js = route('?hours=48', jeton=oper)
        s1 = next((s for s in js.get('sources', []) if s.get('source_id') == ids['SRC1']), {})
        exp = attendu(ids['SRC1'], 120, 48)
        import datetime as dt
        got = {int(dt.datetime.strptime(p['at'], '%Y-%m-%dT%H:%M:%SZ').replace(tzinfo=dt.timezone.utc).timestamp()):
               (p['n'], [p['radial'], p['along'], p['cross'], p['clock']]) for p in s1.get('points', [])}
        verifier(st == 200 and js.get('enabled') is True and js.get('step_s') == 120 and js.get('hours') == 48
                 and s1.get('name') == 'SRC1', f'48 h : pas de 120 s ({st}, {js.get("step_s")})')
        ecart = max((abs(a - b) for k in exp for a, b in zip(exp[k][1], got.get(k, (0, [math.inf] * 4))[1])),
                    default=math.inf)
        verifier(set(got) == set(exp) and all(got[k][0] == exp[k][0] for k in exp) and ecart < 0.00011,
                 f'48 h : {len(exp)} pas, comptes et moyennes recalculés hors du C (écart {ecart})')
        ats = [p['at'] for p in s1.get('points', [])]
        verifier(ats == sorted(ats), 'points triés par date')
        st, js = route('?hours=1')
        s1 = next((s for s in js.get('sources', []) if s.get('source_id') == ids['SRC1']), {})
        exp = attendu(ids['SRC1'], 60, 1)
        verifier(st == 200 and js.get('step_s') == 60 and len(s1.get('points', [])) == len(exp)
                 and all(p['n'] == 1 for p in s1.get('points', [])), f'1 h : une minute par point ({len(exp)})')
        verifier([s['source_id'] for s in js.get('sources', [])] == sorted([ids['SRC1'], ids['SRC2']]),
                 'sources triées, sans celles qui n\'ont pas de point')
        st, js = route(f"?hours=1&source_id={ids['SRC2']}")
        verifier(st == 200 and js.get('source_id') == ids['SRC2'] and [s['source_id'] for s in js.get('sources', [])]
                 == [ids['SRC2']] and len(js['sources'][0]['points']) == 10, 'filtre par source')
        st, js = route('?hours=4368')
        verifier(st == 200 and js.get('step_s') == 10920 and all(len(s['points']) <= 1440 for s in js.get('sources', [])),
                 '182 jours : pas de 10 920 s')

        print('== 4. droits et paramètres')
        st, _ = route('', jeton='')
        verifier(st == 401, f'sans compte : 401 ({st})')
        st, _ = route('', jeton=prop)
        verifier(st == 403, f'propriétaire : 403 ({st})')
        st, _ = route('', jeton=lect)
        st2, _ = requete(h.port, 'GET', '/api/v1/ssr', jeton=lect)
        verifier(st == st2, f'lecteur : comme GET /ssr ({st}, {st2})')
        for mauvais in ('hours=x', 'source_id=0', 'source_id=-3', 'source_id=a', 'hours=1&hours=2'):
            st, _ = route('?' + mauvais)
            verifier(st == 400, f'{mauvais} : 400 ({st})')

        print('== 5. purge au plafond')
        env = dict(h.env_hubctl)
        for reglage, jours in ((None, 182), (60, 60)):
            if reglage:
                q("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": %d}')"
                  " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value" % reglage)
            q(f"INSERT INTO ssr_deviation VALUES (clock_timestamp() - make_interval(secs => {jours * 86400 + 5}), {ids['SRC3']},"
              f" 1, 1, 1, 1), (clock_timestamp() - make_interval(secs => {jours * 86400 - 5}), {ids['SRC4']}, 2, 2, 2, 2)")
            r = subprocess.run([str(Path(args.hubctl).resolve()), 'purge'], env=env, capture_output=True, timeout=120,
                               stdin=subprocess.DEVNULL)
            verifier(r.returncode == 0 and q(f"SELECT string_agg(source_id::text, ',') FROM ssr_deviation"
                                              f" WHERE source_id IN ({ids['SRC3']}, {ids['SRC4']})") == str(ids['SRC4']),
                     f'plafond {jours} jours : + 5 s effacée, − 5 s gardée')
            q(f"DELETE FROM ssr_deviation WHERE source_id IN ({ids['SRC3']}, {ids['SRC4']})")
        q("DELETE FROM settings WHERE key = 'conservation:jours'")

        print('== 6. extinction')
        avant = int(q('SELECT count(*) FROM ssr_deviation'))
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/ssr_ecarts', {'enabled': False}, jeton=admin)
        verifier(st == 200 and (js or {}).get('erased', -1) >= avant > 0,
                 f'éteinte : {avant} lignes effacées au moins ({(js or {}).get("erased")})')
        for _ in range(13):
            frais()
            time.sleep(5)
        verifier(q('SELECT count(*) FROM ssr_deviation') == '0', 'éteinte : rien de gardé ensuite')
        st, js = route()
        verifier(st == 200 and js.get('enabled') is False and js.get('sources') == [], 'éteinte : route vide')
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
    verifier('collecte ssr_ecarts allumée dans le back-office par le compte n° ' in journal, 'journal : allumage noté')
    verifier('collecte ssr_ecarts éteinte dans le back-office par le compte n° ' in journal, 'journal : extinction notée')
    verifier('écarts SSR :' not in journal, 'journal : aucun échec de relevé')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-ssr-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_ssr : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
