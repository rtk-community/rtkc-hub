#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle de `attendre_pause` (banc.py), sans hub ni base : au rejeu, une pause s'arrête avant le
passage de trop de la collecte ; sinon elle dure jusqu'à son heure.

    python3 -I banc/essai_attendre_pause.py        (aussi : make banc-controle)
"""
import sys
import time
import types
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc  # noqa: E402

PERIODE = 0.5  # un passage toutes les 0,5 s : la collecte (5 s) dix fois plus vite


class Pause(unittest.TestCase):
    def jouer(self, duree, cible, n_hubs=1, caster=True):
        """(passages comptés 0,08 s après la pause, durée de la pause)"""
        debut = time.time()
        hubs = [types.SimpleNamespace(caster={} if not caster else {'journal': 'x'}) for _ in range(n_hubs)]
        with mock.patch.object(banc, 'passages_collecte', lambda h: 1 + int((time.time() - debut) / PERIODE)):
            banc.attendre_pause(hubs, debut + duree, cible, marge=0.35, pas=0.01)
            t = time.time() - debut
            time.sleep(0.08)
            return banc.passages_collecte(hubs[0]), t

    def test_pas_de_passage_en_trop(self):
        # Fin de pause juste après le 4e passage (1,5 s) alors que le Rust en avait 3.
        self.assertEqual(self.jouer(1.52, 3)[0], 3)

    def test_sans_cible_la_pause_va_au_bout(self):
        n, t = self.jouer(1.52, None)
        self.assertEqual(n, 4)
        self.assertGreaterEqual(t, 1.52)

    def test_cible_pas_atteinte(self):
        self.assertGreaterEqual(self.jouer(0.7, 9)[1], 0.7)

    def test_deux_hubs_ou_sans_caster(self):
        self.assertGreaterEqual(self.jouer(1.2, 1, n_hubs=2)[1], 1.2)
        self.assertGreaterEqual(self.jouer(1.2, 1, caster=False)[1], 1.2)

    def test_heure_passee(self):
        self.assertLess(self.jouer(-1, 1)[1], 0.05)


if __name__ == '__main__':
    unittest.main()
