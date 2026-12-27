# SPDX-License-Identifier: AGPL-3.0-or-later
"""Cas déterministes du client double et de son contrôle indépendant."""
import asyncio
import contextlib
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bascule as b
from deux_casters import observation
from essai_bascule import Rover


def paquet(t):
    return observation(b, t)


class Vote(unittest.TestCase):
    def setUp(self):
        self.sorties = [[], [], []]
        self.decisions = []
        self.a = b.Arbitre(lambda i, trame: self.sorties[i].append(b.epoque(trame)),
                           lambda etat, voix: self.decisions.append((etat, voix)))
        for paire in self.a.liens:
            for lien in paire:
                lien.ouvert = True

    def tour(self, t, a=(), secours=(0, 1, 2)):
        for cote, clients in enumerate((a, secours)):
            for i in clients:
                self.a.recevoir(i, cote, paquet(t), t / 1000, t)
        self.a.sonder(t / 1000, t)

    def test_quorum_et_reserve(self):
        for t in (0, 50):
            self.tour(t, (2,))
            self.assertEqual(self.a.actif, 0)
        self.tour(100, (2,))
        self.assertEqual(self.decisions, [("bascule", 2)])
        self.assertEqual(self.sorties, [[0, 50, 100]] * 3)
        for t in range(150, 601, 50):
            self.tour(t, (0, 1, 2))
        self.assertEqual(self.a.actif, 1)

    def test_temoin_isole(self):
        for t in range(0, 601, 50):
            self.tour(t, (0, 1))
        self.assertFalse(self.decisions)
        self.assertEqual(self.sorties[2], list(range(0, 600, 50)))
        self.assertEqual(self.a.recuperees, [0, 0, 12])

    def test_reparation_exige_deux_copies_identiques_et_recentes(self):
        for clients, distance, delai in [((1,), 70, 50), ((1, 2), 71, 50), ((1, 2), 70, 151)]:
            self.setUp()
            self.tour(0, clients, ())
            self.a.recevoir(0, 1, observation(b, 0, distance=distance), 0, 0)
            self.a.sonder(delai / 1000, delai)
            self.assertFalse(self.sorties[0])

    def test_reparation_avant_la_suivante_sans_doublon(self):
        self.tour(0, (1, 2))
        self.tour(50, (0, 1, 2))
        self.tour(100, (0, 1, 2))
        self.assertEqual(self.sorties, [[0, 50, 100]] * 3)
        self.assertEqual(self.a.recuperees, [1, 0, 0])

    def test_profils(self):
        for hz in b.CADENCES:
            p = b.Profil(hz, 4, 4095)
            self.assertEqual(b.epoque(observation(b, 17, 4, 4095), p), 17)
            self.assertIsNone(b.epoque(paquet(17), p))
            self.assertEqual(p.silence, (1000 // hz + 100) / 1000)
        for args in [(0, 7, 23), (20, 3, 23), (1, 4, 4096)]:
            with self.assertRaises(ValueError):
                b.Profil(*args)

    def test_une_hz_trois_tours_et_preuves_precedentes(self):
        for distance in (70, 71):
            self.setUp()
            self.a = b.Arbitre(self.a.livrer, self.a.signaler, b.Profil(1))
            for a, secours in self.a.liens:
                a.ouvert = secours.ouvert = True
            for t in (0, 1000):
                self.tour(t, (0, 1, 2), ())
                for i in range(3):
                    self.a.recevoir(i, 1, observation(b, t, distance=distance), t / 1000, t)
            self.tour(2000)
            for t in (2050, 2100, 2150, 2200):
                self.tour(t, (), ())
                self.assertEqual(self.a.actif, 0)
            self.tour(2250, (), ())
            self.assertEqual(self.a.actif, int(distance == 70))

    def test_secours_fige(self):
        self.tour(0)
        for t in (50, 100, 150, 200, 250):
            for i in range(3):
                self.a.recevoir(i, 1, paquet(0), t / 1000, t)
            self.tour(t, (), ())
        self.assertEqual(self.a.actif, 0)
        self.assertTrue(self.a.degrade)

    def test_votes_interrompus(self):
        self.tour(0)
        self.tour(50)
        self.tour(100, (0, 1, 2))
        self.tour(500)
        self.tour(550)
        self.assertEqual(self.a.actif, 0)
        self.tour(600)
        self.assertEqual(self.sorties, [[100, 500, 550, 600]] * 3)

    def test_pas_de_rajeunissement_apres_rupture(self):
        self.tour(0, (0,))
        lien = self.a.liens[0][0]
        lien.fermer()
        lien.ouvert = True
        self.a.recevoir(0, 0, paquet(0), .05, 50)
        self.assertFalse(lien.frais(.05))

    def test_reserve_limitee_et_expiree(self):
        for t in range(0, 800, 10):
            self.a.recevoir(0, 1, paquet(t), t / 1000, t)
        self.assertEqual(len(self.a.reserves[0]), 32)
        for t in (1500, 1550, 1600):
            self.tour(t)
        self.assertEqual(self.sorties[0], [1500, 1550, 1600])

    def test_maintenance_refusee_sur_retard(self):
        self.assertFalse(self.a.deplacer(1, 0, 0))
        for t in (0, 50, 100):
            self.tour(t, (0, 1, 2))
        self.a.recevoir(1, 0, paquet(110), .11, 110)
        self.assertFalse(self.a.deplacer(1, .11, 110))
        self.assertEqual(self.a.actif, 0)

    def test_sonde_juste_avant_la_correction(self):
        for t in (0, 50, 100):
            self.tour(t, (0, 1, 2))
        # Le quatrième tour précède la livraison de 5 ms sur les deux nœuds.
        self.a.sonder(.150, 150)
        self.tour(155, (0, 1, 2))
        self.assertTrue(self.a.deplacer(1, .165, 165))
        self.assertFalse(self.a.deplacer(0, .166, 166))

    def test_pas_de_retour_sur_un_seul_paquet_ou_une_rafale(self):
        for t in (0, 50, 100):
            self.tour(t)
        for t in (200, 201, 202):
            self.tour(t, (0, 1, 2))
        self.assertFalse(self.a.deplacer(0, .21, 210))
        for t in (250, 300, 350):
            self.tour(t, (0, 1, 2))
        self.a.liens[1][0].fermer()
        self.a.liens[1][0].ouvert = True
        self.a.recevoir(1, 0, paquet(360), .36, 360)
        self.assertFalse(self.a.deplacer(0, .365, 365))

    def test_semaine_et_ordre(self):
        for t in (b.SEMAINE - 50, 0, b.SEMAINE - 50, 50, 50):
            self.a.recevoir(0, 0, paquet(t), 0, 0 if t != 50 else 50)
        self.assertEqual(self.sorties[0], [b.SEMAINE - 50, 0, 50])

    def test_mauvais_crc_fragment_station_age(self):
        trame = paquet(1234)
        self.assertIsNone(b.epoque(trame[:-1] + bytes([trame[-1] ^ 1])))
        self.assertIsNone(b.epoque(paquet(b.SEMAINE)))
        for indice, bit in ((9, 2), (5, 1), (12, 8)):
            mauvais = bytearray(trame[:-3])
            mauvais[indice] ^= bit
            self.assertIsNone(b.epoque(mauvais + b.crc24q(mauvais).to_bytes(3, "big")))
        for gps in (1000, 2000):
            self.a.recevoir(0, 0, trame, 1, gps)
        self.assertFalse(self.sorties[0])

    def test_pertes_et_doublons_reels(self):
        reference = [paquet(t) for t in range(16)]
        with contextlib.ExitStack() as pile:
            r = Rover(pile)
            r.octets = b"".join(reference[1:-1] + [reference[9]])
            r.instants = [1] * len(r.octets)
            m = r.mesurer(reference, [0] * 16)
            self.assertEqual(m["perdues"], [1, 16])
            self.assertEqual(m["doublons"], 1)
            self.assertIn("erreur", m)


class Transport(unittest.IsolatedAsyncioTestCase):
    async def test_decoupage_tcp(self):
        r = asyncio.StreamReader()
        r.feed_data(paquet(100)[:8])
        r.feed_data(paquet(100)[8:] + paquet(200))
        self.assertEqual(await b.lire_trame(r), paquet(100))
        self.assertEqual(await b.lire_trame(r), paquet(200))

    async def test_ports_invalides(self):
        for ports in [(1, 1), (0, 2), (3, 65536), (1,)]:
            with self.assertRaises(ValueError):
                async with b.suivre(ports, None, None):
                    self.fail("ouverture inattendue")


if __name__ == "__main__":
    unittest.main()
