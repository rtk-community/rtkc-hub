#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Coupure automatique des sources muettes (Réseau › Caster, « silent_source_action », propre au
hub C : src/castreg_muette.c, couper_muettes de src/poller.c), de bout en bout.

Le hub C (assainisseurs) et son mh-poller démarrent sur une base vide jetable, sur 127.0.0.1, avec
un faux caster (tools/faux_caster.c) qui annonce trois sources : MIEN1 (base locale active, muette :
ses octets reçus ne bougent pas), MIEN2 (base en quarantaine, muette) et MIEN3 (base locale active,
qui reçoit : le fichier /net est réécrit toutes les secondes). Rien ne sort de la machine.

  1. sans HUB_CASTER_COUPURE_AUTO : « cut » montré éteint (owner_consent_required), PUT refusé
     (403 feature_disabled), rien gardé ; aucune coupure ;
  2. avec HUB_CASTER_COUPURE_AUTO=1 : « cut » choisi par l'administrateur (journalisé) ;
     MIEN1 coupée UNE fois (POST drop id=41 au faux caster) après 30 s de silence, pas de deuxième
     coupure dans la minute alors que le faux caster la garde ; jamais MIEN2 (quarantaine) ni MIEN3
     (reçoit) ; coupure au journal de modération, sans compte, et dans l'onglet « Journal » ;
  3. avec HUB_CASTER_COUPURE_AUTO=1 et « cut », pendant une fenêtre de maintenance déclarée par
     l'API (POST /api/v1/maintenance/windows) : aucune coupure en 45 s alors que MIEN1 est muette ;
     fenêtre annulée (terminée) par l'API : MIEN1 coupée une fois, au plus tôt 30 s après la fin
     (le délai repart de zéro pendant la fenêtre).

  tools/base_jetable.sh python3 -I tools/essai_castreg_coupure.py --c build/mh-backoffice-san \\
      --poller build/mh-poller-san
