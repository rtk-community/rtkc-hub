#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de sécurité P-07 (docs/securite/audit-hub-c-2026-12.md) : appels sortants qui gelaient
le hub C.

  1. `GET /health` (sans compte) appelle l'API d'administration du caster (10 s de délai). Un faux
     caster local accepte et ne répond jamais ; 16 `GET /health` simultanés, puis une requête
     simple (`GET /.well-known/rtkc-hub`) chronométrée : elle doit répondre en moins de 1 s.
     Avant la correction, les 8 fils de travail du hub C attendaient le caster : 10 s.
  2. La passerelle WebSocket des rovers résout le nom du caster. Une bibliothèque chargée par
     LD_PRELOAD (tools/getaddrinfo_lent.c) fait attendre 5 s la résolution de « caster-lent »
     (sans réseau). Pendant qu'une session de passerelle résout ce nom, une requête simple est
     chronométrée (moins de 1 s), puis la session doit recevoir les trames RTCM du faux caster.
     Avant la correction, la résolution se faisait dans le fil réseau du hub C : tout gelait 5 s.
  3. Le nom du caster donne deux adresses, la première refusée (« caster-double » : 127.0.0.2 puis
     127.0.0.1, comme « localhost » = ::1 puis 127.0.0.1 sur les runners GitHub) : la passerelle
     essaie la seconde, comme TcpStream::connect du Rust, et la session reçoit le flux. Avant la
     correction (PR #410), le hub C n'essayait que la première adresse : « caster injoignable ».

Lance un hub seul sur une copie de la base modèle du banc (boucle locale). Le banc doit être prêt
(« banc.py preparer »). Sous assainisseurs, la bibliothèque d'ASan est chargée avant celle de
l'essai. La partie 2 joue aussi un rover qui part pendant la résolution et l'arrêt du hub pendant
une résolution.

  essai_appels_sortants.py --lent build/getaddrinfo-lent.so [--c build/mh-backoffice]
                           [--rust ../../target/debug/backoffice]

Code de sortie : 0 si tout passe, 1 sinon.
"""
import argparse
import base64
import json
import os
import subprocess
import shutil
import socket
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(0, str(ICI))
import banc  # noqa: E402
from essai_passerelle_ws import FauxCaster, ouvrir, trames_lues  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom} : {detail}")
    if ok:
        passes += 1
    else:
        echecs.append(nom)


class CasterMuet:
    """Accepte les connexions et ne répond jamais (API d'administration du caster)."""

    def __init__(self):
        self.ecoute = socket.socket()
        self.ecoute.bind(('127.0.0.1', 0))
        self.ecoute.listen(128)
        self.port = self.ecoute.getsockname()[1]
        self.gardees = []
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while True:
            try:
                s, _ = self.ecoute.accept()
            except OSError:
                return
            self.gardees.append(s)

    def arreter(self):
        self.ecoute.close()
        for s in self.gardees:
            s.close()


def get(port, chemin, delai=30):
    t0 = time.monotonic()
    try:
        with urllib.request.urlopen(f'http://127.0.0.1:{port}{chemin}', timeout=delai) as r:
            corps, code = r.read(), r.status
    except urllib.error.HTTPError as e:
        corps, code = e.read(), e.code
    except OSError as e:
        corps, code = repr(e).encode(), None
    return code, corps, time.monotonic() - t0


def lancer(st, nom, binaire, racine, extra_env):
    db = f"essai_as_{nom.replace('-', '_')}"
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
    port = banc.port_libre()
    hub = banc.Hub(nom, Path(binaire).resolve(), banc.env_hub(st, db, port, racine), port, racine,
                   extra_env=extra_env)
    return hub, port, db


def attendre(hub, port, delai=60):
    """Comme banc.Hub.attendre, mais par une route qui n'appelle pas le caster (/health attend
    10 s un caster muet)."""
    limite = time.monotonic() + delai
    while time.monotonic() < limite:
        if hub.p.poll() is not None:
            raise RuntimeError(f'hub {hub.nom} arrêté au démarrage (code {hub.p.returncode})')
        if get(port, '/.well-known/rtkc-hub', 5)[0]:
            return
        time.sleep(0.1)
    raise RuntimeError(f'hub {hub.nom} injoignable')


def fin(st, hub, racine, nom, db):
    rc = hub.arreter()
    journal = (racine / f'{nom}.log').read_text(errors='replace') if (racine / f'{nom}.log').exists() else ''
    propre = rc == 0 and 'ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal
    verifier(f'{nom} : arrêt propre', propre, f'code {rc}, journal sans rapport d\'assainisseur')
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def dossier(nom):
    racine = banc.BANC_DIR / f'essai-appels-sortants-{nom}'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    return racine


def sante(st, cote, binaire):
    nom = f'{cote}-sante'
    racine = dossier(nom)
    muet = CasterMuet()
    hub, port, db = lancer(st, nom, binaire, racine,
                           {'CASTER_HOST': '127.0.0.1', 'CASTER_ADM_PORT': str(muet.port), 'MH_WORKERS': '8'})
    try:
        attendre(hub, port)
        res = []
        fils = [threading.Thread(target=lambda: res.append(get(port, '/health'))) for _ in range(16)]
        for f in fils:
            f.start()
        time.sleep(0.5)
        code, _, duree = get(port, '/.well-known/rtkc-hub')
        verifier(f'{cote} : requête simple pendant 16 /health (caster muet)', code == 200 and duree < 1.0,
                 f'{code} en {duree:.2f} s')
        for f in fils:
            f.join(60)
        bons = [r for r in res if r[0] == 200 and json.loads(r[1]).get('caster') is False]
        verifier(f'{cote} : réponses de /health', len(bons) == 16,
                 f'{len(bons)}/16 « caster : false », au plus {max((r[2] for r in res), default=0):.1f} s')
    finally:
        muet.arreter()
        fin(st, hub, racine, nom, db)


def poignee(port):
    """Ouvre une session de passerelle sans attendre la réponse (rover qui part tôt)."""
    t = json.load(urllib.request.urlopen(urllib.request.Request(
        f'http://127.0.0.1:{port}/api/v1/rover/ws-ticket', method='POST', data=b''), timeout=10))['ticket']
    s = socket.create_connection(('127.0.0.1', port), timeout=10)
    cle = base64.b64encode(os.urandom(16)).decode()
    s.sendall((f'GET /api/v1/rover/ntrip/MP01?ticket={t} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n'
               f'Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {cle}\r\n'
               f'Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: ntrip.v2.rtkc\r\n\r\n').encode())
    return s


def precharge(binaire, lent):
    """LD_PRELOAD : sous assainisseurs, la bibliothèque d'ASan doit venir en premier."""
    if not Path(binaire).name.endswith('-san'):
        return str(Path(lent).resolve())
    ldd = subprocess.run(['ldd', str(binaire)], capture_output=True, text=True).stdout
    asan = [l.split('=>')[1].split()[0] for l in ldd.splitlines() if 'libasan' in l and '=>' in l]
    return ':'.join(asan[:1] + [str(Path(lent).resolve())])


def resolution(st, cote, binaire, lent):
    nom = f'{cote}-dns'
    racine = dossier(nom)
    caster = FauxCaster()
    hub, port, db = lancer(st, nom, binaire, racine,
                           {'CASTER_HOST': 'caster-lent', 'CASTER_PORT': str(caster.port),
                            'LD_PRELOAD': precharge(binaire, lent)})
    try:
        attendre(hub, port)
        session = {}

        def rover():
            t0 = time.monotonic()
            s, rep = ouvrir(port, True)
            _, _, reste = rep.partition(b'\r\n\r\n')
            session['trames'] = trames_lues(s, reste, 8) if rep.startswith(b'HTTP/1.1 101') else (0, 0)
            session['duree'] = time.monotonic() - t0
            s.close()

        f = threading.Thread(target=rover)
        f.start()
        time.sleep(0.5)
        code, _, duree = get(port, '/.well-known/rtkc-hub')
        verifier(f'{cote} : requête simple pendant la résolution lente du caster', code == 200 and duree < 1.0,
                 f'{code} en {duree:.2f} s')
        f.join(60)
        nb, entieres = session.get('trames', (0, 0))
        verifier(f'{cote} : la session reçoit le flux après la résolution', nb > 10 and entieres == nb,
                 f'{nb} trames, {entieres} RTCM entières')
        # Rover parti pendant la résolution : la session se termine, le résultat arrive ensuite.
        s = poignee(port)
        time.sleep(0.5)
        s.close()
        time.sleep(6)
        code, _, duree = get(port, '/.well-known/rtkc-hub')
        verifier(f'{cote} : rover parti pendant la résolution', code == 200, f'{code} en {duree:.2f} s')
        # Arrêt du hub pendant une résolution (vérifié par « arrêt propre »).
        s = poignee(port)
        time.sleep(0.5)
    finally:
        caster.arreter()
        fin(st, hub, racine, nom, db)


def deux_adresses(st, cote, binaire, lent):
    nom = f'{cote}-double'
    racine = dossier(nom)
    caster = FauxCaster()
    hub, port, db = lancer(st, nom, binaire, racine,
                           {'CASTER_HOST': 'caster-double', 'CASTER_PORT': str(caster.port),
                            'LD_PRELOAD': precharge(binaire, lent)})
    try:
        attendre(hub, port)
        s, rep = ouvrir(port, True)
        _, _, reste = rep.partition(b'\r\n\r\n')
        nb, entieres = trames_lues(s, reste, 8) if rep.startswith(b'HTTP/1.1 101') else (0, 0)
        s.close()
        verifier(f'{cote} : caster à deux adresses, la première refusée', nb > 10 and entieres == nb,
                 f'{nb} trames, {entieres} RTCM entières')
    finally:
        caster.arreter()
        fin(st, hub, racine, nom, db)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice'))
    ap.add_argument('--rust')
    ap.add_argument('--lent', required=True, help='build/getaddrinfo-lent.so')
    args = ap.parse_args()
    st = banc.etat()
    hubs = ([('rust', args.rust)] if args.rust else []) + [('c', args.c)]
    for cote, binaire in hubs:
        print(f'hub {cote} ({binaire})')
        sante(st, cote, binaire)
        resolution(st, cote, binaire, args.lent)
        deux_adresses(st, cote, binaire, args.lent)
    print(f'essai_appels_sortants : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
