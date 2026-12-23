#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Mesure des lectures Ginan quand l'heure civile avance ou recule en cours d'essai."""
import importlib.util
import pathlib
import sys
import threading
from types import SimpleNamespace
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('simulateur', pathlib.Path(__file__).with_name('faux_ntrip_ssr.py'))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class Connexion:
    def __init__(self):
        self.texte = iter(b'GET /TEST HTTP/1.1\r\n\r\n')
        self.terminee = False

    def recv(self, taille):
        return bytes([octet]) if (octet := next(self.texte, None)) is not None else b''

    def sendall(self, texte):
        pass

    def close(self):
        self.terminee = True


def lecture(duree, decalage):
    # Deux horloges simulées. Les secondes écoulées restent inchangées.
    debut = 1024.0
    fin = False
    horloges = SimpleNamespace(
        time=lambda: debut + (duree + decalage if fin else 0),
        monotonic=lambda: debut + (duree if fin else 0))

    def attente(lecture, ecriture, autres, delai):
        nonlocal fin
        fin = True
        return lecture, [], []

    # Utiliser le véritable traitement d'une lecture, sans lancer le serveur d'essai.
    serveur = module.FauxNtripSsr.__new__(module.FauxNtripSsr)
    serveur.lock = threading.Lock()
    serveur.points = {'TEST': {'une_fois': [], 'frais': []}}
    serveur.gets, serveur.durees = [], []
    serveur.arret, serveur.cadence = False, 5
    serveur.trames = lambda specs: b''
    connexion = Connexion()
    with patch.object(module, 'time', horloges), patch.object(module, 'select', SimpleNamespace(select=attente)):
        serveur._servir(connexion)
    assert connexion.terminee and len(serveur.durees) == 1
    point, d, f = serveur.durees[0]
    assert point == 'TEST'
    return round(f - d, 1)


cas = ((15, 0), (15, 1.8), (15, -1.8), (16.1, 0), (16.1, -1.8), (16.1, 1.8))
echecs = 0
for duree, correction in cas:
    mesure = lecture(duree, correction)
    ok = mesure == duree
    echecs += not ok
    print('OK' if ok else 'ECHEC', 'durée', duree, 'ajustement civil', correction, 'lecture', mesure)
print(len(cas), 'cas,', echecs, 'échecs')
sys.exit(int(bool(echecs)))
