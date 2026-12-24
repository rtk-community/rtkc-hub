#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle de `attendre_pause` (banc.py), sans hub ni base : au rejeu, une pause s'arrête avant le
passage de trop de la collecte ; sinon elle dure jusqu'à son heure.

    python3 -I banc/essai_attendre_pause.py        (aussi : make banc-controle)
"""
import sys
import types
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc  # noqa: E402

PERIODE = 0.5  # un passage toutes les 0,5 s : la collecte (5 s) dix fois plus vite


class Horloge:
    """Temps du scénario, indépendant de la charge et des corrections de l’heure système."""

    def __init__(self):
        self.ns = 0

    def time(self):
        return self.ns / 1_000_000_000

    def sleep(self, secondes):
        # Arrondir chaque pas pour ne pas déplacer une frontière de collecte par cumul.
        pas = round(secondes * 1_000_000_000)
        if pas <= 0:
            raise AssertionError("la pause n’avance pas")
        self.ns += pas


class Pause(unittest.TestCase):
    def jouer(self, duree, cible, n_hubs=1, caster=True):
        """(passages comptés 0,08 s après la pause, durée de la pause)"""
        horloge = Horloge()
        hubs = [types.SimpleNamespace(caster={} if not caster else {'journal': 'x'}) for _ in range(n_hubs)]

        def passages(hub):
            self.assertIs(hub, hubs[0])
            return 1 + int(horloge.time() / PERIODE)

        # Remplacer uniquement la vue du temps de banc.py. La collecte simulée et la
        # lecture après 80 ms avancent sur cette même horloge, même si le fil est suspendu.
        with mock.patch.object(banc, 'time', horloge), mock.patch.object(banc, 'passages_collecte', passages):
            banc.attendre_pause(hubs, horloge.time() + duree, cible, marge=0.35, pas=0.01)
            t = horloge.time()
            horloge.sleep(0.08)
            return passages(hubs[0]), t

    def test_pas_de_passage_en_trop(self):
        # Fin de pause juste après le 4e passage (1,5 s) alors que le Rust en avait 3.
        n, t = self.jouer(1.52, 3)
        self.assertEqual(n, 3)
        self.assertEqual(t, 1.35)  # troisième passage à 1 s, puis toute la marge

    def test_echeance_pendant_la_marge(self):
        # La marge ne doit jamais prolonger la pause, même entre deux pas de 10 ms.
        self.assertEqual(self.jouer(1.125, 3), (3, 1.125))

    def test_lecture_a_la_frontiere(self):
        # Sans cible, le sondage 80 ms après la pause tombe de part et d’autre de 1,5 s.
        self.assertEqual(self.jouer(1.419, None), (3, 1.419))
        self.assertEqual(self.jouer(1.420, None), (4, 1.420))

    def test_sans_cible_la_pause_va_au_bout(self):
        n, t = self.jouer(1.52, None)
        self.assertEqual(n, 4)
        self.assertEqual(t, 1.52)

    def test_cible_pas_atteinte(self):
        self.assertEqual(self.jouer(0.7, 9)[1], 0.7)

    def test_deux_hubs_ou_sans_caster(self):
        self.assertEqual(self.jouer(1.2, 1, n_hubs=2)[1], 1.2)
        self.assertEqual(self.jouer(1.2, 1, caster=False)[1], 1.2)

    def test_heure_passee(self):
        self.assertEqual(self.jouer(-1, 1)[1], 0)


if __name__ == '__main__':
    unittest.main()
