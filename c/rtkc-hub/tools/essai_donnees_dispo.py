#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Disponibilité des bases par quart d'heure (pages Vigie, propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et
un faux caster (tools/faux_caster.c) dont l'API d'administration annonce une seule source, MIEN1.
Bases : MIEN1 (active, FRA, présente), MIEN2 (active, FRA, muette), MIEN3 (degraded, DEU, muette),
MIEN4 (archivée) et MIEN5 (en validation), ces deux-là jamais relevées.

  1. collecte éteinte par défaut : aucun relevé, route à vide (enabled false) ;
  2. réglage : lecture par le personnel, réglage par un administrateur seulement, nom inconnu 404,
     corps invalide 400 ; allumage journalisé avec le numéro du compte, jamais son nom ;
  3. relevés du poller : une passe par base en service, présente pour MIEN1 seulement ;
  4. GET /api/v1/stats/availability : part en %, quarts d'heure, pays, jours, coupures regroupées,
     droits du propriétaire (ses bases seulement) ;
  5. purge horaire (mh-hubctl purge) au plafond de 182 jours, à 5 s près, puis au réglage de
     conservation (60 jours) ;
  6. extinction : tout est effacé dans la même transaction, plus aucun relevé ensuite, journalisée.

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
DB = 'essai_donnees_dispo'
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
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', racine / 'caster-faux', {
        '41': {'id': 41, 'type': 'source', 'mountpoint': 'MIEN1', 'ip': '192.0.2.1', 'received_bytes': 10,
               'start': '2026-11-20T01:00:00Z'}})
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30', 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
                   'CASTER_ADM_PORT': str(port_fc), 'MH_POLLER': str(Path(args.poller).resolve())})
    try:
        verifier(h.attendre(), 'le hub démarre')
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES"
          " ('MIEN1', 'local', 'active', 'FRA'), ('MIEN2', 'local', 'active', 'FRA'),"
          " ('MIEN3', 'local', 'degraded', 'DEU'), ('MIEN4', 'local', 'archived', 'FRA'),"
          " ('MIEN5', 'local', 'validation', 'FRA')")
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

        print('== 1. éteinte par défaut')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability')
        verifier(st == 401, f'lecture sans compte refusée ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/collectes', jeton=oper)
        l = (js or {}).get('collectes', [])
        d = next((c for c in l if c.get('name') == 'disponibilite'), {})
        verifier(st == 200 and d.get('enabled') is False and d.get('since') is None and d.get('personal') is False
                 and d.get('retention_days') == 182 and d.get('title'), f'collecte listée, éteinte ({st}, {d})')
        time.sleep(11)  # au moins deux relevés des sessions (toutes les 5 s)
        verifier(q('SELECT count(*) FROM base_activity_15min') == '0', 'éteinte : aucun relevé gardé')
        verifier(q("SELECT count(*) FROM bases WHERE mountpoint = 'MIEN1' AND last_seen_at IS NOT NULL") == '1',
                 'le poller relève bien les sessions du faux caster (MIEN1 vue)')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability', jeton=oper)
        js = js or {}
        verifier(st == 200 and js.get('enabled') is False and js.get('pct') is None and js.get('slots') == []
                 and js.get('hours') == 24 and js.get('step_s') == 900 and js.get('outages') is None,
                 f'éteinte : route à vide ({st}, {js})')

        print('== 2. réglage')
        st, _ = requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', {'enabled': True}, jeton=oper)
        verifier(st == 403, f'allumage par un opérateur refusé ({st})')
        st, _ = requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', {'enabled': True}, jeton=prop)
        verifier(st == 403, f'allumage par un propriétaire refusé ({st})')
        st, _ = requete(h.port, 'PUT', '/api/v1/collectes/inconnue', {'enabled': True}, jeton=admin)
        verifier(st == 404, f'collecte inconnue : 404 ({st})')
        for mauvais in ({}, {'enabled': 'oui'}, {'enabled': 1}, {'enabled': None}):
            st, _ = requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', mauvais, jeton=admin)
            verifier(st in (400, 422), f'corps {mauvais!r} refusé ({st})')
        verifier(q("SELECT count(*) FROM settings WHERE key LIKE 'collecte:%'") == '0', 'aucun réglage refusé gardé')
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', {'enabled': True}, jeton=admin)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'disponibilite'), {})
        verifier(st == 200 and d.get('enabled') is True and isinstance(d.get('since'), str)
                 and d['since'].endswith('Z'), f'allumée par l\'administrateur ({st}, {d})')
        since = d.get('since')
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', {'enabled': True}, jeton=admin)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'disponibilite'), {})
        verifier(st == 200 and d.get('since') == since, 'rallumer garde la date de départ')
        verifier(q("SELECT value->>'par' FROM settings WHERE key = 'collecte:disponibilite'") == id_admin,
                 'réglage : numéro du compte gardé')

        print('== 3. relevés du poller')
        v = attendre_lignes(q, "SELECT string_agg(mountpoint || ':' || (polls > 0)::text || ':' ||"
                               " (up_polls = polls)::text || ':' || (up_polls = 0)::text, ',' ORDER BY mountpoint)"
                               # Somme par base : un relevé à cheval sur deux quarts d'heure donne deux lignes par base.
                               " FROM (SELECT mountpoint, sum(polls) AS polls, sum(up_polls) AS up_polls"
                               " FROM base_activity_15min GROUP BY mountpoint) AS a",
                            lambda v: v.count(':') >= 12 and 'MIEN1:true:true' in v, 30)
        verifier(v == 'MIEN1:true:true:false,MIEN2:true:false:true,MIEN3:true:false:true',
                 f'MIEN1 présente, MIEN2 et MIEN3 muettes, archivée et en validation ignorées ({v})')
        verifier(q('SELECT count(DISTINCT polls) FROM (SELECT sum(polls) AS polls FROM base_activity_15min'
                   ' GROUP BY mountpoint) AS a') == '1',
                 'même nombre de relevés pour chaque base')

        print('== 4. route')
        # Relevés figés (réglage écrit à la main, sans effacement) : les chiffres ci-dessous sont
        # écrits à la main. Il y a 30 min : MIEN1 présente 10/10, MIEN2 0/10, MIEN3 5/10.
        q("UPDATE settings SET value = jsonb_set(value, '{actif}', 'false') WHERE key = 'collecte:disponibilite'")
        time.sleep(6)
        q('DELETE FROM base_activity_15min')
        cur = "to_timestamp(floor(extract(epoch FROM now() - interval '30 minutes') / 900) * 900)"
        q(f"INSERT INTO base_activity_15min VALUES ({cur}, 'MIEN1', 10, 10), ({cur}, 'MIEN2', 10, 0),"
          f" ({cur}, 'MIEN3', 10, 5),"
          # Il y a 2 jours : MIEN2 muette trois quarts d'heure de suite, puis présente, puis muette.
          " (to_timestamp(floor(extract(epoch FROM now() - interval '2 days') / 900) * 900), 'MIEN2', 4, 0),"
          " (to_timestamp(floor(extract(epoch FROM now() - interval '2 days') / 900) * 900 + 900), 'MIEN2', 4, 0),"
          " (to_timestamp(floor(extract(epoch FROM now() - interval '2 days') / 900) * 900 + 1800), 'MIEN2', 4, 0),"
          " (to_timestamp(floor(extract(epoch FROM now() - interval '2 days') / 900) * 900 + 2700), 'MIEN2', 4, 4),"
          " (to_timestamp(floor(extract(epoch FROM now() - interval '2 days') / 900) * 900 + 3600), 'MIEN2', 4, 0)")
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability', jeton=oper)
        js = js or {}
        verifier(st == 200 and js.get('enabled') is False and js.get('since') is None, f'figée ({st})')
        verifier(js.get('pct') == 50.0 and js.get('polls') == 30, f'24 h : 15 présences sur 30 relevés = 50 % ({js.get("pct")})')
        sl = js.get('slots') or []
        verifier(len(sl) == 1 and sl[0].get('active') == 2 and sl[0].get('total') == 3 and sl[0].get('pct') == 50.0
                 and sl[0].get('at', '').endswith(':00Z') and sl[0]['at'][14:16] in ('00', '15', '30', '45'),
                 f'un quart d\'heure : 2 bases présentes sur 3 ({sl})')
        pays = {k.get('country'): (k.get('bases'), k.get('pct')) for k in js.get('by_country') or []}
        verifier(pays == {'DEU': (1, 50.0), 'FRA': (2, 50.0)}, f'par pays ({pays})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability?country=DEU', jeton=oper)
        verifier(st == 200 and (js or {}).get('pct') == 50.0 and (js or {}).get('country') == 'DEU'
                 and [k['country'] for k in js.get('by_country', [])] == ['DEU'], f'filtre pays ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability?days=7', jeton=oper)
        js = js or {}
        verifier(st == 200 and js.get('days') == 7 and js.get('hours') is None and js.get('step_s') == 86400
                 and len(js.get('slots') or []) in (2, 3) and all(s['at'].endswith('T00:00:00Z') for s in js['slots']),
                 f'7 jours : un bâton par jour UTC ({js.get("slots")})')
        verifier(js.get('pct') == round(100 * 19 / 50, 2), f'7 jours : 19 présences sur 50 relevés ({js.get("pct")})')
        st, fen = requete(h.port, 'GET', '/api/v1/stats/availability?mountpoint=MIEN2&windows=true', jeton=oper)
        verifier(st == 200 and fen.get('mountpoint') == 'MIEN2' and fen.get('until') and
                 [(x['hours'], x['covered'], x['polls'], x['pct']) for x in fen['windows']] ==
                 [(24, 1, 10, 0), (168, 6, 30, 13.33), (720, 6, 30, 13.33)],
                 f'fenêtres glissantes, pondération et couverture ({fen})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability?days=7&mountpoint=MIEN2', jeton=oper)
        js = js or {}
        out = js.get('outages') or []
        verifier(st == 200 and len(out) == 3, f'MIEN2 : trois coupures (3 quarts d\'heure, 1, puis l\'actuel) ({out})')
        if len(out) == 3:
            import datetime as dt
            p = lambda s: dt.datetime.strptime(s, '%Y-%m-%dT%H:%M:%SZ')  # noqa: E731
            verifier((p(out[0]['to']) - p(out[0]['from'])).total_seconds() == 2700
                     and (p(out[1]['to']) - p(out[1]['from'])).total_seconds() == 900
                     and (p(out[1]['from']) - p(out[0]['from'])).total_seconds() == 3600,
                     f'coupures regroupées : 45 min, puis 15 min une heure après le début ({out[:2]})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability?hours=24&mountpoint=MIEN1', jeton=oper)
        verifier(st == 200 and (js or {}).get('outages') == [] and (js or {}).get('pct') == 100.0,
                 f'MIEN1 : 100 %, aucune coupure ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability?hours=24&mountpoint=INCONNUE', jeton=oper)
        verifier(st == 200 and (js or {}).get('pct') is None and (js or {}).get('slots') == [],
                 f'base sans relevé : part nulle ({st})')
        for mauvais in ('mountpoint=a%2Fb', 'country=FR%3BDROP', 'hours=x', 'days=1e3'):
            st, _ = requete(h.port, 'GET', '/api/v1/stats/availability?' + mauvais, jeton=oper)
            verifier(st == 400, f'paramètre {mauvais} refusé ({st})')
        st, _ = requete(h.port, 'GET', '/api/v1/stats/availability', jeton=prop)
        verifier(st == 403, f'propriétaire sans base précisée : 403 ({st})')
        st, _ = requete(h.port, 'GET', '/api/v1/stats/availability?mountpoint=MIEN1', jeton=prop)
        verifier(st == 403, f'propriétaire, base d\'un autre : 403 ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability?mountpoint=MIEN2', jeton=prop)
        verifier(st == 200 and (js or {}).get('pct') == 0.0, f'propriétaire, sa base : 200 ({st}, {js and js.get("pct")})')
        st, _ = requete(h.port, 'GET', '/api/v1/collectes', jeton=prop)
        verifier(st == 403, f'liste des collectes refusée au propriétaire ({st})')

        print('== 5. purge au plafond')
        env = dict(h.env_hubctl)
        for reglage, jours in ((None, 182), (60, 60)):
            if reglage:
                q("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": %d}')"
                  " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value" % reglage)
            t0 = time.monotonic()
            q(f"INSERT INTO base_activity_15min VALUES (clock_timestamp() - make_interval(secs => {jours * 86400 + 5}), 'VIEILLE', 1, 1),"
              f" (clock_timestamp() - make_interval(secs => {jours * 86400 - 5}), 'JEUNE', 1, 1)")
            r = subprocess.run([str(Path(args.hubctl).resolve()), 'purge'], env=env, capture_output=True, timeout=120,
                               stdin=subprocess.DEVNULL)
            verifier(time.monotonic() - t0 < 4.0 and r.returncode == 0, f'purge en moins de 4 s ({r.returncode})')
            verifier(q("SELECT string_agg(mountpoint, ',' ORDER BY mountpoint) FROM base_activity_15min"
                       " WHERE mountpoint IN ('VIEILLE', 'JEUNE')") == 'JEUNE',
                     f'plafond {jours} jours : + 5 s effacée, − 5 s gardée')
            q("DELETE FROM base_activity_15min WHERE mountpoint IN ('VIEILLE', 'JEUNE')")
        q("DELETE FROM settings WHERE key = 'conservation:jours'")

        print('== 6. extinction')
        q("UPDATE settings SET value = jsonb_set(value, '{actif}', 'true') WHERE key = 'collecte:disponibilite'")
        attendre_lignes(q, "SELECT count(DISTINCT mountpoint) FROM base_activity_15min WHERE slot > now() - interval '15 minutes'",
                        lambda v: v == '3', 20)
        avant = int(q('SELECT count(*) FROM base_activity_15min'))
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', {'enabled': False}, jeton=admin)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'disponibilite'), {})
        verifier(st == 200 and d.get('enabled') is False and (js or {}).get('erased') == avant and avant > 0,
                 f'éteinte : {avant} lignes effacées ({st}, {js and js.get("erased")})')
        verifier(q('SELECT count(*) FROM base_activity_15min') == '0', 'éteinte : table vide')
        time.sleep(11)
        verifier(q('SELECT count(*) FROM base_activity_15min') == '0', 'éteinte : plus aucun relevé ensuite')
        st, js = requete(h.port, 'GET', '/api/v1/stats/availability', jeton=oper)
        verifier(st == 200 and (js or {}).get('enabled') is False and (js or {}).get('pct') is None,
                 f'éteinte : route à vide ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', {'enabled': True}, jeton=admin)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'disponibilite'), {})
        verifier(st == 200 and d.get('enabled') is True and d.get('since') != since and 'erased' not in (js or {}),
                 'rallumée : nouvelle date de départ')
        v = attendre_lignes(q, 'SELECT count(DISTINCT mountpoint) FROM base_activity_15min', lambda v: v == '3', 20)
        verifier(v == '3', f'rallumée : les relevés reprennent ({v})')
        requete(h.port, 'PUT', '/api/v1/collectes/disponibilite', {'enabled': False}, jeton=admin)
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
    verifier(f'collecte disponibilite allumée dans le back-office par le compte n° {id_admin}' in journal,
             'journal : allumage noté avec le numéro du compte')
    verifier('collecte disponibilite éteinte dans le back-office par le compte n° ' in journal
             and 'lignes effacées' in journal, 'journal : extinction notée')
    for m in ('operateur.essai', 'proprio.essai', '198.51.100.4'):
        verifier(m not in journal, f'journal : « {m} » absent')
    verifier('disponibilité des bases' not in journal, 'journal : aucun échec de relevé')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-dispo-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_dispo : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
