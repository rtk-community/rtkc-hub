#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Surveillance des bases, « ne peut pas juger » (propre au hub C, éteint par défaut), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et
un faux caster (tools/faux_caster.c) sans aucune session. Quatre bases locales actives :

  SANSP  flux vu à l'instant, aucune position calculée ;
  PEU2   2 solutions PPP fixées, à 5 m de la référence ;
  STAB5  5 solutions PPP fixées, à moins d'un centimètre ;
  DEPL5  5 solutions PPP fixées, à 50 cm.

  1. par défaut le réglage est ÉTEINT (GET /api/v1/watch/uncertainty), jamais réglé ; droits : sans
     compte 401, propriétaire 403, lecteur lit, seul l'administrateur règle ; corps refusé ;
  2. éteint : la surveillance rend le diagnostic d'aujourd'hui (SANSP et PEU2 « ok », confiance
     0,9 ; STAB5 « ok » ; DEPL5 « moved ») ;
  3. allumé dans la page « Bases › Modération » (Chromium, scripts/test-hub-vigie-surveillance-incertaine.cjs :
     interrupteur éteint, confirmation, allumé, changement de couleur, lecture seule pour un lecteur) :
     SANSP et PEU2 deviennent « uncertain », confiance 0, avec la raison ; STAB5 et DEPL5
     ne changent pas, à l'octet près ; aucune alerte ni changement d'état pour « uncertain » ;
     compteurs de GET /api/v1/watch ; codes de message de GET /api/v1/watch/bases?codes=1 ; la page
     montre ces bases dans leur bloc, hors des anomalies, en français et en anglais ;
  4. éteint de nouveau : verdict, confiance et résumé des quatre bases redeviennent exactement
     ceux de l'étape 2 ;
  5. réglage illisible en base : éteint, et signalé (setting_unreadable) ;
  6. journal de modération : un allumage, une extinction, avec le compte ;
  7. alerte « antenne déplacée » : réglage allumé, DEPL5 n'a plus que 2 solutions, le verdict devient
     « uncertain » et l'alerte ouverte RESTE ouverte, telle quelle ; réglage éteint, mêmes indices :
     « ok » et l'alerte se ferme (comportement d'aujourd'hui) ;
  8. le réglage illisible de l'étape 5 a été écrit une fois au journal du poller, pas à chaque passage.

