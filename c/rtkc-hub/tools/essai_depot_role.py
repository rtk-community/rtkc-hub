#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de sécurité P-10 (docs/securite/audit-hub-c-2026-12.md) : rôle vérifié avant la lecture du
corps sur les deux routes de dépôt volumineux.

  POST /api/v1/updates/releases/upload     (administrateur, corps jusqu'à 256 Mio)
  POST /api/v1/receivers/firmwares/upload  (administrateur, corps jusqu'à 128 Mio)

Un compte lecteur (viewer) annonce un corps de 120 Mio et l'envoie : le hub doit répondre 403 tôt,
sans tout lire (moins de 16 Mio reçus ; seuls les tampons des sockets locales se remplissent).
Avant la correction, les deux hubs lisaient tout le corps, puis répondaient 403. Un corps annoncé
au-delà de la limite de la route (300 Mio) est refusé tôt, avec le même statut dans les deux hubs.

Lance un hub seul sur une copie de la base modèle du banc (boucle locale). Le banc doit être prêt
(« banc.py preparer »).

  essai_depot_role.py [--c build/mh-backoffice] [--rust ../../target/debug/backoffice]

Code de sortie : 0 si tout passe, 1 sinon.
"""
import argparse
import json
import select
import shutil
import socket
import sys
import time
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

MIO = 1024 * 1024
ANNONCE = 120 * MIO
SEUIL = 16 * MIO
ROUTES = ['/api/v1/updates/releases/upload', '/api/v1/receivers/firmwares/upload']
echecs = []
trop_gros = {}
passes = 0


def verifier(nom, ok, detail):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom} : {detail}")
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, corps=None, jeton=None):
    h = {'Content-Type': 'application/json'}
    if jeton:
        h['Authorization'] = f'Bearer {jeton}'
    r = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=h,
                               data=json.dumps(corps).encode() if corps is not None else None)
    return json.load(urllib.request.urlopen(r, timeout=20))


def depot(port, chemin, jeton, annonce=ANNONCE):
    """Envoie la tête puis le corps annoncé, bloc par bloc, tant que le hub ne répond pas.
    Rend (statut, octets du corps envoyés)."""
    s = socket.create_connection(('127.0.0.1', port), timeout=60)
    s.sendall((f'POST {chemin} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nAuthorization: Bearer {jeton}\r\n'
               f'X-Version: 1.2.3\r\nX-Arch: aarch64\r\nX-Brand: septentrio\r\nX-File-Name: f.bin\r\n'
               f'Content-Type: application/octet-stream\r\nContent-Length: {annonce}\r\n\r\n').encode())
    bloc = b'\0' * 65536
    envoye = 0
    rep = b''
    s.setblocking(False)
    fin = time.monotonic() + 120
    while time.monotonic() < fin:
        lisible, inscriptible, _ = select.select([s], [s] if envoye < annonce else [], [], 1)
        if lisible:
            try:
                x = s.recv(65536)
            except OSError:
                x = b''
            if not x:
                break
            rep += x
            if b'\r\n\r\n' in rep:
                break
        elif inscriptible:
            try:
                envoye += s.send(bloc[:min(len(bloc), annonce - envoye)])
            except BlockingIOError:
                pass
            except OSError:
                break
    s.close()
    try:
        statut = int(rep.split(b' ', 2)[1])
    except (IndexError, ValueError):
        statut = None
    return statut, envoye


def essai(nom, binaire):
    st = banc.etat()
    racine = banc.BANC_DIR / f'essai-depot-role-{nom}'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    db = f'essai_dr_{nom}'
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
    port = banc.port_libre()
    hub = banc.Hub(nom, Path(binaire).resolve(), banc.env_hub(st, db, port, racine), port, racine,
                   extra_env={'HUB_RECEIVER_FIRMWARE': 'on'})
    try:
        hub.attendre()
        print(f'hub {nom} ({binaire})')
        adm = appel(port, 'POST', '/api/v1/auth/login',
                    {'username': 'admin', 'password': st['admin_password']})['token']
        appel(port, 'POST', '/api/v1/users', {'username': 'lecteur', 'password': 'motdepasse-lec',
                                               'role': 'viewer'}, adm)
        lec = appel(port, 'POST', '/api/v1/auth/login',
                    {'username': 'lecteur', 'password': 'motdepasse-lec'})['token']
        for chemin in ROUTES:
            statut, envoye = depot(port, chemin, lec)
            verifier(f'{nom} {chemin} : lecteur refusé avant le corps', statut == 403 and envoye < SEUIL,
                     f'statut {statut}, {envoye / MIO:.1f} Mio envoyés sur {ANNONCE // MIO} annoncés')
            # Au-delà de la limite de la route : statut relevé, comparé entre les deux hubs.
            statut, envoye = depot(port, chemin, lec, 300 * MIO)
            trop_gros[(nom, chemin)] = statut
            verifier(f'{nom} {chemin} : lecteur, corps de 300 Mio annoncé', statut in (403, 413) and envoye < SEUIL,
                     f'statut {statut}, {envoye / MIO:.1f} Mio envoyés')
    finally:
        rc = hub.arreter()
        journal = (racine / f'{nom}.log').read_text(errors='replace') if (racine / f'{nom}.log').exists() else ''
        propre = rc == 0 and 'ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal
        verifier(f'{nom} : arrêt propre', propre, f'code {rc}, journal sans rapport d\'assainisseur')
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice'))
    ap.add_argument('--rust')
    args = ap.parse_args()
    if args.rust:
        essai('rust', args.rust)
    essai('c', args.c)
    if args.rust:
        for chemin in ROUTES:
            r, c = trop_gros.get(('rust', chemin)), trop_gros.get(('c', chemin))
            verifier(f'{chemin} : même statut pour 300 Mio annoncés', r == c, f'Rust {r}, C {c}')
    print(f'essai_depot_role : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
