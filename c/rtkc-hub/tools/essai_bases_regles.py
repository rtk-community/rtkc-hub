#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Règles automatiques des bases (propres au hub C, migration 0164), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et
un faux caster (tools/faux_caster.c) sans aucune session.

  1. par défaut, les 6 règles sont ÉTEINTES (nouveautés désactivées par défaut ; GET
     /api/v1/moderation/base-rules), jamais réglées ; sans réglage, la base muette reste active ;
     droits : sans compte 401, propriétaire 403, lecteur lit mais ne règle pas (403) ; code inconnu
     404, corps refusé 400 ;
  2. « muette » : une base locale active muette depuis 40 min passe « dégradée » au tour suivant
     du poller (acteur « regles », alerte ouverte, constat), les bases vivantes ne bougent pas ;
     « déplacée » : une base que l'ajustement réseau dit déplacée de 50 cm est rétrogradée par la
     surveillance ;
  3. la base muette revient : rétablie « active », alerte fermée ; « déplacée » coupée : la base
     déplacée remise active n'est plus rétrogradée (le diagnostic reste « moved ») ;
  4. « muette » coupée : une base de nouveau muette reste active ; journal de modération ;
  5. « mer » : une base en validation au large de Sète ne se valide pas (409) ; constat ; une base
     à Paris se valide ; la situation « en mer » déclarée lève le refus ; règle coupée : pas de
     refus ;
  6. « base mobile » : situation « mobile » → écartée du VBS (GET /api/v1/vbs/bases) ; règle
     coupée : plus écartée ;
  7. « altitude » : hauteur mesurée à 1 404 m de la hauteur déclarée → constat (déclarée 1 560 m,
     mesurée 156 m) ; règle coupée : plus de constat ;
  8. « hors plaque » : 200 jours de positions immobiles en France (la plaque eurasienne bouge
     d'environ 2 cm/an) → mouvement « autrement » et constat ; règle coupée : plus de constat ;
  9. historique et décisions : les changements d'état, leur auteur (« regles », « watch »,
     « operator »).

