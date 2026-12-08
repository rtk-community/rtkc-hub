#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Coût d'une boucle de reconnexion folle (objectif 3 de docs/conception.md), hors CI.

    python3 -I tests/boucle.py BINAIRE [SECONDES]      (défaut : 20 s par cas)

Lance le caster sur 127.0.0.1:24500 (mots de passe d'essai factices ; empreinte $6$ à 5 000
tours, celle qu'écrit le hub) et mesure le processeur qu'il consomme (temps utilisateur +
système de /proc/PID/stat, rapporté à la durée) pendant qu'un client se trompe de mot de passe
en boucle, depuis une seule adresse :

  A. client « fou » ordinaire : envoie SOURCE avec un mauvais mot de passe, attend la réponse
     ou la fermeture (5 s au plus), recommence aussitôt ; bannissement par défaut (5 échecs en
     1 min) ;
  B. le même, bannissement désactivé (ban_failures: 0) : ce que coûte la même boucle sans lui ;
  C. inondation : connexions ouvertes et fermées aussi vite que possible, sans rien attendre,
     depuis une adresse bannie (un attaquant, pas un client mal réglé).

Rien n'est comparé à un seuil ici : les chiffres sont imprimés, pour la PR.
"""
import os
import socket
import subprocess
import sys
import tempfile
import time

PORT = 24500
H6 = "$6$sel6$c39BJCehn3GHFmrz.NZM46BXPXauZdCfa6SjR0iwGDjKfjLyrPPCeKurWpMDTtFqgDc.AbGhzrRlAg/JYadJ8."  # pw-6
CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
log: caster.log
log_level: INFO
""" % PORT
SOURCETABLE = "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"


def cpu(pid):
    champs = open("/proc/%d/stat" % pid).read().rsplit(")", 1)[1].split()
    return (int(champs[11]) + int(champs[12])) / os.sysconf("SC_CLK_TCK")


def lancer(binaire, travail, cles):
    for nom, texte in [("caster.yaml", CONFIG + cles), ("sourcetable.dat", SOURCETABLE),
                       ("source.auth", "BASE1:base1:%s\n" % H6)]:
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
    p = subprocess.Popen([binaire, "-c", os.path.join(travail, "caster.yaml")], cwd=travail,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(100):
        try:
            socket.create_connection(("127.0.0.1", PORT), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.05)
    raise SystemExit("le caster ne démarre pas")


def client_fou(duree):
    """Boucle : SOURCE faux, attend réponse ou fermeture (5 s au plus), recommence."""
    fin = time.monotonic() + duree
    n = 0
    while time.monotonic() < fin:
        s = None
        try:
            s = socket.create_connection(("127.0.0.1", PORT), timeout=5, source_address=("127.0.0.77", 0))
            s.sendall(b"SOURCE mot-de-passe-faux /BASE1\r\nSource-Agent: NTRIP boucle\r\n\r\n")
            s.settimeout(min(5, max(0.01, fin - time.monotonic())))
            while s.recv(4096):
                pass
        except OSError:
            pass
        finally:
            if s is not None:
                s.close()
        n += 1
    return n


def inondation(duree):
    fin = time.monotonic() + duree
    n = 0
    while time.monotonic() < fin:
        try:
            s = socket.create_connection(("127.0.0.1", PORT), timeout=1, source_address=("127.0.0.77", 0))
            s.close()
        except OSError:
            pass
        n += 1
    return n


def mesurer(binaire, nom, cles, boucle, duree, preparer=None):
    travail = tempfile.mkdtemp(prefix="caster-boucle-")
    p = lancer(binaire, travail, cles)
    try:
        if preparer:
            preparer()
        c0, t0 = cpu(p.pid), time.monotonic()
        n = boucle(duree)
        c1, t1 = cpu(p.pid), time.monotonic()
        pct = 100 * (c1 - c0) / (t1 - t0)
        print("%-64s %7d tentatives en %4.1f s, caster : %5.2f %% d'un cœur" % (nom, n, t1 - t0, pct), flush=True)
    finally:
        p.terminate()
        p.wait(10)
        subprocess.run(["rm", "-rf", travail])


def principal():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    duree = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0
    mesurer(binaire, "A. client fou, bannissement par défaut", "", client_fou, duree)
    mesurer(binaire, "B. client fou, sans bannissement (ban_failures: 0)", "ban_failures: 0\n", client_fou, duree)
    mesurer(binaire, "C. inondation depuis une adresse bannie", "", inondation, duree,
            preparer=lambda: client_fou(1.5))


if __name__ == "__main__":
    principal()
