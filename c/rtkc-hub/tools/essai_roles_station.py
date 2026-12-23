#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le comparateur de la Station ne doit pas confondre port et valeur mesurée."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import verif_station as station


class PortsStation(unittest.TestCase):
    def test_octets_et_port_identiques(self):
        etat = {'pipelines': [{'inputs': [{'bytes': 57617}]}], 'port': 57617}
        attendu = {'pipelines': [{'inputs': [{'bytes': 57617}]}], 'port': '<port api>'}
        self.assertEqual(station.roles(etat, {'api': 57617}), attendu)
        self.assertEqual(etat['port'], 57617)

    def test_deux_stations(self):
        def releve(port, octets):
            return station.roles({'api_port': port, 'bytes': octets}, {'api': port})

        self.assertEqual(releve(57617, 57617), releve(49153, 57617))
        self.assertNotEqual(releve(57617, 57617), releve(49153, 49153))

    def test_adresses_et_reglages(self):
        donnees = ['http://127.0.0.1:1234/x', '[::1]:1234', 'port = 1234',
                   'localhost:1234', 'port = 12345', 'volume = 1234', '1234', '1234567']
        self.assertEqual(station.roles(donnees, {'api': 1234}),
                         ['http://127.0.0.1:<port api>/x', '[::1]:<port api>', 'port = <port api>',
                          'localhost:<port api>', 'port = 12345', 'volume = 1234', '1234', '1234567'])


class BilanStation(unittest.TestCase):
    def test_distinguer_comparaison_et_defaut_local(self):
        bilan = [('sans hub', 'rust/c', 'état', False),
                 ('sans hub', 'rust/c', 'octets', True),
                 ('sans hub', 'c', 'réponse', False),
                 ('sans hub', 'rust', 'réponse', True)]
        self.assertEqual(station.echecs_comparaison(bilan), 1)
        self.assertEqual(station.echecs_comparaison(bilan[1:]), 0)


if __name__ == '__main__':
    unittest.main()
