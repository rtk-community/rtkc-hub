#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Traces des rovers (gga_points), propre au hub C (src/conservation.c, src/conservation_db.c,
src/routes_traces_rovers.c ; écriture dans src/poller.c, purge dans src/watch_db.c), de bout en bout.

Règle du projet (RGPD par défaut) : la position d'un rover sert en direct, puis la session n'en
garde qu'un arrondi à 0,1° ; toute conservation plus longue est un réglage de l'administrateur,
désactivé par défaut, journalisé, et le couper efface ce qui a été gardé.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et un
faux caster (tools/faux_caster.c) qui annonce des rovers avec leur position et leur phrase GGA.

  1. par défaut (ni réglage ni ROVER_TRACK_HOURS) : aucune trace ; le relevé voit le rover (session
     et résumé écrits, position en direct) mais n'écrit aucun point GGA ;
  2. droits et refus : sans compte 401, lecteur et opérateur 403 au réglage, durées hors bornes et
     corps faux 400, rien d'écrit ;
  3. l'administrateur allume (24 h proposées) : journal de modération et journal du hub (avec le
     rappel de la politique de confidentialité, sans compte) ; un nouveau rover laisse un point ;
  4. durée ramenée à 1 h : les points plus vieux partent tout de suite (cases de densité comprises) ;
  5. il coupe : tout est effacé tout de suite (points et cases), journalisé ; un nouveau rover ne
     laisse plus rien ; mh-hubctl purge garde le réglage même si ROVER_TRACK_HOURS dit 48 ;
  6. sans réglage, ROVER_TRACK_HOURS=48 au démarrage : lue (origine « environnement ») ; puis
     mh-hubctl purge avec ROVER_TRACK_HOURS=0 efface tout (0 accepté) et « x » aussi (illisible :
     aucune trace) ;
  7. page Vigie « Système › Données » en français et en anglais (scripts/test-hub-vigie-traces.cjs).

Lancé par « make essai-traces-rovers » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402
from essai_donnees_simultanes import faux_caster, attendre_lignes  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0011'
DB = 'essai_traces_rovers'
R = '/api/v1/rovers/tracks/settings'
RACINE_DEPOT = Path(__file__).resolve().parent.parent.parent.parent
ECHECS = []


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def rover(i, lat, lon, count=1):
    return {'id': i, 'type': 'client', 'mountpoint': 'TRC1', 'ip': f'192.0.2.{i}', 'user_agent': 'NTRIP essai/1.0',
            'received_bytes': 0, 'sent_bytes': 100, 'start': '2026-11-20T01:00:00Z',
            'position': {'lat': lat, 'lon': lon},
            'gga': {'count': count, 'bad_count': 0, 'quality': 4, 'nsats': 12, 'hdop': 0.8, 'alt': 210.5, 'diff_age': 1.2}}


SOURCE = {'id': 41, 'type': 'source', 'mountpoint': 'TRC1', 'ip': '192.0.2.1', 'received_bytes': 10,
          'start': '2026-11-20T01:00:00Z'}


def annoncer(dossier, rovers):
    """Réécrit la liste des sessions du faux caster (lue à chaque tour du relevé, toutes les 10 s)."""
    s = {'41': SOURCE}
    for r in rovers:
        s[str(r['id'])] = r
    tmp = dossier / 'net.tmp'
    tmp.write_text(json.dumps(s))
    tmp.replace(dossier / 'net')


def vu(q, caster_id):
    """Vrai quand le relevé a vu le rover et écrit son résumé (le point GGA, s'il est écrit, l'est avant)."""
    return attendre_lignes(q, f"SELECT count(*) FROM rover_sessions r JOIN sessions s ON s.id = r.session_id"
                              f" WHERE s.caster_id = {caster_id} AND r.gga_count >= 1", lambda v: v == '1', 60) == '1'


def points(q, caster_id=None):
    if caster_id is None:
        return int(q('SELECT count(*) FROM gga_points'))
    return int(q(f'SELECT count(*) FROM gga_points g JOIN sessions s ON s.id = g.session_id WHERE s.caster_id = {caster_id}'))


def cases_coherentes(q):
    """Les cases de densité (gga_cases, migration 0181) comptent exactement les points gardés."""
    return q('SELECT COALESCE(sum(points), 0) FROM gga_cases') == q('SELECT count(*) FROM gga_points')


def hubctl_purge(hubctl, h, env_plus):
    e = dict(h.env_hubctl)
    e['RETENTION_DAYS'] = '30'
    e.pop('ROVER_TRACK_HOURS', None)
    e.update(env_plus)
    r = subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
    return r.returncode, (r.stdout + r.stderr).decode(errors='replace')


