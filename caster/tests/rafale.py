#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Rafale d'échecs coûteux (hors CI) : 40 POST faux simultanés de 40 adresses contre une source
dont l'empreinte est donnée ; mesure combien de temps une sourcetable attend pendant ce temps.

    python3 -I tests/rafale.py BINAIRE EMPREINTE NOM

Le caster écoute sur 127.0.0.1, sur un port libre choisi au lancement.
"""
import base64
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

N = 40


def port_libre():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def attendre_port(port, proc, delai=10):
    fin = time.monotonic() + delai
    while time.monotonic() < fin and proc.poll() is None:
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            return True
        except OSError:
            time.sleep(0.05)
    return False


def principal():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    binaire, empreinte, nom = os.path.abspath(sys.argv[1]), sys.argv[2], sys.argv[3]
    port = port_libre()
    travail = tempfile.mkdtemp(prefix="caster-rafale-")
    proc = None
    try:
        with open(os.path.join(travail, "caster.yaml"), "w") as f:
            f.write("listen:\n  - port: %d\n    ip: 127.0.0.1\nsource_auth_file: source.auth\n"
                    "sourcetable_file: sourcetable.dat\nlog: caster.log\nban_failures: 5\n" % port)
        with open(os.path.join(travail, "sourcetable.dat"), "w") as f:
            f.write("STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n")
        with open(os.path.join(travail, "source.auth"), "w") as f:
            f.write("BASE1:base1:%s\n" % empreinte)
        proc = subprocess.Popen([binaire, "-c", os.path.join(travail, "caster.yaml")], cwd=travail,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if not attendre_port(port, proc):
            sys.exit("le caster ne démarre pas")

        def faux(k):
            s = socket.socket()
            s.bind(("127.0.%d.%d" % (2 + k // 200, 1 + k % 200), 0))
            s.connect(("127.0.0.1", port))
            s.sendall(("POST /BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n"
                       % base64.b64encode(b"base1:faux").decode()).encode())
            s.settimeout(60)
            s.recv(100)
            s.close()
        fils = [threading.Thread(target=faux, args=(k,)) for k in range(N)]
        t0 = time.monotonic()
        for t in fils:
            t.start()
        time.sleep(0.05)
        t1 = time.monotonic()
        s = socket.create_connection(("127.0.0.1", port))
        s.sendall(b"GET / HTTP/1.0\r\n\r\n")
        s.recv(100)
        s.close()
        attente = time.monotonic() - t1
        for t in fils:
            t.join()
        print("%-22s %d échecs simultanés (%d adresses) : rafale %.2f s ; une sourcetable demandée pendant la "
              "rafale attend %.2f s" % (nom, N, N, time.monotonic() - t0, attente))
    finally:
        if proc is not None and proc.poll() is None:
            proc.terminate()
            proc.wait(10)
        shutil.rmtree(travail, ignore_errors=True)


if __name__ == "__main__":
    principal()
