#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essais de sécurité P-11 et P-12 (docs/securite/audit-hub-c-2026-12.md) : descripteurs de
fichiers du hub.

  P-11  un programme lancé par le hub (ici vbsd, par GET /api/v1/vbs/decide) n'hérite d'aucune
        socket du hub (écoutes, connexions des clients, base) : un faux vbsd relève ses
        descripteurs ouverts ;
  P-12  quand les descripteurs manquent (limite de 64, 100 connexions ouvertes), le hub ne
        tourne pas en boucle sur accept : peu de journal, peu de calcul, et il sert de nouveau
        dès que des connexions se ferment.

Lance un hub seul sur une copie de la base modèle du banc (boucle locale). Le banc doit être
prêt (« banc.py preparer »).

  essai_descripteurs.py [--c build/mh-backoffice] [--rust ../../target/debug/backoffice]

Avec --rust, les mêmes essais sont joués sur le hub Rust (comparaison). Code de sortie : 0 si
tout passe, 1 sinon.
"""
import argparse
import json
import os
import shutil
import socket
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom} : {detail}")
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def cpu_s(pid):
    f = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
    return (int(f[11]) + int(f[12])) / os.sysconf('SC_CLK_TCK')


def jeton(port, mdp):
    r = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/auth/login',
                               data=json.dumps({'username': 'admin', 'password': mdp}).encode(),
                               headers={'Content-Type': 'application/json'})
    return json.load(urllib.request.urlopen(r, timeout=20))['token']


def lancer(st, nom, binaire, racine, extra_env):
    db = f'essai_fd_{nom}'
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
    port = banc.port_libre()
    hub = banc.Hub(nom, binaire, banc.env_hub(st, db, port, racine), port, racine, extra_env=extra_env)
    return hub, port, db


def p11(st, nom, binaire):
    """Faux vbsd : écrit la liste de ses descripteurs (cible de chaque lien) puis s'arrête."""
    racine = banc.BANC_DIR / f'essai-fd-p11-{nom}'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    vbs = racine / 'vbs'
    vbs.mkdir()
    (vbs / 'base_cache.json').write_text('{}')
    (vbs / 'coordinates.json').write_text('{}')
    releve = racine / 'descripteurs.txt'
    faux = racine / 'faux-vbsd'
    # /proc/$$/fd : les descripteurs du shell lui-même (dash garde le script sur un descripteur
    # ≥ 10, et l'entrée et les sorties standard sont des tubes ou /dev/null : seules les sockets
    # comptent ici).
    faux.write_text(f'#!/bin/sh\nfor f in /proc/$$/fd/*; do readlink "$f"; done > {releve}\nexit 3\n')
    faux.chmod(0o755)
    hub, port, db = lancer(st, f'p11{nom}', binaire, racine,
                           {'VBSD_BIN': str(faux), 'VBS_CONFIG_DIR': str(vbs)})
    clients = []
    try:
        hub.attendre()
        t = jeton(port, st['admin_password'])
        # Quelques connexions de clients ouvertes pendant le lancement.
        for _ in range(5):
            clients.append(socket.create_connection(('127.0.0.1', port), timeout=10))
        r = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/vbs/decide?lat=45&lon=4',
                                   headers={'Authorization': f'Bearer {t}'})
        try:
            urllib.request.urlopen(r, timeout=30).read()
        except urllib.error.HTTPError as e:
            e.read()
        cibles = releve.read_text().split() if releve.exists() else []
        sockets = [c for c in cibles if c.startswith('socket:')]
        verifier(f'{nom} P-11 : sockets héritées par vbsd', bool(cibles) and not sockets,
                 f'{len(cibles)} descripteurs relevés, dont {len(sockets)} sockets')
    finally:
        for c in clients:
            c.close()
        hub.arreter()
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def p12(st, nom, binaire):
    """Hub limité à 64 descripteurs, 100 connexions ouvertes pendant 3 s."""
    racine = banc.BANC_DIR / f'essai-fd-p12-{nom}'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    enveloppe = racine / 'limite-64'
    enveloppe.write_text(f'#!/bin/sh\nulimit -n 64\nexec "{binaire}" "$@"\n')
    enveloppe.chmod(0o755)
    hub, port, db = lancer(st, f'p12{nom}', enveloppe, racine, {'MH_WORKERS': '2', 'MH_DB_POOL': '2'})
    journal = racine / f'p12{nom}.log'
    clients = []
    try:
        hub.attendre()
        pid = hub.p.pid
        taille0 = journal.stat().st_size if journal.exists() else 0
        cpu0 = cpu_s(pid)
        for _ in range(100):
            try:
                clients.append(socket.create_connection(('127.0.0.1', port), timeout=5))
            except OSError:
                break
        time.sleep(3)
        cpu = cpu_s(pid) - cpu0
        taille = (journal.stat().st_size if journal.exists() else 0) - taille0
        verifier(f'{nom} P-12 : journal sans boucle', taille < 64 * 1024,
                 f'{taille} octets de journal en 3 s ({len(clients)} connexions ouvertes)')
        verifier(f'{nom} P-12 : calcul sans boucle', cpu < 1.0, f'{cpu:.2f} s de calcul en 3 s')
        for c in clients:
            c.close()
        clients = []
        time.sleep(2.5)
        try:
            with urllib.request.urlopen(f'http://127.0.0.1:{port}/health', timeout=10) as r:
                code = r.status
        except urllib.error.HTTPError as e:
            code = e.code
        except OSError as e:
            code = repr(e)
        verifier(f'{nom} P-12 : sert de nouveau ensuite', code in (200, 503), f'GET /health : {code}')
    finally:
        for c in clients:
            c.close()
        hub.arreter()
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice'))
    ap.add_argument('--rust')
    args = ap.parse_args()
    st = banc.etat()
    hubs = ([('rust', Path(args.rust).resolve())] if args.rust else []) + [('c', Path(args.c).resolve())]
    for nom, binaire in hubs:
        print(f'hub {nom} ({binaire})')
        p11(st, nom, binaire)
        p12(st, nom, binaire)
    print(f'essai_descripteurs : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