def jetons(h):
    st, js = login(h.port, 'admin', ADMIN, '198.51.100.60')
    admin = js['token'] if st == 200 and js else ''
    verifier(bool(admin), 'connexion de l\'administrateur')
    return admin


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    dossier = racine / 'caster-faux'
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', dossier, {'41': SOURCE})
    env = {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32', 'RETENTION_DAYS': '30',
           'CASTER_ADM_PORT': str(port_fc), 'MH_POLLER': str(Path(args.poller).resolve())}
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', env)
    textes = []
    h2 = None
    try:
        verifier(h.attendre(), 'le hub démarre (avec mh-poller et le faux caster)')
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES ('TRC1', 'local', 'active', 'FRA')")
        admin = jetons(h)
        roles = {}
        for nom, role in (('lecteur.traces', 'viewer'), ('equipe.traces', 'operator')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role}, jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
            roles[role] = (login(h.port, nom, MDP, '198.51.100.61')[1] or {}).get('token', '')
        lect, oper = roles['viewer'], roles['operator']

        print('== 1. par défaut : aucune trace gardée')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js and js['enabled'] is False and js['hours'] == 0 and js['origin'] == 'defaut'
                 and js['default_hours'] == 0 and js['proposed_hours'] == 24 and js['max_hours'] == 8784
                 and js['environment_hours'] is None and js['points_kept'] == 0 and js['setting_unreadable'] is False
                 and 'politique de confidentialité' in js['privacy_reminder'],
                 'réglage : coupé par défaut (0 h), lu par un lecteur', json.dumps(js))
        annoncer(dossier, [rover(71, 45.123456, 4.654321)])
        verifier(vu(q, 71), 'le relevé voit le rover 71 (session et résumé écrits)')
        time.sleep(1)
        verifier(points(q) == 0, 'aucun point GGA écrit par défaut', str(points(q)))
        pos = q('SELECT lat || \',\' || lon FROM sessions WHERE caster_id = 71')
        verifier(pos == '45.123456,4.654321', 'position du rover gardée en direct dans sa session (en cours)', pos)
        verifier(q("SELECT count(*) FROM settings WHERE key = 'rovers:traces'") == '0', 'rien d\'écrit dans les réglages')

        print('== 2. droits et refus')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, f'lecture sans compte : 401 ({st})')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True})
        verifier(st == 401, f'réglage sans compte : 401 ({st})')
        for qui, jt in (('lecteur', lect), ('opérateur', oper)):
            st, _ = requete(h.port, 'PUT', R, {'enabled': True, 'hours': 24}, jeton=jt)
            verifier(st == 403, f'réglage par un {qui} : 403 ({st})')
        for corps in ({'enabled': True, 'hours': 0}, {'enabled': True, 'hours': 8785}, {'enabled': True, 'hours': -1},
                      {'enabled': True, 'hours': 'x'}, {'enabled': 'oui'}, {}, {'enabled': True, 'autre': 1},
                      {'enabled': True, 'hours': 2.5}):
            st, _ = requete(h.port, 'PUT', R, corps, jeton=admin)
            verifier(st == 400, f'corps {json.dumps(corps)} : 400 ({st})')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'rovers:traces'") == '0', 'aucun réglage écrit par les refus')
        verifier(q("SELECT count(*) FROM moderation_log WHERE target = 'rovers:traces'") == '0', 'rien au journal par les refus')

        print('== 3. allumé par l\'administrateur (24 h proposées)')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['hours'] == 24 and js['origin'] == 'reglage'
                 and js['erased'] == 0, 'allumé : 24 h, origine « reglage »', json.dumps(js))
        j = q("SELECT u.username || '|' || l.action || '|' || (l.details->>'hours') || '|' || (l.details->>'previous_hours')"
              " || '|' || (l.details->>'previous_origin') FROM moderation_log l JOIN users u ON u.id = l.actor"
              " WHERE l.target = 'rovers:traces'")
        verifier(j == 'admin|rover_tracks_on|24|0|defaut', 'journal de modération : rover_tracks_on, avec le compte', j)
        annoncer(dossier, [rover(71, 45.123456, 4.654321), rover(72, 45.2, 4.7)])
        v = attendre_lignes(q, 'SELECT count(*) FROM gga_points g JOIN sessions s ON s.id = g.session_id WHERE s.caster_id = 72',
                            lambda x: x != '0', 60)
        verifier(v == '1', 'allumé : le nouveau rover 72 laisse un point GGA', v)
        verifier(q('SELECT lat || \',\' || lon || \',\' || mountpoint FROM gga_points LIMIT 1') == '45.2,4.7,TRC1',
                 'point GGA : position fine et point de montage')
        sid72 = q('SELECT id FROM sessions WHERE caster_id = 72')
        q(f"INSERT INTO gga_points (session_id, at, lat, lon, mountpoint) VALUES ({sid72}, now() - interval '30 hours', 45.2, 4.7, 'TRC1'),"
          f" ({sid72}, now() - interval '2 hours', 45.2, 4.7, 'TRC1'), ({sid72}, now() - interval '10 minutes', 45.3, 4.8, 'TRC1')")
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js['points_kept'] == points(q) and points(q) >= 4, 'lecture : points gardés comptés', json.dumps(js))
        verifier(cases_coherentes(q), 'cases de densité cohérentes avec les points')

        print('== 4. durée ramenée à 1 h : ce qui dépasse part tout de suite')
        avant = points(q)
        st, js = requete(h.port, 'PUT', R, {'enabled': True, 'hours': 1}, jeton=admin)
        verifier(st == 200 and js and js['hours'] == 1 and js['erased'] == 2 and js['points_kept'] == avant - 2,
                 'raccourci à 1 h : les 2 points de plus d\'une heure effacés', json.dumps(js))
        verifier(q("SELECT count(*) FROM gga_points WHERE at < now() - interval '1 hour'") == '0', 'plus aucun point de plus d\'une heure')
        verifier(cases_coherentes(q), 'cases de densité cohérentes après l\'effacement')
        j = q("SELECT (details->>'hours') || '|' || (details->>'previous_hours') || '|' || (details->>'erased_points')"
              " FROM moderation_log WHERE target = 'rovers:traces' ORDER BY id DESC LIMIT 1")
        verifier(j == '1|24|2', 'journal : durée, durée d\'avant, points effacés', j)

        print('== 5. coupé : tout est effacé, plus rien n\'est écrit')
        reste = points(q)
        verifier(reste >= 2, f'des points restent avant la coupure ({reste})')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False and js['hours'] == 0 and js['origin'] == 'reglage'
                 and js['erased'] == reste and js['points_kept'] == 0, 'coupé : tous les points effacés', json.dumps(js))
        verifier(points(q) == 0 and q('SELECT count(*) FROM gga_cases') == '0', 'plus rien en base : ni point ni case de densité')
        verifier(q("SELECT value::text FROM settings WHERE key = 'rovers:traces'") == '{"heures": 0}', 'réglage enregistré : {"heures": 0}')
        j = q("SELECT action || '|' || (details->>'erased_points') FROM moderation_log WHERE target = 'rovers:traces' ORDER BY id DESC LIMIT 1")
        verifier(j == f'rover_tracks_off|{reste}', 'journal : rover_tracks_off et nombre de points effacés', j)
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js['erased'] == 0, 'couper de nouveau : rien à effacer')
        verifier(q("SELECT count(*) FROM moderation_log WHERE target = 'rovers:traces'") == '3', 'sans changement : rien de plus au journal')
        annoncer(dossier, [rover(71, 45.123456, 4.654321, 2), rover(72, 45.2, 4.7, 2), rover(73, 45.4, 4.9)])
        verifier(vu(q, 73), 'le relevé voit le rover 73')
        time.sleep(11)  # un tour de plus : les rovers 71 et 72 ont une nouvelle GGA
        verifier(points(q) == 0, 'coupé : aucun nouveau point écrit', str(points(q)))
        q(f"INSERT INTO gga_points (session_id, at, lat, lon) VALUES ({sid72}, now(), 1, 2)")
        rc, sortie = hubctl_purge(args.hubctl, h, {'ROVER_TRACK_HOURS': '48'})
        verifier(rc == 0 and points(q) == 0, 'mh-hubctl purge : le réglage (0) l\'emporte sur ROVER_TRACK_HOURS=48', sortie[-300:])
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(js and js['environment_hours'] is None, 'la variable du hubctl ne change pas la lecture du hub')

        print('== 6. ROVER_TRACK_HOURS de la machine, sans réglage')
        textes.append(h.texte())
        verifier(h.arreter() == 0, 'arrêt propre du premier hub')
        q("DELETE FROM settings WHERE key = 'rovers:traces'")
        h2 = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub2', {**env, 'ROVER_TRACK_HOURS': '48'})
        verifier(h2.attendre(), 'le hub redémarre avec ROVER_TRACK_HOURS=48')
        admin2 = jetons(h2)
        st, js = requete(h2.port, 'GET', R, jeton=admin2)
        verifier(st == 200 and js and js['enabled'] is True and js['hours'] == 48 and js['origin'] == 'environnement'
                 and js['environment_hours'] == 48, 'variable lue : 48 h, origine « environnement »', json.dumps(js))
        annoncer(dossier, [rover(74, 45.5, 5.0)])
        v = attendre_lignes(q, 'SELECT count(*) FROM gga_points g JOIN sessions s ON s.id = g.session_id WHERE s.caster_id = 74',
                            lambda x: x != '0', 60)
        verifier(v == '1', 'variable à 48 h : le rover 74 laisse un point', v)
        rc, sortie = hubctl_purge(args.hubctl, h2, {'ROVER_TRACK_HOURS': '0'})
        verifier(rc == 0 and points(q) == 0, 'ROVER_TRACK_HOURS=0 accepté : la purge efface tout', sortie[-300:])
        q(f"INSERT INTO gga_points (session_id, at, lat, lon) VALUES ({sid72}, now(), 1, 2)")
        rc, sortie = hubctl_purge(args.hubctl, h2, {'ROVER_TRACK_HOURS': 'x'})
        # (mh-hubctl n'écrit aucun journal, comme le Rust ; l'avertissement est celui du hub.)
        verifier(rc == 0 and points(q) == 0, 'ROVER_TRACK_HOURS illisible (« x ») : aucune trace gardée', sortie[-300:])
        q(f"INSERT INTO gga_points (session_id, at, lat, lon) VALUES ({sid72}, now() - interval '3 hours', 1, 2), ({sid72}, now(), 1, 2)")
        rc, sortie = hubctl_purge(args.hubctl, h2, {'ROVER_TRACK_HOURS': '2'})
        verifier(rc == 0 and points(q) == 1, 'ROVER_TRACK_HOURS=2 : seul le point de plus de 2 h part', sortie[-300:])
        q('DELETE FROM gga_points')
        st, js = requete(h2.port, 'PUT', R, {'enabled': False}, jeton=admin2)
        verifier(st == 200 and js['origin'] == 'reglage' and js['hours'] == 0, 'le réglage enregistré l\'emporte sur la variable')
        j = q("SELECT (details->>'previous_hours') || '|' || (details->>'previous_origin') FROM moderation_log"
              " WHERE target = 'rovers:traces' ORDER BY id DESC LIMIT 1")
        verifier(j == '48|environnement', 'journal : durée et origine d\'avant (variable de la machine)', j)

        print('== 7. page Vigie « Système › Données », français et anglais')
        q(f"INSERT INTO gga_points (session_id, at, lat, lon, mountpoint) VALUES ({sid72}, now() - interval '5 minutes', 45.2, 4.7, 'TRC1'),"
          f" ({sid72}, now() - interval '4 minutes', 45.2, 4.7, 'TRC1'), ({sid72}, now() - interval '3 minutes', 45.2, 4.7, 'TRC1')")
        if not shutil.which('node'):
            verifier(False, 'node absent : page Vigie non essayée')
        else:
            r = subprocess.run(['node', str(RACINE_DEPOT / 'scripts' / 'test-hub-vigie-traces.cjs'), '--hub',
                                f'http://127.0.0.1:{h2.port}', '--mdp', ADMIN], cwd=RACINE_DEPOT, timeout=600,
                               env={**os.environ, 'TZ': 'UTC'})
            verifier(r.returncode == 0, f'page Vigie dans Chromium, FR et EN (code {r.returncode})')
        verifier(points(q) == 0 and q('SELECT count(*) FROM gga_cases') == '0', 'après la page : plus rien en base')
        j = q("SELECT string_agg(action, ',' ORDER BY id) FROM moderation_log WHERE target = 'rovers:traces' AND at > now() - interval '10 minutes'")
        verifier(j.endswith('rover_tracks_on,rover_tracks_on,rover_tracks_off,rover_tracks_on,rover_tracks_on,rover_tracks_off'),
                 'journal : chaque réglage de la page noté', j)
    finally:
        if h2 is not None:
            textes.append(h2.texte())
            verifier(h2.arreter() == 0, 'arrêt propre du second hub')
        else:
            textes.append(h.texte())
            h.arreter()
        fc.send_signal(signal.SIGTERM)
        try:
            fc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            fc.kill()
        log_fc.close()
    texte = '\n'.join(textes)
    socle.sans_rapport_assainisseur(texte, 'journal des hubs')
    ECHECS.extend(socle.ECHECS)
    verifier('traces des rovers : gardées 24 h (réglage du back-office, avant : 0 h)' in texte
             and 'politique de confidentialité' in texte, 'journal du hub : allumage noté, avec le rappel')
    verifier('traces des rovers : aucune trace gardée (réglage du back-office, avant : 1 h)' in texte,
             'journal du hub : coupure notée, avec les points effacés')
    verifier('lecteur.traces' not in texte and 'equipe.traces' not in texte and ADMIN not in texte and MDP not in texte,
             'journal du hub : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (assainisseurs)')
    args = ap.parse_args()
    args.hubctl = Path(args.hubctl).resolve()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-traces-rovers-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_traces_rovers : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
