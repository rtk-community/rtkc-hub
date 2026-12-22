#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de la garde tools/sans_sortie.py (critère E3 de docs/hub-c/ssr-observe-criteres.md) :
198.51.100.1 (adresse de documentation, jamais routée) est refusée tout de suite et relevée ;
127.0.0.1 est acceptée et n'est pas relevée ; un nom DNS demandé est relevé ; une commande sans
sortie passe. Rien ne quitte la machine : tout se passe dans l'espace de noms réseau de la garde.

  python3 -I tools/essai_sans_sortie.py
"""
import json
import os
import subprocess
import sys
import tempfile
import time

ICI = os.path.dirname(os.path.abspath(__file__))
GARDE = os.path.join(ICI, 'sans_sortie.py')
ECHECS = []


def verifier(c, quoi):
    print(('ok    ' if c else 'ÉCHEC ') + quoi, flush=True)
    if not c:
        ECHECS.append(quoi)


ENFANT_EXT = r'''
import socket, time, sys
t = time.time()
try:
    socket.create_connection(("198.51.100.1", 80), timeout=20).close()
    print("connecte")
except OSError as e:
    print("refuse", type(e).__name__, round(time.time() - t, 2))
'''
ENFANT_LOCAL = r'''
import socket, threading
s = socket.socket(); s.bind(("127.0.0.1", 0)); s.listen(1)
p = s.getsockname()[1]
threading.Thread(target=lambda: s.accept()[0].sendall(b"bonjour"), daemon=True).start()
c = socket.create_connection(("127.0.0.1", p), timeout=5)
print("local", c.recv(16).decode())
'''
ENFANT_DNS = r'''
import socket
try:
    socket.getaddrinfo("essai-garde.example", 443)
    print("resolu")
except OSError as e:
    print("non resolu")
'''


ENFANT_MANDATAIRE = r'''
import urllib.request
try:
    urllib.request.urlopen("https://essai-mandataire.example/", timeout=10)
    print("lu")
except OSError as e:
    print("refuse")
'''


def lancer(code, env=None):
    with tempfile.TemporaryDirectory() as d:
        j = os.path.join(d, 'releve.json')
        r = subprocess.run([sys.executable, '-I', GARDE, '--journal', j, '--', sys.executable, '-I', '-c', code],
                           capture_output=True, text=True, timeout=120, env=env)
        rel = json.load(open(j)) if os.path.exists(j) else {}
        return r.returncode, r.stdout.strip(), rel


def main():
    rc, out, rel = lancer(ENFANT_EXT)
    verifier(out.startswith('refuse'), f'198.51.100.1 : connexion refusée ({out})')
    verifier(out.startswith('refuse') and float(out.split()[-1]) < 2, f'198.51.100.1 : refus immédiat, sans attente ({out})')
    verifier(rc == 3 and any(x.startswith('198.51.100.1 tcp 80') for x in rel.get('paquets_sortants', [])),
             f'198.51.100.1 : tentative relevée, code 3 ({rc} {rel.get("paquets_sortants")})')
    # Seul serveur DNS en 127.0.0.0/8 (systemd-resolved, ex. machines de la CI) : la source ne doit pas être
    # 0.0.0.0, sinon le refus se perd et la connexion attend son délai.
    with tempfile.TemporaryDirectory() as d:
        rv = os.path.join(d, 'resolv.conf')
        with open(rv, 'w', encoding='utf-8') as f:
            f.write('nameserver 127.0.0.53\n')
        rc, out, rel = lancer(ENFANT_EXT, dict(os.environ, SANS_SORTIE_RESOLV=rv))
    verifier(out.startswith('refuse') and float(out.split()[-1]) < 2,
             f'198.51.100.1, DNS en 127.0.0.53 seulement : refus immédiat, sans attente ({out})')
    verifier(rc == 3 and any(x.startswith('198.51.100.1 tcp 80') for x in rel.get('paquets_sortants', [])),
             f'198.51.100.1, DNS en 127.0.0.53 seulement : tentative relevée, code 3 ({rc} {rel.get("paquets_sortants")})')
    rc, out, rel = lancer(ENFANT_LOCAL)
    verifier(out == 'local bonjour', f'127.0.0.1 : connexion acceptée ({out})')
    verifier(rc == 0 and not rel.get('paquets_sortants') and not rel.get('noms_dns_demandes'), f'127.0.0.1 : rien de relevé, code 0 ({rc} {rel})')
    rc, out, rel = lancer(ENFANT_DNS)
    verifier(out == 'non resolu', f'nom DNS : non résolu ({out})')
    verifier(rc == 3 and 'essai-garde.example' in rel.get('noms_dns_demandes', []), f'nom DNS : relevé, code 3 ({rc} {rel.get("noms_dns_demandes")})')
    import socket
    with socket.socket() as so:
        so.bind(('127.0.0.1', 0))
        port = so.getsockname()[1]
    env = {k: v for k, v in os.environ.items() if k.lower() not in ('http_proxy', 'https_proxy', 'all_proxy', 'no_proxy')}
    env['https_proxy'] = f'http://127.0.0.1:{port}'
    rc, out, rel = lancer(ENFANT_MANDATAIRE, env)
    verifier(out == 'refuse', f'mandataire de l\'environnement : requête refusée ({out})')
    verifier(rc == 3 and 'essai-mandataire.example:443' in rel.get('mandataire_connect', []),
             f'mandataire : hôte demandé relevé, code 3 ({rc} {rel.get("mandataire_connect")})')
    print(f'essai_sans_sortie : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
