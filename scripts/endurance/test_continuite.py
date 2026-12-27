# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vérification hors réseau du bilan côté rover."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc
from controle_rover import analyser, position, SEMAINE
from essai_services import Admissions
from vecteurs_rover import observation, reference


class Controle(unittest.TestCase):
    def setUp(self):
        self.trames = [reference()] + [observation(t) for t in (100, 150, 200, 250)]

    def test_flux_conforme(self):
        bloc = b"".join(self.trames)
        t = [i * 0.05 for i, paquet in enumerate(self.trames) for _ in paquet]
        bilan = analyser(bloc, self.trames, t)
        self.assertTrue(bilan["conforme"])
        self.assertEqual((bilan["corrections"], bilan["trou_max_ms"]), (4, 50))

    def test_perte_debut_et_fin(self):
        bilan = analyser(b"".join(self.trames[2:-1]), self.trames)
        self.assertEqual(bilan["perdues"], 2)
        self.assertEqual(bilan["trames_non_retrouvees"], 3)

    def test_rejeu_et_desordre(self):
        a = self.trames
        bilan = analyser(b"".join([a[0], a[2], a[1], a[2], a[3], a[4]]), a)
        self.assertIn("epoque_non_progressive", bilan["alertes"])
        self.assertEqual((bilan["doublons"], bilan["inversions"]), (1, 1))
        self.assertEqual(bilan["perdues"], 0)

    def test_inversion_sans_perte(self):
        a = self.trames
        bilan = analyser(b"".join([a[0], a[2], a[1], a[3], a[4]]), a)
        self.assertFalse(bilan["conforme"])
        self.assertEqual((bilan["perdues"], bilan["inversions"]), (0, 1))

    def test_manque_commun_et_perte_supplémentaire(self):
        source = [observation(t) for t in (0, 50, 100, 300, 350)]
        meme = analyser(b"".join(source), source, hz=20)
        self.assertEqual(meme["alertes"], ["lacune_amont"])
        self.assertEqual((meme["perdues"], meme["manquantes_amont_estimees"]), (0, 3))
        moins = analyser(b"".join(source[1:]), source, hz=20)
        self.assertEqual((moins["perdues"], moins["manquantes_amont_estimees"]), (1, 3))
        self.assertEqual(moins["trou_reference_ms"], 200)

    def test_cadence_omise_ou_incompatible(self):
        t = [observation(i) for i in (0, 1000, 2000, 3000)]
        self.assertIsNone(analyser(b"".join(t), t)["manquantes_amont_estimees"])
        self.assertTrue(analyser(b"".join(t), t, hz=1)["conforme"])
        with self.assertRaises(ValueError):
            analyser(b"".join(t), t, hz=0)
        a = [observation(i) for i in (0, 50, 75)]
        b = analyser(b"".join(a), a, hz=20)
        self.assertIn("cadence_incertaine", b["alertes"])
        self.assertIsNone(b["manquantes_amont_estimees"])

    def test_lacune_sur_frontiere_de_semaine(self):
        t = [observation(SEMAINE - 1000), observation(1000)]
        self.assertEqual(analyser(b"".join(t), t, hz=1)["manquantes_amont_estimees"], 1)

    def test_pause_malgre_reception_complete(self):
        a = self.trames
        dates = [t for trame, t in zip(a, [0, 0, .05, .45, .45]) for _ in trame]
        bilan = analyser(b"".join(a), a, dates, hz=20, limite_ms=150)
        self.assertEqual((bilan["perdues"], bilan["pauses"]), (0, 1))
        self.assertEqual(bilan["depassement_ms"], 250)
        self.assertEqual(bilan["intervalle_p99_ms"], 400)
        self.assertEqual(bilan["alertes"], ["pause_reception"])

    def test_dates_invalides(self):
        bloc = b"".join(self.trames)
        for mauvais in (-1, float("nan"), float("inf")):
            dates = [0] * len(bloc)
            dates[-1] = mauvais
            with self.assertRaises(ValueError):
                analyser(bloc, self.trames, dates)
        with self.assertRaises(ValueError):
            analyser(bloc, self.trames, limite_ms=100)

    def test_indicateur_de_fin(self):
        recu = observation(10, numero=1074, suite=True)
        bilan = analyser(recu, [observation(10, numero=1074)])
        self.assertEqual((bilan["perdues"], bilan["fins_absentes"]), (0, 1))
        self.assertFalse(bilan["conforme"])

    def test_crc_invalide(self):
        bloc = bytearray(b"".join(self.trames))
        bloc[-1] ^= 1
        bilan = analyser(bloc, self.trames)
        self.assertEqual((bilan["crc"], bilan["perdues"]), (1, 1))

    def test_semaine(self):
        trames = [observation(SEMAINE - 50), observation(0), observation(50)]
        self.assertTrue(analyser(b"".join(trames), trames)["conforme"])

    def test_cellules_actives(self):
        t = [observation(i, double=False) for i in range(3)]
        self.assertEqual(analyser(b"".join(t), t)["alertes"], ["GPS_L2"])

    def test_deplacement_persistant_et_signe(self):
        self.assertLess(position(reference(-45113800001)[3:-3])[0], 0)
        t = [reference()] + 3 * [reference(1000)] + [observation(1)]
        self.assertEqual(analyser(b"".join(t), t)["alertes"], ["position_annoncee"])

    def test_interruption_des_series(self):
        t = [reference(), reference(600), reference(), reference(600), reference(600)]
        t.extend(observation(i, double=i == 2) for i in range(5))
        self.assertTrue(analyser(b"".join(t), t)["conforme"])

    def test_absence_et_horloge(self):
        self.assertIn("sans_correction", analyser(b"", self.trames)["alertes"])
        with self.assertRaises(ValueError):
            analyser(b"".join(self.trames), self.trames, [0])

    def test_suspension_et_reprise_des_admissions(self):
        garde = Admissions()
        self.assertFalse(garde.autoriser(0))
        garde.correction(1)
        self.assertTrue(garde.autoriser(1))
        self.assertFalse(garde.autoriser(1.05))
        self.assertFalse(garde.autoriser(1.3))
        garde.correction(1.31)
        self.assertTrue(garde.autoriser(1.31))

    def test_ralentissement_borne_et_progressif(self):
        garde = Admissions()
        for i in range(6):
            garde.mesurer(i, 200)
        self.assertEqual(garde.intervalle, 1.0)
        for i in range(3):
            garde.mesurer(10 + i, 50)
        self.assertEqual(garde.intervalle, 0.5)
        for i in range(12):
            garde.mesurer(20 + i, 50)
        self.assertEqual(garde.intervalle, 0.125)

    def test_refus_interface_externe(self):
        with patch("socket.if_nameindex", return_value=[(1, "lo"), (2, "eth0")]):
            with self.assertRaises(RuntimeError):
                banc.verifier_reseau()


if __name__ == "__main__":
    unittest.main()
