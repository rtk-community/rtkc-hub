#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vérifie le nom exact du client et les deux compteurs envoyés du témoin VBS."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path("banc").resolve()))
import banc

gel = Path("banc/gel")
regles = banc.charger_normalisation(gel / "regles.txt")
temoin = (gel / "10-vbs.txt").read_text()
identite = "NTRIP RTK Community Client 0.8.1"
marque = "<agent client de ce caster>"


def forme(nom):
    return banc.echapper(f"User-Agent: {nom}\r\n".encode("ascii"))


assert banc.normaliser(forme(identite), regles) == forme(marque), "identité non reconnue"
for autre in (identite.replace(" Community", ""), identite.replace("0.8.1", "0.8.2"),
              identite.replace("Community", "Reseau"), identite + " "):
    assert banc.normaliser(forme(autre), regles) == forme(autre), "identité différente masquée"


def octets(lignes):
    return lignes.replace("\n", "").replace(r"\r\n", "\r\n").encode("ascii")


gga = next(l for l in temoin.splitlines() if l.startswith("$GPGGA,"))
for nom, connexion, suite in (("u1", 4, gga), ("u2", 7, "")):
    requete = temoin.split(f"recv {nom} :\n", 1)[1].split("\n\n", 1)[0]
    assert requete.count(marque) == 1
    n = len(octets(requete.replace(marque, identite)))
    total = n + len(octets(suite))
    bilan, = (l for l in temoin.splitlines() if f":24103 {connexion} Connection closed," in l)
    print(f"{nom} : requête {n} octets + GGA {len(octets(suite))} octets = {total}")
    assert f" sent {total} left " in bilan, bilan