La page est aussi ouverte par un opérateur (mention « réservé à l'administrateur ») et en anglais
(raisons traduites) ; l'accueil ne donne pas « ne peut pas juger » pour cause d'une base muette.

Lancé par « make essai-watch-incertain » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import os
import shutil
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402
from essai_donnees_simultanes import faux_caster, attendre_lignes  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0007'
DB = 'essai_watch_incertain'
ECHECS = []
RACINE = Path(__file__).resolve().parent.parent.parent.parent
REGLAGE = '/api/v1/watch/uncertainty'
BASES = ('SANSP', 'PEU2', 'STAB5', 'DEPL5')
ETAT_SQL = ("SELECT coalesce(string_agg(mountpoint || '|' || verdict || '|' || confidence || '|' || summary, E'\\n'"
            " ORDER BY mountpoint), '') FROM base_watch")
SANS_POSITION = ("ne peut pas juger : flux régulier, mais aucune position assez précise n'a été calculée "
                 "(PPP, RTK ou réseau)")
PEU = ("ne peut pas juger : 2 solution(s) PPP seulement, il en faut 3 au moins (écart 5.000 m (horizontal) / "
       "-1.250 m (vertical))")


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def node(*args):
    script = 'test-hub-vigie-surveillance-incertaine.cjs'
    if not shutil.which('node'):
        verifier(False, f'{script} : node absent')
        return 1
    r = subprocess.run(['node', str(RACINE / 'scripts' / script), *args], cwd=RACINE, timeout=900,
                       env={**os.environ, 'TZ': 'UTC'})
    return r.returncode


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', racine / 'caster-faux', {})
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
                   'CASTER_ADM_PORT': str(port_fc), 'MH_POLLER': str(Path(args.poller).resolve())})
    code = 1
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.60')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        jetons = {}
        for nom, role in (('lecteur.wi', 'viewer'), ('proprio.wi', 'owner'), ('equipe.wi', 'operator')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
            jetons[role] = (login(h.port, nom, MDP, '198.51.100.61')[1] or {}).get('token', '')
        lect, prop, oper = jetons['viewer'], jetons['owner'], jetons['operator']

        print('== 1. par défaut : éteint ; droits et paramètres')
        defaut = {'enabled': False, 'origin': 'defaut', 'default_enabled': False, 'setting_unreadable': False,
                  'min_solutions': 3, 'min_share': 0.8}
        st, js = requete(h.port, 'GET', REGLAGE, jeton=lect)
        verifier(st == 200 and js == defaut, f'éteint par défaut, jamais réglé, seuils annoncés ({st}, {js})')
        st, _ = requete(h.port, 'GET', REGLAGE)
        verifier(st == 401, f'lecture sans compte : 401 ({st})')
        st, _ = requete(h.port, 'GET', REGLAGE, jeton=prop)
        verifier(st == 403, f'lecture par un propriétaire de base : 403 ({st})')
        st, _ = requete(h.port, 'PUT', REGLAGE, {'enabled': True})
        verifier(st == 401, f'réglage sans compte : 401 ({st})')
        for qui, jt in (('propriétaire', prop), ('lecteur', lect), ('opérateur', oper)):
            st, _ = requete(h.port, 'PUT', REGLAGE, {'enabled': True}, jeton=jt)
            verifier(st == 403, f'réglage par un {qui} : 403 ({st})')
        for corps in ({}, {'enabled': 'oui'}, {'enabled': 1}, {'enabled': None}, {'enabled': True, 'autre': 1}, 'oui'):
            st, _ = requete(h.port, 'PUT', REGLAGE, corps, jeton=admin)
            verifier(st in (400, 422), f'corps {corps} : refusé ({st})')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'surveillance:incertitude'") == '0'
                 and q("SELECT count(*) FROM moderation_log WHERE action LIKE 'watch_uncertainty%'") == '0',
                 'aucun réglage ni ligne de journal écrits par les refus')

        print('== 2. éteint : le diagnostic d\'aujourd\'hui')
        q("INSERT INTO bases (mountpoint, origin, state, country, last_seen_at) VALUES"
          + ", ".join(f"('{mp}', 'local', 'active', 'FRA', now())" for mp in BASES))
        sol = lambda mp, n, de, dn, du: q(  # noqa: E731
            "INSERT INTO base_ppp (mountpoint, at, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed)"
            f" SELECT '{mp}', now() - make_interval(secs => g), {de}, {dn}, {du}, 0.005, 0.005, 0.01, 20, true"
            f" FROM generate_series(1, {n}) g")
        sol('PEU2', 2, 3.0, 4.0, -1.25)
        sol('STAB5', 5, 0.003, 0.004, 0.009)
        sol('DEPL5', 5, 0.3, 0.4, 0.02)

        def frais():
            # La surveillance ne compte que les solutions des 10 dernières minutes et dit « muette » une
            # base non vue depuis 10 min : tout est redit « à l'instant » avant chaque attente.
            q("UPDATE base_ppp SET at = now() - make_interval(secs => id % 7)")
            q("UPDATE bases SET last_seen_at = now()")

        def attendre_etat(cond, delai=200):
            frais()
            return attendre_lignes(q, ETAT_SQL, cond, delai)

        def lignes(v):
            return {x.split('|')[0]: x.split('|', 3)[1:] for x in v.split('\n') if x}

        v0 = attendre_etat(lambda v: len(lignes(v)) == 4)
        e0 = lignes(v0)
        verifier(len(e0) == 4, f'la surveillance a diagnostiqué les 4 bases ({v0!r})')
        verifier(e0.get('SANSP') == ['ok', '0.9', 'flux régulier, pas de signe de déplacement'],
                 f'SANSP : « ok », confiance 0,9, sans aucune position ({e0.get("SANSP")})')
        verifier(e0.get('PEU2') == ['ok', '0.9', 'stable : écart PPP 5.000 m (horizontal) / -1.250 m (vertical)'],
                 f'PEU2 : « ok », « stable » à 5 m avec 2 solutions ({e0.get("PEU2")})')
        verifier(e0.get('STAB5') == ['ok', '0.9', 'stable : écart PPP 0.005 m (horizontal) / +0.009 m (vertical)'],
                 f'STAB5 : « ok », stable ({e0.get("STAB5")})')
        verifier((e0.get('DEPL5') or [''])[0] == 'moved', f'DEPL5 : « moved » ({e0.get("DEPL5")})')
        verifier(q("SELECT count(*) FROM base_watch WHERE verdict = 'uncertain'") == '0', 'éteint : aucun « uncertain »')

        print('== 3. allumé par l\'administrateur, dans la page (Chromium)')
        page = ('--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN, '--lecteur', 'lecteur.wi', '--mdp-lecteur', MDP,
                '--operateur', 'equipe.wi')
        c = node(*page, '--phase', 'allumer')
        verifier(c == 0, f'page « Bases › Modération » : interrupteur éteint, confirmation, allumé, couleur (code {c})')
        st, js = requete(h.port, 'GET', REGLAGE, jeton=lect)
        verifier(st == 200 and js == dict(defaut, enabled=True, origin='reglage'), f'allumé ({st}, {js})')
        v1 = attendre_etat(lambda v: lignes(v).get('SANSP', [''])[0] == 'uncertain'
                           and lignes(v).get('PEU2', [''])[0] == 'uncertain')
        e1 = lignes(v1)
        verifier(e1.get('SANSP') == ['uncertain', '0', SANS_POSITION], f'SANSP : ne peut pas juger ({e1.get("SANSP")})')
        verifier(e1.get('PEU2') == ['uncertain', '0', PEU], f'PEU2 : ne peut pas juger ({e1.get("PEU2")})')
        verifier(e1.get('STAB5') == e0.get('STAB5'), f'STAB5 : inchangée, à l\'octet près ({e1.get("STAB5")})')
        verifier(e1.get('DEPL5') == e0.get('DEPL5'), f'DEPL5 : inchangée, à l\'octet près ({e1.get("DEPL5")})')
        verifier(q("SELECT count(*) FROM alerts WHERE mountpoint IN ('SANSP', 'PEU2') AND key LIKE 'watch:%'") == '0',
                 'aucune alerte de la surveillance pour « ne peut pas juger »')
        verifier(q("SELECT string_agg(state, ',' ORDER BY mountpoint) FROM bases WHERE mountpoint IN ('SANSP', 'PEU2',"
                   " 'STAB5')") == 'active,active,active', 'aucun changement d\'état')
        st, js = requete(h.port, 'GET', '/api/v1/watch', jeton=lect)
        cnt = (js or {}).get('counts') or {}
        verifier(st == 200 and cnt.get('uncertain') == 2 and cnt.get('ok') == 1 and cnt.get('moved') == 1,
                 f'compteurs de la surveillance : 2 « uncertain », 1 « ok », 1 « moved » ({cnt})')
        st, js = requete(h.port, 'GET', '/api/v1/watch/bases?codes=1', jeton=lect)
        par = {w.get('mountpoint'): w for w in (js if isinstance(js, list) else [])}
        verifier(par.get('SANSP', {}).get('summary_code') == 'surv.incertain_sans_position'
                 and par.get('SANSP', {}).get('summary_params') == [],
                 f'SANSP : code de message ({par.get("SANSP", {}).get("summary_code")})')
        verifier(par.get('PEU2', {}).get('summary_code') == 'surv.incertain_peu'
                 and par.get('PEU2', {}).get('summary_params') == ['2', {'msg_code': 'surv.source_ppp', 'params': []}, '3',
                                                                 '5.000', '-1.250'],
                 f'PEU2 : code de message et paramètres ({par.get("PEU2", {}).get("summary_params")})')
        st, js = requete(h.port, 'GET', '/api/v1/watch/bases?verdict=uncertain', jeton=lect)
        verifier(st == 200 and sorted(w.get('mountpoint') for w in js) == ['PEU2', 'SANSP'],
                 'filtre verdict=uncertain : les deux bases')

        frais()
        c = node(*page, '--phase', 'allume')
        verifier(c == 0, f'page : bloc « Bases que le hub ne peut pas juger », hors des anomalies, français et anglais (code {c})')

        print('== 4. éteint de nouveau : exactement le diagnostic de l\'étape 2')
        st, js = requete(h.port, 'PUT', REGLAGE, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js == dict(defaut, origin='reglage'), f'éteint ({st}, {js})')
        v2 = attendre_etat(lambda v: v == v0)
        verifier(v2 == v0, f'verdict, confiance et résumé des 4 bases identiques à l\'étape 2 ({v2!r})')

        print('== 5. réglage illisible : éteint, signalé')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'surveillance:incertitude'")
        st, js = requete(h.port, 'GET', REGLAGE, jeton=lect)
        verifier(st == 200 and js == dict(defaut, setting_unreadable=True),
                 f'illisible : éteint et signalé ({st}, {js})')
        q("UPDATE base_watch SET updated_at = now() - interval '1 hour'")
        frais()
        attendre_lignes(q, "SELECT count(*) FROM base_watch WHERE updated_at > now() - interval '10 minutes'",
                        lambda v: v == '4', 200)
        verifier(q(ETAT_SQL) == v0, 'illisible : la surveillance repasse et garde le diagnostic de l\'étape 2')

        print('== 6. journal de modération')
        verifier(q("SELECT string_agg(action || '|' || (SELECT username FROM users WHERE id = actor) || '|' || target,"
                   " ',' ORDER BY id) FROM moderation_log WHERE action LIKE 'watch_uncertainty%'")
                 == 'watch_uncertainty_on|admin|surveillance:incertitude,watch_uncertainty_off|admin|surveillance:incertitude',
                 'un allumage et une extinction, avec le compte')

        print('== 7. alerte « antenne déplacée » ouverte : gardée par « ne peut pas juger », fermée par « ok »')
        alerte = ("SELECT coalesce(string_agg((resolved_at IS NULL)::text || '|' || message, ';'), '') FROM alerts"
                  " WHERE key = 'watch:moved:DEPL5'")
        q("UPDATE settings SET value = '{\"enabled\": true}' WHERE key = 'surveillance:incertitude'")
        attendre_etat(lambda v: lignes(v).get('SANSP', [''])[0] == 'uncertain')
        a0 = q(alerte)
        verifier(a0.startswith('true|antenne déplacée'), f'DEPL5 « moved » : alerte « antenne déplacée » ouverte ({a0!r})')
        q("DELETE FROM base_ppp WHERE mountpoint = 'DEPL5' AND id NOT IN"
          " (SELECT id FROM base_ppp WHERE mountpoint = 'DEPL5' ORDER BY id LIMIT 2)")
        v7 = attendre_etat(lambda v: lignes(v).get('DEPL5', [''])[0] == 'uncertain')
        e7 = lignes(v7).get('DEPL5')
        verifier(e7 == ['uncertain', '0', 'ne peut pas juger : 2 solution(s) PPP seulement, il en faut 3 au moins '
                        '(écart 0.500 m (horizontal) / +0.020 m (vertical))'],
                 f'DEPL5 avec 2 solutions, réglage allumé : ne peut pas juger ({e7})')
        q("UPDATE base_watch SET updated_at = now() - interval '1 hour' WHERE mountpoint = 'DEPL5'")
        frais()
        attendre_lignes(q, "SELECT count(*) FROM base_watch WHERE mountpoint = 'DEPL5' AND verdict = 'uncertain'"
                        " AND updated_at > now() - interval '10 minutes'", lambda v: v == '1', 200)
        verifier(q(alerte) == a0, f'« ne peut pas juger » : l\'alerte reste ouverte, telle quelle ({q(alerte)!r})')
        verifier(q("SELECT count(*) FROM alerts WHERE mountpoint IN ('SANSP', 'PEU2') AND key LIKE 'watch:%'") == '0',
                 '« ne peut pas juger » n\'ouvre toujours aucune alerte')
        q("UPDATE settings SET value = '{\"enabled\": false}' WHERE key = 'surveillance:incertitude'")
        v7 = attendre_etat(lambda v: lignes(v).get('DEPL5', [''])[0] == 'ok')
        verifier(lignes(v7).get('DEPL5') == ['ok', '0.9', 'stable : écart PPP 0.500 m (horizontal) / +0.020 m (vertical)'],
                 f'mêmes indices, réglage éteint : « ok » comme aujourd\'hui ({lignes(v7).get("DEPL5")})')
        verifier(q(alerte).startswith('false|'), f'réglage éteint : l\'alerte se ferme, comme aujourd\'hui ({q(alerte)!r})')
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
    print('== 8. réglage illisible : écrit au journal du poller, une seule fois')
    n_ill = journal.count('réglage « surveillance:incertitude » illisible')
    verifier(n_ill == 1, f'journal : une ligne « réglage illisible » pour plusieurs passages ({n_ill})')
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
    racine = Path(tempfile.mkdtemp(prefix='essai-watch-incertain-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_watch_incertain : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
