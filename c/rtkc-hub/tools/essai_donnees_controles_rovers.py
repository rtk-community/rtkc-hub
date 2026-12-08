#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Interrupteurs des contrôles automatiques des rovers (propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et
un faux caster (tools/faux_caster.c) qui annonce trois rovers depuis la même adresse ; le seuil
ROVER_MAX_SESSIONS_PER_IP est mis à 2 pour que le relevé lève « sessions_multiples ».

  1. par défaut, les 8 contrôles sont allumés (GET /api/v1/moderation/controls) et le relevé lève
     le signalement « sessions_multiples » ;
  2. droits : sans compte 401, propriétaire 403 (lecture et réglage), lecteur 403 (réglage) ;
     code inconnu 404, corps refusé 400 ;
  3. un opérateur coupe « sessions_multiples » : signalement ouvert fermé, ligne au journal de
     modération, le relevé ne le lève plus pendant deux tours ;
  4. il le rallume : le relevé le lève de nouveau, ligne au journal.

Lancé par « make essai-donnees » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402
from essai_donnees_simultanes import faux_caster, attendre_lignes  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0007'
DB = 'essai_donnees_controles_rovers'
ECHECS = []
CODES = ['saut_position', 'gga_invalides', 'gga_absente', 'gga_trop_frequente', 'hors_couverture',
         'position_fixe', 'sessions_multiples', 'reconnexions']
OUVERT = "SELECT count(*) FROM rover_flags WHERE code = 'sessions_multiples' AND closed_at IS NULL AND ip = '192.0.2.9'"


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    rover = lambda i: {'id': i, 'type': 'client', 'mountpoint': 'CTRL1', 'ip': '192.0.2.9',  # noqa: E731
                       'user_agent': 'NTRIP essai/1.0', 'received_bytes': 0, 'sent_bytes': 100,
                       'start': '2026-11-20T01:00:00Z'}
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', racine / 'caster-faux', {
        '41': {'id': 41, 'type': 'source', 'mountpoint': 'CTRL1', 'ip': '192.0.2.1', 'received_bytes': 10,
               'start': '2026-11-20T01:00:00Z'},
        '61': rover(61), '62': rover(62), '63': rover(63)})
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32', 'ROVER_MAX_SESSIONS_PER_IP': '2',
                   'CASTER_ADM_PORT': str(port_fc), 'MH_POLLER': str(Path(args.poller).resolve())})
    try:
        verifier(h.attendre(), 'le hub démarre')
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES ('CTRL1', 'local', 'active', 'FRA')")
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.50')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        jetons = {}
        for nom, role in (('lecteur.ctrl', 'viewer'), ('proprio.ctrl', 'owner'), ('equipe.ctrl', 'operator')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
            jetons[role] = (login(h.port, nom, MDP, '198.51.100.51')[1] or {}).get('token', '')
        lect, prop, oper = jetons['viewer'], jetons['owner'], jetons['operator']

        print('== 1. par défaut : tout allumé, le relevé signale')
        st, js = requete(h.port, 'GET', '/api/v1/moderation/controls', jeton=lect)
        ctl = (js or {}).get('controls') or []
        verifier(st == 200 and [c.get('code') for c in ctl] == CODES
                 and all(c.get('enabled') is True and c.get('updated_at') is None for c in ctl),
                 f'8 contrôles, tous allumés, jamais réglés ({st}, {ctl})')
        v = attendre_lignes(q, OUVERT, lambda v: v == '1', 40)
        verifier(v == '1', f'le relevé lève « sessions_multiples » pour 192.0.2.9 ({v})')

        print('== 2. droits et paramètres')
        st, _ = requete(h.port, 'GET', '/api/v1/moderation/controls')
        verifier(st == 401, f'lecture sans compte : 401 ({st})')
        st, _ = requete(h.port, 'GET', '/api/v1/moderation/controls', jeton=prop)
        verifier(st == 403, f'lecture par un propriétaire de base : 403 ({st})')
        st, _ = requete(h.port, 'PUT', '/api/v1/moderation/controls/sessions_multiples', {'enabled': False})
        verifier(st == 401, f'réglage sans compte : 401 ({st})')
        for qui, jt in (('propriétaire', prop), ('lecteur', lect)):
            st, _ = requete(h.port, 'PUT', '/api/v1/moderation/controls/sessions_multiples', {'enabled': False}, jeton=jt)
            verifier(st == 403, f'réglage par un {qui} : 403 ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/moderation/controls/inconnu', {'enabled': False}, jeton=oper)
        verifier(st == 404 and (js or {}).get('code') == 'control_unknown', f'code inconnu : 404 ({st}, {js})')
        for corps in ({}, {'enabled': 'non'}, {'enabled': 0}, {'enabled': None}, 'oui'):
            st, _ = requete(h.port, 'PUT', '/api/v1/moderation/controls/sessions_multiples', corps, jeton=oper)
            verifier(st == 400, f'corps {corps} : 400 ({st})')
        verifier(q('SELECT count(*) FROM rover_controls') == '0', 'aucun réglage écrit par les refus')
        verifier(q(OUVERT) == '1', 'signalement toujours ouvert après les refus')

        print('== 3. un opérateur coupe « sessions_multiples »')
        st, js = requete(h.port, 'PUT', '/api/v1/moderation/controls/sessions_multiples', {'enabled': False}, jeton=oper)
        verifier(st == 200 and js == {'code': 'sessions_multiples', 'enabled': False, 'closed_flags': 1},
                 f'coupé, un signalement fermé ({st}, {js})')
        verifier(q(OUVERT) == '0', 'signalement fermé en base')
        j = q("SELECT u.username || '|' || l.target || '|' || (l.details->>'enabled') || '|' || (l.details->>'closed')"
              " FROM moderation_log l JOIN users u ON u.id = l.actor WHERE l.action = 'controle_off'")
        verifier(j == 'equipe.ctrl|sessions_multiples|false|1', f'journal de modération : controle_off ({j})')
        st, js = requete(h.port, 'GET', '/api/v1/moderation/controls', jeton=lect)
        ctl = {c['code']: c for c in (js or {}).get('controls') or []}
        sm = ctl.get('sessions_multiples') or {}
        verifier(st == 200 and sm.get('enabled') is False and str(sm.get('updated_at') or '').endswith('Z')
                 and all(c['enabled'] for k, c in ctl.items() if k != 'sessions_multiples'),
                 f'lecture : seul sessions_multiples est coupé ({sm})')
        time.sleep(22)  # deux tours du relevé des sessions (toutes les 10 s)
        verifier(q(OUVERT) == '0', 'le relevé ne le lève pas pendant deux tours')
        verifier(q("SELECT count(*) FROM rover_flags WHERE code = 'sessions_multiples'") == '1',
                 'aucun nouveau signalement écrit')

        print('== 4. il le rallume')
        st, js = requete(h.port, 'PUT', '/api/v1/moderation/controls/sessions_multiples', {'enabled': True}, jeton=oper)
        verifier(st == 200 and js == {'code': 'sessions_multiples', 'enabled': True, 'closed_flags': 0},
                 f'rallumé ({st}, {js})')
        v = attendre_lignes(q, OUVERT, lambda v: v == '1', 40)
        verifier(v == '1', f'le relevé le lève de nouveau ({v})')
        j = q("SELECT string_agg(action, ',' ORDER BY id) FROM moderation_log WHERE target = 'sessions_multiples'")
        verifier(j == 'controle_off,controle_on', f'journal : coupé puis rallumé ({j})')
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
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-controles-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_controles_rovers : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
