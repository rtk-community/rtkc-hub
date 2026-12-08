#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Client NTRIP 1 brut, écrit pour ces essais : une prise TCP, la requête de la norme, rien d'autre.

    client_brut.py --port P --point BASE1 --sortie f.bin [--tls] [--compte nom:mdp]
                   [--gga LAT,LON] [--reconnecter SECONDES]

Sans --point : demande la liste des points de montage et l'écrit. Ne suit aucune redirection
(il l'écrit sur sa sortie d'erreur et s'arrête ou réessaie selon --reconnecter).
"""
import argparse
import os
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import commun  # noqa: E402


def session(a, sortie):
    s = commun.ouvrir(a.port, a.tls)
    requete = "GET /%s HTTP/1.0\r\nUser-Agent: NTRIP essai-brut/1.0\r\n" % a.point
    if a.compte:
        nom, _, mdp = a.compte.partition(":")
        requete += "Authorization: Basic %s\r\n" % commun.basic(nom, mdp)
    s.sendall((requete + "\r\n").encode())
    s.settimeout(1.0)
    debut, recu, tete_vue, prochaine_gga = b"", 0, False, 0.0
    while True:
        if a.gga and tete_vue and time.time() >= prochaine_gga:
            lat, lon = (float(v) for v in a.gga.split(","))
            s.sendall((commun.gga(lat, lon) + "\r\n").encode())
            prochaine_gga = time.time() + 1.0
        try:
            x = s.recv(65536)
        except socket.timeout:
            continue
        if not x:
            break
        if not tete_vue:
            debut += x
            if b"\r\n" not in debut:
                continue
            ligne, _, reste = debut.partition(b"\r\n")
            sys.stderr.write("réponse : %s\n" % ligne.decode(errors="replace"))
            sys.stderr.flush()
            tete_vue = True
            if ligne.startswith(b"ICY 200"):
                x = reste[2:] if reste.startswith(b"\r\n") else reste
            elif ligne.startswith(b"SOURCETABLE 200"):
                x = reste
            else:
                sortie.write(debut)
                sortie.flush()
                s.close()
                return -1
        sortie.write(x)
        sortie.flush()
        recu += len(x)
    s.close()
    return recu


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, required=True)
    ap.add_argument("--point", default="")
    ap.add_argument("--sortie", required=True)
    ap.add_argument("--tls", action="store_true")
    ap.add_argument("--compte")
    ap.add_argument("--gga")
    ap.add_argument("--reconnecter", type=float, default=0.0)
    a = ap.parse_args()
    with open(a.sortie, "ab") as sortie:
        while True:
            try:
                r = session(a, sortie)
            except OSError as e:
                sys.stderr.write("erreur : %s\n" % e)
                r = -1
            if a.reconnecter <= 0:
                return 0 if r >= 0 else 1
            time.sleep(a.reconnecter)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(0)