"""
import argparse
import json
import os
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402
from essai_donnees_dispo import faux_caster  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'essai_castreg_coupure'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def sessions(rx3):
    return {'41': {'id': 41, 'type': 'source', 'mountpoint': 'MIEN1', 'ip': '192.0.2.1', 'received_bytes': 1000,
                   'start': '2026-12-16T01:00:00Z'},
            '42': {'id': 42, 'type': 'source', 'mountpoint': 'MIEN2', 'ip': '192.0.2.2', 'received_bytes': 500,
                   'start': '2026-12-16T01:00:00Z'},
            '43': {'id': 43, 'type': 'source', 'mountpoint': 'MIEN3', 'ip': '192.0.2.3', 'received_bytes': rx3,
                   'start': '2026-12-16T01:00:00Z'}}


def drops(journal):
    try:
        return [l for l in journal.read_text().splitlines() if l.startswith('POST drop')]
    except FileNotFoundError:
        return []


def hub(args, base_url, racine, nom, port_fc, extra):
    env = {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32', 'CASTER_ADM_PORT': str(port_fc),
           'MH_POLLER': str(Path(args.poller).resolve())}
    env.update(extra)
    return socle.Hub(Path(args.c).resolve(), base_url, DB, racine / nom, env)


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    dossier = racine / 'caster-faux'
    fc, port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', dossier, sessions(1))
    journal = racine / 'faux-caster.journal'
    fin = threading.Event()

    def recevoir():  # MIEN3 reçoit : octets reçus qui avancent chaque seconde
        rx = 1
        while not fin.wait(1.0):
            rx += 100
            t = dossier / 'net.tmp'
            t.write_text(json.dumps(sessions(rx)))
            os.replace(t, dossier / 'net')

    fil = threading.Thread(target=recevoir, daemon=True)
    fil.start()
    try:
        print('== 1. sans HUB_CASTER_COUPURE_AUTO')
        h = hub(args, base_url, racine, 'a', port_fc, {})
        try:
            verifier(h.attendre(), 'le hub démarre')
            q("INSERT INTO bases (mountpoint, origin, state) VALUES ('MIEN1', 'local', 'active'),"
              " ('MIEN2', 'local', 'quarantine'), ('MIEN3', 'local', 'active')")
            st, js = login(h.port, 'admin', ADMIN, '198.51.100.50')
            admin = (js or {}).get('token', '')
            verifier(st == 200 and admin, f'connexion de l\'administrateur ({st})')
            st, js = requete(h.port, 'GET', '/api/v1/caster/settings', jeton=admin)
            r = next((x for x in (js or {}).get('settings', []) if x.get('key') == 'silent_source_action'), {})
            cut = next((c for c in r.get('choices', []) if c.get('value') == 'cut'), {})
            verifier(st == 200 and r.get('current') == 'signal' and r.get('recommended') == 'signal'
                     and cut.get('available') is False and cut.get('reason') == 'owner_consent_required'
                     and r.get('variable') == 'HUB_CASTER_COUPURE_AUTO', f'« cut » montré éteint ({st}, {r})')
            st, js = requete(h.port, 'PUT', '/api/v1/caster/settings',
                             {'silent_source_s': 30, 'silent_source_action': 'cut'}, jeton=admin)
            verifier(st == 403 and (js or {}).get('code') == 'feature_disabled'
                     and 'HUB_CASTER_COUPURE_AUTO' in (js or {}).get('error', ''), f'PUT « cut » refusé ({st}, {js})')
            verifier(q("SELECT count(*) FROM settings WHERE key = 'caster:reglages'") == '0', 'refusé : rien gardé')
            # Même si la base porte « cut » (écrit à la main), mh-poller ne coupe pas sans la variable.
            q("INSERT INTO settings (key, value) VALUES ('caster:reglages',"
              " '{\"silent_source_s\": 30, \"silent_source_action\": \"cut\"}')")
            time.sleep(40)
            verifier(drops(journal) == [], f'aucune coupure sans la variable ({drops(journal)})')
            st, js = requete(h.port, 'GET', '/api/v1/caster/settings', jeton=admin)
            r = next((x for x in (js or {}).get('settings', []) if x.get('key') == 'silent_source_action'), {})
            verifier(r.get('current') == 'signal' and r.get('stored') == 'cut', f'gardé « cut », en service « signal » ({r})')
            q("DELETE FROM settings WHERE key = 'caster:reglages'")
        finally:
            code = h.arreter()
        verifier(code == 0, f'le hub s\'arrête proprement ({code})')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du hub (1)')

        print('== 2. avec HUB_CASTER_COUPURE_AUTO=1')
        h = hub(args, base_url, racine, 'b', port_fc, {'HUB_CASTER_COUPURE_AUTO': '1'})
        try:
            verifier(h.attendre(), 'le hub démarre')
            st, js = login(h.port, 'admin', ADMIN, '198.51.100.51')
            admin = (js or {}).get('token', '')
            st, js = requete(h.port, 'GET', '/api/v1/caster/settings', jeton=admin)
            r = next((x for x in (js or {}).get('settings', []) if x.get('key') == 'silent_source_action'), {})
            cut = next((c for c in r.get('choices', []) if c.get('value') == 'cut'), {})
            verifier(cut.get('available') is True, f'« cut » permis ({r})')
            n0 = len(drops(journal))
            st, js = requete(h.port, 'PUT', '/api/v1/caster/settings',
                             {'silent_source_s': 30, 'silent_source_action': 'cut'}, jeton=admin)
            r = next((x for x in (js or {}).get('settings', []) if x.get('key') == 'silent_source_action'), {})
            verifier(st == 200 and r.get('current') == 'cut', f'« cut » choisi par l\'administrateur ({st}, {r})')
            debut = time.time()
            while time.time() - debut < 50 and len(drops(journal)) == n0:
                time.sleep(0.5)
            apres = time.time() - debut
            d = drops(journal)[n0:]
            verifier(d == ['POST drop id=41'], f'MIEN1 coupée une fois ({d})')
            verifier(apres >= 29, f'après 30 s de silence au moins ({apres:.1f} s)')
            time.sleep(max(0.0, 60 - apres - 5))
            d = drops(journal)[n0:]
            verifier(d == ['POST drop id=41'], f'pas de deuxième coupure dans la minute, ni MIEN2, ni MIEN3 ({d})')
            lignes = q("SELECT coalesce(actor::text, 'aucun') || '|' || target || '|' || (details->>'key') || '|'"
                       " || (details->>'session_id') || '|' || (details->>'dropped') || '|' || ((details->>'to')::int >= 30)::text"
                       " FROM moderation_log WHERE action = 'caster_silent_cut'")
            verifier(lignes == 'aucun|MIEN1|silent_source_cut|41|true|true', f'journal de modération ({lignes})')
            n = q("SELECT count(*) FROM moderation_log WHERE action = 'caster_setting'"
                  " AND details->>'key' = 'silent_source_action'")
            verifier(n == '1', f'choix « cut » journalisé ({n})')
            st, js = requete(h.port, 'GET', '/api/v1/caster/settings', jeton=admin)
            j = (js or {}).get('journal', [])
            verifier(st == 200 and j and j[0].get('key') == 'silent_source_cut' and j[0].get('from') == 'MIEN1'
                     and j[0].get('actor') is None, f'onglet « Journal » : la coupure, sans compte ({j[:2]})')
        finally:
            code = h.arreter()
        verifier(code == 0, f'le hub s\'arrête proprement ({code})')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du hub (2)')

        print('== 3. fenêtre de maintenance en cours : aucune coupure')
        maint = racine / 'maintenance'
        maint.mkdir()
        h = hub(args, base_url, racine, 'c', port_fc, {'HUB_CASTER_COUPURE_AUTO': '1', 'MH_MAINTENANCE_DIR': str(maint)})
        try:
            verifier(h.attendre(), 'le hub démarre')
            st, js = login(h.port, 'admin', ADMIN, '198.51.100.52')
            admin = (js or {}).get('token', '')
            st, js = requete(h.port, 'GET', '/api/v1/caster/settings', jeton=admin)
            r = next((x for x in (js or {}).get('settings', []) if x.get('key') == 'silent_source_action'), {})
            verifier(st == 200 and r.get('current') == 'cut', f'« cut » toujours en service ({st}, {r})')
            st, js = requete(h.port, 'POST', '/api/v1/maintenance/windows',
                             {'duration_min': 30, 'kind': 'autre', 'scope': 'deux', 'reason': 'essai coupure'},
                             jeton=admin)
            fid = (js or {}).get('id', '')
            verifier(st == 201 and fid, f'fenêtre de maintenance déclarée par l\'API ({st}, {js})')
            n0 = len(drops(journal))
            c0 = q("SELECT count(*) FROM moderation_log WHERE action = 'caster_silent_cut'")
            time.sleep(45)
            d = drops(journal)[n0:]
            verifier(d == [], f'aucune coupure pendant la fenêtre, MIEN1 muette depuis plus de 30 s ({d})')
            c1 = q("SELECT count(*) FROM moderation_log WHERE action = 'caster_silent_cut'")
            verifier(c1 == c0, f'rien au journal de modération pendant la fenêtre ({c0} → {c1})')
            print('== 3 bis. fenêtre terminée : coupure après un délai complet')
            st, js = requete(h.port, 'POST', f'/api/v1/maintenance/windows/{fid}/cancel', jeton=admin)
            verifier(st == 200, f'fenêtre terminée par l\'API ({st}, {js})')
            debut = time.time()
            while time.time() - debut < 50 and len(drops(journal)) == n0:
                time.sleep(0.5)
            apres = time.time() - debut
            d = drops(journal)[n0:]
            verifier(d == ['POST drop id=41'], f'MIEN1 coupée une fois après la fenêtre ({d})')
            verifier(apres >= 24, f'pas avant un délai complet après la fin de la fenêtre ({apres:.1f} s)')
            c2 = q("SELECT count(*) FROM moderation_log WHERE action = 'caster_silent_cut' AND target = 'MIEN1'")
            verifier(int(c2) == int(c0) + 1, f'coupure au journal de modération ({c0} → {c2})')
        finally:
            code = h.arreter()
        verifier(code == 0, f'le hub s\'arrête proprement ({code})')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du hub (3)')
    finally:
        fin.set()
        fc.terminate()
        fc.wait(10)
        log_fc.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True)
    ap.add_argument('--poller', required=True)
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-castreg-coupure-') as d:
        jouer(a, base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai de la coupure des sources muettes : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
