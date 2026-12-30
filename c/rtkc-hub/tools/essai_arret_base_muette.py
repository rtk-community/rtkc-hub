#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Arrêt du hub quand PostgreSQL ne répond plus (src/arret.h, propre au hub C).

Le hub et mh-poller, vraiment lancés, une grappe PostgreSQL jetable suspendue (SIGSTOP : les connexions
restent ouvertes et muettes, comme sur un disque bloqué), puis SIGTERM. Dans les deux cas, le hub et
mh-poller sont finis avant stop_grace_period (docker-compose.yml), donc sans le SIGKILL de Docker :
1. la veille du DNS dynamique est au milieu de sa lecture ;
2. une requête HTTP attend la base ; l'arrêt est forcé, et le journal le dit.
Contrôle aussi l'ordre des délais : mh-poller, puis son attente, puis le hub, puis Docker ; et un arrêt
ordinaire, base en marche, reste propre et court. Tout est sur 127.0.0.1. Environ trois minutes.

  tools/base_jetable.sh python3 -I tools/essai_arret_base_muette.py [--c build/mh-backoffice-san]
      [--poller build/mh-poller-san]
"""
import argparse
import os
import re
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(1, str(ICI))
import banc  # noqa: E402
import essai_rover_ws_limites as rl  # noqa: E402

verifier, attendre = rl.verifier, rl.attendre


def delais():
    """Délais de src/arret.h et de docker-compose.yml (service backoffice), en secondes."""
    c = (ICI.parent / 'src' / 'arret.h')
    texte = c.read_text() if c.exists() else ''
    d = {k: int(v) for k, v in re.findall(r'#define MH_ARRET_(\w+)_S (\d+)', texte)}
    compose = (ICI.parents[2] / 'docker-compose.yml').read_text()
    bloc = re.search(r'^  backoffice:\n(.*?)^  \w', compose, re.M | re.S).group(1)
    g = re.search(r'^    stop_grace_period: (\d+)s\b', bloc, re.M)
    return d, int(g.group(1)) if g else 10  # 10 s : défaut de Docker


def descendants(pid):
    """Enfants du processus, lancés par n'importe lequel de ses fils."""
    r = []
    for f in Path(f'/proc/{pid}/task').glob('*/children'):
        try:
            r += map(int, f.read_text().split())
        except (FileNotFoundError, ProcessLookupError):
            pass  # fil fini entre-temps
    return r


def vivant(pid):
    try:
        return Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()[0] != 'Z'
    except (FileNotFoundError, ProcessLookupError):
        return False  # fini, parfois entre l'ouverture et la lecture


def jouer(nom, args, st, racine, grappe, grace, suspendre=True, requete=False):
    print(nom)
    port = banc.port_libre()
    d = racine / re.sub(r'\W+', '-', nom)
    d.mkdir()
    hub = banc.Hub('c', Path(args.c).resolve(), banc.env_hub(st, 'essai', port, d), port, d,
                   extra_env={'MH_POLLER': str(Path(args.poller).resolve()), 'MH_DNS_ESSAI_VEILLE_S': '1',
                              'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(st['port_ferme'])})
    journal = d / 'c.log'
    fils = []
    try:
        hub.attendre(120)
        verifier('mh-poller lancé', attendre(lambda: descendants(hub.p.pid), 20))
        fils = descendants(hub.p.pid)
        time.sleep(4)  # quelques passages de la veille et du collecteur
        if suspendre:
            grappe.suspendre()
        if requete:
            corps = b'{"username":"admin","password":"faux"}'
            tete = (f'POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n'
                    f'Content-Length: {len(corps)}\r\n\r\n').encode()

            def demander():
                try:
                    banc.requete_brute(port, tete + corps, 200)
                except OSError:
                    pass  # coupée par l'arrêt

            threading.Thread(target=demander, daemon=True).start()
        time.sleep(3)  # la veille est dans sa lecture, la requête attend
        t = time.monotonic()
        hub.p.send_signal(signal.SIGTERM)
        try:
            hub.p.wait(timeout=grace + 20)
        except subprocess.TimeoutExpired:
            pass
        t = time.monotonic() - t
        rc = hub.p.poll()
        verifier(f'hub fini avant les {grace} s de Docker', rc is not None and t < grace, f'{t:.1f} s, code {rc}')
        verifier('mh-poller fini aussi', attendre(lambda: not any(vivant(f) for f in fils), 2))
        texte = journal.read_text(errors='replace')
        if suspendre and requete:
            verifier('arrêt forcé dit au journal', 'mh-backoffice : arrêt forcé après' in texte)
        if suspendre and not requete:
            # preuve que la veille a rendu la main : mh-poller n'est prévenu qu'après elle
            verifier('mh-poller prévenu, arrêté par sa propre garde', 'mh-poller : arrêt forcé après' in texte)
        if not suspendre:
            verifier('arrêt propre', rc == 0 and t < 20 and 'arrêt forcé' not in texte, f'code {rc}, {t:.1f} s')
        verifier('journal sans rapport d\'assainisseur', not re.search(r'ERROR: AddressSanitizer|runtime error|LeakSanitizer', texte))
    finally:
        for pid in [hub.p.pid] + fils:
            if vivant(pid):
                os.kill(pid, signal.SIGKILL)
        hub.p.wait(timeout=10)
        hub.journal.close()
        grappe.reprendre()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--poller', default=str(ICI.parent / 'build' / 'mh-poller-san'))
    args = ap.parse_args()
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_arret_base_muette : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    d, grace = delais()
    verifier('délais emboîtés', d.get('POLLER', 999) < d.get('ATTENTE_POLLER', 0) < d.get('HUB', 0) <= grace - 5,
             f'{d}, Docker {grace} s')
    grappe = rl.Grappe(int(m.group(1)))
    racine = Path(tempfile.mkdtemp(prefix='essai-arret-base-muette.'))
    st = {'pg_port': grappe.port, 'port_ferme': banc.reserver_port_ferme(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    grappe.sql('CREATE ROLE hub LOGIN', 'postgres')
    grappe.sql('CREATE DATABASE essai OWNER hub', 'postgres')
    try:
        jouer('0. Arrêt ordinaire, base en marche', args, st, racine, grappe, grace, suspendre=False)
        jouer('1. Base muette, veille du DNS en cours', args, st, racine, grappe, grace)
        jouer('2. Base muette, requête en cours', args, st, racine, grappe, grace, requete=True)
    finally:
        grappe.reprendre()
        if not rl.echecs:
            shutil.rmtree(racine, ignore_errors=True)
        else:
            print(f'journaux gardés : {racine}')
    print(f'essai_arret_base_muette : {rl.passes} vérifications passées, {len(rl.echecs)} échec(s)'
          + (' : ' + ', '.join(rl.echecs) if rl.echecs else ''))
    sys.exit(1 if rl.echecs else 0)


if __name__ == '__main__':
    main()