Lancé par « make essai-bases-regles » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import math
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
DB = 'essai_bases_regles'
ECHECS = []
CODES = ['muette', 'deplacee', 'hors_plaque', 'altitude', 'mobile', 'mer']
REGLES = '/api/v1/moderation/base-rules'


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def ecef(lat, lon, h):
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo), (n * (1 - e2) + h) * math.sin(la))


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', racine / 'caster-faux', {})
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'VBS_ADMIN': '1', 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
                   'CASTER_ADM_PORT': str(port_fc), 'MH_POLLER': str(Path(args.poller).resolve())})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.50')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        jetons = {}
        for nom, role in (('lecteur.br', 'viewer'), ('proprio.br', 'owner'), ('equipe.br', 'operator')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
            jetons[role] = (login(h.port, nom, MDP, '198.51.100.51')[1] or {}).get('token', '')
        lect, prop, oper = jetons['viewer'], jetons['owner'], jetons['operator']

        print('== 1. par défaut : tout éteint ; droits et paramètres')
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        rg = (js or {}).get('rules') or []
        verifier(st == 200 and [c.get('code') for c in rg] == CODES
                 and all(c.get('enabled') is False and c.get('updated_at') is None for c in rg),
                 f'6 règles, toutes éteintes, jamais réglées ({st}, {rg})')
        verifier((js or {}).get('thresholds') == {'silent_min': 30.0, 'altitude_m': 50.0},
                 f'seuils annoncés ({(js or {}).get("thresholds")})')
        verifier((js or {}).get('findings') == [] and (js or {}).get('history') == [] and (js or {}).get('decisions') == {},
                 'aucun constat ni changement sur un hub vide')
        st, _ = requete(h.port, 'GET', REGLES)
        verifier(st == 401, f'lecture sans compte : 401 ({st})')
        st, _ = requete(h.port, 'GET', REGLES, jeton=prop)
        verifier(st == 403, f'lecture par un propriétaire de base : 403 ({st})')
        st, _ = requete(h.port, 'PUT', REGLES + '/muette', {'enabled': False})
        verifier(st == 401, f'réglage sans compte : 401 ({st})')
        for qui, jt in (('propriétaire', prop), ('lecteur', lect)):
            st, _ = requete(h.port, 'PUT', REGLES + '/muette', {'enabled': False}, jeton=jt)
            verifier(st == 403, f'réglage par un {qui} : 403 ({st})')
        st, js = requete(h.port, 'PUT', REGLES + '/inconnue', {'enabled': False}, jeton=oper)
        verifier(st == 404 and isinstance(js, dict) and 'error' in js, f'code inconnu : 404 au format du hub ({st}, {js})')
        for corps in ({}, {'enabled': 'non'}, {'enabled': 0}, {'enabled': None}, 'oui'):
            st, _ = requete(h.port, 'PUT', REGLES + '/muette', corps, jeton=oper)
            verifier(st in (400, 422), f'corps {corps} : refusé ({st})')
        verifier(q('SELECT count(*) FROM base_rules') == '0', 'aucun réglage écrit par les refus')

        print('== 2. muette et déplacée, règles allumées par l\'opérateur')
        q("INSERT INTO bases (mountpoint, origin, state, country, last_seen_at) VALUES"
          " ('MUET1', 'local', 'active', 'FRA', now() - interval '40 minutes'),"
          " ('VIVA1', 'local', 'active', 'FRA', now()), ('VIVA2', 'local', 'active', 'FRA', now()),"
          " ('VIVA3', 'local', 'active', 'FRA', now()), ('DISTA', 'remote', 'active', 'FRA', now() - interval '3 hours'),"
          " ('DEP1', 'local', 'active', 'FRA', now())")
        x, y, z = ecef(45.0, 3.0, 300.0)
        reseau = ("INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, prior_weight, n_links,"
                  f" n_obs, component_size, identifiable) VALUES ('DEP1', now(), 'moved', 0.4, 0.3, 0.0, {x}, {y}, {z},"
                  " 0.01, 3, 50, 4, true) ON CONFLICT (mountpoint) DO UPDATE SET updated_at = now()")
        q(reseau)
        etat = lambda mp: q(f"SELECT state FROM bases WHERE mountpoint = '{mp}'")  # noqa: E731
        # Éteintes par défaut : tant qu'aucune règle n'est allumée, la base muette et la base déplacée
        # ne bougent pas (le poller et la surveillance ont eu le temps de tourner : voir plus bas).
        time.sleep(65)
        verifier(etat('MUET1') == 'active' and etat('DEP1') == 'active',
                 f'règles éteintes : MUET1 et DEP1 restent actives ({etat("MUET1")}, {etat("DEP1")})')
        verifier(q("SELECT count(*) FROM base_rule_actions") == '0', 'règles éteintes : aucune action notée')
        for code in CODES:
            st, js = requete(h.port, 'PUT', REGLES + '/' + code, {'enabled': True}, jeton=oper)
            verifier(st == 200 and js == {'code': code, 'enabled': True}, f'« {code} » allumée ({st}, {js})')
        q(reseau)  # l'ajustement réseau de DEP1 est redit « à jour » avant que la surveillance ne regarde
        v = attendre_lignes(q, "SELECT state FROM bases WHERE mountpoint = 'MUET1'", lambda v: v == 'degraded', 150)
        verifier(v == 'degraded', f'MUET1 muette depuis 40 min : dégradée par le poller ({v})')
        verifier(q("SELECT code || '|' || prior_state FROM base_rule_actions WHERE mountpoint = 'MUET1'") == 'muette|active',
                 'action de la règle notée (base_rule_actions)')
        verifier(q("SELECT count(*) FROM alerts WHERE key = 'regle:muette:MUET1' AND resolved_at IS NULL") == '1',
                 'alerte « regle:muette:MUET1 » ouverte')
        verifier(q("SELECT data->>'by' || '|' || (data->>'reason') FROM station_events WHERE mountpoint = 'MUET1'"
                   " AND type = 'state_changed' ORDER BY seq DESC LIMIT 1") == 'regles|silent',
                 'évènement de changement d\'état : acteur « regles », raison « silent »')
        verifier(all(etat(m) == 'active' for m in ('VIVA1', 'VIVA2', 'VIVA3', 'DISTA')),
                 'bases vivantes et base distante non suivie : toujours actives')
        v = attendre_lignes(q, "SELECT state FROM bases WHERE mountpoint = 'DEP1'", lambda v: v == 'degraded', 90)
        verifier(v == 'degraded', f'DEP1 déplacée de 50 cm : rétrogradée par la surveillance ({v})')
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        cs = [(f.get('mountpoint'), f.get('code')) for f in (js or {}).get('findings') or []]
        verifier(st == 200 and ('MUET1', 'muette') in cs, f'constat « muette » pour MUET1 ({cs})')
        dec = (js or {}).get('decisions') or {}
        verifier((dec.get('MUET1') or {}).get('by') == 'regles' and (dec.get('MUET1') or {}).get('to') == 'degraded'
                 and (dec.get('DEP1') or {}).get('by') == 'watch',
                 f'décisions : MUET1 par la règle, DEP1 par la surveillance ({dec})')

        print('== 3. retour de la base muette ; « déplacée » coupée')
        st, js = requete(h.port, 'PUT', REGLES + '/deplacee', {'enabled': False}, jeton=oper)
        verifier(st == 200 and js == {'code': 'deplacee', 'enabled': False}, f'« déplacée » coupée ({st}, {js})')
        st, _ = requete(h.port, 'POST', '/api/v1/bases/DEP1/state', {'state': 'active'}, jeton=oper)
        verifier(st == 200 and etat('DEP1') == 'active', f'DEP1 remise active par l\'équipe ({st})')
        q("UPDATE bases SET last_seen_at = now() WHERE mountpoint IN ('MUET1', 'DEP1')")
        q(reseau)
        v = attendre_lignes(q, "SELECT state FROM bases WHERE mountpoint = 'MUET1'", lambda v: v == 'active', 90)
        verifier(v == 'active', f'MUET1 revenue : rétablie active ({v})')
        verifier(q("SELECT count(*) FROM base_rule_actions") == '0', 'action de la règle effacée')
        verifier(q("SELECT count(*) FROM alerts WHERE key = 'regle:muette:MUET1' AND resolved_at IS NULL") == '0',
                 'alerte « regle:muette:MUET1 » fermée')
        q(reseau)
        time.sleep(65)
        verifier(etat('DEP1') == 'active', f'DEP1 toujours active, règle coupée ({etat("DEP1")})')
        verifier(q("SELECT verdict FROM base_watch WHERE mountpoint = 'DEP1'") == 'moved',
                 'la surveillance diagnostique toujours « moved »')

        print('== 4. « muette » coupée')
        st, js = requete(h.port, 'PUT', REGLES + '/muette', {'enabled': False}, jeton=oper)
        verifier(st == 200 and js == {'code': 'muette', 'enabled': False}, f'« muette » coupée ({st}, {js})')
        j = q("SELECT string_agg(u.username || '|' || l.action || '|' || l.target || '|' || (l.details->>'enabled'), ','"
              " ORDER BY l.id) FROM moderation_log l JOIN users u ON u.id = l.actor WHERE l.action LIKE 'regle_base_%'")
        verifier(j == ','.join(f'equipe.br|regle_base_on|{c}|true' for c in CODES)
                 + ',equipe.br|regle_base_off|deplacee|false,equipe.br|regle_base_off|muette|false',
                 f'journal de modération ({j})')
        q("UPDATE bases SET last_seen_at = now() - interval '40 minutes' WHERE mountpoint = 'MUET1'")
        time.sleep(65)
        verifier(etat('MUET1') == 'active', f'MUET1 muette, règle coupée : reste active ({etat("MUET1")})')
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        rg = {c['code']: c for c in (js or {}).get('rules') or []}
        verifier(rg.get('muette', {}).get('enabled') is False and str(rg.get('muette', {}).get('updated_at') or '').endswith('Z')
                 and rg.get('mer', {}).get('enabled') is True, f'lecture : muette coupée, mer allumée ({rg})')
        st, js = requete(h.port, 'PUT', REGLES + '/muette', {'enabled': True}, jeton=oper)
        verifier(st == 200 and js == {'code': 'muette', 'enabled': True}, f'« muette » rallumée ({st}, {js})')

        print('== 5. « mer »')
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES"
          " ('MER1', 'local', 'validation', 'FRA', 43.2, 4.0), ('MER2', 'local', 'validation', 'FRA', 43.2, 4.0),"
          " ('TERR1', 'local', 'validation', 'FRA', 48.85, 2.35)")
        st, js = requete(h.port, 'POST', '/api/v1/bases/MER1/state', {'state': 'active'}, jeton=oper)
        verifier(st == 409 and 'en mer' in str((js or {}).get('message') or js), f'MER1 en mer : validation refusée ({st}, {js})')
        verifier(etat('MER1') == 'validation', 'MER1 reste en validation')
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        cs = [(f.get('mountpoint'), f.get('code')) for f in (js or {}).get('findings') or []]
        verifier(('MER1', 'mer') in cs and ('MER2', 'mer') in cs and ('TERR1', 'mer') not in cs,
                 f'constats « mer » : MER1 et MER2, pas TERR1 ({cs})')
        st, _ = requete(h.port, 'POST', '/api/v1/bases/TERR1/state', {'state': 'active'}, jeton=oper)
        verifier(st == 200 and etat('TERR1') == 'active', f'TERR1 à Paris : validée ({st})')
        st, _ = requete(h.port, 'PUT', '/api/v1/bases/MER1/situation', {'situation': 'offshore'}, jeton=oper)
        verifier(st == 200, f'situation « en mer » déclarée pour MER1 ({st})')
        st, _ = requete(h.port, 'POST', '/api/v1/bases/MER1/state', {'state': 'active'}, jeton=oper)
        verifier(st == 200 and etat('MER1') == 'active', f'MER1 déclarée : validée ({st})')
        st, _ = requete(h.port, 'PUT', REGLES + '/mer', {'enabled': False}, jeton=oper)
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        cs = [(f.get('mountpoint'), f.get('code')) for f in (js or {}).get('findings') or []]
        verifier(('MER2', 'mer') not in cs, f'règle coupée : plus de constat « mer » ({cs})')
        st, _ = requete(h.port, 'POST', '/api/v1/bases/MER2/state', {'state': 'active'}, jeton=oper)
        verifier(st == 200 and etat('MER2') == 'active', f'règle coupée : MER2 validée ({st})')

        print('== 6. « base mobile »')
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES ('MOB1', 'local', 'active', 'FRA', 43.4, 3.7)")
        st, _ = requete(h.port, 'PUT', '/api/v1/bases/MOB1/situation', {'situation': 'mobile'}, jeton=oper)
        verifier(st == 200, f'situation « mobile » déclarée pour MOB1 ({st})')
        motif = 'base mobile (navire) : jamais dans le VBS (règle automatique)'

        def vbs_mob1():
            st, js = requete(h.port, 'GET', '/api/v1/vbs/bases', jeton=admin)
            items = js if isinstance(js, list) else (js or {}).get('bases') or (js or {}).get('items') or []
            for b in items:
                if isinstance(b, dict) and b.get('mountpoint') == 'MOB1':
                    return st, b
            return st, None
        st, b = vbs_mob1()
        verifier(st == 200 and b is not None and motif in (b.get('excluded_because') or []) and b.get('included') is False,
                 f'MOB1 écartée du VBS ({st}, {b and b.get("excluded_because")})')
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        cs = [(f.get('mountpoint'), f.get('code')) for f in (js or {}).get('findings') or []]
        verifier(('MOB1', 'mobile') in cs, f'constat « mobile » pour MOB1 ({cs})')
        requete(h.port, 'PUT', REGLES + '/mobile', {'enabled': False}, jeton=oper)
        st, b = vbs_mob1()
        verifier(st == 200 and b is not None and motif not in (b.get('excluded_because') or []),
                 f'règle coupée : MOB1 plus écartée pour ce motif ({b and b.get("excluded_because")})')

        print('== 7. « altitude »')
        x, y, z = ecef(45.1, 6.0, 1560.0)
        q(f"INSERT INTO bases (mountpoint, origin, state, country, ref_x, ref_y, ref_z) VALUES"
          f" ('ALT1', 'local', 'validation', 'FRA', {x}, {y}, {z})")
        q("INSERT INTO base_watch (mountpoint, verdict, evidence) VALUES ('ALT1', 'moved',"
          " '{\"ppp_n\": 40, \"ppp_du_med\": -1404.0, \"pos_source\": \"ppp\"}')")
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        f = [x for x in (js or {}).get('findings') or [] if x.get('code') == 'altitude']
        verifier(len(f) == 1 and f[0].get('mountpoint') == 'ALT1' and f[0].get('declared_m') == 1560.0
                 and f[0].get('measured_m') == 156.0 and f[0].get('source') == 'ppp',
                 f'constat « altitude » : déclarée 1 560 m, mesurée 156 m ({f})')
        requete(h.port, 'PUT', REGLES + '/altitude', {'enabled': False}, jeton=oper)
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        verifier(not [x for x in (js or {}).get('findings') or [] if x.get('code') == 'altitude'],
                 'règle coupée : plus de constat « altitude »')

        print('== 8. « hors plaque »')
        x, y, z = ecef(45.5, 3.1, 400.0)
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES ('HP1', 'local', 'active', 'FRA')")
        q("INSERT INTO base_position_daily (mountpoint, day, rows, x, y, z) SELECT 'HP1', current_date - d, 100,"
          f" {x} + 0.0004 * ((d * 7) % 5 - 2), {y} + 0.0003 * ((d * 3) % 5 - 2), {z} FROM generate_series(1, 200) d")
        st, js = requete(h.port, 'GET', '/api/v1/bases-motion?mountpoint=HP1', jeton=lect)
        it = ((js or {}).get('items') or [{}])[0]
        verifier(st == 200 and it.get('status') == 'autrement', f'mouvement de HP1 : « autrement » ({st}, {it.get("status")}, {it.get("reason")})')
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        f = [x for x in (js or {}).get('findings') or [] if x.get('code') == 'hors_plaque']
        verifier(len(f) == 1 and f[0].get('mountpoint') == 'HP1' and (f[0].get('deviation_mm_yr') or 0) > 5,
                 f'constat « hors plaque » pour HP1 ({f})')
        requete(h.port, 'PUT', REGLES + '/hors_plaque', {'enabled': False}, jeton=oper)
        st, js = requete(h.port, 'GET', REGLES, jeton=lect)
        verifier(not [x for x in (js or {}).get('findings') or [] if x.get('code') == 'hors_plaque'],
                 'règle coupée : plus de constat « hors plaque »')

        print('== 9. historique')
        hist = (js or {}).get('history') or []
        par = {(e.get('mountpoint'), e.get('to')): e.get('by') for e in hist}
        verifier(par.get(('MUET1', 'degraded')) == 'regles' and par.get(('MUET1', 'active')) == 'regles'
                 and par.get(('DEP1', 'degraded')) == 'watch' and par.get(('TERR1', 'active')) == 'operator',
                 f'historique : auteurs des changements ({par})')
        verifier(all(str(e.get('at') or '').endswith('Z') for e in hist) and len(hist) <= 30,
                 'historique : dates UTC, 30 lignes au plus')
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
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-bases-regles-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_bases_regles : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
