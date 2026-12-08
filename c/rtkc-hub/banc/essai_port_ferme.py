#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle du port « fermé » du banc (banc.py `reserver_port_ferme`), sans hub ni base.

Le banc donne ce port aux hubs comme adresse d'administration du caster quand aucun faux caster ne
tourne : chaque hub doit y trouver une connexion refusée, jamais un autre programme. Vérifie :
  - une connexion au port réservé est refusée ;
  - `port_libre()` ne rend jamais le port réservé, même appelé des milliers de fois ;
  - réserver deux fois le même port dans le processus rend le même numéro ;
  - un port déjà en écoute par un autre programme est refusé avec un message clair.

    python3 -I banc/essai_port_ferme.py        (aussi : make banc-controle)
"""
import socket
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc  # noqa: E402


class PortFerme(unittest.TestCase):
    def test_connexion_refusee(self):
        p = banc.reserver_port_ferme()
        with socket.socket() as s:
            s.settimeout(5)
            with self.assertRaises(ConnectionRefusedError):
                s.connect(('127.0.0.1', p))

    def test_jamais_rendu_par_port_libre(self):
        p = banc.reserver_port_ferme()
        vus = {banc.port_libre() for _ in range(5000)}
        self.assertNotIn(p, vus)

    def test_idempotent(self):
        p = banc.reserver_port_ferme()
        self.assertEqual(banc.reserver_port_ferme(p), p)

    def test_port_deja_en_ecoute_refuse(self):
        with socket.socket() as autre:
            autre.bind(('127.0.0.1', 0))
            autre.listen()
            with self.assertRaisesRegex(RuntimeError, 'déjà pris'):
                banc.reserver_port_ferme(autre.getsockname()[1])


if __name__ == '__main__':
    unittest.main(verbosity=2)
