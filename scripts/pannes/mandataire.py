#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mandataire TCP du banc de pannes (P9) : un lien lent, que l'on peut couper au milieu.

  mandataire.py --ecoute 127.0.0.1:18444 --vers 127.0.0.1:18443 --debit 1000000
                --seuil 5000000 --coupe FICHIER --journal FICHIER --temoin FICHIER

Relaie les octets sans les lire (le TLS passe tel quel). Dans le sens serveur → client, le débit
de chaque connexion est limité à --debit octets par seconde. Tant que le fichier --coupe existe,
toute connexion qui a déjà porté plus de --seuil octets vers le client est fermée net : un
téléchargement est ainsi coupé au milieu. Le fichier --temoin est créé dès qu'une connexion
dépasse le seuil (coupée ou non) : c'est le signal « un téléchargement est en cours ». Chaque connexion fermée écrit une ligne dans --journal :
  instant  octets_vers_le_client  coupee|finie
Bibliothèque standard seulement. Boucle locale seulement.
"""
import argparse
import os
import socket
import sys
import threading
import time


def relais(client, a, journal, verrou):
    hote, port = a.vers.rsplit(":", 1)
    try:
        serveur = socket.create_connection((hote, int(port)), timeout=5)
    except OSError:
        client.close()
        return
    serveur.settimeout(None)
    client.settimeout(None)

    def montee():
        try:
            while True:
                d = client.recv(65536)
                if not d:
                    break
                serveur.sendall(d)
        except OSError:
            pass
        try:
            serveur.shutdown(socket.SHUT_WR)
        except OSError:
            pass

    threading.Thread(target=montee, daemon=True).start()
    portes, fin = 0, "finie"
    try:
        while True:
            d = serveur.recv(min(65536, max(1024, a.debit // 10)))
            if not d:
                break
            client.sendall(d)
            portes += len(d)
            if portes > a.seuil and not os.path.exists(a.temoin):
                open(a.temoin, "w", encoding="ascii").close()
            if portes > a.seuil and os.path.exists(a.coupe):
                fin = "coupee"
                break
            time.sleep(len(d) / a.debit)
    except OSError:
        pass
    # shutdown avant close : l'autre fil est bloqué en lecture sur ces mêmes connexions, et un
    # close seul ne fermerait rien tant qu'il lit (le client resterait pendu au lieu d'être coupé).
    for s in (client, serveur):
        try:
            s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            s.close()
        except OSError:
            pass
    with verrou:
        with open(journal, "a", encoding="ascii") as f:
            f.write(f"{time.time():.1f}\t{portes}\t{fin}\n")


def main():
    p = argparse.ArgumentParser()
    for o in ("ecoute", "vers", "coupe", "journal", "temoin"):
        p.add_argument("--" + o, required=True)
    p.add_argument("--debit", type=int, default=1_000_000)
    p.add_argument("--seuil", type=int, required=True)
    a = p.parse_args()
    for adresse in (a.ecoute, a.vers):
        if not adresse.startswith("127.0.0.1:"):
            sys.exit("boucle locale seulement")
    hote, port = a.ecoute.rsplit(":", 1)
    ecoute = socket.socket()
    ecoute.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ecoute.bind((hote, int(port)))
    ecoute.listen(64)
    verrou = threading.Lock()
    while True:
        client, _ = ecoute.accept()
        threading.Thread(target=relais, args=(client, a, a.journal, verrou), daemon=True).start()


if __name__ == "__main__":
    main()
